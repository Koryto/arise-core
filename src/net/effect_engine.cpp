// Out-of-line bodies for EffectEngine's members.
// See src/net/effect_engine.h for the architecture comment explaining the engine.
#include "net/effect_engine.h"

#include "abilities/crowd_control_record_catalog.h"
#include "abilities/dispel_hits.h"
#include "abilities/npc_attack_catalog.h"
#include "abilities/npc_damage.h"
#include "abilities/timing_log.h"
#include "abilities/stamina_regen_gate.h"
#include "features/combat/data/defiant_owner_rescue.h"
#include "features/combat/data/native_damage_context.h"
#include "features/combat/data/effect_application_count.h"
#include "features/combat/data/player_hit_defense.h"
#include "features/combat/data/native_damage_school.h"
#include "features/combat/data/item_hit_tags.h"
#include "features/combat/data/instigator_hit_mod_terms.h"
#include "features/combat/data/native_hit_event.h"
#include "features/combat/data/stat_drain_coefficient.h"
#include "features/live_rates/data/balance_settings.h"
#include "features/live_rates/data/live_rates.h"
#include "protocol/emit/hit_confirmation_codec.h"
#include "world/npc_effect_owner.h"
#include "world/relationships.h"
#include "world/stealth_perception.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <functional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace aoc::net {

namespace {

bool moves_stat(const std::vector<std::pair<std::string, float>>& moved, std::string_view stat_name) {
    return std::any_of(moved.begin(), moved.end(),
                       [&](const auto& entry) { return entry.first == stat_name; });
}

// Whether one of the hit's applications puts on, under a requirement of its own, a record the same hit takes off.
// Such a hit is a switch: `TEMP_Pet_Automation_Hit` ("Automate Pet Abilities") removes `TEMP_Pet_Automation` and
// applies it when `GetEffectCount(GetOwner(), TEMP_Pet_Automation) == 0`. The requirement reads the actor as it
// stood before the removal; asked after it, every press found none left, put it back on, and the switch never
// turned off again (#1569).
bool switches_what_it_removes(const aoc::abilities::EffectHit& hit) {
    return std::any_of(hit.effects.begin(), hit.effects.end(), [&](const auto& applied) {
        return !applied.requirement.empty()
            && std::find(hit.removes.begin(), hit.removes.end(), applied.effect) != hit.removes.end();
    });
}

bool hit_carries_threat_terms(const aoc::abilities::EffectHit& hit) {
    return std::any_of(hit.input_terms.begin(), hit.input_terms.end(), [](const auto& term) {
        return aoc::world::threat::term_of(term.term_id).has_value();
    });
}

// Whether `record`'s own `remove` list, or a hit one of its hits fires in turn,
// puts `record` on again: `Tank_DelayPain_Rolling`'s 1 s loop (`expire`).
bool renews_itself(const aoc::abilities::EffectRecordCatalog& records, const aoc::abilities::EffectRecord& record) {
    std::vector<std::string_view> pending(record.remove.begin(), record.remove.end());
    std::unordered_set<std::string_view> seen;
    while (!pending.empty()) {
        const auto name = pending.back();
        pending.pop_back();
        if (!seen.insert(name).second) continue;
        const auto* hit = records.hit(name);
        if (!hit) continue;
        for (const auto& applied : hit->effects)
            if (applied.effect == record.name) return true;
        for (const auto& next : hit->recursive) pending.push_back(next.hit);
    }
    return false;
}

// Only reviewed roll evaluation enables this native call. CheckForDamageTag
// ORs the current item's GameplayTags with hit EventTags when requested;
// HitHasTag remains hit-only (146A3425E..146A342F0, docs/tank-fixes.md).
class HealingCriticalContext final : public aoc::world::EffectContext {
public:
    using EffectContext::EffectContext;
    void set_chance_bonus(float value) { chance_bonus_ = value; }
    void set_critical_chance_term(uint64_t term_id) { critical_chance_term_ = term_id; }
    void set_item_tags(bool enabled, const std::optional<std::vector<std::string>>& tags) {
        use_item_tags_ = enabled;
        item_tags_ = tags ? &*tags : nullptr;
    }
    float call(std::string_view function, const std::vector<aoc::stats::Argument>& arguments) override {
        const auto value = EffectContext::call(function == "CheckForDamageTag" ? "HitHasTag" : function, arguments);
        if (function == "CheckForDamageTag" && use_item_tags_) {
            if (!item_tags_) throw aoc::stats::ExpressionError("CheckForDamageTag with unread item GameplayTags");
            return value || aoc::abilities::has_tag(*item_tags_, *arguments[1].text) ? 1.0f : 0.0f;
        }
        // CriticalChance's FTermRecord uses Merge_Add. The hit's default
        // merge adds Punishing's native 100/0 to the formula's school term.
        // CacheDB probe: docs/tank-fixes.md (critical chance).
        if (function == "GetTerm" && !arguments.empty() && arguments[0].record
            && critical_chance_term_ && arguments[0].record->guid == critical_chance_term_) return value + chance_bonus_;
        return value;
    }
private:
    float chance_bonus_ = 0;
    uint64_t critical_chance_term_ = 0;
    bool use_item_tags_ = false;
    const std::vector<std::string>* item_tags_ = nullptr;
};

// HealingMod's HealM term (design/stat-formulas.json, formula HealingMod: the instigator's PowerMult x
// MagicalPowerMult x HealingMult). A hit that binds it as an input term overwrites the whole product
// (Merge_Overwrite): `Summoner_Amplify_Parasitism` binds it to 1, so Amplify's own HealingMult 1.25 on the pet
// does not scale the heal (#1609). The only hit in design/effect-records.json that binds it.
constexpr uint64_t kHealingModHealMTerm = 0x5429e56e12ab002bULL;

// `use` with HealM answered by the hit's own bound value: HealingMult reads it, PowerMult and MagicalPowerMult
// read 1 (`EffectEngine::heal_multiplied` multiplies the three). nullopt when the hit binds no HealM.
std::optional<aoc::world::EffectUse> with_bound_heal_m(const aoc::world::EffectUse& use, std::optional<double> heal_m) {
    if (!heal_m || !use.caster_stat) return std::nullopt;
    auto bound = use;
    bound.caster_stat = [stat = use.caster_stat, value = static_cast<float>(*heal_m)](uint64_t id)
        -> std::optional<float> {
        if (id == aoc::world::kHealingMultStat) return value;
        if (id == aoc::world::kPowerMultStat || id == aoc::world::kMagicalPowerMultStat) return 1.0f;
        return stat(id);
    };
    return bound;
}

// An entry `instigator` put on with `effect_id` that still stands at `now`: not granted, not removed, not expired,
// and from `source_zone` where that is not 0 (`EffectEngine::release`, `EffectEngine::standing_effect_from`).
bool stands_from(const aoc::world::StatusEffect& on, uint64_t effect_id, const std::string& instigator,
                 std::chrono::steady_clock::time_point now, uint64_t source_zone) {
    if (on.record != effect_id || on.granted || on.removed || on.instigator != instigator) return false;
    if (source_zone && on.source_zone != source_zone) return false;
    return !(on.expires.time_since_epoch().count() && on.expires <= now);
}

}  // namespace

std::optional<float> player_health_loss(const EffectDamage& one) {
    if (!one.flat || !(one.coefficient > 0)) return std::nullopt;
    return static_cast<float>(one.coefficient);
}

std::optional<aoc::stats::RecordRef> EffectEngine::named(std::string_view type, std::string_view name) const {
    // An FName, so as UE compares it: ignoring case (`find_by_fname`).
    if (type == "Ability" && abilities_)
        if (const auto* ability = abilities_->find_by_fname(name))
            return aoc::stats::RecordRef{aoc::world::EffectContext::kAbilityRecordType, ability->id};
    if (type == "SkillTree") if (const auto id = skills_.tree_named(name)) return aoc::stats::RecordRef{kSkillTreeType, *id};
    if (type == "Skill") if (const auto id = skills_.skill_named(name)) return aoc::stats::RecordRef{kSkillType, *id};
    if (type == "Effect") if (const auto* record = records_.find(name)) return aoc::stats::RecordRef{aoc::stats::kEffectType, record->id};
    if (type == "Hit") if (const auto* hit = records_.hit(name)) return aoc::stats::RecordRef{kHitType, hit->id};
    return std::nullopt;
}

std::optional<std::string> EffectEngine::effect_duration(uint64_t effect) const {
    const auto* record = records_.find_by_id(effect);
    return record ? std::optional<std::string>(record->duration) : std::nullopt;
}

std::vector<EffectDamage> EffectEngine::apply_hit(const std::string& owner_key, const std::string& hit_name,
                                    uint64_t actor, Clock::time_point now,
                                    uint64_t from_ability,
                                    std::function<bool(const aoc::abilities::EffectRecord&)> admits,
                                    bool requirement_passed, double held_seconds, uint64_t source_zone,
                                    std::string paid_stat) {
    // The owner is the caster: a field's hit knows who left the field.
    const auto caster = sink_.caster(owner_key);
    std::optional<aoc::world::EffectUse> use;
    // Whose use this is, for `GetEffectInstigator()`: the same owner key
    // an effect this hit applies is put on under (`put_on`). And the
    // ability it came from, for `GetConsumedItemStat` (playtest 5fa4947f).
    if (caster) {
        use = use_of(*caster, 1.0f, false);
        use->owner_key = owner_key;
        use->consumed_ability = from_ability;
        if (abilities_)
            use->reviewed_item_hit = aoc::combat::reviewed_item_hit(abilities_->find(from_ability));
    } else if ((use = sink_.use_for(owner_key))) {
        // A creature's (round 2, stage 2.5).
        use->owner_key = owner_key;
        use->consumed_ability = from_ability;
    }
    Chain chain;
    chain.use = use ? &*use : nullptr;
    chain.admits = std::move(admits);
    chain.requirement_passed = requirement_passed;
    // What a lingering zone has left of its own life (playtest 40f28ade).
    chain.held_seconds = held_seconds;
    chain.source_zone = source_zone;
    chain.paid_stat = std::move(paid_stat);
    return apply_hit(owner_key, hit_name, actor, now, from_ability, chain);
}

void EffectEngine::modify_only(const std::string& owner_key, const std::string& hit_name, uint64_t actor,
                               Clock::time_point now) {
    const auto* fired = records_.hit(hit_name);
    if (!fired || fired->modifies.empty() || !world_.alive(actor)) return;
    // The owner's use, as `apply_hit` builds it. `use_of` holds the sheet
    // by reference, so the caster stays here for as long as the chain runs.
    const auto caster = sink_.caster(owner_key);
    std::optional<aoc::world::EffectUse> use;
    if (caster) {
        use = use_of(*caster, 1.0f, false);
        use->owner_key = owner_key;
    }
    Chain chain;
    chain.use = use ? &*use : nullptr;
    for (const auto& name : fired->modifies) modify(name, actor, now, chain);
}

std::vector<EffectDamage> EffectEngine::apply_hit(const std::string& owner_key, const std::string& hit_name,
                                    uint64_t actor, Clock::time_point now,
                                    uint64_t from_ability, Chain& chain, bool* landed) {
    // Whether the requirement below has been asked already. Taken off
    // the chain first, before anything can return, so that it answers
    // for this hit and never for one after it on the same chain.
    const bool asked = std::exchange(chain.requirement_passed, false);
    const auto paid_stat = std::exchange(chain.paid_stat, {});
    const bool allow_flat_health = std::exchange(chain.allow_flat_health, false);
    const auto* fired = records_.hit(hit_name);
    // A corpse takes no effects. Without this the tick that kills puts a
    // fresh burn on what it just killed, and the numbers in the log read
    // as if the body were still standing in the lava.
    if (!fired || !world_.alive(actor)) {
        if (landed) *landed = false;
        return {};
    }
    // The hit's own requirement, which `fire` below has always checked
    // and this path never did. It is how a hit that comes round again
    // and again says how often it may land:
    // `Tank_AbsorptionField_EnterHit` asks
    // `GetEffectCount(GetTarget(), <ICD group>) == 0` and applies that
    // ICD along with the shield, so a field that ticks every second
    // shields once every ten. Unchecked, everyone standing in it was
    // handed a fresh full shield every tick (reported live 2026-09-19).
    // Not asked again when whoever opened the chain asked it for both
    // halves of the hit (`Chain::requirement_passed`).
    if (!asked && !passes(fired->requirement, actor, now, hit_name, chain.use)) {
        spdlog::debug("[Combat] {} does not land here: its own requirement", hit_name);
        if (landed) *landed = false;
        return {};
    }
    if (landed) *landed = true;
    // Landed: counted, for what its effects ask (`GetAbilityHitCount`, playtest 0463921d).
    const CountedLanding counted(chain, fired->id);
    bind_hit_terms(*fired, actor, now, chain);
    move_stats(*fired, actor, now, chain.use, chain.event, &owner_key, chain.reaction, paid_stat,
               chain.gain_source, chain.gain_source_type, &chain.hit_terms);
    // And what it takes off (`remove_after_hit`, below), before what it
    // applies: `Rogue_AdvantageRemove` is an ability's hit, not an
    // effect's, and reached only through here (`walk_recursion` ->
    // `land_effects` -> `land` -> `apply_hit`) -- without this nothing
    // ever took Rogue_Advantage off the actor it landed on (round 3,
    // verify:stab-advantage, "a third server defect"). Ahead of the
    // `effects` loop below rather than after it: a hit that both
    // applies and removes the same record -- `Mage_Hoarfrost` chills
    // and removes `Status_Chilled` in the same breath, the same shape
    // as `Ranger_EnhanceArmament_*_Apply`, `Summoner_Summon_Spirit*_Hit`
    // and `Mage_Amplification_ElementalEquilibrium_Hit` -- only does
    // something in this order: what stood is taken off, then the fresh
    // one goes on. After the loop, this hit would take back off what it
    // had just put on (round 3, three-way review). Under requirements-first
    // the removal waits until every application has been asked, below.
    std::vector<EffectDamage> dealt;
    const bool evaluate_requirements_first = requirements_first_
        || (fired->effects.size() > 1
            && (fired->name == "Rogue_Lacerate" || fired->name == "Rogue_Lacerate_AOE"
                || fired->name == "Ranger_AirStrike_AoE"))
        || switches_what_it_removes(*fired);
    if (evaluate_requirements_first) {
        // Every application asked first, against the target as it stands
        // before any of them (`RequirementsFirst`); the ones that passed go
        // on without being asked again, after an earlier one has changed
        // the answer. Rogue_Lacerate and Rogue_Lacerate_AOE carry an either/or
        // pair (Effect 0: Status_Bleeding when unbled; Effect 1: Status_Hemorrhage
        // when already bleeding): without requirements-first evaluation, strike 1
        // applies Bleeding first and then immediately satisfies Hemorrhage's
        // condition on the same strike.
        std::vector<aoc::abilities::AppliedEffect> passed;
        for (const auto& applied : fired->effects) {
            const auto* record = records_.find(applied.effect);
            if (!passes(applied.requirement, actor, now, applied.effect, chain.use, record ? &record->tags : nullptr,
                        nullptr, nullptr, &chain.hit_terms)) {
                spdlog::debug("[Combat] {}'s {} is not for actor {:#x} as it stood", hit_name, applied.effect, actor);
                continue;
            }
            passed.push_back(applied);
            passed.back().requirement.clear();
        }
        // The removal goes after the asking, so "as it stood" is before the
        // hit's own removal too: Ranger_AirStrike_AoE roots a snared target
        // ("GetEffectCountByTag(GetTarget(), \"Debuff.Snared\") > 0") and
        // takes up to 3 snares off (CacheDB, #1232) -- removed first, the
        // root was refused and the snare went on instead.
        remove_after_hit(*fired, actor, now, chain.use);
        const bool saved_taunts = chain.applying_hit_taunts;
        chain.applying_hit_taunts = hit_carries_threat_terms(*fired);
        for (const auto& applied : passed) {
            auto from = put_on(applied, owner_key, actor, now, from_ability, chain);
            dealt.insert(dealt.end(), from.begin(), from.end());
        }
        chain.applying_hit_taunts = saved_taunts;
    } else {
        remove_after_hit(*fired, actor, now, chain.use);
        const bool saved_taunts = chain.applying_hit_taunts;
        chain.applying_hit_taunts = hit_carries_threat_terms(*fired);
        for (const auto& applied : fired->effects) {
            auto from = put_on(applied, owner_key, actor, now, from_ability, chain);
            dealt.insert(dealt.end(), from.begin(), from.end());
        }
        chain.applying_hit_taunts = saved_taunts;
    }
    // Then what it changes of effects already standing, as `fire` does
    // for an effect's own hits: `Summoner_MassAffliction` is an
    // ability's hit and carries one.
    for (const auto& name : fired->modifies) modify(name, actor, now, chain);
    // And of cooldowns running on whom it landed: Hex's detonation lands
    // `Summoner_Hex_Reset` here on the caster, the mark's Lethal reaction
    // `Summoner_Hex_KillReset` (R3-5).
    modify_cooldowns(*fired, actor, now, chain);
    if (allow_flat_health) move_flat_health(*fired, actor, now, owner_key, from_ability, chain);
    spend_amplification(owner_key, hit_name, now, from_ability, chain);
    return dealt;
}

void EffectEngine::spend_amplification(const std::string& owner_key, const std::string& hit_name,
                                       Clock::time_point now, uint64_t from_ability, Chain& chain) {
    // An Amplified Explosion takes every Amplification stack off its
    // caster (`Mage_Amplification_FullRemove` removes the four
    // Amplification effects, max_removed 5). Read from the card's tooltip,
    // not the export: no recursion, apply list or reaction names
    // FullRemove (design/effect-records.json), and the ability is in no
    // skill tree (docs/abilities.md, "Of the Mage's seven current ones").
    if (hit_name.rfind("Mage_AmplifiedExplosion_", 0) != 0 || !hit_name.ends_with("_Hit")) return;
    const uint64_t caster = sink_.actor_of(owner_key);
    if (!caster || !world_.alive(caster)) return;
    // FullRemove asks its own requirement: whatever the explosion's caller
    // asked, it asked for the explosion (`land`'s killing blow).
    chain.requirement_passed = false;
    apply_hit(owner_key, "Mage_Amplification_FullRemove", caster, now, from_ability, chain);
}

bool EffectEngine::land(const std::string& owner_key,
          const std::optional<aoc::world::CharacterSnapshot>& caster, uint64_t actor,
          uint64_t ability, uint64_t hit_record, float charge, bool target_is_source,
          bool requirement_passed, uint64_t caster_actor,
          bool killed_by_this_hit,
          const std::function<bool(uint64_t)>& ability_puts_on_self,
          const std::vector<std::pair<uint64_t, double>>& kept_terms) {
    return land(owner_key, caster, actor, ability, hit_record, charge, target_is_source,
         requirement_passed, caster_actor, killed_by_this_hit, ability_puts_on_self,
         kept_terms, Placement{});
}

bool EffectEngine::land(const std::string& owner_key,
          const std::optional<aoc::world::CharacterSnapshot>& caster, uint64_t actor,
          uint64_t ability, uint64_t hit_record, float charge, bool target_is_source,
          bool requirement_passed, uint64_t caster_actor,
          bool killed_by_this_hit,
          const std::function<bool(uint64_t)>& ability_puts_on_self,
          const std::vector<std::pair<uint64_t, double>>& kept_terms,
          const Placement& placed) {
    const auto* fired = records_.hit_by_id(hit_record);
    if (!fired) return false;
    const auto now = placed.now ? *placed.now : aoc::world::EffectClock::now();
    std::optional<aoc::world::EffectUse> use;
    if (caster) {
        use = use_of(*caster, charge, target_is_source);
        use->owner_key = owner_key;
        if (caster_actor) use->target_is_instigator = actor == caster_actor;
        use->consumed_ability = ability;
        use->caster_at = placed.caster_at;
        use->target_at = placed.target_at;
        use->target_facing_deg = placed.target_facing_deg;
        use->target_candidate = placed.target_as;
        use->pvp_force = placed.pvp_force;
        use->reviewed_item_hit = placed.reviewed_item_hit;
        use->source_view = placed.source_view;
        if (abilities_)
            use->reviewed_item_hit = aoc::combat::reviewed_item_hit(abilities_->find(ability));
    }
    Chain chain;
    chain.use = use ? &*use : nullptr;
    chain.requirement_passed = requirement_passed;
    chain.allow_flat_health = placed.allow_flat_health;
    chain.kept_terms = kept_terms;
    chain.gain_source = placed.gain_source ? placed.gain_source : ability;
    chain.gain_source_type = placed.gain_source ? placed.gain_source_type : 0;
    // A landing on the caster does not put on again what the press already
    // holds on their own sheet: `Rogue_Stealth_Apply`, Stealth's key 1 at
    // 0.16 s, names `Rogue_Stealth`, which the press put on -- two Stealth
    // buffs on the bar (Rogue round 1). Its other effect, `Rogue_Advantage`,
    // the press skips (`skipped_at_the_press`), so the landing still puts it
    // on; and so does a dance's shield, whose press copy stands down for its
    // own key (`press_entry_landed_by_own_key`). Asked of the sheet, not of
    // the ability's list, for exactly that reason.
    if (caster_actor && actor == caster_actor)
        if (const auto view = world_.view(actor))
            chain.admits = [held = *view](const aoc::abilities::EffectRecord& record) {
                return !held.holds_on_sheet(record.id);
            };
    bool hit_landed = false;
    if (killed_by_this_hit) {
        hit_landed = requirement_passed
                   || passes(fired->requirement, actor, now, fired->name, chain.use);
        // Nothing of the hit is applied to the dead, but what it spends of
        // its caster is spent all the same (`apply_hit` does it for a hit
        // that does not kill).
        if (hit_landed) spend_amplification(owner_key, fired->name, now, ability, chain);
    } else {
        sink_.effect_dealt(owner_key, actor,
                           apply_hit(owner_key, fired->name, actor, now, ability, chain, &hit_landed),
                           ability);
    }
    if (caster_actor && hit_landed)
        apply_self_effects(*fired, owner_key, caster_actor, ability, now, chain.use, ability_puts_on_self);
    return hit_landed;
}

bool EffectEngine::launch_friendly_hit(const std::string& owner_key, const aoc::world::CharacterSnapshot& caster,
                                       uint64_t self, uint64_t ability, uint64_t launch_id,
                                       const std::string& targeting, float charge, const Placement& placed) {
    const auto* launch = records_.hit_by_id(launch_id);
    if (!self || !launch || launch->projectiles.empty() || !projectile_hits_) return false;
    auto use = use_of(caster, charge, true);
    use.owner_key = owner_key;
    use.consumed_ability = ability;
    use.caster_at = placed.caster_at;
    use.pvp_force = placed.pvp_force;
    Chain chain;
    chain.use = &use;
    chain.gain_source = ability;
    chain.gain_source_type = aoc::abilities::kAbilityRecordType;
    chain.confirmation_source = EffectHitSource{aoc::abilities::kAbilityRecordType, ability, true, false};
    launch_to_friends(owner_key, *launch, targeting, self, aoc::world::EffectClock::now(), ability, caster, chain);
    return true;
}

void EffectEngine::heal_item_landing(const std::string& owner_key, const aoc::world::CharacterSnapshot& caster,
                                     uint64_t actor, uint64_t ability, uint64_t hit_record) {
    const auto* fired = records_.hit_by_id(hit_record);
    if (!fired) return;
    const auto now = aoc::world::EffectClock::now();
    auto use = use_of(caster, 1.0f, true);
    use.owner_key = owner_key;
    use.consumed_ability = ability;
    if (!passes(fired->requirement, actor, now, fired->name, &use)) return;
    const auto critical = native_heal_critical(*fired, actor, use, now);
    for (const auto* magnitude : records_.moved_by(fired->name)) {
        if (magnitude->stat != "Health" || !magnitude->heals()) continue;
        restore_heal(*fired, *magnitude, heal_coefficient(*magnitude, actor, use, now), actor, now, &use,
                     owner_key, ability, nullptr, 0, nullptr, critical);
    }
}

std::vector<std::pair<uint64_t, double>> EffectEngine::terms_kept_beyond(
    const std::string& owner_key, const std::optional<aoc::world::CharacterSnapshot>& caster,
    const aoc::abilities::EffectHit& fired, uint64_t actor, float charge) {
    std::vector<std::pair<uint64_t, double>> kept;
    const auto now = aoc::world::EffectClock::now();
    std::optional<aoc::world::EffectUse> use;
    if (caster) { use = use_of(*caster, charge, false); use->owner_key = owner_key; }
    const auto* in_use = use ? &*use : nullptr;
    for (const auto& term : fired.input_terms) {
        if (!term.keep_beyond_scope) continue;
        if (term.optional && !passes(term.filter, actor, now, fired.name, in_use)) continue;
        if (const auto value = number_of(term.value, actor, now, fired.name, in_use))
            kept.emplace_back(term.term_id, *value);
    }
    return kept;
}

std::vector<aoc::world::threat::BoundTerm> EffectEngine::threat_terms(
    const std::string& owner_key, const std::optional<aoc::world::CharacterSnapshot>& caster,
    const aoc::abilities::EffectHit& fired, uint64_t actor) {
    namespace threat = aoc::world::threat;
    std::vector<threat::BoundTerm> bound;
    const auto now = aoc::world::EffectClock::now();
    std::optional<aoc::world::EffectUse> use;
    if (caster) { use = use_of(*caster, 1.0f, false); use->owner_key = owner_key; }
    const auto* in_use = use ? &*use : nullptr;
    const bool damage_tagged = aoc::abilities::has_tag(fired.tags, "Element.Physical")
        || aoc::abilities::has_tag(fired.tags, "Element.Magical");
    for (const auto& term : fired.input_terms) {
        const auto which = threat::term_of(term.term_id);
        if (!which) continue;
        if (term.optional && !passes(term.filter, actor, now, fired.name, in_use)) continue;
        std::optional<double> value;
        if (design_ && in_use && damage_tagged
            && (term.value.find("EvalFormula") != std::string::npos || term.value.find("EvalF(") != std::string::npos)) {
            if (auto view = world_.view(actor)) {
                if (const auto current = sink_.native_damage_alignments(actor)) view->alignments = *current;
                if (const auto current = sink_.native_damage_target_use(actor); current && current->caster_stat) {
                    view->stat = [current = *current, design = design_](const std::string& name) {
                        const auto* definition = design->definition_named(name);
                        return definition ? current.caster_stat(definition->id).value_or(0.0f) : 0.0f;
                    };
                }
                aoc::world::ReactionEvent event;
                event.hit_record = fired.id;
                event.hit_name = fired.name;
                event.tags = fired.tags;
                try {
                    aoc::combat::NativeDamageContext context(*view, *design_, now, *in_use, event, this,
                        relationships_, nullptr, aoc::combat::DamageContextMode::Tagged);
                    context.set_clock_epoch(started_);
                    const double evaluated = aoc::stats::evaluate(term.value, context);
                    if (std::isfinite(evaluated)) value = evaluated;
                } catch (...) {
                }
            }
        }
        if (!value) value = number_of(term.value, actor, now, fired.name, in_use);
        if (value) bound.push_back({*which, threat::merge_of(term.merge), *value});
    }
    return bound;
}

void EffectEngine::land_from_creature(const CreatureLanding& in) {
    const auto* fired = records_.hit_by_id(in.hit);
    if (!fired || !in.use) return;
    const auto now = aoc::world::EffectClock::now();
    Chain chain;
    chain.use = in.use;
    chain.admits = in.admits;
    chain.requirement_passed = in.requirement_passed;
    bool landed = false;
    auto dealt = apply_hit(in.owner_key, fired->name, in.actor, now, in.ability, chain, &landed);
    if (!dealt.empty()) sink_.effect_dealt(in.owner_key, in.actor, dealt, in.ability);
    if (!landed) return;
    // What it fires in turn, on the same target: the source of a recursive
    // hit is the actor the previous hit struck (`EffectUse::target_is_source`).
    // Each its own chain, so an effect two of them apply goes on for each,
    // and each its own requirement.
    auto spread = *in.use;
    spread.target_is_source = true;
    constexpr int kDeepest = 3;
    constexpr uint8_t kEnemy = 2;
    std::vector<uint64_t> walked{fired->id};
    std::function<void(const aoc::abilities::EffectHit&, int)> walk = [&](const aoc::abilities::EffectHit& hit,
                                                                         int depth) {
        for (const auto& link : hit.recursive) {
            const auto* next = link.hit_id ? records_.hit_by_id(link.hit_id) : nullptr;
            if (!next && !link.hit.empty()) next = records_.hit(link.hit);
            if (!next || !world_.alive(in.actor)) continue;
            // Some recursive enemy child hits leave ApplicableTargets = 0 to inherit
            // the parent hit's enemy mask (e.g., GoblinShaman_FireBombProjectile_Hit
            // -> GoblinShaman_FireBombProjectileImpactGroundTrace_Hit -> Generic_Burn_Effect,
            // matching NpcAttackCatalog::resolve_shot).
            if (!(next->targets & kEnemy) && !(next->targets == 0 && (hit.targets & kEnemy))) continue;
            if (std::find(walked.begin(), walked.end(), next->id) != walked.end()) continue;
            walked.push_back(next->id);
            Chain inner;
            inner.use = &spread;
            inner.admits = in.admits;
            bool through = false;
            auto more = apply_hit(in.owner_key, next->name, in.actor, now, in.ability, inner, &through);
            if (!more.empty()) sink_.effect_dealt(in.owner_key, in.actor, more, in.ability);
            if (through && depth < kDeepest) walk(*next, depth + 1);
        }
    };
    if (in.recursive) walk(*fired, 1);
    if (in.self_effects && in.creature)
        apply_self_effects(*fired, in.owner_key, in.creature, in.ability, now, in.use, {});
}

void EffectEngine::expire(Clock::time_point now) {
    const auto gone = world_.expired(now);
    // Whatever they were holding down comes back up. A while-it-lasts
    // change that is never undone is a permanent one.
    //
    // Every lowering first, then every raise. Everything here is
    // already off the combatant, so an effect running out in this same
    // pass no longer holds its stat down where `give_back` looks: a
    // snare (-0.5) and a sprint (+0.2) that end on the same tick, the
    // sprint taken back first, would floor -0.3 - 0.2 at zero, and the
    // snare's +0.5 would then leave the combatant faster than before
    // either went on (test_effect_engine).
    for (const auto& [actor, effect] : gone)
        for (const auto& [stat, amount] : effect.moved)
            if (amount < 0) give_back(actor, stat, amount);
    for (const auto& [actor, effect] : gone)
        for (const auto& [stat, amount] : effect.moved)
            if (amount > 0) give_back(actor, stat, amount);
    // Retail's own reason list, then `end` (doc comment above), for every
    // living entry in the pass -- both together, ahead of the hide loop
    // below, rather than interleaved with it entry by entry: what either
    // puts on has to already be standing before *any* entry in this same
    // pass is hidden and a watcher's crowd-control state recomputed, not
    // only before its own entry's hide (`test_effect_engine`, "two entries
    // in one pass").
    //
    // Only a clock that simply ran out (`RemovalReason::Expired`, the
    // default, world/status_effects.h) is still unresolved by the time it
    // gets here: `take_off` fires a `Removed` entry's own `remove` and
    // `end` synchronously, right where it takes the entry off, before this
    // pass ever sees it (`take_off`, below) -- so this loop fires `expire`
    // (and `remove` too, for a used-up shield or an effect whose `remove`
    // list renews it: see below),
    // and skips an entry whose reason says otherwise rather than firing
    // its list again, late (`Status_BurningAura`'s own dispel used
    // to reach a different player's fresh burn this way; found in review,
    // `test_effect_engine`). `Consumed` and `NoApplyHits` never reach here
    // either, for the same reason `Removed` no longer does: nothing that
    // leaves an entry for `world_.expired` to reap sets them without having
    // already fired for it -- effect costs (`Consumed`) are not priced by
    // this server, and `NoApplyHits` belongs to `put_on`'s own stacking
    // replacements, which take an entry off directly and fire there, not
    // through here (below).
    //
    // `world_.alive` is read again before `end`: the reason list just
    // fired can itself kill (`Summoner_Hex_Detonate`), and what it deals on
    // the way out is landed like anything else -- `Status_BurningStatReCalc`
    // applies `Status_BurningStat` on its own expiry, which is exactly
    // where a burn's every-second damage comes from. A corpse's entry --
    // dead before its own clock ran out, reaped here the same as a timeout
    // -- fires neither list, and is only hidden, below. `fire_list` is not
    // a no-op even on an empty list (found in review; test_effect_engine,
    // Magma Field's own burn), so both calls stay guarded.
    for (const auto& [actor, effect] : gone) {
        const auto* record = records_.find(effect.name);
        if (!record) continue;
        if (effect.removal_reason != aoc::world::RemovalReason::Expired) continue;
        if (!world_.alive(actor)) {
            // A corpse's effects normally fire neither expire nor end lists, EXCEPT hits whose design data
            // explicitly targets dead life states (e.g. Ranger_MarkOfThe*_Expire has applicable_life_states=3
            // so killing a marked target returns the Ranger's Hunt + Empowered and lifts HuntLockout).
            std::vector<std::string> dead_hits;
            const auto add_dead_eligible = [&](const std::vector<std::string>& list) {
                for (const auto& name : list) {
                    const auto* hit = records_.hit(name);
                    if (!hit || !hit->life_states || !(*hit->life_states & aoc::world::applicable_life_state::kDead))
                        continue;
                    if (std::find(dead_hits.begin(), dead_hits.end(), name) == dead_hits.end())
                        dead_hits.push_back(name);
                }
            };
            if (const auto* list = reason_hits(*record, effect.removal_reason)) add_dead_eligible(*list);
            add_dead_eligible(record->end);
            if (!dead_hits.empty()) fire_list(dead_hits, actor, effect, now);
            continue;
        }
        // A list's hits put their EffectsAppliedToSelf on the effect's instigator as a removal's do
        // (`list_self_effects`): SklaRisha_SubmergeCountdown_Effect's end hit stands her SubmergeTrigger,
        // the Fire Skeleton's expiring buffs stand their next (#1805).
        if (const auto* list = reason_hits(*record, effect.removal_reason); list && !list->empty()) {
            fire_list(*list, actor, effect, now);
            if (world_.alive(actor)) list_self_effects(*list, actor, effect, now);
        }
        // A used-up shield (`Character::spend_status_shields`) has its clock set to now and is reaped here, but it was
        // taken off before its time: its `remove` list fires as well (`fire_removed`), unless the list just fired killed.
        // A clock that simply ran out fires no `remove` list: retail's TickEffects takes it off with Reason 0,
        // Expired (protocol notes, protocol-ref), for which RemoveEffectStacks collects `expire` alone
        // (protocol-ref, protocol-ref). One exception is this server's reading, not retail's: an effect whose
        // `remove` list puts it on again (`renews_itself`) fires that list here too. `Tank_DelayPain_Rolling` is the
        // one such record: its `Tank_DelayPain_RollingHit` deals a share of DelayedDamage and stands it up for the
        // next second, and without this Delay Pain would never deal what it delayed. How retail rolls it is open
        // (docs/open-defects.md, "Delay Pain's rolling loop"; test_tank_delay_pain, case 7).
        if ((effect.removed || renews_itself(records_, *record)) && world_.alive(actor))
            fire_removed(*record, actor, effect, now);
        if (!record->end.empty() && world_.alive(actor)) {
            fire_list(record->end, actor, effect, now);
            if (world_.alive(actor)) list_self_effects(record->end, actor, effect, now);
        }
        if (world_.alive(actor)) end_dependants(actor, *record, now);
    }
    for (const auto& [actor, effect] : gone) {
        const auto* record = records_.find(effect.name);
        spdlog::debug("[Combat] {} runs out on actor {:#x}", effect.name, actor);
        // How long it actually stood against how long its own record said
        // it would: `effect.expires` is unset for a `take_off` (a revoke,
        // a removal), which has no expectation to measure against.
        {
            const double measured = std::chrono::duration<double>(now - effect.applied).count();
            const double expected = effect.expires.time_since_epoch().count()
                ? std::chrono::duration<double>(effect.expires - effect.applied).count() : measured;
            spdlog::debug("[Timing] {} expired after {:.2f}s (expected {:.2f}s)", effect.name,
                          measured, expected);
        }
        if (record && !effect.removal_completed) sink_.effect_hidden(actor, effect);
    }
}

void EffectEngine::fire_removed(const aoc::abilities::EffectRecord& record, uint64_t actor,
                                const aoc::world::NpcEffect& effect, Clock::time_point now) {
    // A hit the expire list names too has just fired: not twice.
    std::vector<std::string> hits;
    std::string named;
    for (const auto& name : record.remove)
        if (std::find(record.expire.begin(), record.expire.end(), name) == record.expire.end()) {
            hits.push_back(name);
            named += (named.empty() ? "" : ", ") + name;
        }
    if (hits.empty()) return;
    spdlog::info("[Combat] {} came off actor {:#x} before its time: {} fire", record.name, actor, named);
    fire_list(hits, actor, effect, now);
    list_self_effects(hits, actor, effect, now);
}

