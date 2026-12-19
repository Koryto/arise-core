#pragma once
// The client's ability records as a lookup (docs/abilities.md).
//
// `design generator export` writes every ability record of the
// design data to `ability-definitions.json`: the record GUID that
// `UAoCAbilityComponent::KnownAbilities` carries, the record name, the class
// the name is prefixed with and whether it is a passive. The server uses it
// to decide which abilities a character knows.
#include <cstdio>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>
#include <nlohmann/json.hpp>

#include "world/name_match.h"

namespace aoc::abilities {

/// General_Unstuck (design/ability-definitions.json): Brings the character
/// to dead and initiates the normal death and respawn flow.
inline constexpr uint64_t kGeneralUnstuckAbility = 0x5429e733b9b90000ULL;

/// One stat an ability charges: the stat by id and name, and how much as an
/// expression evaluated for the paying character.
struct AbilityStatCost {
    uint64_t stat_id = 0;
    std::string name;    // e.g. "Mana", "Cleric_DivinePower"
    std::string value;   // e.g. "10 * EvalFormula($#...:ManaCostMult$)"
};
/// One effect an ability charges (`FAbilityEffectCost`, client type layout
/// SDK/client type layout): stacks of a standing effect,
/// the effect by the record id its `EffectFilter` compares `GetEffect()` to,
/// and how many as an expression. `Rogue_ShadowCascade` takes 1
/// `Rogue_Advantage`, eight Ranger shots 1 `Ranger_LightningReload`,
/// `Bard_Misc_Fortissimo` 5 `Bard_Resonance` (13 records in all).
struct AbilityEffectCost {
    uint64_t effect_id = 0;   // 0 when the filter is not `GetEffect() == $#type:id$`
    std::string filter;
    std::string num;
};

/// The record id an effect cost's filter names: the `id` of
/// `GetEffect() == $#type:id$`, the only shape the 13 filters take. Zero
/// for anything else.
inline uint64_t effect_cost_id(const std::string& filter) {
    const auto at = filter.find("$#");
    if (filter.find("GetEffect()") == std::string::npos || at == std::string::npos) return 0;
    const auto colon = filter.find(':', at);
    const auto close = colon == std::string::npos ? colon : filter.find('$', colon);
    if (close == std::string::npos) return 0;
    try { return std::stoull(filter.substr(colon + 1, close - colon - 1)); }
    catch (const std::exception&) { return 0; }
}

/// One cost entry of an ability record (`FAbilityCost`): when it applies,
/// the stats and effects it charges, the charge it takes, and whether paying
/// it starts the cooldown.
struct AbilityCost {
    std::string enabled;               // empty applies always
    std::vector<AbilityStatCost> stats;
    std::string charge;                // "1" for most, "0" for a dodge
    bool triggers_cooldown = true;
    std::vector<AbilityEffectCost> effects;
};

struct AbilityDefinition {
    uint64_t id = 0;
    uint64_t type_id = 0;   // the design record type, the same for every entry
    std::string name;       // the record name, e.g. "Bard_Song_Anthem"
    std::string class_name; // the part before the first underscore
    bool passive = false;
    // `bHoldAnimation`: the ability runs while its key is down rather than
    // being used once. The block is one; no weapon combo is.
    bool held = false;
    // `MaxHoldTime`: the longest the key may be held, in seconds. Barrage's
    // is 2.0; zero for an ability whose hold has no limit of its own.
    double max_hold_seconds = 0;
    // `bMayCancelHoldAtAnyTime`: false for held abilities that cannot branch
    // before their hold section starts (e.g. Cleric_Deliverance MayCast).
    bool may_cancel_hold = true;
    // OnCancelHoldBranchKey, used when the native maximum hold elapses or a
    // Smart hold channel is released early (Tank_Charge key 1, Mage_Blizzard key 1).
    int32_t cancel_hold_branch_key = 0;
    // EHeldAbilityPressBehavior (`HeldAbilityBehavior` when `bOverrideHeldBehavior` is true):
    // "naive", "smart", or "toggle" (client type layout). Empty when unset.
    std::string held_behavior;
    // FAoCAbilityRecordBase::DynamicCastDuration (client type layout):
    // expression overriding montage CastEnd for ReplicatedProgressInfo.CastDuration
    // (e.g., Mage_MagmaField: 1.0s with Pyromania, 2.0s without).
    std::string dynamic_cast_duration;
    // `ESpeedTypes SpeedMultiplierSource`, read off the record: which speed
    // stat stretches this ability's montage. "none" for 1115 of the 2130 --
    // those run at the length the animator authored, whatever the sheet
    // says. The rest name "attack" (PhysicalSpeed), "cast" (MagicalSpeed),
    // "max" (the larger of the two) or "move" (MoveSpeedMult).
    std::string speed_source = "none";
    // How long the ability is unavailable afterwards, written in the design
    // data's own language: 844 of the 893 that have one are a plain number
    // and the rest ask something about the character, so it is carried as
    // written and evaluated per use. Empty means the record has no cooldown
    // at all, which is not the same as a cooldown of zero.
    std::string cooldown;
    std::string cooldown_charges;
    std::string shared_cooldown_tag;
    bool disable_during_cooldown = false;
    // A house rule, not the record's: one use spends every charge standing
    // and looses one shot per charge. Set at load, for `Ranger_Salvo` only
    // (asked for in play, 2026-09-27: "all salvo charges should fire all 6
    // at the same time ... as they recharge I should be able to fire however
    // many charges are available"). The record itself fires one homing
    // arrow a use and spends one of six charges; this is the server's own.
    bool spends_every_charge = false;
    // What a use costs (docs/abilities.md, "What a use costs"): 844 of the
    // 2130 records carry one or more entries, 253 of them charging Mana.
    // Empty means the record names no cost, which is a free ability.
    std::vector<AbilityCost> costs;
    // `AbilityTags`: what `AbilityHasTag(GetConsumedAbility(), "...")` asks
    // in a reaction's trigger -- `ArchetypeMechanic.DivinePower` decides
    // whether a Cleric's use generates Divine Power.
    std::vector<std::string> tags;