void EffectEngine::list_self_effects(const std::vector<std::string>& hits, uint64_t actor,
                                     const aoc::world::NpcEffect& effect, Clock::time_point now) {
    const auto caster_actor = sink_.actor_of(effect.instigator);
    if (!caster_actor) return;
    const auto caster = sink_.caster(effect.instigator);
    std::optional<aoc::world::EffectUse> use;
    if (caster) {
        use = use_of(*caster, effect.charge, false);
        use->owner_key = effect.instigator;
        if (abilities_)
            use->reviewed_item_hit = aoc::combat::reviewed_item_hit(abilities_->find(effect.source_ability));
    }
    else use = sink_.use_for(effect.instigator);
    if (use) use->pvp_force = effect.pvp_force;
    for (const auto& name : hits) {
        const auto* fired = records_.hit(name);
        if (!fired || fired->self_effects.empty()
            || !passes(fired->requirement, actor, now, name, use ? &*use : nullptr))
            continue;
        apply_self_effects(*fired, effect.instigator, caster_actor, effect.source_ability, now,
                           use ? &*use : nullptr, {});
    }
}

void EffectEngine::tick(Clock::time_point now) {
    for (const auto& [actor, effect] : world_.due_ticks(now)) {
        const auto* record = records_.find(effect.name);
        if (!record) continue;
        // No fixed count of ticks here -- an effect ticks until it runs
        // out, not a set number of times -- so this is `tick_text`'s own
        // "no count" shape: this tick's own index and the moment against
        // the effect's own clock, nothing else.
        std::optional<double> since_previous;
        if (effect.last_tick.time_since_epoch().count())
            since_previous = std::chrono::duration<double>(now - effect.last_tick).count();
        spdlog::debug("[Timing] {} {}", effect.name,
                      aoc::abilities::tick_text(effect.ticks, 0, since_previous, effect.tick_seconds));
        fire_list(record->tick, actor, effect, now, true);
    }
}

aoc::world::EffectUse EffectEngine::use_of(const aoc::world::CharacterSnapshot& state, float charge,
                             bool target_is_source) const {
    aoc::world::EffectUse use;
    if (!state.identity.id.empty()) {
        use.owner_key = sink_.owner_key_for_character(state.identity.id);
        if (use.owner_key) use.caster_in_combat = sink_.caster_in_combat(*use.owner_key);
    }
    use.caster_health_history = &state.health_history;
    use.caster_item_tags = sink_.item_gameplay_tags(state);
    use.caster_stat = [this, &state](uint64_t stat) -> std::optional<float> {
        // The three vitals are pools, not sheet stats. The sheet carries
        // their maxima and the snapshot their current values, so a lookup
        // that only read the sheet answered "nothing" for current Stamina
        // -- and an activation requirement that reads one was refused
        // whatever the bar said. `General_Sprint` and `General_Guard` both
        // require `GetStat(GetSource(), Stamina) >= 1.0`, and both were
        // refused with the stamina bar full from the day those
        // requirements were honoured (2026-09-17) until this was found
        // live on 2026-09-22.
        if (stat == aoc::world::kHealthStat) return state.health.current;
        if (stat == aoc::world::kManaStat) return state.mana.current;
        if (stat == aoc::world::kStaminaStat) return state.stamina.current;
        // And their maxima, which the sheet does not carry either: all six
        // vitals are left out of `sheet_stats` (`Character::refresh_sheet`,
        // `kVitalStatIds`), because they replicate from the pools. So
        // `Tank_AbsorptionField_Shield`, `GetStat(GetInstigator(),
        // MaxHealth) * 0.15`, came to nothing through here -- a shield of
        // zero for whoever the field put it on -- while the same record
        // cast on the Tank through the character's own sheet came to 15%.
        if (stat == aoc::world::kMaxHealthStat) return state.health.maximum;
        if (stat == aoc::world::kMaxManaStat) return state.mana.maximum;
        if (stat == aoc::world::kMaxStaminaStat) return state.stamina.maximum;
        const auto it = std::find_if(state.sheet_stats.begin(), state.sheet_stats.end(),
                                     [&](const auto& value) { return value.stat_id == stat; });
        if (it != state.sheet_stats.end()) return static_cast<float>(it->value);
        for (const auto& value : state.hidden_combat_stats)
            if (value.stat_id == stat) return value.value;
        if (design_) {
            if (const auto def = design_->definition(stat)) {
                const auto effect_it = state.effect_stats.find(def->name);
                if (effect_it != state.effect_stats.end()) return effect_it->second;
            }
        }
        return std::nullopt;
    };
    use.skill_purchased = [this, &state](uint64_t tree, uint64_t skill) {
        return skill_purchased(state, tree, skill);
    };
    use.skill_purchased_for = [this](const std::string& owner_key, uint64_t tree,
                                    uint64_t skill) -> std::optional<bool> {
        const auto owner = sink_.caster(owner_key);
        return owner ? std::optional<bool>(skill_purchased(*owner, tree, skill)) : std::nullopt;
    };
    // `GetCurrentWeaponSkilltree(GetInstigator())`: the tree of the weapon
    // skill line this caster's client was last told, 0 while none.
    use.caster_weapon_tree = state.weapon_skill_tree;
    use.charge = charge;
    use.caster_level = state.identity.level;
    if (const auto number = aoc::world::archetype_number(state.identity.class_name))
        use.caster_archetype = static_cast<int>(number);
    use.caster_xp_debt_ratio = state.experience_debt_ratio;
    if (const auto& profile = records_.experience_debt_profile())
        use.caster_xp_debt_dampening = 1.0 - state.experience_debt_ratio * profile->dampening_rate;
    use.target_is_source = target_is_source;
    // IsNeutral reads the same pair rule for every class; each record decides whether it asks that question.
    if (sink_.provides_pair_permissions())
        use.permissions_for = [this, character = state.identity.id](uint64_t target, bool reverse,
                                                                    std::optional<bool> force) {
            return sink_.pair_permissions(character, target, reverse, force);
        };
    // Every caster here is a character, and every character carries the
    // same alignments (`set_relationships`).
    use.caster_alignments = player_alignments_;
    // What `GetEffectCount(GetInstigator(), ...)` reads
    // (world/npc_effect_context.h, `EffectContext::effects_of`): the
    // caster's own status effects, not whichever actor an expression is
    // evaluated against. The snapshot outlives the use, same as the
    // sheet above.
    use.caster_effects = &state.status_effects;
    // The other half of the same count: the caster's per-press effects
    // (`EffectUse::caster_press_effects`, world/npc_effect_context.h),
    // which `status_effects` above never carries. The snapshot outlives
    // the use, same as `caster_effects`.
    use.caster_press_effects = &state.press_effect_ids;
    // (playtest 5fa4947f) What the caster's consumables were cast from: the
    // ability's own item, or the one consumed last when the use names no
    // ability (`EffectUse::consumed_item_stat`). The snapshot outlives the use.
    use.consumed_item_stat = [&state](uint64_t ability, uint64_t stat) -> std::optional<float> {
        const aoc::world::ConsumedItem* item = nullptr;
        for (const auto& consumed : state.consumed_items)
            if (!ability || consumed.ability_id == ability) item = &consumed;
        if (!item) return std::nullopt;
        const auto it = item->stats.find(stat);
        // A stat the item's block does not carry is none of it: zero, as
        // the client's GetItemStat answers for a stat an item lacks.
        return it == item->stats.end() ? 0.0f : it->second;
    };
    return use;
}

void EffectEngine::set_relationships(const aoc::world::RelationshipCatalog* relationships,
                       std::optional<std::vector<uint64_t>> player_alignments) {
    relationships_ = relationships;
    player_alignments_ = std::move(player_alignments);
}

bool EffectEngine::skill_purchased(const aoc::world::CharacterSnapshot& state, uint64_t tree,
                                   uint64_t skill) const {
    // No tree has nothing bought in it: retail answers false for a tree
    // record it cannot find, which is what an empty
    // `GetCurrentWeaponSkilltree` hands it (docs/abilities.md, "A finisher
    // passive answers the Deadly Finisher, from its own weapon's tree").
    if (!tree) return false;
    std::vector<uint64_t> ranks;
    for (const auto& purchase : state.skills)
        if (purchase.tree == tree) ranks.push_back(purchase.rank);
    return aoc::world::skill_purchased(ranks, skill,
                                       [this](uint64_t rank) { return skills_.skill_of_rank(rank); });
}

std::optional<double> EffectEngine::number_of(const std::string& source, uint64_t actor,
                                Clock::time_point now, const std::string& what,
                                const aoc::world::EffectUse* use,
                                const std::vector<std::string>* tags,
                                const aoc::world::ReactionEvent* event,
                                const aoc::world::StatusEffect* entry,
                                const std::vector<std::pair<uint64_t, double>>* hit_terms,
                                bool removal_filter, bool damage_mod_as_power,
                                const aoc::abilities::EffectRecord* incoming_progress,
                                const aoc::abilities::CrowdControlRecordCatalog* application_controls,
                                std::optional<bool> incoming_snare,
                                const aoc::world::ReactionEvent* current_hit) const {
    if (source.empty()) return std::nullopt;
    const auto view = world_.view(actor);
    if (!view) return std::nullopt;
    std::optional<aoc::world::EffectUse> pair_use;
    if (use && (use->permissions_for || (use->creature_caster && !use->skill_purchased_for)
                || (!use->target_is_instigator && use->owner_key)
                || !use->caster_at || !use->target_at)) {
        pair_use = *use;
        if (pair_use->creature_caster && !pair_use->skill_purchased_for)
            pair_use->skill_purchased_for = [this](const std::string& key, uint64_t tree,
                                                   uint64_t skill) -> std::optional<bool> {
                if (const auto donor = sink_.caster(key)) return skill_purchased(*donor, tree, skill);
                const auto donor = sink_.use_for(key);
                if (donor && donor->creature_caster && donor->skill_purchased)
                    return donor->skill_purchased(tree, skill);
                return std::nullopt;
            };
        if (use->permissions_for) pair_use->permission_target_actor = actor;
        if (pair_use->owner_key)
            if (const auto caster = sink_.actor_of(*pair_use->owner_key)) {
                // Activation is evaluated on the caster, but GetTarget()
                // still names its selection rather than that evaluation actor.
                if (!pair_use->activation && !pair_use->target_is_instigator)
                    pair_use->target_is_instigator = caster == actor;
                if (!pair_use->caster_at) pair_use->caster_at = sink_.position_of(caster);
            }
        // Protect's periodic BadHit/GoodHit range checks use where both
        // actors stand on this tick. Preserve an explicit landing placement.
        // See docs/tank-fixes.md.
        if (!pair_use->target_at) pair_use->target_at = sink_.position_of(actor);
        use = &*pair_use;
    }
    try {
        aoc::world::EffectContext context(*view, design_, now, use, tags, this, event, relationships_,
                                          hit_terms);
        if (roll_override_) context.set_roll_override(*roll_override_);
        if (current_hit) context.set_native_hit_in_progress(current_hit);
        const auto* expression_hit = current_hit ? current_hit : event;
        if (expression_hit && expression_hit->native_hit)
            context.set_native_hit_actors(use && use->owner_key ? sink_.actor_of(*use->owner_key)
                    : expression_hit->native_hit->instigator_actor,
                expression_hit->native_source_actor ? expression_hit->native_source_actor
                    : expression_hit->native_hit->source_actor, actor);
        context.set_clock_epoch(started_);
        if (entry) context.set_instance(entry);
        if (incoming_progress)
            context.set_application_context(incoming_progress, &records_, application_controls, incoming_snare);
        if (removal_filter) context.set_removal_filter(true);
        if (damage_mod_as_power) context.set_damage_mod_as_power(true);
        return aoc::stats::evaluate(source, context);
    } catch (const std::exception& ex) {
        spdlog::debug("[Combat] {} could not be evaluated: {}", what, ex.what());
        return std::nullopt;
    }
}

std::optional<double> EffectEngine::activation_of(const std::string& requirement, uint64_t actor,
                                    const aoc::world::CharacterSnapshot& state,
                                    std::optional<aoc::world::Selection> selection,
                                    std::optional<std::array<double, 3>> caster_at,
                                    Clock::time_point now, const std::string& what,
                                    std::optional<bool> caster_moving,
                                    std::optional<bool> caster_in_combat,
                                    std::optional<double> caster_seconds_since_projectile_fire,
                                    std::optional<uint64_t> caster_last_ability,
                                    std::optional<uint64_t> caster_using_ability,
                                    const std::function<void(aoc::world::EffectUse&)>& fill) const {
    const bool nothing_selected = !selection;
    auto use = use_of(state, 1.0f, true);
    use.activation = true;
    use.selection = std::move(selection);
    use.caster_at = caster_at;
    use.caster_moving = caster_moving;
    use.caster_in_combat = caster_in_combat;
    use.caster_seconds_since_projectile_fire = caster_seconds_since_projectile_fire;
    use.caster_last_ability = caster_last_ability;
    use.caster_using_ability = caster_using_ability;
    // The rest of what only the caller knows (playtest's `fill_history`).
    if (fill) fill(use);
    const auto value = number_of(requirement, actor, now, what, &use);
    // Said when it is the likely why: the Bard pass final check read only
    // "could not be evaluated" for a Gambit whose `!face` had selected
    // nothing, and `GetStat(GetTarget(), ...)` refuses a missing actor.
    if (!value && nothing_selected && requirement.find("GetTarget()") != std::string::npos)
        spdlog::info("[Combat] {}: nothing is selected, and the requirement reads GetTarget()", what);
    return value;
}

namespace {
// The formula every weapon combo term multiplies by
// (design/stat-formulas.json, `WeaponCombo_SkillTreeCalculation`).
constexpr uint64_t kWeaponTreeFormula = 6064632664996839433ULL;

// The hit a magnitude belongs to, as the event a formula asks about with
// `GetHitInProgress()`: its own tags, and what fired it. The landing's own
// hit when the caller knows it: a magnitude is rarely named after its hit
// (`WeaponCombo_2H_Mace_03` is `WeaponCombo_Mace_2H_Hit3`'s), and one may
// serve several hits with different tags (fix-patterns P153).
aoc::world::ReactionEvent landing_of(const aoc::abilities::EffectRecordCatalog& records,
                                     const aoc::abilities::EffectMagnitude& magnitude, bool by_projectile,
                                     uint64_t hit_id = 0) {
    aoc::world::ReactionEvent event;
    const auto* hit = hit_id ? records.hit_by_id(hit_id) : nullptr;
    if (!hit) hit = records.hit(magnitude.name);
    if (!hit) hit = records.hit_moving(magnitude.name);
    if (hit) {
        event.tags = hit->tags;
        event.hit_record = hit->id;
    }
    event.source_type = by_projectile ? 0x0d982bf662f617afULL : aoc::abilities::kAbilityRecordType;
    return event;
}
}

std::optional<double> EffectEngine::damage_coefficient(const aoc::abilities::EffectMagnitude& magnitude, uint64_t target,
                                         const aoc::world::CharacterSnapshot& caster,
                                         Clock::time_point now, bool by_projectile) const {
    return damage_coefficient(magnitude, target, caster, now, by_projectile, Placement{});
}

std::optional<double> EffectEngine::damage_coefficient(const aoc::abilities::EffectMagnitude& magnitude, uint64_t target,
                                         const aoc::world::CharacterSnapshot& caster,
                                         Clock::time_point now, bool by_projectile,
                                         const Placement& placed) const {
    const auto view = world_.view(target);
    if (!view || !magnitude.damages()) return std::nullopt;
    auto use = use_of(caster, 1.0f, false);
    auto event = landing_of(records_, magnitude, by_projectile);
    if (placed.num_targets) event.num_targets = *placed.num_targets;
    // Nothing counts a use's landings yet, so every landing's
    // coefficient reads as the first: Rogue_Throw's 1.0, or 1.25 with
    // Ricochet, before any bounce falloff (`EffectUse::hit_count`).
    use.hit_count = 0;
    use.caster_at = placed.caster_at;
    use.target_at = placed.target_at;
    use.target_facing_deg = placed.target_facing_deg;
    use.target_candidate = placed.target_as;
    use.pvp_force = placed.pvp_force;
    aoc::world::EffectContext context(*view, design_, now, &use, nullptr, this, &event, relationships_);
    context.set_clock_epoch(started_);
    const auto read = aoc::abilities::damage_mod_coefficient(magnitude, context,
        aoc::abilities::EffectMagnitude::kDamageModFormulaId, "DamageMod", "Base", placed.num_targets.has_value());
    if (!read.value && !read.refused.empty()) spdlog::debug("[Combat] {}", read.refused);
    return read.value;
}

double EffectEngine::weapon_tree_multiplier(const aoc::abilities::EffectMagnitude& magnitude, uint64_t target,
                                            const aoc::world::CharacterSnapshot& caster, Clock::time_point now,
                                            bool by_projectile, uint64_t hit_id) const {
    const auto spelled = ":" + std::to_string(kWeaponTreeFormula) + "$";
    const auto names = [&](const std::string& text) { return text.find(spelled) != std::string::npos; };
    if (!names(magnitude.value) && std::none_of(magnitude.terms.begin(), magnitude.terms.end(), names)) return 1.0;
    const auto view = world_.view(target);
    if (!view) return 1.0;
    auto use = use_of(caster, 1.0f, false);
    const auto event = landing_of(records_, magnitude, by_projectile, hit_id);
    aoc::world::EffectContext context(*view, design_, now, &use, nullptr, this, &event, relationships_);
    context.set_clock_epoch(started_);
    try {
        return aoc::stats::evaluate("EvalFormula($#4547065559311335368:" + std::to_string(kWeaponTreeFormula) + "$)",
                                    context);
    } catch (const std::exception& ex) {
        const auto* hit = hit_id ? records_.hit_by_id(hit_id) : nullptr;
        // One warning per (magnitude, hit); the rest are counted, so a bot swinging all
        // night neither floods the log nor walks its purchases on every failed read.
        static thread_local std::unordered_map<std::string, uint64_t> seen;
        const auto repeats = seen[magnitude.name + "|" + (hit ? hit->name : "unknown")]++;
        if (repeats) {
            if (repeats % 1000 == 0)
                spdlog::warn("[Combat] {}: the weapon tree's multiplier still could not be read for hit {} "
                             "({} times since the first warning)", magnitude.name, hit ? hit->name : "unknown", repeats);
            else
                spdlog::debug("[Combat] {}: the weapon tree's multiplier could not be read (repeat {})",
                              magnitude.name, repeats);
            return 1.0;
        }
        std::string trees;
        for (const auto& purchase : caster.skills) {
            const auto* tree = skills_.find_by_id(purchase.tree);
            if (!tree || !skills_.is_weapon_tree(*tree) || trees.find(tree->name) != std::string::npos) continue;
            trees += (trees.empty() ? "" : ", ") + tree->name;
        }
        spdlog::warn("[Combat] {}: the weapon tree's multiplier could not be read, so the hit deals x1.00 of its base "
                     "(hit {}, weapon tree {}; later repeats are counted, not logged): {}",
                     magnitude.name, hit ? hit->name : "unknown", trees.empty() ? "none bought" : trees, ex.what());
        return 1.0;
    }
}

std::optional<double> EffectEngine::heal_coefficient(const aoc::abilities::EffectMagnitude& magnitude, uint64_t target,
                                       const aoc::world::CharacterSnapshot& caster,
                                       Clock::time_point now, float charge, int hit_count) const {
    auto use = use_of(caster, charge, false);
    use.hit_count = hit_count;
    return heal_coefficient(magnitude, target, use, now);
}

std::optional<double> EffectEngine::heal_coefficient(const aoc::abilities::EffectMagnitude& magnitude, uint64_t target,
                                                     const aoc::world::EffectUse& caster_use, Clock::time_point now,
                                                     const aoc::world::ReactionEvent* event) const {
    const auto view = world_.view(target);
    if (!view || !magnitude.heals()) return std::nullopt;
    auto use = caster_use;
    // Callers without a chain/count are evaluating the initial landing.
    // An explicit bounce index remains the caller's, including zero.
    if (!use.landed_hits) use.hit_count = use.hit_count.value_or(0);
    aoc::world::EffectContext context(*view, design_, now, &use, nullptr, this, event, relationships_);
    // A heal a reaction fires off a real hit carries that hit's native event; its
    // HealingMod reads GetInstigator()/GetTarget() through it, which answer the
    // null actor until named here, as `number_of` and the damage paths do (#1863:
    // Resonant Weapon's Cheerful finisher healed nobody on a real weapon combo).
    if (event && event->native_hit)
        context.set_native_hit_actors(use.owner_key ? sink_.actor_of(*use.owner_key)
                : event->native_hit->instigator_actor,
            event->native_source_actor ? event->native_source_actor : event->native_hit->source_actor, target);
    context.set_clock_epoch(started_);
    const auto read = aoc::abilities::damage_mod_coefficient(magnitude, context,
                                                             aoc::abilities::EffectMagnitude::kHealingModFormulaId,
                                                             "HealingMod", "BV", event != nullptr);
    if (!read.value && !read.refused.empty()) spdlog::debug("[Combat] {}", read.refused);
    return read.value;
}

aoc::combat::HealingCritical EffectEngine::native_heal_critical(const aoc::abilities::EffectHit& hit,
                            uint64_t target, const aoc::world::EffectUse& use, Clock::time_point now,
                            std::optional<uint16_t> random_word) const {
    return native_hit_critical(hit, target, use, now, random_word, true);
}

std::optional<double> EffectEngine::native_damage_amount(const aoc::abilities::EffectMagnitude& magnitude,
                            uint64_t target, const aoc::world::EffectUse& use, Clock::time_point now,
                            const aoc::world::ReactionEvent& event,
                            const aoc::world::ReactionEvent* causal_hit) const {
    auto amount = native_damage_with_terms(magnitude, target, use, now, event, nullptr, causal_hit);
    if (amount && !use.creature_caster) {
        *amount *= aoc::live_rates::factor(aoc::live_rates::Rate::DamagePlayer);
        const bool target_is_player = sink_.is_player_actor(target);
        *amount *= aoc::balance::combat_factor(target_is_player ? aoc::balance::CombatRate::PlayerDamagePvp
                                                                : aoc::balance::CombatRate::PlayerDamagePve);
    }
    return amount;
}

std::optional<double> EffectEngine::native_damage_with_terms(const aoc::abilities::EffectMagnitude& magnitude,
                            uint64_t target, const aoc::world::EffectUse& use, Clock::time_point now,
                            const aoc::world::ReactionEvent& event,
                            const std::vector<std::pair<uint64_t, double>>* prepared,
                            const aoc::world::ReactionEvent* causal_hit) const {
    auto view = world_.view(target);
    if (!view || !design_ || !magnitude.damages() || !use.caster_stat) return std::nullopt;
    if (const auto current = sink_.native_damage_alignments(target)) view->alignments = *current;
    if (const auto current = sink_.native_damage_target_use(target); current && current->caster_stat) {
        view->stat = [current = *current, design = design_](const std::string& name) {
            const auto* definition = design->definition_named(name);
            return definition ? current.caster_stat(definition->id).value_or(0.0f) : 0.0f;
        };
    }
    try {
        std::vector<std::pair<uint64_t, double>> bindings;
        const auto* hit = records_.hit_by_id(event.hit_record);
        const bool item_weapon = hit && hit->critical && hit->critical->uses_item_tags;
        const auto mode = item_weapon ? aoc::combat::DamageContextMode::ItemAware
                                     : aoc::combat::DamageContextMode::Tagged;
        const auto hit_mult = reactions_ ? aoc::combat::instigator_hit_mod_damage_multiplier(*reactions_, *design_,
            use, *view, use.owner_key ? sink_.actor_of(*use.owner_key) : 0, target,
            [this](const std::string& key) { return sink_.actor_of(key); }, now) : std::optional<float>(1);
        if (!hit_mult) return std::nullopt;
        // The caster's other hit mods' DamageMult rows (Executioner, Crushing Blows, ...) merge into the same term.
        const auto damage_mult = static_cast<float>(*hit_mult
            * (hit ? hit_mod_damage_mult(*hit, target, use, now, event.source_record, event.source_type) : 1.0));
        // ... and their CriticalDamage rows add to that term (Crushing Blows, Heartseeker).
        const auto critical_damage = static_cast<float>(
            hit ? hit_mod_critical_damage(*hit, target, use, now, event.source_record, event.source_type) : 0.0);
        // ... and their Penetration rows multiply into its (Power Through, Weighted Followthrough).
        const auto penetration = static_cast<float>(
            hit ? hit_mod_penetration(*hit, target, use, now, event.source_record, event.source_type) : 1.0);
        aoc::combat::NativeDamageContext context(*view, *design_, now, use, event, this,
                                                relationships_, &bindings, mode, damage_mult, causal_hit,
                                                critical_damage, penetration);
        if (event.native_hit)
            context.set_native_hit_actors(use.owner_key ? sink_.actor_of(*use.owner_key)
                    : event.native_hit->instigator_actor,
                event.native_source_actor ? event.native_source_actor : event.native_hit->source_actor, target);
        context.set_clock_epoch(started_);
        for (const auto& [id, expression] : magnitude.bindings()) {
            const auto cached = prepared ? std::find_if(prepared->begin(), prepared->end(),
                [id](const auto& binding) { return binding.first == id; })
                : std::vector<std::pair<uint64_t, double>>::const_iterator{};
            bindings.emplace_back(id, prepared && cached != prepared->end()
                ? cached->second : aoc::stats::evaluate(expression, context));
        }
        const double changed = aoc::stats::evaluate(magnitude.value, context);
        if (!std::isfinite(changed) || changed > 0) return std::nullopt;
        return -changed;
    } catch (const std::exception& error) {
        spdlog::debug("[Combat] {} native damage refused: {}", magnitude.name, error.what());
        return std::nullopt;
    }
}

aoc::combat::HealingCritical EffectEngine::native_damage_critical(const aoc::abilities::EffectHit& hit,
                            uint64_t target, const aoc::world::EffectUse& use, Clock::time_point now,
                            std::optional<uint16_t> random_word, uint64_t source_record, uint64_t source_type) const {
    return native_hit_critical(hit, target, use, now, random_word, false, source_record, source_type);
}

std::vector<double> EffectEngine::hit_mod_rows(uint64_t term_id, const aoc::abilities::EffectHit& hit,
    uint64_t target, const aoc::world::EffectUse& use, Clock::time_point now, uint64_t source_ability,
    uint64_t source_type) const {
    std::vector<double> rows;
    if (!reactions_) return rows;
    // The hit in progress, as the triggers ask it: `HitHasTag(GetHitRecord(GetHitInProgress()), ...)`, and
    // `GetRecordTypeId(GetHitSourceRecord(...)) == GetAbilityTypeId()` when the use names its ability, and
    // `== GetEffectTypeId()` (Status_Exposed) when it is a standing effect's tick.
    aoc::world::ReactionEvent current;
    current.hit_record = hit.id;
    current.hit_name = hit.name;
    current.tags = hit.tags;
    if (source_ability) {
        current.source_record = source_ability;
        current.source_type = source_type ? source_type : aoc::abilities::kAbilityRecordType;
    }
    // Every hit mod of `effects` whose trigger and filter hold, asked with `event`, whose `owner_is_instigator`
    // says whose effects they are (`GetOwner()`).
    const auto read = [&](const std::vector<aoc::world::StatusEffect>& effects, const aoc::world::ReactionEvent& event) {
        for (const auto& entry : effects) {
            if (entry.removed || (entry.expires.time_since_epoch().count() && entry.expires <= now)) continue;
            for (const auto& mod : reactions_->hit_mods_of(entry.record)) {
                if (design_ && term_id == design_->damage_mult_term_id() && mod.trigger.find("GetEffectInstigator") != std::string::npos) continue;
                if (!passes(mod.trigger, target, now, mod.name, &use, nullptr, &event, &entry)) continue;
                for (const auto& term : mod.terms) {
                    if (term.term_id != term_id) continue;
                    if (!passes(term.filter, target, now, mod.name + " filter", &use, nullptr, &event, &entry)) continue;
                    const auto value = number_of(term.expression, target, now, mod.name + " term", &use,
                                                 nullptr, &event, &entry);
                    if (value && std::isfinite(*value)) rows.push_back(*value);
                }
            }
        }
    };
    if (use.caster_effects) read(*use.caster_effects, current);
    // The struck's own: a creature's shell (Beetle_ArmoredShell, CrystalGolem_AntiMagicShield, DustDevil_Immaterial),
    // Status_Exposed. Their owner is the one struck, so `GetOwner() == GetTarget()` holds. A hit on the caster itself
    // has read them above already.
    const bool self = use.owner_key && sink_.actor_of(*use.owner_key) == target;
    if (const auto view = self ? std::nullopt : world_.view(target)) {
        auto struck = current;
        struck.owner_is_instigator = false;
        read(view->effects, struck);
    }
    return rows;
}

double EffectEngine::hit_mod_critical_chance(const aoc::abilities::EffectHit& hit, uint64_t target,
    const aoc::world::EffectUse& use, Clock::time_point now, uint64_t source_ability, uint64_t source_type) const {
    const uint64_t crit_term = design_ ? design_->critical_chance_term_id() : 0;
    if (!crit_term) return 0;
    double chance = 0;
    for (const double row : hit_mod_rows(crit_term, hit, target, use, now, source_ability, source_type)) chance += row;
    return chance;
}

double EffectEngine::hit_input_critical_chance(const aoc::abilities::EffectHit& hit, uint64_t target,
    const aoc::world::EffectUse& use, Clock::time_point now) const {
    const uint64_t crit_term = design_ ? design_->critical_chance_term_id() : 0;
    if (!crit_term) return 0;
    double chance = 0;
    for (const auto& term : hit.input_terms) {
        if (term.term_id != crit_term || term.merge == "EMergeRuleOverride::Merge_Overwrite") continue;
        if (term.optional && !passes(term.filter, target, now, hit.name, &use)) continue;
        const auto value = number_of(term.value, target, now, hit.name + " critical chance", &use);
        if (value && std::isfinite(*value)) chance += *value;
    }
    return chance;
}

std::optional<double> EffectEngine::hit_input_critical_chance_override(const aoc::abilities::EffectHit& hit, uint64_t target,
    const aoc::world::EffectUse& use, Clock::time_point now) const {
    const uint64_t crit_term = design_ ? design_->critical_chance_term_id() : 0;
    if (!crit_term) return std::nullopt;
    std::optional<double> overwritten;
    for (const auto& term : hit.input_terms) {
        if (term.term_id != crit_term || term.merge != "EMergeRuleOverride::Merge_Overwrite") continue;
        if (term.optional && !passes(term.filter, target, now, hit.name, &use)) continue;
        const auto value = number_of(term.value, target, now, hit.name + " critical chance override", &use);
        if (value && std::isfinite(*value)) overwritten = *value;
    }
    return overwritten;
}

double EffectEngine::hit_mod_accuracy(const aoc::abilities::EffectHit& hit, uint64_t target,
    const aoc::world::EffectUse& use, Clock::time_point now, uint64_t source_ability, uint64_t source_type) const {
    const uint64_t acc_term = design_ ? design_->accuracy_term_id() : 0;
    if (!acc_term) return 0;
    double added = 0;
    for (const double row : hit_mod_rows(acc_term, hit, target, use, now, source_ability, source_type)) added += row;
    return added;
}

double EffectEngine::hit_mod_critical_damage(const aoc::abilities::EffectHit& hit, uint64_t target,
    const aoc::world::EffectUse& use, Clock::time_point now, uint64_t source_ability, uint64_t source_type) const {
    const uint64_t term = design_ ? design_->critical_damage_term_id() : 0;
    if (!term) return 0;
    double added = 0;
    for (const double row : hit_mod_rows(term, hit, target, use, now, source_ability, source_type)) added += row;
    return added;
}

double EffectEngine::hit_mod_penetration(const aoc::abilities::EffectHit& hit, uint64_t target,
    const aoc::world::EffectUse& use, Clock::time_point now, uint64_t source_ability, uint64_t source_type) const {
    const uint64_t term = design_ ? design_->penetration_term_id() : 0;
    if (!term) return 1;
    double mult = 1;
    for (const double row : hit_mod_rows(term, hit, target, use, now, source_ability, source_type)) mult *= row;
    return mult;
}

double EffectEngine::hit_mod_damage_mult(const aoc::abilities::EffectHit& hit, uint64_t target,
    const aoc::world::EffectUse& use, Clock::time_point now, uint64_t source_ability, uint64_t source_type) const {
    const uint64_t term = design_ ? design_->damage_mult_term_id() : 0;
    if (!term) return 1;
    double mult = 1;
    for (const double row : hit_mod_rows(term, hit, target, use, now, source_ability, source_type))
        mult *= row;
    return std::max(0.0, mult);
}

std::optional<bool> EffectEngine::hit_roll(const aoc::abilities::EffectHit& hit, uint64_t target,
    const aoc::world::EffectUse& use, const aoc::world::ReactionEvent& event,
    bool block, Clock::time_point now, std::optional<uint16_t> random_word) const {
    const auto& rules = block ? hit.block : hit.miss;
    const auto magnitudes = records_.moved_by(hit.name);
    const bool health = std::any_of(magnitudes.begin(), magnitudes.end(),
        [](const auto* magnitude) { return magnitude->stat == "Health"; });
    const bool elemental = aoc::abilities::has_tag(hit.tags, "Element.Physical")
        || aoc::abilities::has_tag(hit.tags, "Element.Magical");
    const auto eligible = aoc::combat::player_hit_roll_eligible(rules, health && elemental, event.source_type);
    if (!eligible || !*eligible) return eligible;
    auto view = world_.view(target);
    if (!view || !use.caster_stat) return std::nullopt;
    if (design_)
        if (const auto current = sink_.native_damage_target_use(target); current && current->caster_stat)
            view->stat = [current = *current, design = design_](const std::string& name) {
                const auto* definition = design->definition_named(name);
                return definition ? current.caster_stat(definition->id).value_or(0.0f) : 0.0f;
            };
    const auto& expression = rules->override_default_rate ? rules->rate
        : block ? records_.default_block_rate() : records_.default_miss_rate();
    if (expression.empty()) return std::nullopt;
    try {
        HealingCriticalContext context(*view, design_, now, &use, nullptr, this, &event, relationships_);
        if (event.native_hit)
            context.set_native_hit_actors(use.owner_key ? sink_.actor_of(*use.owner_key)
                    : event.native_hit->instigator_actor,
                event.native_source_actor ? event.native_source_actor : event.native_hit->source_actor, target);
        context.set_clock_epoch(started_);
        context.set_item_tags(rules->uses_item_tags, use.caster_item_tags);
        auto rate = aoc::stats::evaluate(expression, context);
        if (!block) {
            // UniversalMissChance = GetTerm(Evasion) - GetTerm(Accuracy); Accuracy merges Add (CacheDB FTermRecordBase).
            const double acc_bonus = hit_mod_accuracy(hit, target, use, now, event.source_record, event.source_type);
            if (acc_bonus != 0.0) rate = static_cast<float>(static_cast<double>(rate) - acc_bonus);
        }
        return aoc::combat::healing_critical_roll(rate,
            random_word ? *random_word : healing_critical_rolls_.draw());
    } catch (const std::exception& ex) {
        spdlog::debug("[Combat] {} {} rate could not be evaluated: {}", hit.name,
            block ? "block" : "miss", ex.what());
        return std::nullopt;
    }
}