    /// Whether pressing this again turns it off.
    ///
    /// `ability.Toggle`, on 16 records: `Tank_IronAura`, `Tank_Protect`,
    /// the three Fighter forms, seven Ranger skills, `Cleric_BlessWeapon`
    /// and `Mage_Elemental_Empowerment`. The design data spells the whole
    /// mechanism out in hits -- `Tank_IronAura_Mitigation` applies the
    /// effect only when `GetEffectCount(GetTarget(), <aura group>) == 0`,
    /// and `Tank_IronAura_Remove` takes it off again -- so a server that
    /// ran hit requirements and hit removals would need no tag at all.
    /// This one does not yet, and the tag is what the same behaviour costs
    /// in the meantime.
    bool toggle() const {
        return std::find(tags.begin(), tags.end(), "ability.Toggle") != tags.end();
    }
    // Whether this toggle's stat-less Self effect is held by EffectEngine
    // rather than Character::effects_ (design/ability-definitions.json).
    bool engine_held_toggle = false;
    // `FAoCAbilityRecordBase::ActivationRequirements`: an expression that
    // must hold for a use to begin, on 205 of the 2130 records --
    // `GetEffectCountByTag(GetInstigator(), "pet.summon") > 0` is a
    // Summoner's. Empty asks for nothing.
    std::string activation_requirement;
    // CanBreakEffects and EffectsToBreak: a use may remove matching crowd
    // control when its own expression passes (Unyielding Wings).
    std::string can_break_effects;
    std::vector<std::string> effects_to_break;
    // `EAbilityWeaponRequirement` (client type layout): what
    // has to be equipped -- the slot, not the drawn set (docs/abilities.md).
    // 58 records ask for a melee weapon and 15 for a ranged one. The 7
    // "fishing" and 1 "fishing_rod_and_lure" are RequiresFishing and
    // RequiresFishingRodAndLure (docs/open-defects.md); the rest ask for
    // nothing and leave this empty.
    std::string weapon_requirement;
    // Primary montage slot group (`design/ability-montage-groups.json`,
    // `UAnimMontage::GetGroupName` protocol-ref): first non-empty entry in the
    // record's `groups` array ("DefaultGroup", "EmoteGroup", "SongGroup", ...).
    // Empty when the file was not adopted or the ability plays no montage.
    std::string montage_group;