aoc::combat::HealingCritical EffectEngine::native_hit_critical(const aoc::abilities::EffectHit& hit,
                            uint64_t target, const aoc::world::EffectUse& use, Clock::time_point now,
                            std::optional<uint16_t> random_word, bool healing,
                            uint64_t source_record, uint64_t source_type) const {
    if (!hit.critical || !use.owner_key || !use.caster_stat) return {};
    const auto caster = sink_.caster_class(*use.owner_key);
    const bool creature = use.creature_caster && aoc::world::npc_owner_actor(*use.owner_key).has_value();
    // Every known source uses the hit's exported critical rules and its actual sheet.
    if (!caster && !creature) return {};
    const auto& rules = *hit.critical;
    // Item-aware rules require known current item tags, including a known empty set.
    if (rules.uses_item_tags && !use.caster_item_tags) return {};
    const auto magnitudes = records_.moved_by(hit.name);
    // Effects-only hits do not roll. Keep restoration and damage calls
    // separate so healing cannot consume a damage roll (or vice versa).
    if (std::none_of(magnitudes.begin(), magnitudes.end(),
        [healing](const auto* one) { return one->stat == "Health" && one->damages() != healing; })) return {};
    const bool health = std::any_of(magnitudes.begin(), magnitudes.end(),
        [](const auto* one) { return one->stat == "Health"; });
    const bool elemental = aoc::abilities::has_tag(hit.tags, "Element.Physical")
        || aoc::abilities::has_tag(hit.tags, "Element.Magical")
        || aoc::abilities::has_tag(hit.tags, "Element.Healing");
    if (!aoc::combat::healing_critical_eligible(rules.force_roll, rules.force_cant, health && elemental)) return {};
    auto view = world_.view(target);
    if (!view) return {};
    if (!healing && design_)
        if (const auto current = sink_.native_damage_target_use(target); current && current->caster_stat)
            view->stat = [current = *current, design = design_](const std::string& name) {
                const auto* definition = design->definition_named(name);
                return definition ? current.caster_stat(definition->id).value_or(0.0f) : 0.0f;
            };
    // Keep the original reaction's damage/Lethal event intact. The default
    // rate asks about the current heal hit, not the hit that caused it.
    aoc::world::ReactionEvent current;
    current.hit_record = hit.id;
    current.hit_name = hit.name;
    current.tags = hit.tags;
    current.source_record = source_record;
    current.source_type = source_type;
    const auto& expression = rules.override_default_rate ? rules.rate : records_.default_critical_rate();
    float chance_bonus = 0;
    const uint64_t crit_term = design_ ? design_->critical_chance_term_id() : 0;
    if (!healing && crit_term) {
        for (const auto& term : hit.input_terms) {
            if (term.term_id != crit_term) continue;
            // CL439850 CriticalChance (0x5429e42b83ff0015) defaults to Merge_Add in FTermRecordBase.
            if (term.merge != "EMergeRuleOverride::Merge_Add"
                && term.merge != "EMergeRuleOverride::Merge_Default") return {};
            if (term.optional && !passes(term.filter, target, now, hit.name, &use)) continue;
            const auto value = number_of(term.value, target, now, hit.name + " critical chance", &use);
            if (!value || !std::isfinite(*value)) return {};
            chance_bonus += static_cast<float>(*value);
        }
    }
    chance_bonus += static_cast<float>(hit_mod_critical_chance(hit, target, use, now, source_record, source_type));
    float rate = 0;
    try {
        if (!expression.empty()) {
            HealingCriticalContext context(*view, design_, now, &use, nullptr, this, &current, relationships_);
            context.set_clock_epoch(started_);
            context.set_chance_bonus(chance_bonus);
            context.set_critical_chance_term(crit_term);
            context.set_item_tags(rules.uses_item_tags, use.caster_item_tags);
            rate = aoc::stats::evaluate(expression, context);
        }
    } catch (const std::exception& ex) {
        spdlog::debug("[Combat] {} critical rate could not be evaluated: {}", hit.name, ex.what());
        return {};
    }
    // HealingMod CHeal reads HealingCriticalPower. DamageMod reads the
    // hit school's CriticalPower and recipient CriticalMitigation instead.
    // Both native formulas are in design/stat-formulas.json.
    const auto stat = [&](std::string_view name) -> std::optional<float> {
        const auto* definition = design_ ? design_->definition_named(name) : nullptr;
        return definition ? use.caster_stat(definition->id) : std::nullopt;
    };
    auto power = stat("HealingCriticalPower");
    float mitigation = 1.0f;
    if (!healing) {
        auto school = aoc::abilities::npc_hit_school(hit.tags,
            stat("PhysicalPower").value_or(0), stat("MagicalPower").value_or(0));
        if (rules.uses_item_tags) {
            const auto native = aoc::combat::item_damage_school(hit.tags, use.caster_item_tags,
                stat("PhysicalPower").value_or(0), stat("MagicalPower").value_or(0));
            if (!native) return {};
            school = native->school;
        }
        const bool magical = school.power == aoc::abilities::NpcSchool::Magical;
        power = stat(magical ? "MagicalCriticalPower" : "PhysicalCriticalPower");
        mitigation = view->stat_of(school.defence == aoc::abilities::NpcSchool::Magical
            ? "MagicalCriticalMitigation" : "PhysicalCriticalMitigation");
    }
    if (!power || !std::isfinite(*power) || !std::isfinite(mitigation)) return {};
    const auto word = random_word ? *random_word : healing_critical_rolls_.draw();
    if (!aoc::combat::healing_critical_roll(rate, word)) return {};
    return {aoc::protocol::emit::kHitCrit, *power * mitigation};
}

bool EffectEngine::stands_as_passive(uint64_t effect_id) const {
    const auto* record = records_.find_by_id(effect_id);
    return record && record->infinite_duration;
}

bool EffectEngine::grant(const std::string& owner_key, uint64_t actor, uint64_t effect_id, int stacks) {
    const auto* record = records_.find_by_id(effect_id);
    if (!record) {
        spdlog::warn("[Combat] Granted effect {:#x} is not a record this server knows", effect_id);
        return false;
    }
    if (!stands_as_passive(effect_id)) {
        spdlog::debug("[Combat] {} is granted but not held: it is not an infinite effect", record->name);
        return false;
    }
    aoc::abilities::AppliedEffect applied;
    applied.effect = record->name;
    applied.effect_id = effect_id;
    if (stacks > 1) applied.stacks = std::to_string(stacks);
    Chain chain;
    put_on(applied, owner_key, actor, aoc::world::EffectClock::now(), 0, chain, true);
    return standing(actor, effect_id) != nullptr;
}

bool EffectEngine::put_back(const std::string& owner_key, uint64_t actor, aoc::world::StatusEffect entry,
                            Clock::time_point now) {
    const auto* record = records_.find_by_id(entry.record);
    if (!record || !world_.alive(actor)) return false;
    if (!entry.expires.time_since_epoch().count() || entry.expires <= now) return false;
    // One stack lands, and the entry is then set to the stacks it had: `hold` scales a fresh entry's per-stack
    // amounts from one stack up (`world::restack`), and `moved` already holds every stack's.
    const int stacks = std::max(entry.stacks, 1);
    entry.name = record->name;
    entry.item = 0;
    entry.stacks = 1;
    entry.removal_reason = aoc::world::RemovalReason::Expired;
    entry.removed = false;
    entry.removal_completed = false;
    const auto caster = sink_.caster(owner_key);
    std::optional<aoc::world::EffectUse> use;
    if (caster) {
        use = use_of(*caster, entry.charge, true);
        use->owner_key = owner_key;
    }
    Chain chain;
    chain.use = use ? &*use : nullptr;
    auto order = stack_order(*record, 1, actor, now, chain, false);
    order.infinite = false;   // it has an end (above), as an application that names its own duration does in `put_on`
    auto result = world_.hold_effect(actor, entry, order);
    for (const auto& ended : result.ended) {
        give_back(actor, ended);
        sink_.effect_hidden(actor, ended);
    }
    if (!result.landed()) {
        spdlog::info("[Combat] {} is not put back on actor {:#x}: it does not stack on what stands ({} stacking)",
                     record->name, actor, record->stack.rule);
        return false;
    }
    if (!result.added.empty() && stacks > 1) {
        auto& added = result.added.back();
        added.stacks = stacks;
        world_.hold_effect(actor, added);
    }
    for (const auto& added : result.added) hold_down(actor, record->name, added.moved);
    hold_down(actor, record->name, result.grew);
    if (design_) for (const auto& passive : design_->positive_stat_passives()) {
        if (record->id != passive.effect_id && moves_stat(entry.moved, passive.stat_name)) {
            if (const auto view = world_.view(actor); view && view->stat_of(passive.stat_name) > 0.0f
                                                      && !standing(actor, passive.effect_id))
                grant(owner_key, actor, passive.effect_id);
        }
    }
    const auto length = [](const aoc::world::StatusEffect& on) {
        return std::chrono::duration<double>(on.expires - on.applied).count();
    };
    const auto& landed = result.added.empty() ? result.changed.back() : result.added.back();
    spdlog::info("[Combat] {} back on actor {:#x}: {:.2f}s left of {:.2f}s{}", record->name, actor,
                 std::chrono::duration<double>(landed.expires - now).count(), length(landed),
                 stacks > 1 ? fmt::format(" ({} stacks)", stacks) : std::string());
    for (const auto& added : result.added) sink_.effect_shown(actor, added, length(added));
    for (const auto& changed : result.changed) sink_.effect_shown(actor, changed, length(changed));
    return standing(actor, record->id) != nullptr;
}

bool EffectEngine::revoke(uint64_t actor, uint64_t effect_id) {
    const auto* held = standing(actor, effect_id);
    if (!held || !held->granted) return false;
    // What it holds comes back now, not at the next `expire` (native RemoveEffectStacks reverts stats before
    // EndHits): a set bonus is put on again in the same heartbeat (`settle_set_bonus`), and one that is a share of
    // the wearer's own stat -- ArmorType_Fortitude_CON_n, Ceil(0.25 * Constitution) -- was priced on the old share
    // still held, so every gear change grew it (test_set_bonus_regrant_stats). The doomed entry keeps nothing for
    // `expire` to give back twice.
    const auto entry = *held;
    auto emptied = entry;
    emptied.moved.clear();
    if (!take_off(actor, emptied)) return false;
    give_back(actor, entry);
    // Arrow Storm's mastery reaction applies the Tracker, whose own reaction
    // counts the Tracker itself (GetEffectCount of Weapon_Proc_Arrowstorm_Tracker)
    // as authorization: while it stands it arms the Buff with no node check.
    // Revoking the node (or leaving its weapon tree) takes the Tracker off so
    // it cannot fire or survive a remove-and-repurchase cycle. The damage Buff's
    // reaction has no skill or tree term in the record, so it keeps its
    // authored clock.
    if (const auto* record = records_.find_by_id(effect_id);
        record && record->name == "Weapon_Proc_ArrowStorm") {
        const auto view = world_.view(actor);
        const auto carriers = view ? view->effects : std::vector<aoc::world::StatusEffect>{};
        const auto now = Clock::now();
        for (const auto& carrier : carriers) {
            const auto* child = records_.find_by_id(carrier.record);
            if (!carrier.granted && child && child->name == "Weapon_Proc_Arrowstorm_Tracker")
                release(actor, carrier.record, carrier.instigator, now);
        }
    }
    return true;
}

bool EffectEngine::release(uint64_t actor, uint64_t effect_id, const std::string& instigator,
                           Clock::time_point now, uint64_t source_zone) {
    const auto view = world_.view(actor);
    if (!view) return false;
    for (const auto& on : view->effects) {
        if (!stands_from(on, effect_id, instigator, now, source_zone)) continue;
        // A copy: taking it off writes the world this view was read from.
        const auto entry = on;
        return take_off(actor, entry, now);
    }
    return false;
}

size_t EffectEngine::release_beneficial_from(uint64_t actor, const std::string& instigator, Clock::time_point now) {
    if (instigator.empty()) return 0;
    const auto view = world_.view(actor);
    if (!view) return 0;
    // Copy matching entries first: taking one off writes the world this view was read from.
    std::vector<aoc::world::StatusEffect> doomed;
    constexpr std::string_view kCooldown = "_ICD";
    for (const auto& on : view->effects) {
        if (on.granted || on.removed || on.instigator != instigator) continue;
        if (on.expires.time_since_epoch().count() && on.expires <= now) continue;
        if (on.name.size() >= kCooldown.size()
            && on.name.compare(on.name.size() - kCooldown.size(), kCooldown.size(), kCooldown) == 0)
            continue;
        const auto* record = on.record ? records_.find_by_id(on.record) : records_.find(on.name);
        if (record && record->category.find("EFFECT_Debuff") != std::string::npos) continue;
        doomed.push_back(on);
    }
    size_t stripped = 0;
    for (const auto& entry : doomed) {
        if (take_off(actor, entry, now, aoc::world::RemovalReason::NoApplyHits)) ++stripped;
    }
    return stripped;
}

bool EffectEngine::take_off(uint64_t actor, const aoc::world::StatusEffect& held,
             Clock::time_point now, aoc::world::RemovalReason reason, bool synchronous_native_death,
             const std::function<bool()>& native_current) {
    const auto still_current = [&] { return !native_current || native_current(); };
    if (synchronous_native_death && !still_current()) return false;
    // The live entry, not `held` as the caller's own snapshot has it: a
    // reason list this same call is about to fire can itself take this
    // entry off first, from deeper in the call (`remove_after_hit`'s own
    // filter matching the same record from a nested reason list), and the
    // outer `remove_after_hit`'s loop still holds its stale copy, not yet
    // doomed. `EffectHolder::hold`'s item-replace branch would happily
    // replace an already-doomed entry again and report it landed, which is
    // what let the same take-off fire its lists twice.
    if (const auto view = world_.view(actor)) {
        const auto live = std::find_if(view->effects.begin(), view->effects.end(),
                                       [&](const aoc::world::StatusEffect& on) {
                                           return on.item == held.item && (!synchronous_native_death
                                               || (on.record == held.record && on.instigator == held.instigator));
                                       });
        if (synchronous_native_death && live == view->effects.end()) return false;
        if (live != view->effects.end() && live->expires.time_since_epoch().count() && live->expires <= now)
            return false;
    } else if (synchronous_native_death) return false;
    auto ending = held;
    ending.expires = now - std::chrono::milliseconds(1);
    ending.granted = false;
    // Retail's own `Removed` bucket (`RemovalReason`, world/status_effects.h):
    // every caller here is a general-purpose take-off -- a hit's own
    // `removes`, a modify-effect, a revoked passive -- the same shape as
    // `RemoveEffectById` and the rest of retail's own removers
    // (protocol notes), never a clock running out on its
    // own (`Expired` stays the default `expire` reaps an untouched entry
    // with).
    // with). An effect cost passes its own, `Consumed` (`consume`).
    ending.removal_reason = reason;
    if (synchronous_native_death) {
        if (reason != aoc::world::RemovalReason::NoApplyHits)
            throw std::logic_error("synchronous native death requires NoApplyHits removal");
        ending.moved.clear();
        ending.removal_completed = true;
    }
    // It carries its entry id, so this replaces that one entry rather
    // than stacking another beside it (`EffectHolder::hold`).
    const auto result = world_.hold_effect(actor, ending);
    if (!result.landed()) return false;
    if (synchronous_native_death && !still_current()) return true;
    if (synchronous_native_death) {
        // Native OnDeathInternal14612E658..663 removes with reason3.
        // RemoveEffectStacks146138417 reverts stats before EndHits. Keep
        // the existing negative-then-positive reversal policy, and clear
        // the doomed entry's moved list above so expire cannot undo twice.
        for (const auto& [stat, amount] : held.moved) {
            if (!still_current()) return true;
            if (amount < 0) give_back(actor, stat, amount);
        }
        for (const auto& [stat, amount] : held.moved) {
            if (!still_current()) return true;
            if (amount > 0) give_back(actor, stat, amount);
        }
    }
    // Retail's own order (protocol notes): the entry has
    // already stopped counting for anything else standing on the actor
    // (`EffectHolder::hold`'s own `stale` check, read against the doomed
    // clock just stamped above) before its `remove` and `end` fire, right
    // here -- not at whatever later `expire` pass reaps the doomed entry.
    // Firing late let the list reach whatever now carries the record's
    // name rather than only what it was written for:
    // `Status_BurningAura`'s own `remove: [Status_BurningStatDispel]` used
    // to take a *different* player's fresh `Status_BurningAura`/
    // `Status_BurningStat` off, one tick after it landed, because a
    // goblin's own doomed aura from an earlier Combust was only reaped --
    // and only then fired -- in the gap before that fresh burn's own next
    // tick (found in review; test_effect_engine, "a removal's own reason
    // list fires inside the removal"). `expire`'s own later reap of this
    // same entry fires neither list again -- it only gives back what the
    // entry moved, reports it gone and hides it (`EffectEngine::expire`).
    const auto* record = records_.find(ending.name);
    if (synchronous_native_death && !still_current()) return true;
    if (record && world_.alive(actor)) {
        if (const auto* list = reason_hits(*record, ending.removal_reason); list && !list->empty())
            fire_list(*list, actor, ending, now);
        if (synchronous_native_death && !still_current()) return true;
        if (!record->end.empty() && world_.alive(actor)) fire_list(record->end, actor, ending, now);
        if (world_.alive(actor)) end_dependants(actor, *record, now);
    }
    if (synchronous_native_death && !still_current()) return true;
    if (synchronous_native_death && record) sink_.effect_hidden(actor, ending);
    return true;
}

void EffectEngine::flush_taken_off(uint64_t actor, Clock::time_point now) {
    const auto view = world_.view(actor);
    if (!view) return;
    std::vector<aoc::world::StatusEffect> taken;
    for (const auto& on : view->effects) {
        if (on.removal_completed) continue;
        if (on.removal_reason == aoc::world::RemovalReason::Expired) continue;
        if (!on.expires.time_since_epoch().count() || on.expires > now) continue;
        taken.push_back(on);
    }
    if (taken.empty()) return;
    // Mark completed and clear `moved` BEFORE reverting stats / hiding so a
    // later `expire()` reap will neither double-undo stats nor double-hide.
    for (const auto& effect : taken) {
        auto done = effect;
        done.moved.clear();
        done.removal_completed = true;
        world_.hold_effect(actor, done);
    }
    // Same negative-then-positive reversal order as `EffectEngine::expire`.
    for (const auto& effect : taken)
        for (const auto& [stat, amount] : effect.moved)
            if (amount < 0) give_back(actor, stat, amount);
    for (const auto& effect : taken)
        for (const auto& [stat, amount] : effect.moved)
            if (amount > 0) give_back(actor, stat, amount);
    for (const auto& effect : taken) {
        if (records_.find(effect.name)) sink_.effect_hidden(actor, effect);
    }
}

bool EffectEngine::unkillable(uint64_t actor, Clock::time_point now) const {
    const auto view = world_.view(actor);
    if (!view) return false;
    return std::any_of(view->effects.begin(), view->effects.end(), [&](const aoc::world::StatusEffect& on) {
        // Taken off but not yet reaped (`take_off`): it no longer counts,
        // as it no longer answers a reaction (`react`).
        if (on.removed || (on.expires.time_since_epoch().count() && on.expires <= now)) return false;
        const auto* record = records_.find_by_id(on.record);
        return record && record->set_unkillable;
    });
}

bool EffectEngine::pvp_opt_in_protection(uint64_t actor, Clock::time_point now) const {
    const auto view = world_.view(actor);
    if (!view) return false;
    // Native 146141560 scans each active effect's record+111. An expired
    // or explicitly removed instance no longer supplies protection.
    return std::any_of(view->effects.begin(), view->effects.end(), [&](const auto& on) {
        if (on.expires.time_since_epoch().count() && on.expires <= now) return false;
        const auto* record = records_.find_by_id(on.record);
        return record && record->grants_pvp_opt_in_protection;
    });
}

std::optional<aoc::world::StatusEffect> EffectEngine::standing_effect(uint64_t actor, uint64_t effect_id,
                                                                     Clock::time_point now) const {
    const auto* held = standing(actor, effect_id, now);
    return held ? std::optional<aoc::world::StatusEffect>(*held) : std::nullopt;
}

std::optional<aoc::world::StatusEffect> EffectEngine::standing_effect_from(
    uint64_t actor, uint64_t effect_id, const std::string& instigator, Clock::time_point now) const {
    const auto view = world_.view(actor);
    if (!view) return std::nullopt;
    for (const auto& on : view->effects) {
        if (stands_from(on, effect_id, instigator, now, 0)) return on;
    }
    return std::nullopt;
}

bool EffectEngine::passes(const std::string& requirement, uint64_t actor, Clock::time_point now,
            const std::string& what, const aoc::world::EffectUse* use,
            const std::vector<std::string>* tags,
            const aoc::world::ReactionEvent* event,
            const aoc::world::StatusEffect* entry,
            const std::vector<std::pair<uint64_t, double>>* hit_terms,
            bool removal_filter) const {
    if (requirement.empty()) return true;
    const auto value = number_of(requirement, actor, now, what, use, tags, event, entry, hit_terms,
                                 removal_filter);
    return value && *value != 0;
}

void EffectEngine::with_native_hit_phase(const std::function<void()>& apply,
    const std::function<void()>& finish) {
    // A reviewed child hit executes its own complete phases synchronously.
    // It must not inherit the enclosing reaction's SourceRecord, suppress
    // its recipient/source hooks, or drain that parent's queued callbacks.
    auto parent_pending = std::move(pending_hit_events_);
    pending_hit_events_.clear();
    const bool parent_reacting = std::exchange(reacting_, false);
    const auto parent_record = std::exchange(reacting_record_, uint64_t{0});
    const bool parent_draining = std::exchange(draining_hit_events_, false);
    struct Restore {
        bool& reacting; uint64_t& record; bool& draining;
        std::vector<PendingHitEvent>& pending;
        bool parent_reacting; uint64_t parent_record; bool parent_draining;
        std::vector<PendingHitEvent> parent_pending;
        ~Restore() {
            pending = std::move(parent_pending);
            reacting = parent_reacting; record = parent_record;
            draining = parent_draining;
        }
    } restore{reacting_, reacting_record_, draining_hit_events_, pending_hit_events_,
        parent_reacting, parent_record, parent_draining, std::move(parent_pending)};
    std::exception_ptr failure;
    const auto attempt = [&](const auto& call) {
        try { call(); }
        catch (...) { if (!failure) failure = std::current_exception(); }
    };
    attempt(apply);
    // Outgoing callbacks must actually execute before native target scope
    // release/death. Enqueuing them at a caller is not that execution.
    attempt([&] { drain_hit_events(); });
    // The admitted scopes still need their finish phase if application or
    // one of its callbacks threw. Never replay a partially completed apply.
    attempt(finish);
    attempt([&] { drain_hit_events(); });
    if (failure) std::rethrow_exception(failure);
}

void EffectEngine::with_applied_hit_observer(AppliedHitObserver observer,
    const std::function<void()>& apply) {
    const auto* previous = applied_hit_observer_;
    applied_hit_observer_ = &observer;
    struct Restore {
        const AppliedHitObserver*& current;
        const AppliedHitObserver* previous;
        ~Restore() { current = previous; }
    } restore{applied_hit_observer_, previous};
    apply();
}

void EffectEngine::with_additional_applied_hit_observer(AppliedHitObserver observer,
    const std::function<void()>& apply) {
    const auto* parent = applied_hit_observer_;
    with_applied_hit_observer([parent, observer = std::move(observer)](const AppliedReactionHit& hit) {
        if (parent) (*parent)(hit);
        if (observer) observer(hit);
    }, apply);
}

void EffectEngine::owner_hits(const std::string& owner_key, uint64_t owner, aoc::world::ReactionEvent event,
                const std::vector<uint64_t>& targets, bool defer_tank_courage) {
    event.owner_is_instigator = true;
    if (reacting_ && event.stat_mod(aoc::world::kHealthStat).value_or(0.0f) < 0.0f) {
        // Preserve the reaction source while deferring synchronous callbacks until its outer dispatch finishes.
        if (reacting_record_) {
            event.source_record = reacting_record_;
            event.source_type = aoc::abilities::kReactionType;
        }
        pending_hit_events_.push_back({owner_key, owner, targets, std::move(event),
                                       PendingHitEvent::Kind::OwnerHits, defer_tank_courage});
        return;
    }
    // Reactions read the struck targets through GetHitTargetByIndex(GetHitEvent(), i)
    // (Fighter_BloodFusion_Health's BaseAdd, Ranger_Regeneration_Siphoning); an event
    // the caller built without views answered "without that hit target"
    // (src/world/npc_effect_context.cpp:76-80). A caller that supplied its own keeps them.
    if (event.target_views.empty())
        for (const auto target : targets) event.target_views.push_back(world_.view(target));
    // Record already-standing effects with OwnerHits FRAGILITY_Proc before react() runs so a hit
    // never breaks a tracker it just applied, and never double-spends an in-place buff stack
    // (e.g. Weapon_Proc_KeenEdge_Proc) that a cleanup reaction inside react() already decremented.
    std::vector<std::pair<uint32_t, int>> pre_fragile;
    if (const auto before_view = world_.view(owner)) {
        const auto pre_now = Clock::now();
        for (const auto& held : before_view->effects) {
            if (held.removed || (held.expires.time_since_epoch().count() && held.expires <= pre_now)) continue;
            const auto* record = held.record ? records_.find_by_id(held.record) : records_.find(held.name);
            if (!record || record->proc_fragilities.empty()) continue;
            for (const auto& fragile : record->proc_fragilities) {
                if (fragile.on_owner_hits) {
                    pre_fragile.emplace_back(held.item, std::max(1, held.stacks));
                    break;
                }
            }
        }
    }
    react(owner_key, owner, event, targets, owner, Bound::OwnerHits, nullptr,
          defer_tank_courage ? OwnerHitScope::PerTarget : OwnerHitScope::All);
    if (!pre_fragile.empty()) {
        if (const auto view = world_.view(owner)) {
            const auto now = Clock::now();
            const auto standing_snapshot = view->effects;
            std::optional<aoc::world::CharacterSnapshot> owner_snap;
            std::optional<aoc::world::EffectUse> owner_use;
            for (const auto& held : standing_snapshot) {
                if (held.removed || (held.expires.time_since_epoch().count() && held.expires <= now)) continue;
                const auto pre = std::find_if(pre_fragile.begin(), pre_fragile.end(),
                                              [&](const auto& entry) { return entry.first == held.item; });
                if (pre == pre_fragile.end() || std::max(1, held.stacks) < pre->second) continue;
                const auto* record = held.record ? records_.find_by_id(held.record) : records_.find(held.name);
                if (!record || record->proc_fragilities.empty()) continue;
                if (!owner_use) {
                    owner_snap = sink_.caster(owner_key);
                    owner_use = owner_snap ? use_of(*owner_snap, 1.0f, true) : aoc::world::EffectUse{};
                    owner_use->owner_key = owner_key;
                }
                for (const auto& fragile : record->proc_fragilities) {
                    if (!fragile.on_owner_hits) continue;
                    if (!passes(fragile.should_break_effect_immediately, owner, now, fragile.name,
                                &*owner_use, &held.tags, &event, &held))
                        continue;
                    take_off(owner, held, now);
                    break;
                }
            }
        }
    }
}

void EffectEngine::grouped_owner_hits(const std::string& owner_key, uint64_t owner,
                                     aoc::world::ReactionEvent event,
                                     const std::vector<uint64_t>& targets) {
    event.owner_is_instigator = true;
    // The actor list excludes Redirect32; the supplied full native count
    // includes those entries. Retain callers' larger count while preserving
    // the original minimum for callers that use ReactionEvent's default.
    event.num_targets = std::max(event.num_targets, static_cast<int>(targets.size()));
    event.target_views.clear();
    for (const auto target : targets) event.target_views.push_back(world_.view(target));
    react(owner_key, owner, event, targets, owner, Bound::OwnerHits, nullptr,
          OwnerHitScope::GroupedOwner);
}

void EffectEngine::applying_hit_reactions(const std::string& owner_key, uint64_t owner,
                                          aoc::world::ReactionEvent event,
                                          const std::vector<uint64_t>& targets, HitReactionPhase phase) {
    if (!reactions_) return;
    const auto& rules = reactions_->reactions_of_hit(event.hit_record);
    if (rules.empty()) return;
    if (reacting_) {
        pending_hit_events_.push_back({owner_key, owner, targets, std::move(event),
                                       PendingHitEvent::Kind::ApplyingHit, false, phase});
        return;
    }
    event.owner_is_instigator = true;
    event.target_views.clear();
    for (const auto target : targets) event.target_views.push_back(world_.view(target));
    if (phase != HitReactionPhase::Settled)
        react(owner_key, owner, event, targets, owner, Bound::OwnerHits, &rules);
    if (phase == HitReactionPhase::Applying) return;
    // The hit's own reactions that are not evaluated against the applying hit
    // (bEvaluateApplyingHit false) answer its OwnerHits all the same: `react`
    // drops them from an applying list, so they go as the hit's own rules, as
    // `fire` passes an effect tick's. Of the callers' hits only
    // Ranger_Disengage_Hit's Reinvigorating reset (#1262) and the hitless
    // Cleric_DivineFocus_ManaCheck have one (design/effect-reactions.json).
    std::vector<aoc::abilities::Reaction> settled;
    for (const auto& rule : rules)
        if (!rule.evaluate_applying_hit) settled.push_back(rule);
    if (!settled.empty())
        react(owner_key, owner, event, targets, owner, Bound::OwnerHits, nullptr, OwnerHitScope::All, &settled);
}

namespace {
// Whether a hit's own rule waits for the landing. `fire` has only priced the hit, and such a rule asks what the hit
// did: Body and Spirit's in its amount (Summoner_Passive_BodyAndSpirit_Health), an OwnerIsHit rule like the
// Bloodrunner set's Proc_Siphon_Reaction_Heal_HoT in its trigger (`GetStatModValue(GetHitEvent(), Health) < 0.0`,
// design/effect-reactions.json). settled_body_and_spirit_reactions runs the OwnerIsHit ones as applying rules, so
// a trigger rule that is not an applying one stays with the priced dispatch.
bool waits_for_settled_hit(const aoc::abilities::Reaction& rule) {
    if (rule.targets.hit_instigators_pet && std::any_of(rule.hits.begin(), rule.hits.end(),
            [](const auto& hit) { return hit.name == "Summoner_Passive_BodyAndSpirit_HealthMana"; }))
        return true;
    return rule.events.owner_is_hit && rule.evaluate_applying_hit
        && (rule.trigger.find("GetStatModValue(GetHitEvent()") != std::string::npos
            || rule.trigger.find("GetStatModEffectiveValue(GetHitEvent()") != std::string::npos);
}
}  // namespace

void EffectEngine::settled_body_and_spirit_reactions(const std::string& owner_key, uint64_t instigator,
                                                uint64_t target, aoc::world::ReactionEvent event) {
    if (!reactions_ || !instigator || !target || sink_.actor_of(owner_key) != instigator) return;
    const auto health = std::find_if(event.effective_stat_mods.begin(), event.effective_stat_mods.end(),
        [](const auto& value) { return value.first == aoc::world::kHealthStat; });
    if (health == event.effective_stat_mods.end() || !std::isfinite(health->second) || health->second >= 0.0f) return;
    // MortalBlast/Apply use the generic OwnerHits dispatch. SpiritShred_Damage's
    // hit-owned OwnerIsHit still waits for its settled EffectiveValue, and Proc_Siphon_ProcHit_DoT's for the
    // Health its tick took (design/effect-reactions.json).
    std::vector<aoc::abilities::Reaction> rules;
    for (const auto& rule : reactions_->reactions_of_hit(event.hit_record))
        if (rule.events.owner_is_hit && waits_for_settled_hit(rule)) rules.push_back(rule);
    if (rules.empty()) return;
    if (reacting_) {
        pending_hit_events_.push_back({owner_key, instigator, {target}, std::move(event), PendingHitEvent::Kind::SettledHit});
        return;
    }
    event.target_views = {world_.view(target)};
    event.struck_is_instigator = target == instigator;
    event.owner_is_instigator = target == instigator;
    react(owner_key, target, event, {target}, instigator, Bound::OwnerIsHit, &rules);
}

void EffectEngine::owner_is_hit(const std::string& owner_key, uint64_t owner, aoc::world::ReactionEvent event,
                  uint64_t instigator) {
    if (!event.hit_record && !event.hit_name.empty()) {
        if (const auto* hit = records_.hit(event.hit_name)) event.hit_record = hit->id;
    }
    event.owner_is_instigator = event.struck_is_instigator = (owner == instigator);
    react(owner_key, owner, event, {owner}, instigator, Bound::OwnerIsHit);
    // Retail FFragileEffectDefRecordBase (FRAGILITY_Proc, HitEvents OwnerIsHit) exported
    // generically from CacheDB FragilityDefinitionsIds into design/effect-records.json.
    if (const auto view = world_.view(owner)) {
        const auto now = Clock::now();
        const auto standing_snapshot = view->effects;
        for (auto held : standing_snapshot) {
            if (held.removed) continue;
            const auto* record = held.record ? records_.find_by_id(held.record) : records_.find(held.name);
            if (!record || record->hit_fragilities.empty()) continue;
            aoc::world::EffectUse frag_use;
            if (const auto caster = sink_.caster(held.instigator)) {
                frag_use = use_of(*caster, held.charge, false);
            } else if (const auto fallback = sink_.use_for(held.instigator)) {
                frag_use = *fallback;
            }
            frag_use.owner_key = held.instigator;
            bool broken = false;
            for (const auto& rule : record->hit_fragilities) {
                if (!rule.should_break_immediately.empty() && rule.should_break_immediately != "false") {
                    if (passes(rule.should_break_immediately, owner, now, rule.name, &frag_use,
                               &held.tags, &event, &held)) {
                        take_off(owner, held);
                        broken = true;
                        break;
                    }
                }
                if (!rule.should_accumulate.empty() && !rule.break_threshold.empty()
                    && !rule.accumulation_rate.empty()) {
                    if (!passes(rule.should_accumulate, owner, now, rule.name, &frag_use,
                                &held.tags, &event, &held))
                        continue;
                    const auto rate = number_of(rule.accumulation_rate, owner, now, rule.name,
                                                &frag_use, &held.tags, &event, &held);
                    const auto threshold = number_of(rule.break_threshold, owner, now, rule.name,
                                                     &frag_use, &held.tags, &event, &held);
                    if (rate && *rate > 0.0 && threshold && *threshold > 0.0) {
                        held.fragility_damage_taken += static_cast<float>(*rate);
                        if (held.fragility_damage_taken > static_cast<float>(*threshold)) {
                            take_off(owner, held);
                            broken = true;
                            break;
                        }
                        world_.hold_effect(owner, held);
                    }
                }
            }
            (void)broken;
        }
    }
    if ((event.hit_flags.value_or(0) & aoc::protocol::emit::kHitMiss) != 0) owner_evaded(owner);
}

void EffectEngine::owner_evaded(uint64_t owner) {
    // Retail's FragileEffectDef.json:1251-1265 (General_Stamina_Dodge_Evasion_Fragility, a Proc fragility on
    // HitEvents): ShouldBreakEffectImmediately is
    // `GetEffectCount(GetOwner(), $6064634618775274433$) <= 0 && HitFlagsContains(GetHitFlags(GetHitEvent(),
    // GetOwner()), EHitFlag::Miss)`. 6064634618775274433 = 0x5429e90dd0a303c1, General_Stamina_Dodge_
    // EvasiveManeuver_Tracker, and only it: General_Stamina_Dodge_EvasiveManeuver (+0.15 Evasion) is not named.
    // So General_Dodge_Evasion (0x609c14dc567a) breaks on the first miss against its owner unless the Tracker
    // stands. Called with the miss itself at each site that decides one (a miss never reaches `owner_is_hit` from
    // them: it would run every OwnerIsHit reaction on a hit that did nothing, which nothing here proves).
    if (standing_effect(owner, aoc::abilities::kDodgeTrackerEffect)) return;
    if (const auto held = standing_effect(owner, aoc::abilities::kDodgeEvasionEffect)) take_off(owner, *held, Clock::now());
}

bool EffectEngine::break_stealth(uint64_t actor, Clock::time_point now) {
    // Retail ABaseCharacter::BreakStealth (protocol-ref, protocol notes): collect every active
    // bAppliesStealth effect, then remove each with RemovalReason::Removed (byte 3).
    const auto view = world_.view(actor);
    if (!view) return false;
    std::vector<aoc::world::StatusEffect> stealth_effects;
    for (const auto& on : view->effects) {
        if (on.removed || (on.expires.time_since_epoch().count() && on.expires <= now)) continue;
        if (aoc::world::grants_stealth(on.record)) stealth_effects.push_back(on);
    }
    bool broke = false;
    for (const auto& held : stealth_effects)
        if (take_off(actor, held, now, aoc::world::RemovalReason::Removed)) broke = true;
    return broke;
}

bool EffectEngine::dodge_gated_effect(uint64_t effect_id) {
    return effect_id == aoc::abilities::kDodgeEvasionEffect || effect_id == aoc::abilities::kDodgeTrackerEffect;
}

void EffectEngine::dodge_pressed(const std::string& owner_key, uint64_t actor, uint64_t ability,
                                 const aoc::world::CharacterSnapshot& before, Clock::time_point now) {
    if (!actor) return;
    auto use = use_of(before, 1.0f, false);
    use.owner_key = owner_key;
    use.consumed_ability = ability;
    // The caster here is the snapshot before the payment, not the live recipient `number_of` would otherwise
    // name for a self-landing (it sets this flag from owner_key == actor): the Stamina read must be the old one.
    use.target_is_instigator = false;
    Chain chain;
    chain.use = &use;
    // Evasion goes on through the engine, into the status list, so its clock end, its EndHit (Exertion) and
    // `end_dependants` run; `put_on` fires its pre_apply once, under the hit's own requirement. The sheet list
    // `apply_effect_request` fills is aged out silently (`Character::age_effects`) and `expire` never sees it.
    // Each under its record's own duration (0.5 s on both) and, for the Tracker, its own requirement, which
    // `put_on` asks.
    for (const uint64_t id : {aoc::abilities::kDodgeEvasionEffect, aoc::abilities::kDodgeTrackerEffect}) {
        const auto* record = records_.find_by_id(id);
        if (!record) continue;
        aoc::abilities::AppliedEffect applied;
        applied.effect = record->name;
        applied.effect_id = record->id;
        sink_.effect_dealt(owner_key, actor, put_on(applied, owner_key, actor, now, ability, chain), ability);
    }
}

void EffectEngine::end_dependants(uint64_t actor, const aoc::abilities::EffectRecord& record, Clock::time_point now) {
    // Retail ends General_Stamina_Dodge_EvasiveManeuver (empty EffectDuration) with
    // General_Stamina_Dodge_NotUsingAbility_Fragility, a Tick fragility on `!IsUsingAbility(GetOwner(), Dodge)`
    // (FragileEffectDef.json:1283-1311). This server keeps no per-ability "is using" tick for it, so it ends
    // with General_Dodge_Evasion, which stands 0.5 s from the same press: an approximation of that fragility
    // (docs/open-defects.md, "Evasive Maneuver ends with Dodge's Evasion").
    constexpr uint64_t kEvasiveManeuver = 0x5429e67067d50001ULL;
    if (record.id != aoc::abilities::kDodgeEvasionEffect) return;
    if (const auto held = standing_effect(actor, kEvasiveManeuver)) take_off(actor, *held, now);
}

void EffectEngine::owner_is_hit_npc(const std::string& owner_key, uint64_t owner,
                                         aoc::world::ReactionEvent event, uint64_t instigator) {
    const auto creature = aoc::world::npc_owner_actor(owner_key);
    if (!creature || *creature != owner) return;
    const auto use = sink_.use_for(owner_key);
    if (!use || !use->creature_caster) return;
    owner_is_hit(owner_key, owner, std::move(event), instigator);
}

void EffectEngine::ability_consumed(const std::string& owner_key, uint64_t owner, uint64_t ability,
                      const std::vector<std::string>& ability_tags, const std::string& ability_name) {
    aoc::world::ReactionEvent event;
    event.ability = ability;
    event.ability_tags = ability_tags;
    event.ability_name = ability_name;
    event.source_record = ability;
    event.source_type = aoc::abilities::kAbilityRecordType;
    // Proc fragilities are native effect break rules, separate from reactions.
    // Thrash Last listens to Consume and tests the exact exported skill list
    // (client type layout; docs/rogue-parity-audit.md).
    const auto now = aoc::world::EffectClock::now();
    const auto caster = sink_.caster(owner_key);
    auto use = caster ? use_of(*caster, 1.0f, true) : aoc::world::EffectUse{};
    use.owner_key = owner_key;
    use.consumed_ability = ability;
    if (const auto view = world_.view(owner)) {
        for (const auto& held : view->effects) {
            if (held.removed || (held.expires.time_since_epoch().count() && held.expires <= now)) continue;
            const auto* record = records_.find_by_id(held.record);
            if (!record) continue;
            for (const auto& fragile : record->proc_fragilities) {
                if (fragile.on_owner_hits) continue;
                if (!passes(fragile.should_break_effect_immediately, owner, now, fragile.name,
                    &use, &held.tags, &event, &held)) continue;
                take_off(owner, held, now);
                break;
            }
        }
    }
    react(owner_key, owner, event, {}, owner, Bound::AbilityConsume);
}

void EffectEngine::owner_dies(const std::string& owner_key, uint64_t owner, uint64_t killer) {
    aoc::world::ReactionEvent event;
    event.owner_is_instigator = owner == killer;
    react(owner_key, owner, event, {}, killer, Bound::OwnerDies);
}

std::optional<double> EffectEngine::amount_of(const aoc::abilities::EffectMagnitude& magnitude, uint64_t actor,
                                Clock::time_point now,
                                const aoc::world::EffectUse* use,
                                const std::vector<std::string>* tags,
                                const aoc::world::ReactionEvent* event,
                                const std::vector<std::pair<uint64_t, double>>* hit_terms) const {
    const auto bindings = magnitude.bindings();
    if (native_burning_values_ && tags && magnitude.stat == "Status_Burning"
        && magnitude.value.find(aoc::abilities::EffectMagnitude::kBurnFormula) != std::string::npos) {
        if (!design_ || !use || !use->caster_stat) return std::nullopt;
        const bool physical = aoc::abilities::has_tag(*tags, "ability.PhysicalScalingOverride");
        const bool magical = aoc::abilities::has_tag(*tags, "Element.Magical");
        if (!physical && !magical) return std::nullopt;
        const auto known = [&](const char* name) {
            const auto* stat = design_->definition_named(name);
            const auto value = stat ? use->caster_stat(stat->id) : std::nullopt;
            return value && std::isfinite(*value);
        };
        if (!known(physical ? "PhysicalPower" : "MagicalPower") || !known("Corruption_Tier")
            || (!physical && aoc::abilities::has_tag(*tags, "Element.Magical.Fire") && !known("FireDamage")))
            return std::nullopt;
        // Installed term-table defaults, also used by the legacy Conflagrating unit reader below.
        constexpr uint64_t kNpcLevelPenaltyMit = 0x5429e89b743001c9ULL;
        constexpr uint64_t kNpcLevelPenaltyDmg = 0x5429e89b743301caULL;
        std::vector<std::pair<uint64_t, double>> terms{
            {aoc::abilities::EffectMagnitude::kBaseTerm, 1.0}, {kNpcLevelPenaltyMit, 1.0}, {kNpcLevelPenaltyDmg, 1.0}};
        for (const auto& [id, expression] : bindings) {
            const auto value = number_of(expression, actor, now, magnitude.name, use, tags, event, nullptr, &terms);
            if (!value || !std::isfinite(*value)) return std::nullopt;
            const auto bound = std::find_if(terms.begin(), terms.end(), [&](const auto& term) { return term.first == id; });
            if (bound == terms.end()) terms.emplace_back(id, *value);
            else bound->second = *value;
        }
        aoc::world::ReactionEvent burning;
        burning.tags = *tags;
        // BurnFormula captures source power/Fuse and the player rate now; workers spend that budget without rescaling it.
        const auto value = number_of(magnitude.value, actor, now, magnitude.name, use, tags, &burning, nullptr, &terms);
        const double rate = use->creature_caster
            ? 1.0
            : aoc::live_rates::factor(aoc::live_rates::Rate::DamagePlayer) *
              aoc::balance::combat_factor(sink_.is_player_actor(actor) ? aoc::balance::CombatRate::PlayerDamagePvp
                                                                       : aoc::balance::CombatRate::PlayerDamagePve);
        return value && std::isfinite(*value) && *value >= 0 ? std::optional(*value * rate) : std::nullopt;
    }
    const auto asked = [&](uint64_t id) {
        const auto spelled = ":" + std::to_string(id) + "$";
        if (magnitude.value.find(spelled) != std::string::npos) return true;
        return std::any_of(bindings.begin(), bindings.end(),
                           [&](const auto& bound) { return bound.second.find(spelled) != std::string::npos; });
    };
    const bool reads_its_own_terms = std::any_of(bindings.begin(), bindings.end(),
                                                  [&](const auto& bound) { return asked(bound.first); });
    // (playtest 932faea0) A value that ends in native code (`native_value`:
    // DamageMod, HealingMod and BurnFormula) stays on the raw term, and so
    // does an amount written as a share of the hit that triggered it
    // (`reads_hit_event`) with no such hit here.
    if (magnitude.native_value() || magnitude.stat == "Health" || bindings.empty() || !reads_its_own_terms
        || (!event && magnitude.reads_hit_event())) {
        auto raw = number_of(magnitude.amount(), actor, now, magnitude.name, use, tags, event, nullptr, hit_terms);
        // `Bard_Song_Hymn_ManaGain_AOE` (0x5429e5cb82f61706) and `Bard_Song_Hymn_ManaGain_ST`
        // (0x5429e6798023008d) carry `terms` + `term_ids` (`[kBaseAddTerm, kMaxTerm]`) and no
        // `value` in `design/effect-records.json`; their trigger in `design/ability-damage.json:1146`
        // and `:1164` is:
        //   const mana = GetStat(GetTarget(), Mana);
        //   const maxMana = GetStat(GetTarget(), MaxMana);
        //   const magic = GetStat(GetInstigator(), MagicalPower);
        //   const tot = GetTerm(kBaseAddTerm) + GetTerm(kMaxTerm) * magic;
        //   Lerp(tot*2.0, tot, mana/maxMana)
        // When `maxMana == 0`, `mana / maxMana` evaluates to `0` (`stats/stat_expression.h:608`,
        // uncited on the wire), so `Lerp(tot * 2.0, tot, 0)` yields `2.0 * tot`.
        if (raw && magnitude.value.empty() && magnitude.stat == "Mana"
            && magnitude.terms.size() == 2 && magnitude.term_ids.size() == 2
            && magnitude.term_ids[0] == aoc::abilities::EffectMagnitude::kBaseAddTerm
            && magnitude.term_ids[1] == aoc::abilities::EffectMagnitude::kMaxTerm) {
            const double magic = use && use->caster_stat
                ? static_cast<double>(use->caster_stat(aoc::world::kMagicalPowerStat).value_or(0.0f))
                : 0.0;
            if (const auto max_term = number_of(magnitude.terms[1], actor, now, magnitude.name, use, tags, event))
                *raw += *max_term * magic;
            double ratio = 0.0;
            if (const auto view = world_.view(actor)) {
                const double max_mana = static_cast<double>(view->stat_of("MaxMana"));
                if (max_mana != 0.0)
                    ratio = static_cast<double>(view->stat_of("Mana")) / max_mana;
            }
            *raw = *raw * (2.0 - ratio);
        }
        // Fuse's x1.5 on a burn laid on a Shocked target
        // (`formula_damage_mult`); a no-op for every magnitude this does
        // not apply to.
        return raw ? std::optional<double>(*raw * formula_damage_mult(magnitude, actor, now, use, tags, event))
                   : raw;
    }
    // The term alone is still the answer when the whole expression cannot
    // be evaluated: a magnitude whose value asks something this server has
    // no answer for keeps the number it had rather than losing its modifier.
    if (const auto whole = whole_value(magnitude, actor, now, use, tags, event, false, hit_terms)) return whole;
    return number_of(magnitude.amount(), actor, now, magnitude.name, use, tags, event, nullptr, hit_terms);
}

std::optional<double> EffectEngine::whole_value(const aoc::abilities::EffectMagnitude& magnitude, uint64_t actor,
                                                Clock::time_point now, const aoc::world::EffectUse* use,
                                                const std::vector<std::string>* tags,
                                                const aoc::world::ReactionEvent* event,
                                                bool damage_mod_as_power,
                                                const std::vector<std::pair<uint64_t, double>>* hit_terms) const {
    std::vector<std::pair<uint64_t, double>> bound;
    // What the hit that carries this magnitude bound (`Bard_Gambit` on `Bard_Misc_Gambit_Solace`,
    // whose Lerp reads `GetTerm(Bard_Gambit)`); the magnitude's own terms below win on a shared id.
    if (hit_terms) bound = *hit_terms;
    for (const auto& [id, expression] : magnitude.bindings()) {
        const auto value = number_of(expression, actor, now, magnitude.name, use, tags, event, nullptr, hit_terms);
        if (!value) continue;
        const auto own = std::find_if(bound.begin(), bound.end(), [&](const auto& term) { return term.first == id; });
        if (own == bound.end()) bound.emplace_back(id, *value);
        else own->second = *value;
    }
    return number_of(magnitude.value, actor, now, magnitude.name, use, tags, event, nullptr, &bound, false,
                     damage_mod_as_power);
}

std::pair<std::optional<float>, std::optional<float>> EffectEngine::stat_bounds(
        const std::string& stat, uint64_t actor, Clock::time_point now,
        const aoc::world::EffectUse* use) const {
    const auto* definition = design_ ? design_->definition_named(stat) : nullptr;
    if (!definition) return {std::nullopt, std::nullopt};
    const auto bound = [&](const std::string& source) -> std::optional<float> {
        if (source.empty()) return std::nullopt;
        const auto value = number_of(source, actor, now, stat, use);
        return value ? std::optional<float>(static_cast<float>(*value)) : std::nullopt;
    };
    return {bound(definition->value_min), bound(definition->value_max)};
}

bool EffectEngine::multiplies(const std::string& stat) const {
    const auto* definition = design_ ? design_->definition_named(stat) : nullptr;
    return definition && definition->multiplies_mods();
}

double EffectEngine::formula_damage_mult(const aoc::abilities::EffectMagnitude& magnitude, uint64_t actor,
                                         Clock::time_point now, const aoc::world::EffectUse* use,
                                         const std::vector<std::string>* tags,
                                         const aoc::world::ReactionEvent* event) const {
    // Only a non-scaled, non-Health amount (a burn's Status_Burning):
    // a damage magnitude's DamageMult is DamageMod's own native
    // CalculateDamageMultiplier(), which this cannot answer (review).
    if (!design_ || magnitude.scaled() || magnitude.stat == "Health") return 1.0;
    const uint64_t damage_mod_eq = design_->damage_mod_equation_id();
    const uint64_t damage_mult_term = design_->damage_mult_term_id();
    if (!damage_mod_eq || !damage_mult_term) return 1.0;
    const auto marker = "$#" + std::to_string(aoc::stats::kStatFormulaType) + ":";
    const auto at = magnitude.value.find(marker);
    if (at == std::string::npos) return 1.0;
    const auto digits_at = at + marker.size();
    const auto end = magnitude.value.find('$', digits_at);
    if (end == std::string::npos) return 1.0;
    uint64_t formula_id = 0;
    try { formula_id = std::stoull(magnitude.value.substr(digits_at, end - digits_at)); }
    catch (const std::exception&) { return 1.0; }
    const auto* formula = design_->formula(formula_id);
    if (!formula || formula->equation != damage_mod_eq) return 1.0;
    const auto term = std::find_if(formula->terms.begin(), formula->terms.end(),
        [damage_mult_term](const aoc::stats::StatTerm& t) { return t.id == damage_mult_term; });
    if (term == formula->terms.end()) return 1.0;
    const auto mult = number_of(term->value, actor, now, magnitude.name, use, tags, event);
    if (!mult) {
        spdlog::debug("[Combat] {}'s DamageMult could not be evaluated; amount unchanged", magnitude.name);
        return 1.0;
    }
    return *mult;
}

void EffectEngine::hold_down(uint64_t actor, const std::string& effect,
                             const std::vector<std::pair<std::string, float>>& moved) {
    for (const auto& [stat, amount] : moved) {
        // A stat that multiplies its modifiers is not moved at all: a
        // running total of multiplied modifiers means nothing -- -0.15
        // on `MagicalMitigation` is x1.15 on what gets through, and two
        // such are x1.3225, not "-0.3" -- so whoever reads the stat
        // folds the modifiers of the effects standing on the combatant
        // (`fold_mods`), and the effect itself is the record
        // (fix/multiplied-stat-mods).
        if (multiplies(stat)) {
            spdlog::debug("[Combat] {} holds {} {:+.4f} while it lasts, multiplied in",
                          effect, stat, amount);
            continue;
        }
        // No bounds on these, deliberately. What an effect holds down is
        // a difference from what the stat chain says, not the stat
        // itself, and `MagicalMitigation` carries `value_min 0` -- the
        // bound belongs to the total and would cut a -0.15 to nothing
        // here. `target_mitigation` clamps the sum where it reads it.
        const auto value = world_.move_stat(actor, stat, amount,
                                            std::optional<float>(-1e6f),
                                            std::optional<float>(1e6f));
        spdlog::debug("[Combat] {} moves {} by {:.4f} to {:.4f} while it lasts",
                      effect, stat, amount, value);
    }
}

void EffectEngine::give_back(uint64_t actor, const std::string& stat, float amount) {
    // A multiplied modifier was never moved: it goes when the effect
    // that held it does.
    if (multiplies(stat) || amount == 0.0f) return;
    auto low = -1e6f;
    if (amount > 0) {
        const auto view = world_.view(actor);
        const auto held_down = view && std::any_of(view->effects.begin(), view->effects.end(),
            [&](const aoc::world::StatusEffect& on) {
                return std::any_of(on.moved.begin(), on.moved.end(),
                                   [&](const auto& mod) { return mod.first == stat && mod.second < 0; });
            });
        if (!held_down) low = 0.0f;
    }
    world_.move_stat(actor, stat, -amount, std::optional<float>(low), std::optional<float>(1e6f));
    if (design_) for (const auto& passive : design_->positive_stat_passives()) {
        if (stat == passive.stat_name && standing(actor, passive.effect_id)) {
            const auto view = world_.view(actor);
            if (!view || view->stat_of(passive.stat_name) <= 0.0f) revoke(actor, passive.effect_id);
        }
    }
}

void EffectEngine::bind_hit_terms(const aoc::abilities::EffectHit& fired, uint64_t actor,
                    Clock::time_point now, Chain& chain) {
    chain.hit_terms.clear();
    for (const auto& term : fired.input_terms) {
        if (term.optional && !passes(term.filter, actor, now, fired.name, chain.use)) continue;
        const auto value = number_of(term.value, actor, now, fired.name, chain.use);
        if (!value) continue;
        chain.hit_terms.emplace_back(term.term_id, *value);
    }
    // Then what the hit that fired this one kept for it, where this hit
    // binds no term of the same id itself.
    for (const auto& kept : chain.kept_terms)
        if (std::none_of(chain.hit_terms.begin(), chain.hit_terms.end(),
                         [&](const auto& own) { return own.first == kept.first; }))
            chain.hit_terms.push_back(kept);
}

void EffectEngine::fire_list(const std::vector<std::string>& hits, uint64_t actor,
               const aoc::world::NpcEffect& effect, Clock::time_point now, bool ticking) {
    if (ticking && effect.cached_tick_damage) {
        if (effect.removed || !world_.alive(actor)
            || (effect.expires.time_since_epoch().count() && effect.expires <= now)) return;
        std::vector<EffectDamage> dealt;
        for (const auto& cached : *effect.cached_tick_damage) {
            const auto* hit = records_.hit_by_id(cached.hit);
            if (!hit || std::find(hits.begin(), hits.end(), hit->name) == hits.end()) continue;
            EffectDamage damage{hit->name, cached.hit, cached.magnitude, cached.amount, cached.flat};
            damage.native_damage = cached.native;
            damage.heal_flags = cached.flags;
            damage.confirmation_source = EffectHitSource{aoc::stats::kEffectType, effect.record, true, true};
            damage.pvp_force = effect.pvp_force;
            damage.origin_reaction = effect.origin_reaction;
            dealt.push_back(std::move(damage));
        }
        sink_.effect_dealt(effect.instigator, actor, dealt, effect.source_ability, effect.record);
        return;
    }
    const auto caster = sink_.caster(effect.instigator);
    std::optional<aoc::world::EffectUse> use;
    if (caster) {
        use = use_of(*caster, effect.charge, false);
        // Whose effect this is, for `GetEffectInstigator()`, as
        // `fire_removed` already tells it: every Spirit Shred tick's
        // `Summoner_Hex_1s` asks it before taking a second off the caster's
        // own Hex, and refused, the mark never came sooner (R3-5).
        use->owner_key = effect.instigator;
        // A regen meal's tick reads the meal it was eaten from (playtest 5fa4947f).
        use->consumed_ability = effect.source_ability;
        if (abilities_)
            use->reviewed_item_hit = aoc::combat::reviewed_item_hit(abilities_->find(effect.source_ability));
    } else if ((use = sink_.use_for(effect.instigator))) {
        // An effect a creature put on: its ticks are the creature's (round
        // 2, stage 2.7; `fire`'s creature coefficient).
        use->consumed_ability = effect.source_ability;
    }
    // A Music chain's progress counts from its song's start; any other
    // standing effect's from its own (`NpcEffect::progress_since`).
    if (use) use->progress_since = effect.progress_since ? effect.progress_since
                                                         : std::optional(effect.applied);
    if (use) use->pvp_force = effect.pvp_force;
    if (use && ticking) use->tick_count = effect.ticks + 1;
    Chain chain;
    chain.use = use ? &*use : nullptr;
    chain.source_effect = effect.record;
    chain.source_zone = effect.source_zone;
    chain.origin_reaction = effect.origin_reaction;
    if (ticking)
        chain.confirmation_source = EffectHitSource{aoc::stats::kEffectType, effect.record, true, true};
    std::vector<EffectDamage> dealt;
    for (const auto& name : hits) {
        auto from = fire(name, actor, now, effect.instigator, effect.source_ability, chain);
        const auto* tick_hit = ticking ? records_.hit(name) : nullptr;
        for (auto& damage : from) {
            damage.pvp_force = effect.pvp_force;
            damage.origin_reaction = effect.origin_reaction;
            // ProcEffectTick's actual TickHits carry the ticking record and
            // prediction(1,1), including legacy coefficient receipts. Keep a
            // native receipt or a recursive child's own source unchanged.
            if (tick_hit && damage.hit_id == tick_hit->id && !damage.confirmation_source)
                damage.confirmation_source = chain.confirmation_source;
        }
        dealt.insert(dealt.end(), from.begin(), from.end());
    }
    // `effect.record`: this whole `dealt` is one standing effect's own
    // hits, ticking, so a reaction trigger that asks whose record the
    // hit came from means this effect, not the ability that put it on.
    sink_.effect_dealt(effect.instigator, actor, dealt, effect.source_ability, effect.record);
}

namespace {
/// Whether a reaction's own move of `stat` on its owner is confirmed to
/// them (`IEffectSink::effect_moved`).
bool confirms_move(std::string_view stat) {
    // Retail confirms a reaction's own Mana and Stamina to their owner:
    // Refreshing Followthrough's Mana on a finisher (Refreshing
    // Followtrough.pcap t=14.988, under reaction 0x5429e5d52f250532) and
    // the dodge's Recuperation Stamina (Cleric_Stamina/Dodge/recuperation.pcap
    // t=6.728, +5 under General_Stamina_Dodge_RecuperationTrigger
    // 0x5429e67145c80014). A class resource is not confirmed, though its
    // magnitude carries `shows_text` too: `Cleric_DivinePower_Gen_Damage`
    // answers every damaging hit a Cleric lands, and none of the 299
    // confirmations in Ward.pcap and Refreshing Followtrough.pcap, nor
    // Smite's in smite_range.pcap, is its; `Ranger_Focus_Cost` answers
    // every Barrage hit, and none of ranger_skill_barrage.pcap's 15 is.
    // Tank_Courage and Summoner_Essence are held to the same (bug #14).
    return stat == "Mana" || stat == "Stamina";
}
}  // namespace

void EffectEngine::move_stats(const aoc::abilities::EffectHit& fired, uint64_t actor,
                Clock::time_point now, const aoc::world::EffectUse* use,
                const aoc::world::ReactionEvent* event, const std::string* owner_key,
                uint64_t reaction, std::string_view paid_stat, uint64_t gain_source, uint64_t gain_type,
                const std::vector<std::pair<uint64_t, double>>* hit_terms) {
    for (const auto* magnitude : records_.moved_by(fired.name)) {
        if (magnitude->stat.empty() || magnitude->stat == "Health") continue;
        if (!paid_stat.empty() && magnitude->stat == paid_stat) continue;
        std::optional<double> amount;
        if (aoc::combat::StatDrainCoefficient::applies(*magnitude)) {
            if (const auto view = world_.view(actor)) {
                aoc::world::EffectContext context(*view, design_, now, use, &fired.tags, this, event, relationships_,
                                                  hit_terms);
                context.set_clock_epoch(started_);
                amount = aoc::combat::StatDrainCoefficient::evaluate(*magnitude, context);
            }
        } else {
            amount = amount_of(*magnitude, actor, now, use, &fired.tags, event, hit_terms);
        }
        if (!amount) continue;
        if (magnitude->scaled()) { move_scaled(*magnitude, *amount, use, actor, now, fired.name); continue; }
        // A reaction's shown move is confirmed to its owner, and what it
        // gained is told beside what it asked: read the stat first. Only
        // on a vital retail confirms (`confirms_move`), however the
        // magnitude reads its `shows_text`.
        const bool shown = reaction && owner_key && magnitude->shows_text && confirms_move(magnitude->stat);
        // An ability's own landing (Hymn of the Mind's Mana) is confirmed the
        // way a heal is: the number is drawn off the magnitude, so a gain
        // that is only a pool change shows nothing. Only a vital the client
        // draws (`confirms_move`); a reaction has its own retail-confirmed
        // form above.
        const bool gains = !reaction && gain_source && owner_key && magnitude->shows_text
                           && confirms_move(magnitude->stat) && *amount > 0;
        const auto before_view = shown || gains ? world_.view(actor) : std::nullopt;
        const float before = before_view ? before_view->stat_of(magnitude->stat) : 0.0f;
        // A hit's own magnitude on a multiplying stat is not moved into a
        // running total either, for the reason `put_on` already skips one
        // there (`multiplies`, above): `ApplyStatMod_Internal` (protocol-ref)
        // takes no argument for where a modifier came from, so a hit's own
        // and an effect's own fold through the same code, into the stat's
        // accumulator (protocol-ref-protocol-ref), and only
        // `RemoveEffectStacks` (calls to `RevertStatMod_Internal` at
        // protocol-ref and protocol-ref) ever undoes one -- and only over an
        // effect's own `AppliedStatMods`, never a hit's
        // (protocol notes; docs/open-defects.md, "A hit's own
        // magnitude on a multiplying stat"; fix/multiplied-hit-magnitude).
        if (multiplies(magnitude->stat)) {
            spdlog::debug("[Combat] {} on {} is multiplied in by the client, not kept",
                          magnitude->name, magnitude->stat);
            continue;
        }
        const auto [low, high] = stat_bounds(magnitude->stat, actor, now, use);
        const auto value = world_.move_stat(actor, magnitude->stat,
                                            static_cast<float>(*amount), low, high);
        spdlog::debug("[Combat] {} moves {} by {:.4f} to {:.4f}", magnitude->name,
                      magnitude->stat, *amount, value);
        say_gain(actor, magnitude->stat, static_cast<float>(*amount), value, fired.name);
        if (gains && before_view)
            sink_.effect_gained(*owner_key, actor,
                                {fired.name, fired.id, magnitude->id, *amount, false, magnitude->stat},
                                value - before, gain_type, gain_source);
        if (shown && before_view)
            sink_.effect_moved(*owner_key, actor,
                               {fired.name, fired.id, magnitude->id, *amount, false, magnitude->stat},
                               value - before, reaction);
    }
}

void EffectEngine::move_flat_health(const aoc::abilities::EffectHit& fired, uint64_t actor,
                                    Clock::time_point now, const std::string& owner_key,
                                    uint64_t from_ability, const Chain& chain) {
    if (fired.targets & aoc::world::affected_target::kEnemy) return;
    for (const auto* magnitude : records_.moved_by(fired.name)) {
        if (magnitude->stat != "Health" || magnitude->scaled() || magnitude->native_value()) continue;
        const auto amount = amount_of(*magnitude, actor, now, chain.use, &fired.tags, chain.event, &chain.hit_terms);
        if (!amount || !std::isfinite(*amount) || *amount == 0.0) continue;
        if (*amount > 0.0) {
            restore_flat(fired, *magnitude, *amount, actor, owner_key, from_ability, chain.source_effect,
                         chain.confirmation_source ? &*chain.confirmation_source : nullptr, 0,
                         chain.use ? chain.use->pvp_force : std::nullopt);
        } else {
            const auto [low, high] = stat_bounds("Health", actor, now, chain.use);
            const float floor = std::max(1.0f, low.value_or(1.0f));
            world_.move_stat(actor, "Health", static_cast<float>(*amount), floor, high);
        }
    }
}

void EffectEngine::move_scaled(const aoc::abilities::EffectMagnitude& magnitude, double coefficient,
                 const aoc::world::EffectUse* use, uint64_t actor, Clock::time_point now,
                 const std::string& by_hit) {
    const auto scaled = scaled_amount(magnitude, coefficient, use, actor);
    if (!scaled) return;
    const auto [low, high] = stat_bounds(magnitude.stat, actor, now, use);
    const auto by = static_cast<float>(magnitude.heals() ? *scaled : -*scaled);
    const auto value = world_.move_stat(actor, magnitude.stat, by, low, high);
    spdlog::info("[Combat] {} moves {} on actor {:#x} by {:.0f} to {:.0f} ({:.2f} x power)",
                 by_hit, magnitude.stat, actor, by, value, coefficient);
    say_gain(actor, magnitude.stat, by, value, by_hit);
}

void EffectEngine::say_gain(uint64_t actor, const std::string& stat, float by, float value,
                            const std::string& from) {
    if (stat != "Mana" || by <= 0) return;
    spdlog::info("[Gain] {} (Mana now {:.0f})",
                 aoc::abilities::gain_text(fmt::format("actor {:#x}", actor), by, by, stat, from), value);
}

void EffectEngine::say_heal(uint64_t actor, float restored, double asked, const std::string& from) {
    spdlog::info("[Gain] {}", aoc::abilities::gain_text(fmt::format("actor {:#x}", actor), restored, asked,
                                                         "Health", from));
}

std::optional<double> EffectEngine::scaled_amount(const aoc::abilities::EffectMagnitude& magnitude,
                                    double coefficient, const aoc::world::EffectUse* use,
                                    uint64_t actor) const {
    if (!use || !use->caster_stat) {
        spdlog::debug("[Combat] {} has no caster to scale by", magnitude.name);
        return std::nullopt;
    }
    return magnitude.heals() ? scaled_heal(coefficient, *use, actor) : scaled_by_power(coefficient, *use);
}

std::optional<double> EffectEngine::scaled_heal(double coefficient, const aoc::world::EffectUse& use,
                                  uint64_t actor) const {
    if (!use.caster_stat) return std::nullopt;
    const auto stat = [&](uint64_t id) { return static_cast<double>(use.caster_stat(id).value_or(0.0f)); };
    const double power = stat(aoc::world::kHealingPowerStat);
    if (!(power > 0)) {
        // Said out loud (playtest). This is the second way a heal can vanish
        // without a trace -- the first was a coefficient written as an
        // expression -- and a heal that quietly does nothing is the
        // hardest kind of bug to find from inside the game.
        spdlog::warn("[Combat] A heal of {:.2f} was asked of a caster with no HealingPower, "
                     "and nothing was restored", coefficient);
        return std::nullopt;
    }
    return heal_multiplied(coefficient * power, use, actor);
}

double EffectEngine::heal_multiplied(double amount, const aoc::world::EffectUse& use, uint64_t actor) const {
    const auto stat = [&](uint64_t id) {
        return use.caster_stat ? static_cast<double>(use.caster_stat(id).value_or(0.0f)) : 0.0;
    };
    const double add = 1.0 + stat(aoc::world::kPowerAddMultStat)
                     + stat(aoc::world::kMagicalPowerAddMultStat)
                     + stat(aoc::world::kHealingAddMultStat);
    // HealingMod multiplies these stats directly; their native definitions
    // permit zero. Only an absent stat uses the default multiplier of one.
    // docs/cleric-fixes.md, HealingMod/HealM.
    const auto mult = [&](uint64_t id) {
        return use.caster_stat ? static_cast<double>(use.caster_stat(id).value_or(1.0f)) : 1.0;
    };
    double received = 1.0;
    if (const auto view = world_.view(actor)) received += view->stat_of("HealingReceivedAddMult");
    return amount * add * mult(aoc::world::kPowerMultStat) * mult(aoc::world::kMagicalPowerMultStat)
         * mult(aoc::world::kHealingMultStat) * received * use.caster_xp_debt_dampening;
}

std::optional<double> EffectEngine::scaled_by_power(double coefficient, const aoc::world::EffectUse& use) const {
    if (!use.caster_stat) return std::nullopt;
    const auto stat = [&](uint64_t id) { return static_cast<double>(use.caster_stat(id).value_or(0.0f)); };
    const double power = std::max(stat(aoc::world::kMagicalPowerStat), stat(aoc::world::kPhysicalPowerStat));
    if (!(power > 0)) return std::nullopt;
    return coefficient * power;
}

std::optional<double> EffectEngine::held_amount(const aoc::abilities::EffectMagnitude& magnitude, uint64_t actor,
                                                Clock::time_point now, const aoc::world::EffectUse* use,
                                                const std::vector<std::string>* tags,
                                                const aoc::world::ReactionEvent* event,
                                                const std::vector<std::pair<uint64_t, double>>* hit_terms) const {
    const auto amount = amount_of(magnitude, actor, now, use, tags, event, hit_terms);
    if (!amount) return std::nullopt;
    if (!magnitude.scaled()) return *amount;
    const auto scaled = scaled_amount(magnitude, *amount, use, actor);
    if (!scaled) return std::nullopt;
    return magnitude.heals() ? *scaled : -*scaled;
}

const aoc::world::StatusEffect* EffectEngine::standing(uint64_t actor, uint64_t effect_id, Clock::time_point now) const {
    const auto view = world_.view(actor);
    if (!view) return nullptr;
    standing_view_ = view->effects;
    for (const auto& effect : standing_view_) {
        if (effect.expires.time_since_epoch().count() && effect.expires <= now) continue;
        if (effect.record == effect_id) return &effect;
    }
    return nullptr;
}