    // ---- Cancelling a use (design/ability-cancels.json; docs/abilities.md,
    // "Cancelling a cast"). Set by `AbilityCatalog::adopt_cancels`; a record
    // that file does not list keeps these defaults: it cancels nothing, may
    // be cancelled, and is consumed at the trigger.
    //
    // `bForceAnimCancel` (+0x9b4): a use of this ability cancels whatever
    // other ability is running (`CanCancel`, protocol-ref). `General_Dodge`,
    // `Mage_Blink`, `Ranger_Disengage`, `Rogue_Shadowstep` and 17 more of
    // the players' records; 98 records in all.
    bool force_anim_cancel = false;
    // `bNeverCancelAbility`: nothing cancels a running use of this one.
    // Two records, neither a player's.
    bool never_cancel = false;
    // `bMayEscCancel`: the player may end it early with Esc
    // (`ServerEndAbility`). Off for the five Bard Musics, Rest, Sprint and
    // `Tank_Vengeance`.
    bool may_esc_cancel = true;
    // `bMayNotBeUsedSimultaneously` (+0x449): while a use of this one runs,
    // or while anything runs when this one is pressed, `CanUseAbility`
    // answers `CastInProgress` before it asks `CanCancel` at all
    // (protocol-ref-protocol-ref), so nothing is cancelled. Three records in
    // CL439850, all a caravan's: `Caravan_ConvertToRaft`,
    // `Caravan_ConvertToGround`, `Caravan_Unstuck`.
    bool may_not_be_simultaneous = false;
    // `bQuickCancelFromAllAbilities` and `QuickCancelFromAbilitiesIds`, by
    // record name. Read, not acted on yet.
    bool quick_cancel_all = false;
    std::vector<std::string> quick_cancel_from;
    // Where each step's montage carries
    // `AoCAnimNotify_DeferredAbilityConsumption`, in montage seconds -- the
    // moment a cast pays its cost, spends its charge and starts its cooldown
    // (`HandleDeferredAbilityConsumptionNotify`, protocol-ref). One entry per
    // step of design/ability-gates.json, negative where that step has none;
    // empty when no step has one, which means consumed at the trigger.
    std::vector<float> consume_at;
    // Where each step's montage holds an `AoCAnimNotifyState_AnimCancel`
    // window, in montage seconds: while it is open any press leaves the use
    // (`CanCancel`, protocol-ref: the running instance's `AnimCancels`, a
    // record with `bCancelIntoAll`). Written only for the records the server
    // acts on (design generator, `ANIM_CANCEL_RECORDS`); one entry
    // per step, a negative `from` where a step has none.
    struct AnimCancelWindow {
        float from = -1.0f;
        float until = -1.0f;
        // True: an open window ends the running use (CanCancel yes marks
        // the instance cancelled, protocol-ref). False: the dance walk-out,
        // which leaves the field running. WeaponComboCancel sets this.
        bool ends = false;
        // IgnoreCancelIntoSelf / IgnoreCancelTags on that record.
        bool ignore_self = false;
        std::vector<std::string> ignore_tags;
        // SpecificAbilityCancelsIds on records with bCancelIntoAll == false (#1529):
        // when non-empty, only incoming abilities named here are admitted.
        std::vector<std::string> specific_abilities;
    };
    std::vector<AnimCancelWindow> anim_cancel;