void EffectEngine::cache_conflagrating(aoc::world::StatusEffect& effect,
        const aoc::abilities::EffectRecord& record, uint64_t actor,
        Clock::time_point now, const Chain& chain) {
    // (#518) Rogue_Sap_Drain is the same shape as #451's Conflagration: its tick is
    // `min(GetEffectCount(GetTarget(), Status_Poisoned), 10) * DamageMod`, and the
    // Sap hit that puts it on also fires Rogue_Sap_Dispel, which takes the poison
    // off before the first tick. Read then, every tick came to the same flat amount
    // at 1 stack and at 10. Priced here, as the drain goes on, it reads the stacks
    // the Sap consumed.
    const bool sap_drain = record.name == "Rogue_Sap_Drain";
    if ((record.name != "Status_Conflagrating" && !sap_drain) || record.recalculate_on_tick || !chain.use) return;
    const auto caster = sink_.caster(effect.instigator);
    if (!caster) return;
    // The installed Conflagration tick is only its Health DamageMod.
    // Keep other hit side effects on their existing dispatch path.
    const auto health_only = [](const aoc::abilities::EffectHit* hit) {
        return hit && hit->effects.empty() && hit->self_effects.empty() && hit->recursive.empty()
            && hit->removes.empty() && hit->modifies.empty() && hit->modify_cooldowns.empty()
            && hit->progress_modifiers.empty() && hit->resurrect.empty();
    };
    if (sap_drain) {
        // #451: the tick's BaseAdd is `GetStat(GetTarget(), Status_Burning) / 8 * 1.3`,
        // and this effect's apply hit (Status_BurningStatDispel) zeroes Status_Burning, so
        // read at each tick a Mage's Conflagration came to nothing. Price it once, now,
        // as the ordinary tick does (`fire_list`'s use, `fire`'s `amount_of`), and let
        // `land_effect_damage` scale the coefficient at each tick as before.
        auto use = use_of(*caster, effect.charge, false);
        use.owner_key = effect.instigator;
        use.consumed_ability = effect.source_ability;
        std::vector<aoc::world::StatusEffect::CachedTickDamage> prepared;
        for (const auto& name : record.tick) {
            const auto* hit = records_.hit(name);
            if (!health_only(hit)) return;
            for (const auto* magnitude : records_.moved_by(name)) {
                if (magnitude->stat != "Health" || !magnitude->damages()) return;
                // `amount_of` keeps a Health magnitude on its bare Base term, which drops the drain's
                // `min(poisons, 10) *`; `damage_coefficient` reads the whole value, linear in DamageMod.
                const auto amount = sap_drain ? damage_coefficient(*magnitude, actor, *caster, now)
                                              : amount_of(*magnitude, actor, now, &use, nullptr, nullptr);
                if (amount && *amount > 0)
                    prepared.push_back({hit->id, magnitude->id, *amount, 0, /*flat=*/false, /*native=*/false});
            }
        }
        effect.cached_tick_damage = std::move(prepared);
        return;
    }
    auto use = *chain.use;
    use.owner_key = effect.instigator;
    double burning_unit = 1.0;
    if (!native_burning_values_) if (const auto target = world_.view(actor)) {
        const auto worker = std::find_if(target->effects.begin(), target->effects.end(), [&](const auto& held) {
            return held.name == "Status_BurningStat" && !held.removed
                && (!held.expires.time_since_epoch().count() || held.expires > now);
        });
        if (worker != target->effects.end()) {
            // Shared Burning stores coefficients. Convert the snapshot without changing the shared pool's units.
            const auto source_caster = sink_.caster(worker->instigator);
            auto source_use = source_caster ? std::optional(use_of(*source_caster, worker->charge, false))
                                           : sink_.use_for(worker->instigator);
            const auto* source_hit = records_.hit("Status_BurningStatTick_Dmg");
            const auto* burn = records_.magnitude("Cleric_Judgment_BurningStat");
            if (!design_ || !source_use || !source_hit || !burn) return;
            source_use->owner_key = worker->instigator;
            source_use->consumed_ability = worker->source_ability;
            aoc::world::ReactionEvent source_event;
            source_event.hit_record = source_hit->id; source_event.hit_name = source_hit->name;
            source_event.tags = source_hit->tags;
            // CL439850 table325: BaseValue defaults to 1, both omitted
            // NPC_LevelPenalty terms default to 1.0 (BurnFormula has eight
            // terms). Formula-bound values take precedence over these.
            constexpr uint64_t kNpcLevelPenaltyMit = 0x5429e89b743001c9ULL;
            constexpr uint64_t kNpcLevelPenaltyDmg = 0x5429e89b743301caULL;
            const std::vector<std::pair<uint64_t, double>> unit_terms{
                {aoc::abilities::EffectMagnitude::kBaseTerm, 1.0},
                {kNpcLevelPenaltyMit, 1.0},
                {kNpcLevelPenaltyDmg, 1.0}};
            const auto native_unit = number_of(burn->value, actor, now, "BurnFormula unit",
                &*source_use, &source_hit->tags, &source_event, nullptr, &unit_terms);
            // The legacy counter already includes BurnFormula.DamageMult
            // (Fuse). Cancel that same factor from the unit evaluation
            // rather than applying it to the accumulated pool twice.
            const double held_mult = formula_damage_mult(*burn, actor, now, &*source_use,
                                                         &source_hit->tags, &source_event);
            if (!native_unit || !std::isfinite(*native_unit) || *native_unit < 0
                || !std::isfinite(held_mult) || held_mult <= 0) return;
            burning_unit = *native_unit / held_mult;
            // This follows the live worker's owner. Historical powers and
            // original mixed-source hit schools cannot be recovered from
            // the legacy shared counter; this is not a Burning migration.
        }
    }
    std::vector<aoc::world::StatusEffect::CachedTickDamage> prepared;
    for (const auto& name : record.tick) {
        const auto* hit = records_.hit(name);
        if (!health_only(hit)) return;
        aoc::world::ReactionEvent event;
        event.source_type = aoc::stats::kEffectType;
        event.source_record = effect.record;
        event.landing_ability = effect.source_ability;
        event.hit_record = hit->id; event.hit_name = hit->name; event.tags = hit->tags;
        const auto critical = native_damage_critical(*hit, actor, use, now, {}, event.source_record, event.source_type);
        event.hit_flags = critical.flags;
        for (const auto* magnitude : records_.moved_by(name)) {
            if (magnitude->stat != "Health" || !magnitude->damages()) return;
            std::vector<std::pair<uint64_t, double>> bindings;
            for (const auto& [id, expression] : magnitude->bindings()) {
                const auto value = number_of(expression, actor, now, magnitude->name, &use,
                    &hit->tags, &event, nullptr, &bindings);
                if (!value || !std::isfinite(*value)) return;
                bindings.emplace_back(id, id == aoc::abilities::EffectMagnitude::kBaseAddTerm
                    ? *value * burning_unit : *value);
            }
            // Read the live Burning budget before ApplyHits zeroes it.
            // Native NPC damage sheets supply mitigation; the hit's input
            // terms still come from the actual target's mutable counters.
            const auto amount = native_damage_with_terms(*magnitude, actor, use, now, event, &bindings);
            if (!amount) return;
            prepared.push_back({hit->id, magnitude->id, *amount, critical.flags});
        }
    }
    // CL439850 has bRecalculateHitOnTick=false and ApplyHits=BurningDispel.
    // Preserving the prepared tick before that dispel follows this data's
    // dependency; exact authoritative cache construction order is untraced.
    effect.cached_tick_damage = std::move(prepared);
}

std::optional<int> EffectEngine::application_count(const aoc::abilities::AppliedEffect& applied,
    const aoc::abilities::EffectRecord& record, uint64_t actor, Clock::time_point now, const Chain& chain) const {
    return aoc::combat::effect_application_count(applied.stacks, [&] {
        return number_of(applied.stacks, actor, now, applied.effect, chain.use,
            &record.tags, chain.event, nullptr, &chain.hit_terms);
    });
}

std::optional<double> EffectEngine::application_duration(const aoc::abilities::AppliedEffect& applied,
    const aoc::abilities::EffectRecord& record, uint64_t actor, Clock::time_point now, const Chain& chain) const {
    const auto& source = applied.duration.empty() ? record.duration : applied.duration;
    return number_of(source, actor, now, record.name, chain.use, &record.tags,
        chain.event, nullptr, &chain.hit_terms);
}

std::optional<PreparedHitPayload> EffectEngine::prepare_hit_payload(
    const aoc::abilities::EffectHit& fired, uint64_t actor, Clock::time_point now,
    const aoc::world::EffectUse& use, const aoc::world::ReactionEvent& event,
    const PreparedEffectFlags& flags, const std::vector<std::pair<uint64_t, double>>& kept_terms,
    const std::function<bool(const aoc::abilities::EffectRecord&)>& admits) {
    PreparedHitPayload payload;
    payload.actor = actor;
    payload.hit_record = fired.id;
    if (!actor || !world_.alive(actor)) return std::nullopt;
    if (event.hit_flags.value_or(0) & (protocol::emit::kHitMiss | protocol::emit::kHitRedirect)) return payload;
    // These have their own native post-application stages. Refuse until the
    // transaction caller supplies those stages, rather than silently losing
    // an Intercept self application or a Vengeance cooldown change.
    if (!fired.progress_modifiers.empty() || !fired.modifies.empty()
        || !fired.modify_cooldowns.empty() || !fired.self_effects.empty()) return std::nullopt;
    Chain chain;
    chain.use = &use;
    chain.event = &event;
    chain.kept_terms = kept_terms;
    const CountedLanding counted(chain, fired.id);
    bind_hit_terms(fired, actor, now, chain);
    payload.hit_terms = chain.hit_terms;
    visit_hit_removals(fired, actor, now, chain.use, [&](const auto& held, int stacks) {
        payload.removals.push_back({held, stacks});
        return true;
    });
    for (const auto& applied : fired.effects) {
        const auto* record = records_.find(applied.effect);
        if (!record || record->id != applied.effect_id) return std::nullopt;
        if (admits && !admits(*record)) continue;
        if (!applied.requirement.empty()) {
            const auto allowed = number_of(applied.requirement, actor, now, applied.effect,
                chain.use, &record->tags, &event, nullptr, &chain.hit_terms);
            if (!allowed || !std::isfinite(*allowed)) return std::nullopt;
            if (!*allowed) continue;
        }
        const auto stacks = application_count(applied, *record, actor, now, chain);
        if (!stacks) return std::nullopt;
        if (*stacks <= 0) continue;
        PreparedEffectApplication application;
        application.effect_id = record->id;
        application.name = record->name;
        application.stacks = *stacks;
        // Native protocol-ref appends ID/count, then tests
        // immunity and resistance before reading any duration override.
        const auto outcome = flags
            ? flags(*record, actor, *chain.use, event, chain.hit_terms, PreparedEffectPhase::Prepare) : std::nullopt;
        if (!outcome || *outcome > 2) return std::nullopt;
        application.flags = *outcome;
        if (!application.flags && !applied.duration.empty()) {
            const auto seconds = application_duration(applied, *record, actor, now, chain);
            if (!seconds || !std::isfinite(*seconds)) return std::nullopt;
            application.duration = static_cast<float>(*seconds);
            if (!std::isfinite(application.duration)) return std::nullopt;
            application.duration_override = true;
        }
        payload.applications.push_back(std::move(application));
    }
    return payload;
}

std::vector<EffectDamage> EffectEngine::commit_hit_payload(const std::string& owner_key,
    uint64_t ability, const PreparedHitPayload& payload, Clock::time_point now,
    const aoc::world::EffectUse& use, const aoc::world::ReactionEvent& event, const PreparedEffectFlags& flags,
    uint64_t source_zone, double held_seconds, std::vector<PreparedEffectApplication>* outcomes) {
    std::vector<EffectDamage> dealt;
    if (!world_.alive(payload.actor) || !records_.hit_by_id(payload.hit_record)) return dealt;
    for (const auto& removal : payload.removals) {
        const auto view = world_.view(payload.actor);
        if (!view || removal.stacks <= 0) continue;
        const auto live = std::find_if(view->effects.begin(), view->effects.end(), [&](const auto& entry) {
            return entry.item == removal.held.item && entry.record == removal.held.record
                && entry.instigator == removal.held.instigator;
        });
        // A replacement effect with the same record is a different native
        // instance. Never resurrect the stale copied entry just to remove it.
        if (live == view->effects.end()) continue;
        take_stacks(payload.actor, *live, removal.stacks, now);
    }
    Chain chain;
    chain.use = &use;
    chain.event = &event;
    chain.hit_terms = payload.hit_terms;
    chain.source_zone = source_zone;
    chain.held_seconds = held_seconds;
    const CountedLanding counted(chain, payload.hit_record);
    for (auto application : payload.applications) {
        if (application.flags) {
            if (application.flags == 1 || application.flags == 2)
                sink_.effect_refused(owner_key, payload.actor, application.effect_id,
                    application.flags == 2 ? IEffectSink::Refusal::Immune : IEffectSink::Refusal::Resisted);
            if (outcomes) outcomes->push_back(application);
            continue;
        }
        const auto* record = records_.find_by_id(application.effect_id);
        const auto current = record && flags
            ? flags(*record, payload.actor, *chain.use, event, payload.hit_terms, PreparedEffectPhase::Apply) : std::nullopt;
        if (!current || (*current != 0 && *current != 2)) {
            spdlog::warn("[Combat] Prepared {} on actor {:#x} has unread current immunity; not applied",
                application.name, payload.actor);
            continue;
        }
        application.flags |= *current;
        if (outcomes) outcomes->push_back(application);
        if (application.flags) {
            if (application.flags == 1 || application.flags == 2)
                sink_.effect_refused(owner_key, payload.actor, application.effect_id,
                    application.flags == 2 ? IEffectSink::Refusal::Immune : IEffectSink::Refusal::Resisted);
            continue;
        }
        aoc::abilities::AppliedEffect applied;
        applied.effect_id = application.effect_id;
        applied.effect = application.name;
        const auto* committed_hit = records_.hit_by_id(payload.hit_record);
        const bool saved_taunts = chain.applying_hit_taunts;
        chain.applying_hit_taunts = committed_hit && hit_carries_threat_terms(*committed_hit);
        auto from = put_on(applied, owner_key, payload.actor, now, ability, chain, false, &application);
        chain.applying_hit_taunts = saved_taunts;
        dealt.insert(dealt.end(), from.begin(), from.end());
    }
    return dealt;
}

std::optional<IEffectSink::Refusal> EffectEngine::application_refusal(
        const aoc::abilities::EffectRecord& record, const std::string& owner_key, uint64_t actor,
        Clock::time_point now, const Chain& chain) const {
    const auto view = world_.view(actor);
    // GetEffect in the native resistance context is the incoming record,
    // not the standing effect that carries ResistancesIds (protocol-ref..8A2;
    // effect_application.cpp:37-50).
    aoc::world::StatusEffect incoming;
    incoming.name = record.name;
    incoming.record = record.id;
    incoming.tags = record.tags;
    incoming.category = record.category;
    const auto number = [&](const std::string& expression) {
        return number_of(expression, actor, now, record.name, chain.use, &record.tags, chain.event, &incoming,
                         &chain.hit_terms, false, false, &record, controls_);
    };
    if (record.application_roll && !record.application_roll->immune.empty()) {
        if (const auto value = number(record.application_roll->immune);
            value && std::isfinite(*value) && *value != 0) {
            spdlog::info("[Combat] {} does not go on actor {:#x}: it is immune", record.name, actor);
            return IEffectSink::Refusal::Immune;
        }
    }
    if (view && view->boss) {
        if (!record.tags.empty()) {
            if (const auto& ignored = records_.boss_ignore_tags()) {
                const bool tagged = std::any_of(record.tags.begin(), record.tags.end(), [&](const auto& tag) {
                    return std::any_of(ignored->begin(), ignored->end(), [&](const auto& entry) {
                        return tag.size() == entry.size() &&
                               std::equal(tag.begin(), tag.end(), entry.begin(), [](char a, char b) {
                                   return std::tolower(static_cast<unsigned char>(a)) ==
                                          std::tolower(static_cast<unsigned char>(b));
                               });
                    });
                });
                if (tagged) {
                    spdlog::info("[Combat] {} does not go on boss {:#x}: BossIgnoreTags", record.name, actor);
                    return IEffectSink::Refusal::Immune;
                }
            }
        }
        // Native protocol-ref: Boss refuses incoming crowd control before any StatusEffect row goes on.
        if (record.crowd_control_id != 0) {
            spdlog::info("[Combat] {} does not go on boss {:#x}: crowd-control immune", record.name, actor);
            return IEffectSink::Refusal::Immune;
        }
    }
    // Native protocol-ref after Boss and self: a NonCombatant target is immune to another character's crowd control unless
    // the record sets bIgnoreNonCombatantImmunity (68 of the 69 crowd-control records do not). Whether the pair is such a
    // pair is the sink's to say (`IEffectSink::noncombatant_cc_immune`: both players, the target's resolved alignment
    // grants it, the target neither Combatant nor Corrupted). A record whose crowd-control row is unread is no veto.
    if (record.crowd_control_id != 0 && controls_) {
        const auto* control = controls_->find(record.crowd_control_id);
        if (control && control->ignore_noncombatant_immunity == false && sink_.noncombatant_cc_immune(owner_key, actor)) {
            spdlog::info("[Combat] {} does not go on actor {:#x} for {}: a NonCombatant is immune to crowd control",
                         record.name, actor, owner_key);
            return IEffectSink::Refusal::Immune;
        }
    }
    if (record.application_roll) {
        const auto& expression = records_.resist_rate_of(record);
        if (!expression.empty()) {
            const auto rate = number(expression);
            if (!rate || !std::isfinite(*rate)) {
                spdlog::debug("[Combat] {}'s resist rate does not evaluate on actor {:#x}; it goes on",
                              record.name, actor);
            } else if (aoc::combat::healing_critical_roll(static_cast<float>(*rate),
                                                          healing_critical_rolls_.draw())) {
                spdlog::info("[Combat] {} is resisted by actor {:#x}: resist chance {:.2f}",
                             record.name, actor, *rate);
                return IEffectSink::Refusal::Resisted;
            }
        }
    }
    // Native protocol-ref: standing FResistanceRecordBase carriers on the target
    // (Ranger_AspectOfThePronghorn, Ranger_CallOfTheWild_Effect).
    if (view) {
        for (const auto& held : view->effects) {
            if (held.removed || held.stacks <= 0 || held.applied > now ||
                (held.expires.time_since_epoch().count() && held.expires <= now))
                continue;
            const auto* carrier = held.record ? records_.find_by_id(held.record) : records_.find(held.name);
            if (!carrier || !carrier->resistances) continue;
            for (const auto& resistance : *carrier->resistances) {
                if (resistance.effect_filter.empty() || resistance.proc_rate.empty()) continue;
                const auto applies = number(resistance.effect_filter);
                if (!applies || !std::isfinite(*applies) || *applies == 0) continue;
                const auto proc = number(resistance.proc_rate);
                if (!proc || !std::isfinite(*proc)) continue;
                if (aoc::combat::healing_critical_roll(static_cast<float>(*proc),
                                                       healing_critical_rolls_.draw())) {
                    spdlog::info("[Combat] {} is resisted by actor {:#x} ({}): resist chance {:.2f}",
                                 record.name, actor, resistance.name, *proc);
                    return IEffectSink::Refusal::Resisted;
                }
            }
        }
    }
    return std::nullopt;
}

std::vector<EffectDamage> EffectEngine::put_on(const aoc::abilities::AppliedEffect& applied,
                                 const std::string& owner_key, uint64_t actor,
                                 Clock::time_point now, uint64_t from_ability, Chain& chain,
                                 bool granted, const PreparedEffectApplication* prepared) {
    const auto* record = records_.find(applied.effect);
    if (!record) return {};
    if (prepared && (prepared->effect_id != record->id || prepared->name != record->name || prepared->flags)) return {};
    if (chain.admits && !chain.admits(*record)) {
        spdlog::debug("[Combat] {} is kept off actor {:#x}: nothing this server knows would take it off",
                      record->name, actor);
        return {};
    }
    // Which of the two guards stopped it (`Chain`). A repeat is the guard
    // doing its ordinary job -- an aura's hits naming the effect that
    // fired them -- and would be a line per tick, so it stays at debug.
    // The depth is the one that can cut a real chain short, and nothing
    // in the records says four is enough, so the first time it stops
    // each effect is said where it will be read (docs/open-defects.md,
    // "The chain's depth is a guard").
    const bool too_deep = chain.depth >= Chain::kMaxDepth;
    if (!chain.enter(record->name)) {
        if (!too_deep)
            spdlog::debug("[Combat] {} not applied again in the same chain", record->name);
        else if (depth_refused_.insert(record->name).second)
            spdlog::info("[Combat] {} not applied: the chain is already {} deep, the limit this"
                         " server sets", record->name, Chain::kMaxDepth);
        return {};
    }
    struct Leave {
        Chain& chain;
        ~Leave() { chain.leave(); }
    } leave{chain};
    struct RestoreSource {
        Chain& chain;
        std::optional<EffectHitSource> previous;
        uint64_t effect;
        ~RestoreSource() { chain.confirmation_source = previous; chain.source_effect = effect; }
    } restore_source{chain, std::exchange(chain.confirmation_source, std::nullopt), chain.source_effect};
    // The application's own requirement, when it has one. Magma Field's
    // snare carries `GetSkillPurchased(...) && RandDouble() < 0.5`, which
    // this server cannot answer -- so the snare does not go on, which is
    // the right outcome for a passive nobody has bought.
    if (!prepared && !passes(applied.requirement, actor, now, applied.effect, chain.use, &record->tags,
               nullptr, nullptr, &chain.hit_terms)) return {};
    // And what the effect itself asks for. This is what ends a burn:
    // `Status_BurningStat` lasts a second, its expiry puts it straight
    // back on, and `GetStat(GetTarget(), Status_Burning) > 0` is the only
    // thing that ever stops that. Without it the loop is endless.
    if (!passes(record->requirement, actor, now, record->name, chain.use, &record->tags)) {
        spdlog::debug("[Combat] {} does not apply here: its own requirement", record->name);
        return {};
    }
    // Then its application roll. The default rate, UniversalResistChance,
    // adds the target's DisableEvasion_Movement_T1/T2, _Activation or
    // _Hard_T1/T2 for a CrowdControlConstraint effect of that family and
    // tier, and the family's _Lockout holds that stat at 100 for 10 s: that
    // is the immunity a chilled creature earns (#488). A prepared (Tank)
    // application was rolled when it was prepared.
    if (!prepared && !granted) {
        if (const auto refusal = application_refusal(*record, owner_key, actor, now, chain)) {
            sink_.effect_refused(owner_key, actor, record->id, *refusal);
            return {};
        }
    }
    // How many stacks go on: the application's StackCount, N. An
    // application that asks for none applies nothing, which is what
    // makes `Status_BurningAura`'s own StackCount meaningful -- it is a
    // condition, not a count:
    //
    //   GetEffectRemainingDuration(target, Status_BurningAura)
    //       < GetStat(target, Status_BurningDur) - 1
    //
    // -- the aura's own time left, so it goes on again only once the
    // burn's duration has grown more than a second past it.
    //
    // Native converts the result to int32 before checking for positive
    // stacks. Its field-specific nonnumeric default also applies to the
    // shipped Iron Aura cancel record. See docs/tank-fixes.md.
    const auto stacks = prepared ? std::optional<int>(prepared->stacks)
        : application_count(applied, *record, actor, now, chain);
    if (!stacks || *stacks <= 0) {
        spdlog::debug("[Combat] {} asks for no stacks here", applied.effect);
        return {};
    }
    const int count = *stacks;
    // The application may override the record's own duration.
    const auto seconds = prepared && prepared->duration_override
        ? std::optional<double>(prepared->duration) : application_duration(applied, *record, actor, now, chain);
    const bool duration_override = prepared ? prepared->duration_override : !applied.duration.empty();
    aoc::world::NpcEffect effect;
    effect.name = record->name;
    effect.record = record->id;
    effect.instigator = owner_key;
    effect.source_ability = from_ability;
    effect.origin_reaction = chain.origin_reaction;
    effect.source_zone = chain.source_zone;
    effect.source_node = chain.source_node;
    effect.charge = chain.use ? chain.use->charge : 1.0f;
    // Installed DefaultCombat.ini bCachePvpForceFlagOnEffects=True
    // (client type layout): the
    // caster's PvP force flag is kept on the effect when it lands, whatever the
    // caster's class, and later ticks read that, not the flag as it stands then.
    // Preserve an inherited projectile/zone/effect bool, including cached false.
    // An owner with no player behind it (a creature) has no flag to keep: the
    // sink answers none and the effect stays unflagged. A passive put on by
    // `grant` (no use: weapon-tree ranks, Bard music) is no landing and keeps
    // none either: freezing the flag there would outlive the originating hit.
    if (chain.use)
        effect.pvp_force = chain.use->pvp_force
            ? chain.use->pvp_force : sink_.pvp_force_flag_of(owner_key);
    if (chain.use) effect.progress_since = chain.use->progress_since;
    effect.tags = record->tags;
    effect.category = record->category;
    effect.caster_level = chain.use ? chain.use->caster_level : 0;
    effect.applied = now;
    // Its own clock, if it has one. `bIgnoreInitialTick` decides whether
    // the first one falls at application or a whole interval later.
    effect.tick_seconds = record->tick_timer;
    if (record->ticks())
        effect.next_tick = record->ignore_initial_tick
            ? now + std::chrono::duration_cast<Clock::duration>(
                        std::chrono::duration<double>(record->tick_timer))
            : now;
    // A granted passive has no clock at all: it stands while the skill
    // is held, whatever its record says.
    effect.taunts = chain.applying_hit_taunts;
    effect.granted = granted;
    effect.persists_through_death = record->persists_through_death;
    // (playtest 1edbed61/b0dded47) `bInfiniteDuration` stands until
    // something takes it off, whatever number the record also carries:
    // Ranger_EnhanceArmament_Barbed says "6" and is a toggle that holds
    // until the next armament replaces it. Only an application that names a
    // duration of its own gives it one. The same reading the ability path
    // takes (`Character::EffectRequest::infinite`: `Tank_IronAura` writes 10
    // there and means forever), and what the client is told of it -- no
    // end, retail's FLT_MAX on the wire (emit::EffectInstanceCodec::kEndless).
    const bool endless = (record->infinite_duration && !duration_override && !record->counts_down()) ||
                         endless_landing_;
    // (playtest 40f28ade) But nothing stands longer than what put it on,
    // where that thing has an end of its own. 64 of the game's
    // lingering-zone hits apply an effect written `bInfiniteDuration` with
    // no number -- Arcane Circle's Arcane Might, every Bard dance's aura,
    // every Music effect -- and walking through one of those once left it on
    // for the rest of the session. A granted passive is not bounded: it
    // stands while its skill is held, which is the whole of what granted
    // means.
    double lasts = endless || !seconds ? 0.0 : *seconds;
    // (#504) The bound is for what has no end of its own. A debuff with a
    // clock of its own keeps it: `Cleric_DivineFlare_EndHit_Retributive` puts
    // `Status_Silenced` (4 s) on at the zone's last tick, and the zone has well
    // under a second left by then; clamped to that, the silence ended almost
    // as it began. A debuff written endless is still bounded.
    const bool own_debuff_clock = lasts > 0 && record->category.find("EFFECT_Debuff") != std::string::npos;
    if (!granted && chain.held_seconds > 0 && (lasts <= 0 || (lasts > chain.held_seconds && !own_debuff_clock)))
        lasts = chain.held_seconds;
    // A creature's effect on a player goes on only with an end
    // (round 2, stage 2.6): one whose duration does not evaluate, or that is
    // written to stand until something takes it off, would stand on a player
    // for good -- a stun or a snare nothing on this server ever takes off.
    // Creature-to-creature endless encounter markers (e.g. Firebrand marking
    // Flame Minions with `ElderDragon_Fire_FlameMinion_UnderAbsorption`) are
    // permitted when the target view reports `creature == true`.
    const auto target_view = world_.view(actor);
    if (!granted && !(lasts > 0) && chain.use && chain.use->creature_caster && chain.use->owner_key &&
        aoc::world::npc_owner_actor(*chain.use->owner_key) != std::optional<uint64_t>(actor) &&
        !(target_view && target_view->creature)) {
        if (endless_creature_effects_.insert(record->name).second)
            spdlog::info("[Combat] {} is kept off what a creature strikes: its duration{} gives it no end, and nothing"
                         " here would take it off", record->name, seconds ? "" : " does not evaluate and");
        return {};
    }
    // A Bard note stands until the group drops it or the Saga takes it
    // off (`EffectRecord::stands_until_pushed_out`).
    if (lasts > 0 && !granted && !record->stands_until_pushed_out())
        effect.expires = now + std::chrono::duration_cast<Clock::duration>(
                                   std::chrono::duration<double>(lasts));
    // What the effect itself changes while it is on, as against what its
    // hits do. `Status_Volatile` carries one -- 0.15 off the target's
    // MagicalMitigation -- and nothing read it, so Ball Lightning put a
    // debuff on a goblin that did nothing at all.
    //
    // (playtest bedf0119) Not where the character's ability path already
    // holds this record: its sheet carries the same modifiers, and moving
    // them here as well doubled them -- Stealth's -0.2 MoveSpeedMult landed
    // twice (`EffectTargetView::sheet_held`, net/character/character_effect_world.cpp).
    const bool on_sheet = target_view && target_view->holds_on_sheet(record->id);
    for (const auto& name : on_sheet ? std::vector<std::string>{} : record->stat_mods) {
        const auto* magnitude = records_.magnitude(name);
        if (!magnitude || magnitude->stat.empty() || magnitude->stat == "Health") continue;
        // `Mage_Shell`'s one modifier is `TempHealth` under HealingMod:
        // a coefficient for the caster's HealingPower, held up while the
        // shell lasts and let down when it ends, like any other.
        const auto by = held_amount(*magnitude, actor, now, chain.use, &record->tags, chain.event, &chain.hit_terms);
        if (!by) continue;
        std::string stat = magnitude->stat;
        if (magnitude->id == 0x5429e53b237a39f3ULL) stat = "MagicalPowerAddMult";
        else if (magnitude->id == 0x5429e53b239c39f4ULL) stat = "HealingAddMult";
        effect.moved.emplace_back(std::move(stat), static_cast<float>(*by));
    }
    // And how it lands on what already stands, by its record's stacking
    // rule -- the expressions in that rule evaluated now, before the
    // world is touched, so an extension reads the clock of the entry it
    // is about to extend.
    //
    // A passive granted again is the one standing, told again: a
    // reconnect grants everything anew, and the client that just came
    // back has to be shown the entry it no longer has. Same entry, same
    // clock, and what it already holds down -- moving that a second
    // time would hold it down twice and give it back once.
    if (granted)
        if (const auto* held = standing(actor, record->id); held && held->granted) {
            effect.item = held->item;
            effect.moved = held->moved;
            effect.next_tick = held->next_tick;
            effect.last_tick = held->last_tick;
            effect.ticks = held->ticks;
            effect.stacks = held->stacks;
        }
    auto order = stack_order(*record, count, actor, now, chain, granted);
    // `stack_order` reads `infinite` off `record->infinite_duration`
    // alone, but an infinite record's entry can still be given a real
    // end above -- by an application that names a duration of its own,
    // or by the lingering zone that put it there (`Chain::held_seconds`)
    // -- and an entry with a real end must be refreshed and extended like
    // any other, or `AlwaysRefresh` never restarts its clock and it is
    // reaped whole at its first end, stacks and all (found in review,
    // 2026-09-25; docs/open-defects.md, "`put_on` ignores
    // `infinite_duration` when a duration also sits beside it"). Left
    // alone for `granted` and for an entry with no end at all -- the
    // record's own number beside `bInfiniteDuration` is not one, see
    // `endless` above -- both of which really do stand until something
    // else takes them off.
    if (effect.expires.time_since_epoch().count()) order.infinite = false;
    else if (endless_landing_) order.infinite = true;
    // A held mod repeats per stack only where the design says the stat counts
    // them: its `value_max` is the in-place limit (Bard_Resonance, Rogue_Advantage),
    // or it adds one to a zero-based counter whose cap allows that many stacks.
    // Status_Wounded's counter caps at 100, but its effect caps at 10: each
    // stack must still add one for HealingReceivedAddMult's -0.05 per wound
    // (docs/wounded-stacking.md).
    // Bard_Song_Lullaby's -0.25 snare must not reach -1.0 at four stacks.
    // A shield is each stack's own (`StatusEffect::per_application`): Ward's
    // `TempHealth` is a fresh 1-2% of MaxHealth per finisher, beside what is
    // left of the last (Ward.pcap; bug #14). `TempHealth` is a `float_array`
    // stat, one value per shield, which is what makes it so.
    if (order.rule == aoc::world::StackRule::StackInPlace && order.in_place_limit > 1)
        for (const auto& [stat, amount] : effect.moved) {
            if (stat == aoc::world::kTemporaryHealthStat) {
                if (!effect.holds_per_application(stat)) effect.per_application.push_back(stat);
                continue;
            }
            const auto [low, top] = stat_bounds(stat, actor, now, chain.use);
            const bool count_like = top && static_cast<int>(*top) == order.in_place_limit;
            const auto* definition = design_ ? design_->definition_named(stat) : nullptr;
            const bool unit_counter = definition && definition->type == "float"
                && !definition->multiplies_mods()
                && aoc::stats::literal_bound(definition->base) == 0.0
                && low && *low == 0.0f && top && *top >= order.in_place_limit
                && amount == 1.0f;
            if (count_like || unit_counter || record->name == "Weapon_Proc_EssenceHarvest_Buff")
                effect.per_stack.push_back(stat);
        }
    // A granted passive's count is how much of it is held: every stat mod it
    // holds, once per stack (a guild skill node owned at rank N is N stacks
    // of its GuildEffect, each rank its record's amount: docs/guilds.md).
    // Granted again while it stands, the entry is set to its new count in
    // place (`EffectHolder::hold`'s item branch) and the difference is held
    // down below, so a rank bought or given back needs no revoke. Only a
    // count above one is touched (the guild path, `grant(..., stacks)`):
    // a class passive granted at its one stack keeps the stacking it had.
    std::vector<std::pair<std::string, float>> regrew;
    if (granted && (order.land_stacks > 1 || (effect.item && effect.stacks > 1))) {
        for (const auto& [stat, amount] : effect.moved)
            if (stat != aoc::world::kTemporaryHealthStat
                && std::find(effect.per_stack.begin(), effect.per_stack.end(), stat) == effect.per_stack.end())
                effect.per_stack.push_back(stat);
        if (effect.item) regrew = aoc::world::restack(effect, order.land_stacks);
    }
    // Same-actor sibling cleanup for non-single-buff grouped effects; single-slot buffs (`global_limit == 1` on
    // `EFFECT_Buff`) are handled atomically inside `EffectHolder::hold` so a weaker buff is refused cleanly.
    const bool single_slot_buff = !granted && effect.is_buff() && order.global_limit == 1;
    if (!single_slot_buff && order.limit_stacks_from_instigator && !order.group.empty() && order.instigator_stack_limit == 1 &&
        order.rule == aoc::world::StackRule::OverrideAlways && target_view) {
        for (const auto& on : target_view->effects) {
            if (on.record == record->id || on.instigator != owner_key || on.removed
                || (on.expires.time_since_epoch().count() && on.expires <= now)) continue;
            if (std::find(order.kin.begin(), order.kin.end(), on.record) != order.kin.end())
                take_off(actor, on, now, aoc::world::RemovalReason::NoApplyHits);
        }
    }
    auto result = world_.hold_effect(actor, effect, order);
    // What it took off to make room comes off like anything else: what
    // that entry held down comes back up, and the client deletes it
    // before it is handed the new one, as retail's remove-then-add does --
    // and now its own hits fire too, by the reason `EffectHolder::hold`
    // stamped it with, off the one branch of its own `order.rule` switch
    // that took it (the extract at protocol-ref,
    // protocol notes): `OverrideAlways` is `NoApplyHits`
    // (protocol-ref/protocol-ref) and fires no reason list, `OverrideOldest`'s
    // eviction and `StackInPlace`'s single-stack replacement at the limit
    // are both `Removed` (protocol-ref, protocol-ref), and `OverrideDuration`
    // is `Expired` (protocol-ref); `end` fires beside whichever of those, the
    // one mapping `reason_hits` reads for `expire` and `take_off` too.
    // `StackSeparate` never evicts, so it never reaches this loop.
    //
    // Fired through this same chain (`fire`, not `fire_list`, which would
    // open a fresh one) so the repeat guard and the four-deep limit bound
    // this cascade the same as everything else the chain applies:
    // `Tank_Grapple_Snare1` applied again while it stands evicts itself
    // (`OverrideAlways`), and its own `end` puts `Tank_Grapple_Snare2` on
    // through here, retail's own escalation
    // (design/effect-records.json). What retail does in one native call --
    // remove, fire, only then add -- this engine cannot quite lay out the
    // same way: `EffectHolder::hold` both evicts and adds in the one call
    // above, so the replacement is already in the world's own list by the
    // time this loop runs. What reaches the sink is still in the right
    // order -- every `ended` entry's lists fire, and it is hidden, before
    // `result.added`/`result.changed` are shown below -- which is the part
    // a client can tell apart.
    //
    // Not modelled: `StackInPlace` with `AlwaysRefresh` at the limit takes
    // a stack off and puts one on without ever taking the whole entry off
    // when more than one stack remains (`EffectHolder::hold`, the
    // `on.stacks > 1` branch) -- retail still fires `Removed` for the one
    // it takes (protocol-ref), but that entry never appears in
    // `result.ended`, only `result.changed`, and nothing here can tell that
    // apart from an ordinary below-limit stack increase without reading
    // `hold`'s own before-and-after count. Left alone.
    const auto duration_of = [](const aoc::world::NpcEffect& entry, bool is_granted) {
        if (is_granted || !entry.expires.time_since_epoch().count()) return 0.0;
        return std::chrono::duration<double>(entry.expires - entry.applied).count();
    };
    const auto replacement_item = [&](const aoc::world::NpcEffect& ended) -> uint32_t {
        if (result.ended.size() != 1 || result.added.size() != 1 || record->hidden()) return 0;
        const auto& added = result.added.front();
        if (!ended.item || !added.item || ended.item == added.item) return 0;
        if (ended.record != added.record || ended.stacks != added.stacks) return 0;
        if (std::fabs(duration_of(ended, ended.granted) - duration_of(added, granted)) >= 1e-3) return 0;
        return added.item;
    };
    std::vector<EffectDamage> dealt;
    for (const auto& ended : result.ended) {
        give_back(actor, ended);
        const auto* ended_record = records_.find(ended.name);
        if (ended_record && world_.alive(actor)) {
            if (const auto* list = reason_hits(*ended_record, ended.removal_reason); list)
                for (const auto& name : *list) {
                    auto from = fire(name, actor, now, owner_key, from_ability, chain);
                    dealt.insert(dealt.end(), from.begin(), from.end());
                }
            // Read fresh: the reason list just fired can itself kill.
            if (world_.alive(actor))
                for (const auto& name : ended_record->end) {
                    auto from = fire(name, actor, now, owner_key, from_ability, chain);
                    dealt.insert(dealt.end(), from.begin(), from.end());
                }
        }
        if (const uint32_t next_item = world_.alive(actor) ? replacement_item(ended) : 0)
            sink_.effect_replaced(actor, ended.item, next_item);
        sink_.effect_hidden(actor, ended);
        spdlog::debug("[Timing] {} replaced by {}", ended.name, record->name);
    }
    if (!result.landed()) {
        spdlog::debug("[Combat] {} does not stack on actor {:#x} ({} stacking)", record->name, actor,
                      record->stack.rule);
        return dealt;
    }
    // Only successful applications prepare damage/roll criticals. Updating
    // the minted item preserves its identity and the other instigators'
    // separate entries (EffectHolder::hold's item branch).
    for (auto* entries : {&result.added, &result.changed})
        for (auto& held : *entries) {
            cache_conflagrating(held, *record, actor, now, chain);
            if (held.cached_tick_damage) world_.hold_effect(actor, held);
        }
    // A new entry holds its own stat mods, once per stack; an entry that
    // gained stacks in place holds them for the new stacks too
    // (`world::restack`, read from the design: docs/open-defects.md).
    for (const auto& added : result.added) hold_down(actor, record->name, added.moved);
    hold_down(actor, record->name, result.grew);
    hold_down(actor, record->name, regrew);
    if (design_) for (const auto& passive : design_->positive_stat_passives()) {
        if (record->id != passive.effect_id && moves_stat(effect.moved, passive.stat_name)) {
            if (const auto view = world_.view(actor); view && view->stat_of(passive.stat_name) > 0.0f
                                                      && !standing(actor, passive.effect_id))
                grant(owner_key, actor, passive.effect_id);
        }
    }
    // A granted passive is shown without a clock, whatever its record
    // says: Mage_Passive_Fireball names a second, and an icon with a
    // second on it would run out on the client while the passive stays.
    // So is an endless one (`endless`, above). Zero is how that is said
    // to the sink; what goes on the wire for it is retail's own FLT_MAX
    // (emit::EffectInstanceCodec::kEndless).
    const auto length = [&](const aoc::world::NpcEffect& entry) {
        if (granted || !entry.expires.time_since_epoch().count()) return 0.0;
        return std::chrono::duration<double>(entry.expires - entry.applied).count();
    };
    const auto& landed = result.added.empty() ? result.changed.back() : result.added.back();
    spdlog::info("[Combat] {} on actor {:#x} {}{}", record->name, actor,
                 granted ? std::string("as a passive") : fmt::format("for {:.2f}s", length(landed)),
                 landed.stacks > 1 || result.added.size() > 1
                     ? fmt::format(" ({} stacks, {} new entries)", landed.stacks, result.added.size())
                     : std::string());
    if (!granted)
        spdlog::debug("[Timing] {} applied, expected {:.2f}s", record->name, length(landed));
    // The sink receives every held entry's lifecycle, including Hidden.
    // CurrentEffects is gameplay state: client GetEffectCount reads it,
    // while GetCurrentEffectsProcessedForUI filters the display category.
    // GameServer keeps Hidden updates private to the owning character.
    for (const auto& added : result.added) sink_.effect_shown(actor, added, length(added));
    for (const auto& changed : result.changed) {
        if (result.extended_by && result.remaining_before) {
            sink_.effect_extended(actor, *result.extended_by, *result.remaining_before);
            sink_.effect_redrawn(actor, changed);
        } else if (result.clock_restarted && !record->hidden() && length(changed) > 0.0) {
            sink_.effect_redrawn(actor, changed);
        }
        sink_.effect_shown(actor, changed, length(changed));
    }
    sink_.effect_landed(owner_key, actor, *record);
    if (result.landed() && order.limit_stacks_from_instigator && !order.group.empty()) {
        const auto key = std::make_pair(owner_key, order.group);
        auto& active = instigator_grouped_effects_[key];
        if (order.instigator_stack_limit > 0) {
            std::vector<uint64_t> still_active;
            for (const uint64_t prev_actor : active) {
                if (prev_actor == actor) continue;
                if (world_.alive(prev_actor)) {
                    if (const auto prev_view = world_.view(prev_actor)) {
                        bool has_standing = false;
                        for (const auto& on : prev_view->effects) {
                            if ((on.expires.time_since_epoch().count() && on.expires <= now) || on.removed) continue;
                            if (on.instigator == owner_key &&
                                std::find(order.kin.begin(), order.kin.end(), on.record) != order.kin.end()) {
                                has_standing = true;
                                break;
                            }
                        }
                        if (has_standing) still_active.push_back(prev_actor);
                    }
                }
            }
            while (still_active.size() >= static_cast<size_t>(order.instigator_stack_limit)) {
                const uint64_t evict_actor = still_active.front();
                still_active.erase(still_active.begin());
                if (const auto prev_view = world_.view(evict_actor)) {
                    std::vector<aoc::world::StatusEffect> to_remove;
                    for (const auto& on : prev_view->effects) {
                        if ((on.expires.time_since_epoch().count() && on.expires <= now) || on.removed) continue;
                        if (on.instigator == owner_key &&
                            std::find(order.kin.begin(), order.kin.end(), on.record) != order.kin.end()) {
                            to_remove.push_back(on);
                        }
                    }
                    for (const auto& on : to_remove) take_off(evict_actor, on, now);
                }
            }
            active = std::move(still_active);
        } else {
            auto it = std::find(active.begin(), active.end(), actor);
            if (it != active.end()) active.erase(it);
        }
        active.push_back(actor);
    }
    if (result.landed() && record->name == "Status_Conflagrating") {
        if (const auto view = world_.view(actor)) {
            std::vector<aoc::world::StatusEffect> burns;
            for (const auto& on : view->effects) {
                if ((on.expires.time_since_epoch().count() && on.expires <= now) || on.removed) continue;
                if (on.name == "Status_Burning" || on.name == "Status_BurningStat" || on.name == "Status_BurningAura") {
                    burns.push_back(on);
                }
            }
            for (const auto& on : burns) {
                take_off(actor, on, now);
            }
        }
    }
    // `dealt` already carries whatever `result.ended`'s own lists dealt,
    // above; this adds the new entry's own `apply` hits to it.
    for (const auto& name : record->pre_apply) {
        auto from = fire(name, actor, now, owner_key, from_ability, chain);
        dealt.insert(dealt.end(), from.begin(), from.end());
    }
    // ApplyHits belong to this effect: Burning renewal and Communal apply capture Effect/(0,0).
    // Real TickHits remain a separate phase, including cached hits, in fire_list.
    if (!record->apply.empty()) {
        chain.source_effect = record->id;
        chain.confirmation_source = EffectHitSource{aoc::stats::kEffectType, record->id, false, false};
    }
    for (const auto& name : record->apply) {
        auto from = fire(name, actor, now, owner_key, from_ability, chain);
        dealt.insert(dealt.end(), from.begin(), from.end());
    }
    return dealt;
}

void EffectEngine::apply_self_effects(const aoc::abilities::EffectHit& fired, const std::string& owner_key,
                        uint64_t caster_actor, uint64_t from_ability, Clock::time_point now,
                        const aoc::world::EffectUse* use,
                        const std::function<bool(uint64_t)>& ability_puts_on_self) {
    for (const auto& self : fired.self_effects) {
        if (self.behavior != "EApplyOnHitBehavior::ApplyIfHit") continue;
        if (ability_puts_on_self && ability_puts_on_self(self.effect_id)) {
            spdlog::debug("[Combat] {} does not put {} on actor {:#x} through EffectsAppliedToSelf: "
                          "the ability's own effect list already does, at the press",
                          fired.name, self.effect, caster_actor);
            continue;
        }
        if (std::find(combo_flags_.begin(), combo_flags_.end(), self.effect_id) != combo_flags_.end()) {
            spdlog::debug("[Combat] {} does not put {} on actor {:#x} through EffectsAppliedToSelf: "
                          "it is a combo flag, which the ability path puts on (set_combo_flags)",
                          fired.name, self.effect, caster_actor);
            continue;
        }
        if (self.max_applications > 0) {
            const auto* self_record = records_.find(self.effect);
            const bool in_place = self_record
                                 && rule_of(self_record->stack.rule) == aoc::world::StackRule::StackInPlace;
            if (!in_place) {
                const auto* held = standing(caster_actor, self.effect_id);
                if (held && held->stacks >= self.max_applications) {
                    spdlog::debug("[Combat] {} does not put {} on actor {:#x}: it already holds {}, "
                                  "its own limit", fired.name, self.effect, caster_actor, held->stacks);
                    continue;
                }
            }
        }
        aoc::abilities::AppliedEffect applied;
        applied.effect = self.effect;
        applied.effect_id = self.effect_id;
        applied.stacks = self.stacks;
        Chain chain;
        chain.use = use;
        put_on(applied, owner_key, caster_actor, now, from_ability, chain);
    }
}

void EffectEngine::visit_hit_removals(const aoc::abilities::EffectHit& fired, uint64_t actor,
    Clock::time_point now, const aoc::world::EffectUse* use,
    const std::function<bool(const aoc::world::StatusEffect&, int)>& take) {
    if (fired.removes.empty() && fired.removal_filter.empty()) return;
    // Native max_removed counts stacks, not entries (bug #14). The same
    // selector serves immediate legacy removal and a mutation-free plan.
    // A dispel by category -- Cleric_Purify's "IsDebuff(GetEffect())",
    // Summoner_Shear_Dispel's "IsBuff(GetEffect())", no record named --
    // also leaves an internal cooldown, an endless entry, summoning
    // sickness (abilities/dispel_hits.h; off with AOC_DISPEL_GUARD_OFF=1).
    // A hit whose removal is a dispel (`remove_as_dispel`, bRemoveAsDispel
    // +0x330) leaves what the effect's own `bDispellable` (+0xC8,
    // `EffectRecord::dispellable`) does not allow, and a skill's granted
    // passive. That reading is the Mystic Cleanse's (docs/game/pet-automation.md:
    // its hit carries the flag and its predicate asks bDispellable); no dump
    // in docs/protocol notes reads +0x330 to say otherwise (#1232).
    const bool guarded = dispel_guard_
        && aoc::abilities::dispels_by_category(!fired.removes.empty(), fired.removal_filter);
    int removed = 0;
    const auto view = world_.view(actor);
    if (!view) return;
    for (const auto& held : view->effects) {
        if (fired.max_removed > 0 && removed >= fired.max_removed) break;
        if (held.expires.time_since_epoch().count() && held.expires <= now) continue;
        if (!fired.removes.empty()
            && std::find(fired.removes.begin(), fired.removes.end(), held.name) == fired.removes.end()) continue;
        if (!passes(fired.removal_filter, actor, now, fired.name + " removal filter", use, &held.tags,
                    nullptr, &held, nullptr, /*removal_filter=*/true)) continue;
        if (fired.remove_as_dispel) {
            const auto* record = records_.find(held.name);
            if (held.granted || !record || !record->dispellable.value_or(false)) {
                spdlog::info("[Combat] {} leaves {} on actor {:#x}: not dispellable", fired.name, held.name, actor);
                continue;
            }
        }
        if (guarded) {
            const auto* record = records_.find(held.name);
            if (aoc::abilities::never_cleansed(held.name, record && record->infinite_duration,
                                               record ? record->dispellable : std::nullopt)) {
                spdlog::info("[Combat] {} leaves {} on actor {:#x}: no dispel takes it", fired.name, held.name,
                             actor);
                continue;
            }
        }
        const int stacks = std::max(1, held.stacks);
        const int budget = fired.max_removed > 0 ? std::min(stacks, fired.max_removed - removed) : stacks;
        if (take(held, budget)) removed += budget;
    }
}

void EffectEngine::remove_after_hit(const aoc::abilities::EffectHit& fired, uint64_t actor, Clock::time_point now,
                      const aoc::world::EffectUse* use) {
    bool removed_any = false;
    visit_hit_removals(fired, actor, now, use, [&](const auto& held, int budget) {
        const int stacks = std::max(1, held.stacks);
        if (stacks > budget) {
            if (!take_stacks(actor, held, budget, now)) return false;
            spdlog::info("[Combat] {} takes {} of {}'s {} stacks off actor {:#x}", fired.name, budget,
                         held.name, stacks, actor);
            return true;
        }
        if (!take_off(actor, held, now)) return false;
        removed_any = true;
        spdlog::info("[Combat] {} takes {} off actor {:#x}", fired.name, held.name, actor);
        spdlog::debug("[Timing] {} removed by {}", held.name, fired.name);
        return true;
    });
    if (removed_any) flush_taken_off(actor, now);
}

bool EffectEngine::take_stacks(uint64_t actor, const aoc::world::StatusEffect& held, int stacks,
                               Clock::time_point now, aoc::world::RemovalReason reason) {
    // The live entry, as `take_off` reads it: a list fired deeper in the
    // same call may have doomed or changed it since `held` was copied.
    const auto view = world_.view(actor);
    if (!view) return false;
    const auto live = std::find_if(view->effects.begin(), view->effects.end(),
                                   [&](const aoc::world::StatusEffect& on) { return on.item == held.item; });
    if (live == view->effects.end() || (live->expires.time_since_epoch().count() && live->expires <= now))
        return false;
    if (live->stacks <= stacks) return take_off(actor, *live, now, reason);
    auto fewer = *live;
    // What the stacks held comes back with them (`world::restack`): a
    // per-stack modifier's share. The clock is the entry's own; taking a
    // stack off does not restart it.
    const auto gave = aoc::world::restack(fewer, fewer.stacks - stacks);
    if (!world_.hold_effect(actor, fewer).landed()) return false;
    hold_down(actor, fewer.name, gave);
    const auto* record = records_.find(fewer.name);
    if (record) sink_.effect_shown(actor, fewer, length_of(fewer));
    // `RemoveEffectStacks` collects the reason's own list for stacks taken
    // off as much as for the last one, and `End` only once none is left
    // (protocol notes).
    if (record && world_.alive(actor))
        if (const auto* list = reason_hits(*record, reason); list && !list->empty())
            fire_list(*list, actor, fewer, now);
    return true;
}

int EffectEngine::consume(uint64_t actor, uint64_t effect_id, int stacks, Clock::time_point now) {
    const auto view = world_.view(actor);
    if (!view || stacks <= 0) return 0;
    int taken = 0;
    // A copy of the list: each take writes the world this view was read from.
    const auto standing = view->effects;
    for (const auto& held : standing) {
        if (taken >= stacks) break;
        if (held.record != effect_id) continue;
        if (held.expires.time_since_epoch().count() && held.expires <= now) continue;
        const int has = std::max(1, held.stacks);
        const int take = std::min(has, stacks - taken);
        const bool done = take < has ? take_stacks(actor, held, take, now, aoc::world::RemovalReason::Consumed)
                                     : take_off(actor, held, now, aoc::world::RemovalReason::Consumed);
        if (done) taken += take;
    }
    return taken;
}

std::vector<std::pair<const aoc::abilities::EffectHit*, std::string>> EffectEngine::walk_recursion(
    const aoc::abilities::EffectHit& fired,
    const std::function<bool(const aoc::abilities::EffectHit&, const aoc::abilities::EffectHit&,
                             const std::string&)>& keep) const {
    std::vector<std::pair<const aoc::abilities::EffectHit*, std::string>> out;
    for (const auto& link : fired.recursive) {
        const auto* next = records_.hit_by_id(link.hit_id);
        if (next && keep(fired, *next, link.targeting)) out.emplace_back(next, link.targeting);
    }
    return out;
}

std::vector<std::pair<const aoc::abilities::EffectHit*, std::string>> EffectEngine::self_recursions(
    const aoc::abilities::EffectHit& fired) const {
    return walk_recursion(fired, [](const auto& from, const auto& next, const std::string&) {
        return aoc::abilities::fires_back_on_self(from, next);
    });
}

namespace {
/// Whether a fired hit recurses into an enemy-only area hit around `actor`
/// (`IEffectSink::enemies_around`):
///  1. An aura tick on the owner itself (`Self` -> `Enemy`, e.g.
///     `FireSkeleton_BlazingAuraTick_Hit` -> `_BlazingAuraRecursiveTick_Hit`, #1325).
///  2. An enemy-centered recursive AoE (`Enemy` -> `Enemy` with an explicit area
///     targeting record, excluding `Default_Recursive`, `Default_Self`, pet routing,
///     and `General_SingleTarget`, e.g. `ElderDragon_Fire_LivingBomb_TriggerExplosion_Hit`
///     -> `ElderDragon_Fire_LivingBomb_Hit` over a 300 cm sphere).
bool strikes_enemies_around(const aoc::abilities::EffectHit& fired, const aoc::abilities::EffectHit& next,
                            std::string_view targeting) {
    using aoc::world::affected_target::kEnemy;
    using aoc::world::affected_target::kSelf;
    if (!(next.targets & kEnemy) || (next.targets & kSelf)) return false;
    if ((fired.targets & kSelf) && !(fired.targets & kEnemy)) return true;
    if (!(fired.targets & kEnemy)) return false;
    if (targeting.empty() || targeting == "Default_Recursive" || targeting == "Default_Self"
        || targeting == "Default_TargetPet" || targeting == "Default_TargetPet_Extended"
        || targeting == "Default_TargetPetOwner" || targeting == "General_SingleTarget")
        return false;
    return true;
}
}  // namespace

std::vector<EffectDamage> EffectEngine::fire(const std::string& hit_name, uint64_t actor,
                               Clock::time_point now, const std::string& owner_key,
                               uint64_t from_ability, Chain& chain) {
    const auto* fired = records_.hit(hit_name);
    if (!fired || !passes(fired->requirement, actor, now, hit_name, chain.use)) return {};
    sink_.spawn_lingering_zone(fired->name, actor, owner_key, from_ability);
    const auto critical = chain.use ? native_heal_critical(*fired, actor, *chain.use, now)
                                   : aoc::combat::HealingCritical{};
    const auto caster = sink_.caster(owner_key);
    const bool burning_worker = fired->id == 0x5429e616d98117a1ULL;
    const bool native_damage = chain.use && (caster || (native_burning_values_ && burning_worker))
        && (!burning_worker || native_burning_values_)
        && (aoc::abilities::has_tag(fired->tags, "Element.Physical")
            || aoc::abilities::has_tag(fired->tags, "Element.Magical")
            || (fired->critical && fired->critical->uses_item_tags));
    EffectHitSource native_source{aoc::abilities::kAbilityRecordType, from_ability};
    if (chain.event) native_source = {chain.event->source_type, chain.event->source_record};
    if (chain.source_effect) native_source = {aoc::stats::kEffectType, chain.source_effect};
    if (chain.confirmation_source) native_source = *chain.confirmation_source;
    const auto damage_critical = native_damage ? native_damage_critical(*fired, actor, *chain.use, now, {},
        native_source.record, native_source.type)
                                             : aoc::combat::HealingCritical{};
    const CountedLanding counted(chain, fired->id);
    bind_hit_terms(*fired, actor, now, chain);
    std::vector<EffectDamage> dealt;
    // And what it takes off, before what it applies (`apply_hit`, above,
    // for why the order matters when a hit's `effects` and `removes`
    // name the same record). Mage_EE_Fire's apply hits remove the other
    // three elements, which is how Elemental Empowerment stands as one
    // element at a time; without this every element cast stood beside
    // the last (2026-09-16), through `remove_after_hit` below -- pulled
    // out into its own function so a reaction's hit (`react`) takes this
    // step too, which it did not before: `Mage_Status_Shocked_ReactedHit`'s
    // own `removes: [Status_Shocked]` never ran for it (found in review,
    // 2026-09-24).
    remove_after_hit(*fired, actor, now, chain.use);
    // What this hit applies in turn. `Status_BurningStatTick_Dmg` applies
    // `Status_BurningAura`, and without this step a burning mob deals
    // burn damage while showing nothing at all.
    const bool saved_taunts = chain.applying_hit_taunts;
    chain.applying_hit_taunts = hit_carries_threat_terms(*fired);
    for (const auto& applies : fired->effects) {
        auto from = put_on(applies, owner_key, actor, now, from_ability, chain);
        dealt.insert(dealt.end(), from.begin(), from.end());
    }
    chain.applying_hit_taunts = saved_taunts;
    // And what it changes of effects already standing: `ModifyEffectsIds`,
    // after `ApplyEffects` in the record and here. Then of cooldowns
    // running on its actor (`ModifyCooldownsIds`), as `apply_hit` does.
    for (const auto& name : fired->modifies) modify(name, actor, now, chain);
    modify_cooldowns(*fired, actor, now, chain);
    std::vector<std::pair<uint64_t, float>> hit_stat_mods;
    std::vector<std::pair<uint64_t, float>> hit_effective_stat_mods;
    for (const auto* magnitude : records_.moved_by(hit_name)) {
        if (native_damage && magnitude->stat == "Health" && magnitude->damages()) {
            auto event = chain.event ? *chain.event : aoc::world::ReactionEvent{};
            event.hit_record = fired->id; event.hit_name = fired->name; event.tags = fired->tags;
            event.source_record = native_source.record; event.source_type = native_source.type;
            event.hit_flags = damage_critical.flags;
            std::optional<double> amount;
            if (burning_worker) {
                // The worker reads its live budget; the native target sheet supplies defense, not those counters.
                std::vector<std::pair<uint64_t, double>> bindings;
                bool readable = true;
                for (const auto& [id, expression] : magnitude->bindings()) {
                    const auto value = number_of(expression, actor, now, magnitude->name, chain.use,
                        &fired->tags, &event, nullptr, &bindings);
                    if (!value || !std::isfinite(*value)) { readable = false; break; }
                    bindings.emplace_back(id, *value);
                }
                if (readable)
                    amount = native_damage_with_terms(*magnitude, actor, *chain.use, now, event, &bindings);
            } else amount = native_damage_amount(*magnitude, actor, *chain.use, now, event);
            if (amount) {
                EffectDamage damage{fired->name, fired->id, magnitude->id, *amount, true};
                damage.native_damage = true;
                damage.heal_flags = damage_critical.flags;
                damage.confirmation_source = chain.confirmation_source;
                dealt.push_back(std::move(damage));
            }
            continue;
        }
        // A creature's tick (round 2, stage 2.7): its damage is a coefficient
        // of the creature's power read the way its swing's is
        // (`NpcAttackCatalog::coefficient_of`, at its elite rank) --
        // Bear_BiteBleed_DoT_Damage is `0.30 * EvalFormula(DamageMod)`, which
        // `amount_of` would hand to the native DamageMod and not read at all,
        // and Generic_Bleed_Damage's Base 0.15. The server lands it on the
        // player as the creature's (`GameServer::land_creature_tick`).
        // A tick that asks `GetEffectCount` counts what stands on the struck
        // actor and on the creature now (#1242): CrystalGolem_Disintegrate's
        // burn ticks 0.2 of power, 0.4 while its AntiMagicShield absorb
        // stands on the target.
        if (magnitude->stat == "Health" && !magnitude->heals() && chain.use && chain.use->creature_caster) {
            const auto struck = world_.view(actor);
            const auto coefficient = aoc::abilities::NpcAttackCatalog::coefficient_of(
                *magnitude, chain.use->caster_elite_rank.value_or(0), aoc::abilities::NpcAttackCatalog::kMiddleRoll,
                0, {chain.use->caster_effects, struck ? &struck->effects : nullptr, now});
            if (coefficient && *coefficient > 0) {
                EffectDamage damage{fired->name, fired->id, magnitude->id, *coefficient};
                damage.confirmation_source = chain.confirmation_source;
                dealt.push_back(std::move(damage));
            }
            else
                spdlog::debug("[Combat] {} on actor {:#x}: a creature's {} does not read as a coefficient",
                              hit_name, actor, magnitude->name);
            continue;
        }
        // A player's heal (bug #15, Defiant Light healing 1 HP ten times):
        // read through `HealingMod`'s own reader, as an ability's heal
        // (`GameServer::landing_heal`) and a reaction's (`deal_health`)
        // already are, not as the magnitude's first term. That term is not
        // the coefficient for every heal: `Cleric_DefiantLight_Heal`'s first
        // is 0.05, the share of MaxHealth in its
        // `min(mod, MaxHealth * 0.05 * mod / Max(1, 3.0 * HealingPower))`,
        // and read raw it healed 0.05 x HealingPower; retail's tick is
        // mults x min(3 x HealingPower, 5% of MaxHealth), 103.18 in the
        // Feb 7 capture. `Cleric_CleansingWave_Heal_HoT` has no terms at all,
        // and read raw its whole `0.15 * EvalFormula(HealingMod)` refused; it
        // heals 0.15 x HealingPower x mults now. A salve's tick binds only
        // `BVAdd` and read raw it was a number of health times HealingPower
        // -- `restore_heal` heals that number times HealingMod's multipliers
        // alone. `Cleric_ConsecratingWave_HoT1`..5 are no longer refused by
        // this reader either, but still heal nothing: each hit requires
        // `GetTickCount() == N`, which nothing answers.
        if (magnitude->stat == "Health" && magnitude->heals() && chain.use) {
            restore_heal(*fired, *magnitude, heal_coefficient(*magnitude, actor, *chain.use, now, chain.event),
                         actor, now, chain.use, owner_key, from_ability, chain.event, chain.source_effect,
                         chain.confirmation_source ? &*chain.confirmation_source : nullptr, critical);
            continue;
        }
        // The event too, where the chain answers one (playtest): a reaction's
        // effect whose own hit heals for a share of what just happened -- the
        // Bard's Cheerful song, a fifth of the damage its owner dealt --
        // read nothing without it and healed for zero.
        const auto amount = amount_of(*magnitude, actor, now, chain.use, &fired->tags, chain.event);
        if (!amount) continue;
        // A character's own Self-only hit whose Health is a plain positive
        // expression is a heal over time, not a damage coefficient (the arm
        // below hands that to whoever scales it on a struck enemy, and the
        // player path drops it): Fighter_Wallop_Rejuvenating_Tick, `0.003 *
        // MaxHealth * Momentum * 0.25 / 6` (design/effect-records.json
        // magnitude Fighter_Wallop_Rejuvenating, hit applicable_targets 1).
        // A regen meal's or food's tick has the same shape: its Health is the
        // eaten item's own Health stat (`GetConsumedItemStat`, only
        // Consumable_Regen_Meal_Tick and Consumable_Regen_Food_Tick read one),
        // restored flat, 121 a tick for Apprentice Rations (#728). Handed out
        // as a damage coefficient, the player path dropped it and a meal healed
        // nothing. Creature Self-only plain positive Health stays a coefficient:
        // the Oozes' self-destructs are damage of that shape.
        const bool own_heal = caster && sink_.actor_of(owner_key) == actor;
        const bool eaten = magnitude->amount().starts_with("GetConsumedItemStat(");
        if (magnitude->stat == "Health" && !magnitude->heals() && !magnitude->damages() && *amount > 0
            && fired->targets == aoc::world::affected_target::kSelf && (own_heal || eaten)) {
            restore_flat(*fired, *magnitude, *amount, actor, owner_key, from_ability, chain.source_effect,
                         chain.confirmation_source ? &*chain.confirmation_source : nullptr, 0,
                         chain.use ? chain.use->pvp_force : std::nullopt);
            continue;
        }
        if (magnitude->stat == "Health" && !magnitude->heals()) {
            // Damage: a coefficient, handed out to be scaled and landed
            // under this hit's records by whoever knows the target's
            // mitigation.
            if (*amount > 0) {
                EffectDamage damage{fired->name, fired->id, magnitude->id, *amount};
                damage.confirmation_source = chain.confirmation_source;
                dealt.push_back(std::move(damage));
            } else if (*amount < 0 && !magnitude->damages()) {
                EffectDamage damage{fired->name, fired->id, magnitude->id, -*amount, true};
                damage.confirmation_source = chain.confirmation_source;
                dealt.push_back(std::move(damage));
            }
            continue;
        }
        if (magnitude->scaled()) {
            if (magnitude->stat != "Health") {
                move_scaled(*magnitude, *amount, chain.use, actor, now, fired->name);
                continue;
            }
            // A heal: scaled here, restored here, and told.
            const auto scaled = scaled_amount(*magnitude, *amount, chain.use, actor);
            if (!scaled) continue;
            const auto restored = world_.restore(actor, static_cast<float>(*scaled));
            spdlog::info("[Combat] {} heals actor {:#x} for {:.0f} ({:.2f} x power)", fired->name,
                         actor, restored, *amount);
            say_heal(actor, restored, *scaled, fired->name);
            if (restored > 0)
                sink_.effect_restored(owner_key, actor, {fired->name, fired->id, magnitude->id, *amount},
                                      restored, from_ability);
            continue;
        }
        // Same guard as `move_stats`, for the same reason: a multiplying
        // stat's mod is not a running total on the client, and folding one
        // in here has nothing that will ever fold it out again
        // (docs/open-defects.md, "A hit's own magnitude on a multiplying
        // stat"; fix/multiplied-hit-magnitude). `Guild_Skill_IncreasedBossDamage`,
        // the apply hit of `GUILD_Effect_Boss_Damage_Luck_Boost`, is the
        // only record this loop ever reaches that carries one.
        if (multiplies(magnitude->stat)) {
            spdlog::debug("[Combat] {} on {} is multiplied in by the client, not kept",
                          magnitude->name, magnitude->stat);
            continue;
        }
        const auto [low, high] = stat_bounds(magnitude->stat, actor, now, chain.use);
        const auto before_view = world_.view(actor);
        const float before = before_view ? before_view->stat_of(magnitude->stat) : 0.0f;
        const auto value = world_.move_stat(actor, magnitude->stat,
                                            static_cast<float>(*amount), low, high);
        const float effective_change = value - before;
        const uint64_t stat_id = (magnitude->stat == "Mana") ? aoc::world::kManaStat
            : (magnitude->stat == "Health") ? aoc::world::kHealthStat
            : (magnitude->stat == "Stamina") ? aoc::world::kStaminaStat : 0;
        if (stat_id) {
            hit_stat_mods.emplace_back(stat_id, static_cast<float>(*amount));
            hit_effective_stat_mods.emplace_back(stat_id, effective_change);
        }
        if (magnitude->shows_text && confirms_move(magnitude->stat) && *amount > 0) {
            const uint64_t gain_type = chain.source_effect ? aoc::stats::kEffectType : 0;
            const uint64_t gain_source = chain.source_effect ? chain.source_effect : from_ability;
            sink_.effect_gained(owner_key, actor,
                                {fired->name, fired->id, magnitude->id, *amount, false, magnitude->stat},
                                std::max(0.0f, effective_change), gain_type, gain_source);
        }
        say_gain(actor, magnitude->stat, static_cast<float>(*amount), value, fired->name);
        // Said out loud, like every other stat move. Without this the
        // burn's own wind-down was invisible and the log read as though
        // `Status_BurningStatTick_Reduce` never ran at all -- which is
        // exactly how it was read, for an hour.
        spdlog::debug("[Combat] {} moves {} by {:.4f} to {:.4f}", magnitude->name,
                      magnitude->stat, *amount, value);
    }
    if (reactions_) {
        auto hit_reactions = reactions_->reactions_of_hit(fired->id);
        // A tick has only been priced here. A rule that asks what the hit did must wait for
        // GameServer's settled health delta, rather than inherit a parent
        // event or heal before guard, shields, immunity and overkill.
        std::erase_if(hit_reactions, waits_for_settled_hit);
        if (!hit_reactions.empty()) {
            aoc::world::ReactionEvent event = chain.event ? *chain.event : aoc::world::ReactionEvent{};
            // This hit has new scalar stat results, not the parent's raw
            // native target array or typed header.
            event.native_hit.reset();
            event.native_header.reset();
            event.native_source_actor = 0;
            event.hit_record = fired->id;
            event.hit_name = fired->name;
            event.tags = fired->tags;
            if (!hit_stat_mods.empty()) {
                event.stat_mods = hit_stat_mods;
                event.effective_stat_mods = hit_effective_stat_mods;
            }
            const uint64_t instigator = sink_.actor_of(owner_key);
            react(owner_key, actor, event, {actor}, instigator, Bound::OwnerIsHit, nullptr,
                  OwnerHitScope::All, &hit_reactions);
        }
    }
    for (const auto& one : dealt)
        spdlog::debug("[Combat] {} through {:#x} on actor {:#x}: coefficient {:.4f}",
                      one.hit, one.damage_id, actor, one.coefficient);
    // A hit for its own actor that recurses into another hit for that
    // actor fires it here too (`self_recursions`, below): a Bard Music's
    // hidden `_Self` ticks every 2 s into `_Self_Tick` (Self), whose only
    // job is to recurse into `_Self_Recurse_AoE` (Self + Party) -- the hit
    // that puts the 2.5 s music buff back on. The ability path walks a
    // recursion (`GameServer::walk_recursion`); an effect's own tick never
    // did, so the buff went on once at the press and ran out.
    // And on everyone else its area holds that it is for: `_Self_Recurse_AoE`
    // is Self + Party, and it reached the Bard alone ("Bard party check",
    // 00:39:22: Epic's buff on Muffzz, none on the party bot), because
    // this fired it on its own actor and asked nobody else.
    for (const auto& [next, targeting] : self_recursions(*fired)) {
        if (chain.depth >= Chain::kMaxDepth) break;
        ++chain.depth;
        // Each other actor is a branch of its own: the once-per-chain
        // guard (`Chain::applied`) is against a loop, not against the same
        // buff on a second actor, so each starts from the list as it stood
        // before the caster's own landing.
        const auto branch = chain.applied;
        auto from = fire(next->name, actor, now, owner_key, from_ability, chain);
        dealt.insert(dealt.end(), from.begin(), from.end());
        const auto after_caster = chain.applied;
        for (const uint64_t other : sink_.also_reached(actor, owner_key, targeting, next->targets)) {
            if (other == actor) continue;
            chain.applied = branch;
            auto more = fire(next->name, other, now, owner_key, from_ability, chain);
            dealt.insert(dealt.end(), more.begin(), more.end());
        }
        chain.applied = after_caster;
        --chain.depth;
    }
    // Explicit pet-targeted and pet-owner-targeted recursive links (Summoner_SummoningSickness ->
    // Default_TargetPet -> Summoner_SummoningSickness_Apply, #754).
    for (const auto& link : fired->recursive) {
        if (chain.depth >= Chain::kMaxDepth) break;
        const auto* next = records_.hit_by_id(link.hit_id);
        if (!next) continue;
        uint64_t target_actor = 0;
        if (link.targeting == "Default_TargetPet" || link.targeting == "Default_TargetPet_Extended")
            target_actor = sink_.pet_of(owner_key);
        else if (link.targeting == "Default_TargetPetOwner")
            target_actor = sink_.pet_owner_actor(actor);
        if (!target_actor || target_actor == actor) continue;
        ++chain.depth;
        const auto branch = chain.applied;
        auto more = fire(next->name, target_actor, now, owner_key, from_ability, chain);
        dealt.insert(dealt.end(), more.begin(), more.end());
        chain.applied = branch;
        --chain.depth;
    }
    // And a creature's own aura on the enemies standing in its area (#1325):
    // `FireSkeleton_BlazingAura_Buff` ticks a hit for the skeleton alone,
    // `_BlazingAuraTick_Hit`, whose only job is to recurse into
    // `_BlazingAuraRecursiveTick_Hit` (Enemy) through a 400 cm sphere. Fired
    // on the skeleton and asked of nobody else, the aura stood and burned no
    // one. What it deals is the creature's tick on each player it reaches,
    // landed on that player (`IEffectSink::effect_dealt`), not on the actor
    // this tick fired on.
    for (const auto& link : fired->recursive) {
        const auto* next = records_.hit_by_id(link.hit_id);
        if (!next || !strikes_enemies_around(*fired, *next, link.targeting)) continue;
        if (chain.depth >= Chain::kMaxDepth) break;
        const auto enemies = sink_.enemies_around(actor, owner_key, link.targeting, link.targeting_id);
        if (enemies.empty()) continue;
        ++chain.depth;
        const auto branch = chain.applied;
        for (const uint64_t other : enemies) {
            chain.applied = branch;
            auto more = fire(next->name, other, now, owner_key, from_ability, chain);
            if (!more.empty()) sink_.effect_dealt(owner_key, other, more, from_ability, chain.source_effect);
        }
        chain.applied = branch;
        --chain.depth;
    }
    // A hit for the enemy alone walks its own recursion here too, the two
    // shapes that need no world to search (bug #13 review, 2026-10-10): a
    // `Default_Recursive` link onto the actor it struck, and a `Default_Self`
    // link into a Self hit back on the effect's instigator
    // (`abilities::recurses_on_struck`, `recurses_onto_instigator`). The
    // ability path walks both for a landing (`GameServer::walk_recursion`),
    // and the reaction path the second (`react`); a tick's or an end's hit
    // never did, which was harmless while the key-1 landings of
    // `Rogue_ShadowCascade` and `Summoner_SpiritShred` borrowed their joined
    // record and walked its links at the cast. Landing bare
    // (`key_lands_own_effects`), the mark's `Rogue_ShadowCascade_Pop` put
    // its damage on and never `_Pop_Recurse`'s bleed, and Spirit Shred's
    // `_Damage` ticks never gave the caster their `Summoner_EssenceGen_1`.
    // The recursed hit is the struck actor's own source, as a recursion's
    // is on the ability path (`land_from_creature`, `EffectUse::target_is_source`).
    if (fired->recursive.empty()) return dealt;
    const auto struck = walk_recursion(*fired, [](const auto& from, const auto& next, const std::string& targeting) {
        return aoc::abilities::recurses_on_struck(from, next, targeting);
    });
    for (const auto& [next, targeting] : struck) {
        if (chain.depth >= Chain::kMaxDepth || !world_.alive(actor)) break;
        ++chain.depth;
        std::optional<aoc::world::EffectUse> spread;
        if (chain.use) {
            spread = *chain.use;
            spread->target_is_source = true;
        }
        const auto* before = chain.use;
        chain.use = spread ? &*spread : nullptr;
        auto from = fire(next->name, actor, now, owner_key, from_ability, chain);
        chain.use = before;
        dealt.insert(dealt.end(), from.begin(), from.end());
        --chain.depth;
    }
    const auto back = walk_recursion(*fired, [](const auto& from, const auto& next, const std::string& targeting) {
        return aoc::abilities::recurses_onto_instigator(from, next, targeting);
    });
    const uint64_t instigator = back.empty() ? 0 : sink_.actor_of(owner_key);
    for (const auto& [next, targeting] : back) {
        if (!instigator || chain.depth >= Chain::kMaxDepth) break;
        ++chain.depth;
        // Landed through `apply_hit`, as `react` lands one: what it moves
        // other than Health and what it puts on, on the instigator. What
        // that deals is the instigator's, not this hit's actor's.
        auto more = apply_hit(owner_key, next->name, instigator, now, from_ability, chain);
        if (!more.empty()) sink_.effect_dealt(owner_key, instigator, more, from_ability);
        --chain.depth;
    }
    // What this hit applies was followed above (`put_on`), which is what
    // puts `Status_BurningAura` on a burning mob. An aura's own hits can
    // name the effect that fired them, and what stops that looping is
    // the chain's two guards, not a refusal to follow
    // (docs/open-defects.md, "The chain's depth is a guard").
    return dealt;
}