    /// Step `index`'s consumption point, chosen the way
    /// `AbilityTiming::for_step` chooses its step (an index past the end is
    /// the first). Nothing when the step is consumed at the trigger.
    std::optional<float> consumes_at(int index) const {
        if (consume_at.empty()) return std::nullopt;
        const auto at = index <= 0 || static_cast<size_t>(index) >= consume_at.size()
            ? size_t{0} : static_cast<size_t>(index);
        if (consume_at[at] < 0) return std::nullopt;
        return consume_at[at];
    }
    /// Step `index`'s AnimCancel window, read as `consumes_at` reads its step.
    std::optional<AnimCancelWindow> anim_cancel_at(int index) const {
        if (anim_cancel.empty()) return std::nullopt;
        const auto at = index <= 0 || static_cast<size_t>(index) >= anim_cancel.size()
            ? size_t{0} : static_cast<size_t>(index);
        if (anim_cancel[at].from < 0) return std::nullopt;
        return anim_cancel[at];
    }
};

/// The stat ids every cost entry of an ability names, in order, each once:
/// what the use can charge. `!cast --prep` tops up only the pools among these
/// (`world::pool_of`) -- it used to fill Health for any ability, so a heal
/// test's `!hurt` was undone before the song ("pools filled (704->1119)",
/// Bard round 14, 01:06:11) and Serenade AOE healed nothing.
inline std::vector<uint64_t> charged_stats(const AbilityDefinition& definition) {
    std::vector<uint64_t> out;
    for (const auto& cost : definition.costs)
        for (const auto& stat : cost.stats)
            if (stat.stat_id && std::find(out.begin(), out.end(), stat.stat_id) == out.end())
                out.push_back(stat.stat_id);
    return out;
}

class AbilityCatalog {
public:
    // Reads the definitions file; a missing file leaves the catalog empty,
    // which simply means no character is given abilities.
    static AbilityCatalog load(const std::filesystem::path& path,
                               const std::filesystem::path& design_corrections = {}) {
        AbilityCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        std::vector<std::string> spend_all_charges;
        const auto corrections_path = design_corrections.empty()
            ? (path.parent_path().parent_path() / "config" / "design-corrections.json")
            : design_corrections;
        if (std::ifstream corr_in(corrections_path); corr_in) {
            const auto corr = nlohmann::json::parse(corr_in, nullptr, false);
            if (corr.is_object())
                for (const auto& name : corr.value("spend_all_charges_abilities", nlohmann::json::array()))
                    if (name.is_string()) spend_all_charges.push_back(name.get<std::string>());
        }
        for (const auto& entry : document.value("abilities", nlohmann::json::array())) {
            AbilityDefinition definition;
            const auto id = entry.value("ability_id", std::string{});
            if (id.empty()) continue;
            definition.id = std::stoull(id, nullptr, 0);
            definition.name = entry.value("name", std::string{});
            definition.class_name = entry.value("class_name", std::string{});
            definition.passive = entry.value("passive", false);
            definition.held = entry.value("held", false);
            definition.max_hold_seconds = entry.value("max_hold_seconds", 0.0);
            definition.may_cancel_hold = entry.value("may_cancel_hold", true);
            definition.cancel_hold_branch_key = entry.value("cancel_hold_branch_key", 0);
            definition.held_behavior = entry.value("held_behavior", std::string{});
            definition.dynamic_cast_duration = entry.value("dynamic_cast_duration", std::string{});
            definition.speed_source = entry.value("speed_source", std::string{"none"});
            definition.activation_requirement = entry.value("activation_requirement", std::string{});
            definition.can_break_effects = entry.value("can_break_effects", std::string{});
            for (const auto& tag : entry.value("effects_to_break", nlohmann::json::array()))
                definition.effects_to_break.push_back(tag.get<std::string>());
            definition.weapon_requirement = entry.value("weapon_requirement", std::string{});
            definition.cooldown = entry.value("cooldown", std::string{});
            definition.cooldown_charges = entry.value("cooldown_charges", std::string{});
            definition.shared_cooldown_tag = entry.value("shared_cooldown_tag", std::string{});
            definition.disable_during_cooldown = entry.value("disable_during_cooldown", false);
            definition.engine_held_toggle = entry.value("engine_held_toggle", false);
            for (const auto& tag : entry.value("tags", nlohmann::json::array()))
                definition.tags.push_back(tag.get<std::string>());
            for (const auto& cost : entry.value("costs", nlohmann::json::array())) {
                AbilityCost read;
                read.enabled = cost.value("enabled", std::string{});
                read.charge = cost.value("charge", std::string{});
                read.triggers_cooldown = cost.value("triggers_cooldown", true);
                for (const auto& stat : cost.value("stats", nlohmann::json::array())) {
                    const auto stat_id = stat.value("stat_id", std::string{});
                    if (stat_id.empty()) continue;
                    read.stats.push_back({std::stoull(stat_id, nullptr, 0), stat.value("name", std::string{}),
                                          stat.value("value", std::string{})});
                }
                for (const auto& effect : cost.value("effects", nlohmann::json::array())) {
                    const auto filter = effect.value("filter", std::string{});
                    read.effects.push_back({effect_cost_id(filter), filter, effect.value("num", std::string{})});
                }
                definition.costs.push_back(std::move(read));
            }
            const auto type = entry.value("type_id", std::string{});
            if (!type.empty()) definition.type_id = std::stoull(type, nullptr, 0);
            if (std::find(spend_all_charges.begin(), spend_all_charges.end(), definition.name) != spend_all_charges.end())
                definition.spends_every_charge = true;
            catalog.definitions_.push_back(std::move(definition));
        }
        std::sort(catalog.definitions_.begin(), catalog.definitions_.end(),
                  [](const auto& left, const auto& right) { return left.name < right.name; });
        catalog.by_id_.reserve(catalog.definitions_.size());
        catalog.by_name_.reserve(catalog.definitions_.size());
        for (size_t i = 0; i < catalog.definitions_.size(); ++i) {
            if (catalog.definitions_[i].id) catalog.by_id_.try_emplace(catalog.definitions_[i].id, i);
            catalog.by_name_.try_emplace(catalog.definitions_[i].name, i);
        }
        return catalog;
    }