void EffectEngine::give_back(uint64_t actor, const aoc::world::StatusEffect& effect) {
    for (const auto& [stat, amount] : effect.moved)
        if (amount < 0) give_back(actor, stat, amount);
    for (const auto& [stat, amount] : effect.moved)
        if (amount > 0) give_back(actor, stat, amount);
    if (design_) for (const auto& passive : design_->positive_stat_passives()) {
        if (moves_stat(effect.moved, passive.stat_name) && standing(actor, passive.effect_id)) {
            const auto view = world_.view(actor);
            const bool still_held = view && (view->stat_of(passive.stat_name) > 0.0f
                || std::any_of(view->effects.begin(), view->effects.end(), [&](const auto& on) {
                       return std::any_of(on.moved.begin(), on.moved.end(), [&](const auto& m) {
                           return m.first == passive.stat_name && m.second > 0.0f;
                       });
                   }));
            if (!still_held) revoke(actor, passive.effect_id);
        }
    }
}

aoc::world::StackOrder EffectEngine::placed_stacks(const aoc::abilities::EffectRecord& record, int stacks) {
    aoc::world::StackOrder order;
    order.rule = rule_of(record.stack.rule);
    order.refresh = refresh_of(record.stack.refresh);
    order.compare_source = record.stack.compare_source;
    order.global_limit = record.stack.global_limit;
    order.infinite = record.infinite_duration;
    order.count = std::max(1, stacks);
    order.land_stacks = order.global_limit > 0 ? std::min(order.count, order.global_limit) : order.count;
    return order;
}

aoc::world::StackRule EffectEngine::rule_of(const std::string& text) {
    using aoc::world::StackRule;
    if (text.find("STACK_StackInPlace") != std::string::npos) return StackRule::StackInPlace;
    if (text.find("STACK_StackSeperate") != std::string::npos
        || text.find("STACK_StackSeparate") != std::string::npos) return StackRule::StackSeparate;
    if (text.find("STACK_OverrideDuration") != std::string::npos) return StackRule::OverrideDuration;
    if (text.find("STACK_OverrideOldest") != std::string::npos) return StackRule::OverrideOldest;
    return StackRule::OverrideAlways;
}

aoc::world::StackRefresh EffectEngine::refresh_of(const std::string& text) {
    using aoc::world::StackRefresh;
    if (text.find("STACK_NeverRefresh") != std::string::npos) return StackRefresh::NeverRefresh;
    if (text.find("STACK_ExtendDuration") != std::string::npos) return StackRefresh::ExtendDuration;
    if (text.find("STACK_RefreshUntilLimit") != std::string::npos) return StackRefresh::RefreshUntilLimit;
    return StackRefresh::AlwaysRefresh;
}

const std::vector<std::string>* EffectEngine::reason_hits(const aoc::abilities::EffectRecord& record,
                                                           aoc::world::RemovalReason reason) {
    using aoc::world::RemovalReason;
    switch (reason) {
    case RemovalReason::Expired:     return &record.expire;
    case RemovalReason::Removed:     return &record.remove;
    case RemovalReason::Consumed:    return &record.consume;
    case RemovalReason::NoApplyHits: return nullptr;
    }
    return nullptr;
}

aoc::world::StackOrder EffectEngine::stack_order(const aoc::abilities::EffectRecord& record, int count,
                                   uint64_t actor, Clock::time_point now, const Chain& chain,
                                   bool granted) const {
    aoc::world::StackOrder order;
    order.count = count;
    order.infinite = record.infinite_duration || granted;
    // A granted passive replaces itself (`OverrideAlways`) and lands its
    // whole count at once, held to the record's global limit: what stands
    // is what is held, however often it is granted again.
    if (granted) {
        const int limit = record.stack.global_limit;
        order.land_stacks = limit > 0 ? std::min(std::max(count, 1), limit) : std::max(count, 1);
        return order;
    }
    const auto& stack = record.stack;
    order.rule = rule_of(stack.rule);
    order.refresh = refresh_of(stack.refresh);
    order.compare_source = stack.compare_source;
    order.global_limit = stack.global_limit;
    order.extended_maximum = stack.extended_maximum;
    order.limit_stacks_from_instigator = stack.limit_stacks_from_instigator;
    order.instigator_stack_limit = stack.instigator_stack_limit;
    order.group = stack.group;
    if (!stack.group.empty()) order.kin = records_.members(stack.group);
    if (order.rule != aoc::world::StackRule::StackInPlace) return order;
    // InPlaceStackLimit is an expression the client evaluates to an int
    // (protocol-ref at protocol-ref). An empty one is nothing, so every
    // stack is at the limit -- 33 StackInPlace records leave it empty.
    if (!stack.in_place_limit.empty()) {
        const auto limit = number_of(stack.in_place_limit, actor, now, record.name + " in-place limit",
                                     chain.use, &record.tags);
        order.in_place_limit = limit ? static_cast<int>(*limit) : 0;
    }
    // ExtensionAmount, evaluated for every application of a StackInPlace
    // ExtendDuration record -- below its limit and onto nothing as well
    // -- before the world is touched, because whether the entry is at
    // its limit is only known inside `hold`. It is read only at the
    // limit; no extension expression has a side effect, so the value
    // left unread costs nothing. `GetTerm` in `Status_BurningAura`'s is
    // never evaluated, because that record overrides and never extends
    // -- the client reads neither field on that path.
    if (order.refresh == aoc::world::StackRefresh::ExtendDuration && !stack.extension.empty()) {
        if (const auto more = number_of(stack.extension, actor, now, record.name + " extension",
                                        chain.use, &record.tags))
            order.extension = *more;
    }
    return order;
}

const aoc::abilities::EffectRecord* EffectEngine::target_of(const std::string& target) const {
    if (const auto open = target.find("GetEffectRecordByName(\""); open != std::string::npos) {
        const auto from = open + std::string_view("GetEffectRecordByName(\"").size();
        const auto close = target.find('"', from);
        return close == std::string::npos ? nullptr : records_.find(target.substr(from, close - from));
    }
    if (const auto colon = target.find(':'); target.rfind("$#", 0) == 0 && colon != std::string::npos) {
        try { return records_.find_by_id(std::stoull(target.substr(colon + 1))); }
        catch (const std::exception&) { return nullptr; }
    }
    return nullptr;
}

void EffectEngine::modify(const std::string& name, uint64_t actor, Clock::time_point now, Chain& chain) {
    const auto* record = records_.modify(name);
    if (!record) return;
    for (const auto& target : record->targets) {
        const auto* effect = target_of(target);
        if (!effect) {
            spdlog::debug("[Combat] {} names an effect this server cannot find: {}", name, target);
            continue;
        }
        const auto view = world_.view(actor);
        if (!view) return;
        std::vector<aoc::world::StatusEffect> entries;
        for (const auto& on : view->effects) if (on.record == effect->id) entries.push_back(on);
        if (entries.empty()) continue;
        if (!record->delta_stacks.empty()) {
            const auto delta = number_of(record->delta_stacks, actor, now, name, chain.use, &effect->tags);
            if (delta) {
                int standing = 0;
                for (const auto& on : entries) standing += on.stacks;
                const int wanted = standing + static_cast<int>(*delta);
                if (wanted <= 0) {
                    for (const auto& on : entries) take_off(actor, on, now);
                    entries.clear();
                } else if (entries.size() == 1) {
                    auto changed = entries.front();
                    const auto grew = aoc::world::restack(changed, wanted);
                    if (world_.hold_effect(actor, changed).landed()) {
                        hold_down(actor, effect->name, grew);
                        sink_.effect_shown(actor, changed, length_of(changed));
                    }
                    entries.front() = changed;
                } else {
                    // How a count is set across separate entries
                    // (protocol-ref) is not read.
                    spdlog::debug("[Combat] {} would set {} stacks across {} entries of {}: not read",
                                  name, wanted, entries.size(), effect->name);
                }
            }
        }
        if (record->delta_seconds.empty()) continue;
        for (const auto& on : entries) {
            const auto delta = number_for(record->delta_seconds, actor, now, name, chain.use, on);
            if (!delta || !on.expires.time_since_epoch().count()) continue;
            const double left = std::max(0.0, std::chrono::duration<double>(on.expires - now).count());
            const double length = left + *delta;
            if (!(length > 0)) {
                take_off(actor, on, now);
                continue;
            }
            auto changed = on;
            changed.applied = now;
            changed.expires = now + std::chrono::duration_cast<Clock::duration>(
                                        std::chrono::duration<double>(length));
            if (!world_.hold_effect(actor, changed).landed()) continue;
            spdlog::info("[Combat] {} sets {} on actor {:#x} to {:.2f}s", name, on.name, actor, length);
            sink_.effect_shown(actor, changed, length);
        }
    }
}

std::optional<std::string> EffectEngine::cooldown_change_unread(const aoc::abilities::ModifyCooldown& record) {
    // Native ApplyModifyCooldownRecord (protocol-ref) handles bUseAbilityCost
    // in its own branch and skips DeltaSeconds/DeltaCharges/ShouldTriggerCooldown.
    if (record.use_ability_cost) return std::nullopt;
    const bool triggers = !record.should_trigger.empty() && record.should_trigger != "false" && record.should_trigger != "0";
    if (!record.delta_charges.empty()) {
        if (!record.delta_seconds.empty()) return std::string("it moves both charges and time");
        if (triggers) return "it can start a cooldown (ShouldTriggerCooldown " + record.should_trigger + ")";
        return std::nullopt;
    }
    if (triggers) {
        // Trigger-only records (e.g. Ranger_EnhanceArmament_*_EffectEnd) start the target ability's own cooldown.
        if (record.delta_seconds.empty()) return std::nullopt;
        return "it can start a cooldown (ShouldTriggerCooldown " + record.should_trigger + ")";
    }
    if (record.delta_seconds.empty()) return std::string("it moves no time (no DeltaSeconds)");
    return std::nullopt;
}

void EffectEngine::modify_cooldowns(const aoc::abilities::EffectHit& fired, uint64_t actor, Clock::time_point now,
                                    const Chain& chain) {
    for (const auto& name : fired.modify_cooldowns) {
        const auto* record = records_.modify_cooldown(name);
        if (!record) continue;
        const auto unread = [&](const std::string& why) {
            if (cooldowns_unread_.insert(name).second)
                spdlog::info("[Combat] {} (of {}) is not applied: {}", name, fired.name, why);
        };
        if (const auto why = cooldown_change_unread(*record)) {
            unread(*why);
            continue;
        }
        std::vector<uint64_t> abilities;
        for (const auto& expression : record->abilities) {
            const auto target = aoc::abilities::ModifyCooldown::target_of(expression);
            // By FName, ignoring case: `Fighter_OverPower` is `Fighter_Overpower`.
            const auto* named = !target.name.empty() && abilities_ ? abilities_->find_by_fname(target.name) : nullptr;
            // Dynamic ability expressions resolved from the active chain/use:
            // GetConsumedAbility() (Weapon_Proc_PerfectTiming), GetLastAbility(...) (Mage_Blink),
            // and GetUsingAbility(...) (Weapon_2H_Sword_Proc7).
            uint64_t dynamic = 0;
            if (expression == "GetConsumedAbility()") {
                if (chain.event && chain.event->ability) dynamic = chain.event->ability;
                else if (chain.use) dynamic = chain.use->consumed_ability;
            } else if (expression.rfind("GetLastAbility(", 0) == 0 && chain.use && chain.use->caster_last_ability) {
                dynamic = *chain.use->caster_last_ability;
            } else if (expression.rfind("GetUsingAbility(", 0) == 0 && chain.use && chain.use->caster_using_ability) {
                dynamic = *chain.use->caster_using_ability;
            }
            if (const uint64_t ability = target.id ? target.id : named ? named->id : dynamic)
                abilities.push_back(ability);
            else unread("its target " + expression + " names no ability this server can read without a use");
        }
        if (abilities.empty()) continue;
        // Native ApplyModifyCooldownRecord (protocol-ref): bUseAbilityCost
        // or trigger-only ShouldTriggerCooldown starts each target ability's cooldown.
        const bool triggers = !record->should_trigger.empty() && record->should_trigger != "false" && record->should_trigger != "0";
        if (record->use_ability_cost || (triggers && record->delta_seconds.empty() && record->delta_charges.empty())) {
            for (const auto ability : abilities) sink_.cooldown_ability_cost(actor, ability, name);
            continue;
        }
        // The chain's use, so `GetInstigator()` is still whoever landed the
        // hit, and both cooldown readers answer for the one whose cooldowns
        // move -- `actor`, not necessarily the instigator.
        auto use = chain.use ? *chain.use : aoc::world::EffectUse{};
        use.remaining_cooldown = [this, actor](uint64_t ability) -> float {
            const auto seconds = sink_.remaining_cooldown(actor, ability);
            if (!seconds) throw aoc::stats::ExpressionError("recipient cooldowns unavailable");
            return static_cast<float>(*seconds);
        };
        use.initial_cooldown = [this, actor](uint64_t ability) -> std::optional<float> {
            const auto seconds = sink_.initial_cooldown(actor, ability);
            return seconds ? std::optional<float>(static_cast<float>(*seconds)) : std::nullopt;
        };
        use.remaining_charges = [this, actor](uint64_t ability) -> float {
            const auto charges = sink_.remaining_charges(actor, ability);
            if (!charges) throw aoc::stats::ExpressionError("recipient charges unavailable");
            return static_cast<float>(*charges);
        };
        // Charge changes (+N or -N): Cleric_Mend_Recharge, Mage_EE_FireballCombo,
        // Ranger_Dash_Charge, Ranger_Dash_Remove_Cooldown.
        if (!record->delta_charges.empty()) {
            const auto charges = number_of(record->delta_charges, actor, now, name, &use);
            if (!charges) {
                spdlog::debug("[Combat] {} (of {}) on actor {:#x}: its DeltaCharges does not evaluate here", name,
                              fired.name, actor);
                continue;
            }
            const auto whole = static_cast<int32_t>(std::lround(*charges));
            if (whole != 0)
                for (const auto ability : abilities) sink_.charges_modified(actor, ability, whole, name);
            continue;
        }
        const auto delta = number_of(record->delta_seconds, actor, now, name, &use);
        if (!delta) {
            spdlog::debug("[Combat] {} (of {}) on actor {:#x}: its DeltaSeconds does not evaluate here", name,
                          fired.name, actor);
            continue;
        }
        if (*delta == 0) continue;
        for (const auto ability : abilities) sink_.cooldown_modified(actor, ability, *delta, name);
    }
}

double EffectEngine::length_of(const aoc::world::StatusEffect& entry) {
    if (!entry.expires.time_since_epoch().count()) return 0.0;
    return std::chrono::duration<double>(entry.expires - entry.applied).count();
}

std::optional<double> EffectEngine::number_for(const std::string& source, uint64_t actor, Clock::time_point now,
                                 const std::string& what, const aoc::world::EffectUse* use,
                                 const aoc::world::StatusEffect& entry) const {
    return number_of(source, actor, now, what, use, &entry.tags, nullptr, &entry);
}

bool EffectEngine::bound(const aoc::abilities::ReactionEvents& events, Bound to) {
    switch (to) {
        case Bound::OwnerHits: return events.owner_hits;
        case Bound::OwnerIsHit: return events.owner_is_hit;
        case Bound::AbilityConsume: return events.ability_consume;
        case Bound::OwnerDies: return events.owner_dies;
    }
    return false;
}

std::optional<double> EffectEngine::flat_health(const aoc::abilities::EffectMagnitude& magnitude, uint64_t actor,
                                                Clock::time_point now, const aoc::world::EffectUse* use,
                                                const aoc::world::ReactionEvent* event) const {
    if (!magnitude.damages() && !magnitude.heals()) {
        if (!magnitude.bindings().empty())
            if (const auto whole = whole_value(magnitude, actor, now, use, nullptr, event)) return whole;
        return number_of(magnitude.amount(), actor, now, magnitude.name, use, nullptr, event);
    }
    const auto bindings = magnitude.bindings();
    if (bindings.size() != magnitude.terms.size()) return std::nullopt;
    // A BVAdd-only heal is an additive amount, not a power coefficient.
    // restore_heal also accounts for the unbound BV default (one).
    if (magnitude.heals() && magnitude.binds_only_base_add())
        return number_of(bindings.front().second, actor, now, magnitude.name, use, nullptr, event);
    if (bindings.size() != 2) return std::nullopt;
    const std::string* add = nullptr;
    const std::string* base = nullptr;
    for (const auto& [id, expression] : bindings) {
        if (id == aoc::abilities::EffectMagnitude::kBaseTerm) base = &expression;
        else add = &expression;
    }
    if (!add || !base) return std::nullopt;
    const auto base_value = number_of(*base, actor, now, magnitude.name, use, nullptr, event);
    if (!base_value || *base_value != 0.0) return std::nullopt;
    return number_of(*add, actor, now, magnitude.name, use, nullptr, event);
}

void EffectEngine::restore_flat(const aoc::abilities::EffectHit& fired, const aoc::abilities::EffectMagnitude& magnitude,
                                double amount, uint64_t actor, const std::string& owner_key, uint64_t from_ability,
                                uint64_t source_effect, const EffectHitSource* confirmation_source, uint8_t heal_flags,
                                std::optional<bool> pvp_force) {
    const auto restored = world_.restore(actor, static_cast<float>(amount));
    spdlog::info("[Combat] {} heals actor {:#x} for {:.0f} (flat)", fired.name, actor, restored);
    say_heal(actor, restored, amount, fired.name);
    // Native hit confirmation retains requested healing even when its EffectiveValue is zero.
    if (restored > 0 || amount > 0) {
        EffectDamage heal{fired.name, fired.id, magnitude.id, amount, true};
        heal.heal_flags = heal_flags;
        heal.pvp_force = pvp_force;
        heal.requested_health = static_cast<float>(amount);
        // Native reaction executor 146BC0811-146BC092B passes its Reaction type/id and prediction00 to the common hit.
        if (reacting_record_)
            heal.confirmation_source = EffectHitSource{aoc::world::EffectContext::kReactionRecordType,
                                                       reacting_record_, false, false};
        else if (confirmation_source) heal.confirmation_source = *confirmation_source;
        sink_.effect_restored(owner_key, actor, heal, restored, from_ability);
    }
    notify_heal(fired, actor, owner_key, from_ability, static_cast<float>(amount), restored, source_effect, heal_flags,
                pvp_force);
}

void EffectEngine::notify_heal(const aoc::abilities::EffectHit& fired, uint64_t actor,
                                const std::string& owner_key, uint64_t from_ability,
                                float requested, float restored, uint64_t source_effect, uint8_t heal_flags,
                                std::optional<bool> pvp_force) {
    // Positive Health events use the same record-driven OwnerHits path for every known source.
    const auto caster = sink_.caster(owner_key);
    if (!caster && !sink_.use_for(owner_key)) return;
    const auto owner = sink_.actor_of(owner_key);
    if (!owner || !(requested > 0)) return;
    aoc::world::ReactionEvent event;
    event.hit_record = fired.id;
    event.pvp_force = pvp_force;
    event.hit_name = fired.name;
    event.tags = fired.tags;
    event.source_record = reacting_record_ ? reacting_record_ : source_effect ? source_effect : from_ability;
    event.source_type = reacting_record_ ? aoc::world::EffectContext::kReactionRecordType
                       : source_effect ? aoc::stats::kEffectType : aoc::world::EffectContext::kAbilityRecordType;
    event.landing_ability = from_ability;
    event.stat_mods = {{aoc::world::kHealthStat, requested}};
    event.effective_stat_mods = {{aoc::world::kHealthStat, restored}};
    event.hit_flags = heal_flags;
    if (reacting_) {
        // Beacon's heal must itself generate power, after the outer event
        // finishes. Its source remains a reaction, which Beacon's trigger
        // expressly excludes (design/effect-reactions.json:1172).
        pending_hit_events_.push_back({owner_key, owner, {actor}, std::move(event)});
        return;
    }
    owner_hits(owner_key, owner, std::move(event), {actor});
}

void EffectEngine::drain_hit_events() {
    if (reacting_ || draining_hit_events_) return;
    draining_hit_events_ = true;
    struct Leave { bool& flag; ~Leave() { flag = false; } } leave{draining_hit_events_};
    // A server guard, shared with effect chains' nesting bound: malformed
    // reactions cannot keep the event loop alive indefinitely.
    for (int depth = 0; depth < Chain::kMaxDepth && !pending_hit_events_.empty(); ++depth) {
        auto pending = std::move(pending_hit_events_);
        pending_hit_events_.clear();
        for (auto& hit : pending) {
            if (hit.kind == PendingHitEvent::Kind::ApplyingHit)
                applying_hit_reactions(hit.owner_key, hit.owner, std::move(hit.event), hit.targets, hit.phase);
            else if (hit.kind == PendingHitEvent::Kind::SettledHit)
                for (const auto target : hit.targets)
                    settled_body_and_spirit_reactions(hit.owner_key, hit.owner, target, hit.event);
            else
                owner_hits(hit.owner_key, hit.owner, std::move(hit.event), hit.targets, hit.defer_tank_courage);
        }
    }
    if (!pending_hit_events_.empty()) {
        spdlog::warn("[Combat] Reaction hit event chain exceeded {} levels", Chain::kMaxDepth);
        pending_hit_events_.clear();
    }
}

void EffectEngine::restore_heal(const aoc::abilities::EffectHit& fired, const aoc::abilities::EffectMagnitude& magnitude,
                                std::optional<double> coefficient, uint64_t actor, Clock::time_point now,
                                const aoc::world::EffectUse* use, const std::string& owner_key, uint64_t from_ability,
                                const aoc::world::ReactionEvent* event, uint64_t source_effect,
                                const EffectHitSource* confirmation_source, aoc::combat::HealingCritical critical) {
    // The hit's own HealM, where it binds one (`kHealingModHealMTerm`): HealingMod's multipliers read it.
    std::optional<aoc::world::EffectUse> heal_m_use;
    if (use)
        for (const auto& term : fired.input_terms)
            if (term.term_id == kHealingModHealMTerm && term.merge.find("Merge_Overwrite") != std::string::npos)
                heal_m_use = with_bound_heal_m(*use, number_of(term.value, actor, now, fired.name, use));
    if (heal_m_use) use = &*heal_m_use;
    if (!coefficient) {
        // `BVAdd` alone, `BV` at 0: the number itself, still under
        // HealingMod's multipliers (`heal_multiplied`) -- a salve's tick is
        // the item's Health times them, not times HealingPower too.
        const auto flat = flat_health(magnitude, actor, now, use, event);
        if (flat && *flat > 0) {
            double amount = use ? heal_multiplied(*flat, *use, actor) : *flat;
            if (magnitude.binds_only_base_add()) {
                // Archive Term.json: BaseValue defaults to 1; BaseValueAdd
                // defaults to 0. An omitted BV is NOT an explicit zero.
                if (!use) return;
                // Known zero power contributes zero to BV, but must not
                // discard positive BVAdd. Preserve scaled_heal's refusal
                // for unavailable/invalid power and coefficient-only heals.
                const auto power = use->caster_stat
                    ? use->caster_stat(aoc::world::kHealingPowerStat) : std::nullopt;
                const auto base = power && *power == 0.0f
                    ? std::optional<double>{0.0} : scaled_heal(1.0, *use, actor);
                if (!base) return;
                amount += *base;
            }
            if (!(use && use->creature_caster)) {
                if (aoc::balance::is_salve_hit(fired.name))
                    amount *= aoc::balance::combat_factor(aoc::balance::CombatRate::SalveHeal);
                else
                    amount *= aoc::balance::combat_factor(aoc::balance::CombatRate::PlayerHealing);
            }
            restore_flat(fired, magnitude, amount * critical.multiplier, actor, owner_key, from_ability,
                         source_effect, confirmation_source, critical.flags, use ? use->pvp_force : std::nullopt);
        }
        return;
    }
    const auto scaled = scaled_amount(magnitude, *coefficient, use, actor);
    if (!scaled) return;
    const double heal_scale = (use && use->creature_caster)
                                  ? 1.0
                                  : aoc::balance::combat_factor(aoc::balance::CombatRate::PlayerHealing);
    const double requested = *scaled * critical.multiplier * heal_scale;
    const auto restored = world_.restore(actor, static_cast<float>(requested));
    spdlog::info("[Combat] {} heals actor {:#x} for {:.0f} ({:.2f} x power)", fired.name, actor, restored,
                 *coefficient);
    say_heal(actor, restored, requested, fired.name);
    if (restored > 0 || requested > 0) {
        EffectDamage heal{fired.name, fired.id, magnitude.id, *coefficient};
        heal.heal_flags = critical.flags;
        heal.requested_health = static_cast<float>(requested);
        if (reacting_record_)
            heal.confirmation_source = EffectHitSource{aoc::world::EffectContext::kReactionRecordType,
                                                       reacting_record_, false, false};
        else if (confirmation_source) heal.confirmation_source = *confirmation_source;
        if (use) heal.pvp_force = use->pvp_force;
        sink_.effect_restored(owner_key, actor, heal, restored, from_ability);
    }
    notify_heal(fired, actor, owner_key, from_ability, static_cast<float>(requested), restored, source_effect, critical.flags,
                use ? use->pvp_force : std::nullopt);
}

std::vector<EffectDamage> EffectEngine::deal_health(const std::string& hit_name, uint64_t actor, Clock::time_point now,
                                      const std::optional<aoc::world::CharacterSnapshot>& caster,
                                      const aoc::world::EffectUse* use, const std::string& owner_key,
                                      uint64_t from_ability, const aoc::world::ReactionEvent* event,
                                      const aoc::world::ReactionEvent* current_hit,
                                      const EffectHitSource* confirmation_source) {
    std::vector<EffectDamage> dealt;
    const auto* fired = records_.hit(hit_name);
    if (!fired) return dealt;
    const bool tank_reflect = caster && caster->identity.class_name == "Tank"
        && fired->name == "Tank_Deflect_Reflect_Hit";
    // A scalar event with unknown source is not the causal native hit.
    if (tank_reflect && (!event || !current_hit)) return dealt;
    if (current_hit && (!tank_reflect || !event || !event->native_hit || !event->native_header
        || !current_hit->native_hit || !current_hit->native_header
        || current_hit->native_hit->targets.size() != 1
        || !current_hit->native_hit->targets.front().valid
        || current_hit->native_hit->targets.front().actor != actor)) return dealt;
    // A creature reaction uses its actual sheet, without a character snapshot.
    const bool creature_heal = use && use->creature_caster;
    if (!caster && !creature_heal) return dealt;
    const auto critical = use ? native_heal_critical(*fired, actor, *use, now)
                             : aoc::combat::HealingCritical{};
    const bool native_damage = caster && use
        && (aoc::abilities::has_tag(fired->tags, "Element.Physical")
            || aoc::abilities::has_tag(fired->tags, "Element.Magical")
            || (fired->critical && fired->critical->uses_item_tags));
    uint8_t native_current_flags = 0;
    if (current_hit) {
        if (!use) return dealt;
        const auto miss = hit_roll(*fired, actor, *use, *current_hit, false, now);
        if (!miss || *miss) return dealt;
        const auto block = hit_roll(*fired, actor, *use, *current_hit, true, now);
        if (!block) return dealt;
        native_current_flags = aoc::combat::player_hit_block_flags(0, false, *block);
    }
    const auto* damage_source = current_hit ? current_hit : event;
    const auto source_record = current_hit ? current_hit->source_record
        : reacting_record_ ? reacting_record_ : damage_source ? damage_source->source_record : from_ability;
    const auto source_type = current_hit ? current_hit->source_type
        : reacting_record_ ? aoc::abilities::kReactionType
        : damage_source ? damage_source->source_type : aoc::abilities::kAbilityRecordType;
    const auto damage_critical = native_damage ? native_damage_critical(*fired, actor, *use, now, {},
        source_record, source_type)
                                             : aoc::combat::HealingCritical{};
    for (const auto* magnitude : records_.moved_by(hit_name)) {
        if (magnitude->stat != "Health") continue;
        if (use && use->creature_caster && magnitude->damages()) {
            const auto target = world_.view(actor);
            const auto coefficient = aoc::abilities::NpcAttackCatalog::coefficient_of(
                *magnitude, use->caster_elite_rank.value_or(0), aoc::abilities::NpcAttackCatalog::kMiddleRoll,
                0, {use->caster_effects, target ? &target->effects : nullptr, now});
            if (coefficient && *coefficient > 0)
                dealt.push_back({fired->name, fired->id, magnitude->id, *coefficient});
            continue;
        }
        if (native_damage && magnitude->damages()) {
            auto current = current_hit ? *current_hit : event ? *event : aoc::world::ReactionEvent{};
            current.hit_record = fired->id; current.hit_name = fired->name; current.tags = fired->tags;
            current.source_record = source_record; current.source_type = source_type;
            current.hit_flags = native_current_flags | damage_critical.flags;
            if (current_hit) {
                auto rows = std::make_shared<aoc::combat::NativeHitEvent>(*current.native_hit);
                rows->targets.front().flags = current.hit_flags.value();
                current.native_hit = std::move(rows);
            }
            if (const auto amount = native_damage_amount(*magnitude, actor, *use, now, current,
                    current_hit ? event : nullptr)) {
                EffectDamage damage{fired->name, fired->id, magnitude->id, *amount, true};
                damage.native_damage = true;
                damage.heal_flags = current.hit_flags.value();
                if (reacting_record_)
                    damage.confirmation_source = EffectHitSource{aoc::abilities::kReactionType,
                        reacting_record_, false, false};
                if (current_hit) {
                    current.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(*amount)}};
                    auto rows = std::make_shared<aoc::combat::NativeHitEvent>(*current.native_hit);
                    rows->targets.front().stat_mods = current.stat_mods;
                    current.native_hit = std::move(rows);
                    damage.current_hit = std::make_shared<const aoc::world::ReactionEvent>(std::move(current));
                    damage.causal_hit = std::make_shared<const aoc::world::ReactionEvent>(*event);
                }
                dealt.push_back(std::move(damage));
            }
            continue;
        }
        if (magnitude->heals()) {
            restore_heal(*fired, *magnitude,
                         use ? heal_coefficient(*magnitude, actor, *use, now, event)
                             : heal_coefficient(*magnitude, actor, *caster, now), actor, now, use,
                         owner_key, from_ability, event, 0, confirmation_source, critical);
            continue;
        }
        if (!caster) continue; // No new creature damage/flat-health path.
        if (!magnitude->damages()) {
            const auto flat = flat_health(*magnitude, actor, now, use, event);
            if (!flat || *flat == 0.0) continue;
            // A critical flag alone does not scale a plain expression.
            // HealingCriticalPower belongs to HealingMod's CHeal term,
            // which Judgment's requested-damage lifesteal does not call.
            if (*flat > 0) restore_flat(*fired, *magnitude, *flat, actor, owner_key, from_ability,
                                       0, confirmation_source, critical.flags, use ? use->pvp_force : std::nullopt);
            else dealt.push_back({fired->name, fired->id, magnitude->id, -*flat, true});
            continue;
        }
        if (magnitude->reads_hit_event() && event) {
            if (const auto flat = flat_health(*magnitude, actor, now, use, event); flat && *flat > 0) {
                dealt.push_back({fired->name, fired->id, magnitude->id, *flat, true});
                continue;
            }
            const auto whole = whole_value(*magnitude, actor, now, use, nullptr, event,
                                           /*damage_mod_as_power=*/true);
            if (whole && *whole < 0) {
                dealt.push_back({fired->name, fired->id, magnitude->id, -*whole, true});
                continue;
            }
        }
        const auto coefficient = damage_coefficient(*magnitude, actor, *caster, now);
        if (coefficient && *coefficient > 0) {
            dealt.push_back({fired->name, fired->id, magnitude->id, *coefficient});
            continue;
        }
        const auto flat = flat_health(*magnitude, actor, now, use, event);
        if (flat && *flat > 0) dealt.push_back({fired->name, fired->id, magnitude->id, *flat, true});
    }
    if (use) for (auto& damage : dealt) damage.pvp_force = use->pvp_force;
    return dealt;
}

// Whether a reaction's hit is one the owner takes once per complete hit (`react`'s grouped owner flush, #1426): it takes
// effects off, recurses, or moves Tank_Courage. Known from the hit record alone, so it is settled once per hit id and not
// with every OwnerHits reaction of every hit (two record lookups by name and one per stat mod, live 2026-11-22).
bool EffectEngine::owner_once_hit(const aoc::abilities::ReactionHit& delivered) {
    const auto settle = [&] {
        const auto* hit = delivered.id ? records_.hit_by_id(delivered.id) : records_.hit(delivered.name);
        if (!hit) return false;
        if (!hit->removes.empty() || !hit->recursive.empty()) return true;
        return std::any_of(hit->stat_mods.begin(), hit->stat_mods.end(), [&](const std::string& name) {
            const auto* magnitude = records_.magnitude(name);
            return magnitude && (magnitude->stat == "Tank_Courage" || magnitude->stat == "Fighter_Momentum");
        });
    };
    if (!delivered.id) return settle();
    const auto [it, fresh] = owner_once_hits_.try_emplace(delivered.id, false);
    if (fresh) it->second = settle();
    return it->second;
}