    bool empty() const { return definitions_.empty(); }
    size_t size() const { return definitions_.size(); }
    const std::vector<AbilityDefinition>& definitions() const { return definitions_; }

    const AbilityDefinition* find(uint64_t id) const {
        const auto it = by_id_.find(id);
        return it == by_id_.end() ? nullptr : &definitions_[it->second];
    }
    /// Every record that shares `id`'s cooldown, `id` among them, in catalog
    /// order: the records with the same `shared_cooldown_tag` (retail's
    /// `SharesCooldown`, client protocol-ref: the same record, or a non-null
    /// tag equal to the other's). Empty for an unknown id or a record with no
    /// tag, which shares with nothing but itself.
    std::vector<uint64_t> sharing_cooldown(uint64_t id) const {
        std::vector<uint64_t> out;
        const auto* self = find(id);
        if (!self || self->shared_cooldown_tag.empty()) return out;
        for (const auto& definition : definitions_)
            if (definition.shared_cooldown_tag == self->shared_cooldown_tag) out.push_back(definition.id);
        return out;
    }
    const AbilityDefinition* find_by_name(std::string_view name) const {
        const auto it = by_name_.find(std::string(name));
        return it == by_name_.end() ? nullptr : &definitions_[it->second];
    }
    /// A record by the name an expression gives it, `GetAbilityRecordByName
    /// ("...")`: an FName, which UE compares ignoring case. The exact name
    /// first, then one that differs from it only in case -- the design data
    /// writes `Fighter_OverPower`, `Fighter_LeapStrike`, `Fighter_Knockout`
    /// and `Ranger_Scattershot` for `Fighter_Overpower`, `Fighter_Leapstrike`,
    /// `Fighter_KnockOut` and `Ranger_ScatterShot` (the modify-cooldown
    /// records, design/effect-records.json), and no two names in the catalog
    /// differ only in case, so the second match is never a guess.
    const AbilityDefinition* find_by_fname(std::string_view name) const {
        if (const auto* exact = find_by_name(name)) return exact;
        const auto folded = [](char c) { return std::tolower(static_cast<unsigned char>(c)); };
        const auto it = std::find_if(definitions_.begin(), definitions_.end(), [&](const auto& definition) {
            return std::equal(definition.name.begin(), definition.name.end(), name.begin(), name.end(),
                              [&](char left, char right) { return folded(left) == folded(right); });
        });
        return it == definitions_.end() ? nullptr : &*it;
    }
    /// The records a name typed by a person may mean, likeliest first; empty
    /// when none does.
    ///
    /// For a person typing rather than for code: "Meteor" is `Mage_Meteor`
    /// and the three ranks of `Mage-A1_MeteorStorm`. An exact name wins
    /// outright and comes back alone, unless more than one record carries
    /// it: seven names are shared, `Emote_LuckyDance` by two records and
    /// `NPC_Macaw_Melee_ABL` by three, and those all come back.
    /// Otherwise it is every record whose name contains the fragment,
    /// ignoring case and with underscores read as spaces (world/name_match.h's
    /// fold_name, as every GM command reads a name), the shortest name first:
    /// a fragment is a larger part of
    /// a shorter name, and a longer one is mostly the same ability with more
    /// around it (`_r2`, `_AOE`, `Mage-A1_`). Equal lengths keep name order,
    /// so the same fragment always numbers the same way. More than one is
    /// the caller's to offer, never resolved here to whichever came first.
    /// An ability's name for the log, or its id in hex when the catalog
    /// lacks it.
    std::string label(uint64_t ability_id) const {
        if (const auto* definition = find(ability_id)) return definition->name;
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%#llx", static_cast<unsigned long long>(ability_id));
        return buf;
    }

    std::vector<const AbilityDefinition*> matching(std::string_view fragment) const {
        std::vector<const AbilityDefinition*> exact, containing;
        const auto wanted = aoc::world::fold_name(fragment);
        if (wanted.empty()) return exact;
        for (const auto& definition : definitions_) {
            if (definition.name == fragment) exact.push_back(&definition);
            else if (aoc::world::fold_name(definition.name).find(wanted) != std::string::npos)
                containing.push_back(&definition);
        }
        if (!exact.empty()) return exact;
        std::stable_sort(containing.begin(), containing.end(),
                         [](const auto* left, const auto* right) { return left->name.size() < right->name.size(); });
        return containing;
    }

    // Every record of one class, in name order. `actives_only` leaves out the
    // passives, which the hotbar cannot hold.
    std::vector<uint64_t> of_class(std::string_view class_name, bool actives_only = true) const {
        std::vector<uint64_t> out;
        for (const auto& definition : definitions_) {
            if (definition.class_name != class_name) continue;
            if (actives_only && definition.passive) continue;
            out.push_back(definition.id);
        }
        return out;
    }

    /// A second file, read the way `TargetingCatalog::adopt_volumes` and
    /// `CastSectionCatalog::add_montage_paths` take theirs: which General
    /// actives retail's own grant table names, plus the handful it grants
    /// without naming (`design generator`,
    /// docs/abilities.md "Why every jump said 'Can't use right now'"). A
    /// missing file, or one that resolves nothing, leaves `grants_read()`
    /// false -- the caller's signal to keep sending every General active,
    /// as before this file existed.
    size_t adopt_grants(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return 0;
        nlohmann::json document;
        input >> document;
        std::vector<uint64_t> found;
        for (const auto* field : {"grants", "always_granted"})
            for (const auto& row : document.value(field, nlohmann::json::array())) {
                const auto id = row.value("ability_id", std::string{});
                if (id.empty() || id == "0x0") continue;
                const auto ability_id = std::stoull(id, nullptr, 0);
                // Not just non-zero: a record of this catalog. A grants file
                // exported against a different ability-definitions.json names
                // ids that resolve to nothing here, and "resolves nothing"
                // has to mean that -- not "the file merely had entries" --
                // or a stale file turns filtering on without granting a
                // single General active (three-way review of this branch).
                if (!find(ability_id)) continue;
                found.push_back(ability_id);
            }
        if (found.empty()) return 0;
        std::sort(found.begin(), found.end());
        found.erase(std::unique(found.begin(), found.end()), found.end());
        granted_ = std::move(found);
        return granted_.size();
    }

    /// Whether `adopt_grants` read something -- the loadout's own signal to
    /// filter the General class by `granted()` rather than send it whole.
    /// Every path through `adopt_grants` that leaves `granted_` empty also
    /// returns before setting it, so this needs no flag of its own.
    bool grants_read() const { return !granted_.empty(); }
    /// Whether `ability_id` is one the grant table names, or one granted
    /// without being named (`ALWAYS_GRANTED` in the exporter). Meaningless
    /// -- always false -- until `grants_read()` is true.
    bool granted(uint64_t ability_id) const {
        return std::find(granted_.begin(), granted_.end(), ability_id) != granted_.end();
    }