void EffectEngine::react(const std::string& owner_key, uint64_t owner, const aoc::world::ReactionEvent& input_event,
           const std::vector<uint64_t>& targets, uint64_t instigator, Bound to,
           const std::vector<aoc::abilities::Reaction>* applying, OwnerHitScope scope,
           const std::vector<aoc::abilities::Reaction>* hit_reactions) {
    if (!reactions_) return;
    const bool previous_reacting = reacting_;
    if (previous_reacting) {
        // Native incoming dispatch 146124B10 -> 146125D80 is synchronous
        // inside reaction ApplyHit (146BD580E -> 146BAD3D0). A recipient's
        // Guard/passives must see the actual reflected hit. Keep every
        // unreviewed nested path behind the existing reentrancy guard.
        const auto* reflected = records_.hit_by_id(input_event.hit_record);
        const auto* reflect = records_.find("Tank_Reflect");
        const auto& raw = input_event.native_hit;
        const auto& header = input_event.native_header;
        if (to != Bound::OwnerIsHit || applying || hit_reactions
            || !reflected || reflected->name != "Tank_Deflect_Reflect_Hit" || !reflect
            || input_event.source_type != aoc::abilities::kReactionType
            || !reacting_record_ || input_event.source_record != reacting_record_
            || !raw || raw->targets.size() != 1 || !raw->targets.front().valid
            || raw->targets.front().actor != owner || !raw->instigator_actor
            || raw->source_actor != raw->instigator_actor || sink_.actor_of(owner_key) != owner
            || !header || !header->hit_record || !header->source_record
            || header->hit_record->type != aoc::world::EffectContext::kHitRecordType
            || header->hit_record->guid != reflected->id
            || header->source_record->type != aoc::abilities::kReactionType
            || header->source_record->guid != reacting_record_) return;
        const auto& triggers = reactions_->reactions_of(reflect->id);
        if (std::none_of(triggers.begin(), triggers.end(), [&](const auto& reaction) {
                return reaction.id == reacting_record_ && reaction.name == "Tank_Reflect_Trigger";
            })) return;
    }
    auto view = world_.view(owner);
    if (!view) return;
    auto event = input_event;
    // The reaction source remains its owner when a hit targets someone
    // else. Death's Mark compares the dead source's max HP to the killer's.
    event.source_view = *view;
    if (event.native_hit) event.native_source_actor = owner;
    const auto now = aoc::world::EffectClock::now();
    const auto key_for = [&](uint64_t actor) -> std::optional<std::string> {
        if (!actor) return std::nullopt;
        if (sink_.actor_of(owner_key) == actor) return owner_key;
        if (const auto key = sink_.key_of(actor)) return key;
        // OwnerHits/OwnerIsHit explicitly bind this key to their owner; legacy OwnerDies binds its killer.
        if (!sink_.actor_of(owner_key) && ((to != Bound::OwnerDies && actor == owner)
            || (to == Bound::OwnerDies && actor == instigator)))
            return owner_key;
        return std::nullopt;
    };
    const auto trigger_key = key_for(event.native_hit && event.native_hit->instigator_actor
        ? event.native_hit->instigator_actor : instigator);
    const auto caster = trigger_key ? sink_.caster(*trigger_key) : std::nullopt;
    std::optional<aoc::world::EffectUse> use;
    if (caster) { use = use_of(*caster, 1.0f, true); use->owner_key = *trigger_key; }
    else if (trigger_key) {
        use = sink_.use_for(*trigger_key);
        if (use && !use->creature_caster) return;
        if (use) use->owner_key = *trigger_key;
    }
    if (use && to == Bound::OwnerHits) use->pvp_force = input_event.pvp_force;
    // What the reaction's hits are put on and confirmed under: the ability
    // whose landing this is, where the event's source is the projectile
    // that carried it (`ReactionEvent::landing_ability`).
    const uint64_t from_ability = event.landing_ability ? event.landing_ability : event.source_record;
    // The hit's HitSource as the actor applying a reaction's hits: the actor
    // that carried it. A blow nothing separate carried is its instigator's
    // own, as a player's blow names its striker (`land_on_player`). A
    // creature's swing on a player (`land_npc_attack`) records no source
    // actor, and reading that 0 left Anvilguard's Barrier proc (applied by
    // HitSource) with no one to apply it on every creature blow (#1318).
    const uint64_t hit_source = !event.native_hit ? instigator
        : event.native_hit->source_actor ? event.native_hit->source_actor : event.native_hit->instigator_actor;
    if (use && caster && abilities_ && to == Bound::OwnerHits)
        use->reviewed_item_hit = aoc::combat::reviewed_item_hit(abilities_->find(from_ability));
    auto trigger_use = use.value_or(aoc::world::EffectUse{});
    trigger_use.target_skill_purchased = [this, key = key_for(owner)](uint64_t tree,
            uint64_t skill) -> std::optional<bool> {
        if (!key) return std::nullopt;
        if (const auto target = sink_.caster(*key)) return skill_purchased(*target, tree, skill);
        const auto target = sink_.use_for(*key);
        return target && target->skill_purchased
            ? std::optional<bool>(target->skill_purchased(tree, skill)) : std::nullopt;
    };
    reacting_ = true;
    struct Leave {
        bool& flag; bool previous;
        ~Leave() { flag = previous; }
    } leave{reacting_, previous_reacting};
    std::vector<aoc::world::StatusEffect> hit_owner;
    if (applying || hit_reactions) {
        aoc::world::StatusEffect hit;
        hit.name = event.hit_name;
        hit.record = event.hit_record;
        hit.instigator = owner_key;
        hit.pvp_force = input_event.pvp_force;
        hit_owner.push_back(std::move(hit));
    }
    const auto* explicit_rules = applying ? applying : hit_reactions;
    if (!explicit_rules && (to == Bound::OwnerHits || to == Bound::OwnerIsHit)) {
        const auto passive_key = key_for(owner);
        std::optional<aoc::world::CharacterSnapshot> passive_caster;
        std::optional<aoc::world::EffectUse> passive_use;
        const auto* owner_stats = use ? &*use : nullptr;
        if (!passive_key || !trigger_key || *passive_key != *trigger_key) {
            owner_stats = nullptr;
            if (passive_key) {
                passive_caster = sink_.caster(*passive_key);
                passive_use = passive_caster ? std::optional(use_of(*passive_caster, 1.0f, true))
                                             : sink_.use_for(*passive_key);
                if (passive_use) owner_stats = &*passive_use;
            }
        }
        if (design_ && reactions_) for (const auto& passive : design_->positive_stat_passives()) {
            if (standing(owner, passive.effect_id)) continue;
            const auto& rs = reactions_->reactions_of(passive.effect_id);
            if (std::none_of(rs.begin(), rs.end(), [&](const auto& r) { return bound(r.events, to); })) continue;
            if (view->stat_of(passive.stat_name) > 0.0f
                || (owner_stats && owner_stats->caster_stat
                    && owner_stats->caster_stat(passive.stat_id).value_or(0.0f) > 0.0f)) {
                if (grant(owner_key, owner, passive.effect_id)) {
                    view = world_.view(owner);
                    if (!view) return;
                }
            }
        }
    }
    for (const auto& standing : explicit_rules ? hit_owner : view->effects) {
        // `take_off` only marks an entry doomed -- its clock set to
        // before now -- and leaves it standing until the next `expire`
        // pass reaps it. A second hit in the same drain must not answer
        // a reaction for an entry the first hit already took off
        // (docs/open-defects.md, "`take_off` leaves the entry standing
        // until the next tick").
        if (standing.expires.time_since_epoch().count() && standing.expires <= now) continue;
        for (const auto& reaction : explicit_rules ? *explicit_rules : reactions_->reactions_of(standing.record)) {
            if (!bound(reaction.events, to) || (applying && !reaction.evaluate_applying_hit)) continue;
            // Retail's weapon finisher / AoE is one FHitInst with all recipients.
            // Keep per-target reactions on the scalar path, but evaluate owner-only
            // once-per-hit reactions (effect-removing costs like Bard_ResonantWeapon_Cost3,
            // owner-centred recursive AoEs, Tank Courage, and Fighter Momentum) once on
            // the grouped flush (#1426, #1857). Self-only Fighter Form finisher reactions
            // (`applicable_targets == 1`) that read Fighter_Momentum (`6064629959589298751`,
            // e.g. Regenerative Form of Fluidity and Meditative Form of Celerity) also run
            // once on the grouped flush so they read Momentum after Fighter_Passive_Momentum
            // in ActiveEffects order and restore once per finisher rather than N times.
            const bool owner_only_targets = reaction.targets.owner && !reaction.targets.targets
                && !reaction.targets.instigator && !reaction.targets.hit_source
                && !reaction.targets.hit_instigator && reaction.targets.others.empty();
            const bool self_only_momentum_reader = reaction.targets.owner && reaction.targets.targets
                && !reaction.targets.instigator && !reaction.targets.hit_source
                && !reaction.targets.hit_instigator && reaction.targets.others.empty()
                && !reaction.hits.empty()
                && std::all_of(reaction.hits.begin(), reaction.hits.end(), [&](const auto& delivered) {
                       const auto* hit = delivered.id ? records_.hit_by_id(delivered.id) : records_.hit(delivered.name);
                       if (!hit || hit->targets != 1) return false;
                       return std::any_of(hit->stat_mods.begin(), hit->stat_mods.end(), [&](const std::string& name) {
                           const auto* magnitude = records_.magnitude(name);
                           return magnitude && magnitude->value.find("6064629959589298751") != std::string::npos;
                       });
                   });
            const bool grouped_owner = !applying && to == Bound::OwnerHits
                && (self_only_momentum_reader
                    || (owner_only_targets
                        && std::any_of(reaction.hits.begin(), reaction.hits.end(),
                                       [&](const auto& delivered) { return owner_once_hit(delivered); })));
            if ((scope == OwnerHitScope::PerTarget && grouped_owner)
                || (scope == OwnerHitScope::GroupedOwner && !grouped_owner)) continue;
            // The standing entry is the one in question: `GetEffectInstigator()`
            // answers for it, as `GetEffectElapsedTime` already did for a
            // modify-effect's DeltaSeconds (`number_for`). A trigger's own
            // `GetConsumedAbility() ==/!= $#...$` is answered by the
            // evaluator's record comparison (`EffectContext::is_record`).
            if (!passes(reaction.trigger, owner, now, reaction.name, &trigger_use,
                        &standing.tags, &event, &standing))
                continue;
            const auto previous_reaction = reacting_record_;
            reacting_record_ = reaction.id;
            struct ReactionSource {
                uint64_t& current;
                uint64_t previous;
                ~ReactionSource() { current = previous; }
            } reaction_source{reacting_record_, previous_reaction};
            std::vector<uint64_t> landing;
            const auto add = [&](uint64_t actor) {
                if (actor && std::find(landing.begin(), landing.end(), actor) == landing.end())
                    landing.push_back(actor);
            };
            // Instigator belongs to the standing effect, separately from
            // HitInstigator/HitSource (docs/open-defects.md, "Whose Hex
            // comes back"). Bountiful refunds the blessing's donor even
            // though OwnerHits was dispatched by the blessed ally.
            uint64_t found = 0;
            if (const auto creature = aoc::world::npc_owner_actor(standing.instigator)) found = *creature;
            else found = sink_.actor_of(standing.instigator);
            // OwnerHits names its owner. NPC OwnerIsHit/OwnerDies callers
            // may pass the striking player's key for the use instead, so
            // equality with that key cannot identify the struck actor.
            if (!found && to == Bound::OwnerHits && standing.instigator == owner_key)
                found = owner;
            // The standing effect owns Instigator independently of the incoming hit.
            const uint64_t reacting = found ? found : to == Bound::OwnerIsHit ? owner : instigator;
            // Who the reaction's hits are applied by (its `instigator` flags),
            // and whether that is the owner standing in for one not found.
            const uint64_t selected_actor = reaction.instigator.owner ? owner
                : reaction.instigator.instigator ? reacting
                : reaction.instigator.hit_source ? hit_source
                : reaction.instigator.hit_instigator ? event.native_hit ? event.native_hit->instigator_actor : instigator : 0;
            const auto appliers = reaction.instigator.targets ? std::span<const uint64_t>(targets)
                : std::span<const uint64_t>(&selected_actor, 1);
            for (const auto self : appliers) {
                const auto selected_key = reaction.instigator.instigator && found
                    ? std::optional<std::string>(standing.instigator) : key_for(self);
                if (!selected_key || !self || (reaction.instigator.instigator && !found)) continue;
                const auto& reaction_key = *selected_key;
                auto reaction_caster = trigger_key && reaction_key == *trigger_key ? caster : sink_.caster(reaction_key);
                auto reaction_use = trigger_key && reaction_key == *trigger_key ? use : std::optional<aoc::world::EffectUse>{};
                if (!trigger_key || reaction_key != *trigger_key) {
                    if (reaction_caster) reaction_use = use_of(*reaction_caster, 1.0f, true);
                    else reaction_use = sink_.use_for(reaction_key);
                    if (reaction_use) reaction_use->owner_key = reaction_key;
                }
                if (!reaction_use) continue;
                if (reaction_use && standing.pvp_force)
                    reaction_use->pvp_force = standing.pvp_force;
                if (reaction.targets.owner) add(owner);
                if (reaction.targets.instigator && found) add(found);
                if (reaction.targets.hit_source) add(hit_source);
                if (reaction.targets.hit_instigator)
                    add(event.native_hit ? event.native_hit->instigator_actor : instigator);
                if (reaction.targets.targets) for (const auto actor : targets) add(actor);
                if (reaction.targets.hit_instigators_pet) {
                    const uint64_t pet = instigator ? sink_.pet_of(instigator) : 0;
                    if (pet) add(pet);
                }
                for (const auto& hit : reaction.hits)
                    for (const auto actor : landing) {
                        // By id first: a reaction's hit the export could not name
                        // (`Tank_Deflect->Tripped`, a `>` in its name) is listed as
                        // `?` beside its id, and by that name nothing is found
                        // (`Tank_Reflect_Trigger`'s second hit).
                        const auto* listed = hit.id ? records_.hit_by_id(hit.id) : nullptr;
                        const std::string& hit_name = listed ? listed->name : hit.name;
                        // A hit whose ApplicableTargets has no Self never lands on
                        // whoever applies it, as `world::hit_is_for` answers for a
                        // source: a tank's own rolling Delay Pain tick is its own
                        // HitSource, and `Tank_Reflect_Trigger`'s Enemy-only
                        // `Tank_Deflect_Reflect_Hit` and mask-0 `Tank_Deflect->Tripped`
                        // would reflect onto the tank; `Fighter_Passive_Wound` names
                        // Owner beside Targets for its Enemy-only wound (found in review).
                        const auto* hit_record = listed ? listed : records_.hit(hit_name);
                        if (hit_record && actor == self
                            && !(hit_record->targets & aoc::world::affected_target::kSelf))
                            continue;
                        // And a hit for Self alone lands on whoever applies it and
                        // on no one else the reaction names beside them, as
                        // `world::hit_is_for` answers for anyone but the source.
                        // Regenerative Form of Fluidity names Owner and Targets,
                        // and its heal, `Fighter_Passive_FormOfFluidity_Regenerative`
                        // (applicable_targets 1, design/effect-records.json),
                        // healed every enemy the finisher struck as well as the
                        // Fighter (review of combined board MR 5, 2026-10-14).
                        // Only where the applier is among those it lands on: a
                        // reaction that names only others for a Self-only hit
                        // (SpiritWolf's slow, the Raptors' Courage) still lands it
                        // on them.
                        if (hit_record && actor != self
                            && hit_record->targets == aoc::world::affected_target::kSelf
                            && std::find(landing.begin(), landing.end(), self) != landing.end())
                            continue;
                        Chain chain;
                        chain.use = reaction_use ? &*reaction_use : nullptr;
                        // So the hit's own magnitude can read the event too
                        // (`GetStatModValue(GetHitEvent(), ...)`), not only
                        // its trigger above: `Tank_Passive_Courageous_
                        // CourageOnTakeDmg`'s DamageReceived term
                        // (design/effect-records.json:88949,
                        // docs/open-defects.md).
                        chain.event = &event;
                        // And what it moves that the client draws is confirmed
                        // under this reaction (`IEffectSink::effect_moved`).
                        chain.reaction = reaction.id;
                        chain.origin_reaction = reaction.id;
                        std::optional<aoc::world::ReactionEvent> reflect_current;
                        const auto& selector = reaction.targets;
                        if (hit_record && hit_record->name == "Tank_Deflect_Reflect_Hit"
                            && reaction.name == "Tank_Reflect_Trigger" && to == Bound::OwnerIsHit
                            && reaction_caster && reaction_caster->identity.class_name == "Tank"
                            && self == owner && found == owner && reaction_use
                            && selector.hit_source && !selector.owner && !selector.instigator
                            && !selector.targets && !selector.hit_instigator && selector.others.empty()
                            && landing.size() == 1 && event.native_hit && event.native_header
                            && event.native_hit->targets.size() == 1
                            && event.native_hit->targets.front().valid
                            && event.native_hit->targets.front().actor == owner
                            && event.native_hit->instigator_actor && hit_source == actor
                            && event.native_header->hit_record && event.native_header->source_record
                            && event.native_header->hit_record->type == aoc::world::EffectContext::kHitRecordType
                            && event.native_header->hit_record->guid == event.hit_record
                            && event.native_header->source_record->type == event.source_type
                            && event.native_header->source_record->guid == event.source_record
                            && event.source_type && event.source_record
                            && hit_record->effects.empty() && hit_record->recursive.empty()
                            && hit_record->projectiles.empty() && hit_record->stat_mods.size() == 1
                            && hit_record->stat_mods.front() == "Tank_Reflect_Damage") {
                            reflect_current.emplace();
                            auto& current = *reflect_current;
                            current.hit_record = hit_record->id; current.hit_name = hit_record->name;
                            current.tags = hit_record->tags;
                            current.source_type = aoc::abilities::kReactionType; current.source_record = reaction.id;
                            current.owner_is_instigator = true;
                            current.hit_flags = 0; current.num_targets = 1;
                            current.native_source_actor = owner;
                            current.pvp_force = reaction_use->pvp_force;
                            current.native_header = aoc::world::NativeHitExpressionHeader{
                                aoc::stats::RecordRef{aoc::world::EffectContext::kHitRecordType, hit_record->id},
                                hit_record->name, hit_record->tags,
                                aoc::stats::RecordRef{aoc::abilities::kReactionType, reaction.id}, reaction.name,
                                std::nullopt};
                            auto raw = std::make_shared<aoc::combat::NativeHitEvent>();
                            raw->instigator_actor = self; raw->source_actor = owner;
                            raw->targets.push_back({actor, true, 0, {}, {}, world_.view(actor)});
                            current.native_hit = std::move(raw);
                        }
                        bool hit_landed = false;
                        auto dealt = apply_hit(reaction_key, hit_name, actor, now, from_ability, chain,
                                               &hit_landed);
                        // `apply_hit`'s own `move_stats` skips the hit's
                        // Health on purpose -- a hit an ability lands has its
                        // Health dealt through the caster's own confirmation.
                        // A reaction's hit has no such landing, so it is
                        // dealt here (`deal_health`), through the same
                        // coefficient gate an ability's own damage already
                        // goes through, not the raw term `fire` still reads.
                        // Only when `apply_hit` says the hit's own
                        // requirement let it through: `deal_health` itself
                        // never asks it, and `Mage_Fuse`'s hit requirement is
                        // `false` (design/effect-records.json,
                        // Mage_Status_Conflagrating -- "disabling this
                        // version of FUSE for now") while `Mage_Shatter`'s
                        // gates on `Debuff.Frozen`/skill purchased/ICD; an
                        // unconditional `deal_health` would deal both hits'
                        // Health regardless (found in review, 2026-09-25).
                        if (hit_landed) {
                            // This receipt follows the actual hit requirement/life
                            // admission. Health delivery has its own later commit;
                            // consumers here must qualify known bare records.
                            if (applied_hit_observer_ && chain.reaction && self && owner)
                                if (const auto* accepted = records_.hit(hit_name))
                                    (*applied_hit_observer_)({accepted->id, chain.reaction, self, owner, actor,
                                        chain.event ? chain.event->native_hit : nullptr});
                            auto health = deal_health(hit_name, actor, now, reaction_caster, chain.use, reaction_key,
                                                      from_ability, &event, reflect_current ? &*reflect_current : nullptr);
                            dealt.insert(dealt.end(), health.begin(), health.end());
                            // And what it puts on whoever the reaction names
                            // its instigator (`EffectsAppliedToSelf`), as a
                            // cast's landing does in `land`: Heartseeker_2's
                            // Heartseeker_Buff on the swinger, the Proc_*_3P
                            // ProcHits' buffs on the wearer.
                            if (const auto* fired = records_.hit(hit_name); fired && self)
                                apply_self_effects(*fired, reaction_key, self, from_ability, now, chain.use, {});
                            // A reaction's hit for its own actor that recurses
                            // into another hit for that actor lands it too, as
                            // `fire` does for an effect's own hit: the axe's
                            // Refreshing Followthrough spends its proc through
                            // `Weapon_2H_Sword_Proc3_RemoveProc_Hit`, which only
                            // its recursion names.
                            for (const auto& [next, targeting] : self_recursions(*records_.hit(hit_name))) {
                                if (chain.depth >= Chain::kMaxDepth) break;
                                ++chain.depth;
                                auto more = apply_hit(reaction_key, next->name, actor, now, from_ability, chain);
                                dealt.insert(dealt.end(), more.begin(), more.end());
                                if (self) launch_to_friends(reaction_key, *next, targeting, self, now, from_ability,
                                                            reaction_caster, chain);
                                --chain.depth;
                            }
                            // Pet-owner-targeted and pet-targeted reaction recursions
                            // (Summoner_Amplify_Recharging_{Guardian,Hunter,Mystic}, #754).
                            if (const auto* fired = records_.hit(hit_name); fired && chain.depth < Chain::kMaxDepth) {
                                for (const auto& link : fired->recursive) {
                                    const auto* next = records_.hit_by_id(link.hit_id);
                                    if (!next) continue;
                                    uint64_t target_actor = 0;
                                    if (link.targeting == "Default_TargetPetOwner")
                                        target_actor = sink_.pet_owner_actor(actor);
                                    else if (link.targeting == "Default_TargetPet" || link.targeting == "Default_TargetPet_Extended")
                                        target_actor = sink_.pet_of(reaction_key);
                                    if (!target_actor || target_actor == actor) continue;
                                    auto landing = chain_for_landing(chain);
                                    ++landing.depth;
                                    auto more = apply_hit(reaction_key, next->name, target_actor, now, from_ability, landing);
                                    if (!more.empty()) sink_.effect_dealt(reaction_key, target_actor, more, from_ability);
                                }
                            }
                            // And a recursion for the party alone on the party
                            // members its area holds (`abilities::relays_to_party`):
                            // a weapon proc's aura. Each member lands on a chain of
                            // its own, as `launch_to_friends`' do: the aura's effect
                            // is the one the wielder's own landing just applied,
                            // and once per chain would refuse it to everyone else.
                            if (self && chain.depth < Chain::kMaxDepth)
                                for (const auto& [next, targeting] : walk_recursion(*records_.hit(hit_name),
                                         [](const auto& from, const auto& to, const std::string&) {
                                             return aoc::abilities::relays_to_party(from, to);
                                         }))
                                    for (const uint64_t other : sink_.also_reached(self, reaction_key, targeting,
                                                                                   next->targets)) {
                                        if (other == self) continue;
                                        auto landing = chain_for_landing(chain);
                                        ++landing.depth;
                                        auto more = apply_hit(reaction_key, next->name, other, now, from_ability, landing);
                                        if (!more.empty()) sink_.effect_dealt(reaction_key, other, more, from_ability);
                                    }
                            // An enemy hit's `Default_Recursive` link into an enemy
                            // hit lands on the actor it struck, and that hit's own
                            // area links leave from there (`bounce_from`):
                            // Enchant Weapon's Lightning proc into its Bounce
                            // (`abilities::recurses_on_struck`).
                            const auto has_enemy_area_bounce = [&](const aoc::abilities::EffectHit& candidate) {
                                return std::any_of(candidate.recursive.begin(), candidate.recursive.end(),
                                    [&](const auto& link) {
                                        if (link.targeting == "Default_Recursive" || link.targeting == "Default_Self")
                                            return false;
                                        const auto* hop = records_.hit_by_id(link.hit_id);
                                        return hop && (hop->targets & aoc::world::affected_target::kEnemy) != 0;
                                    });
                            };
                            if (const auto* fired = records_.hit(hit_name); fired) {
                                for (const auto& link : fired->recursive) {
                                    const auto* next = records_.hit_by_id(link.hit_id);
                                    if (!next || !aoc::abilities::recurses_on_struck(*fired, *next, link.targeting))
                                        continue;
                                    if (chain.depth >= Chain::kMaxDepth) break;
                                    ++chain.depth;
                                    bool next_landed = false;
                                    auto more = apply_hit(reaction_key, next->name, actor, now, from_ability, chain,
                                                          &next_landed);
                                    dealt.insert(dealt.end(), more.begin(), more.end());
                                    if (next_landed && world_.alive(actor)) {
                                        auto health = deal_health(next->name, actor, now, reaction_caster, chain.use,
                                                                  reaction_key, from_ability, &event);
                                        dealt.insert(dealt.end(), health.begin(), health.end());
                                    }
                                    if (next_landed) {
                                        // The struck actor is the chain's first landing:
                                        // counted under the record's caps like every
                                        // other, so the bounce never comes back to it.
                                        std::map<uint64_t, aoc::abilities::HitTally> tallies;
                                        auto& tally = tallies[next->id];
                                        ++tally.per_actor[actor];
                                        ++tally.total;
                                        bounce_from(reaction_key, *next, actor, now, from_ability, reaction_caster, chain,
                                                    tallies, 0);
                                    }
                                    --chain.depth;
                                }
                                if (has_enemy_area_bounce(*fired) && chain.depth < Chain::kMaxDepth) {
                                    std::map<uint64_t, aoc::abilities::HitTally> tallies;
                                    auto& tally = tallies[fired->id];
                                    ++tally.per_actor[actor];
                                    ++tally.total;
                                    bounce_from(reaction_key, *fired, actor, now, from_ability, reaction_caster, chain,
                                                tallies, 0);
                                }
                            }
                            // An enemy hit's `Default_Self` recursion into a
                            // Self hit lands on the caster, as `walk_recursion`
                            // does for an ability: the wand's Echo damage hit
                            // recurses into `Echo_Remove` (spends a tier stack)
                            // and `BonusBuff` (Essence Harvest), which never
                            // fired here, since `self_recursions` only follows
                            // a Self hit's own links.
                            if (const auto* fired = records_.hit(hit_name);
                                fired && self && !(fired->targets & 1)) {
                                const auto echoes = walk_recursion(
                                    *fired, [](const auto&, const auto& next, const std::string& targeting) {
                                        return targeting == "Default_Self" && (next.targets & 1) && !(next.targets & 2);
                                    });
                                for (const auto& [next, targeting] : echoes) {
                                    if (chain.depth >= Chain::kMaxDepth) break;
                                    ++chain.depth;
                                    auto more = apply_hit(reaction_key, next->name, self, now, from_ability, chain);
                                    dealt.insert(dealt.end(), more.begin(), more.end());
                                    --chain.depth;
                                }
                            }
                            // A hit that launches a projectile lands that
                            // projectile's own hits on the actor it was fired at,
                            // through the same gates as the reaction's hit: Arrow
                            // Storm's extra arrow (`Weapon_Proc_ArrowStorm_Hit_
                            // SpawnProjectile` -> `Shortbow_ArrowProc_Projectile`
                            // -> `Weapon_Proc_ArrowStorm_Hit`) landed nothing at
                            // all, on a mob or a player, because nothing read the
                            // launched projectile (t_70950d34). Who it may land on
                            // is the landed hit's own `applicable_targets`, as for
                            // the reaction's hit above; the reaction's own trigger
                            // refuses a landing whose source is this projectile,
                            // and `reacting_` keeps it from answering itself.
                            if (const auto* fired = records_.hit(hit_name); fired && projectile_hits_) {
                                for (const auto projectile : fired->projectiles) {
                                    const auto* landed = projectile_hits_->projectile_hits(projectile);
                                    if (!landed) continue;
                                    for (const auto landed_id : *landed) {
                                        const auto* next = records_.hit_by_id(landed_id);
                                        if (!next || !world_.alive(actor)) continue;
                                        if (actor == self && !(next->targets & aoc::world::affected_target::kSelf))
                                            continue;
                                        if (chain.depth >= Chain::kMaxDepth) break;
                                        ++chain.depth;
                                        bool next_landed = false;
                                        auto more = apply_hit(reaction_key, next->name, actor, now, from_ability, chain,
                                                              &next_landed);
                                        dealt.insert(dealt.end(), more.begin(), more.end());
                                        if (next_landed) {
                                            auto health = deal_health(next->name, actor, now, reaction_caster, chain.use,
                                                                      reaction_key, from_ability, &event);
                                            dealt.insert(dealt.end(), health.begin(), health.end());
                                            // A reaction-spawned projectile's landed hit can itself bounce across
                                            // enemies (Bard_DiscordantNote -> Bard_Misc_Discordance1 -> Hit1 -> Bounce1/2, #1464).
                                            if (has_enemy_area_bounce(*next)) {
                                                std::map<uint64_t, aoc::abilities::HitTally> tallies;
                                                auto& tally = tallies[next->id];
                                                ++tally.per_actor[actor];
                                                ++tally.total;
                                                bounce_from(reaction_key, *next, actor, now, from_ability,
                                                            reaction_caster, chain, tallies, 0);
                                            }
                                        }
                                        --chain.depth;
                                    }
                                }
                            }
                        }
                        // What the hit takes off (`Mage_Status_Shocked_ReactedHit`'s
                        // `removes: [Status_Shocked]`) came off inside
                        // `apply_hit`, before its effects and only if it
                        // landed; a second pass here would double
                        // `max_removed` (found reviewing the merge of
                        // fix/advantage-grants, 2026-09-24).
                        spdlog::info("[Combat] {} of {} on actor {:#x} fires {} on actor {:#x}",
                                     reaction.name, standing.name, owner, hit_name, actor);
                        if (!dealt.empty()) sink_.effect_dealt(reaction_key, actor, dealt, from_ability);
                    }
            }
            // A reaction with `global_proc_limit` 1 answers once: the wand's base
            // Echo buff has no remover (Echo_Remove names only the 2-4 Stack buffs),
            // so its one echo ends it before its authored 5 s + 2.5 s per duration
            // pick runs out (design/effect-records.json, design/effect-reactions.json
            // Weapon_Ranged_Wand_Proc_Echo_Damage).
            if (!explicit_rules && reaction.global_proc_limit == 1 && !landing.empty()) take_off(owner, standing, now);
        }
    }
    reacting_ = previous_reacting;
    if (!previous_reacting) drain_hit_events();
}

void EffectEngine::launch_to_friends(const std::string& owner_key, const aoc::abilities::EffectHit& launch,
                                     const std::string& targeting, uint64_t self, Clock::time_point now,
                                     uint64_t from_ability,
                                     const std::optional<aoc::world::CharacterSnapshot>& caster, const Chain& chain) {
    if (launch.projectiles.empty() || !projectile_hits_) return;
    auto friends = sink_.also_reached(self, owner_key, targeting, launch.targets);
    if (launch.targets & aoc::world::affected_target::kSelf) friends.insert(friends.begin(), self);
    if (!sink_.sort_friendly_targets(self, owner_key, targeting, friends, chain.use)) return;
    aoc::abilities::RecursionCaps caps;
    if (!launch.caps.max_targets.empty())
        if (const auto cap = number_of(launch.caps.max_targets, self, now, launch.name + " cap", chain.use))
            caps.max_targets = static_cast<int>(std::lround(*cap));
    aoc::abilities::HitTally tally;
    // The cost of each landing comes off the caster after them all: the landed
    // hit's own number reads the Resonance it is about to spend.
    std::vector<const aoc::abilities::EffectHit*> costs;
    aoc::abilities::land_capped(friends, caps, tally,
        [&](size_t i) {
            return world_.alive(friends[i]) && passes(launch.requirement, friends[i], now, launch.name, chain.use);
        },
        [&](size_t i) -> std::optional<std::function<void()>> {
            const uint64_t other = friends[i];
            return [&, other] {
                for (const auto& [cost, link] : self_recursions(launch)) costs.push_back(cost);
                for (const auto projectile : launch.projectiles) {
                    const auto* landed = projectile_hits_->projectile_hits(projectile);
                    if (!landed) continue;
                    for (const auto landed_id : *landed) {
                        const auto* next = records_.hit_by_id(landed_id);
                        if (!next || !world_.alive(other)) continue;
                        if (other == self && !(next->targets & aoc::world::affected_target::kSelf)) continue;
                        auto landing = chain_for_landing(chain);
                        if (chain.confirmation_source) {
                            auto source = *chain.confirmation_source;
                            source.type = aoc::abilities::AbilityHitCatalog::kProjectileType;
                            source.record = projectile;
                            landing.confirmation_source = source;
                            landing.gain_source = projectile;
                            landing.gain_source_type = source.type;
                        }
                        bool next_landed = false;
                        auto dealt = apply_hit(owner_key, next->name, other, now, from_ability, landing, &next_landed);
                        if (next_landed) {
                            auto health = deal_health(next->name, other, now, caster, chain.use, owner_key,
                                                      from_ability, chain.event, nullptr,
                                                      landing.confirmation_source ? &*landing.confirmation_source : nullptr);
                            dealt.insert(dealt.end(), health.begin(), health.end());
                            for (const auto& [cost, link] : self_recursions(*next)) costs.push_back(cost);
                        }
                        if (!dealt.empty()) sink_.effect_dealt(owner_key, other, dealt, from_ability);
                    }
                }
            };
        });
    for (const auto* cost : costs) {
        auto landing = chain_for_landing(chain);
        apply_hit(owner_key, cost->name, self, now, from_ability, landing);
    }
}

void EffectEngine::bounce_from(const std::string& owner_key, const aoc::abilities::EffectHit& hit, uint64_t from,
                               Clock::time_point now, uint64_t from_ability,
                               const std::optional<aoc::world::CharacterSnapshot>& caster, const Chain& chain,
                               std::map<uint64_t, aoc::abilities::HitTally>& tallies, int hops) {
    // No further than any chain may nest; the records' own `max_global`
    // ends a bounce first (Mage_EnchantWeapon_Lightning_Bounce: 4 landings,
    // three hops).
    if (hops >= Chain::kMaxDepth) return;
    for (const auto& link : hit.recursive) {
        const auto* next = records_.hit_by_id(link.hit_id);
        if (!next) continue;
        const auto candidates = sink_.creatures_around(from, link.targeting, link.targeting_id, owner_key);
        if (candidates.empty()) continue;
        // The record's own caps, each an expression, read as
        // `GameServer::walk_recursion` reads them: with the caster's use, so
        // a cap that asks a purchase sees it (#1048).
        const auto cap = [&](const std::string& expression) -> std::optional<int> {
            if (expression.empty()) return std::nullopt;
            const auto value = number_of(expression, from, now, next->name + " cap", chain.use);
            return value ? std::optional<int>(static_cast<int>(std::lround(*value))) : std::nullopt;
        };
        aoc::abilities::RecursionCaps caps;
        caps.max_targets = cap(next->caps.max_targets);
        caps.max_per_target = cap(next->caps.max_per_target).value_or(1);
        caps.max_global = cap(next->caps.max_global);
        const auto already_struck_in_bounce = [&](uint64_t candidate) {
            for (const auto& [_, counted] : tallies) {
                const auto hit_it = counted.per_actor.find(candidate);
                if (hit_it != counted.per_actor.end() && hit_it->second > 0) return true;
            }
            return false;
        };
        const bool launches_projectile = !next->projectiles.empty() && projectile_hits_ != nullptr;
        aoc::abilities::land_capped(
            candidates, caps, tallies[next->id],
            [&](size_t i) {
                if (launches_projectile && already_struck_in_bounce(candidates[i])) return false;
                return world_.alive(candidates[i])
                    && passes(next->requirement, candidates[i], now, next->name, chain.use);
            },
            [&](size_t i) -> std::optional<std::function<void()>> {
                const uint64_t other = candidates[i];
                return [&, other] {
                    auto landing = chain_for_landing(chain);
                    landing.requirement_passed = true;
                    bool landed = false;
                    auto dealt = apply_hit(owner_key, next->name, other, now, from_ability, landing, &landed);
                    if (landed && world_.alive(other)) {
                        auto health = deal_health(next->name, other, now, caster, landing.use, owner_key,
                                                  from_ability, chain.event);
                        dealt.insert(dealt.end(), health.begin(), health.end());
                    }
                    spdlog::info("[Combat] {} bounces from actor {:#x} to actor {:#x}", next->name, from, other);
                    if (!dealt.empty()) sink_.effect_dealt(owner_key, other, dealt, from_ability);
                    if (landed) {
                        if (launches_projectile) {
                            for (const auto projectile : next->projectiles) {
                                const auto* proj_hits = projectile_hits_->projectile_hits(projectile);
                                if (!proj_hits) continue;
                                for (const auto proj_hit_id : *proj_hits) {
                                    const auto* proj_hit = records_.hit_by_id(proj_hit_id);
                                    if (!proj_hit || !world_.alive(other)) continue;
                                    auto proj_landing = chain_for_landing(chain);
                                    bool proj_landed = false;
                                    auto proj_dealt = apply_hit(owner_key, proj_hit->name, other, now, from_ability,
                                                                proj_landing, &proj_landed);
                                    if (proj_landed && world_.alive(other)) {
                                        auto proj_health = deal_health(proj_hit->name, other, now, caster,
                                                                       proj_landing.use, owner_key, from_ability,
                                                                       chain.event);
                                        proj_dealt.insert(proj_dealt.end(), proj_health.begin(), proj_health.end());
                                    }
                                    if (!proj_dealt.empty())
                                        sink_.effect_dealt(owner_key, other, proj_dealt, from_ability);
                                    if (proj_landed) {
                                        ++tallies[proj_hit->id].per_actor[other];
                                        ++tallies[proj_hit->id].total;
                                        bounce_from(owner_key, *proj_hit, other, now, from_ability, caster, chain,
                                                    tallies, hops + 1);
                                    }
                                }
                            }
                        }
                        bounce_from(owner_key, *next, other, now, from_ability, caster, chain, tallies, hops + 1);
                    }
                };
            });
    }
}

}  // namespace aoc::net