    /// Who may cancel a running use, and when a use is consumed, read the
    /// way `adopt_grants` reads its own file (design generator,
    /// design/ability-cancels.json; docs/abilities.md "Cancelling a cast").
    /// A row is matched by its id and must name the record that id is here,
    /// so a file exported against a different ability-definitions.json
    /// adopts nothing it disagrees with. Returns how many rows were adopted;
    /// a missing file adopts none, and then nothing cancels anything and
    /// every use is consumed at its trigger -- the server as it was.
    size_t adopt_cancels(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return 0;
        nlohmann::json document;
        input >> document;
        size_t adopted = 0;
        for (const auto& row : document.value("abilities", nlohmann::json::array())) {
            const auto id = row.value("ability_id", std::string{});
            if (id.empty()) continue;
            auto* definition = mutable_find(std::stoull(id, nullptr, 0));
            if (!definition || definition->name != row.value("name", std::string{})) continue;
            definition->force_anim_cancel = row.value("force_anim_cancel", false);
            definition->never_cancel = row.value("never_cancel", false);
            definition->may_esc_cancel = row.value("may_esc_cancel", true);
            definition->may_not_be_simultaneous = row.value("may_not_be_simultaneous", false);
            definition->quick_cancel_all = row.value("quick_cancel_all", false);
            definition->quick_cancel_from.clear();
            for (const auto& name : row.value("quick_cancel_from", nlohmann::json::array()))
                if (name.is_string()) definition->quick_cancel_from.push_back(name.get<std::string>());
            definition->consume_at.clear();
            for (const auto& at : row.value("consume_at", nlohmann::json::array()))
                definition->consume_at.push_back(at.is_number() ? at.get<float>() : -1.0f);
            definition->anim_cancel.clear();
            const bool ends = row.value("anim_cancel_ends", false);
            const bool ignore_self = row.value("anim_cancel_ignore_self", false);
            std::vector<std::string> ignore_tags;
            for (const auto& tag : row.value("anim_cancel_ignore_tags", nlohmann::json::array()))
                if (tag.is_string()) ignore_tags.push_back(tag.get<std::string>());
            std::vector<std::string> specific;
            for (const auto& name : row.value("anim_cancel_into", nlohmann::json::array()))
                if (name.is_string()) specific.push_back(name.get<std::string>());
            for (const auto& window : row.value("anim_cancel", nlohmann::json::array())) {
                AbilityDefinition::AnimCancelWindow entry;
                if (window.is_array()) {
                    entry.from = window.at(0).get<float>();
                    entry.until = window.at(1).get<float>();
                    entry.ends = ends;
                    entry.ignore_self = ignore_self;
                    entry.ignore_tags = ignore_tags;
                    entry.specific_abilities = specific;
                }
                definition->anim_cancel.push_back(std::move(entry));
            }
            ++adopted;
        }
        cancels_read_ = adopted > 0;
        return adopted;
    }

    /// Weapon-combo AnimCancel windows. Not in ability-cancels.json:
    /// Bard_DanceCancel carries no ignore filters, whereas WeaponComboCancel
    /// requires IgnoreCancelIntoSelf and IgnoreCancelTags ability.weaponcombo
    /// so combo chains are not cut. These rows are the montage notifies
    /// (`AoCAnimNotifyState_AnimCancel`, WeaponComboCancel) with that record's
    /// rule stamped on.
    size_t adopt_weapon_combo_windows(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return 0;
        nlohmann::json document;
        input >> document;
        size_t adopted = 0;
        for (const auto& row : document.value("abilities", nlohmann::json::array())) {
            const auto name = row.value("name", std::string{});
            const auto it = by_name_.find(name);
            if (it == by_name_.end()) continue;
            auto& definition = definitions_[it->second];
            definition.anim_cancel.clear();
            for (const auto& step : row.value("windows", nlohmann::json::array())) {
                AbilityDefinition::AnimCancelWindow window;
                if (step.is_object() && step.contains("from")) {
                    window.from = step.at("from").get<float>();
                    window.until = step.at("until").get<float>();
                    window.ends = true;
                    window.ignore_self = document.value("ignore_self", true);
                    for (const auto& tag : document.value("ignore_tags", nlohmann::json::array()))
                        if (tag.is_string()) window.ignore_tags.push_back(tag.get<std::string>());
                }
                definition.anim_cancel.push_back(window);
            }
            ++adopted;
        }
        return adopted;
    }

    /// Whether `adopt_cancels` adopted anything.
    bool cancels_read() const { return cancels_read_; }

    /// Primary montage slot group per ability (`design/ability-montage-groups.json`,
    /// `design generator`), matching CL439850
    /// `UAnimMontage::GetGroupName` (protocol-ref): adopts the first non-empty
    /// entry of each row's `groups` array. Matches by `ability_id` and verifies
    /// the record name when present so a mismatched export cannot corrupt this
    /// catalog. Returns how many records adopted a non-empty group.
    size_t adopt_montage_groups(const std::filesystem::path& path);

    /// A record to patch in place: `adopt_cancels` here, and the operator's design overrides
    /// (features/live_rates/data/design_overrides.h), which run on the game thread under `client_mu_`, the lock every reader of this
    /// catalog holds.
    AbilityDefinition* mutable_find(uint64_t id) {
        const auto it = by_id_.find(id);
        return it == by_id_.end() ? nullptr : &definitions_[it->second];
    }

private:
    std::vector<AbilityDefinition> definitions_;
    std::unordered_map<uint64_t, size_t> by_id_;
    std::unordered_map<std::string, size_t> by_name_;
    std::vector<uint64_t> granted_;
    bool cancels_read_ = false;
};
}
