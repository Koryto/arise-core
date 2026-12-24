// ============================================================================
//  features/combat/net/game_server_combat.cpp
//
//  GameServer's combat members, defined out of line: how a use becomes damage,
//  who it reaches, what it leaves behind and who is told about it. The declarations, data members and nested types
//  are in game_server_combat.inl, which game_server.h includes inside the
//  class body. A translation unit of its own (SERVER_SOURCES) since 2026-10-17.
// ============================================================================
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "abilities/ability_montage_tail_policy.h"
#include "abilities/basic_attack_wait.h"
#include "abilities/npc_hit_volume.h"
#include "world/npc_teleport.h"
#include "abilities/pet_landings.h"
#include "abilities/summoner_bond.h"
#include "features/combat/data/direct_hit_caps.h"
#include "features/combat/data/charge_displacement.h"
#include "features/combat/data/mount_cc_policy.h"
#include "features/combat/data/push_displacement.h"
#include "features/combat/data/untimed_landing.h"
#include "features/combat/data/gather_cone_height.h"
#include "features/combat/data/held_volley_regather.h"
#include "features/combat/data/zone_tick_planner.h"
#include "features/combat/data/zone_expiry_gate.h"

#include "features/combat/data/cast_move_cancel.h"
#include "features/combat/data/target_geometry.h"
#include "features/combat/data/hit_sight.h"
#include "features/combat/data/defiant_owner_rescue.h"
#include "features/combat/data/friendly_hit_target.h"
#include "features/combat/data/marker_toggle.h"
#include "features/combat/data/hostile_hit_target.h"
#include "features/combat/data/player_hit_defense.h"
#include "features/combat/data/item_hit_tags.h"
#include "features/combat/data/weapon_hit_group.h"
#include "features/live_rates/data/live_rates.h"
#include "features/combat/data/native_damage_school.h"
#include "features/combat/data/native_hit_event.h"
#include "features/combat/data/native_guard.h"
#include "features/combat/data/tank_wall_interception.h"
#include "features/combat/data/instigator_hit_mod_terms.h"
#include "features/combat/data/zone_actor_receipt.h"
#include "features/players/net/fall_number.h"
#include "features/combat/net/effect_instance.h"
#include "features/combat/net/friendly_heal_chain.h"
#include "features/combat/net/friendly_target_order.h"
#include "features/combat/net/zone_hit_budget.h"
#include "features/combat/net/hit_pricing.h"
#include "features/combat/wire/resurrection_codec.h"
#include "features/pvp/net/corruption_dampening.h"
#include "features/caravans/wire/caravan_open_codec.h"
#include "features/caravans/wire/caravan_ride_codec.h"
#include "abilities/cleric_targeting.h"
#include "abilities/area_recipients.h"
#include "abilities/repeated_landings.h"
#include "abilities/volume_sweep.h"
#include "net/connection/crowd_control_block.h"
#include "net/connection/held_loop.h"
#include "protocol/emit/end_ability_codec.h"
#include "world/fall_damage.h"
#include "world/lingering_zone_placement.h"

#include <limits>
#include <set>
#include <string_view>
#include <tuple>

std::optional<std::string> GameServer::EffectRelay::owner_key_for_character(const std::string& character_id) {
    return server.caster_of(character_id);
}

void GameServer::EffectRelay::effect_refused(const std::string& owner_key, uint64_t actor, uint64_t effect_id,
                                             aoc::net::IEffectSink::Refusal refusal) {
    if (!effect_id || aoc::world::npc_owner_actor(owner_key)) return;
    auto* cs = server.clients_.find(owner_key);
    if (!cs || cs->bot || cs->phase < ClientState::CONNECTED || !cs->world_bootstrap_complete) return;
    const uint64_t component = server.ability_component_guid(owner_key);
    if (!component) return;
    aoc::protocol::emit::FIntrepidNetworkGUID target_guid{};
    if (actor == server.character_actor(owner_key)) {
        const auto self = server.pawn_reference(owner_key);
        target_guid = {self.object_id, self.server_id, self.randomizer};
    } else if (const auto* npc = server.npc_combat().find(actor)) {
        if (server.npc_observed(*cs, actor))
            target_guid = {npc->actor_guid, npc->server_id, npc->randomizer};
    } else if (const auto char_id = server.character_effects_.character_of(actor)) {
        if (const auto* body = server.remote_players_.body_of(*char_id); body && body->is_valid()) {
            const auto view = cs->remote_player_views.find(body->ObjectId);
            if (view != cs->remote_player_views.end() && view->second.opened) target_guid = *body;
        }
    } else if (const auto pet_owner = server.pet_owner_of(actor)) {
        if (const auto* pet_cs = server.clients_.find(*pet_owner); pet_cs && pet_cs->active_pet)
            target_guid = pet_cs->active_pet->actor;
    }
    if (!target_guid.ObjectId) return;
    try {
        const auto block = refusal == aoc::net::IEffectSink::Refusal::Immune
            ? aoc::protocol::emit::EndAbilityCodec::client_on_effect_immune(component, effect_id, target_guid)
            : aoc::protocol::emit::EndAbilityCodec::client_on_effect_resisted(component, effect_id, target_guid);
        server.send_reliable_blocks(*cs, cs->addr, owner_key, GameServer::kPawnChannel, block);
    } catch (const std::exception& ex) {
        spdlog::warn("[Combat] Effect feedback for {} not built: {}", owner_key, ex.what());
    }
}

std::optional<std::vector<std::string>> GameServer::EffectRelay::item_gameplay_tags(
    const aoc::world::CharacterSnapshot& state) {
    return aoc::combat::current_item_gameplay_tags(state, server.weapon_attack_catalog());
}

void GameServer::flush_applying_hit_reactions(const std::string& client_key) {
    for (auto& group : applying_hit_groups_.take(client_key)) {
        if (group.event.native_hit && std::none_of(group.contacts.begin(), group.contacts.end(),
                [](const auto& contact) { return contact.native_hit != nullptr; })) {
            // Scalar NPC contacts retain their known owner as hit instigator; no receipt supplied a header.
            auto receipt = std::make_shared<aoc::combat::NativeHitEvent>(*group.event.native_hit);
            receipt->instigator_actor = character_actor(client_key);
            group.event.native_hit = std::move(receipt);
        }
        effects().grouped_owner_hits(client_key, character_actor(client_key), group.event, group.targets);
        effects().applying_hit_reactions(client_key, character_actor(client_key), group.event, group.targets,
            aoc::net::EffectEngine::HitReactionPhase::Applying);
    }
}

bool GameServer::hit_admitted(ClientState& cs, const std::string& key,
    const std::optional<aoc::world::CharacterSnapshot>& state, const ClientState::PendingHit& hit,
    uint64_t record) {
    if (hit.weapon_admitted) return true;
    const auto* ability = ability_catalog().find(hit.ability_id);
    if (!state || !ability || hit.depth > 0) return true;
    const auto* fired = effect_records().hit_by_id(record ? record : hit_record_of(hit));
    if (!fired || !fired->caps.any()) return true;
    auto use = effects().use_of(*state, hit.charge, hit.target == character_actor(key));
    bind_hit_history(cs, hit, use);
    use.owner_key = key;
    use.reviewed_item_hit = aoc::combat::reviewed_item_hit(ability);
    use.target_is_instigator = hit.target == character_actor(key);
    return aoc::abilities::count_direct_hit(fired->caps, hit.target, hit.shot,
        cs.hit_tallies[{hit.ability_id, hit.instance}][fired->id], [&](const std::string& expression) {
            return effects().number_of(expression, hit.target, aoc::world::EffectClock::now(),
                                       fired->name + " hit cap", &use);
        });
}

namespace {

// Incoming native hooks receive exactly the applied target row. Only a
// caller with real header/actors and measured results may promote it.
aoc::world::ReactionEvent measured_incoming_hit(aoc::world::ReactionEvent event,
    uint64_t instigator, uint64_t source, uint64_t target,
    std::optional<aoc::world::EffectTargetView> view) {
    if (!event.native_header || !instigator || !source || !target || !event.hit_flags) return event;
    auto raw = std::make_shared<aoc::combat::NativeHitEvent>();
    raw->instigator_actor = instigator;
    raw->source_actor = source;
    raw->targets.push_back({target, true, *event.hit_flags, event.stat_mods,
        event.effective_stat_mods, std::move(view)});
    event.native_hit = std::move(raw);
    event.native_source_actor = 0;
    event.num_targets = 1;
    return event;
}

/// A creature-shaped stand-in for a player, so a reach test, an area test and
/// a recursive landing can ask the same questions they ask of a creature.
/// The actor is the effect-world id `character_of` already knows.
aoc::world::NpcCombatant player_body(uint64_t actor, const std::string& id,
                                     double x, double y, double z) {
    aoc::world::NpcCombatant at{};
    at.actor_guid = actor;
    at.id = id;
    at.x = x;
    at.y = y;
    at.z = z;
    at.health = 1;
    at.max_health = 1;
    at.body_radius_cm = aoc::world::kDefaultNpcBodyRadiusCm;
    return at;
}

/// Whether a body is the one a caster aimed their use at (#1585): the player their attack intent names, or the pet or
/// mount whose actor they had selected when it began (`aimed_companion`, 0 for none). The one rule every volume that
/// gathers players prices a hit's `targeted` by -- `land_sweep`, `strike_volume`, `sweep_tick` -- so an aimed
/// Combatant is harmed without PVP leaf 49 and one standing beside them is not.
bool aimed_at(const std::optional<aoc::pvp::PvpAttackIntent>& intent, uint64_t aimed_companion,
              const std::string& caster, const std::optional<std::string>& body_character, uint64_t body_actor) {
    return (intent && body_character && intent->attacker == caster && intent->target == *body_character)
        || (aimed_companion != 0 && body_actor == aimed_companion);
}

/// The launches of a gathering volley that land on one gathered target:
/// those whose projectile deals damage of its own, each fired arrow once.
/// Scatter Shot's spawns 1-8 are effects and its GroundFX arrows 12-14 move
/// nothing. Its montage fires homing key 10 fresh and also fires the key 10
/// it spawned at 0.06 s (`AbilityTiming::launches`), and retail struck each
/// mob once per use in five captures of five: a launch of a projectile put
/// up earlier is dropped when another launch already lands its hit.
/// `Ranger_RainingDeath` fires homing key 3 fresh twice, at 0.652 s and
/// 0.928 s (design/ability-gates.json), and retail lands
/// `Ranger_RainingDeath_Hit` twice on its one target, 0.339 s apart
/// (docs/game/captures/index.json, "aoc archer skill rainingDeath"): two
/// fresh fires are two arrows (#1293).
std::vector<aoc::abilities::AbilityEvent> gathered_arrows(const aoc::abilities::DamageCatalog& damage,
                                                          uint64_t ability_id,
                                                          const std::vector<aoc::abilities::AbilityEvent>& launched) {
    std::vector<aoc::abilities::AbilityEvent> kept;
    std::set<uint64_t> landed_hits;
    for (const bool spawned_earlier : {false, true})
        for (const auto& launch : launched) {
            if (launch.existing != spawned_earlier) continue;
            const auto* thrown = damage.projectile_landing(ability_id, launch.projectile);
            if (!thrown || !thrown->damages()) continue;
            if (!landed_hits.insert(thrown->hit_id).second && spawned_earlier) continue;
            kept.push_back(launch);
        }
    std::sort(kept.begin(), kept.end(), [](const auto& a, const auto& b) { return a.at < b.at; });
    return kept;
}

}  // namespace

std::optional<aoc::net::ResurrectionPlayer> GameServer::ResurrectionRelay::player(const std::string& key) {
    const auto* cs = server.clients_.find(key);
    const auto state = cs ? server.character_states_.snapshot(key) : std::nullopt;
    if (!cs || cs->phase < ClientState::CONNECTED || !state) return std::nullopt;
    return aoc::net::ResurrectionPlayer{state->identity.id, state->dead, state->died_at,
        state->dead && cs->respawn.under_way(state->died_at, std::chrono::steady_clock::now())};
}

bool GameServer::ResurrectionRelay::prompt(const std::string& key, const std::array<uint32_t, 4>& caster_guid) {
    auto* cs = server.clients_.find(key);
    return cs && !cs->bot && server.send_controller_rpc(*cs, cs->addr, key,
        aoc::protocol::emit::ResurrectionCodec::kClientPrompt,
        aoc::protocol::emit::ResurrectionCodec::prompt(caster_guid)).has_value();
}

bool GameServer::ResurrectionRelay::revive(const std::string& key, const aoc::net::ResurrectionRatios& ratios,
                                         const std::string& source) {
    auto* cs = server.clients_.find(key);
    if (!cs || !server.revive_player(key, source)) return false;
    const auto state = server.character_states_.snapshot(key);
    if (!state) return false;
    server.character_states_.set_current(state->identity.id, aoc::world::Vital::Health,
                                         state->health.maximum * ratios.health);
    server.character_states_.set_current(state->identity.id, aoc::world::Vital::Mana,
                                         state->mana.maximum * ratios.mana);
    server.character_states_.set_current(state->identity.id, aoc::world::Vital::Stamina,
                                         state->stamina.maximum * ratios.stamina);
    server.settle_player_death(*cs, cs->addr, key);
    return true;
}

bool GameServer::inert_hit(uint64_t ability_id, int hit_key) {
    const auto& own = damage_catalog().own_hits(ability_id);
    const auto listed = std::find_if(own.begin(), own.end(),
        [&](const aoc::abilities::HitRow& row) { return row.key == hit_key; });
    if (listed == own.end()) return false;
    const auto* hit = effect_records().hit_by_id(listed->hit_id);
    return hit && hit->stat_mods.empty() && hit->effects.empty() && hit->recursive.empty();
}

GameServer::Lending GameServer::lending_for(uint64_t ability_id,
                    const std::vector<aoc::abilities::AbilityEvent>& impacts) {
    Lending out;
    // A coefficient of its own is a number or an expression. Playtest
    // asked only the number, but there `Rogue_Stab`'s unnamed first
    // term (1.25) stood in `base_`; the merged catalog keeps such a term
    // as formula text only (DamageCatalog, develop's reading), so a key
    // like Stab's would read as having none and lend its neighbours a
    // second helping of the ability's damage.
    out.at_all = !std::any_of(impacts.begin(), impacts.end(),
        [&](const aoc::abilities::AbilityEvent& one) {
            return one.key && (damage_catalog().base_for(ability_id, one.key, false) > 0
                               || !damage_catalog().formula_for(ability_id, one.key, false).empty());
        });
    out.but_inert = std::any_of(impacts.begin(), impacts.end(),
        [&](const aoc::abilities::AbilityEvent& one) {
            return !inert_hit(ability_id, one.key)
                && (damage_catalog().base_for(ability_id, one.key, out.at_all) > 0
                    || !damage_catalog().formula_for(ability_id, one.key, out.at_all).empty());
        });
    return out;
}

bool GameServer::spawns_field(uint64_t ability_id, int hit_key) {
    const auto& own = damage_catalog().own_hits(ability_id);
    const auto listed = std::find_if(own.begin(), own.end(),
        [&](const aoc::abilities::HitRow& row) { return row.key == hit_key; });
    if (listed == own.end() || listed->hit.empty()) return false;
    return !lingering_catalog().spawned_by(listed->hit).empty();
}

bool GameServer::may_lend(uint64_t ability_id, const Lending& lending, int hit_key) {
    if (spawns_field(ability_id, hit_key)) return false;
    return lending.at_all && !(lending.but_inert && inert_hit(ability_id, hit_key));
}

int32_t GameServer::ability_damage(const aoc::world::CharacterSnapshot& state, uint64_t ability_id,
                       const aoc::world::NpcCombatant* target, int hit_key,
                       int projectile, bool on_source, bool may_borrow) {
    ensure_stat_design();
    // A key that lands bare beside a different key's damaging window
    // deals none of its own: `Mage_Blizzard`'s key 2,
    // `Mage_Blizzard_Chilled_Hit`, only applies `Status_Chilled`, and its
    // key-1 window is `Shard_Damage`'s own fourteen ticks -- without this
    // it landed for that window's 0.5 four times over
    // (abilities/notify_hits.h, `key_lands_bare`, docs/open-defects.md).
    if (key_lands_bare(ability_id, hit_key)) return 0;
    // A key the animation names and the records lack borrows the
    // ability's first damaging hit, which is what Fireball's key 1 needs.
    // It is wrong for a hit an effect's reaction lands instead: pressing
    // Elemental Empowerment borrowed `Mage_EE_Ice_Damage`, the damage its
    // Ice form adds to the mage's *other* spells, and struck whatever was
    // selected for it -- a villager included (reported live 2026-09-20).
    if (const auto lent = damage_catalog().borrowed_key(ability_id, hit_key))
        if (const auto hit = damage_catalog().hit_record(ability_id, lent); hit && reactions().delivers(hit)) {
            const auto* definition = ability_catalog().find(ability_id);
            spdlog::debug("[Combat] {} names hit key {}, which it has no record of; its "
                          "key {} is a reaction's to land, not this use's",
                          definition ? definition->name : std::to_string(ability_id), hit_key, lent);
            return 0;
        }
    // A hit whose number depends on the moment -- the caster's
    // Advantage, the target's debuffs -- is read off its own magnitude
    // for this caster and this creature (`EffectEngine::damage_coefficient`).
    // By record name, not by hit key: a carried row asks for its own
    // record (`DamageMath::ability_damage`'s carried branch), which a key
    // cannot find for an ability with only projectile hits -- `Rogue_Throw`
    // has no entry in `DamageCatalog::record_names_` at all
    // (damage_catalog.h, `load`).
    // design/ability-hits.json:55263: Scatter's charged projectile is key 9.
    constexpr int kConcentratedScatterProjectile = 9;
    const auto* scatter = projectile == kConcentratedScatterProjectile ? ability_catalog().find(ability_id) : nullptr;
    const auto* scatter_landing = scatter && scatter->name == "Ranger_ScatterShot"
        ? damage_catalog().carried_landing(ability_id, hit_key, projectile) : nullptr;
    const auto scatter_magnitude = scatter_landing
        ? effect_records().magnitude_name(scatter_landing->damage_id) : std::string{};
    const auto moment = [&](const std::string& record) -> std::optional<double> {
        // Normal/charged Scatter damage rows share a native name. The
        // carried damage ID selects the charged alias and its own 2.5 term.
        const auto& name = scatter_magnitude.empty() ? record : scatter_magnitude;
        const auto* magnitude = target && !name.empty() ? effect_records().magnitude(name) : nullptr;
        if (!magnitude) return std::nullopt;
        aoc::net::EffectEngine::Placement placed;
        if (const auto key = caster_of(state.identity.id))
            if (const auto* cs = clients_.find(*key))
                placed.caster_at = cs->position_current;
        placed.target_at = std::array<double, 3>{target->x, target->y, target->z};
        placed.target_facing_deg = npc_facing(*target);
        return effects().damage_coefficient(*magnitude, target->actor_guid, state,
                                            std::chrono::steady_clock::now(), projectile != 0, placed);
    };
    // A weapon combo's number is its row's constant times what the
    // bought tree picks add (`WeaponCombo_SkillTreeCalculation`), and any
    // hit's times the DamageMult its caster's hit mods put on it
    // (`EffectEngine::hit_mod_damage_mult`: Executioner, Crushing Blows, ...).
    const auto tree = [&](const std::string& record, uint64_t hit_id) -> double {
        const auto* magnitude = target && !record.empty() ? effect_records().magnitude(record) : nullptr;
        if (!magnitude) return 1.0;
        const auto now = std::chrono::steady_clock::now();
        const auto* hit = effect_records().hit_by_id(hit_id);
        return effects().weapon_tree_multiplier(*magnitude, target->actor_guid, state, now, projectile != 0, hit_id)
            * (hit ? effects().hit_mod_damage_mult(*hit, target->actor_guid, effects().use_of(state, 1.0f, false),
                                                   now, ability_id) : 1.0);
    };
    // Item-tag weapon rows resolve source scaling separately from the
    // recipient's defence aspect; other rows retain their prior hit-tag rule.
    // The caster's hit mods' Penetration rows ride along with the hit's schools (Power Through, Weighted Followthrough).
    const auto school = [&](uint64_t hit_id) {
        auto schools = hit_schools(hit_id, state);
        if (const auto* hit = target ? effect_records().hit_by_id(hit_id) : nullptr)
            schools.penetration = effects().hit_mod_penetration(*hit, target->actor_guid,
                effects().use_of(state, 1.0f, false), std::chrono::steady_clock::now(), ability_id);
        return schools;
    };
    return damage_math().ability_damage(stat_design_.get(), state, ability_id, target,
                                        hit_key, projectile, on_source, moment, tree, school, may_borrow);
}

std::optional<aoc::abilities::ScaledInputs> GameServer::inputs_just_priced(int64_t damage) {
    return aoc::abilities::DamageMath::inputs_just_priced(damage);
}

int32_t GameServer::scaled_damage(const aoc::world::CharacterSnapshot& state, double base,
                      const aoc::world::NpcCombatant* target,
                      aoc::abilities::DamageMath::Schools schools) {
    ensure_stat_design();
    return damage_math().scaled_damage(stat_design_.get(), state, base, target, schools);
}

aoc::abilities::DamageMath::School GameServer::school_of_hit(uint64_t hit_id) {
    const auto* hit = effect_records().hit_by_id(hit_id);
    return hit ? aoc::abilities::DamageMath::school_from_tags(hit->tags) : aoc::abilities::DamageMath::School::Auto;
}

aoc::abilities::DamageMath::Schools GameServer::hit_schools(
    uint64_t hit_id, const aoc::world::CharacterSnapshot& state) {
    using Math = aoc::abilities::DamageMath;
    const auto* hit = effect_records().hit_by_id(hit_id);
    // Native damage pricing already resolves both outputs. Unknown
    // foreign item metadata keeps its old path; a known empty slot stays empty.
    if (hit && hit->critical && hit->critical->uses_item_tags) {
        const auto native = aoc::combat::item_damage_school(hit->tags,
            aoc::combat::current_item_gameplay_tags(state, weapon_attack_catalog()),
            Math::sheet_stat(state, aoc::world::kPhysicalPowerStat),
            Math::sheet_stat(state, aoc::world::kMagicalPowerStat));
        if (native) {
            const auto convert = [](aoc::abilities::NpcSchool school) {
                return school == aoc::abilities::NpcSchool::Magical ? Math::School::Magical : Math::School::Physical;
            };
            return {convert(native->school.power), convert(native->school.defence)};
        }
    }
    const auto defence = hit ? Math::school_from_tags(hit->tags) : Math::School::Auto;
    // `Bard_Mockery_Apply` names `Element.Physical.Bludgeon` (what the
    // target mitigates against) beside `ability.MagicalScalingOverride`
    // (what the caster's hit scales off): a magic attack landing as a
    // physical-type blow. `npc_hit_school` (npc_damage.cpp) already keeps
    // the two apart for a creature's own blows; this path folded them into
    // one `School::Physical` for every caller, so Quick Wit's damage hit
    // scaled off a Bard's Physical Power instead of Magical Power (#615).
    if (hit) {
        const bool physical_override = aoc::abilities::has_tag(hit->tags, "ability.PhysicalScalingOverride");
        const bool magical_override = aoc::abilities::has_tag(hit->tags, "ability.MagicalScalingOverride");
        if (physical_override != magical_override)
            return {physical_override ? Math::School::Physical : Math::School::Magical, defence};
        // `ability.SwapStatScaling` (the set procs, Status_Poisoned_Tick, Generic_Burn_Tick_Hit): the formulas'
        // `CalculateDamage` (protocol-ref, registered at protocol-ref) and its Critical/Penetration/Multiplier
        // siblings all read GetHitInProgressDamageTags (protocol-ref), whose HighestScaling takes the larger
        // power, Physical on a tie, while the struck mitigates on its Element tag's side -- `npc_hit_school`'s
        // rule for a creature's blow. `school_from_tags` folds both into `Auto`, the larger power on both sides.
        if (aoc::abilities::has_tag(hit->tags, "ability.SwapStatScaling")) {
            const auto school = aoc::abilities::npc_hit_school(hit->tags,
                Math::sheet_stat(state, aoc::world::kPhysicalPowerStat),
                Math::sheet_stat(state, aoc::world::kMagicalPowerStat));
            const auto convert = [](aoc::abilities::NpcSchool side) {
                return side == aoc::abilities::NpcSchool::Magical ? Math::School::Magical : Math::School::Physical;
            };
            if (school.tagged) return {convert(school.power), convert(school.defence)};
        }
    }
    return defence;
}

double GameServer::npc_level_factor(const aoc::world::CharacterSnapshot& state,
                        const aoc::world::NpcCombatant* target) {
    ensure_stat_design();
    return damage_math().npc_level_factor(stat_design_.get(), state, target);
}

double GameServer::target_mitigation(const aoc::world::NpcCombatant* target, bool magical) {
    ensure_stat_design();
    return damage_math().target_mitigation(stat_design_.get(), target, magical);
}

float GameServer::corruption_dampening_of(const std::string& attacker_char_id, const std::string& victim_char_id) {
    ensure_stat_design();
    return aoc::pvp::corruption_dampening(stat_design_.get(), pvp_flags_, attacker_char_id, victim_char_id);
}

bool GameServer::target_in_reach(ClientState& cs, uint64_t ability_id, const aoc::world::NpcCombatant& npc) {
    // Fail closed (docs/anticheat.md "Abilities"): a caster whose place is not known reaches nothing. It used to reach everything.
    const auto& guard = anticheat_tuning_.abilities;
    if (!cs.position_current) return !guard.enabled;
    const auto& from = *cs.position_current;
    const double distance = std::hypot(npc.x - from[0], npc.y - from[1]);
    // The height the horizontal rules below never looked at: a ranged ability's range is a distance, so its vertical part (beyond
    // abilities.vertical_slack_cm, for NPC heights that are only roughly right: npc_aggro.h) joins the horizontal one; a melee one is
    // bounded by its volumes' own vertical reach plus the same slack. Out of range is normal play, not a [Suspect].
    // Floors, not centres, as retail's `UCombatHelper::IsWithinReach` measures (protocol notes, npc_aggro.h
    // `within_reach_3d`): a creature's z is its capsule's centre, its standing height above its floor is half-height x scale + 2 (a
    // Cyclops totem tree: 600), a player's z is 98 above theirs. On flat ground two such bodies are far apart in z and no apart in floor.
    const auto* definition_here = ability_catalog().find(ability_id);
    double standing_height = aoc::world::standing_height_of(npc.monster_definition);
    if (mount_owner_of(npc.actor_guid)) {
        const auto capsule = mount_capsule(npc.actor_guid);
        if (!capsule) return false;
        standing_height = (*capsule)[1] + aoc::world::kGroundClearanceCm;
    }
    const double height = aoc::anticheat::floor_gap_cm(from[2], aoc::world::kPlayerStandingHeightCm, npc.z,
                                                       standing_height);
    // The ability's own range first: a ranged one carries 3000 cm and a
    // melee one carries nothing but the volume it sweeps. The targeting
    // record's distance is acquisition and is wider, so it is only the
    // fallback for an ability the export does not cover.
    //
    // A ranged ability is a distance and nothing more, and it is asked
    // that before its volumes are looked at: `Mage_LightningStrike`
    // carries 3000 cm of its own and a 500 cm sphere at location zero,
    // and that sphere is the area its bolt lights up around the target
    // (`Mage_LightningStrike_AOE`, `strike_volume`), not how far the
    // caster can reach. Read as the reach it refused every target past
    // five metres -- "in none of the volumes" -- and the strike never
    // happened.
    const auto& tuning = config_.combat;
    const auto* own = targeting_catalog().reach_of(ability_id);
    const bool directional_sweep = own && own->volumes > 0
        && targeting_catalog().aim_mode(ability_id) != "unit";
    if (own && !own->melee() && !directional_sweep) {
        const double limit = own->reach() * tuning.ranged_reach_scale;
        // Edge to edge, as retail measures a reach (`UCombatHelper::IsWithinReach`, protocol notes
        // the horizontal distance less both capsule radii, not below 0): the target's own body and the caster's
        // (`reach_radii_cm`). Measured centre to centre, a target at the range's edge by that rule stood 44 cm (two
        // default bodies) or more past this limit, and a cast at it was paid for and landed nothing (#1105).
        const double edge = std::max(0.0, distance - aoc::world::reach_radii_cm(npc.body_radius_cm * tuning.body_radius_scale));
        if ((guard.enabled ? aoc::anticheat::ranged_distance_cm(edge, height, guard.vertical_slack_cm) : edge) > limit) {
            spdlog::debug("[Combat] {} is {:.0f} cm away ({:.0f} edge to edge), past this ability's {:.0f}",
                          npc.id, distance, edge, limit);
            return false;
        }
        return true;
    }
    // The shapes read from the design database next: a record's own
    // volumes, every number confirmed by the expression beside it. Any of
    // them containing the target is enough -- a hurt box is a set of
    // shapes, not one shape.
    if (const auto* shapes = definition_here
            ? targeting_catalog().volumes_of(definition_here->name) : nullptr) {
        if (npc.actor_guid || clients_.find(npc.id)) {
            const auto actor = npc.actor_guid ? npc.actor_guid
                : clients_.find(npc.id) ? character_actor(npc.id) : uint64_t{0};
            return target_volume_contains(ability_id, {}, from, cs.facing_deg, actor).value_or(false);
        }
        if (guard.enabled) {
            double vertical = 0;
            for (const auto& shape : *shapes) vertical = std::max(vertical, aoc::abilities::volume_vertical_reach_cm(shape));
            // The player's own half height joins the volume's reach, as it does for a creature's blow (`in_volumes`): a target on a
            // ledge the player's body still reaches is landed, and a miss pulls nothing, because the creature is blamed only when
            // the blow lands.
            if (!aoc::anticheat::melee_height_ok(height, vertical + aoc::abilities::kPlayerHalfHeightCm, guard.vertical_slack_cm)) {
                spdlog::debug("[Combat] {} is {:.0f} cm above or below the caster, past {}'s volumes and the slack", npc.id,
                              height, definition_here->name);
                return false;
            }
        }
        const double body = npc.body_radius_cm * tuning.body_radius_scale;
        for (const auto& shape : *shapes) {
            if (shape.contains(npc.x - from[0], npc.y - from[1], cs.facing_deg,
                               body, tuning.melee_reach_scale, tuning.melee_requires_facing))
                return true;
        }
        spdlog::debug("[Combat] {} is {:.0f} cm away and in none of {}'s {} volumes"
                      " (facing {:.0f} deg)", npc.id, distance, definition_here->name,
                      shapes->size(), cs.facing_deg);
        return false;
    }
    if (own) {
        // A melee ability is a box standing in front of the character, so
        // it is asked whether the target is inside it rather than how far
        // away it is -- the two-handed spear's box is 300 long and 100
        // wide, and a radius would let it sweep sideways as far as it
        // thrusts.
        //
        // The target's own body, not one number for everything. A swing
        // reaches the surface of a capsule, and the capsule belongs to the
        // actor: `NPCCharacter` is 22 cm, but a roster entry may say a mob
        // is built wider. The setting scales what the actor brings rather
        // than replacing it, so tuning stays tuning.
        if (guard.enabled && !aoc::anticheat::melee_height_ok(
                                 height, aoc::abilities::volume_vertical_reach_cm(*own) + aoc::abilities::kPlayerHalfHeightCm,
                                 guard.vertical_slack_cm)) {
            spdlog::debug("[Combat] {} is {:.0f} cm above or below the caster, past this ability's hurt box and the slack", npc.id,
                          height);
            return false;
        }
        const double body = npc.body_radius_cm * tuning.body_radius_scale;
        if (!own->contains(npc.x - from[0], npc.y - from[1], cs.facing_deg,
                           body, tuning.melee_reach_scale,
                           tuning.melee_requires_facing)) {
            spdlog::debug("[Combat] {} is {:.0f} cm away and outside this ability's hurt box"
                          " (facing {:.0f} deg)", npc.id, distance, cs.facing_deg);
            return false;
        }
        return true;
    }
    const auto* definition = ability_catalog().find(ability_id);
    const auto* shape = definition ? targeting_catalog().find(definition->name) : nullptr;
    if (!shape || !shape->reaches()) return true;
    // The record's distance is a 3D reach, measured as a ranged ability's range
    // is (`ranged_distance_cm`): a target on a ledge or a slope lands when it is
    // within that reach, and is pulled because the blow that lands is blamed.
    // The flat distance alone used to land a target a storey above the swing.
    // With the ability guard off the floor gap is not looked at, here as in
    // every branch above (`aoc::abilities::targeting_record_reaches`). A helped
    // player's stand-in carries the player's own z (`selected_player`).
    return aoc::abilities::targeting_record_reaches(distance, aoc::anticheat::ranged_distance_cm(distance, height, guard.vertical_slack_cm),
                                                    shape->distance, shape->min_distance, guard.enabled);
}

bool GameServer::sweep_projectiles(ClientState& cs, const std::string& client_key,
                       const aoc::world::CharacterSnapshot& state, uint64_t ability_id,
                       int32_t animation_index) {
    const auto* definition = ability_catalog().find(ability_id);
    if (!definition) return false;
    const auto paths = projectile_paths().sweeping(definition->name, animation_index);
    if (paths.empty()) return false;
    const auto* record = timing_catalog().find(definition->name);
    const auto step = record ? record->for_step(animation_index) : aoc::abilities::AbilityTiming{};
    const auto play = montage_speed(client_key, definition, animation_index);
    const auto resume = cast_sections().resume_at(definition->name, animation_index);
    const auto now = cs.ability_start.time_since_epoch().count() ? cs.ability_start
                                                                : std::chrono::steady_clock::now();
    return sweep_projectile_paths(cs, client_key, state, *definition, paths, step, play, resume, now);
}

bool GameServer::sweep_projectile_paths(ClientState& cs, const std::string& client_key,
        const aoc::world::CharacterSnapshot& state, const aoc::abilities::AbilityDefinition& definition,
        const std::vector<aoc::abilities::ProjectilePath>& paths, const aoc::abilities::AbilityTiming& step,
        double play, double resume, std::chrono::steady_clock::time_point now, double branch_position,
        const ClientState::PendingHit* launch_parent) {
    if (paths.empty()) return false;
    const auto ability_id = definition.id;
    if (!cs.position_current) {
        spdlog::debug("[Combat] {} cannot be flown: the server does not know where {} stands",
                      definition.name, client_key);
        return false;
    }
    const auto& from = *cs.position_current;
    // A caller may name a hit in pending_hits itself. Snapshot before any
    // append reallocates it, and before a later trigger can replace its use.
    const auto launch_use = launch_parent ? std::optional(*launch_parent) : std::nullopt;
    const bool force_at_launch = cs.pvp_force_flag;
    const double yaw = cs.facing_deg * 3.14159265358979323846 / 180.0;
    const double dir_x = std::cos(yaw), dir_y = std::sin(yaw);
    // Straight projectiles sweep a 3D sphere along their flight rather than an
    // infinite vertical cylinder, and stop at world geometry (floors, ceilings,
    // walls) via a fresh line-of-sight trace (#1859).
    const auto caster_actor = character_actor(client_key);
    const auto caster_body = combat_sight_body(caster_actor);
    const auto straight_reaches_body = [&](uint64_t target_actor, double target_z, double fallback_half_h,
                                           double projectile_radius) {
        const auto target_body = combat_sight_body(target_actor);
        const double z = target_body ? target_body->centre[2] : target_z;
        const double half_h = target_body ? target_body->half_height_cm : fallback_half_h;
        if (!aoc::abilities::straight_vertical_contact(
                from[2], z, half_h, std::max(projectile_radius, aoc::world::kDefaultCapsuleHalfHeightCm)))
            return false;
        if (caster_body && target_body) {
            const auto query = aoc::combat::hit_sight_check(aoc::combat::SightPhase::Use, true, *caster_body, target_body);
            if (query && !sight_answer(query->observer.cache_id, query->observer.centre.data(),
                                       query->other.cache_id, query->other.centre.data(),
                                       query->other.half_height_cm, false, false, now))
                return false;
        }
        return true;
    };
    int landed = 0;
    int flown = 0;   // orbs queued to be swept as they fly (`fly_orb`)
    for (const auto& path : paths) {
        // This fire notify names projectile9, not an ability HitKey9; and
        // Fighter_Maim's Slicing Maim wave (ProjectilesIds key 1) shares key 1
        // with Maim's melee cone hit (HitsIds key 1). Leave the hit key unset
        // so the projectile owns its carried landing.
        const int hit_key = (definition.name == "Ranger_ScatterShot" && branch_position > 0)
            || (definition.name == "Fighter_Maim" && path.key == 1) ? 0 : path.key;
        // When it leaves, by the same clock every other notify is read on.
        const auto launch = branch_position > 0 ? step.wall_from(branch_position, path.at, play)
                                               : step.at_wall(path.at, play, resume);
        const auto reach = path.reach();
        // An orb that hits what it is inside every `ProjectileHitInterval`
        // is swept as it flies, from the caster's facing at the release:
        // one marker, re-queued by `fly_orb` tick by tick (#1243).
        if (path.repeats()) {
            const int ticks = aoc::abilities::flight_ticks(path.speed, reach, path.hit_interval);
            if (ticks <= 0) continue;
            ClientState::PendingHit orb{now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                            std::chrono::duration<double>(launch)),
                                        0, ability_id, 0, 0, ticks, hit_key, launch, false};
            orb.montage = path.at;
            orb.projectile = path.key;
            orb.branched = branch_position > 0;
            orb.animation = cs.last_trigger_animation;
            orb.instance = cs.last_trigger_instance;
            if (ability_id == cs.last_trigger_ability) orb.pvp_attack_intent = cs.pvp_attack_intent;
            if (launch_use) orb.inherit_hit_launch(*launch_use, force_at_launch);
            orb.targeted = false;
            orb.orb = ClientState::PendingHit::Orb{path.speed, reach, path.radius, path.hit_interval, 0, ticks};
            cs.pending_hits.push_back(orb);
            ++flown;
            spdlog::info("[Combat] {} leaves at {:.2f}s: {:.0f} cm at {:.0f} cm/s, swept every {:.2f}s, {} ticks",
                         definition.name, launch, reach, path.speed, path.hit_interval, ticks);
            continue;
        }
        for (const auto& [actor, npc] : creatures_near_for(cs.char_id, from[0], from[1], reach + path.radius)) {
            if (!npc.attackable()) continue;
            const auto touch = aoc::abilities::first_contact(
                from[0], from[1], dir_x, dir_y, npc.x, npc.y,
                path.radius + npc.body_radius_cm, reach);
            if (!touch) continue;
            if (!straight_reaches_body(actor, npc.z, sight_half_height(npc), path.radius)) {
                spdlog::debug("[Combat] {} passes {} on XY but outside vertical reach or sight",
                              definition.name, npc.id);
                continue;
            }
            // What a zone already asks before it burns something
            // (world/relationships.h, `hit_is_for`): a villager or a
            // Phoenix Sentinel in the ball's path is not an enemy.
            if (!player_may_harm(cs, npc)) {
                spdlog::debug("[Combat] {} passes {} but does not land: {} may not be harmed",
                              definition.name, npc.id, npc.id);
                continue;
            }
            const auto damage = ability_damage(state, ability_id, &npc, hit_key, path.key);
            if (damage <= 0) continue;
            // How long the projectile is inside that body decides how often
            // it hits it. A repeating one never gets here (`fly_orb` above),
            // so this is the one landing of a projectile that hits once.
            const auto crossing = touch->inside() / path.speed;
            const auto times = path.hits_over(crossing);
            for (int strike = 0; strike < times; ++strike) {
                const auto when = launch + touch->enter / path.speed
                                + strike * path.hit_interval;
                ClientState::PendingHit flight{now + std::chrono::milliseconds(
                                                   static_cast<int>(std::lround(when * 1000.0))),
                                               actor, ability_id, damage, landed, 0,
                                               hit_key, when, false};
                flight.montage = path.at;
                flight.projectile = path.key;
                flight.branched = branch_position > 0;
                flight.animation = cs.last_trigger_animation;
                flight.instance = cs.last_trigger_instance;
                if (ability_id == cs.last_trigger_ability) flight.pvp_attack_intent = cs.pvp_attack_intent;
                if (launch_use) flight.inherit_hit_launch(*launch_use, force_at_launch);
                flight.targeted = false;
                cs.pending_hits.push_back(flight);
                ++landed;
            }
            spdlog::info("[Combat] {} passes {} at {:.0f} cm, inside for {:.2f}s: "
                         "{} x {} damage from {:.2f}s", definition.name, npc.id,
                         touch->enter, crossing, times, damage,
                         launch + touch->enter / path.speed);
        }
        auto in_the_way = hostile_players_in(client_key, from[0], from[1], reach + path.radius);
        for (auto& pet : hostile_companions(cs, client_key)) in_the_way.push_back(std::move(pet));
        for (const auto& body : in_the_way) {
            const auto touch = aoc::abilities::first_contact(
                from[0], from[1], dir_x, dir_y, body.x, body.y,
                path.radius + body.body_radius_cm, reach);
            if (!touch) continue;
            if (!straight_reaches_body(body.actor_guid, body.z, aoc::world::kDefaultCapsuleHalfHeightCm, path.radius)) {
                spdlog::debug("[Combat] {} passes {} on XY but outside vertical reach or sight",
                              definition.name, body.id);
                continue;
            }
            const auto damage = ability_damage(state, ability_id, &body, hit_key, path.key);
            if (damage <= 0) continue;
            const auto crossing = touch->inside() / path.speed;
            const auto times = path.hits_over(crossing);
            for (int strike = 0; strike < times; ++strike) {
                const auto when = launch + touch->enter / path.speed
                                + strike * path.hit_interval;
                ClientState::PendingHit flight{now + std::chrono::milliseconds(
                                                   static_cast<int>(std::lround(when * 1000.0))),
                                               body.actor_guid, ability_id, damage, landed, 0,
                                               hit_key, when, false};
                if (const auto generation = companion_effect_generation(body.actor_guid)) flight.pet_generation = generation;
                flight.montage = path.at;
                flight.projectile = path.key;
                flight.branched = branch_position > 0;
                flight.animation = cs.last_trigger_animation;
                flight.instance = cs.last_trigger_instance;
                if (ability_id == cs.last_trigger_ability) flight.pvp_attack_intent = cs.pvp_attack_intent;
                if (launch_use) flight.inherit_hit_launch(*launch_use, force_at_launch);
                flight.targeted = false;
                cs.pending_hits.push_back(flight);
                ++landed;
            }
            spdlog::info("[Combat] {} passes {} at {:.0f} cm, inside for {:.2f}s: "
                         "{} x {} damage from {:.2f}s", definition.name, body.id,
                         touch->enter, crossing, times, damage,
                         launch + touch->enter / path.speed);
        }
    }
    // The shot counts are only known once every body on the path is
    // found, and `drain_pending_hits` reports "n of m" with them.
    for (auto& hit : cs.pending_hits)
        if (hit.ability_id == ability_id && hit.shots == 0) hit.shots = std::max(1, landed);
    // Nothing in the way is worth a number rather than a shrug: the orb
    // flies along the caster's facing, and whether that is where the
    // player was pointing is the whole question. The nearest mob's
    // bearing off the ray answers it -- a few degrees means the aim is
    // right and the sphere is too narrow, ninety means the server is
    // flying it somewhere the player was not looking.
    constexpr double kNearestShownCm = 4000;   // how far round the caster a miss names the mobs it passed
    if (!landed && !flown)
        for (const auto& [actor, npc] : creatures_near_for(cs.char_id, from[0], from[1], kNearestShownCm, 0.0)) {
            if (!npc.alive()) continue;
            const double dx = npc.x - from[0], dy = npc.y - from[1];
            const double ahead = dx * dir_x + dy * dir_y;
            const double across = -dx * dir_y + dy * dir_x;
            const double range = std::hypot(dx, dy);
            if (range > kNearestShownCm) continue;
            spdlog::info("[Combat]   {} is {:.0f} cm away, {:.0f} ahead, {:.0f} across, "
                         "{:.0f} deg off the flight", npc.id, range, ahead, across,
                         std::abs(std::atan2(across, ahead)) * 180.0 / 3.14159265358979323846);
        }
    if (flown && !landed) return true;   // each orb says where it leaves from at its release
    spdlog::info("[Combat] {} flies from ({:.0f}, {:.0f}) at {:.0f} deg, {:.0f} cm of reach: "
                 "{} in its way", definition.name, from[0], from[1], cs.facing_deg,
                 paths.front().reach(), landed);
    return true;
}

bool GameServer::strike_volume(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                   const aoc::world::CharacterSnapshot& state, uint64_t ability_id,
                   int32_t animation_index) {
    const auto* definition = ability_catalog().find(ability_id);
    if (!definition || !cs.position_current) return false;
    // These nonmultiple windows keep gathering new contacts while the
    // caster moves. The collapsed opening arrivals must not also strike a
    // selected target or queue an extra sweep (docs/tank-fixes.md).
    if (definition->name == "Tank_Charge" || definition->name == "Tank_Slam") {
        if (!contact_windows_.holds(client_key))
            start_contact_windows(cs, client_key, *definition, animation_index, cs.last_trigger_instance);
        return true;
    }
    // Soul Flare's projectile lands an Ally hit on its vessel; the enemy
    // sphere belongs to that pet's hidden effect, not this caster sweep
    // (ability-hits.json Summoner_SoulFlare, effect-records.json).
    if (definition->name == "Summoner_SoulFlare") return false;
    const bool gather_targets = targeting_catalog().gathers(definition->name);
    const bool item_hit = aoc::combat::reviewed_item_hit(definition);
    const auto* shapes = targeting_catalog().volumes_of(definition->name);
    if (!shapes || shapes->empty()) return false;
    // A projectile ability is its projectile's business, not its shape's.
    if (projectile_paths().find(definition->name, animation_index)) return false;
    // A sphere this use's trigger aimed at a ground point is measured
    // from that point, not the caster -- `aoc::abilities::volume_measured_from_click`
    // has the evidence (targeting_catalog.h). Everything else keeps the
    // caster it always swept from.
    const bool from_click = aoc::abilities::volume_measured_from_click(
        cs.last_trigger_has_location, *shapes);
    const std::array<double, 2> from = from_click
        ? std::array<double, 2>{cs.last_trigger_x, cs.last_trigger_y}
        : std::array<double, 2>{(*cs.position_current)[0], (*cs.position_current)[1]};
    const auto& tuning = config_.combat;
    const auto* record = timing_catalog().find(definition->name);
    const auto step = record ? record->for_step(animation_index)
                             : aoc::abilities::AbilityTiming{};
    // A montage step whose hit notifies all name Default_Melee_LockedTargetRange
    // (e.g. single-target Rogue Lacerate, Kick, Flurry, Thrash, Doublestrike;
    // design/ability-hits.json + design/ability-gates.json) strikes only the
    // admitted target through strike_active_target instead of sweeping the
    // ability's AoE alternative volume.
    if (aoc::abilities::step_targets_locked_melee(ability_id, step.hits, ability_hits())) return false;
    const auto play = montage_speed(client_key, definition, animation_index);
    const auto resume = cast_sections().resume_at(definition->name, animation_index);
    const auto now = cs.ability_start.time_since_epoch().count() ? cs.ability_start
                                                                : std::chrono::steady_clock::now();
    // An ability with a reach of its own is aimed at its locked target,
    // and a volume it names is not a shape swept from the caster: it is
    // the area of a *recursive* hit around whatever the first hit struck.
    // `Mage_LightningStrike` carries 3000 cm of its own and names
    // `Mage_LightningStrike_AOE`, a 500 cm sphere at location zero; its
    // montage fires hit key 1, `Mage_LightningStrike_Hit`, on the target
    // alone. The sphere belongs to `Mage_LightningStrike_Hit_Recurse`,
    // whose requirement is the `Mage_Passive_LightningStrike_Amplified`
    // skill and a full charge, and whose `RecurseDmg` strikes everything
    // else in it with `GetSource() != GetTarget()` (design/effect-records.json).
    // Read from the caster, the sphere refused a goblin nine metres
    // ahead -- "1 deg off the axis, 0 caught" -- and the strike never
    // landed. So an aimed ability is left to `strike_active_target`; the
    // recursion is not modelled yet (docs/open-defects.md).
    //
    // Unless nothing is selected and the ability gathers its own targets
    // and fires at them (playtest). `Ranger_RainingDeath` carries 4000 cm
    // of its own and its one volume is `Ranger_RainingDeath_GatherTargets`,
    // the same 70-degree cone Scatter Shot gathers with. Used with nothing
    // selected -- the client sends "aim none" for it every time -- it
    // paid 171 Mana, started its 45 s cooldown and struck nothing,
    // because `strike_active_target` has no selection to aim at. The
    // cone is the only thing left to aim with, so it gathers.
    //
    // A Bard harm dance carries a reach too, yet its area is around the
    // dancer, not the selection (`aoc::abilities::sweeps_around_the_dancer`,
    // develop). So does `Fighter_Whirlwind`: 300 cm of its own, while each
    // of its nine spin ticks strikes the 400 cm sphere on the Fighter,
    // selection or none (`aoc::abilities::sweeps_around_the_caster`). The
    // decision is `aoc::abilities::left_to_selection`, tested on the real
    // rows in test_volume_sweep.
    const auto* own = targeting_catalog().reach_of(ability_id);
    const bool gathers_unaimed = aoc::abilities::gathers_unaimed(
        !step.fires.empty(), targeting_catalog().gathers(definition->name), selects_enemy(cs));
    if (!gather_targets && aoc::abilities::left_to_selection(own, gathers_unaimed, definition->name))
        return false;
    // Nothing the montage fires is for an enemy and the caster's own
    // landing has a heal to give: the sweep would catch creatures and
    // strike none, and the heal would never run (Serenade AOE,
    // `sweep_leaves_use_to_caster`).
    if (record && aoc::abilities::sweep_leaves_use_to_caster(ability_id, step, ability_hits(), effect_records(),
                                                             damage_catalog()))
        return false;
    // Where the shape stands. A splash that the ability's own projectiles
    // carry is where they come down, not round the caster: the aim point
    // when the client sent one, else the selected target, else the
    // caster. Except a leaping volley, whose arrows come down round the
    // caster whatever is selected (`volley` below). Anything else stands
    // at `from`: the aimed point for a sphere the trigger aimed at the
    // ground (`volume_measured_from_click`), else the caster.
    //
    // Only a splash one of the fired projectiles reaches through its own
    // hit counts. A sphere that merely sits at location zero is not
    // enough: that rule moved Scatter Shot's per-arrow splash onto the
    // target, and it would move Summoner_Pet_Hunter_Eviscerate's box,
    // whose splash hangs off the melee hit, onto the aim point.
    // The ground the area is measured from, for its height rule (`AbilityReach::reaches_floor`): a click is a point on
    // the ground, the caster stands a player's standing height above theirs.
    double origin_x = from[0], origin_y = from[1], reach_cm = 0;
    double origin_floor = from_click ? cs.last_trigger_z
                                     : (*cs.position_current)[2] - aoc::world::kPlayerStandingHeightCm;
    const auto chosen_record = targeting_catalog().record_of(definition->name);
    const bool carried = !step.fires.empty() && targeting_catalog().splash(chosen_record) &&
                         projectiles_reach(ability_id, step, chosen_record);
    // A gathering volume whose step fires sends its projectiles at what it
    // gathers: Scatter Shot's cone finds the mobs in front of the ranger
    // and a homing arrow flies to each, one hit apiece; Raining Death's
    // two homing arrows fly to each, two hits apiece (`gathered_arrows`).
    const bool gather_fires = !carried && !step.fires.empty() &&
                              targeting_catalog().gathers(definition->name);
    // A leaping volley: `Ranger_AirStrike`'s three arrows leave the
    // Ranger's own root at fixed pitches and burst behind, below and
    // ahead of them (abilities/volley_footprint.h). Bursting the splash
    // on the selected mob hit whatever happened to be clicked 11 to 22 m
    // away, and with nothing selected -- or the Ranger themself -- it went
    // off at their feet a second early and caught nothing.
    const auto* footprint = carried && !cs.last_trigger_has_location
        ? aoc::abilities::volley_footprint(definition->name) : nullptr;
    const bool volley = footprint && step.fires.size() == footprint->pitch_deg.size();
    if (footprint && !volley && guessed_rates_.insert("volley:" + definition->name).second)
        spdlog::warn("[Combat] {} fires {} projectiles where its footprint names {}; it bursts "
                     "the old way", definition->name, step.fires.size(),
                     footprint->pitch_deg.size());
    if (carried && cs.last_trigger_has_location) {
        origin_x = cs.last_trigger_x; origin_y = cs.last_trigger_y; origin_floor = cs.last_trigger_z;
    } else if (carried && !volley && cs.harm_target().is_valid()) {
        // A hostile splash is not carried to a friend the player has
        // selected (a party member): it bursts where it would with nothing
        // selected, not around the friend (t_a6c4babf).
        if (const auto* aimed = npc_combat().find(cs.harm_target().ObjectId);
            aimed && aimed->alive() && player_may_harm(cs, *aimed)) {
            origin_x = aimed->x; origin_y = aimed->y; origin_floor = aimed->floor_cm();
        } else if (const auto player = selected_hostile_player(cs, client_key)) {
            origin_x = player->x; origin_y = player->y;
            origin_floor = player->z - aoc::world::kPlayerStandingHeightCm;
        }
    }
    if (carried && !volley) reach_cm = std::hypot(origin_x - from[0], origin_y - from[1]);
    auto impacts = record ? step.arrivals(reach_cm, play, resume,
                                          [this, ability_id](int key) {
                                              return key_excludes_enemy(ability_id, key);
                                          },
                                          [this, ability_id](int key) {
                                              return damage_catalog().deals_damage(ability_id, key);
                                          })
                          : std::vector<aoc::abilities::AbilityEvent>{};
    if (impacts.empty()) {
        if (definition->class_name == "Tank"
            && !aoc::abilities::untimed_enemy_landing(ability_id, damage_catalog(), reactions())) return false;
        impacts.push_back({0.0f, 0});
    }
    // Whether a key with no coefficient of its own may borrow one.
    //
    // The loan is right where the animation names a key the damage join
    // never saw -- Fireball's key 1, whose damage stands under key 2 --
    // and wrong where the ability is already dealing its damage on
    // another key arriving in the same cast. Blizzard's shards tick
    // under key 1 and its chill arrives four times under key 2; lending
    // the chill the shards' coefficient made the blizzard deal its
    // damage twice over, on two clocks, and the four loans were the only
    // damage it dealt at all. 23 abilities have a cast shaped that way.
    // And whether a key whose hit does nothing may be refused the loan
    // as well (`may_lend`, playtest).
    const auto lending = lending_for(ability_id, impacts);
    // Who this press aimed at (#1585), read once: the player its attack intent names (`capture_pvp_attack_intent`,
    // only for the use that is the caster's current trigger) and the pet or mount a basic attack found selected. The
    // launches below hand them to the ticks they queue, which `land_sweep` reads back; the gather and the landings of
    // this volume price the aimed body as targeted by them too (`aimed_at`), everyone else untargeted.
    std::optional<aoc::pvp::PvpAttackIntent> aimed_intent;
    if (ability_id == cs.last_trigger_ability) aimed_intent = cs.pvp_attack_intent;
    const uint64_t aimed_pet = aoc::abilities::is_basic_attack(definition->name) && cs.harm_target().is_valid()
        ? cs.harm_target().ObjectId : 0;
    // A leaping volley queues one sweep per arrow, each asked where the
    // Ranger is when its arrow falls due and offset along their facing
    // there -- the Ranger moves through the leap, and the arrows leave
    // from where they are at the top, not from where they took off. Due at
    // the release rather than the landing: a quarter of a second of flight
    // added while the Ranger travels at ten metres a second would carry
    // the sphere two metres past the impact. A mob inside two spheres is
    // struck once; `locked_out` refuses the second through the ICD.
    if (volley) {
        for (size_t shot = 0; shot < impacts.size(); ++shot) {
            const double release = footprint->wall_s(impacts[shot].montage, play);
            ClientState::PendingSweep tick;
            tick.due = now + std::chrono::milliseconds(static_cast<int>(std::lround(release * 1000.0)));
            tick.ability_id = ability_id;
            tick.hit_key = impacts[shot].key;
            tick.shot = static_cast<int>(shot);
            tick.shots = static_cast<int>(impacts.size());
            tick.planned = release;
            tick.montage = impacts[shot].montage;
            tick.charge = 1.0f;
            tick.animation = cs.last_trigger_animation;
            tick.instance = cs.last_trigger_instance;
            tick.pvp_attack_intent = aimed_intent;
            tick.aimed_companion = aimed_pet;
            tick.follows_caster = true;
            tick.x = from[0];
            tick.y = from[1];
            tick.facing = static_cast<float>(cs.facing_deg);
            tick.ahead_cm = footprint->ahead_cm(std::min(shot, footprint->pitch_deg.size() - 1));
            tick.may_lend = may_lend(ability_id, lending, impacts[shot].key);
            cs.pending_sweeps.push_back(tick);
        }
        spdlog::info("[Combat] {} looses {} arrows from the caster: {} bursts at {:+.0f}/{:+.0f}/{:+.0f} cm "
                     "along the facing, released {:.2f}s to {:.2f}s in", definition->name,
                     impacts.size(), chosen_record.empty() ? std::string("its volume") : chosen_record,
                     footprint->ahead_cm(0), footprint->ahead_cm(1), footprint->ahead_cm(2),
                     footprint->wall_s(impacts.front().montage, play),
                     footprint->wall_s(impacts.back().montage, play));
        return true;
    }
    // `Mage_PrismaticBeam` and the Bard's AOE songs and harm dances
    // re-check this box from the caster's current position and facing on
    // every tick instead of freezing who it caught here
    // (`aoc::abilities::reaims_each_tick`, develop); unproven against
    // retail, see that function's comment.
    const bool reaims = aoc::abilities::reaims_each_tick(definition->name);
    // Any other area that strikes more than once queues its ticks rather
    // than its landings, and each tick asks who is inside when it comes
    // (`land_sweep`, playtest be8c68cd): the mobs inside a blizzard eight
    // seconds after it was cast are not the mobs that were inside it
    // when the key went down. A gathering volley and a projectile's
    // splash keep the single pass below: the first picks its targets on
    // purpose and sends an arrow to each, and the second bursts where the
    // arrows land rather than round the caster, so neither is a shape to
    // re-ask.
    if (!reaims && !gather_fires && !carried) {
        for (size_t shot = 0; shot < impacts.size(); ++shot) {
            ClientState::PendingSweep tick;
            tick.due = now + std::chrono::milliseconds(
                                 static_cast<int>(std::lround(impacts[shot].at * 1000.0)));
            tick.ability_id = ability_id;
            tick.hit_key = impacts[shot].key;
            tick.shot = static_cast<int>(shot);
            tick.shots = static_cast<int>(impacts.size());
            tick.planned = impacts[shot].at;
            tick.montage = impacts[shot].montage;
            tick.charge = 1.0f;
            tick.animation = cs.last_trigger_animation;
            tick.instance = cs.last_trigger_instance;
            tick.pvp_attack_intent = aimed_intent;
            tick.aimed_companion = aimed_pet;
            tick.follows_caster = !from_click;
            tick.x = origin_x;
            tick.y = origin_y;
            tick.floor = origin_floor;
            tick.facing = static_cast<float>(cs.facing_deg);
            tick.may_lend = may_lend(ability_id, lending, impacts[shot].key);
            // Tank's notify selects TargetingIds itself. Its authored
            // box is gathered when the hit lands, even when ValidDistance
            // also permits selecting an initial target (Desolate).
            if (gather_targets)
                if (const auto* keys = ability_hits().find(ability_id)) {
                    if (const auto found = keys->targeting.find(impacts[shot].targeting); found != keys->targeting.end())
                        tick.volume = found->second;
                    if (const auto found = keys->targeting_ids.find(impacts[shot].targeting); found != keys->targeting_ids.end())
                        tick.volume_id = found->second;
                }
            cs.pending_sweeps.push_back(tick);
        }
        spdlog::info("[Combat] {} sweeps {} ({} volume(s), {}) {} times from {:.2f}s to "
                     "{:.2f}s, asked again at each", definition->name,
                     chosen_record.empty() ? std::string("its volume") : chosen_record,
                     shapes->size(),
                     from_click ? std::string("where the client aimed it") : std::string("following the caster"),
                     impacts.size(), impacts.front().at, impacts.back().at);
        (void)addr;
        return true;
    }
    // One containment check, shared with `sweep_tick`'s per-tick re-aim
    // (abilities/volume_sweep.h) so the two never drift on what "inside
    // the box" means -- from where the shape stands (`origin_x`,
    // `origin_y`). A gathering volley measures from the caster's own
    // reach instead (`AbilityReach::contains`' `reach_from_caster`).
    // The creatures the shapes could reach at all (`NpcCombatWorld::nearby`), asked once for the three walks below.
    // A native box expands every extent by 10 cm. The diagonal allowance
    // keeps the candidate query conservative; exact XYZ overlap follows.
    const double gather_bound = aoc::abilities::bound_of(*shapes, 1.0)
        + std::sqrt(3.0) * aoc::combat::kServerTargetExpansionCm;
    const auto within = creatures_near_for(cs.char_id, origin_x, origin_y, gather_bound,
                                          1.0);
    std::vector<aoc::abilities::SweptBody> bodies;
    for (const auto& [actor, npc] : within)
        if (npc.attackable())
            bodies.push_back({actor, npc.x, npc.y, npc.body_radius_cm * tuning.body_radius_scale, npc.floor_cm()});
    // The aimed player and companion are priced as targeted, as `land_sweep` prices its own (#1585): a Combatant the
    // press was aimed at is struck without leaf 49, one beside them in the volume is not. Companions are asked
    // wherever they stand (`reach_cm` unbounded, as before): the volume narrows them below.
    auto held_players = hostile_players_in(client_key, origin_x, origin_y, gather_bound, {}, true, aimed_intent);
    for (auto& pet : hostile_companions(cs, client_key, {}, 0, 0, std::numeric_limits<double>::infinity(), aimed_pet))
        held_players.push_back(std::move(pet));
    for (const auto& body : held_players)
        bodies.push_back({body.actor_guid, body.x, body.y, body.body_radius_cm * tuning.body_radius_scale, body.floor_cm()});
    std::vector<uint64_t> caught_ids;
    for (const auto& body : bodies)
        if (target_volume_contains(ability_id, chosen_record,
                {origin_x, origin_y, from_click ? cs.last_trigger_z : (*cs.position_current)[2]},
                cs.facing_deg, body.id).value_or(false))
            caught_ids.push_back(body.id);
    // A hit record's MaxTargets (or MaxHitsGlobally), when it has one, keeps
    // the nearest that many of the actors the shape already caught. Empty
    // when no impact key carries a cap, and then the walks below are the
    // ones they were: a weapon combo's primary and its scaling are not
    // touched. The aimed target is not special here; the shape has no
    // selection. A formula that will not evaluate fails closed for an enemy
    // hit (one target) and is left alone for an ally hit, so a hymn whose
    // expression needs the caster is not cut to one.
    struct KeyCap { int key = 0; std::vector<uint64_t> allowed; };
    std::vector<KeyCap> key_caps;
    {
        uint64_t sample = 0;
        for (const auto actor : caught_ids) { sample = actor; break; }
        std::vector<int> seen_keys;
        for (const auto& impact : impacts) {
            if (std::find(seen_keys.begin(), seen_keys.end(), impact.key) != seen_keys.end()) continue;
            seen_keys.push_back(impact.key);
            // The record whose caps bind the key (`capping_hit_record`): the one it lands under where that names a
            // cap, else the one `HitsIds` names. Summoner_SoulFlare lands under key 0, which `HitsIds` names nothing
            // for, and its five were read nowhere; Ranger_BearTrap's key 4 lands as TripHit, which names none, and
            // keeps the one on the ImpactHit_Base that `HitsIds` names.
            const auto* capping = capping_hit_record(ability_id, impact.key);
            if (!capping || (capping->caps.max_targets.empty() && capping->caps.max_global.empty())) continue;
            // Nobody caught, nobody to read a number for and nobody to cut.
            const int cap = sample == 0 ? 0 : aoc::abilities::hit_target_cap(
                capping->caps.max_targets, capping->caps.max_global,
                (capping->targets & aoc::world::affected_target::kEnemy) != 0,
                [&](const std::string& expression) {
                    return effects().number_of(expression, sample, now, capping->name);
                });
            if (cap <= 0) continue;
            std::vector<uint64_t> harmable;
            std::vector<double> distances;
            for (const auto& [actor, npc] : within) {
                if (!npc.attackable() || !player_may_harm(cs, npc)) continue;
                if (std::find(caught_ids.begin(), caught_ids.end(), actor) == caught_ids.end()) continue;
                harmable.push_back(actor);
                distances.push_back(std::hypot(npc.x - origin_x, npc.y - origin_y));
            }
            // A hostile player the shape caught is one of the targets too: Tank_Pulverize_Hit's one went to a
            // goblin and two players beside it.
            for (const auto& body : held_players) {
                if (std::find(caught_ids.begin(), caught_ids.end(), body.actor_guid) == caught_ids.end()) continue;
                harmable.push_back(body.actor_guid);
                distances.push_back(std::hypot(body.x - origin_x, body.y - origin_y));
            }
            KeyCap row;
            row.key = impact.key;
            for (const auto index : aoc::abilities::nearest_within_cap(distances, cap))
                row.allowed.push_back(harmable[index]);
            key_caps.push_back(std::move(row));
        }
    }
    // Whether a capped key's nearest few hold `actor`. A key with no cap holds everyone.
    const auto key_allows = [&](int key, uint64_t actor) {
        const auto limited = std::find_if(key_caps.begin(), key_caps.end(),
                                          [&](const KeyCap& row) { return row.key == key; });
        return limited == key_caps.end()
            || std::find(limited->allowed.begin(), limited->allowed.end(), actor) != limited->allowed.end();
    };
    // Primary is the selected creature or hostile player if the box caught it, else the closest to the caster.
    // A melee combo then shares the hit (`WeaponCombo_TargetCountScaling`) among everyone it strikes, players
    // included. A book split gives the primary its own share (`on_source`) and the others the splash. A bow or
    // wand has neither split.
    std::vector<aoc::abilities::AreaStrike> struck_bodies;
    for (const auto& [actor, npc] : within) {
        if (!npc.attackable() || !player_may_harm(cs, npc)) continue;
        if (std::find(caught_ids.begin(), caught_ids.end(), actor) == caught_ids.end()) continue;
        struck_bodies.push_back({actor, npc.x, npc.y});
    }
    for (const auto& body : held_players)
        if (std::find(caught_ids.begin(), caught_ids.end(), body.actor_guid) != caught_ids.end())
            struck_bodies.push_back({body.actor_guid, body.x, body.y});
    const int struck = static_cast<int>(struck_bodies.size());
    uint64_t selected = cs.harm_target().is_valid() ? cs.harm_target().ObjectId : 0;
    if (const auto character = remote_players_.character_at(selected)) {
        const auto owner = caster_of(*character);
        selected = owner ? character_actor(*owner) : 0;
    }
    const uint64_t primary = aoc::abilities::area_primary(struck_bodies, from[0], from[1], selected);
    int caught = 0;
    // A gathering cone opens by its half angle above and below the caster's 3D
    // aim axis (`GatherConeFrame`, #1433, #1931): Scatter Shot's arrows stay off
    // mobs on a lower dungeon floor when looking level, yet still reach elevated
    // targets when the Ranger pitches up or down a hill. With `melee_requires_facing`
    // off there is no cone, only `contains`' plain circle.
    const aoc::combat::GatherConeFrame gather_frame(cs.facing_deg, cs.pitch_deg.value_or(0.0));
    const auto gathered = [&](const aoc::abilities::AbilityReach& shape, double x, double y, double slack,
                              double floor_dz, double target_half_height_cm) {
        return shape.contains(x - origin_x, y - origin_y, cs.facing_deg, slack, tuning.melee_reach_scale,
                              tuning.melee_requires_facing, true, floor_dz)
            && (!tuning.melee_requires_facing
                || gather_frame.holds_height(shape, x - origin_x, y - origin_y, floor_dz,
                                             tuning.melee_reach_scale, target_half_height_cm));
    };
    // A gathering cone's targeting record asks line of sight (`Ranger_Scattershot_Gathertargets`,
    // design/ability-targeting.json `line_of_sight`), so the floor or ceiling between the Ranger and a mob one
    // storey up or down refuses it even where the cone's opening still holds its height (#1631). Without the
    // sight files `targeting_hit_in_sight` answers yes, as it does for every other hit. Every gathering record that
    // carries `line_of_sight` is asked, as the data says (Raining Death, Nova and the staff burst as well). The sweep
    // decides at the press, so it traces fresh instead of reading the creature-notice answer cached for 2 s.
    const auto gather_sees = [&](uint64_t actor) {
        return !gather_fires || chosen_record.empty() || targeting_hit_in_sight(cs, client_key, chosen_record, actor, true);
    };
    for (const auto& [actor, npc] : within) {
        if (!npc.attackable()) continue;
        const bool inside = gather_fires
            ? std::any_of(shapes->begin(), shapes->end(), [&](const aoc::abilities::AbilityReach& shape) {
                  return gathered(shape, npc.x, npc.y, npc.body_radius_cm * tuning.body_radius_scale,
                                  npc.floor_cm() - origin_floor, sight_half_height(npc));
              })
            : std::find(caught_ids.begin(), caught_ids.end(), actor) != caught_ids.end();
        if (!inside) {
            // What it missed by, so a shape that is read too narrow says
            // so rather than just refusing.
            const double dx = npc.x - origin_x, dy = npc.y - origin_y;
            const double yaw = cs.facing_deg * 3.14159265358979323846 / 180.0;
            const double ahead = dx * std::cos(yaw) + dy * std::sin(yaw);
            const double across = -dx * std::sin(yaw) + dy * std::cos(yaw);
            spdlog::debug("[Combat] {} misses {}: {:.0f} cm ahead, {:.0f} cm across, "
                          "{:.0f} deg off the axis", definition->name, npc.id, ahead, across,
                          std::abs(std::atan2(across, ahead)) * 180.0 / 3.14159265358979323846);
            continue;
        }
        // What a zone already asks before it burns something
        // (world/relationships.h, `hit_is_for`): Cone of Cold caught a
        // villager standing beside the goblin it was aimed at.
        if (!player_may_harm(cs, npc)) {
            spdlog::debug("[Combat] {} reaches {} but does not land: {} may not be harmed",
                          definition->name, npc.id, npc.id);
            continue;
        }
        if (!gather_sees(actor)) {
            spdlog::debug("[Combat] {} reaches {} in its cone but not in sight: no arrow", definition->name, npc.id);
            continue;
        }
        if (gather_fires) {
            // Each arrow flies from the ranger to this mob (`gathered_arrows`).
            const auto kept = gathered_arrows(
                damage_catalog(), ability_id,
                step.arrivals(std::hypot(npc.x - from[0], npc.y - from[1]), play, resume));
            if (!kept.empty() && queue_landings(cs, state, ability_id, definition, &step, actor, npc,
                                                kept, now, false) > 0)
                ++caught;
            continue;
        }
        if (!reaims)
            for (size_t shot = 0; shot < impacts.size(); ++shot) {
                if (!key_allows(impacts[shot].key, actor)) continue;
                for (const auto& landing : landings_on(state, ability_id, npc, impacts[shot],
                                                       impacts[shot].key, 0, false,
                                                       may_lend(ability_id, lending, impacts[shot].key),
                                                       actor == primary)) {
                    auto damage = landing.damage;
                    damage = aoc::abilities::scaled_area_damage(
                        definition->name, damage, actor == primary, struck);
                    queue_hit(cs, ability_id, actor, impacts, shot, landing.key, landing.projectile,
                              damage, landing.bare, false, landing.extra_hit, now, landing.inputs, false);
                }
            }
        ++caught;
    }
    for (const auto& body : held_players) {
        const bool inside = gather_fires
            ? std::any_of(shapes->begin(), shapes->end(), [&](const aoc::abilities::AbilityReach& shape) {
                  return gathered(shape, body.x, body.y, body.body_radius_cm * tuning.body_radius_scale,
                                  body.floor_cm() - origin_floor, aoc::abilities::kPlayerHalfHeightCm);
              })
            : std::find(caught_ids.begin(), caught_ids.end(), body.actor_guid) != caught_ids.end();
        if (!inside) continue;
        // Only the body the press aimed at lands targeted (#1585); the gather above admitted the rest untargeted.
        const bool aimed = aimed_at(aimed_intent, aimed_pet, cs.char_id,
                                    character_effects_.character_of(body.actor_guid), body.actor_guid);
        if (!gather_sees(body.actor_guid)) {
            spdlog::debug("[Combat] {} reaches {:#x} in its cone but not in sight: no arrow", definition->name, body.actor_guid);
            continue;
        }
        if (gather_fires) {
            const auto kept = gathered_arrows(
                damage_catalog(), ability_id,
                step.arrivals(std::hypot(body.x - from[0], body.y - from[1]), play, resume));
            if (!kept.empty() && queue_landings(cs, state, ability_id, definition, &step, body.actor_guid, body,
                                                kept, now, aimed) > 0)
                ++caught;
            continue;
        }
        if (!reaims)
            for (size_t shot = 0; shot < impacts.size(); ++shot) {
                if (!key_allows(impacts[shot].key, body.actor_guid)) continue;
                for (const auto& landing : landings_on(state, ability_id, body, impacts[shot],
                                                       impacts[shot].key, 0, false,
                                                       may_lend(ability_id, lending, impacts[shot].key),
                                                       body.actor_guid == primary)) {
                    const auto damage = aoc::abilities::scaled_area_damage(
                        definition->name, landing.damage, body.actor_guid == primary, struck);
                    queue_hit(cs, ability_id, body.actor_guid, impacts, shot, landing.key, landing.projectile,
                              damage, landing.bare, false, landing.extra_hit, now, landing.inputs, aimed);
                }
            }
        ++caught;
    }
    // A caster whose box re-aims every tick queues nothing per target
    // here: one marker per impact instead, each landed by `sweep_tick`
    // against wherever the caster is standing when it comes due.
    if (reaims)
        for (size_t shot = 0; shot < impacts.size(); ++shot)
            queue_hit(cs, ability_id, 0, impacts, shot, impacts[shot].key, 0, 0, false, false,
                     0, now, std::nullopt, false).reaim = true;
    if (reaims)
        spdlog::info("[Combat] {} sweeps {} volume(s) from the caster ({:.0f}, {:.0f}) at "
                     "{:.0f} deg: {} caught, re-aimed each of {} ticks (unproven vs retail)",
                     definition->name, shapes->size(), from[0], from[1], cs.facing_deg, caught,
                     impacts.size());
    else
        spdlog::info("[Combat] {} sweeps {} ({} volume(s), {}) from ({:.0f}, {:.0f}) at {:.0f} deg: "
                     "{} caught", definition->name,
                     chosen_record.empty() ? std::string("its volume") : chosen_record, shapes->size(),
                     carried ? fmt::format("splash, where its projectiles land, {:.0f} cm out", reach_cm)
                             : gather_fires ? std::string("gather, from the caster, an arrow to each")
                             : from_click ? std::string("around the aimed point")
                                          : std::string("from the caster"),
                     origin_x, origin_y, cs.facing_deg, caught);
    (void)addr;
    return true;
}

bool GameServer::lands_as_projectile_splash(const aoc::abilities::AbilityDefinition& definition,
                                int32_t animation_index) {
    const auto* record = timing_catalog().find(definition.name);
    if (!record) return false;
    const auto step = record->for_step(animation_index);
    if (step.fires.empty()) return false;
    const auto chosen = targeting_catalog().record_of(definition.name);
    return targeting_catalog().splash(chosen) && projectiles_reach(definition.id, step, chosen);
}

bool GameServer::projectiles_reach(uint64_t ability_id, const aoc::abilities::AbilityTiming& step,
                       const std::string& record) {
    if (record.empty()) return false;
    std::vector<std::string> open;
    for (const auto projectile : step.launches())
        for (const auto* thrown : damage_catalog().projectile_hits(ability_id, projectile))
            if (!thrown->hit.empty()) open.push_back(thrown->hit);
    std::set<std::string> seen;
    while (!open.empty()) {
        const auto name = std::move(open.back());
        open.pop_back();
        if (!seen.insert(name).second || seen.size() > 64) continue;
        const auto* hit = effect_records().hit(name);
        if (!hit) continue;
        for (const auto& link : hit->recursive) {
            if (link.targeting == record) return true;
            open.push_back(link.hit);
        }
    }
    return false;
}

void GameServer::sweep_tick(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                const std::optional<aoc::world::CharacterSnapshot>& state,
                const ClientState::PendingHit& hit) {
    const auto* definition = ability_catalog().find(hit.ability_id);
    if (!definition || !state || !cs.position_current) {
        spdlog::debug("[Combat] a tick of {} finds nothing to sweep with: {}",
                      definition ? definition->name : std::string("an unnamed ability"),
                      !definition ? "not in the ability catalog"
                                  : !state ? "no caster snapshot" : "no position");
        return;
    }
    const auto* shapes = targeting_catalog().volumes_of(definition->name);
    if (!shapes || shapes->empty()) return;
    const auto& tuning = config_.combat;
    std::vector<aoc::abilities::SweptBody> bodies;
    const double bound = aoc::abilities::bound_of(*shapes, tuning.melee_reach_scale);
    for (const auto& [actor, npc] : creatures_near_for(cs.char_id, (*cs.position_current)[0], (*cs.position_current)[1],
                                                                 bound, tuning.body_radius_scale))
        if (npc.attackable() && player_may_harm(cs, npc))
            bodies.push_back({actor, npc.x, npc.y, npc.body_radius_cm * tuning.body_radius_scale, npc.floor_cm()});
    // The hostile players and their companions, as `strike_volume` and `land_sweep` take them in: a sweep of
    // creatures alone left a PvP target standing in Prismatic Beam's box untouched on every tick (#1049).
    // The player the marker's intent names (`queue_hit` copies the press's) is priced as targeted, as `land_sweep` prices
    // a sweep tick's own (#1585); the companion a basic attack selects is never a marker's, which only
    // `reaims_each_tick` abilities queue, and none is a basic attack.
    auto held_players = hostile_players_in(client_key, (*cs.position_current)[0], (*cs.position_current)[1], bound,
                                           {}, true, hit.pvp_attack_intent);
    for (auto& pet : hostile_companions(cs, client_key)) held_players.push_back(std::move(pet));
    for (const auto& body : held_players)
        bodies.push_back({body.actor_guid, body.x, body.y, body.body_radius_cm * tuning.body_radius_scale, body.floor_cm()});
    // The creature or the held player's stand-in a caught id names.
    const auto body_of = [&](uint64_t id) -> const aoc::world::NpcCombatant* {
        if (const auto* npc = npc_combat().find(id)) return npc;
        const auto held = std::find_if(held_players.begin(), held_players.end(),
                                       [&](const auto& body) { return body.actor_guid == id; });
        return held == held_players.end() ? nullptr : &*held;
    };
    const auto caught = aoc::abilities::caught_by(
        *shapes, {(*cs.position_current)[0], (*cs.position_current)[1], cs.facing_deg,
         (*cs.position_current)[2] - aoc::world::kPlayerStandingHeightCm}, bodies,
        tuning.melee_reach_scale, tuning.melee_requires_facing);
    // The same primary strike_volume picks: the selected creature if this tick caught it, else the closest.
    // A melee combo then shares the hit. A book split gives that creature its primary share. A bow or wand
    // keeps the one figure its record named.
    std::vector<aoc::abilities::AreaStrike> struck_bodies;
    for (const auto id : caught) {
        const auto* npc = body_of(id);
        if (!npc) continue;
        struck_bodies.push_back({id, npc->x, npc->y});
    }
    const int struck = static_cast<int>(struck_bodies.size());
    uint64_t selected = cs.harm_target().is_valid() ? cs.harm_target().ObjectId : 0;
    if (const auto character = remote_players_.character_at(selected)) {
        const auto owner = caster_of(*character);
        selected = owner ? character_actor(*owner) : 0;
    }
    const uint64_t primary = aoc::abilities::area_primary(
        struck_bodies, (*cs.position_current)[0], (*cs.position_current)[1], selected);
    // The impact this tick is, walked the same way `strike_volume` walks
    // its whole set -- `.also`, a notify's other HitKeys, is not
    // something the marker itself carries.
    const auto* record = timing_catalog().find(definition->name);
    const auto step = record ? record->for_step(hit.animation) : aoc::abilities::AbilityTiming{};
    const auto play = montage_speed(client_key, definition, hit.animation);
    const auto resume = cast_sections().resume_at(definition->name, hit.animation);
    const auto ability_id = hit.ability_id;
    auto impacts = record ? step.arrivals(0.0, play, resume,
                                          [this, ability_id](int key) {
                                              return key_excludes_enemy(ability_id, key);
                                          },
                                          [this, ability_id](int key) {
                                              return damage_catalog().deals_damage(ability_id, key);
                                          })
                          : std::vector<aoc::abilities::AbilityEvent>{};
    aoc::abilities::AbilityEvent impact{static_cast<float>(hit.planned), hit.hit_key, hit.montage};
    if (static_cast<size_t>(hit.shot) < impacts.size()) impact = impacts[hit.shot];
    for (const auto id : caught) {
        const auto* npc = body_of(id);
        if (!npc) continue;
        for (const auto& built : landings_on(*state, ability_id, *npc, impact, hit.hit_key, 0, false, true,
                                             id == primary)) {
            ClientState::PendingHit landing = hit;
            landing.target = id;
            landing.reaim = false;
            landing.hit_key = built.key;
            landing.extra_hit = built.extra_hit;
            landing.damage = aoc::abilities::scaled_area_damage(
                definition->name, built.damage, id == primary, struck);
            landing.inputs = built.inputs;
            landing.moves_nothing = built.bare;
            landing.targeted = aimed_at(hit.pvp_attack_intent, 0, cs.char_id, character_effects_.character_of(id), id);
            land_hit(cs, addr, client_key, state, landing);
        }
    }
    spdlog::debug("[Combat] {} tick {} of {} from ({:.0f}, {:.0f}) at {:.0f} deg: {} caught",
                  definition->name, hit.shot + 1, hit.shots, (*cs.position_current)[0],
                  (*cs.position_current)[1], cs.facing_deg, caught.size());
    // The interval this tick's own window expects since its last catch,
    // against what actually elapsed since that window last ticked --
    // per window (`window_interval`, volume_sweep.h), because the beam's
    // two are merged into one list of impacts.
    const double expected_interval =
        aoc::abilities::window_interval(impacts, static_cast<size_t>(hit.shot)).value_or(0.0);
    const auto since_previous =
        cs.sweep_clock.tick(hit.ability_id, hit.hit_key, std::chrono::steady_clock::now());
    spdlog::debug("[Timing] {} {}", definition->name,
                  aoc::abilities::tick_text(hit.shot, hit.shots, since_previous, expected_interval));
}

void GameServer::fly_orb(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                         const std::optional<aoc::world::CharacterSnapshot>& state,
                         const ClientState::PendingHit& hit) {
    const auto* definition = ability_catalog().find(hit.ability_id);
    if (!definition || !hit.orb) return;
    auto orb = *hit.orb;
    // The release: the orb leaves from where the caster stands and the way
    // they face now, not where they stood and faced when the key went down.
    if (!orb.launched) {
        if (!cs.position_current) {
            spdlog::debug("[Combat] {} cannot be flown: the server does not know where {} stands",
                          definition->name, client_key);
            return;
        }
        constexpr double kRadiansPerDegree = std::numbers::pi / 180.0;
        const double yaw = cs.facing_deg * kRadiansPerDegree;
        orb.x = (*cs.position_current)[0];
        orb.y = (*cs.position_current)[1];
        orb.z = (*cs.position_current)[2];
        orb.dir_x = std::cos(yaw);
        orb.dir_y = std::sin(yaw);
        orb.launched = true;
        spdlog::info("[Combat] {} flies from ({:.0f}, {:.0f}) at {:.0f} deg, {:.0f} cm of reach, "
                     "swept each of {} ticks", definition->name, orb.x, orb.y, cs.facing_deg, orb.reach,
                     orb.ticks);
    }
    // Where it is on this tick: `tick` intervals along its line, never past its
    // reach; and where it was on the previous one (the release is a point).
    const auto along = [&](int tick) { return std::min(orb.reach, orb.speed * tick * orb.interval); };
    const double travelled = along(orb.tick), before = along(std::max(0, orb.tick - 1));
    const double at_x = orb.x + orb.dir_x * travelled, at_y = orb.y + orb.dir_y * travelled;
    const double from_x = orb.x + orb.dir_x * before, from_y = orb.y + orb.dir_y * before;
    // Whatever its sphere touched on the way here since the previous tick, not
    // only where it is now: the Meteor roller moves 575 cm a tick against a
    // 300 cm sphere. Flat, as `first_contact` is: the radii add.
    const auto touches = [&](uint64_t target_actor, double x, double y, double z, double fallback_half_h, double body) {
        if (aoc::abilities::segment_distance(from_x, from_y, at_x, at_y, x, y) > orb.radius + body)
            return false;
        const auto target_body = combat_sight_body(target_actor);
        const double target_z = target_body ? target_body->centre[2] : z;
        const double half_h = target_body ? target_body->half_height_cm : fallback_half_h;
        if (!aoc::abilities::straight_vertical_contact(
                orb.z, target_z, half_h, std::max(orb.radius, aoc::world::kDefaultCapsuleHalfHeightCm)))
            return false;
        const auto& sight = npc_sight();
        if (sight.has_data() && target_body) {
            const double origin[3] = {orb.x, orb.y, orb.z};
            if (!sight.visible(origin, target_body->centre.data(), target_body->half_height_cm, true, false))
                return false;
        }
        return true;
    };
    // Gathered around the middle of that stretch, wide enough to hold all of it.
    const double mid_x = (from_x + at_x) / 2, mid_y = (from_y + at_y) / 2;
    const double gather = (travelled - before) / 2 + orb.radius;
    struct Struck { uint64_t actor; int32_t damage; uint64_t generation; std::string id; };
    std::vector<Struck> struck;
    if (state) {
        for (const auto& [actor, npc] : creatures_near_for(cs.char_id, mid_x, mid_y, gather)) {
            if (!npc.attackable() || !touches(actor, npc.x, npc.y, npc.z, sight_half_height(npc), npc.body_radius_cm)) continue;
            // A villager or a Phoenix Sentinel in the orb's way is not an enemy (`hit_is_for`).
            if (!player_may_harm(cs, npc)) {
                spdlog::debug("[Combat] {} passes {} but does not land: {} may not be harmed",
                              definition->name, npc.id, npc.id);
                continue;
            }
            const auto damage = ability_damage(*state, hit.ability_id, &npc, hit.hit_key, hit.projectile);
            if (damage > 0) struck.push_back({actor, damage, 0, npc.id});
        }
        auto in_the_way = hostile_players_in(client_key, mid_x, mid_y, gather, hit.pvp_force);
        for (auto& pet : hostile_companions(cs, client_key, hit.pvp_force)) in_the_way.push_back(std::move(pet));
        for (const auto& body : in_the_way) {
            if (!touches(body.actor_guid, body.x, body.y, body.z, aoc::world::kDefaultCapsuleHalfHeightCm, body.body_radius_cm)) continue;
            const auto damage = ability_damage(*state, hit.ability_id, &body, hit.hit_key, hit.projectile);
            if (damage > 0)
                struck.push_back({body.actor_guid, damage, companion_effect_generation(body.actor_guid), body.id});
        }
    }
    // Landed after the walk: a landing can kill, and the creatures above are
    // references into the table a kill changes.
    for (const auto& one : struck) {
        ClientState::PendingHit landing = hit;
        landing.orb.reset();
        landing.target = one.actor;
        landing.damage = one.damage;
        landing.shot = orb.tick;
        if (one.generation) landing.pet_generation = one.generation;
        spdlog::info("[Combat] {} passes {} at {:.0f} cm, tick {} of {}: {} damage", definition->name, one.id,
                     travelled, orb.tick + 1, orb.ticks, one.damage);
        land_hit(cs, addr, client_key, state, landing);
        ++orb.landed;
    }
    if (++orb.tick < orb.ticks) {
        ClientState::PendingHit next = hit;
        next.orb = orb;
        next.shot = orb.tick;
        const auto interval = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(orb.interval));
        next.due += interval;
        next.planned += orb.interval;
        cs.pending_hits.push_back(next);
        return;
    }
    spdlog::info("[Combat] {} ends {:.0f} cm out after {} ticks: {} landing(s)", definition->name, travelled,
                 orb.ticks, orb.landed);
}

int GameServer::queue_landings(ClientState& cs, const aoc::world::CharacterSnapshot& state,
                   uint64_t ability_id, const aoc::abilities::AbilityDefinition* definition,
                   const aoc::abilities::AbilityTiming* timing, uint64_t actor,
                   const aoc::world::NpcCombatant& npc,
                   const std::vector<aoc::abilities::AbilityEvent>& impacts,
                   std::chrono::steady_clock::time_point now, bool targeted) {
    const auto step = cs.last_trigger_animation;
    const auto resume = definition ? cast_sections().resume_at(definition->name, step) : 0.0f;
    const auto flies = timing && !timing->for_step(step).fires.empty();
    // The same question the area sweep asks, and for the same reason: an
    // aimed cast has an arrival set too. Lightning Strike's montage
    // names its strike at 3.06 s and a blink window at 0.03 s, and
    // lending the blink the strike's coefficient landed the whole spell
    // thirty milliseconds in -- before the animation had begun to move.
    const auto lending = lending_for(ability_id, impacts);
    int queued = 0;
    for (size_t shot = 0; shot < impacts.size(); ++shot) {
        // Behind the resume position in *montage* time: the wall time is
        // what the linear play would give and says nothing about where
        // the jump lands.
        const bool awaits = !flies && resume > 0 && impacts[shot].montage >= resume;
        // A landing from a pass of a held loop (`repeat_held_loop`) is
        // stamped with when it is loosed, so a release that comes first
        // can take it back (`take_back_unreached`).
        const auto stamp = [&](ClientState::PendingHit& hit) {
            if (aoc::combat::reviewed_item_hit(definition)) {
                hit.hit_primary = actor;
                hit.hit_num_targets = 1;
            }
            if (impacts[shot].released < 0) return;
            hit.looped = true;
            hit.released = now + std::chrono::milliseconds(
                                     static_cast<int>(std::lround(impacts[shot].released * 1000.0)));
        };
        // Each landing carries the hit key its notify named, so an
        // ability whose steps hit for different amounts lands each for
        // what its own record says; a held ability's is queued at full
        // charge (abilities/impact_landing.h), its own key borrowing a
        // coefficient only where the cast lets it (`may_lend`).
        const auto landings = landings_on(state, ability_id, npc, impacts[shot], impacts[shot].key,
                                          impacts[shot].projectile, definition && definition->held,
                                          may_lend(ability_id, lending, impacts[shot].key));
        // Said once per key: a notify that lands nothing used to vanish
        // without a line -- AcrobaticStrike's 0.000 s key 2 was "1 of 4"
        // and nobody could see it go (Rogue round 1).
        if (landings.empty() && definition && !key_excludes_enemy(ability_id, impacts[shot].key)
            && guessed_rates_.insert(fmt::format("lands-nothing:{}:{}", definition->name, impacts[shot].key)).second)
            spdlog::info("[Combat] {} key {} at {:.2f}s lands nothing on {}: no damage of its own and no rule "
                         "lands it bare", definition->name, impacts[shot].key, impacts[shot].at, npc.id);
        // A homing bolt's flight is distance over speed only while it leaves
        // aimed at its target; the caster's facing at the release decides the
        // rest (`drain_pending_hits`).
        std::optional<ClientState::PendingHit::Steering> steering;
        if (flies && definition && impacts[shot].projectile > 0 && timing) {
            const auto speed = timing->for_step(step).speed_of(impacts[shot].projectile);
            const auto* paths = projectile_paths().find(definition->name, step);
            const auto path = paths ? std::find_if(paths->begin(), paths->end(), [&](const auto& candidate) {
                return candidate.key == impacts[shot].projectile;
            }) : decltype(paths->end()){};
            const auto distance = distance_to(cs, npc);
            if (paths && path != paths->end() && path->trajectory == 2 && path->angular_speed > 0
                && speed > 0 && distance > 0)
                steering = ClientState::PendingHit::Steering{distance / speed, speed, path->angular_speed};
        }
        for (const auto& landing : landings) {
            auto& queued_hit = queue_hit(cs, ability_id, actor, impacts, shot, landing.key, landing.projectile,
                                         landing.damage, landing.bare, awaits, landing.extra_hit, now, landing.inputs,
                                         targeted);
            queued_hit.steering = steering;
            stamp(queued_hit);
            ++queued;
        }
    }
    return queued;
}

ClientState::PendingHit& GameServer::queue_hit(ClientState& cs, uint64_t ability_id, uint64_t actor,
                                   const std::vector<aoc::abilities::AbilityEvent>& impacts, size_t shot,
                                   int key, int projectile, int32_t damage, bool bare, bool awaits,
                                   uint64_t extra_hit, std::chrono::steady_clock::time_point now,
                                   const std::optional<aoc::abilities::ScaledInputs>& inputs,
                                   bool targeted) {
    ClientState::PendingHit hit{now + std::chrono::milliseconds(
                                    static_cast<int>(std::lround(impacts[shot].at * 1000.0))),
                                actor, ability_id, damage, static_cast<int>(shot),
                                static_cast<int>(impacts.size()), key, impacts[shot].at, awaits};
    hit.montage = impacts[shot].montage;
    hit.projectile = projectile;
    hit.animation = cs.last_trigger_animation;
    hit.moves_nothing = bare;
    hit.extra_hit = extra_hit;
    hit.targeted = targeted;
        hit.inputs = inputs;
    hit.instance = cs.last_trigger_instance;
    if (ability_id == cs.last_trigger_ability) hit.pvp_attack_intent = cs.pvp_attack_intent;
    if (const auto generation = companion_effect_generation(actor)) hit.pet_generation = generation;
    if (const auto key = caster_of(cs.char_id)) {
        arm_projectile_force(cs, *key, hit);
        // Concentrated Scatter replaces its normal arrows at full progress.
        // Keep these as the early-release fallback until that branch is known.
        if (!cs.cast_released && concentrated_scattershot(*key, ability_id)) hit.awaits_branch = true;
    }
    cs.pending_hits.push_back(hit);
    return cs.pending_hits.back();
}

std::vector<aoc::abilities::ImpactLanding> GameServer::landings_on(const aoc::world::CharacterSnapshot& state,
                                                       uint64_t ability_id,
                                                       const aoc::world::NpcCombatant& npc,
                                                       const aoc::abilities::AbilityEvent& impact,
                                                       int key, int projectile, bool charge_scales,
                                                       bool may_borrow, bool on_source) {
    std::vector<aoc::abilities::ImpactExtra> extras;
    for (const auto& extra : enemy_extras(ability_id, impact))
        extras.push_back({extra.key, extra.damages, extra.record->id});
    aoc::abilities::ImpactReads reads;
    reads.excludes_enemy = [&](int k) { return key_excludes_enemy(ability_id, k); };
    reads.damage = [&](int k, int p) {
        // `on_source` is the book's primary share (GetSource() == GetTarget() on the
        // split row). An extra key of the same notify is not that split.
        return ability_damage(state, ability_id, &npc, k, p, on_source && k == key,
                              k == key ? may_borrow : true);
    };
        reads.inputs_of = [](int32_t damage) { return inputs_just_priced(damage); };
    reads.lands_bare = [&](int k, int p) { return lands_without_damage(ability_id, k, p); };
    if (aoc::combat::reviewed_item_hit(ability_catalog().find(ability_id)))
        reads.damage_at_landing = [&](int k, int p, uint64_t extra) {
            ClientState::PendingHit source;
            source.ability_id = ability_id;
            source.hit_key = k;
            source.projectile = p;
            source.extra_hit = extra;
            const auto* record = effect_records().hit_by_id(hit_record_of(source));
            if (!record) return false;
            const auto moved = effect_records().moved_by(record->name);
            return std::any_of(moved.begin(), moved.end(), [](const auto* magnitude) {
                return magnitude->stat == "Health" && magnitude->damages();
            });
        };
    if (charge_scales) reads.full_charge = damage_catalog().charged(ability_id, key);
    return aoc::abilities::impact_landings(key, projectile, extras, reads);
}

bool GameServer::lands_without_damage(uint64_t ability_id, int hit_key, int projectile) {
    if (damage_math().lands_without_damage(ability_id, hit_key, projectile)) return true;
    return key_lands_bare(ability_id, hit_key);
}

std::vector<aoc::abilities::NotifyHit> GameServer::enemy_extras(uint64_t ability_id,
                                                    const aoc::abilities::AbilityEvent& impact) {
    return aoc::abilities::enemy_extras(ability_id, impact, ability_hits(), effect_records(),
                                        damage_catalog());
}

bool GameServer::key_excludes_enemy(uint64_t ability_id, int key) {
    // A key whose record only launches a projectile lands nothing itself
    // (abilities/notify_hits.h, `key_only_launches`). Pinned to the Saga,
    // whose pass checked it: the census names 25 such keys, and
    // `Bard_Song_Hymn`'s and `Fighter_Maim`'s wait for their own passes.
    if (aoc::abilities::key_excludes_enemy(ability_id, key, ability_hits(), effect_records())) return true;
    const auto* definition = ability_catalog().find(ability_id);
    return definition && definition->name == "Bard_Saga"
        && aoc::abilities::key_only_launches(ability_id, key, ability_hits(), effect_records());
}

bool GameServer::key_lands_bare(uint64_t ability_id, int hit_key) {
    const auto* definition = ability_catalog().find(ability_id);
    const auto* timing = definition ? timing_catalog().find(definition->name) : nullptr;
    return aoc::abilities::key_lands_bare(ability_id, hit_key, ability_hits(), effect_records(),
                                          damage_catalog(), timing);
}

std::vector<aoc::abilities::NotifyHit> GameServer::self_recursions(uint64_t ability_id,
                                                       const aoc::abilities::AbilityEvent& impact) {
    return aoc::abilities::self_recursions(ability_id, impact, ability_hits(), effect_records(),
                                           damage_catalog());
}

bool GameServer::strike_active_target(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                          const aoc::world::CharacterSnapshot& state, uint64_t ability_id,
                          int32_t animation_index) {
    const auto* definition = ability_catalog().find(ability_id);
    const bool item_hit = aoc::combat::reviewed_item_hit(definition);
    const auto* admitted = aoc::abilities::admitted_use_choice(
        cs.pending_use_choice, cs.use_receipts, ability_id, cs.last_trigger_instance);
    const bool admitted_unit = admitted && admitted->recipient
        && targeting_catalog().aim_mode(ability_id) == "unit"
        && targeting_catalog().target_requirement(ability_id) == "Always";
    const auto& chosen_target = cs.harm_target();
    const auto recipient = admitted_unit ? admitted_hit_recipient(cs, client_key, ability_id, cs.last_trigger_instance)
        : (item_hit || (cs.trigger_target_override && cs.trigger_target_override->is_valid())) && chosen_target.is_valid()
            ? hit_recipient_of(cs, client_key, chosen_target.ObjectId) : std::nullopt;
    if (admitted_unit ? !recipient.has_value() : !chosen_target.is_valid()) return false;
    const auto selected_actor = recipient ? recipient->actor : chosen_target.ObjectId;
    auto& world = npc_combat();
    std::optional<aoc::world::NpcCombatant> player_body_held;
    const auto* aimed = world.find(selected_actor);
    // Untouchable only, not dead: a dead normal NPC still has its
    // landings queued and dropped in `land_hit` as "already down", the
    // old behaviour. Rejecting dead targets here too would skip
    // `queue_landings` and, for a self-landing ability, `strike_self`
    // (game_server.h) would then fire on the caster with nothing to say
    // no. A selection that is not a creature is a player when Harm is
    // allowed (`hostile_selected_player`); the stand-in is only so reach,
    // distance and the queue can ask the questions they ask of a creature.
    // Only a selection that is not a creature. An untouchable or unobserved
    // creature keeps the path it had: queued, then dropped in `land_hit`.
    if (!aimed) {
        if (recipient) {
            if (recipient->candidate.is_source
                || !(recipient->candidate.permissions & aoc::world::combat_action::kHarm)
                || (recipient->candidate.player
                    && !aoc::world::selection_is_hostile(recipient->candidate.permissions, recipient->candidate.party)))
                return false;
            player_body_held = pet_body(selected_actor);
            if (!player_body_held && pet_owner_of(selected_actor)) return false;
            if (!player_body_held && mount_owner_of(selected_actor)) {
                player_body_held = hostile_companion(cs, client_key, selected_actor);
                if (!player_body_held) return false;
            }
            if (!player_body_held)
                player_body_held = player_body(selected_actor, fmt::format("{:#x}", selected_actor),
                    recipient->at[0], recipient->at[1], recipient->at[2]);
            aimed = &*player_body_held;
        } else if (const auto player = hostile_selected_player(cs, client_key, ability_id)) {
            player_body_held = player_body(player->actor, player->key, player->x, player->y, player->z);
            aimed = &*player_body_held;
        } else if (auto pet = hostile_companion(cs, client_key, selected_actor)) {
            player_body_held = std::move(pet);
            aimed = &*player_body_held;
        } else {
            return false;
        }
    }
    // The same question a zone already asks (world/relationships.h,
    // `hit_is_for`): a friendly selection is refused here rather than
    // struck, and the use falls to `strike_active_target`'s own callers'
    // next step -- `strike_self`, as Quick Wit's Help wants when nothing
    // else took the use. A player stand-in already passed Harm in
    // `hostile_selected_player`; `player_may_harm` only knows creatures.
    if (!player_body_held && !player_may_harm(cs, *aimed)) {
        spdlog::debug("[Combat] {:#x} does not land on {}: it may not be harmed", ability_id, aimed->id);
        if (const auto* def = ability_catalog().find(ability_id))
            spdlog::info("[Timing] {} used but landed nothing: may not be harmed", def->name);
        log_miss_event(cs, client_key, ability_id, aimed->id, "may not be harmed");
        return false;
    }
    if (!target_in_reach(cs, ability_id, *aimed)) {
        spdlog::debug("[Combat] {} is out of reach for {}", aimed->id, ability_id);
        if (const auto* def = ability_catalog().find(ability_id))
            spdlog::info("[Timing] {} used but landed nothing: out of reach", def->name);
        if (cs.position_current) {
            const double dx = aimed->x - (*cs.position_current)[0], dy = aimed->y - (*cs.position_current)[1];
            spdlog::info("{}", aoc::net::miss_line(cs.current_use.use, ability_catalog().label(ability_id),
                                                   aimed->id, "out of reach", std::hypot(dx, dy) / 100.0,
                                                   aoc::net::bearing_deg(cs.facing_deg, dx, dy)));
        }
        log_miss_event(cs, client_key, ability_id, aimed->id, "out of reach");
        return false;
    }
    const auto name = definition ? definition->name : std::string("an unnamed record");
    const auto distance = distance_to(cs, *aimed);
    // The animation decides how often and when. An ability the montage
    // export does not cover lands once, at once, the way it used to.
    // Which swing of a combo this is. The client names it in the
    // trigger, and a combo's second montage has its own hit times: the
    // axe strikes at 0.30 s on its first and 0.20 s on its second and
    // third, so taking the first for all of them is what left the melee
    // measurements a constant two hundred milliseconds early.
    const auto* record = definition ? timing_catalog().find(definition->name) : nullptr;
    const auto chosen = record ? record->for_step(animation_index)
                               : aoc::abilities::AbilityTiming{};
    const auto* timing = record ? &chosen : nullptr;
    // At the speed the montage will actually run at, so a notify's own
    // seconds become wall-clock ones.
    const auto play = montage_speed(client_key, definition, animation_index);
    // And from where the animation actually is when the cast completes:
    // a montage that branches jumps over its cast loop, and a notify
    // behind that loop happens a jump's distance after the branch rather
    // than its own distance after zero.
    const auto resume = definition
        ? cast_sections().resume_at(definition->name, animation_index) : 0.0f;
    // A montage that throws lands its launches alone, except for a point
    // hit of its own that teleports what it struck: `Tank_Grapple`'s key
    // 3, `Tank_Grapple_Teleport_Hit`, at 1.0489 s beside the projectile it
    // fires at 0.4352 s, which is the pull (`AbilityTiming::arrivals`,
    // world/npc_teleport.h; docs/grapple-pull.md). This server's choice to
    // ask for no other: the rest of the throwing montages' point hits
    // still land nothing (docs/open-defects.md).
    auto impacts = timing ? timing->arrivals(distance, play, resume,
                                             [this, ability_id](int key) {
                                                 return key_excludes_enemy(ability_id, key);
                                             },
                                             [this, ability_id](int key) {
                                                 return damage_catalog().deals_damage(ability_id, key);
                                             },
                                             [this, ability_id](int key) {
                                                 return aoc::world::teleports_in_front_of_instigator(
                                                     aoc::abilities::hit_record_id_for(ability_id, key,
                                                                                       ability_hits()));
                                             })
                          : std::vector<aoc::abilities::AbilityEvent>{};
    // Mark Prey has no montage, so no notify says which of its three `_Fire` keys a press fires (Tiger 1, Raven 2,
    // Bear 3). The Hunt that stands does: retail fired `Ranger_MarkOfTheBear_Fire`, `_Raven_Fire` and the Tiger's mark
    // in the captures `markPrey bear`, `raven` and `tiger` (`design generator ability Ranger_MarkPrey`), and
    // each mark's expiry hands back its own Hunt, empowered (`Ranger_MarkOf*_Return_Hit`, design/effect-records.json).
    // The Fire's `Default_Self` recursion (`Ranger_MarkPrey_HuntExpire`: the Hunts off, the 12 s lockout on) lands on
    // the caster, then its projectile's hit, the mark, on the target; at once, not after the flight. No Hunt, no mark
    // (#634).
    if (impacts.empty() && definition && definition->name == "Ranger_MarkPrey") {
        static constexpr std::pair<const char*, int> kHunts[] = {
            {"Ranger_HuntOfTheTiger", 1}, {"Ranger_HuntOfTheRaven", 2}, {"Ranger_HuntOfTheBear", 3}};
        const auto caster = character_actor(client_key);
        const auto* instant = aoc::abilities::instant_montage(admitted);
        int key = instant && instant->hit_keys.size() == 1 ? instant->hit_keys.front() : 0;
        if (!instant)
            for (const auto& [hunt, hunt_key] : kHunts)
                if (const auto* record = effect_records().find(hunt); record && effects().holds(caster, record->id))
                    key = hunt_key;
        const auto* fire = key ? effect_records().hit_by_id(aoc::abilities::hit_record_id_for(ability_id, key,
                                                                                               ability_hits()))
                               : nullptr;
        if (!fire) {
            spdlog::info("[Combat] {} marks nothing: no Hunt stands", name);
            return false;
        }
        const std::optional<aoc::world::CharacterSnapshot> held(state);
        for (const auto& link : fire->recursive)
            if (const auto* self = effect_records().hit_by_id(link.hit_id))
                land_effects(cs, addr, client_key, held, caster, ability_id, self->id);
        const auto target_actor = player_body_held ? player_body_held->actor_guid : selected_actor;
        for (const auto projectile : fire->projectiles)
            if (const auto* landed = ability_hits().projectile_hits(projectile))
                for (const auto hit : *landed) land_effects(cs, addr, client_key, held, target_actor, ability_id, hit);
        spdlog::info("[Combat] {} fires {} at {}", state.identity.name, fire->name, aimed->id);
        return true;
    }
    if (impacts.empty()) {
        if (definition && definition->class_name == "Tank"
            && !aoc::abilities::untimed_enemy_landing(ability_id, damage_catalog(), reactions())) return false;
        const auto shots = definition ? damage_catalog().projectiles_of(definition->name) : 1;
        impacts.assign(static_cast<size_t>(std::max(1, shots)), {0.0f, 0});
    }
    aoc::abilities::repeat_held_loop(definition, timing, play, impacts);
    // One shot per charge spent, for the ability that spends them all:
    // the animation's own landing again for each, a tenth of a second
    // apart so the numbers come in as one burst rather than one number.
    aoc::abilities::repeat_volley(definition, cs.volley_shots, impacts);
    // What lands is decided per landing, once the animation has said
    // what it launches: a projectile's damage is the projectile's own,
    // and which projectile a step throws is the step's. Quick Wit's harm
    // and help are the same ability and the same trigger, and only the
    // spawned projectile tells them apart.
    int32_t damage = 0;
    bool bare = false, extras = false, recurses = false, native_damage = false;
    const auto lending = lending_for(ability_id, impacts);
    for (const auto& impact : impacts) {
        if (item_hit) {
            const auto native = landings_on(state, ability_id, *aimed, impact, impact.key, impact.projectile,
                false, may_lend(ability_id, lending, impact.key));
            native_damage = native_damage || std::any_of(native.begin(), native.end(),
                [](const auto& landing) { return !landing.bare; });
        }
        if (!key_excludes_enemy(ability_id, impact.key)) {
            damage = ability_damage(state, ability_id, aimed, impact.key, impact.projectile, false,
                                    may_lend(ability_id, lending, impact.key));
            if (damage > 0) break;
            bare = bare || lands_without_damage(ability_id, impact.key, impact.projectile);
        } else {
            recurses = recurses || !self_recursions(ability_id, impact).empty();
        }
        extras = extras || !enemy_extras(ability_id, impact).empty();
    }
    // A use every one of whose landings moves nothing still happens: the
    // book's bolt carries its damage in the split it recurses into. So
    // does one whose notifies fire an extra key at the enemy, and one
    // whose only key is a caster-only gate that recurses onto the enemy
    // from wherever the caster stands (`Tank_TremoringBellow`,
    // `queue_self_extras`, `self_recursions`).
    if (damage <= 0 && !bare && !extras && !recurses && !native_damage) {
        // An ability the damage join never saw (`BotAttack_Excalibur` and 86
        // more, docs/fix-patterns.md P239) still names a raw Health magnitude
        // on its own hit; `damage_catalog().damages()` answers false for it
        // the same as a real no-op like `Mage_Blink`, and a default `info`
        // run never showed which this was. Say so loudly instead of leaving
        // "cast ends, then total silence" the only symptom.
        if (damage_catalog().names_unjoined_health_hit(ability_id, effect_records()))
            spdlog::info("[Combat] {} names a Health hit the damage join never saw, so it dealt "
                         "nothing; {} is unharmed", name, aimed->id);
        else
            spdlog::debug("[Combat] {} does no damage; {} is unharmed", name, aimed->id);
        return false;
    }
    // From where the animation really began, not from when the trigger
    // happened to arrive.
    const auto now = cs.ability_start.time_since_epoch().count() ? cs.ability_start
                                                                 : std::chrono::steady_clock::now();
    const auto target_actor = player_body_held ? player_body_held->actor_guid : selected_actor;
    const auto queued = queue_landings(cs, state, ability_id, definition, timing,
                                       target_actor, *aimed, impacts, now);
    // start_channel tracks only a continual ability that needs a living target.
    channel_death_service_.start_channel(client_key, ability_id, cs.last_trigger_instance,
                                         target_actor, animation_index);
    if (timing)
        spdlog::info("[Combat] {} casts {} at {} ({:.0f} cm): {} x {} damage, the first landing "
                     "{:.2f}s in, the last {:.2f}s (montage fires at {:.2f}s)",
                     state.identity.name, name, aimed->id, distance, impacts.size(), damage,
                     impacts.front().at, impacts.back().at,
                     timing->fires.empty() ? 0.0f : timing->fires.front().at);
    else
        spdlog::info("[Combat] {} uses {} at {}: {} x {} damage at once -- no animation timing "
                     "for this record", state.identity.name, name, aimed->id, impacts.size(), damage);
    (void)addr; (void)client_key; // the hits land in drain_pending_hits
    // An aimed ability whose hit key names an area -- Nova's and Slumber's
    // 500 cm spheres, Leap Strike's, Desolate's and Slam's boxes -- lands on
    // everyone that area catches, not only the target clicked. Before this,
    // every ability with a reach of its own stopped at the active target
    // (`left_to_selection`). A centred sphere is around the struck target; a
    // box or a cone is in the caster's frame, the same scale and facing
    // `strike_volume` uses. `MaxTargets` and `MaxHitsGlobally` cap the firing,
    // and the aimed target already counts as the first of either. A key with
    // no cap hits every valid enemy in the volume, including one another
    // player aggroed: this does not ask the caster's threat list.
    int splashed = 0;
    if (cs.position_current) {
        const auto& tuning = config_.combat;
        const uint64_t sample = target_actor;   // whose numbers a cap's expression reads
        std::vector<int> seen;
        for (const auto& impact : impacts) {
            if (std::find(seen.begin(), seen.end(), impact.key) != seen.end()) continue;
            seen.push_back(impact.key);
            const int key = impact.key;
            if (aoc::abilities::key_excludes_enemy(ability_id, key, ability_hits(), effect_records())) continue;
            // The record the key lands under (`own_hit_record`): whom it is for, and whether it moves the caster. Its
            // caps are not necessarily the ones that bind (`capping_hit_record`, below).
            const auto hit_id = own_hit_record(ability_id, key);
            const auto* record = hit_id ? effect_records().hit_by_id(hit_id) : nullptr;
            if (!record || !(record->targets & aoc::world::affected_target::kEnemy)) continue;
            if (aoc::world::teleports_in_front_of_instigator(hit_id)) continue;
            // A hit notify's own TargetingKey selects its entry in TargetingIds
            // (distinct from HitKey: e.g. Rogue_Doublestrike step 0 Backstab
            // carries HitKey=2 with TargetingKey=1 Default_Melee_LockedTargetRange,
            // whereas TargetingIds[2] is Default_Melee_Combo). Fall back to
            // HitKey only when the notify carries no explicit TargetingKey (0).
            const int targeting_key = impact.targeting > 0 ? impact.targeting : key;
            const auto targeting = ability_hits().targeting_of(ability_id, targeting_key);
            const auto* area = targeting.empty() ? nullptr : targeting_catalog().volumes_named(targeting);
            if (!area || area->empty()) continue;
            // The aimed target is the first of the cap, so a cap of one leaves no one to splash on: a hit whose count
            // cannot be read is one (fail closed, do not splash past the aimed target). The caps are those of the
            // record that caps the key, as `strike_volume` reads them.
            const auto* capping = capping_hit_record(ability_id, key);
            const int cap = aoc::abilities::hit_target_cap(
                capping->caps.max_targets, capping->caps.max_global,
                (capping->targets & aoc::world::affected_target::kEnemy) != 0,
                [&](const std::string& expression) {
                    return effects().number_of(expression, sample, now, capping->name);
                });
            if (cap == 1) continue;
            const int budget = cap > 1 ? cap - 1 : 0;   // 0: no cap on how many more
            const bool around_target = aoc::abilities::centred_on_target(*area);
            const double ox = around_target ? aimed->x : (*cs.position_current)[0];
            const double oy = around_target ? aimed->y : (*cs.position_current)[1];
            const double of = around_target ? aimed->floor_cm() : (*cs.position_current)[2] - aoc::world::kPlayerStandingHeightCm;
            const double reach = aoc::abilities::bound_of(*area, tuning.melee_reach_scale);
            std::vector<aoc::abilities::AbilityEvent> keyed;
            for (const auto& again : impacts)
                if (again.key == key) keyed.push_back(again);
            std::vector<uint64_t> inside;
            std::vector<aoc::world::NpcCombatant> inside_players;
            std::vector<double> distances;
            const auto* targeting_rec = targeting_catalog().record_named(targeting);
            const bool check_los = targeting_rec && targeting_rec->asks_sight_on_hit();
            for (const auto& [actor, npc] : creatures_near_for(cs.char_id, ox, oy, reach, tuning.body_radius_scale)) {
                if (actor == target_actor) continue;
                if (!npc.attackable() || !player_may_harm(cs, npc)) continue;
                const double body = npc.body_radius_cm * tuning.body_radius_scale;
                if (!aoc::abilities::inside_any_shape(*area, npc.x - ox, npc.y - oy, cs.facing_deg, body,
                                                      tuning.melee_reach_scale, tuning.melee_requires_facing,
                                                      npc.floor_cm() - of))
                    continue;
                if (check_los) {
                    const bool visible = around_target
                        ? npc_sees_npc(*aimed, npc, now, false, false)
                        : targeting_hit_in_sight(cs, client_key, targeting, actor, true);
                    if (!visible) continue;
                }
                inside.push_back(actor);
                distances.push_back(std::hypot(npc.x - ox, npc.y - oy));
            }
            for (const auto& player : zone_players()) {
                if (player.key == client_key || player.actor == target_actor) continue;
                const double dx = player.x - ox, dy = player.y - oy;
                const double body = aoc::world::kPlayerCapsuleRadiusCm * tuning.body_radius_scale;
                if (dx * dx + dy * dy > (reach + body) * (reach + body)) continue;
                const auto dead = character_states_.read(player.key, [](const aoc::world::Character& c) { return c.dead(); });
                if (!dead || *dead) continue;
                const auto actual = pair_permissions(cs.char_id, player.actor, false, {}, false).value_or(0);
                if (!aoc::world::selection_is_hostile(actual, shares_party(cs, client_key, player))) continue;
                if (!aoc::abilities::inside_any_shape(*area, dx, dy, cs.facing_deg, body,
                                                      tuning.melee_reach_scale, tuning.melee_requires_facing,
                                                      player.z - aoc::world::kPlayerStandingHeightCm - of))
                    continue;
                inside_players.push_back(player_body(player.actor, player.key, player.x, player.y, player.z));
                distances.push_back(std::hypot(dx, dy));
            }
            int landed = 0;
            for (const auto index : aoc::abilities::nearest_within_cap(distances, budget)) {
                if (index >= inside.size()) {
                    const auto& standin = inside_players[index - inside.size()];
                    if (queue_landings(cs, state, ability_id, definition, timing, standin.actor_guid,
                                       standin, keyed, now, false) > 0)
                        ++landed;
                    continue;
                }
                const auto actor = inside[index];
                const auto* npc = npc_combat().find(actor);
                if (!npc) continue;
                if (queue_landings(cs, state, ability_id, definition, timing, actor, *npc, keyed, now, false) > 0)
                    ++landed;
            }
            const size_t total_inside = inside.size() + inside_players.size();
            if (total_inside > 0)
                spdlog::info("[Combat] {} key {} ({}, {}) also lands on {} of {} more inside it, cap {}",
                             name, key, targeting, around_target ? "around the target" : "from the caster",
                             landed, total_inside, cap);
            splashed += landed;
        }
    }
    return queued > 0 || splashed > 0;
}

void GameServer::dispatch_instant_blood_fusion(ClientState& cs, const sockaddr_in& addr,
    const std::string& client_key, const aoc::world::CharacterSnapshot& state,
    const aoc::protocol::emit::AbilityTrigger& trigger) {
    // CacheDB CL439850 Fighter_BloodFusion.AnimMontages[0]: no animation,
    // TargetingKey 1, HitKeys [1]. Its SelfOnly Apply hit owns both effects;
    // EffectsIds is not a replacement for that hit (notably at full health).
    // Use the existing codec, but not confirm_ability: that helper saves the
    // foreground montage/targets for later branch jumps and progress updates.
    if (cs.ability_sync && !cs.bot) {
        aoc::protocol::emit::ActiveAbility item;
        item.ability_id = trigger.ability_id;
        item.server_instance_id = ++cs.ability_item_id;
        item.instigator = pawn_reference(client_key);
        item.animation_counter = ++cs.animation_counter;
        try {
            const auto block = aoc::protocol::emit::ActiveAbilityCodec::active_ability(
                ability_component_guid(client_key), ++cs.ability_array_key, item.server_instance_id, item);
            if (send_reliable_blocks(cs, addr, client_key, kPawnChannel, block))
                cs.active_ability_items[trigger.ability_id] = item.server_instance_id;
        } catch (const std::exception& ex) {
            spdlog::warn("[Combat] Blood Fusion confirmation for {} not built: {}", client_key, ex.what());
        }
    }
    cs.current_use.admitted = true;
    constexpr int kApplyKey = 1; // Fighter_BloodFusion.AnimMontages[0].HitKeys in CacheDB CL439850
    ClientState::PendingHit hit{std::chrono::steady_clock::now(), character_actor(client_key),
        trigger.ability_id, 0, 0, 1, kApplyKey, 0, false};
    hit.instance = trigger.client_instance_id;
    hit.animation = trigger.animation_index;
    hit.on_self = true;
    hit.admitted_instant = true; // no press-effect list ran; the Apply hit owns those effects
    hit.extra_hit = aoc::abilities::hit_record_id_for(trigger.ability_id, kApplyKey, ability_hits());
    // Synchronous: no borrowed ability_start, last_trigger identity or pending
    // queue entry, and normal land_on_self requirements/effect reactions apply.
    if (hit.extra_hit) land_hit(cs, addr, client_key, state, hit);
    end_ability(cs, addr, client_key, trigger.ability_id);
    send_client_end_ability(cs, addr, client_key, trigger.client_instance_id);
    cs.refusals.clear();
}

void GameServer::dispatch_instant_flash_cure(ClientState& cs, const sockaddr_in& addr,
    const std::string& client_key, const aoc::world::CharacterSnapshot& state,
    const aoc::protocol::emit::AbilityTrigger& trigger) {
    // CacheDB CL439850 Cleric_FlashCure.AnimMontages[0]: empty animation soft
    // paths, TargetingKey 1, HitKeys [1]. Null montage skips same-slot
    // CanCancel (protocol-ref,920-925), so pressing Flash Cure
    // during a cast must neither replace last_trigger_* nor end the cast bar.
    const auto now = std::chrono::steady_clock::now();
    const bool foreground_cast_running = cs.last_trigger_live && !cs.last_trigger_client_ended
        && (cs.holding.ability_id != 0
            || now < cs.animation_free_at
            || std::any_of(cs.pending_hits.begin(), cs.pending_hits.end(),
                   [&](const auto& pending) {
                       return pending.ability_id == cs.last_trigger_ability && pending.awaits_branch;
                   }));
    const uint64_t confirm_target_actor = cast_target_actor(
        cs, client_key, trigger.ability_id, trigger.animation_index);
    std::vector<aoc::protocol::emit::ObjectReference> confirm_targets;
    cast_target_references(cs, client_key, "Cleric_FlashCure", confirm_target_actor, confirm_targets);
    if (!foreground_cast_running) {
        cs.last_confirm_cast_targeted = true;
        cs.last_confirm_target_actor = confirm_target_actor;
        cs.last_confirm_targets = confirm_targets;
    }
    if (cs.ability_sync && !cs.bot) {
        aoc::protocol::emit::ActiveAbility item;
        item.ability_id = trigger.ability_id;
        item.server_instance_id = ++cs.ability_item_id;
        item.instigator = pawn_reference(client_key);
        item.targets = confirm_targets;
        item.animation_counter = ++cs.animation_counter;
        try {
            const auto block = aoc::protocol::emit::ActiveAbilityCodec::active_ability(
                ability_component_guid(client_key), ++cs.ability_array_key, item.server_instance_id, item);
            if (send_reliable_blocks(cs, addr, client_key, kPawnChannel, block))
                cs.active_ability_items[trigger.ability_id] = item.server_instance_id;
        } catch (const std::exception& ex) {
            spdlog::warn("[Combat] Flash Cure confirmation for {} not built: {}", client_key, ex.what());
        }
    } else if (cs.ability_sync && cs.bot) {
        cs.active_ability_items[trigger.ability_id] = ++cs.ability_item_id;
    }
    {
        std::optional<double> cooldown;
        if (const auto owed = cs.cooldowns.find(cooldown_key(cs, trigger.ability_id)); owed != cs.cooldowns.end())
            cooldown = owed->second.seconds;
        cs.current_use.admitted = true;
        cs.current_use.traced = true;
        spdlog::info("{}", aoc::net::use_line({state.identity.name, trigger.client_instance_id,
                                               ability_catalog().label(trigger.ability_id), std::nullopt, "",
                                               cs.current_use.cost, cooldown}));
        aoc::net::ActorEvent cast;
        cast.actor = state.identity.name;
        cast.kind = "cast";
        cast.ability = ability_catalog().label(trigger.ability_id);
        cast.use = static_cast<long long>(trigger.client_instance_id);
        events_.record(std::move(cast));
        aoc::net::CastFacts cast_facts;
        cast_facts.use = static_cast<long long>(trigger.client_instance_id);
        cast_facts.client_key = client_key;
        cast_facts.actor = state.identity.name;
        cast_facts.weapon = cs.weapon_skill_line;
        cast_facts.ability = ability_catalog().label(trigger.ability_id);
        cast_facts.combo_step = trigger.animation_index;
        cast_facts.cost = cs.current_use.cost;
        aoc::net::CombatLog::instance().emit(aoc::net::cast_event(cast_facts));
    }
    constexpr int kApplyKey = 1; // Cleric_FlashCure.AnimMontages[0].HitKeys in CacheDB CL439850
    const auto* landing = damage_catalog().help_landing(trigger.ability_id, kApplyKey, 0);
    const auto helped = landing
        ? selected_friendly_target(cs, client_key, trigger.ability_id, landing->hit_id)
        : std::nullopt;
    ClientState::PendingHit hit{std::chrono::steady_clock::now(),
        helped ? helped->actor : character_actor(client_key),
        trigger.ability_id, 0, 0, 1, kApplyKey, 0, false};
    hit.instance = trigger.client_instance_id;
    hit.animation = trigger.animation_index;
    hit.on_self = true;
    hit.admitted_instant = true;
    if (helped) {
        hit.helped = true;
        if (const auto generation = companion_effect_generation(helped->actor))
            hit.pet_generation = generation;
    }
    land_hit(cs, addr, client_key, state, hit);
    end_ability(cs, addr, client_key, trigger.ability_id);
    send_client_end_ability(cs, addr, client_key, trigger.client_instance_id);
    cs.refusals.clear();
}

void GameServer::dispatch_simultaneous_sprint(ClientState& cs, const sockaddr_in& addr,
    const std::string& client_key, const aoc::world::CharacterSnapshot& state,
    const aoc::abilities::AbilityDefinition& definition,
    const aoc::protocol::emit::AbilityTrigger& trigger) {
    // CacheDB CL439850 General_Sprint: held drain with no montage, no hits and
    // no cooldown. Keeping its lifecycle on active_ability_items + drains +
    // held_effects (never last_trigger_*, holding or animation_free_at) lets
    // Sprint start or stop during casts/holds and lets casts start during Sprint.
    end_ability(cs, addr, client_key, trigger.ability_id);
    if (cs.ability_sync && !cs.bot) {
        aoc::protocol::emit::ActiveAbility item;
        item.ability_id = trigger.ability_id;
        item.server_instance_id = ++cs.ability_item_id;
        item.instigator = pawn_reference(client_key);
        item.animation_counter = ++cs.animation_counter;
        try {
            const auto block = aoc::protocol::emit::ActiveAbilityCodec::active_ability(
                ability_component_guid(client_key), ++cs.ability_array_key, item.server_instance_id, item);
            if (send_reliable_blocks(cs, addr, client_key, kPawnChannel, block))
                cs.active_ability_items[trigger.ability_id] = item.server_instance_id;
        } catch (const std::exception& ex) {
            spdlog::warn("[Combat] Sprint confirmation for {} not built: {}", client_key, ex.what());
        }
    } else if (cs.ability_sync && cs.bot) {
        cs.active_ability_items[trigger.ability_id] = ++cs.ability_item_id;
    }
    start_drain(cs, client_key, state, definition, trigger.client_instance_id);
    {
        cs.current_use.admitted = true;
        cs.current_use.traced = true;
        spdlog::info("{}", aoc::net::use_line({state.identity.name, trigger.client_instance_id,
                                               ability_catalog().label(trigger.ability_id), std::nullopt, "",
                                               cs.current_use.cost, std::nullopt}));
        aoc::net::ActorEvent cast;
        cast.actor = state.identity.name;
        cast.kind = "cast";
        cast.ability = ability_catalog().label(trigger.ability_id);
        cast.use = static_cast<long long>(trigger.client_instance_id);
        events_.record(std::move(cast));
        aoc::net::CastFacts cast_facts;
        cast_facts.use = static_cast<long long>(trigger.client_instance_id);
        cast_facts.client_key = client_key;
        cast_facts.actor = state.identity.name;
        cast_facts.weapon = cs.weapon_skill_line;
        cast_facts.ability = ability_catalog().label(trigger.ability_id);
        cast_facts.combo_step = trigger.animation_index;
        cast_facts.cost = cs.current_use.cost;
        aoc::net::CombatLog::instance().emit(aoc::net::cast_event(cast_facts));
    }
    apply_ability_effects(cs, addr, client_key, state, trigger.ability_id, trigger.animation_index);
    replicate_stealth(cs, addr, client_key);
    cs.refusals.clear();
}

void GameServer::dispatch_concurrent_emote_use(ClientState& cs, const sockaddr_in& addr,
    const std::string& client_key, const aoc::world::CharacterSnapshot& state,
    const aoc::abilities::AbilityDefinition& definition,
    const aoc::protocol::emit::AbilityTrigger& trigger) {
    // Retail CanUseAbility (protocol-ref, UAnimMontage::GetGroupName
    // protocol-ref) isolates EmoteGroup (e.g. Bard_Misc_Flourish) from DefaultGroup
    // and SongGroup: pressing Flourish during a dance or story must never overwrite
    // `last_trigger_*`, cancel the foreground cast, or emit ClientEndAbility for it.
    const auto now = std::chrono::steady_clock::now();
    aoc::abilities::AnimationState emote_anim{};
    if (cs.emote_use) emote_anim = {cs.emote_use->started, cs.emote_use->free_at};
    const auto verdict = aoc::abilities::admit(emote_anim, now);
    if (!verdict.accepted) {
        end_refused_trigger(cs, addr, client_key, trigger.client_instance_id);
        return;
    }
    const auto start_at = verdict.start;
    if (verdict.queued)
        spdlog::info("[Combat] {} is still playing an emote ability; {} starts {:.0f} ms late",
                     state.identity.name, definition.name,
                     std::chrono::duration<double>(start_at - now).count() * 1000.0);

    // End only a prior EmoteGroup use; never touch DefaultGroup or SongGroup.
    if (cs.emote_use) {
        const auto prior = *cs.emote_use;
        end_ability(cs, addr, client_key, prior.ability);
        send_client_end_ability(cs, addr, client_key, prior.instance);
    }

    // Save/restore foreground slot fields read by scheduling helpers (`cast_speed_stat`,
    // `replicate_cooldown`, `remember_use`, `strike_self`, `queue_self_extras`, `queue_hit`)
    // so any running DefaultGroup dance/cast stays completely untouched.
    struct ForegroundSlotGuard {
        ClientState& cs;
        uint64_t last_trigger_ability;
        int32_t last_trigger_instance;
        int32_t last_trigger_animation;
        bool last_trigger_live;
        std::chrono::steady_clock::time_point ability_start;
        std::chrono::steady_clock::time_point animation_free_at;
        uint64_t use_ability;
        double use_speed;
        ~ForegroundSlotGuard() {
            cs.last_trigger_ability = last_trigger_ability;
            cs.last_trigger_instance = last_trigger_instance;
            cs.last_trigger_animation = last_trigger_animation;
            cs.last_trigger_live = last_trigger_live;
            cs.ability_start = ability_start;
            cs.animation_free_at = animation_free_at;
            cs.use_ability = use_ability;
            cs.use_speed = use_speed;
        }
    } guard{cs, cs.last_trigger_ability, cs.last_trigger_instance, cs.last_trigger_animation,
            cs.last_trigger_live, cs.ability_start, cs.animation_free_at,
            cs.use_ability, cs.use_speed};

    cs.use_ability = 0;
    const double emote_speed = cast_speed_stat(client_key, &definition);
    cs.use_ability = definition.id;
    cs.use_speed = emote_speed;

    const double playing = animation_seconds(client_key, &definition, trigger.animation_index);
    const auto free_at = playing > 0.0
        ? start_at + std::chrono::milliseconds(static_cast<int>(std::lround(playing * 1000.0)))
        : start_at;

    static constexpr auto kEndGrace = std::chrono::milliseconds(250);
    const auto* record = timing_catalog().find(definition.name);
    const double rate = montage_speed(client_key, &definition, trigger.animation_index);
    const double resume = cast_sections().resume_at(definition.name, trigger.animation_index);
    auto end_at = record && record->ends_at_length(trigger.animation_index)
        ? start_at + std::chrono::milliseconds(static_cast<int>(std::lround(
              record->at_wall(record->length, rate, resume) * 1000.0)))
        : free_at + kEndGrace;
    if (record) {
        const auto step = record->for_step(trigger.animation_index);
        if (step.cast_end > step.gate()) {
            const auto cast_over = start_at + std::chrono::milliseconds(static_cast<int>(std::lround(
                record->at_wall(step.cast_end, rate, resume) * 1000.0)));
            end_at = std::max(end_at, cast_over);
        }
        const auto tail = aoc::abilities::AbilityMontageTailPolicy::extra_tail_after_gate(
            *record, trigger.animation_index, rate);
        if (tail > std::chrono::milliseconds::zero())
            end_at = std::max(end_at, free_at + tail);
    }

    cs.last_trigger_ability = trigger.ability_id;
    cs.last_trigger_instance = trigger.client_instance_id;
    cs.last_trigger_animation = trigger.animation_index;
    cs.ability_start = start_at;
    cs.animation_free_at = free_at;

    if (telemetry_.on(aoc::telemetry::Family::Actions)) telemetry_ability(cs, trigger.ability_id, trigger.client_instance_id, 0);
    prune_hit_tallies(cs);
    cs.hit_tallies.try_emplace({trigger.ability_id, trigger.client_instance_id});
    cs.sweep_clock.restart(trigger.ability_id);

    // Confirm on ActiveAbility with EmoteGroup without clobbering `cs.last_confirm_*`
    // (which belong to the foreground DefaultGroup cast).
    if (cs.ability_sync) {
        end_ability(cs, addr, client_key, trigger.ability_id);
        aoc::protocol::emit::ActiveAbility item;
        item.ability_id = trigger.ability_id;
        item.server_instance_id = ++cs.ability_item_id;
        item.instigator = pawn_reference(client_key);
        item.animation_counter = ++cs.animation_counter;
        item.cast_duration = cast_duration_for(client_key, &definition, trigger.animation_index);
        item.montage_group = aoc::abilities::montage_group_of(&definition);
        if (emote_speed > 0.0) item.play_rate = static_cast<float>(emote_speed);
        if (cs.bot) {
            cs.active_ability_items[trigger.ability_id] = item.server_instance_id;
            remote_players_.cast_started(clients_, cs.char_id, definition.name,
                                         trigger.animation_index, item, aimed_actor(cs));
        } else {
            const auto montage = montage_reference(cs, addr, client_key,
                cast_sections().montage(definition.name, trigger.animation_index));
            item.montage = montage;
            if (aoc::net::CastCommand::made_by_server(trigger.client_instance_id))
                item = aoc::net::ServerCasts::started(item, montage);
            const uint32_t key = ++cs.ability_array_key;
            try {
                const auto block = aoc::protocol::emit::ActiveAbilityCodec::active_ability(
                    ability_component_guid(client_key), key, item.server_instance_id, item);
                aoc::net::WireJournal::instance().record("confirm", block.data(), block.bit_pos());
                if (send_reliable_blocks(cs, addr, client_key, kPawnChannel, block)) {
                    cs.active_ability_items[trigger.ability_id] = item.server_instance_id;
                    if (!item.branch_predicted)
                        cs.server_casts.remember(trigger.ability_id, item.server_instance_id, item);
                    remote_players_.cast_started(clients_, cs.char_id, definition.name,
                                                 trigger.animation_index, item, aimed_actor(cs));
                    spdlog::info("[Combat] EmoteGroup ability {:#x} ({}) confirmed to {} as instance {} (key {}), "
                                 "montage {:#x}", trigger.ability_id, definition.name, client_key,
                                 item.server_instance_id, key, item.montage.object_id);
                } else {
                    spdlog::warn("[Combat] EmoteGroup confirmation for {} could not be sent", client_key);
                }
            } catch (const std::exception& ex) {
                spdlog::warn("[Combat] EmoteGroup confirmation for {} not built: {}", client_key, ex.what());
            }
        }
    }

    const auto charges = defers_effect_consumption(&definition) ? 0
        : replicate_cooldown(cs, addr, client_key, state, trigger.ability_id);
    if (!cs.held_cooldown_cuts.empty()) apply_held_cooldown_cuts(cs, client_key, trigger.ability_id);
    remember_use(cs, client_key, definition, trigger, charges);

    {
        std::optional<double> cooldown;
        if (const auto owed = cs.cooldowns.find(cooldown_key(cs, trigger.ability_id)); owed != cs.cooldowns.end())
            cooldown = owed->second.seconds;
        cs.current_use.admitted = true;
        cs.current_use.traced = true;
        spdlog::info("{}", aoc::net::use_line({state.identity.name, trigger.client_instance_id,
                                               definition.name, std::nullopt, "",
                                               cs.current_use.cost, cooldown}));
        aoc::net::ActorEvent cast;
        cast.actor = state.identity.name;
        cast.kind = "cast";
        cast.ability = definition.name;
        cast.use = static_cast<long long>(trigger.client_instance_id);
        events_.record(std::move(cast));
        aoc::net::CastFacts cast_facts;
        cast_facts.use = static_cast<long long>(trigger.client_instance_id);
        cast_facts.client_key = client_key;
        cast_facts.actor = state.identity.name;
        cast_facts.weapon = cs.weapon_skill_line;
        cast_facts.ability = definition.name;
        cast_facts.combo_step = trigger.animation_index;
        cast_facts.cost = cs.current_use.cost;
        aoc::net::CombatLog::instance().emit(aoc::net::cast_event(cast_facts));
    }

    apply_ability_effects(cs, addr, client_key, state, trigger.ability_id, trigger.animation_index);
    if (auto* receipt = aoc::abilities::receipt_of(cs.use_receipts, trigger.ability_id,
                                                   trigger.client_instance_id);
        receipt && receipt->instance == trigger.client_instance_id) {
        receipt->put_on = std::move(cs.use_put_on);
        receipt->renewed = cs.use_renewed;
        receipt->reacted = cs.use_reacted;
    }
    cs.use_put_on.clear();
    apply_combo_flags(cs, addr, client_key, state, trigger.ability_id);
    spend_combo_flags(cs, addr, client_key, state, trigger.ability_id);
    replicate_stealth(cs, addr, client_key);

    if (!cs.toggle_switched_off) {
        strike_self(cs, client_key, state, trigger.ability_id, trigger.animation_index);
        queue_self_extras(cs, client_key, trigger.ability_id, trigger.animation_index);
    }

    cs.emote_use = ClientState::EmoteUse{
        trigger.ability_id, trigger.client_instance_id, start_at, free_at, end_at
    };
    cs.refusals.clear();
}

bool GameServer::strike_self(ClientState& cs, const std::string& client_key,
                 const aoc::world::CharacterSnapshot& state, uint64_t ability_id,
                 int32_t animation_index) {
    const auto* definition = ability_catalog().find(ability_id);
    if (!definition) return false;
    auto impacts = self_impacts(client_key, *definition, animation_index);
    const bool untimed = impacts.empty();
    if (untimed) impacts.push_back({0.0f, 0});
    const auto now = cs.ability_start.time_since_epoch().count() ? cs.ability_start
                                                                 : std::chrono::steady_clock::now();
    if (definition->name == "Summoner_SoulFlare") {
        if (!cs.active_pet || !cs.position_current || cs.active_pet->pools.health <= 0) return false;
        const auto& pet = *cs.active_pet;
        const auto generation = pet_effects_.generation(pet.actor.ObjectId);
        const auto* root = effect_records().hit("Summoner_SoulFlare");
        if (!generation || !root || root->targets != aoc::world::affected_target::kAlly) return false;
        const auto& at = *cs.position_current;
        const auto distance = std::hypot(pet.where[0] - at[0], pet.where[1] - at[1], pet.where[2] - at[2]);
        const auto arrivals = self_impacts(client_key, *definition, animation_index, distance);
        int queued = 0;
        for (size_t shot = 0; shot < arrivals.size(); ++shot) {
            const auto& arrival = arrivals[shot];
            // projectile_landing selects enemy damage; this carried root
            // is the recorded Ally/effect-only hit on the vessel.
            const auto carried = damage_catalog().projectile_hits(ability_id, arrival.projectile);
            const bool carries_root = arrival.projectile && std::any_of(carried.begin(), carried.end(),
                [&](const auto* hit) { return hit->hit_id == root->id; });
            if (!carries_root
                && aoc::abilities::hit_record_id_for(ability_id, arrival.key, ability_hits()) != root->id) continue;
            auto& landed = queue_hit(cs, ability_id, pet.actor.ObjectId, arrivals, shot, arrival.key, arrival.projectile, 0,
                                     true, false, root->id, now);
            landed.on_self = landed.helped = true;
            landed.pet_generation = generation;
            ++queued;
        }
        return queued > 0;
    }
    const auto* admitted = aoc::abilities::admitted_use_choice(
        cs.pending_use_choice, cs.use_receipts, ability_id, cs.last_trigger_instance);
    const bool uses_admitted_choice = admitted != nullptr;
    const bool admitted_unit = admitted && admitted->recipient
        && targeting_catalog().aim_mode(ability_id) == "unit"
        && targeting_catalog().target_requirement(ability_id) == "Always";
    const auto frozen = aoc::abilities::admitted_hit_target(admitted, character_actor(client_key), admitted_unit);
    const auto recipient = admitted_unit ? admitted_hit_recipient(cs, client_key, ability_id, cs.last_trigger_instance)
                                     : std::nullopt;
    if (admitted_unit && (!frozen || !recipient)) return false;
    if (const auto* instant = uses_admitted_choice ? aoc::abilities::instant_montage(admitted) : nullptr) {
        if (!frozen || !effect_world_.alive(frozen->actor)) return false;
        const bool enemy_only = !instant->hit_keys.empty()
            && std::all_of(instant->hit_keys.begin(), instant->hit_keys.end(), [&](int key) {
                const auto* record = effect_records().hit_by_id(
                    aoc::abilities::hit_record_id_for(ability_id, key, ability_hits()));
                return record && record->targets == aoc::world::affected_target::kEnemy;
            });
        if (enemy_only && recipient && !recipient->candidate.is_source) {
            // The enemy pipeline already lands projectile marks and their recursive self costs.
            return (recipient->candidate.permissions & aoc::world::combat_action::kHarm)
                && strike_active_target(cs, cs.addr, client_key, state, ability_id, animation_index);
        }
        int queued = 0;
        for (const auto key : instant->hit_keys) {
            const auto id = aoc::abilities::hit_record_id_for(ability_id, key, ability_hits());
            const auto* record = effect_records().hit_by_id(id);
            if (!record) continue;
            ClientState::PendingHit hit{now, frozen->actor, ability_id, 0, queued,
                static_cast<int>(instant->hit_keys.size()), key, 0, false};
            hit.animation = animation_index;
            hit.instance = cs.last_trigger_instance;
            if (ability_id == cs.last_trigger_ability) hit.pvp_attack_intent = cs.pvp_attack_intent;
            hit.on_self = true;
            hit.helped = frozen->actor != character_actor(client_key);
            hit.extra_hit = id;
            hit.pet_generation = frozen->pet_generation;
            hit.admitted_instant = true;
            cs.pending_hits.push_back(std::move(hit));
            ++queued;
        }
        return queued > 0;
    }
    int queued = 0, helped_landings = 0;
    // The player the caster has selected, asked once, for the first step
    // with a landing that helps allies (`selected_player`): such a landing
    // goes to them instead of the caster. A heal pressed with another
    // player selected heals that player; with nobody, or a creature, the
    // caster, as before.
    std::optional<ZonePlayer> helped;
    bool helped_asked = admitted_unit;
    if (recipient && !recipient->candidate.is_source) {
        const auto character = character_effects_.character_of(recipient->actor);
        const auto pet_owner = pet_owner_of(recipient->actor);
        const auto owner = character ? caster_of(*character) : pet_owner;
        const auto* npc = npc_combat().find(recipient->actor);
        helped = ZonePlayer{owner.value_or(npc ? npc->id : std::string{}), character.value_or(std::string{}),
            recipient->actor, recipient->at[0], recipient->at[1], recipient->at[2]};
    }
    std::vector<aoc::abilities::AbilityEvent> helped_impacts;
    for (size_t shot = 0; shot < impacts.size(); ++shot) {
        // A key that gates a recursion onto the enemy is queued once, by
        // `queue_self_extras` (`self_recursions`), whichever path the use
        // took: landing it again here, through the ability's own Self
        // hit, is `Tank_TremoringBellow`'s StompPackage a second time --
        // its own effects rolled twice and its recursion walked twice --
        // whenever `strike_active_target` never ran at all (no active
        // target locked) and so never reached `self_recursions` of its
        // own to hold this shot's own key back.
        const auto gates = self_recursions(ability_id, impacts[shot]);
        if (std::any_of(gates.begin(), gates.end(),
                        [&](const auto& gate) { return gate.key == impacts[shot].key; }))
            continue;
        auto targeting_key = impacts[shot].targeting ? impacts[shot].targeting : impacts[shot].key;
        // Ordinary montage arrivals retain the launch key but do not copy its notify's targeting key.
        if (!impacts[shot].targeting)
            if (const auto* timing = timing_catalog().find(definition->name))
                if (const auto notify = aoc::combat::notify_targeting_key(*timing, animation_index,
                        impacts[shot].key, impacts[shot].montage, impacts[shot].projectile); notify && *notify)
                    targeting_key = *notify;
        // A key aimed through `Default_TargetPet*` is the pet's alone
        // (abilities/pet_landings.h), and the pet paths land it there
        // (`handle_pet_buff_use`, `handle_vessel_use`). Asked of the
        // selection here, Reconstruct's Ally hit put its healing buff on
        // whatever friendly creature was selected: a huntable Anvilhorn Ram,
        // whose HuntingCreature alignment is Friendly to Player (#1362).
        // Checking the notify's resolved targeting_key too stops General_Rest
        // (hit key 1 = Summoner_Pet_Rest_Hit, targeting_key 2 = Default_TargetPet)
        // from applying an infinite General_Rest onto any selected friendly player.
        if (aoc::abilities::aimed_at_pet(ability_hits().targeting_of(ability_id, impacts[shot].key)) ||
            aoc::abilities::aimed_at_pet(ability_hits().targeting_of(ability_id, targeting_key)))
            continue;
        // A key that only launches a projectile lands what the projectile
        // lands: Hymn's Mana (`launched_landing_key`), on a friend as on the
        // caster. Asked before any landing: the launch key has a row of its
        // own (`add_ability_hits`) and it carries nothing (#495, #265).
        auto key = impacts[shot].key;
        if (const auto landed = aoc::abilities::launched_landing_key(ability_id, key, ability_hits(),
                                                                     effect_records()))
            key = landed;
        const auto* landing = damage_catalog().help_landing(ability_id, key, impacts[shot].projectile);
        // One target's landing only: a key whose targeting is an area
        // around the caster (Serenade AOE's cone, a dance) stays the
        // caster's, and `share_with_allies` reaches everyone in it, the
        // selected player among them.
        if (landing && targeting_catalog().volumes_named(ability_hits().targeting_of(ability_id, targeting_key)))
            landing = nullptr;
        if (landing && !helped_asked) {
            helped_asked = true;
            const auto* record = effect_records().hit_by_id(landing->hit_id);
            helped = record && !record->resurrect.empty()
                ? selected_dead_player(cs, client_key, ability_id)
                : selected_friendly_target(cs, client_key, ability_id, landing->hit_id);
            if (helped && cs.position_current) {
                const auto& at = *cs.position_current;
                const double distance = std::hypot(helped->x - at[0], helped->y - at[1], helped->z - at[2]);
                helped_impacts = self_impacts(client_key, *definition, animation_index, distance);
            }
        }
        const bool helps = landing && helped;
        if (!helps) {
            // A montage with no hit notify (`{0, 0}` above) lands the ability's
            // first Self row unless that only takes off an effect of the
            // ability's own: `Tank_Deflect_RemoveBuff` took `Tank_Reflect` off
            // 6 ms after the cast (`untimed_self_landing`).
            landing = untimed && !key
                ? aoc::abilities::untimed_self_landing(ability_id, effect_records(), ability_effect_catalog(),
                                                       damage_catalog())
                : damage_catalog().self_landing(ability_id, key, impacts[shot].projectile);
        }
        if (!landing) {
            // Cleric_BlessWeapon (and Barrier) is an effects-only Self+Ally
            // buff. It has no damage row, so help_landing never sees it, and
            // the Bard-pinned effects-only path refuses an Ally half because
            // that path cannot know the friend. This is the Cleric pass: the
            // selected friend gets it, or the caster when the selection is a
            // hostile, dead, or out of reach.
            {
                const int notify_key = impacts[shot].key;
                if (const auto id = aoc::abilities::hit_record_id_for(
                        ability_id, notify_key, ability_hits())) {
                    if (const auto* record = effect_records().hit_by_id(id)) {
                        const auto& targeting_name = ability_hits().targeting_of(ability_id, targeting_key);
                        const auto* volumes = targeting_name.empty()
                            ? nullptr
                            : targeting_catalog().volumes_named(targeting_name);
                        if (aoc::abilities::friendly_lockon_buff(
                                                        record->targets, !record->effects.empty(),
                                                        volumes != nullptr)) {
                            if (admitted_unit && !helped && !(record->targets & aoc::world::affected_target::kSelf)) continue;
                            if (!helped_asked) {
                                helped_asked = true;
                                helped = selected_friendly_target(cs, client_key, ability_id, id);
                            }
                            if (!helped && !(record->targets & aoc::world::affected_target::kSelf)) continue;
                            ClientState::PendingHit self{now + std::chrono::milliseconds(
                                                             static_cast<int>(std::lround(impacts[shot].at * 1000.0))),
                                                         character_actor(client_key), ability_id, 0,
                                                         static_cast<int>(shot), static_cast<int>(impacts.size()),
                                                         notify_key, impacts[shot].at, false};
                            self.montage = impacts[shot].montage;
                            self.projectile = impacts[shot].projectile;
                            self.animation = animation_index;
                            self.on_self = true;
                            self.extra_hit = id;
                            self.instance = cs.last_trigger_instance;
                            if (ability_id == cs.last_trigger_ability) self.pvp_attack_intent = cs.pvp_attack_intent;
                            self.admitted_instant = frozen && frozen->instant;
                            if (helped) {
                                self.target = helped->actor;
                                self.helped = true;
                                if (admitted_unit) self.pet_generation = frozen->pet_generation;
                                else if (const auto generation = companion_effect_generation(helped->actor))
                                    self.pet_generation = generation;
                                ++helped_landings;
                            }
                            cs.pending_hits.push_back(self);
                            ++queued;
                            continue;
                        }
                    }
                }
            }
            continue;
        }
        if (!helps && definition->name == "Cleric_EssenceInfusion")
            if (const auto* cancel = toggle_off_hit(ability_id, *landing, character_actor(client_key))) {
                landing = cancel;
                key = cancel->key;
            }
        // A selected player's projectile travels to that player. Mend's
        // homing keys have speeds of 1250..2000 cm/s (projectile-speeds.json),
        // so using the caster's zero-distance schedule healed at launch.
        const auto travelled = helps
            ? std::find_if(helped_impacts.begin(), helped_impacts.end(), [&](const auto& one) {
                return one.key == impacts[shot].key && one.projectile == impacts[shot].projectile
                    && one.montage == impacts[shot].montage;
              })
            : helped_impacts.end();
        // Flight can reorder a launch past another point notify. Match the
        // notify identity, rather than substituting another event by index.
        const auto& arrival = travelled != helped_impacts.end() ? *travelled : impacts[shot];
        ClientState::PendingHit self{now + std::chrono::milliseconds(
                                         static_cast<int>(std::lround(arrival.at * 1000.0))),
                                     character_actor(client_key), ability_id, 0, static_cast<int>(shot),
                                     static_cast<int>(impacts.size()), key,
                                     arrival.at, false};
        self.montage = arrival.montage;
        self.projectile = arrival.projectile;
        self.animation = animation_index;
        self.on_self = true;
        self.admitted_instant = frozen && frozen->instant;
        if (definition->held) {
            const auto resume = cast_sections().resume_at(definition->name, animation_index);
            const auto* timing = timing_catalog().find(definition->name);
            const bool flies = timing && !timing->for_step(animation_index).fires.empty();
            self.awaits_branch = !flies && resume > 0 && arrival.montage >= resume;
        }
        if (helps) {
            self.target = helped->actor;
            self.helped = true;
            if (admitted_unit) self.pet_generation = frozen->pet_generation;
            else if (const auto generation = companion_effect_generation(helped->actor)) self.pet_generation = generation;
            if (const auto* record = effect_records().hit_by_id(landing->hit_id);
                record && !record->resurrect.empty()) {
                self.resurrection = resurrection_relay_.player(helped->key);
                if (!self.resurrection || !self.resurrection->dead || self.resurrection->respawning) continue;
            }
            ++helped_landings;
        }
        self.instance = cs.last_trigger_instance;
        if (ability_id == cs.last_trigger_ability) self.pvp_attack_intent = cs.pvp_attack_intent;
        cs.pending_hits.push_back(self);
        ++queued;
    }
    if (helped_landings) {
        const auto other = character_states_.snapshot(helped->key);
        spdlog::info("[Combat] {} casts {} on {}: {} landing(s) for the player they help",
                     state.identity.name, definition->name, other ? other->identity.name : helped->key,
                     helped_landings);
    }
    if (queued > helped_landings)
        spdlog::info("[Combat] {} casts {} on themself: {} landing(s), the first {:.2f}s in",
                     state.identity.name, definition->name, queued - helped_landings, impacts.front().at);
    return queued > 0;
}

std::set<uint64_t> GameServer::self_landing_effects(const std::string& client_key,
                                        const aoc::abilities::AbilityDefinition& definition,
                                        int32_t animation_index) {
    std::set<uint64_t> out;
    if (const auto* instant = instant_use_choice(client_key, definition)) {
        for (const auto key : instant->hit_keys)
            if (const auto* record = effect_records().hit_by_id(
                    aoc::abilities::hit_record_id_for(definition.id, key, ability_hits()));
                record && (record->targets & aoc::world::affected_target::kSelf))
                for (const auto& applied : record->effects)
                    if (applied.effect_id) out.insert(applied.effect_id);
        return out;
    }
    auto impacts = self_impacts(client_key, definition, animation_index);
    if (impacts.empty()) impacts.push_back({0.0f, 0});
    for (const auto& impact : impacts) {
        const auto gates = self_recursions(definition.id, impact);
        if (std::any_of(gates.begin(), gates.end(), [&](const auto& gate) { return gate.key == impact.key; }))
            continue;
        const auto* landing = damage_catalog().self_landing(definition.id, impact.key, impact.projectile);
        if (!landing) continue;
        if (const auto* record = effect_records().hit_by_id(landing->hit_id))
            for (const auto& applied : record->effects)
                if (applied.effect_id) out.insert(applied.effect_id);
    }
    return out;
}

std::vector<aoc::abilities::AbilityEvent> GameServer::self_impacts(const std::string& client_key,
                                                       const aoc::abilities::AbilityDefinition& definition,
                                                       int32_t animation_index, double distance_cm) {
    if (const auto* instant = instant_use_choice(client_key, definition)) {
        std::vector<aoc::abilities::AbilityEvent> impacts;
        for (const auto key : instant->hit_keys) {
            aoc::abilities::AbilityEvent impact{0, key, 0};
            impact.targeting = instant->targeting_key;
            impacts.push_back(std::move(impact));
        }
        return impacts;
    }
    const auto* record = timing_catalog().find(definition.name);
    // A Bard ability with no montage at all still lands its self keys,
    // at once (`Bard_Misc_Fortissimo`, abilities/notify_hits.h
    // `untimed_self_keys`). Essence Infusion also has no montage: its only
    // Default_Self mapping is key 1, not its Cancel/Expire keys 2/3
    // (ability-hits.json:16693). A second press selects Cancel in strike_self.
    if (!record)
        return definition.class_name == "Bard" || definition.name == "Cleric_EssenceInfusion"
            ? aoc::abilities::untimed_self_keys(definition.id, ability_hits())
            : std::vector<aoc::abilities::AbilityEvent>{};
    // A throwing montage lands a Self key beside its launches when the press
    // leaves that key's effect to it: Snipe's Hasting at its 3.02 s notify (#1765).
    const auto takes_press_effect = [&](int key) {
        return aoc::abilities::self_key_takes_press_effect(definition.id, key, ability_hits(), effect_records(),
                                                           ability_effect_catalog());
    };
    return record->for_step(animation_index)
        .arrivals(distance_cm, montage_speed(client_key, &definition, animation_index),
                  cast_sections().resume_at(definition.name, animation_index), {}, {}, takes_press_effect);
}

bool GameServer::extra_passes(const ClientState::PendingHit& hit, uint64_t record_id,
                  const std::optional<aoc::world::CharacterSnapshot>& state,
                  bool on_self, const std::string& whom, std::optional<uint64_t> actor) {
    const auto* record = effect_records().hit_by_id(record_id);
    if (!record || !state) return false;
    if (record->requirement.empty()) return true;
    auto use = effects().use_of(*state, hit.charge, on_self);
    use.pvp_force = hit.pvp_force;
    const auto result = requirement_result(record->name, record->requirement, actor.value_or(hit.target),
                                           aoc::world::EffectClock::now(), &use);
    if (result && *result) return true;
    // `nullopt` is a requirement `requirement_result` could not evaluate,
    // already warned once there; a clean `false` still gets its own line.
    if (result) spdlog::debug("[Combat] {} does not land on {}: its requirement", record->name, whom);
    return false;
}

void GameServer::queue_self_extras(ClientState& cs, const std::string& client_key, uint64_t ability_id,
                       int32_t animation_index) {
    const auto* definition = ability_catalog().find(ability_id);
    if (!definition) return;
    const auto impacts = self_impacts(client_key, *definition, animation_index);
    const auto now = cs.ability_start.time_since_epoch().count() ? cs.ability_start
                                                                 : std::chrono::steady_clock::now();
    const auto caster = character_actor(client_key);
    const auto* admitted = aoc::abilities::admitted_use_choice(
        cs.pending_use_choice, cs.use_receipts, ability_id, cs.last_trigger_instance);
    const bool admitted_unit = admitted && admitted->recipient
        && targeting_catalog().aim_mode(ability_id) == "unit"
        && targeting_catalog().target_requirement(ability_id) == "Always";
    const auto frozen = aoc::abilities::admitted_hit_target(admitted, caster, admitted_unit);
    const auto recipient = admitted_unit ? admitted_hit_recipient(cs, client_key, ability_id, cs.last_trigger_instance)
                                        : std::nullopt;
    for (size_t shot = 0; shot < impacts.size(); ++shot) {
        for (const auto& extra : aoc::abilities::self_extras(ability_id, impacts[shot], ability_hits(),
                                                             effect_records(), damage_catalog())) {
            auto target = caster;
            std::optional<uint64_t> generation;
            const auto targeting = ability_hits().targeting_of(ability_id,
                impacts[shot].targeting ? impacts[shot].targeting : impacts[shot].key);
            if (aoc::abilities::friendly_lockon_buff(extra.record->targets, !extra.record->effects.empty(),
                    targeting_catalog().volumes_named(targeting) != nullptr)) {
                if (admitted_unit) {
                    if (!frozen || !recipient
                        || !friendly_recipient(*definition, *extra.record, recipient->candidate, recipient->actor)) continue;
                    target = frozen->actor;
                    generation = frozen->pet_generation;
                } else if (const auto helped = selected_friendly_target(cs, client_key, ability_id, extra.record->id)) {
                    target = helped->actor;
                    generation = companion_effect_generation(target);
                }
            }
            auto& queued = queue_hit(cs, ability_id, target, impacts, shot, extra.key, 0, 0, true,
                                     false, extra.record->id, now);
            queued.on_self = true;
            queued.helped = target != caster;
            queued.pet_generation = generation;
        }
        // The notify's own key, when it lands nothing but effects on the
        // caster (`Mage_Illuminate`'s Spawn hit) -- queued the same way as
        // the extras above, `ability_effect_already_applies` asked per
        // effect so a Story's key 1 (its own effect the press already
        // grants) stays refused while its key 2 (a different id, the
        // note) and Flourish's key 1 (both entries carry no stat_mods, so
        // the press never grants either) are admitted (abilities/notify_hits.h).
        // The record and existing landing guards apply to every player class.
        if (aoc::abilities::is_player_own_ability(definition->class_name, definition->name)
            && aoc::abilities::self_key_lands_effects_only(
                ability_id, impacts[shot], ability_hits(), effect_records(), damage_catalog(),
                [this, ability_id](uint64_t effect_id) {
                    return ability_effect_already_applies(ability_id, effect_id);
                })) {
            const auto id = aoc::abilities::hit_record_id_for(ability_id, impacts[shot].key, ability_hits());
            queue_hit(cs, ability_id, character_actor(client_key), impacts, shot, impacts[shot].key, 0, 0,
                      true, false, id, now).on_self = true;
        }
        // The notify's own key, when it fires nothing but a `removes` on
        // the caster (`Bard_Saga`'s key 1, `Bard_Saga_ConsumeThemes`) --
        // queued the same way as the effects-only block above, so the
        // engine's own `remove_after_hit` (effect_engine.h) takes the
        // Bard's notes off once the Saga's own damage keys have landed
        // (abilities/notify_hits.h, `self_key_lands_removes_only`).
        // Existing Self landings retain ownership of the same key.
        if (aoc::abilities::is_player_own_ability(definition->class_name, definition->name)
            && aoc::abilities::self_key_lands_removes_only(ability_id, impacts[shot], ability_hits(),
                                                            effect_records(), damage_catalog())) {
            const auto id = aoc::abilities::hit_record_id_for(ability_id, impacts[shot].key, ability_hits());
            queue_hit(cs, ability_id, character_actor(client_key), impacts, shot, impacts[shot].key, 0, 0,
                      true, false, id, now).on_self = true;
        }
        // The notify's own key, when its area is around the caster and its
        // record takes self and allies alike (`Bard_Dance_Nimble`'s
        // LingerTick: Nimble + Pep on the dancer; abilities/notify_hits.h,
        // `self_key_lands_area_effects`). Existing Self landings stay disjoint.
        if (aoc::abilities::is_player_own_ability(definition->class_name, definition->name)
            && [&] {
                   const auto is_area = [this](const std::string& name) {
                       return targeting_catalog().volumes_named(name) != nullptr;
                   };
                   return aoc::abilities::self_key_lands_area_effects(
                              ability_id, impacts[shot], ability_hits(), effect_records(), damage_catalog(), is_area)
                       || aoc::abilities::ally_key_lands_around_caster(
                              ability_id, impacts[shot], ability_hits(), effect_records(), damage_catalog(), is_area);
               }()) {
            const auto id = aoc::abilities::hit_record_id_for(ability_id, impacts[shot].key, ability_hits());
            queue_hit(cs, ability_id, character_actor(client_key), impacts, shot, impacts[shot].key, 0, 0,
                      true, false, id, now).on_self = true;
        }
        for (const auto& gate : self_recursions(ability_id, impacts[shot]))
            queue_hit(cs, ability_id, character_actor(client_key), impacts, shot, gate.key, 0, 0, true,
                      false, gate.record->id, now).on_self = true;
        if (definition && definition->class_name == "Bard") {
            for (const auto& extra : aoc::abilities::notify_hits(
                     ability_id, impacts[shot], ability_hits(), effect_records(), damage_catalog())) {
                if (!extra.record || extra.record->name.rfind("Bard_Song_Dissonance_", 0) != 0) continue;
                // Queue the gate, not its child: its paired Melody's
                // expression is read at this notify's landing, not early
                // at the button press (effect-records.json's requirements).
                queue_hit(cs, ability_id, character_actor(client_key), impacts, shot, extra.key, 0, 0,
                          true, false, extra.record->id, now).on_self = true;
            }
        }
    }
}

const aoc::abilities::HitRow* GameServer::toggle_off_hit(uint64_t ability_id, const aoc::abilities::HitRow& landing,
                                             uint64_t actor) {
    const auto* applies = effect_records().hit_by_id(landing.hit_id);
    if (const auto* definition = ability_catalog().find(ability_id);
        definition && definition->name == "Cleric_EssenceInfusion" && applies) {
        std::vector<const aoc::abilities::EffectHit*> siblings;
        for (const auto& row : damage_catalog().own_hits(ability_id))
            siblings.push_back(effect_records().hit_by_id(row.hit_id));
        const auto cancel = aoc::combat::marker_toggle_cancel(*applies, siblings, [&](uint64_t id) {
            return effects().standing_effect(actor, id).has_value();
        });
        if (cancel)
            for (const auto& row : damage_catalog().own_hits(ability_id))
                if (row.hit_id == *cancel) return &row;
        return nullptr;
    }
    if (!applies || applies->effects.empty() || applies->removes.empty()) return nullptr;
    for (const auto& applied : applies->effects)
        if (!applied.effect_id || !effects().standing_effect(actor, applied.effect_id)) return nullptr;
    for (const auto& row : damage_catalog().own_hits(ability_id)) {
        if (row.hit_id == landing.hit_id) continue;
        const auto* record = effect_records().hit_by_id(row.hit_id);
        if (record && record->effects.empty() && !record->removes.empty()) return &row;
    }
    return nullptr;
}

bool GameServer::landing_toggles(uint64_t ability_id, const std::string& effect) {
    bool off_switch = false, toggled_on = false;
    for (const auto& row : damage_catalog().own_hits(ability_id)) {
        const auto* record = effect_records().hit_by_id(row.hit_id);
        if (!record || record->removes.empty()) continue;
        if (record->effects.empty()) off_switch = true;
        else if (std::any_of(record->effects.begin(), record->effects.end(),
                             [&](const aoc::abilities::AppliedEffect& one) { return one.effect == effect; }))
            toggled_on = true;
    }
    return off_switch && toggled_on;
}

std::vector<std::pair<uint64_t, const aoc::world::NpcCombatant*>> GameServer::allies_in_area(
    const ClientState& cs, const std::string& targeting, uint8_t targets) {
    std::vector<std::pair<uint64_t, const aoc::world::NpcCombatant*>> out;
    if (!cs.position_current) return out;
    if (!aoc::abilities::area_names_players(targets)) return out;
    const auto* area = targeting_catalog().volumes_named(targeting);
    if (!area) return out;
    const auto& at = *cs.position_current;
    for (const auto& [actor, npc] : creatures_near_for(cs.char_id, at[0], at[1], aoc::abilities::bound_of(*area)
              + aoc::combat::kServerTargetExpansionCm, 1.0)) {
        if (npc.untouchable || !npc.attackable() || !npc.targetable()) continue;
        if (!target_volume_contains(0, targeting, at, cs.facing_deg, actor).value_or(false)) continue;
        const auto permissions = pair_permissions(cs.char_id, actor, false, {}, false);
        if (!permissions || !(*permissions & aoc::world::combat_action::kHelp)) continue;
        auto candidate = aoc::world::selected_creature(*permissions & aoc::world::combat_action::kHelp);
        candidate.party = bots_.in_party(npc.id);
        if (aoc::world::hit_is_for(targets, 0, 0, candidate)) out.emplace_back(actor, &npc);
    }
    return out;
}

void GameServer::share_friendly_area(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
        const std::optional<aoc::world::CharacterSnapshot>& state,
        const ClientState::PendingHit& hit, uint64_t record_id, const std::string& targeting) {
    const auto* record = effect_records().hit_by_id(record_id);
    const auto* definition = ability_catalog().find(hit.ability_id);
    if (!state || !record || !definition || !cs.position_current) return;
    const auto sight_targeting = hit_targeting_of(hit);
    const auto* area = targeting_catalog().volumes_named(targeting);
    const auto* sorting = targeting_catalog().sorting_named(targeting);
    ensure_stat_design();
    if (!area || !sorting || !stat_design_) {
        spdlog::warn("[Combat] {} friendly area has no proven target sorting/stat data", definition->name);
        return;
    }
    auto use = effects().use_of(*state, hit.charge, true);
    use.owner_key = client_key;
    use.pvp_force = hit.pvp_force;
    const auto maximum = recursion_cap(record->caps.max_targets, character_actor(client_key),
        std::chrono::steady_clock::now(), record->name + " target cap", &use);
    if (!record->caps.max_targets.empty() && !maximum) return;
    int reached = record_takes_caster(record_id) ? 1 : 0;
    if (maximum && reached >= *maximum) return;

    // Current Wave's Distance rule sorts the complete native hit list,
    // not one list per actor type (protocol-ref, protocol-ref).
    struct Recipient {
        aoc::net::FriendlyHealTarget body;
        std::string key, name;
        std::optional<ZonePlayer> player;
        bool pet = false;
    };
    std::vector<Recipient> recipients;
    const auto source = character_actor(client_key);
    const auto& at = *cs.position_current;
    const aoc::net::FriendlyHealTarget origin{source, at[0], at[1], at[2]};
    for (const auto& [player, party] : players_in_area(cs, client_key, targeting, record->targets)) {
        const auto other = character_states_.snapshot(player.key);
        const auto whom = other ? other->identity.name : player.key;
        aoc::world::HitCandidate candidate;
        candidate.player = true;
        candidate.alive = other && !other->dead;
        candidate.party = party;
        candidate.permissions = pair_permissions(cs.char_id, player.actor, false, hit.pvp_force, false).value_or(0);
        if (!aoc::combat::friendly_hit_target(*definition, *record, candidate)
            || !extra_passes(hit, record_id, state, false, whom, player.actor)
            || !ability_hit_visible(cs, client_key, hit.ability_id, sight_targeting, player.actor, source)) continue;
        recipients.push_back({{player.actor, player.x, player.y, player.z}, player.key, whom, player});
    }
    for (const auto& [actor, npc] : allies_in_area(cs, targeting, record->targets)) {
        const auto permissions = pair_permissions(cs.char_id, actor, false, hit.pvp_force, false);
        if (!permissions) continue;
        auto candidate = aoc::world::selected_creature(*permissions);
        candidate.alive = npc->alive();
        candidate.party = bots_.in_party(npc->id);
        if (!aoc::combat::friendly_hit_target(*definition, *record, candidate)
            || !extra_passes(hit, record_id, state, false, npc->id, actor)
            || !ability_hit_visible(cs, client_key, hit.ability_id, sight_targeting, actor, source)) continue;
        recipients.push_back({{actor, npc->x, npc->y, npc->z,
            npc->body_radius_cm * config_.combat.body_radius_scale}, npc->id, npc->id});
    }
    // Every pet and mount online is asked below: one past the area's farthest reach (its expansion and the widest body
    // included) is outside `target_volume_contains` too, so it is skipped before the pair rule walks its owner.
    const double companion_reach = aoc::world::reach_with_body(
        aoc::abilities::bound_of(*area) + std::sqrt(3.0) * aoc::combat::kServerTargetExpansionCm, widest_zone_body_cm());
    for (const auto& pet : zone_companions()) {
        if (aoc::world::beyond_reach(pet.x - at[0], pet.y - at[1], companion_reach)) continue;
        const auto permissions = pair_permissions(cs.char_id, pet.actor, false, hit.pvp_force, false);
        if (!permissions) continue;
        auto candidate = aoc::world::selected_creature(*permissions);
        candidate.alive = effect_world_.alive(pet.actor);
        if (!friendly_recipient(*definition, *record, candidate, pet.actor)) continue;
        const auto radius = aoc::world::kDefaultNpcBodyRadiusCm * config_.combat.body_radius_scale;
        const bool inside = target_volume_contains(0, targeting, at, cs.facing_deg, pet.actor).value_or(false);
        if (!inside || !extra_passes(hit, record_id, state, false, pet.key, pet.actor)
            || !ability_hit_visible(cs, client_key, hit.ability_id, sight_targeting, pet.actor, source)) continue;
        recipients.push_back({{pet.actor, pet.x, pet.y, pet.z, radius}, pet.key, pet.key, std::nullopt, true});
    }
    std::vector<aoc::net::FriendlyHealTarget> targets;
    for (const auto& recipient : recipients) targets.push_back(recipient.body);
    std::vector<size_t> order;
    try {
        order = aoc::net::order_friendly_targets(targets, origin, [](const auto&, const auto&) { return true; },
            [&](const auto& from, const auto& to) -> std::optional<aoc::net::FriendlyHealPriority> {
                const auto view = effect_world_.view(to.actor);
                if (!view || !(view->health > 0)) return std::nullopt;
                const auto recipient = hit_recipient_of(cs, client_key, to.actor, hit.pvp_force);
                if (!recipient) return std::nullopt;
                auto sorting_use = use;
                sorting_use.target_is_source = false;
                sorting_use.target_is_instigator = recipient->candidate.is_source;
                sorting_use.target_candidate = recipient->candidate;
                sorting_use.caster_at = cs.position_current;
                sorting_use.target_at = recipient->at;
                return aoc::net::friendly_target_priority(*sorting, from, to, *view, *stat_design_, &sorting_use);
            });
    } catch (const aoc::stats::ExpressionError& error) {
        spdlog::warn("[Combat] {} target sorting refused: {}", record->name, error.what());
        return;
    }
    const auto* heals = damage_catalog().ally_heal(hit.ability_id, hit.hit_key, hit.projectile);
    if (heals && heals->hit_id != record_id) heals = nullptr;
    const auto* player_heals = damage_catalog().self_landing(hit.ability_id, hit.hit_key, hit.projectile);
    if (player_heals && player_heals->hit_id != record_id) player_heals = nullptr;
    std::set<uint64_t> landed;
    for (const auto i : order) {
        if (maximum && reached >= *maximum) break;
        const auto& recipient = recipients[i];
        const auto actor = recipient.body.actor;
        if (!landed.insert(actor).second) continue;
        auto actual = hit;
        actual.target = actor;
        actual.on_self = actual.helped = true;
        actual.pet_generation = companion_effect_generation(actor);
        if (!friendly_hit_admitted(cs, client_key, state, actual, record_id)) continue;
        ++reached;
        const auto before = aoc::world::effect_names(effect_world_, actor);
        land_effects(cs, addr, client_key, state, actor, hit.ability_id, record_id, hit.charge, source, false, false, {}, hit.pvp_force, true, &hit);
        if (!record->recursive.empty() && actual.depth < kRecursionDepthMax) {
            aoc::world::NpcCombatant ally_origin{};
            ally_origin.id = recipient.player ? recipient.key : recipient.name;
            ally_origin.x = recipient.body.x;
            ally_origin.y = recipient.body.y;
            ally_origin.z = recipient.body.z;
            walk_recursion(cs, addr, client_key, state, actual, *record, actor, ally_origin, actual.depth,
                           false, std::nullopt, nullptr, /*default_recursive_only=*/true);
        }
        aoc::net::HitTrace trace;
        const auto* row = recipient.player ? player_heals : recipient.pet && !heals ? player_heals : heals;
        if (row)
            if (const auto heal = landing_heal(definition->name, hit, *row, state, actor, recipient.name,
                                               false, true)) {
                const auto restored = effect_world_.restore(actor, static_cast<float>(heal->amount));
                auto event = hit_event_of(hit, static_cast<float>(heal->amount));
                event.hit_flags = heal->flags;
                event.effective_stat_mods.emplace_back(aoc::world::kHealthStat, restored);
                effects().owner_hits(client_key, source, std::move(event), {actor});
                trace.heal = restored;
                const auto [source_type, source_record] = landing_source(hit);
                HitRecords confirmed{source_type, source_record, row->hit_id, row->damage_id};
                confirmed.heal_flags = heal->flags;
                confirmed.requested_health = static_cast<float>(heal->amount);
                if (recipient.player) {
                    confirm_help_heal(cs, addr, client_key, confirmed, *recipient.player, restored);
                    heal_threat(client_key, recipient.key, restored, row->hit);
                } else if (recipient.pet) {
                    confirm_companion_heal(client_key, actor, confirmed, restored);
                } else {
                    EffectDamage shown{row->hit, row->hit_id, row->damage_id, heal->coefficient};
                    shown.requested_health = confirmed.requested_health;
                    if (restored > 0 || shown.requested_health)
                        show_effect_heal(client_key, actor, shown, restored, source_record, &confirmed);
                }
            }
        trace.use = hit.instance;
        trace.key = hit.hit_key;
        trace.hit = record->name;
        trace.target = recipient.name;
        const auto after = aoc::world::effect_names(effect_world_, actor);
        aoc::net::effects_changed(before, after, trace.added, trace.removed);
        spdlog::info("{}", aoc::net::hit_line(trace));
        log_hit_event(client_key, trace, record, after, hit.animation, hit.ability_id, std::nullopt);
    }
}

void GameServer::share_with_allies(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                       const std::optional<aoc::world::CharacterSnapshot>& state,
                       const ClientState::PendingHit& hit, uint64_t record_id) {
    const auto* record = effect_records().hit_by_id(record_id);
    const auto* definition = ability_catalog().find(hit.ability_id);
    if (!state || !record || !definition) return;
    // Whom Hymn AOE's Mana reaches is its launch's cone: its landing key, 2,
    // is Default_Self.
    const auto launch = aoc::abilities::launching_key(hit.ability_id, hit.hit_key, ability_hits(), effect_records());
    auto targeting = ability_hits().targeting_of(hit.ability_id, launch ? launch : hit.hit_key);
    const bool bard_dissonance = record->name == "Bard_Song_Dissonance_Allies";
    if (bard_dissonance)
        targeting = "Bard_Song_Dissonance_Allies";
    if (!bard_dissonance)
        if (const auto* timing = timing_catalog().find(definition->name))
            if (const auto key = aoc::combat::notify_targeting_key(*timing, hit.animation,
                    launch ? launch : hit.hit_key, hit.montage, hit.projectile))
                targeting = ability_hits().targeting_of(hit.ability_id, *key);
    const auto sight_targeting = hit_targeting_of(hit);
    const auto* volumes = targeting.empty() ? nullptr : targeting_catalog().volumes_named(targeting);
    if (!volumes || !(record->targets & (aoc::world::affected_target::kAlly | aoc::world::affected_target::kParty))) return;
    const auto* sorting = targeting_catalog().sorting_named(targeting);
    const bool sorted_area = sorting && std::all_of(sorting->begin(), sorting->end(), [](const auto& rule) {
        using Method = aoc::abilities::TargetSortingMethod;
        return rule.method == Method::None || rule.method == Method::Distance || rule.method == Method::Score;
    });
    ensure_stat_design();
    if (sorted_area && stat_design_) {
        share_friendly_area(cs, addr, client_key, state, hit, record_id, targeting);
        return;
    }
    const auto* heals = damage_catalog().ally_heal(hit.ability_id, hit.hit_key, hit.projectile);
    if (heals && heals->hit_id != record_id) heals = nullptr;
    // A player is healed by a row for the party too, not only one for
    // allies: Communal Restoration's are Self + Party (9), no Ally.
    namespace target = aoc::world::affected_target;
    const auto* party_heals = damage_catalog().self_landing(hit.ability_id, hit.hit_key, hit.projectile);
    if (party_heals && (party_heals->hit_id != record_id || !(party_heals->targets & (target::kAlly | target::kParty))
                        || !(party_heals->heals_health() || party_heals->heals_unread())))
        party_heals = nullptr;
    auto use = effects().use_of(*state, hit.charge, true);
    use.owner_key = client_key;
    use.pvp_force = hit.pvp_force;
    const auto maximum = recursion_cap(record->caps.max_targets, character_actor(client_key),
        std::chrono::steady_clock::now(), record->name + " target cap", &use);
    if (!record->caps.max_targets.empty() && !maximum) return;
    int reached = record_takes_caster(record_id) ? 1 : 0;
    for (const auto& [player, party] : players_in_area(cs, client_key, targeting, record->targets)) {
        if (maximum && reached >= *maximum) break;
        const auto other = character_states_.snapshot(player.key);
        const auto whom = other ? other->identity.name : player.key;
        aoc::world::HitCandidate candidate;
        candidate.player = true;
        candidate.alive = other && !other->dead;
        candidate.party = party;
        candidate.permissions = pair_permissions(cs.char_id, player.actor, false, hit.pvp_force, false).value_or(0);
        if (!aoc::combat::friendly_hit_target(*definition, *record, candidate)
            || !extra_passes(hit, record_id, state, false, whom, player.actor)) continue;
        if (!ability_hit_visible(cs, client_key, hit.ability_id, sight_targeting, player.actor,
                               character_actor(client_key))) continue;
        auto actual = hit;
        actual.target = player.actor;
        actual.on_self = actual.helped = true;
        actual.pet_generation.reset();
        if (!extra_passes(actual, record_id, state, false, whom, player.actor)
            || !friendly_hit_admitted(cs, client_key, state, actual, record_id)) continue;
        ++reached;
        const auto before = aoc::world::effect_names(effect_world_, player.actor);
        land_effects(cs, addr, client_key, state, player.actor, hit.ability_id, record->id, hit.charge,
                     character_actor(client_key), false, false, {}, hit.pvp_force, true, &hit);
        if (!record->recursive.empty() && actual.depth < kRecursionDepthMax) {
            aoc::world::NpcCombatant ally_origin{};
            ally_origin.id = player.key;
            ally_origin.x = player.x;
            ally_origin.y = player.y;
            ally_origin.z = player.z;
            walk_recursion(cs, addr, client_key, state, actual, *record, player.actor, ally_origin, actual.depth,
                           false, std::nullopt, nullptr, /*default_recursive_only=*/true);
        }
        aoc::net::HitTrace trace;
        if (party_heals)
            if (const auto heal = landing_heal(definition->name, hit, *party_heals, state, player.actor, whom, false,
                                               true)) {
                const auto restored = effect_world_.restore(player.actor, static_cast<float>(heal->amount));
                auto event = hit_event_of(hit, static_cast<float>(heal->amount));
                event.hit_flags = heal->flags;
                event.effective_stat_mods.emplace_back(aoc::world::kHealthStat, restored);
                effects().owner_hits(client_key, character_actor(client_key), std::move(event), {player.actor});
                trace.heal = restored;
                const auto [source_type, source] = landing_source(hit);
                HitRecords confirmed{source_type, source, party_heals->hit_id, party_heals->damage_id};
                confirmed.heal_flags = heal->flags;
                confirmed.requested_health = static_cast<float>(heal->amount);
                confirm_help_heal(cs, addr, client_key, confirmed, player, restored);
                heal_threat(client_key, player.key, restored, party_heals->hit);
            }
        trace.use = hit.instance;
        trace.key = hit.hit_key;
        trace.hit = record->name;
        trace.target = whom;
        const auto after_names = aoc::world::effect_names(effect_world_, player.actor);
        aoc::net::effects_changed(before, after_names, trace.added, trace.removed);
        spdlog::info("{}", aoc::net::hit_line(trace));
        log_hit_event(client_key, trace, record, after_names, hit.animation, hit.ability_id, std::nullopt);
    }
    for (const auto& [actor, npc_ptr] : allies_in_area(cs, targeting, record->targets)) {
        if (maximum && reached >= *maximum) break;
        const auto& npc = *npc_ptr;
        {
            auto candidate = aoc::world::selected_creature(pair_permissions(cs.char_id, actor, false, hit.pvp_force, false).value_or(0));
            candidate.alive = npc.alive();
            candidate.party = bots_.in_party(npc.id);
            if (!aoc::combat::friendly_hit_target(*definition, *record, candidate)
                || !extra_passes(hit, record_id, state, false, npc.id, actor)
                || !ability_hit_visible(cs, client_key, hit.ability_id, sight_targeting, actor,
                                      character_actor(client_key))) continue;
        }
        auto actual = hit;
        actual.target = actor;
        actual.on_self = actual.helped = true;
        actual.pet_generation.reset();
        if (!friendly_hit_admitted(cs, client_key, state, actual, record_id)) continue;
        ++reached;
        const auto before = aoc::world::effect_names(effect_world_, actor);
        land_effects(cs, addr, client_key, state, actor, hit.ability_id, record->id, hit.charge,
                     character_actor(client_key), false, false, {}, hit.pvp_force, true, &hit);
        if (!record->recursive.empty() && actual.depth < kRecursionDepthMax) {
            walk_recursion(cs, addr, client_key, state, actual, *record, actor, npc, actual.depth,
                           false, std::nullopt, nullptr, /*default_recursive_only=*/true);
        }
        aoc::net::HitTrace trace;
        if (heals)
            if (const auto heal = landing_heal(definition->name, hit, *heals, state, actor, npc.id, false)) {
                const auto restored = effect_world_.restore(actor, static_cast<float>(heal->amount));
                auto event = hit_event_of(hit, static_cast<float>(heal->amount));
                event.hit_flags = heal->flags;
                event.effective_stat_mods.emplace_back(aoc::world::kHealthStat, restored);
                effects().owner_hits(client_key, character_actor(client_key), std::move(event), {actor});
                trace.heal = restored;
                EffectDamage shown{heals->hit, heals->hit_id, heals->damage_id, heal->coefficient};
                const auto [source_type, source] = landing_source(hit);
                HitRecords confirmed{source_type, source, heals->hit_id, heals->damage_id};
                confirmed.heal_flags = heal->flags;
                shown.requested_health = confirmed.requested_health = static_cast<float>(heal->amount);
                if (restored > 0 || shown.requested_health)
                    show_effect_heal(client_key, actor, shown, restored, source, &confirmed);
            }
        trace.use = hit.instance;
        trace.key = hit.hit_key;
        trace.hit = record->name;
        trace.target = npc.id;
        const auto after_names = aoc::world::effect_names(effect_world_, actor);
        aoc::net::effects_changed(before, after_names, trace.added, trace.removed);
        spdlog::info("{}", aoc::net::hit_line(trace));
        log_hit_event(client_key, trace, record, after_names, hit.animation, hit.ability_id, std::nullopt);
    }
    {
        const auto* area = targeting_catalog().volumes_named(targeting);
        const auto* pet_heals = heals ? heals : party_heals;
        for (const auto& pet : zone_companions()) {
            if (maximum && reached >= *maximum) break;
            if (!cs.position_current || !area) break;
            const auto& at = *cs.position_current;
            // Past the area and the body the test below lends it: outside, before the pair rule walks its owner.
            if (aoc::world::beyond_reach(pet.x - at[0], pet.y - at[1], aoc::world::reach_with_body(
                    aoc::abilities::bound_of(*area), aoc::world::kDefaultNpcBodyRadiusCm,
                    std::max(config_.combat.body_radius_scale, 1.0)))) continue;
            const auto permissions = pair_permissions(cs.char_id, pet.actor, false, hit.pvp_force, false);
            if (!permissions) continue;
            auto candidate = aoc::world::selected_creature(*permissions);
            candidate.alive = effect_world_.alive(pet.actor);
            if (!friendly_recipient(*definition, *record, candidate, pet.actor)) continue;
            const bool inside = std::any_of(area->begin(), area->end(), [&](const auto& shape) {
                return shape.contains(pet.x - at[0], pet.y - at[1], cs.facing_deg,
                    aoc::world::kDefaultNpcBodyRadiusCm * config_.combat.body_radius_scale, 1.0, true);
            });
            if (!inside || !extra_passes(hit, record_id, state, false, pet.key, pet.actor)
                || !ability_hit_visible(cs, client_key, hit.ability_id, sight_targeting, pet.actor,
                                      character_actor(client_key))) continue;
            {
                auto actual = hit;
                actual.target = pet.actor;
                actual.on_self = actual.helped = true;
                actual.pet_generation = companion_effect_generation(pet.actor);
                if (!friendly_hit_admitted(cs, client_key, state, actual, record_id)) continue;
            }
            ++reached;
            land_effects(cs, addr, client_key, state, pet.actor, hit.ability_id, record->id, hit.charge,
                         character_actor(client_key), false, false, {}, hit.pvp_force, true, &hit);
            if (pet_heals)
                if (const auto heal = landing_heal(definition->name, hit, *pet_heals, state, pet.actor, pet.key,
                                                   false, true)) {
                    const auto restored = effect_world_.restore(pet.actor, static_cast<float>(heal->amount));
                    auto event = hit_event_of(hit, static_cast<float>(heal->amount));
                    event.hit_flags = heal->flags;
                    event.effective_stat_mods.emplace_back(aoc::world::kHealthStat, restored);
                    effects().owner_hits(client_key, character_actor(client_key), std::move(event), {pet.actor});
                    const auto [source_type, source] = landing_source(hit);
                    HitRecords confirmed{source_type, source, pet_heals->hit_id, pet_heals->damage_id};
                    confirmed.heal_flags = heal->flags;
                    confirmed.requested_health = static_cast<float>(heal->amount);
                    confirm_companion_heal(client_key, pet.actor, confirmed, restored);
                }
        }
    }
}

std::optional<GameServer::LandingHeal> GameServer::landing_heal(const std::string& name, const ClientState::PendingHit& hit,
                                        const aoc::abilities::HitRow& landing,
                                        const std::optional<aoc::world::CharacterSnapshot>& state,
                                        uint64_t actor, const std::string& whom, bool on_self,
                                        bool helped) {
    if (!state) return std::nullopt;
    auto use = effects().use_of(*state, hit.charge, on_self && !helped);
    use.pvp_force = hit.pvp_force;
    if (!extra_passes(hit, landing.hit_id, state, on_self && !helped, whom, actor)) return std::nullopt;
    // Beam's exported Base 3 is only its bound term. Its whole magnitude
    // applies the trigger-count falloff even on later recipients.
    const bool beam = name == "Cleric_ResplendentBeam";
    use.owner_key = caster_of(state->identity.id);
    uint8_t heal_flags = 0;
    double critical_multiplier = 1;
    const auto now = aoc::world::EffectClock::now();
    aoc::world::ReactionEvent critical_event;
    if (landing.heals_health() || landing.heals_unread() || beam)
        if (const auto* record = effect_records().hit_by_id(landing.hit_id)) {
            const auto critical = effects().native_heal_critical(*record, actor, use, now);
            heal_flags = critical.flags;
            critical_multiplier = critical.multiplier;
            critical_event.hit_flags = heal_flags;
        }
    if (landing.heals_health() && !beam) {
        const auto amount = effects().scaled_heal(landing.base, use, actor);
        if (!amount) return std::nullopt;
        return LandingHeal{*amount * critical_multiplier, landing.base, heal_flags};
    }
    if (!landing.heals_unread() && !beam) {
        if (on_self && (landing.damage_id == 0x5429e46b4ab202dbULL
                        || landing.damage_id == 0x5429e463691016ecULL)) {
            // effect-records.json:177726,177534: these scripts heal a flat
            // fraction of MaxHealth or recent signed Health hit Values.
            // This is a flat heal; its script does not include HealingMod.
            const auto* magnitude = effect_records().magnitude(landing.damage);
            const auto amount = magnitude ? effects().held_amount(*magnitude, actor,
                aoc::world::EffectClock::now(), &use) : std::nullopt;
            if (amount) return LandingHeal{*amount, 0.0};
        }
        return std::nullopt;
    }
    const auto* magnitude = effect_records().magnitude(landing.damage);
    use.hit_count = beam ? hit.depth : 0;
    const auto coefficient = !magnitude ? std::optional<double>{}
        : effects().heal_coefficient(*magnitude, actor, use, now, &critical_event);
    if (!coefficient) {
        // Kept as it was: `Fighter_LethalBlow_KillTrigger_Heal` binds
        // `BVAdd`, not `BV` (`EffectEngine::heal_coefficient`), the
        // same shape `heal_coefficient`'s own doc comment already
        // refuses for `Rogue_DeathsMark_Lethal_Heal` -- reading it
        // as a coefficient would be the wrong number, not a missing
        // one, so this stays a heal for 0 rather than guessing.
        if (guessed_rates_.insert("heal-coefficient:" + landing.damage).second)
            spdlog::info("[Combat] {}'s {} could not be read as a heal coefficient; {} heals for 0",
                         name, landing.damage, whom);
        return std::nullopt;
    }
    const auto amount = effects().scaled_heal(*coefficient, use, actor);
    if (!amount) return std::nullopt;
    return LandingHeal{*amount * critical_multiplier, *coefficient, heal_flags};
}

bool GameServer::record_takes_caster(uint64_t record_id) {
    const auto* record = effect_records().hit_by_id(record_id);
    return !record || !record->targets || (record->targets & aoc::world::affected_target::kSelf);
}

bool GameServer::land_on_self(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                  const std::optional<aoc::world::CharacterSnapshot>& state,
                  const ClientState::PendingHit& hit) {
    const auto* companion_ability = ability_catalog().find(hit.ability_id);
    if (companion_ability && companion_ability->name == "Summoner_SoulFlare") {
        const auto* root = effect_records().hit("Summoner_SoulFlare");
        if (!state || !root || hit.extra_hit != root->id || !hit.helped || !hit.pet_generation
            || !queued_pet_valid(hit) || !cs.active_pet || cs.active_pet->actor.ObjectId != hit.target
            || cs.active_pet->pools.health <= 0
            || !extra_passes(hit, root->id, state, false, cs.active_pet->name, hit.target)) return false;
        const auto& pet = *cs.active_pet;
        const auto* targeting = targeting_catalog().record_named(ability_hits().targeting_of(hit.ability_id, 1));
        if (!targeting || !cs.position_current) return false;
        const auto& caster_at = *cs.position_current;
        const auto distance = std::hypot(pet.where[0] - caster_at[0], pet.where[1] - caster_at[1],
                                         pet.where[2] - caster_at[2]);
        if (!std::isfinite(distance) || (targeting->check_validity
            && ((targeting->reaches() && distance > targeting->distance) || distance < targeting->min_distance)))
            return false;
        if (targeting->asks_sight_on_hit()) {
            npc_sight();
            const auto source = combat_sight_body(character_actor(client_key));
            const auto recipient = combat_sight_body(hit.target);
            if (!source || !recipient) return false;
            const auto check = aoc::combat::hit_sight_check(aoc::combat::SightPhase::Hit, true,
                                                             *source, recipient);
            if (check && !sight_answer(check->observer.cache_id, check->observer.centre.data(), check->other.cache_id,
                    check->other.centre.data(), check->other.half_height_cm, false, check->cached,
                    std::chrono::steady_clock::now())) return false;
        }
        auto origin = player_body(hit.target, client_key, pet.where[0], pet.where[1], pet.where[2]);
        const auto landing_now = aoc::world::EffectClock::now();
        land_effects(cs, addr, client_key, state, hit.target, hit.ability_id, root->id, hit.charge,
                     character_actor(client_key), true, false, {}, hit.pvp_force, true, &hit, landing_now);
        // The hidden effect's ApplyHitsIds contains an Ally gate whose
        // RecursiveHit targets enemies around the pet. The effect engine's
        // same-actor recursion deliberately does not sweep enemy areas.
        for (const auto& applied : root->effects) {
            const auto* effect = effect_records().find(applied.effect);
            if (!effect || !effects().holds(hit.target, effect->id)) continue;
            for (const auto& name : effect->apply) {
                const auto* gate = effect_records().hit(name);
                if (!gate) continue;
                auto landing = hit;
                landing.extra_hit = gate->id;
                recurse_landing(cs, addr, client_key, state, landing, origin, landing_now);
            }
        }
        return true;
    }
    // One of a notify's extra keys for the caster: behind its own
    // requirement, asked once, its effects told so, as an extra key for
    // the enemy lands (`land_hit`). Most move no stat and fire nothing in
    // turn (`self_extras`), so their effects are all they do; one shaped
    // like `Tank_TremoringBellow_StompPackage` fires a hit in turn
    // instead of an effect (`self_recursions`), and that recursion is
    // walked from here, around wherever the caster stands: what a Self
    // hit struck is the caster, not any enemy, so the origin
    // `recurse_landing` reads it around is synthetic: the caster's
    // `x`/`y`, and its `z`, whose floor (`floor_cm`, a player's standing
    // height under it) the area's height test measures every body against
    // -- without it the floor was -98 cm and nothing above 3.5 m was in
    // Tremoring Bellow's stomp (#921). A caster with no known position is
    // left alone rather than recursed around (0, 0).
    if (hit.extra_hit) {
        if (!state || !extra_passes(hit, hit.extra_hit, state, true, state->identity.name)) return false;
        const auto* definition = ability_catalog().find(hit.ability_id);
        if (hit.helped && definition) {
            const auto* record = effect_records().hit_by_id(hit.extra_hit);
            const auto permissions = pair_permissions(cs.char_id, hit.target, false, hit.pvp_force, true);
            if (!record || !permissions || (hit.pet_generation && !queued_pet_valid(hit))) return false;
            aoc::world::HitCandidate candidate;
            candidate.alive = effect_world_.alive(hit.target);
            candidate.permissions = *permissions;
            if (const auto character = character_effects_.character_of(hit.target)) {
                candidate.player = true;
                if (const auto key = caster_of(*character))
                    candidate.party = shares_party(cs, client_key, ZonePlayer{*key, *character, hit.target});
            } else if (const auto* npc = npc_combat().find(hit.target)) {
                if (npc->untouchable) return false;
                if (!npc->targetable()) return false;
                candidate.party = bots_.in_party(npc->id);
            }
            if (!friendly_recipient(*definition, *record, candidate, hit.target)
                || !ability_hit_visible(cs, client_key, hit.ability_id, hit_targeting_of(hit),
                                       hit.target, character_actor(client_key))) return false;
        }
        // A helped lock-on (Cleric_BlessWeapon on a friend) has the ally as
        // `target`. The instigator stays the caster: Bless Weapon's Bountiful
        // half is `GetInstigator() != GetTarget()`, and a source of the ally
        // would put the self half on them and never the mana reaction.
        if (!friendly_hit_admitted(cs, client_key, state, hit, hit.extra_hit)) return false;
        const auto source = hit.helped ? character_actor(client_key) : hit.target;
        const auto landing_now = aoc::world::EffectClock::now();
        const auto* extra_record = effect_records().hit_by_id(hit.extra_hit);
        const bool allow_flat_health = extra_record && !(extra_record->targets & aoc::world::affected_target::kEnemy);
        std::optional<std::vector<std::pair<uint64_t, double>>> pre_kept;
        if (allow_flat_health
            && std::any_of(extra_record->input_terms.begin(), extra_record->input_terms.end(),
                           [](const auto& term) { return term.keep_beyond_scope; })) {
            pre_kept = effects().terms_kept_beyond(client_key, state, *extra_record, hit.target, hit.charge);
        }
        if (hit.helped || record_takes_caster(hit.extra_hit))
            land_effects(cs, addr, client_key, state, hit.target, hit.ability_id, hit.extra_hit, hit.charge,
                         source, true, false, {}, hit.pvp_force, !hit.admitted_instant, &hit, landing_now,
                         allow_flat_health);
        if (!hit.helped && definition && hit.depth < kRecursionDepthMax) {
            const auto* gate = effect_records().hit_by_id(hit.extra_hit);
            if (gate && gate->name.rfind("Bard_Song_Dissonance_", 0) == 0
                && gate->name != "Bard_Song_Dissonance_Allies") {
                for (const auto& link : gate->recursive) {
                    const auto* child = effect_records().hit_by_id(link.hit_id);
                    if (!child || child->name != "Bard_Song_Dissonance_Allies") continue;
                    auto paired = hit;
                    paired.extra_hit = child->id;
                    ++paired.depth;
                    land_on_self(cs, addr, client_key, state, paired);
                }
                return true;
            }
        }
        if (!hit.helped)
            share_with_allies(cs, addr, client_key, state, hit, hit.extra_hit);
        // What a Saga story put on its Bard, in one line the admin
        // console can check: `[Saga] Creation Bard_Saga_MOC_Resonance ->
        // Muffzz Bard_Resonance` (Keith, round 7: "hard to test, check logs").
        if (!cs.saga_story.empty())
            if (const auto* definition = ability_catalog().find(hit.ability_id);
                definition && definition->name == "Bard_Saga")
                if (const auto* record = effect_records().hit_by_id(hit.extra_hit)) {
                    std::string put_on;
                    for (const auto& effect : record->effects) put_on += (put_on.empty() ? "" : ", ") + effect.effect;
                    spdlog::info("[Saga] {} {} -> {} {}", cs.saga_story, record->name, state->identity.name,
                                 put_on.empty() ? std::string("(nothing)") : put_on);
                }
        if (cs.position_current) {
            aoc::world::NpcCombatant origin{};
            origin.x = (*cs.position_current)[0];
            origin.y = (*cs.position_current)[1];
            origin.z = (*cs.position_current)[2];
            recurse_landing(cs, addr, client_key, state, hit, origin, landing_now,
                            pre_kept ? &*pre_kept : nullptr);
        }
        return true;
    }
    const auto* landing = hit.helped
        ? damage_catalog().help_landing(hit.ability_id, hit.hit_key, hit.projectile)
        : damage_catalog().self_landing(hit.ability_id, hit.hit_key, hit.projectile);
    if (!state || !landing) return false;
    if (hit.pet_generation && !queued_pet_valid(hit)) return false;
    auto targeting = hit_targeting_of(hit);
    if (hit.depth > 0)
        if (const auto* definition = ability_catalog().find(hit.ability_id);
            definition && definition->name == "Cleric_ResplendentBeam")
            if (const auto* record = effect_records().hit_by_id(landing->hit_id))
                for (const auto& link : record->recursive)
                    if (link.hit_id == record->id) { targeting = link.targeting; break; }
    // Native ApplyHit protocol-ref keeps FHitInst.Instigator (+0x28)
    // through recursive protocol-ref: caster source, previous-target origin.
    if (!ability_hit_visible(cs, client_key, hit.ability_id, targeting, hit.target,
                           character_actor(client_key))) return false;
    if (const auto* record = effect_records().hit_by_id(landing->hit_id); record && !record->resurrect.empty())
        return land_resurrection(cs, client_key, state, hit, *record);
    const auto* landing_definition = ability_catalog().find(hit.ability_id);
    const bool beam_bounce = landing_definition && landing_definition->name == "Cleric_ResplendentBeam"
        && hit.depth > 0;
    // Retail Beam frame262 keeps the original Instigator but names the
    // previous recipient as Source. Other friendly landings keep theirs.
    const auto source = beam_bounce && hit.source_actor ? hit.source_actor
        : hit.helped ? character_actor(client_key) : hit.target;
    std::string whom = state->identity.name;
    std::optional<ZonePlayer> helped;
    const auto* helped_npc = hit.helped ? npc_combat().find(hit.target) : nullptr;
    const auto helped_pet = hit.helped ? pet_owner_of(hit.target) : std::nullopt;
    const auto helped_mount = hit.helped ? mount_owner_of(hit.target) : std::nullopt;
    if (helped_npc) {
        const auto* definition = ability_catalog().find(hit.ability_id);
        const auto* record = effect_records().hit_by_id(landing->hit_id);
        const auto permissions = pair_permissions(cs.char_id, hit.target, false, hit.pvp_force, true);
        if (!permissions) return false;
        auto candidate = aoc::world::selected_creature(*permissions);
        candidate.alive = helped_npc->alive();
        candidate.party = bots_.in_party(helped_npc->id);
        if (!definition || !record || helped_npc->untouchable || !helped_npc->targetable()
            || !aoc::combat::friendly_hit_target(*definition, *record, candidate)) return false;
        helped = ZonePlayer{helped_npc->id, {}, hit.target, helped_npc->x, helped_npc->y, helped_npc->z};
        whom = helped_npc->id;
    } else if (helped_mount) {
        const auto* other = clients_.find(*helped_mount);
        const auto* definition = ability_catalog().find(hit.ability_id);
        const auto* record = effect_records().hit_by_id(landing->hit_id);
        const auto permissions = pair_permissions(cs.char_id, hit.target, false, hit.pvp_force, true);
        if (!other || !other->active_mount || !definition || !record || !permissions
            || !mount_effects_.alive(hit.target) || !mount_actor_reference(client_key, hit.target)) return false;
        auto candidate = aoc::world::selected_creature(*permissions);
        candidate.alive = mount_effects_.alive(hit.target);
        if (!friendly_recipient(*definition, *record, candidate, hit.target)) return false;
        const auto& mount = *other->active_mount;
        helped = ZonePlayer{*helped_mount, {}, hit.target, mount.where[0], mount.where[1], mount.where[2]};
        whom = *helped_mount + " mount";
    } else if (helped_pet) {
        const auto* other = clients_.find(*helped_pet);
        const auto* definition = ability_catalog().find(hit.ability_id);
        const auto* record = effect_records().hit_by_id(landing->hit_id);
        const auto permissions = pair_permissions(cs.char_id, hit.target, false, hit.pvp_force, true);
        if (!permissions) return false;
        auto candidate = aoc::world::selected_creature(*permissions);
        candidate.alive = pet_effects_.alive(hit.target);
        if (!hit.pet_generation || !other || !other->active_pet || !definition || !record
            || !aoc::combat::friendly_hit_target(*definition, *record, candidate)) return false;
        const auto& pet = *other->active_pet;
        helped = ZonePlayer{*helped_pet, {}, hit.target, pet.where[0], pet.where[1], pet.where[2]};
        whom = pet.name;
    } else if (hit.helped) {
        const auto character = character_effects_.character_of(hit.target);
        const auto key = character ? caster_of(*character) : std::nullopt;
        const auto* other = key ? clients_.find(*key) : nullptr;
        const auto snapshot = key ? character_states_.snapshot(*key) : std::nullopt;
        if (!other || !snapshot || snapshot->dead || !other->position_current) return false;
        helped = ZonePlayer{*key, snapshot->identity.id, hit.target, static_cast<double>((*other->position_current)[0]),
                            static_cast<double>((*other->position_current)[1]), static_cast<double>((*other->position_current)[2])};
        if (landing_definition) {
            const auto* record = effect_records().hit_by_id(landing->hit_id);
            const auto permissions = pair_permissions(cs.char_id, hit.target, false, hit.pvp_force, true);
            if (!record || !permissions) return false;
            aoc::world::HitCandidate candidate;
            candidate.player = true;
            candidate.permissions = *permissions;
            candidate.party = shares_party(cs, client_key, *helped);
            if (!aoc::combat::friendly_hit_target(*landing_definition, *record, candidate)) return false;
        }
        whom = snapshot->identity.name;
    }
    // A Ranger armament pressed while it stands switches it off
    // (`toggle_off_hit`, playtest).
    if (const auto* off = hit.helped ? nullptr : toggle_off_hit(hit.ability_id, *landing, hit.target)) {
        spdlog::info("[Combat] A toggle is switched off: {} lands instead of {}", off->hit, landing->hit);
        landing = off;
    }
    if (!friendly_hit_admitted(cs, client_key, state, hit, landing->hit_id)) return false;
    const auto* definition = ability_catalog().find(hit.ability_id);
    const auto name = definition ? definition->name : std::string("an unnamed record");
    const auto launch_key = name == "Bard_Saga"
        ? aoc::abilities::launching_key(hit.ability_id, hit.hit_key, ability_hits(), effect_records()) : 0;
    const auto firing_key = launch_key ? launch_key : hit.hit_key;
    const auto* return_launcher = name == "Bard_Saga"
        ? effect_records().hit_by_id(aoc::abilities::hit_record_id_for(hit.ability_id, firing_key, ability_hits())) : nullptr;
    if (!hit.helped && !hit.projectile && return_launcher
        && (return_launcher->name == "Bard_Saga_RTV_AoE" || return_launcher->name == "Bard_Saga_RTV_AoE_1")
        && aoc::abilities::key_only_launches(hit.ability_id, firing_key, ability_hits(), effect_records())) {
        // Each Return launcher owns its target cap and actual projectile payload, including the unkeyed later one.
        if (const auto* timing = timing_catalog().find(definition->name))
            if (const auto key = aoc::combat::notify_targeting_key(*timing, hit.animation,
                    firing_key, hit.montage, hit.projectile))
                targeting = ability_hits().targeting_of(hit.ability_id, *key);
        if (!targeting_catalog().volumes_named(targeting)) return false;
        aoc::net::EffectEngine::Placement placed;
        placed.caster_at = cs.position_current;
        placed.pvp_force = hit.pvp_force;
        return effects().launch_friendly_hit(client_key, *state, character_actor(client_key),
            hit.ability_id, return_launcher->id, targeting, hit.charge, placed);
    }
    // Only this reviewed Self launcher is swept here. Other hit-launched
    // projectiles include friendly homing payloads and test records with
    // different target rules (design/effect-records.json).
    const auto* slicing_fire = name == "Fighter_Maim"
        ? effect_records().hit("Fighter_Maim_Slicing_Fire") : nullptr;
    const bool slicing_maim = !hit.helped && !hit.projectile && slicing_fire
        && landing->hit_id == slicing_fire->id
        && aoc::abilities::hit_record_id_for(hit.ability_id, hit.hit_key, ability_hits()) == slicing_fire->id
        && aoc::abilities::key_only_launches(hit.ability_id, hit.hit_key, ability_hits(), effect_records());
    if (slicing_maim && !extra_passes(hit, landing->hit_id, state, true, whom)) return false;
    auto use = effects().use_of(*state, hit.charge, !hit.helped);
    use.pvp_force = hit.pvp_force;
    const auto now = std::chrono::steady_clock::now();
    // The hit's own Health: a heal, scaled the way the engine scales
    // one. Damage to oneself is not a thing the records ask for.
    // The engine's own landing below leaves Health alone (`apply_hit`'s
    // `move_stats`), so this is the one place the heal is dealt
    // (`landing_heal`: the number where the record gives one, its
    // magnitude read now where it does not -- `Cleric_Mend_Heal`).
    bool healing_landed = false;
    if (const auto heal = landing_heal(name, hit, *landing, state, hit.target, whom, true, hit.helped)) {
        healing_landed = true;
        const auto restored = effect_world_.restore(hit.target, static_cast<float>(heal->amount));
        auto event = hit_event_of(hit, static_cast<float>(heal->amount));
        event.hit_flags = heal->flags;
        event.effective_stat_mods.emplace_back(aoc::world::kHealthStat, restored);
        effects().owner_hits(client_key, character_actor(client_key), std::move(event), {hit.target});
        spdlog::info("[Combat] {} heals {} for {:.0f} through {} ({:.2f} x HealingPower)", name,
                     whom, restored, landing->hit, heal->coefficient);
        spdlog::info("[Gain] {}", aoc::abilities::gain_text(whom, restored, heal->amount, "Health",
                                                            name + " through " + landing->hit));
        // A heal landing on cast never reached the event log: only the
        // periodic path (`show_effect_heal`) called `note_event(..., "heal", ...)`,
        // so a bot's `[Event]` window showed nothing for Flash Cure and
        // every other on-cast heal (outcome.py's `verdict: nothing`).
        if (restored > 0 && !helped_npc && !helped_pet && !helped_mount) note_event(whom, "heal", state->identity.name, name, restored);
        const auto [source_type, source_record] = landing_source(hit);
        HitRecords records{source_type, source_record, landing->hit_id, landing->damage_id};
        records.heal_flags = heal->flags;
        // A player's heal says what it asked as well as what it restored
        // (`FStatModInst` Value and EffectiveValue): Quick Wit on a full bar
        // restores 0 and still confirms (#506).
        records.requested_health = static_cast<float>(heal->amount);
        if (name == "Cleric_Mend"
            && source_type == aoc::abilities::AbilityHitCatalog::kProjectileType) {
            records.predicted_simulated = true;
            records.null_source = true;
        }
        if (beam_bounce) {
            records.predicted = false;
            records.actor_source = source;
        }
        if (helped_pet || helped_mount) confirm_companion_heal(client_key, hit.target, records, restored);
        else if (helped_npc) {
            if (restored > 0 || records.requested_health)
                show_effect_heal(client_key, hit.target, {landing->hit, landing->hit_id, landing->damage_id,
                    heal->coefficient, false, {}, records.requested_health}, restored, source_record, &records);
        } else if (helped) confirm_help_heal(cs, addr, client_key, records, *helped, restored);
        else confirm_self_heal(cs, addr, client_key, records, restored);
        if (!helped_npc && !helped_pet && !helped_mount)
            heal_threat(client_key, helped ? helped->key : client_key, restored, landing->hit);
    }
    // Its effects and its other stat moves, and the rest of what its
    // projectile carried for the caster.
    land_effects(cs, addr, client_key, state, hit.target, hit.ability_id, landing->hit_id,
                 hit.charge, source, slicing_maim, false, {}, hit.pvp_force, true, &hit);
    // These two effect-only direct notifies are acknowledged without a
    // StatMod in retail: Defiant frame171; Wings frame221 (wire fixture
    // cb283618). Barrier's otherwise similar cast has no such confirmation.
    // Wings' earlier bare confirmation has no separate exported notify;
    // do not fabricate a second landing for it here.
    const bool captured_bare = !hit.projectile && hit.depth == 0
        && hit.hit_key == 1 && !hit.extra_hit
        && ((name == "Cleric_DefiantLight" && landing->hit_id == 0x63516197567dULL)
            || (name == "Cleric_WingsOfSalvation" && landing->hit_id == 0x5429e43821570b0cULL));
    if (captured_bare && !healing_landed) {
        const auto* record = effect_records().hit_by_id(landing->hit_id);
        if (record && record->requirement.empty()) {
            const auto [source_type, source_record] = landing_source(hit);
            const HitRecords bare{source_type, source_record, landing->hit_id, 0, true};
            if (helped_pet || helped_mount) confirm_companion_heal(client_key, hit.target, bare, 0);
            else if (auto primitive = combat_actor_reference(client_key, hit.target)) {
                std::array<double, 3> at{};
                if (helped) at = {helped->x, helped->y, helped->z};
                else if (cs.position_current) at = *cs.position_current;
                if (helped_npc)
                    *primitive = {helped_npc->capsule_guid, helped_npc->server_id, helped_npc->randomizer};
                if (primitive->ObjectId)
                    send_hit_confirmation(cs, addr, client_key, bare, *primitive, at, 0, 0, whom, 0);
            }
        }
    }
    // And what that hit fires in turn. `walk_recursion` needs a struck
    // NPC to spread around and a landing on the caster has none, so the
    // links the record aims at no area are landed here instead: on the
    // caster, as both target and source, the way the heal above already
    // is. `land_hit` returns at its `hit.on_self` branch long before it
    // reaches `recurse_landing`, so 33 self-facing hit records carrying
    // recursion -- 42 abilities across 17 classes -- had no path at all.
    // One level deep, and area links are left to `walk_recursion`, so
    // nothing loops and nothing lands twice. A key whose own record rules
    // the enemy out and fires a hit in turn never reaches this branch:
    // `strike_self` leaves it to `queue_self_extras`, whose extra-key
    // branch above walks it (`self_recursions`).
    if (const auto* fired = effect_records().hit_by_id(landing->hit_id)) {
        for (const auto& link : fired->recursive)
            if (!targeting_catalog().volumes_named(link.targeting))
                land_effects(cs, addr, client_key, state, hit.target, hit.ability_id,
                             link.hit_id, hit.charge, source, false, false, {}, hit.pvp_force, true, &hit);
        // The admitted Slicing Maim notify sweeps its authored projectile
        // from the caster's position now. The skill requirement was asked
        // before any launch work above, not inferred from applied effects.
        if (slicing_maim && !fired->projectiles.empty()) {
            std::vector<aoc::abilities::ProjectilePath> launched;
            for (const auto projectile_id : fired->projectiles) {
                const int proj_key = ability_hits().projectile_key(hit.ability_id, projectile_id);
                const auto* path = projectile_paths().record(projectile_id);
                if (proj_key <= 0 || !path || !path->sweeps()) continue;
                auto swept = *path;
                swept.key = proj_key;
                swept.at = 0.0;
                launched.push_back(swept);
            }
            sweep_projectile_paths(cs, client_key, *state, *definition, launched,
                                   aoc::abilities::AbilityTiming{}, 1.0, 0.0, now, 0.0, &hit);
        }
    }
    // Around the caster: a landing that went to the player they help
    // stands around nobody's area but theirs.
    if (!hit.helped) share_with_allies(cs, addr, client_key, state, hit, landing->hit_id);
    if (healing_landed && definition && definition->name == "Cleric_ResplendentBeam" && hit.depth == 0)
        continue_friendly_heal(cs, addr, client_key, state, hit, *landing);
    if (!hit.projectile) return true;
    for (const auto* thrown : damage_catalog().projectile_hits(hit.ability_id, hit.projectile)) {
        const bool for_them = hit.helped ? (thrown->targets & aoc::abilities::HitRow::kAlly) != 0 : thrown->for_self();
        if (!for_them || thrown->hit_id == landing->hit_id) continue;
        if (!carried_hit_ready(*thrown, hit.target, now, &use, whom)) continue;
        land_effects(cs, addr, client_key, state, hit.target, hit.ability_id, thrown->hit_id,
                     hit.charge, source, true, false, {}, hit.pvp_force, true, &hit);
    }
    return true;
}

bool GameServer::land_resurrection(ClientState& cs, const std::string& client_key,
        const std::optional<aoc::world::CharacterSnapshot>& state,
        const ClientState::PendingHit& hit, const aoc::abilities::EffectHit& record) {
    if (!state || !hit.helped || !queued_resurrection_valid(hit)) return false;
    const auto target = reachable_dead_player(cs, client_key, hit.ability_id, hit.target);
    const auto* resurrect = effect_records().resurrect(record.resurrect);
    if (!target || !resurrect || !resurrect->prompt) return false;
    if (!extra_passes(hit, record.id, state, false, target->key, target->actor)) return false;
    const auto now = aoc::world::EffectClock::now();
    auto use = effects().use_of(*state, hit.charge, false);
    use.pvp_force = hit.pvp_force;
    const auto health = effects().number_of(resurrect->health_ratio, target->actor, now, resurrect->name, &use);
    const auto mana = effects().number_of(resurrect->mana_ratio, target->actor, now, resurrect->name, &use);
    const auto stamina = effects().number_of(resurrect->stamina_ratio, target->actor, now, resurrect->name, &use);
    if (!health || !mana || !stamina) return false;
    const bool offered = resurrection_.offer(target->key, character_guid_words(state->identity.id),
        {static_cast<float>(*health), static_cast<float>(*mana), static_cast<float>(*stamina)}, record.name);
    if (offered) spdlog::info("[Combat] {} offers {} a resurrection through {}",
                              state->identity.name, target->key, record.name);
    return offered;
}

bool GameServer::queued_resurrection_valid(const ClientState::PendingHit& hit) {
    if (!hit.resurrection) return false;
    const auto character = character_effects_.character_of(hit.target);
    const auto key = character ? caster_of(*character) : std::nullopt;
    const auto current = key ? resurrection_relay_.player(*key) : std::nullopt;
    return current && aoc::net::ResurrectionService::same_death(*current, *hit.resurrection);
}

std::optional<int> GameServer::recursion_cap(const std::string& expression, uint64_t actor,
        std::chrono::steady_clock::time_point now, const std::string& label, const aoc::world::EffectUse* use) {
    if (expression.empty()) return std::nullopt;
    const auto value = effects().number_of(expression, actor, now, label, use);
    // Native cap reader protocol-ref truncates numeric expressions with
    // CVTTSD2SI at protocol-ref (docs/cleric-fixes.md).
    return value ? std::optional<int>(static_cast<int>(*value)) : std::nullopt;
}

void GameServer::continue_friendly_heal(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
        const std::optional<aoc::world::CharacterSnapshot>& state,
        const ClientState::PendingHit& hit, const aoc::abilities::HitRow& landing) {
    if (!state) return;
    const auto* record = effect_records().hit_by_id(landing.hit_id);
    if (!record) return;
    // Beam repeats its own hit around the previous recipient, with the
    // primary included in MaxHitsGlobally (effect-records.json:44380).
    const auto recursive = std::find_if(record->recursive.begin(), record->recursive.end(),
        [&](const auto& link) { return link.hit_id == record->id; });
    if (recursive == record->recursive.end()) return;
    const auto* area = targeting_catalog().volumes_named(recursive->targeting, recursive->targeting_id);
    if (!area) return;
    const auto now = std::chrono::steady_clock::now();
    auto use = effects().use_of(*state, hit.charge, false);
    use.pvp_force = hit.pvp_force;
    const auto max_targets = recursion_cap(record->caps.max_targets, hit.target, now, record->name, &use);
    const auto max_per_target = recursion_cap(record->caps.max_per_target, hit.target, now, record->name, &use);
    const auto max_global = recursion_cap(record->caps.max_global, hit.target, now, record->name, &use);
    if ((!record->caps.max_targets.empty() && !max_targets)
        || (!record->caps.max_per_target.empty() && !max_per_target) || !max_global) return;
    if (*max_global <= 1) return;

    const auto source = character_actor(client_key);
    const auto* definition = ability_catalog().find(hit.ability_id);
    const bool native_chain = record->name == "Cleric_ResplendentBeam_Hit";
    struct BeamCandidate {
        aoc::world::HitCandidate candidate;
        std::string whom;
        std::optional<ZonePlayer> player;
    };
    std::map<uint64_t, BeamCandidate> beam_candidates;
    std::vector<aoc::net::FriendlyHealTarget> targets;
    for (const auto& player : zone_players()) {
        aoc::world::HitCandidate candidate;
        candidate.is_source = player.actor == source;
        candidate.player = true;
        if (native_chain) {
            beam_candidates.emplace(player.actor, BeamCandidate{candidate, player.key, player});
            targets.push_back({player.actor, player.x, player.y, player.z});
            continue;
        }
        const auto permissions = pair_permissions(cs.char_id, player.actor, false, hit.pvp_force, false);
        if (!permissions) continue;
        candidate.permissions = *permissions;
        candidate.party = !candidate.is_source && shares_party(cs, client_key, player);
        if (native_chain ? !aoc::combat::friendly_hit_target(*definition, *record, candidate)
                   : !aoc::world::hit_is_for(record->targets, 0, 0, candidate)) continue;
        if (!extra_passes(hit, record->id, state, candidate.is_source, player.key, player.actor)) continue;
        if (!ability_hit_visible(cs, client_key, hit.ability_id, recursive->targeting, player.actor, source)) continue;
        targets.push_back({player.actor, player.x, player.y, player.z});
    }
    if (definition)
        for (const auto& pet : zone_companions()) {
            if (native_chain) {
                beam_candidates.emplace(pet.actor, BeamCandidate{aoc::world::selected_creature(0), pet.key});
                targets.push_back({pet.actor, pet.x, pet.y, pet.z});
                continue;
            }
            const auto permissions = pair_permissions(cs.char_id, pet.actor, false, hit.pvp_force, false);
            if (!permissions) continue;
            auto candidate = aoc::world::selected_creature(*permissions);
            if (!aoc::combat::friendly_hit_target(*definition, *record, candidate)
                || !extra_passes(hit, record->id, state, false, pet.key, pet.actor)
                || !ability_hit_visible(cs, client_key, hit.ability_id, recursive->targeting, pet.actor, source)) continue;
            targets.push_back({pet.actor, pet.x, pet.y, pet.z,
                               aoc::world::kDefaultNpcBodyRadiusCm * config_.combat.body_radius_scale});
        }
    // A chain can leave the caster's range, one exported sphere at a time.
    // Gather a superset around the initial recipient, including creature
    // bodies at each possible hop; the graph still tests every actual jump.
    std::array<double, 3> centre{};
    bool have_centre = false;
    if (const auto* initial = npc_combat().find(hit.target)) {
        centre = {initial->x, initial->y, initial->z};
        have_centre = true;
    } else if (const auto initial = std::find_if(targets.begin(), targets.end(),
                   [&](const auto& target) { return target.actor == hit.target; }); initial != targets.end()) {
        centre = {initial->x, initial->y, initial->z};
        have_centre = true;
    }
    if (have_centre && definition && *max_global > 0)
        for (const auto& [actor, npc] : creatures_near_for(cs.char_id, centre[0], centre[1],
                 (aoc::abilities::bound_of(*area) + (native_chain ? aoc::combat::kServerTargetExpansionCm : 0)) * *max_global,
                 (native_chain ? 1.0 : config_.combat.body_radius_scale) * *max_global)) {
            if (npc.untouchable || !npc.attackable() || !npc.targetable()) continue;
            if (native_chain) {
                auto candidate = aoc::world::selected_creature(0);
                candidate.party = bots_.in_party(npc.id);
                beam_candidates.emplace(actor, BeamCandidate{candidate, npc.id});
                targets.push_back({actor, npc.x, npc.y, npc.z});
                continue;
            }
            const auto permissions = native_chain
                ? pair_permissions(cs.char_id, actor, false, hit.pvp_force, false) : player_permissions_toward(npc);
            if (native_chain && !permissions) continue;
            auto candidate = aoc::world::selected_creature(permissions);
            candidate.alive = npc.alive();
            candidate.party = bots_.in_party(npc.id);
            if (!aoc::combat::friendly_hit_target(*definition, *record, candidate)
                || !extra_passes(hit, record->id, state, false, npc.id, actor)
                || !ability_hit_visible(cs, client_key, hit.ability_id, recursive->targeting, actor, source)) continue;
            targets.push_back({actor, npc.x, npc.y, npc.z,
                               npc.body_radius_cm * config_.combat.body_radius_scale});
        }
    aoc::net::FriendlyHealPriorityOf priority;
    if (definition && native_chain) {
        const auto* sorting = targeting_catalog().sorting_named(recursive->targeting);
        ensure_stat_design();
        if (!sorting || !stat_design_) {
            spdlog::warn("[Combat] {} recursion has no proven target sorting/stat data", record->name);
            return;
        }
        priority = [&, sorting](const auto& from, const auto& to) -> std::optional<aoc::net::FriendlyHealPriority> {
            const auto view = effect_world_.view(to.actor);
            if (!view || !(view->health > 0)) return std::nullopt;
            const auto recipient = hit_recipient_of(cs, client_key, to.actor, hit.pvp_force);
            if (!recipient) return std::nullopt;
            auto sorting_use = use;
            sorting_use.target_is_source = false;
            sorting_use.target_is_instigator = recipient->candidate.is_source;
            sorting_use.target_candidate = recipient->candidate;
            sorting_use.caster_at = cs.position_current;
            sorting_use.target_at = recipient->at;
            return aoc::net::friendly_target_priority(*sorting, from, to, *view, *stat_design_, &sorting_use);
        };
    }
    aoc::net::FriendlyHealChain chain(std::move(targets),
        {max_targets, max_per_target.value_or(1), max_global, true}, std::move(priority));
    try {
        chain.continue_after(hit.target,
            [&](const aoc::net::FriendlyHealTarget& from, const aoc::net::FriendlyHealTarget& to) {
                if (native_chain) {
                    const auto found = beam_candidates.find(to.actor);
                    if (found == beam_candidates.end()) return false;
                    const auto& body = found->second;
                    // Native gather comes before eligibility/score. Avoid
                    // permission, stat and sight work for remote players
                    // outside this hop's actual 3D component overlap.
                    const auto inside = body.player
                        ? target_volume_contains_player(hit.ability_id, recursive->targeting,
                            {from.x, from.y, from.z}, cs.facing_deg, {to.x, to.y, to.z}, 1.0, recursive->targeting_id)
                        : target_volume_contains(hit.ability_id, recursive->targeting,
                            {from.x, from.y, from.z}, cs.facing_deg, to.actor, 1.0, recursive->targeting_id);
                    if (!inside.value_or(false)) return false;
                    auto candidate = body.candidate;
                    const auto permissions = pair_permissions(cs.char_id, to.actor, false, hit.pvp_force, false);
                    if (!permissions) return false;
                    candidate.permissions = *permissions;
                    if (body.player && !candidate.is_source)
                        candidate.party = shares_party(cs, client_key, *body.player);
                    return friendly_recipient(*definition, *record, candidate, to.actor)
                        && extra_passes(hit, record->id, state, candidate.is_source, body.whom, to.actor)
                        && ability_hit_visible(cs, client_key, hit.ability_id, recursive->targeting, to.actor, source);
                }
                return std::any_of(area->begin(), area->end(), [&](const auto& shape) {
                    return shape.contains(to.x - from.x, to.y - from.y, cs.facing_deg, to.body_radius, 1.0, true);
                });
            },
            [&](uint64_t actor, int trigger_count, uint64_t previous) {
                auto next = hit;
                next.target = actor;
                next.helped = actor != source;
                next.depth = trigger_count;
                next.source_actor = previous;
                if (const auto generation = companion_effect_generation(actor)) next.pet_generation = generation;
                else next.pet_generation.reset();
                // The recursive hit names no projectile or delay. Land it with
                // its original ability/use identity, so confirmations and heal
                // reactions keep the caster while the recipient changes.
                const auto current = native_chain ? character_states_.snapshot(client_key) : state;
                land_hit(cs, addr, client_key, current, next);
            });
    } catch (const aoc::stats::ExpressionError& error) {
        spdlog::warn("[Combat] {} target sorting refused: {}", record->name, error.what());
    }
}

bool GameServer::begin_animation(ClientState& cs, const aoc::world::CharacterSnapshot& state,
                     const std::string& client_key, uint64_t ability_id,
                     int32_t animation_index) {
    const auto now = std::chrono::steady_clock::now();
    const auto verdict = aoc::abilities::admit({cs.ability_start, cs.animation_free_at}, now);
    // Not reached from `handle_ability_trigger`, its one caller, which
    // asks the queue the same question before it pays and moves nothing
    // in between; kept as the safety net for any caller that does not.
    if (!verdict.accepted) {
        spdlog::debug("[Combat] {} asked for another use with one already queued; refused",
                      state.identity.name);
        note_refusal(client_key, state.identity.name, ability_catalog().label(ability_id),
                     aoc::abilities::Refusal::NoAnimation, "");
        return false;
    }
    if (verdict.queued)
        spdlog::info("[Combat] {} is still animating; this use starts {:.0f} ms late",
                     state.identity.name,
                     std::chrono::duration<double>(verdict.start - now).count() * 1000.0);
    cs.ability_start = verdict.start;
    cs.animation_free_at = verdict.start;
    const auto* definition = ability_catalog().find(ability_id);
    // The rate this use plays at is the one it starts with: read now,
    // before anything the use applies can move it (`use_speed`).
    cs.use_ability = 0;
    cs.use_speed = cast_speed_stat(client_key, definition);
    cs.use_ability = ability_id;
    // How long the character is held: `AbilityTiming::gate`, which is
    // AoCAnimEnd rather than the montage's whole length, on the wall
    // clock. Gating on the length lost seven hundred milliseconds a mace
    // swing, cumulatively, because the next use is pushed back from the
    // last free time rather than from now -- which is what "this use
    // starts N ms late" reports. The gate, not the length, also because
    // an export read from the containers has no `SequenceLength` in it,
    // and testing the length would have thrown away every animation that
    // file supplies -- the seventeen weapon combos that had no timing at
    // all. A montage the export does not cover frees the character at
    // once.
    const auto playing = animation_seconds(client_key, definition, animation_index);
    if (!(playing > 0)) return true;
    cs.animation_free_at = verdict.start + std::chrono::milliseconds(
        static_cast<int>(std::lround(playing * 1000.0)));
    return true;
}

double GameServer::distance_to(const ClientState& cs, const aoc::world::NpcCombatant& npc) const {
    if (!cs.position_current) return 0.0;
    const auto& from = *cs.position_current;
    return std::hypot(npc.x - from[0], npc.y - from[1]);
}

void GameServer::flush_deaths(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    if (cs.deaths_to_send.empty()) return;
    const auto queue = std::move(cs.deaths_to_send);
    cs.deaths_to_send.clear();
    for (const auto actor : queue) {
        ground_launched_creature_at_rest(actor);
        kill_npc(cs, addr, client_key, actor);
    }
}

aoc::abilities::AbilityEvent GameServer::sweep_notify(const aoc::abilities::AbilityDefinition& definition,
                                          const ClientState::PendingSweep& tick) {
    aoc::abilities::AbilityEvent impact{static_cast<float>(tick.planned), tick.hit_key, tick.montage};
    if (const auto* record = timing_catalog().find(definition.name)) {
        const auto step = record->for_step(tick.animation);
        for (const auto& notify : step.hits)
            if (notify.key == tick.hit_key && std::abs(notify.at - tick.montage) < 1e-4f) {
                impact.also = notify.also;
                break;
            }
    }
    return impact;
}

void GameServer::land_sweep(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                const std::optional<aoc::world::CharacterSnapshot>& state,
                const ClientState::PendingSweep& tick) {
    if (!state) return;
    const auto* definition = ability_catalog().find(tick.ability_id);
    if (!definition) return;
    const bool gather_targets = targeting_catalog().gathers(definition->name);
    const bool item_hit = aoc::combat::reviewed_item_hit(definition);
    const auto targeting_record = tick.volume.empty() && gather_targets
        ? targeting_catalog().record_of(definition->name) : tick.volume;
    // A tick that names its own targeting record is dealt in that one
    // (`PendingSweep::volume`, by its id where it has one): the Climactic
    // Whirlwind's final swing, in the box its notify's TargetingKey names.
    const auto* shapes = tick.volume.empty() ? targeting_catalog().volumes_of(definition->name)
                                             : targeting_catalog().volumes_named(tick.volume, tick.volume_id);
    if (!shapes || shapes->empty()) {
        if (!tick.volume.empty())
            spdlog::warn("[Combat] {}'s sweep names {}, which has no volume: it lands nothing",
                         definition->name, tick.volume);
        return;
    }
    double origin_x = tick.x, origin_y = tick.y, origin_floor = tick.floor;
    double facing = tick.facing;
    if (tick.follows_caster && cs.position_current) {
        origin_x = (*cs.position_current)[0];
        origin_y = (*cs.position_current)[1];
        origin_floor = (*cs.position_current)[2] - aoc::world::kPlayerStandingHeightCm;
        facing = cs.facing_deg;
    }
    // A leaping volley's arrow comes down ahead of or behind the caster,
    // along the way they face -- the same (cos, sin) the shapes read.
    if (tick.ahead_cm != 0.0) {
        const double yaw = facing * std::numbers::pi / 180.0;
        origin_x += tick.ahead_cm * std::cos(yaw);
        origin_y += tick.ahead_cm * std::sin(yaw);
    }
    const auto& tuning = config_.combat;
    const auto now = std::chrono::steady_clock::now();
    const auto notify = sweep_notify(*definition, tick);
    const auto accepted_count = [&](const ClientState::PendingHit& landing) {
        const auto use = cs.hit_tallies.find({landing.ability_id, landing.instance});
        if (use == cs.hit_tallies.end()) return 0;
        const auto record = use->second.find(hit_record_of(landing));
        if (record == use->second.end()) return 0;
        const auto target = record->second.per_actor.find(landing.target);
        return target == record->second.per_actor.end() ? 0 : target->second;
    };
    const auto bound = aoc::abilities::bound_of(*shapes, 1.0)
        + std::sqrt(3.0) * aoc::combat::kServerTargetExpansionCm;
    // One containment check for a creature and a player alike, each body scaled the same way.
    const auto in_sweep = [&](uint64_t actor, double, double, double, double) {
        if (tick.window_token && !contact_windows_.eligible(tick.window_token, actor, now)) return false;
        if (!cs.position_current) return false;
        return target_volume_contains(tick.ability_id, targeting_record,
            {origin_x, origin_y, (*cs.position_current)[2]}, facing, actor, 1.0, tick.volume_id).value_or(false);
    };
    // The hostile players inside, asked once for the cap, the struck set and the landings below.
    const uint64_t aimed_companion = tick.aimed_companion;
    std::vector<aoc::world::NpcCombatant> held_players;
    for (auto& body : hostile_players_in(client_key, origin_x, origin_y, bound, {}, true, tick.pvp_attack_intent))
        if (in_sweep(body.actor_guid, body.x, body.y, body.floor_cm(), body.body_radius_cm)) held_players.push_back(std::move(body));
    for (auto& pet : hostile_companions(cs, client_key, {}, origin_x, origin_y, bound, aimed_companion))
        if (in_sweep(pet.actor_guid, pet.x, pet.y, pet.floor_cm(), pet.body_radius_cm)) held_players.push_back(std::move(pet));
    // The same cap `strike_volume` reads, from the record that caps the tick (`capping_hit_record`), for a tick that
    // comes due later, over the creatures and the hostile players inside alike. No expression: the loops below hit
    // everyone inside.
    // Gather creatures in sweep once (Rule 14: avoid running spatial query + geometry check twice).
    struct SweptCreature {
        uint64_t actor = 0;
        double x = 0, y = 0;
        std::string id;
        bool harmable = false;
    };
    std::vector<SweptCreature> swept_creatures;
    for (const auto& [actor, npc] : creatures_near_for(cs.char_id, origin_x, origin_y, bound, 1.0)) {
        if (!npc.attackable()) continue;
        if (!in_sweep(actor, npc.x, npc.y, npc.floor_cm(), npc.body_radius_cm)) continue;
        swept_creatures.push_back({actor, npc.x, npc.y, npc.id, player_may_harm(cs, npc)});
    }
    int sweep_cap = 0;
    std::vector<uint64_t> sweep_allowed;
    {
        const auto* capping = capping_hit_record(tick.ability_id, tick.hit_key);
        if (capping && (!capping->caps.max_targets.empty() || !capping->caps.max_global.empty())) {
            std::vector<uint64_t> harmable;
            std::vector<double> distances;
            harmable.reserve(swept_creatures.size() + held_players.size());
            distances.reserve(swept_creatures.size() + held_players.size());
            for (const auto& c : swept_creatures) {
                if (!c.harmable) continue;
                harmable.push_back(c.actor);
                distances.push_back(std::hypot(c.x - origin_x, c.y - origin_y));
            }
            for (const auto& body : held_players) {
                harmable.push_back(body.actor_guid);
                distances.push_back(std::hypot(body.x - origin_x, body.y - origin_y));
            }
            const uint64_t sample = harmable.empty() ? 0 : harmable.front();
            const int cap = sample == 0 ? 0 : aoc::abilities::hit_target_cap(
                capping->caps.max_targets, capping->caps.max_global,
                (capping->targets & aoc::world::affected_target::kEnemy) != 0,
                [&](const std::string& expression) {
                    return effects().number_of(expression, sample, now, capping->name);
                });
            if (cap > 0) {
                sweep_cap = cap;
                for (const auto index : aoc::abilities::nearest_within_cap(distances, cap))
                    sweep_allowed.push_back(harmable[index]);
            }
        }
    }
    const auto allowed = [&](uint64_t actor) {
        return sweep_cap <= 0 || std::find(sweep_allowed.begin(), sweep_allowed.end(), actor) != sweep_allowed.end();
    };
    // Who the sweep contains, decided before anyone is struck, so the primary share is the selected creature or
    // hostile player if it is in the sweep, else the closest to the caster, and a melee combo shares the hit among
    // everyone it strikes. The catch itself is unchanged.
    std::vector<aoc::abilities::AreaStrike> struck_bodies;
    struck_bodies.reserve(swept_creatures.size() + held_players.size());
    for (const auto& c : swept_creatures) {
        if (!c.harmable) {
            spdlog::debug("[Combat] {} reaches {} but does not land: {} may not be harmed",
                          definition->name, c.id, c.id);
            continue;
        }
        if (!allowed(c.actor)) continue;
        struck_bodies.push_back({c.actor, c.x, c.y});
    }
    const auto creatures_struck = struck_bodies.size();
    for (const auto& body : held_players)
        if (allowed(body.actor_guid)) struck_bodies.push_back({body.actor_guid, body.x, body.y});
    const int struck = static_cast<int>(struck_bodies.size());
    const double caster_x = cs.position_current ? (*cs.position_current)[0] : origin_x;
    const double caster_y = cs.position_current ? (*cs.position_current)[1] : origin_y;
    const uint64_t selected = cs.harm_target().is_valid() ? cs.harm_target().ObjectId : 0;
    uint64_t selected_actor = selected;
    if (const auto character = remote_players_.character_at(selected_actor)) {
        const auto owner = caster_of(*character);
        selected_actor = owner ? character_actor(*owner) : 0;
    }
    const uint64_t primary = aoc::abilities::area_primary(struck_bodies, caster_x, caster_y, selected_actor);
    std::vector<aoc::combat::WeaponHitTarget> hit_targets;
    for (const auto& body : struck_bodies)
        if (const auto recipient = hit_recipient_of(cs, client_key, body.actor))
            hit_targets.push_back({body.actor, recipient->at});
    const uint64_t hit_primary = cs.position_current && hit_targets.size() == struck_bodies.size()
        ? aoc::combat::weapon_hit_primary(hit_targets, selected_actor, *cs.position_current) : 0;
    const auto bind_hit_cohort = [&](ClientState::PendingHit& landing) {
        const auto* record = effect_records().hit_by_id(hit_record_of(landing));
        if (!record || !hit_primary) return;
        const auto moved = effect_records().moved_by(record->name);
        if (std::none_of(moved.begin(), moved.end(), [](const auto* magnitude) {
                return magnitude->stat == "Health" && magnitude->damages()
                    && magnitude->value.find("6064632105575141349") != std::string::npos;
            })) return;
        landing.hit_num_targets = static_cast<int>(hit_targets.size());
        landing.hit_primary = hit_primary;
    };
    // A sampled Slam contact set is one CreateHit. Do not infer its
    // completeness from an arbitrary queued PendingHit or a weapon count.
    // Mixed creatures/pets preserve their original route before any price.
    const auto* slam_record = definition->id == 0x5429e45b849c6bf6ULL && tick.hit_key == 1
        ? effect_records().hit_by_id(0x5429e45b996e0000ULL) : nullptr;
    const bool direct_slam = tick.window_token && creatures_struck == 0 && slam_record
        && slam_record->native_nonstat_stages_empty.value_or(false)
        && std::all_of(held_players.begin(), held_players.end(), [&](const auto& body) {
            return character_effects_.character_of(body.actor_guid) && !pet_owner_of(body.actor_guid);
        });
    std::vector<ClientState::PendingHit> weapon_group;
    int caught = 0;
    for (size_t at = 0; at < creatures_struck; ++at) {
        const auto& one = struck_bodies[at];
        const auto* npc = npc_combat().find(one.actor);
        if (!npc || !npc->attackable()) continue;
        // Its own key's blow and what else the notify fires at this enemy,
        // built the one way every sweep builds them (`landings_on`), the
        // key borrowing a coefficient only where the cast lets it
        // (`PendingSweep::may_lend`). One that the first of them killed is
        // struck by nothing more. A melee combo then shares that damage. A
        // book split gives the primary its own share and the others the
        // splash. A bow or wand keeps the one figure its record named.
        bool landed = false;
        for (const auto& built : landings_on(*state, tick.ability_id, *npc, notify, tick.hit_key, 0, false,
                                             tick.may_lend, one.actor == primary)) {
            const auto* still = npc_combat().find(one.actor);
            if (!still || !still->attackable()) break;
            const auto damage = aoc::abilities::scaled_area_damage(
                definition->name, built.damage, one.actor == primary, struck);
            ClientState::PendingHit landing{now, one.actor, tick.ability_id, damage, tick.shot,
                                            tick.shots, built.key, tick.planned, false};
            landing.montage = tick.montage;
            landing.charge = tick.charge;
            landing.animation = tick.animation;
            landing.moves_nothing = built.bare;
            landing.extra_hit = built.extra_hit;
            landing.instance = tick.instance;
            landing.pvp_attack_intent = tick.pvp_attack_intent;
            landing.targeted = false;
            if (const auto generation = pet_effects_.generation(one.actor)) landing.pet_generation = generation;
            bind_hit_cohort(landing);
            const auto before = tick.window_token ? accepted_count(landing) : 0;
            if (item_hit || direct_slam) weapon_group.push_back(std::move(landing));
            else land_hit(cs, addr, client_key, state, landing);
            if (!direct_slam) landed = landed || !tick.window_token || accepted_count(landing) > before;
        }
        if (landed) {
            if (tick.window_token) contact_windows_.claim(tick.window_token, one.actor, now);
            ++caught;
        }
    }
    // The same sweep, on the hostile players it holds, under the same cap, primary and split. No creature
    // lookup: `land_hit` falls through to `land_hit_on_player` when the actor is a character.
    for (const auto& body : held_players) {
        if (!allowed(body.actor_guid)) continue;
        bool landed = false;
        for (const auto& built : landings_on(*state, tick.ability_id, body, notify, tick.hit_key, 0, false,
                                             tick.may_lend, body.actor_guid == primary)) {
            const auto damage = aoc::abilities::scaled_area_damage(
                definition->name, built.damage, body.actor_guid == primary, struck);
            ClientState::PendingHit landing{now, body.actor_guid, tick.ability_id, damage, tick.shot,
                                            tick.shots, built.key, tick.planned, false};
            landing.montage = tick.montage;
            landing.charge = tick.charge;
            landing.animation = tick.animation;
            landing.moves_nothing = built.bare;
            landing.extra_hit = built.extra_hit;
            landing.instance = tick.instance;
            landing.pvp_attack_intent = tick.pvp_attack_intent;
            const auto body_char = character_effects_.character_of(body.actor_guid);
            landing.targeted = aimed_at(tick.pvp_attack_intent, aimed_companion, cs.char_id, body_char, body.actor_guid);
            if (const auto generation = companion_effect_generation(body.actor_guid)) landing.pet_generation = generation;
            bind_hit_cohort(landing);
            const auto before = tick.window_token ? accepted_count(landing) : 0;
            if (item_hit || direct_slam) weapon_group.push_back(std::move(landing));
            else land_hit(cs, addr, client_key, state, landing);
            if (!direct_slam) landed = landed || !tick.window_token || accepted_count(landing) > before;
        }
        if (landed) {
            if (tick.window_token) contact_windows_.claim(tick.window_token, body.actor_guid, now);
            ++caught;
        }
    }
    if (direct_slam) {
        std::vector<uint64_t> applied_originals;
        if (try_land_player_hit_group(cs, addr, client_key, state, weapon_group, true, &applied_originals)) {
            // These are actual accepted original rows (including a Miss),
            // never redirect recipients or optimistic gathered candidates.
            for (const auto actor : applied_originals)
                if (contact_windows_.claim(tick.window_token, actor, now)) ++caught;
        } else {
            // All native preflight precedes admission/RNG. Retain the old
            // fallback order and tally-based window claims exactly once.
            std::set<uint64_t> claimed;
            for (const auto& landing : weapon_group) {
                const auto before = accepted_count(landing);
                land_hit(cs, addr, client_key, state, landing);
                if (accepted_count(landing) > before && claimed.insert(landing.target).second) {
                    contact_windows_.claim(tick.window_token, landing.target, now);
                    ++caught;
                }
            }
        }
    } else if (item_hit) {
        land_weapon_hit_group(cs, addr, client_key, state, std::move(weapon_group));
    }
    spdlog::info("[Combat] {} of {} from {} sweeps ({:.0f}, {:.0f}) at its {:.2f}s mark{}{}: "
                 "{} caught", tick.shot + 1, tick.shots, definition->name, origin_x, origin_y,
                 tick.planned,
                 tick.ahead_cm != 0.0 ? fmt::format(" ({:+.0f} cm along the facing)", tick.ahead_cm)
                                      : std::string(),
                 tick.volume.empty() ? std::string() : fmt::format(" in {}", tick.volume),
                 caught);
}

void GameServer::drain_pending_sweeps(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    if (cs.pending_sweeps.empty()) return;
    // A caster who died mid-use sweeps nothing afterwards, for the reason
    // `drain_pending_hits` lands nothing: the ticks are the server's own
    // timing of an animation the corpse is no longer playing. Asked of the
    // seat, not of a copied snapshot: sweeps wait in the queue for many ticks.
    if (const auto dead = character_states_.read(client_key, [](const aoc::world::Character& c) { return c.dead(); });
        dead && *dead) {
        spdlog::debug("[Combat] {} died with {} sweeps still to come; none will",
                      character_states_.name_of(client_key).value_or(client_key), cs.pending_sweeps.size());
        cs.pending_sweeps.clear();
        return;
    }
    // The snapshot a landing is handed, copied once the first sweep is due (nothing changes the character before).
    std::optional<aoc::world::CharacterSnapshot> state;
    bool state_read = false;
    const auto now = std::chrono::steady_clock::now();
    auto queue = std::move(cs.pending_sweeps);
    cs.pending_sweeps.clear();
    std::vector<ClientState::PendingSweep> later;
    later.reserve(queue.size());
    for (const auto& tick : queue) {
        if (tick.due > now || intercept_travel_.holds(client_key, tick.ability_id, tick.instance, tick.montage)) {
            later.push_back(tick);
            continue;
        }
        if (!state_read) { state = character_states_.snapshot(client_key); state_read = true; }
        land_sweep(cs, addr, client_key, state, tick);
    }
    // Whatever a landing queued while this ran goes back with the rest.
    for (auto& waiting : cs.pending_sweeps) later.push_back(waiting);
    cs.pending_sweeps = std::move(later);
}

void GameServer::drain_pending_hits(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    capture_pvp_force(cs, client_key, std::chrono::steady_clock::now());
    // Chains can have only a pending zone and no PendingHit. Settle a
    // walked-out cast before either queue's empty fast path.
    cancel_moved_casts(cs, addr, client_key);
    drain_deferred_effect_costs(cs, addr, client_key);
    drain_pending_sweeps(cs, addr, client_key);
    if (cs.pending_hits.empty()) { flush_applying_hit_reactions(client_key); return; }
    // A caster who died mid-use lands nothing afterwards: the queue is
    // the server's own timing of an animation the corpse is no longer
    // playing, not a projectile already out in the world, and retail's
    // dead client sends no ability traffic at all (docs/abilities.md,
    // "A player's death"). The dead flag and the name are read off the
    // seat: hits wait here for many ticks, and a whole snapshot copied on
    // each was a live hot spot (perf, 2026-11-03).
    struct Caster { bool dead; std::string name; };
    const auto seated = character_states_.read(client_key, [](const aoc::world::Character& c) {
        return Caster{c.dead(), c.identity().name};
    });
    if (seated && seated->dead) {
        spdlog::debug("[Combat] {} died with {} hits still to land; none will",
                      seated->name, cs.pending_hits.size());
        cs.pending_hits.clear();
        applying_hit_groups_.forget(client_key);
        return;
    }
    // A cast walked out of lands nothing (`take_moved_out_casts`).
    std::map<uint64_t, int> walked_out;
    for (const auto& hit : aoc::net::take_moved_out_casts(cs.pending_hits, cs.last_moved_at, [this](uint64_t id) {
             return ability_hits().cancels_on_move(id);
         }))
        ++walked_out[hit.ability_id];
    for (const auto& [ability, count] : walked_out) {
        const auto* definition = ability_catalog().find(ability);
        spdlog::info("[Combat] {} moved: {} is cancelled, its {} landing(s) do not land",
                     seated ? seated->name : client_key,
                     definition ? definition->name : fmt::format("{:#x}", ability), count);
    }
    if (cs.pending_hits.empty()) { flush_applying_hit_reactions(client_key); return; }
    const auto now = std::chrono::steady_clock::now();
    // The queue is taken away first: landing a hit can kill, and a kill
    // reaches back into this same vector.
    auto queue = std::move(cs.pending_hits);
    cs.pending_hits.clear();
    std::vector<ClientState::PendingHit> later;
    later.reserve(queue.size());
    for (auto& hit : queue) {
        // A homing bolt that has left the hand flies the arc its launch
        // direction gives it, not the straight line it was priced with.
        if (hit.steering && !hit.awaits_branch) {
            const auto launch = hit.due - std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                              std::chrono::duration<double>(hit.steering->straight_flight));
            if (launch <= now) {
                const auto steering = *hit.steering;
                hit.steering.reset();
                const auto* aimed = npc_combat().find(hit.target);
                if (aimed && cs.position_current) {
                    const double dx = aimed->x - (*cs.position_current)[0], dy = aimed->y - (*cs.position_current)[1];
                    const double offset = std::abs(aoc::net::bearing_deg(cs.facing_deg, dx, dy));
                    const double flight = aoc::abilities::homing_flight_seconds(
                        steering.straight_flight * steering.speed, offset, steering.speed, steering.angular_speed);
                    hit.due = launch + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                           std::chrono::duration<double>(flight));
                    // Under half a millisecond the arc is the straight flight: the path is stepped at
                    // a millisecond (abilities/projectile_path_catalog.cpp), so only a longer flight is news.
                    constexpr double kArcLogThresholdSeconds = 0.0005;
                    if (flight > steering.straight_flight + kArcLogThresholdSeconds)
                        spdlog::info("[Combat] projectile of {} left {:.0f} deg off its target: flight {:.3f}s, not {:.3f}s",
                                     hit.ability_id, offset, flight, steering.straight_flight);
                }
            }
        }
        if (hit.awaits_branch || hit.due > now
            || intercept_travel_.holds(client_key, hit.ability_id, hit.instance, hit.montage)) {
            later.push_back(hit);
            continue;
        }
        // A landing at or past its use's consumption notify says the montage
        // got there: the use is consumed from here on, whatever its receipt's
        // clock says (`aoc::abilities::note_landing`) -- a strike landed and
        // then rolled out of keeps its price and its cooldown.
        aoc::abilities::note_landing(cs.use_receipts, hit.ability_id, hit.instance, hit.montage, hit.depth);
        // Earlier hits can change any caster's pools or effects before this landing.
        const auto caster = character_states_.snapshot(client_key);
        if (hit.reaim) sweep_tick(cs, addr, client_key, caster, hit);
        else if (hit.orb) fly_orb(cs, addr, client_key, caster, hit);
        else if (aim_lock_on_landing(cs, client_key, hit)) land_hit(cs, addr, client_key, caster, hit);
    }
    flush_applying_hit_reactions(client_key);
    // A hit still in the air has nothing left to land on once its target
    // is down -- a projectile, a melee landing and a landing on the caster
    // all wait in this queue, which is why the old `debug` count called
    // them all projectiles. A reaim marker names no target at all -- it is
    // its own tick's business to find one, whenever it comes due -- so this
    // never drops it early.
    //
    // Each drop says which one it was, at info: the same lost landing was
    // said at `debug` and only as a count, while a landing that came due
    // into nothing warned with the actor it wanted, so one lost press read
    // as silent and another as noisy depending on a tenth of a second of
    // timing, and a reader could not tell "the target was gone" from "the
    // hit was never queued" (docs/bunny/combat-20261001-071614-analysis.md,
    // F2).
    std::vector<ClientState::PendingHit> staying;
    staying.reserve(later.size());
    std::vector<std::pair<uint64_t, int32_t>> dropped_uses;
    std::vector<std::pair<uint64_t, int32_t>> launched_dropped_uses;
    const auto projectile_launched = [&](const ClientState::PendingHit& hit) {
        if (!hit.projectile || hit.awaits_branch || aoc::net::unreached(hit, now)) return false;
        const auto* receipt = aoc::abilities::receipt_of(cs.use_receipts, hit.ability_id, hit.instance);
        const auto* definition = ability_catalog().find(hit.ability_id);
        const auto* record = definition ? timing_catalog().find(definition->name) : nullptr;
        if (!receipt || receipt->instance != hit.instance || !definition || !record) return true;
        const auto step = record->for_step(hit.animation);
        const auto rate = step.play_rate(receipt->speed);
        const auto resume = cast_sections().resume_at(definition->name, hit.animation);
        return now >= receipt->started + std::chrono::milliseconds(static_cast<int>(
                          std::lround(step.at_wall(hit.montage, rate, resume) * 1000.0)));
    };
    for (const auto& queued : later) {
        // A reaim marker names no target -- its tick finds its own when it
        // comes due -- so it is never dropped here; dropping it for
        // "target 0 not found" cut the beam to its first tick. An orb in
        // flight is the same (`fly_orb`).
        if (queued.reaim || queued.orb) { staying.push_back(queued); continue; }
        // A lock-on that follows the active target is not done with when its
        // target goes down: it is aimed again when it comes due
        // (`aim_lock_on_landing`, #1354).
        const bool there = (queued.resurrection ? queued_resurrection_valid(queued)
            : queued.pet_generation ? queued_pet_valid(queued)
            : queued.on_self ? effect_world_.alive(queued.target) : landing_target_standing(queued.target))
            || follows_active_target(queued);
        if (there) staying.push_back(queued);
        else {
            note_dropped_hit(queued);
            channel_death_service_.on_target_invalid(client_key, queued.ability_id, queued.instance, queued.target);
            if (queued.depth == 0) {
                const std::pair<uint64_t, int32_t> key{queued.ability_id, queued.instance};
                if (projectile_launched(queued)) {
                    launched_dropped_uses.push_back(key);
                } else if (std::find(dropped_uses.begin(), dropped_uses.end(), key) == dropped_uses.end()) {
                    dropped_uses.push_back(key);
                }
            }
        }
    }
    cs.pending_hits.insert(cs.pending_hits.end(), staying.begin(), staying.end());
    // #1705: When a single-target cast-time ability's target dies before
    // consumes_at (unconsumed, no hit/projectile launched yet) and no live
    // target landing remains, cancel and refund the running cast instead of
    // letting it finish into thin air and consume Mana/cooldown.
    if (!dropped_uses.empty()) {
        std::vector<aoc::abilities::UseReceipt> orphaned;
        const auto caster = character_actor(client_key);
        for (const auto& [ability_id, instance] : dropped_uses) {
            if (std::find(launched_dropped_uses.begin(), launched_dropped_uses.end(),
                          std::pair<uint64_t, int32_t>{ability_id, instance})
                != launched_dropped_uses.end())
                continue;
            const auto* receipt = aoc::abilities::receipt_of(cs.use_receipts, ability_id, instance);
            if (!receipt || receipt->instance != instance) continue;
            const auto* definition = ability_catalog().find(ability_id);
            const bool requires_valid_target = targeting_catalog().requires_target(ability_id)
                && targeting_catalog().check_target_validity(ability_id);
            const bool hold_stood = aoc::net::hold_live(cs, ability_id, now);
            if (aoc::net::orphaned_cast_cancels(cs, *receipt, definition, requires_valid_target,
                                                caster, now, hold_stood,
                                                [&] { return spared_from_cancel(cs, client_key, ability_id); }))
                orphaned.push_back(*receipt);
        }
        if (!orphaned.empty()) {
            if (const auto state = character_states_.snapshot(client_key))
                cancel_running_uses(cs, addr, client_key, *state, orphaned, "target died", true, now);
        }
    }
}

void GameServer::cancel_moved_casts(ClientState& cs, const sockaddr_in& addr,
                                           const std::string& client_key) {
    if (cs.use_receipts.empty() || !cs.last_moved_at.time_since_epoch().count()) return;
    std::vector<aoc::abilities::UseReceipt> cancelled;
    for (const auto& receipt : cs.use_receipts)
        if (const auto* definition = ability_catalog().find(receipt.ability);
            definition && aoc::combat::cast_cancelled_by_movement(
                ability_hits().cancels_on_move(receipt.ability), receipt, cs.last_moved_at,
                aoc::net::kCastMoveGrace)) cancelled.push_back(receipt);
    if (cancelled.empty()) return;
    if (const auto state = character_states_.snapshot(client_key))
        cancel_running_uses(cs, addr, client_key, *state, cancelled, "movement", false, cs.last_moved_at);
}

/// One queued hit taken back because its target was gone before it was
/// due (`drain_pending_hits`), on the `[Ability]` line a landed hit uses
/// (`dropped_line`, net/ability_trace.h) and at info, as every other way
/// a landing gives up says what it was (`land_hit`'s "found no such NPC",
/// "is already down", "cannot be hit", "took no hit").
///
/// Its target by its own name where the combatant is still standing in the
/// table and down, and by its actor in hex where it is gone outright --
/// the same choice `land_hit` makes when a landing comes due into nothing,
/// because past that point there is no name left to give.
void GameServer::note_dropped_hit(const ClientState::PendingHit& hit) {
    aoc::net::DroppedTrace trace;
    trace.use = hit.instance;
    trace.key = hit.hit_key;
    trace.t = hit.planned;
    trace.ability = ability_catalog().label(hit.ability_id);
    const auto* npc = npc_combat().find(hit.target);
    char actor[24];
    std::snprintf(actor, sizeof(actor), "%#llx", static_cast<unsigned long long>(hit.target));
    trace.target = npc ? npc->id : actor;
    trace.shot = hit.shot;
    trace.shots = hit.shots;
    spdlog::info("{}", aoc::net::dropped_line(trace));
}

void GameServer::leave_lingering_zones(ClientState& cs, const std::string& client_key,
                           const aoc::world::CharacterSnapshot& state,
                           const aoc::abilities::AbilityDefinition* definition,
                           const aoc::protocol::emit::AbilityTrigger& trigger,
                           const aoc::abilities::MontageChoice* choice_override,
                           std::optional<std::chrono::steady_clock::time_point> start_override) {
    if (!definition) return;
    stand_montage_fields(cs, client_key, state, *definition, trigger.animation_index);
    const auto zones = cast_zones(client_key, state, *definition, trigger.animation_index, choice_override);
    if (zones.empty()) return;
    std::string names;
    for (const auto* one : zones) names += (names.empty() ? "" : ", ") + one->name;
    // Where the use was aimed: the client's point, or the caster's feet
    // for a trigger that carries none.
    double x = 0, y = 0, z = 0;
    if (trigger.has_location) {
        x = trigger.x; y = trigger.y; z = trigger.z;
    } else if (cs.position_current) {
        x = (*cs.position_current)[0]; y = (*cs.position_current)[1];
        z = aoc::world::LingeringZonePlacement::ground_z(
            &world_ground(), x, y, (*cs.position_current)[2], aoc::world::kPlayerStandingHeightCm);
    } else {
        spdlog::debug("[Combat] {} leaves no field: nowhere to put it", definition->name);
        return;
    }
    // And where one zone of it stands, by that zone's own `origin` and any literal SpawnTransform.RelativeLocation.
    // Retail PCAPs prove unattached caster-origin ground fields (e.g. Mage_ArcaneCircle_Linger) spawn at
    // feet/ground Z (`actor_z - kPlayerStandingHeightCm`), not capsule center Z (`LingeringZonePlacement`).
    const auto spot = [&](const aoc::abilities::LingeringZone& zone) -> std::array<double, 3> {
        std::array<double, 3> out{x, y, z};
        if (trigger.has_location && stands_on_caster(zone) && cs.position_current) {
            return aoc::world::LingeringZonePlacement::resolve_caster_spot(
                &world_ground(), *cs.position_current, cs.facing_deg,
                aoc::world::kPlayerStandingHeightCm, zone, std::nullopt);
        }
        if (!trigger.has_location && cs.position_current) {
            return aoc::world::LingeringZonePlacement::resolve_caster_spot(
                &world_ground(), *cs.position_current, cs.facing_deg,
                aoc::world::kPlayerStandingHeightCm, zone, std::nullopt);
        }
        return out;
    };
    // "Upon cast completion, an additional Magma Field spawns under your
    // character" -- the game's own words, out of the string pool. So the
    // field belongs at the moment the cast bar fills, not at the hit
    // notify a second later.
    //
    // When that moment is is not a number this server can work out. It
    // computed `AoCProgressEnd / play rate` -- 1.9338 / 0.6405 = 3.02 s
    // -- and the client finished at 1.599, 1.653 and 1.663 s across three
    // casts of the same ability by the same character. The field landed a
    // second and a half after the caster had already slammed the ground.
    // So a cast that has a bar waits for the client to say it is done,
    // which it does with `ServerRequestBranchVerification`; only an
    // ability with no cast phase is stood up here, when its animation
    // lands.
    const auto* record = timing_catalog().find(definition->name);
    const auto step = record ? record->for_step(trigger.animation_index)
                             : aoc::abilities::AbilityTiming{};
    if (step.cast_end > 0) {
        // The aim point waits with it; a zone that stands on its caster
        // is put under them when the cast is done (`stand_pending_zone`).
        cs.pending_zone = {definition->id, state.identity.id, x, y, z};
        spdlog::info("[Combat] {} will leave {} at ({:.0f}, {:.0f}, {:.0f}) when the cast "
                     "reports done{}", definition->name, names, x, y, z,
                     trigger.has_location ? "" : " (no aim point sent; at the caster's feet)");
        return;
    }
    const auto rate = montage_speed(client_key, definition, trigger.animation_index);
    // Already on the wall clock: `arrivals` was given the play rate.
    const auto at = record ? aoc::net::zone_notify(step, rate) : 0.0;
    const auto start = start_override ? *start_override
        : (cs.ability_start.time_since_epoch().count() ? cs.ability_start : std::chrono::steady_clock::now());
    // Where the montage reaches the notify that leaves each zone: its hit, or
    // the fire key of the projectile that carries it. A cancel before then
    // takes the zone back; after it the projectile flies on, and the zone
    // stands where it lands (`aoc::net::take_back_zones`).
    const auto notify = start + std::chrono::milliseconds(static_cast<int>(std::lround(at * 1000.0)));
    for (const auto* zone : zones) {
        const auto where = spot(*zone);
        // A field a thrown projectile spawns stands where that projectile lands, not
        // where it leaves the hand: the fire notify plus the flight, the distance from
        // the caster to the spot over the projectile's own speed (`arrivals` adds it;
        // the same flight a projectile's damage landing waits for). Straight line, as
        // those landings: the arcing ones (`PROJECTILE_HomingArcing`) fly longer.
        // Measured on retail `Tank_AbsorptionField` (tank_ability_rotation_20260203_165606,
        // docs/abilities.md "A field a projectile carries stands where the projectile
        // lands"): the caster stood 239 cm from the clicked point (own ServerMovePacked,
        // pkt 4937), the fire key 0.98 s falls at 1.073 s at play rate 0.912598, and the
        // AoCAbilityLingeringEffect opens at pkt 5022, +1.270 s seen (~1.200 s of server
        // time with the 0.069 s round trip taken off). 239 cm at 4500 cm/s (design/projectile-speeds.json,
        // key 4) is 0.053 s of the 0.127 s between key and opening; the rest is unexplained.
        // Same rule for Mage__LiquidFire, Rogue_Caltrops, Tank_AncestralBolas and the thrown
        // Ranger_BearTrap, none of them capture-verified. Standing it at the fire key put
        // it down as the banner left the hand (#59).
        auto stands_at = at;
        if (record && cs.position_current && zone_for_step(*definition, {zone}, step)) {
            const auto& from = *cs.position_current;
            const auto landed = step.arrivals(std::hypot(where[0] - from[0], where[1] - from[1]), rate);
            if (!landed.empty()) stands_at = static_cast<double>(landed.front().at);
        }
        const auto* standing = lingering_zones_.place(
            definition->id, state.identity.id, *zone, where[0], where[1], where[2], cs.facing_deg,
            start + std::chrono::milliseconds(static_cast<int>(std::lround(stands_at * 1000.0))));
        if (!standing) {
            // Said out loud. This returned silently, and a `Tank_Wall` that
            // reached here and was refused looked exactly like one that had
            // never been asked about.
            spdlog::info("[Combat] {} leaves no {}: lifetime {:.1f}s, tick {:.1f}s, "
                         "radius {:.0f} cm, actor {}", definition->name, zone->name,
                         zone->lifetime, zone->tick, zone->radius,
                         zone->actor.empty() ? "none" : zone->actor);
            continue;
        }
        // In its press's receipt, with its notify rather than the moment it stands.
        if (auto* receipt = aoc::abilities::receipt_of(cs.use_receipts, definition->id, trigger.client_instance_id))
            receipt->zones.push_back({standing->instance(), notify});
        spdlog::info("[Combat] {} leaves {} standing at ({:.0f}, {:.0f}, {:.0f}) {:.2f}s in, "
                     "for {:.1f}s, every {:.1f}s within {:.0f} cm{}", definition->name, zone->name,
                     where[0], where[1], where[2], stands_at, zone->lifetime, zone->tick, zone->radius,
                     !trigger.has_location ? " (no aim point sent; at the caster's feet)"
                     : stands_on_caster(*zone) ? " (its origin is the caster; not at the aim point)"
                                               : "");
    }
}

bool GameServer::stands_on_caster(const aoc::abilities::LingeringZone& zone) {
    const auto& from = zone.origin;
    return from == "Instigator" || from == "Owner" || from == "Source";
}

const aoc::abilities::LingeringZone* GameServer::zone_for_step(
        const aoc::abilities::AbilityDefinition& definition,
        const std::vector<const aoc::abilities::LingeringZone*>& zones,
        const aoc::abilities::AbilityTiming& step) {
    // The projectile each launch really throws (`launches`): a fire notify that
    // takes a spawned projectile names none (`Tank_AbsorptionField` fires "key 0"
    // after spawning key 4, docs/game/explain/tank/Tank_AbsorptionField.txt), and
    // the hit that spawns the field is the spawned one's.
    for (const int key : step.launches())
        for (const auto* thrown : damage_catalog().projectile_hits(definition.id, key))
            for (const auto* spawned : lingering_catalog().spawned_by(thrown->hit))
                if (std::find(zones.begin(), zones.end(), spawned) != zones.end()) return spawned;
    return nullptr;
}

void GameServer::stand_montage_fields(ClientState& cs, const std::string& client_key,
                          const aoc::world::CharacterSnapshot& state,
                          const aoc::abilities::AbilityDefinition& definition, int animation_index) {
    if (definition.class_name != "Bard" || !cs.position_current) return;
    const auto* record = timing_catalog().find(definition.name);
    if (!record) return;
    const auto& windows = record->zones_for_step(animation_index);
    if (windows.empty()) return;
    const auto rate = montage_speed(client_key, &definition, animation_index);
    const auto wall = [rate](float montage_seconds) {
        return rate > 0 ? static_cast<double>(montage_seconds) / rate : static_cast<double>(montage_seconds);
    };
    const auto start = cs.ability_start.time_since_epoch().count() ? cs.ability_start : std::chrono::steady_clock::now();
    const auto& at = *cs.position_current;
    for (const auto& window : windows) {
        const auto name = ability_hits().lingering_of(definition.id, window.key);
        const auto* zone = name.empty() ? nullptr : lingering_catalog().find(name);
        if (!zone || !zone->follows_owner()) {
            spdlog::info("[Combat] {} stands no field for its montage window (key {}): {}", definition.name,
                         window.key, !zone ? "the key names no lingering record" : "its field is not attached");
            continue;
        }
        const auto begins = wall(window.at), lasts = wall(window.duration);
        // Its window's start is its notify.
        const auto begins_at = start + std::chrono::milliseconds(static_cast<int>(std::lround(begins * 1000.0)));
        const double zone_z = aoc::world::LingeringZonePlacement::attached_world_z(
            at[2], aoc::world::kPlayerStandingHeightCm, *zone);
        const auto* standing = lingering_zones_.place(
            definition.id, state.identity.id, *zone, at[0], at[1], zone_z, cs.facing_deg, begins_at,
            aoc::world::ZoneStand{lasts, true});
        if (!standing) {
            spdlog::info("[Combat] {} leaves no {}: lifetime {:.1f}s, actor {}", definition.name, zone->name,
                         zone->lifetime, zone->actor.empty() ? "none" : zone->actor);
            continue;
        }
        if (auto* receipt = aoc::abilities::receipt_of(cs.use_receipts, definition.id, 0))
            receipt->zones.push_back({standing->instance(), begins_at, true});
        spdlog::info("[Combat] {} stands {} on {} {:.2f}s in, for {:.2f}s (its montage window), "
                     "following them", definition.name, zone->name, state.identity.name, begins, lasts);
    }
}

std::vector<const aoc::abilities::LingeringZone*> GameServer::cast_zones(const std::string& client_key,
                                                            const aoc::world::CharacterSnapshot& state,
                                                            const aoc::abilities::AbilityDefinition& definition,
                                                            int animation_index,
                                                            const aoc::abilities::MontageChoice* choice_override) {
    if (lingering_catalog().left_by(definition.name).empty()) return {};
    if (const auto* instant = choice_override ? choice_override : instant_use_choice(client_key, definition)) {
        std::vector<const aoc::abilities::LingeringZone*> chosen;
        auto use = effects().use_of(state, 1.0f, true);
        use.owner_key = client_key;
        const auto now = aoc::world::EffectClock::now();
        for (const auto key : instant->hit_keys) {
            const auto* hit = effect_records().hit_by_id(
                aoc::abilities::hit_record_id_for(definition.id, key, ability_hits()));
            if (!hit || !effects().passes(hit->requirement, character_actor(client_key), now, hit->name, &use)) continue;
            const auto fields = lingering_catalog().spawned_by(hit->name);
            chosen.insert(chosen.end(), fields.begin(), fields.end());
        }
        // A selected cancel/Remove key with no spawn list creates no field.
        return chosen;
    }
    // Every key the step's notifies fire, each once, resolved as a
    // landing resolves them (abilities/notify_hits.h).
    const auto step_hits = [&](const aoc::abilities::AbilityTiming& step) {
        std::vector<std::string> names;
        std::set<int> asked;
        for (const auto& notify : step.hits)
            for (const auto& hit : aoc::abilities::notify_hits(definition.id, notify, ability_hits(),
                                                               effect_records(), damage_catalog()))
                if (asked.insert(hit.key).second) names.push_back(hit.record->name);
        return names;
    };
    std::vector<std::string> fired, every;
    if (const auto* timing = timing_catalog().find(definition.name)) {
        fired = step_hits(timing->for_step(animation_index));
        for (int step = 0; step < static_cast<int>(std::max<size_t>(1, timing->steps.size())); ++step)
            for (auto& name : step_hits(timing->for_step(step))) every.push_back(std::move(name));
    }
    const auto use = effects().use_of(state, 1.0f, true);
    const auto now = std::chrono::steady_clock::now();
    auto chosen = lingering_catalog().zones_for_step(definition.name, fired, every, [&](const std::string& name) {
        const auto* record = effect_records().hit(name);
        if (!record || effects().passes(record->requirement, character_actor(client_key), now, name, &use))
            return true;
        spdlog::debug("[Combat] {} does not spawn for {}: its requirement", name, state.identity.name);
        return false;
    });
    // A thrown step whose montage spawns nothing stands the field its
    // projectile's hit spawns, rather than the catalog's fallback
    // (`zone_for_step`, playtest: a thrown Bear Trap is `Ranger_BearTrap`,
    // a set-down one `Ranger_BearTrap_Base`).
    const bool montage_spawns = std::any_of(fired.begin(), fired.end(), [&](const std::string& name) {
        return !lingering_catalog().spawned_by(name).empty();
    });
    if (!montage_spawns)
        if (const auto* timing = timing_catalog().find(definition.name))
            if (const auto* thrown = zone_for_step(definition, lingering_catalog().left_by(definition.name),
                                                   timing->for_step(animation_index)))
                chosen = {thrown};
    return chosen;
}

bool GameServer::regather_held_volley(ClientState& cs, const std::string& client_key,
                                      const aoc::abilities::AbilityDefinition& definition,
                                      const aoc::abilities::AbilityTiming& record,
                                      bool clear_awaits_branch) {
    if (!cs.position_current || cs.last_trigger_ability != definition.id) return false;
    const auto step = record.for_step(cs.last_trigger_animation);
    const auto matches_use = [&](const ClientState::PendingHit& hit) {
        return hit.ability_id == definition.id
            && aoc::net::hit_is_last_trigger_use(hit.instance, cs.last_trigger_instance);
    };
    const bool locked = std::any_of(cs.pending_hits.begin(), cs.pending_hits.end(), [&](const auto& hit) {
        return aoc::combat::HeldVolleyRegatherPolicy::is_locked_hit(
            matches_use(hit), hit.looped, hit.branched, hit.from_release);
    });
    const auto* receipt = aoc::abilities::receipt_of(cs.use_receipts, definition.id, cs.last_trigger_instance);
    const bool already_struck = receipt && receipt->struck;
    if (!aoc::combat::HeldVolleyRegatherPolicy::should_regather(
            definition.held, targeting_catalog().gathers(definition.name), !step.fires.empty(),
            false, already_struck, locked))
        return false;
    const auto state = character_states_.snapshot(client_key);
    if (!state || state->dead) return false;
    cs.pending_hits.erase(std::remove_if(cs.pending_hits.begin(), cs.pending_hits.end(), [&](const auto& hit) {
        return aoc::combat::HeldVolleyRegatherPolicy::is_replaceable_hit(
            matches_use(hit), hit.looped, hit.branched, hit.from_release);
    }), cs.pending_hits.end());
    if (!strike_volume(cs, cs.addr, client_key, *state, definition.id, cs.last_trigger_animation))
        return false;
    if (clear_awaits_branch) {
        for (auto& hit : cs.pending_hits)
            if (matches_use(hit) && !hit.looped && !hit.branched) hit.awaits_branch = false;
    }
    return true;
}

void GameServer::rebase_hits_on_branch(ClientState& cs, const std::string& client_key) {
    if (!cs.last_trigger_ability) return;
    // The use's consumption moves with its hits: the branch puts the
    // montage at its resume now, and the notify follows on the same clock
    // the hits below are moved onto (`move_receipt_on`). Whether or not any
    // hit is left to move.
    move_receipt_on(cs, client_key, cs.last_trigger_ability, cs.last_trigger_instance, false);
    rebase_vessel_drain(cs, client_key);
    const auto* definition = ability_catalog().find(cs.last_trigger_ability);
    const auto* record = definition ? timing_catalog().find(definition->name) : nullptr;
    if (definition && record && regather_held_volley(cs, client_key, *definition, *record, true))
        return;
    if (cs.pending_hits.empty()) return;
    if (!record) return;
    const auto step_index = cs.last_trigger_animation;
    const auto step = record->for_step(step_index);
    if (!step.fires.empty()) return;
    const auto resume = cast_sections().resume_at(definition->name, step_index);
    const auto rate = montage_speed(client_key, definition, step_index);
    if (!(resume > 0) || !(rate > 0)) return;
    const auto now = std::chrono::steady_clock::now();
    int moved = 0;
    // The way from the resume position to the notify, with only the lock
    // windows that begin after the resume engaging (`wall_from`).
    double first = 0.0;
    for (auto& hit : cs.pending_hits) {
        // The instance too, not only the ability: a stale hit from an
        // earlier use of the same ability, still `awaits_branch` after a
        // later press replaced it in `last_trigger_*`, is this trigger's
        // own branch to move only if it is this trigger's own use.
        // `hit_is_last_trigger_use` also reads a `last_trigger_instance`
        // of 0 as the last use rather than as nobody's:
        // `expire_active_ability` clears the instance well before this
        // safety-net rebase can run, for a cast whose montage ends
        // quickly after its bar fills (net/connection/pending_hit_release.h).
        if (hit.ability_id != cs.last_trigger_ability
            || !aoc::net::hit_is_last_trigger_use(hit.instance, cs.last_trigger_instance)
            || hit.montage < resume) continue;
        const auto after = step.wall_from(resume, hit.montage, rate);
        hit.due = now + std::chrono::milliseconds(static_cast<int>(std::lround(after * 1000.0)));
        hit.awaits_branch = false;
        hit.branched = true;
        if (!moved) first = after;
        ++moved;
    }
    if (moved)
        spdlog::info("[Combat] {} of {}'s hits moved onto the branch, the first {:.3f}s past {:.4f}",
                     moved, definition->name, first, resume);
}

void GameServer::stand_pending_zone(ClientState& cs, const std::string& client_key) {
    if (!cs.pending_zone) return;
    const auto pending = cs.pending_zone;
    cs.pending_zone = {};
    // Whichever of the two says so, a caster who died before the cast
    // ended leaves nothing on the ground.
    if (character_states_.is_dead(pending.owner)) return;
    const auto* definition = ability_catalog().find(pending.ability);
    const auto state = character_states_.snapshot(client_key);
    if (!definition || !state) return;
    // Only its own cast stands it. A field left waiting by one use was
    // stood by the next ability's branch report -- Scatter Shot put down
    // Vine Field's vines (reported live 2026-09-22). A use that another
    // one has replaced was not finished, and leaves nothing.
    if (pending.ability != cs.last_trigger_ability) {
        spdlog::info("[Combat] {} leaves no field: another use replaced its cast", definition->name);
        return;
    }
    for (const auto* zone : cast_zones(client_key, *state, *definition, cs.last_trigger_animation)) {
        // Where the use was aimed, unless the zone's own record stands it
        // on its caster (`stands_on_caster`): then under them, as the
        // cast completes -- "an additional Magma Field spawns under your
        // character".
        std::array<double, 3> where{pending.x, pending.y, pending.z};
        if (stands_on_caster(*zone) && cs.position_current)
            where = aoc::world::LingeringZonePlacement::resolve_caster_spot(
                &world_ground(), *cs.position_current, cs.facing_deg,
                aoc::world::kPlayerStandingHeightCm, *zone, std::nullopt);
        // In the world at once: its cast is done, past every notify.
        const auto stood_at = std::chrono::steady_clock::now();
        const auto* standing = lingering_zones_.place(pending.ability, pending.owner, *zone, where[0], where[1],
                                                      where[2], cs.facing_deg, stood_at);
        if (!standing) {
            spdlog::info("[Combat] {} leaves no {}: lifetime {:.1f}s, tick {:.1f}s, "
                         "radius {:.0f} cm, actor {}", definition->name, zone->name,
                         zone->lifetime, zone->tick, zone->radius,
                         zone->actor.empty() ? "none" : zone->actor);
            continue;
        }
        if (auto* receipt = aoc::abilities::receipt_of(cs.use_receipts, pending.ability, 0))
            receipt->zones.push_back({standing->instance(), stood_at});
        spdlog::info("[Combat] {} leaves {} standing at ({:.0f}, {:.0f}, {:.0f}) as the cast "
                     "reported done, for {:.1f}s, every {:.1f}s within {:.0f} cm",
                     definition->name, zone->name, where[0], where[1], where[2],
                     zone->lifetime, zone->tick, zone->radius);
    }
}

void GameServer::tick_lingering_zones() {
    const auto now = aoc::world::EffectClock::now();
    for (auto& [key, client] : clients_) capture_pvp_force(client, key, now);
    // Before the pass that can put one on, so an effect never lives a
    // frame longer than its own record says -- and then what is still on
    // gets its own clock, before anything reapplies it.
    effects().expire(now);
    effects().tick(now);
    const auto plan = aoc::combat::ZoneTickPlanner::plan(lingering_zones_, now);
    if (plan.evaluate_expire_if) {
        for (const auto& zone : lingering_zones_.all()) {
            if (!zone.visible(now) || zone.record().expire_if.empty()) continue;
            if (const auto key = caster_of(zone.owner())) {
                // `combat_loop` ticks lingering zones before draining pending hits:
                // defer `expire_if` while this zone's own init hit (e.g. Tank_Aegis_Init)
                // is still queued on the caster.
                if (const auto* owner_cs = clients_.find(*key);
                    owner_cs && aoc::combat::ZoneExpiryGate::awaiting_init_hit(
                        zone.record().expire_if, zone.left_by(), owner_cs->pending_hits))
                    continue;
                const auto state = character_states_.snapshot(*key);
                if (!state) continue;
                auto use = effects().use_of(*state, 1.0f, true);
                use.owner_key = *key;
                use.target_is_instigator = true;
                const auto expired = effects().number_of(zone.record().expire_if, character_actor(*key), now,
                                                        zone.record().name + " expiry", &use);
                if (expired && *expired != 0) lingering_zones_.consume(zone.instance());
                continue;
            }
            if (!zone.creature()) continue;
            const auto* npc = npc_combat().find_id(zone.owner());
            if (!npc || !npc->alive()) {
                lingering_zones_.consume(zone.instance());
                continue;
            }
            auto use = creature_use(*npc);
            if (!use) continue;
            use->owner_key = aoc::world::npc_owner_key(npc->actor_guid);
            use->target_is_instigator = true;
            const auto expired = effects().number_of(zone.record().expire_if, npc->actor_guid, now,
                                                    zone.record().name + " expiry", &*use);
            if (expired && *expired != 0) lingering_zones_.consume(zone.instance());
        }
    }
    show_lingering_zones(now);
    close_finished_zones();
    erupt_shown_zones();
    if (lingering_zones_.all().empty()) return;
    // Before anything reads a zone's position: `Tank_IntimidatingAura_Linger`
    // and `Tank_Aegis` are both meant to move with the Tank who cast them
    // (world/lingering_zones.h, `LingeringZones::follow`), and a zone
    // that stayed at the cast point would burn empty ground for the rest
    // of this pass.
    // A creature's zone is owned by the creature's id (`leave_creature_zones`): the crystal golem's
    // AntiMagicShield (`AttachedSource`), the Dunir tank's IronAegisAura and the bandit musicians' melodies go
    // where the creature goes (#1873).
    if (plan.follow_owners) {
        lingering_zones_.follow([&](const aoc::world::StandingZone& zone) -> std::optional<aoc::net::CharacterPosition> {
            if (const auto key = caster_of(zone.owner())) {
                const auto* cs = clients_.find(*key);
                if (!cs || !cs->position_current) return std::nullopt;
                const auto& pos = *cs->position_current;
                return aoc::net::CharacterPosition{
                    pos[0], pos[1],
                    aoc::world::LingeringZonePlacement::attached_world_z(
                        pos[2], aoc::world::kPlayerStandingHeightCm, zone.record())};
            }
            const auto* npc = npc_combat().find_id(zone.owner());
            if (!npc || !npc->alive()) return std::nullopt;
            return aoc::net::CharacterPosition{
                npc->x, npc->y,
                aoc::world::LingeringZonePlacement::attached_world_z(
                    npc->z, aoc::world::standing_height_of(npc->monster_definition), zone.record())};
        });
    }
    move_following_zones();
    // Defer `zone_players()` / `zone_companions()` WorldState snapshots until a crossing watcher or a due/ending
    // tick actually reads them (most 62.5 Hz passes have neither).
    const auto load_players = [&] { return zone_players(); };
    const auto load_pets = [&] { return zone_companions(); };
    aoc::combat::LazyZoneParticipants<ZonePlayer, ZonePlayer, decltype(load_players), decltype(load_pets)>
        participants(load_players, load_pets);
    // Who crossed a zone since the last pass, before `advance` drops the
    // zones that have burnt out -- a dropped zone can no longer say who
    // was standing in it. Only zones with an entry or exit list are
    // asked, which is nearly none of them, so the extra walk over the
    // combatants costs nothing when nothing is watching.
    auto ticks = lingering_zones_.crossings(now, [&](const aoc::world::StandingZone& zone) {
        std::set<uint64_t> inside;
        const auto overlaps = [&](uint64_t actor, double x, double y, double body = 0) {
            if (zone.record().cone) return zone.covers(x, y, body);
            const auto native = target_volume_contains(0, zone.record().targeting,
                {zone.x(), zone.y(), zone.z()}, zone.owner_yaw(), actor);
            return native.value_or(zone.covers(x, y, body));
        };
        for (const auto& [actor, npc] : creatures_near_for(zone.owner(),
                 zone.x(), zone.y(), aoc::world::LingeringZones::reach(&zone.record(), zone.record().radius)
                    + aoc::combat::kServerTargetExpansionCm)) {
            if (!npc.attackable()) continue;
            // The zone's own shape: a disc, or the Apocalypse's cone
            // (`StandingZone::covers`).
            if (overlaps(actor, npc.x, npc.y, npc.body_radius_cm)) inside.insert(actor);
        }
        // A player by the point they stand on, which is how a creature's
        // swing reaches one too (`NpcAggro::within_reach`): no capsule of
        // the player's pawn is exported to widen it by. Every player and companion online: one past any shape `overlaps`
        // can test (`zone_body_reach_cm`) is skipped before its capsule is.
        const double body_reach = zone_body_reach_cm(&zone.record(), zone.record().radius);
        const auto close_by = [&](const ZonePlayer& body) {
            return !aoc::world::beyond_reach(body.x - zone.x(), body.y - zone.y(), body_reach);
        };
        for (const auto& player : participants.players())
            if (close_by(player) && overlaps(player.actor, player.x, player.y)) inside.insert(player.actor);
        for (const auto& pet : participants.pets())
            if (close_by(pet) && overlaps(pet.actor, pet.x, pet.y)) inside.insert(pet.actor);
        return inside;
    });
    for (auto& tick : lingering_zones_.advance(now)) ticks.push_back(std::move(tick));
    if (ticks.empty()) return;
    const auto& players = participants.players();
    const auto pets = zone_companions();
    // Zones spent during this pass (`walk_zone_recursion`), so a trap that
    // has snapped shut on one mob does not go on to bite the next.
    std::set<uint64_t> spent;
    for (const auto& tick : ticks) {
        if (spent.count(tick.instance)) continue;
        if (tick.by_creature) {
            if (tick.leaving)
                if (const auto* source = npc_combat().find_id(tick.owner))
                    release_zone_effects(tick, aoc::world::npc_owner_key(source->actor_guid), now);
            land_creature_zone_tick(tick, players, now);
            continue;
        }
        const auto key = caster_of(tick.owner);
        const auto owner = key ? character_states_.snapshot(*key)
                               : std::optional<aoc::world::CharacterSnapshot>{};
        // The owner as its hits' expressions see them: `GetInstigator()`'s
        // sheet, purchases and alignments. Held here because it refers to
        // the snapshot above, which has to outlive it.
        std::optional<aoc::world::EffectUse> use;
        if (owner) use = effects().use_of(*owner, 1.0f, false);
        if (use) {
            use->pvp_force = tick.pvp_force;
            use->owner_key = key;
            if (!tick.entering && !tick.leaving && !tick.ending)
                use->tick_count = tick.index + 1;
        }
        // Which of the record's lists this moment applies (`zone_hits`).
        const auto& applies = zone_hits(tick);
        const auto* definition = ability_catalog().find(tick.left_by);
        if (use) use->consumed_ability = tick.left_by;
        const bool paired_zone = key && owner;
        const auto within_zone = [&](uint64_t actor, double x, double y, double body) {
            if (paired_zone && tick.record && !tick.record->cone && !tick.entering && !tick.leaving) {
                const auto native = target_volume_contains(0, tick.record->targeting,
                    {tick.x, tick.y, tick.z}, tick.yaw, actor);
                if (native) return *native;
            }
            return stands_in(tick, actor, x, y, body);
        };
        // A player or companion past any shape `within_zone` can test (`zone_body_reach_cm`) is not in it: skipped before
        // its capsule is, as every player and companion online is asked. Not on an entry or exit tick, which names its
        // targets wherever they have walked to since (`stands_in`).
        const double body_reach = zone_body_reach_cm(tick.record, tick.radius);
        const auto beyond_zone = [&](const ZonePlayer& body) {
            return !tick.entering && !tick.leaving
                && aoc::world::beyond_reach(body.x - tick.x, body.y - tick.y, body_reach);
        };
        // What the zone's owner may do to a player standing in it: the pair rule's answer. It has none while the owner
        // has no seated character (they logged off, or are mid-relog: `pair_permissions` cannot find the caster), and a
        // zone outlives its owner's session, so then it is the data's answer for two players of whom nothing more is
        // known, `unforced_player_permissions` -- Help without Harm (world/relationships.h, `between_players`). A zone
        // whose owner is gone keeps healing the players in it and never harms one.
        const auto zone_player_permissions = [&](uint64_t actor) {
            const auto asked = pair_permissions(tick.owner, actor, false, tick.pvp_force, false);
            return asked ? *asked : unforced_player_permissions();
        };
        const auto pet_candidate = [&](const ZonePlayer& pet) {
            aoc::world::ZoneCandidate candidate;
            candidate.actor = pet.actor;
            candidate.alive = effect_world_.alive(pet.actor);
            candidate.permissions = pair_permissions(tick.owner, pet.actor, false, tick.pvp_force, false).value_or(0);
            if (key)
                if (const auto* caster = clients_.find(*key))
                    if (const auto recipient = hit_recipient_of(*caster, *key, pet.actor))
                        candidate.party = recipient->candidate.party;
            return candidate;
        };
        const auto pet_hit_allows = [&](const aoc::abilities::LingeringHit& applied,
                                       const aoc::world::ZoneCandidate& candidate) {
            const auto* record = effect_records().hit(applied.hit);
            if (!definition || !record || !record->applicable_types || !record->life_states) return false;
            if (mount_owner_of(candidate.actor)
                && !aoc::world::hit_applies_to_mount(*record->applicable_types)) return false;
            return aoc::world::hit_is_for(record->targets, *record->applicable_types, *record->life_states,
                {candidate.owner, candidate.player, candidate.alive, candidate.permissions.value_or(0), candidate.party});
        };
        if (tick.leaving) release_zone_effects(tick, key.value_or(std::string{}), now);
        // The owner's party, by character id, once per tick: a player in it
        // is "Party" to the zone's hits (`HitCandidate::party`), which is
        // what the Self + Party songs and auras need to reach more than
        // their caster. Nothing when the owner is in none. client_mu_ is
        // held here (the combat pass), as `PartyService` asks.
        const auto party = party_service_.has_parties()
                           && !duels_.active(tick.owner)
                           && std::any_of(applies.begin(), applies.end(),
                                          [](const auto& one) { return one.targets & aoc::world::affected_target::kParty; })
                               ? party_service_.member_ids(tick.owner)
                               : std::nullopt;
        // Who it can reach: an entry or exit tick names them (`stands_in`), wherever they have walked to since;
        // any other tick, the creatures within its reach of where it stands.
        std::vector<std::pair<uint64_t, const aoc::world::NpcCombatant&>> named;
        if (tick.entering || tick.leaving) {
            auto actors = tick.targets;
            std::sort(actors.begin(), actors.end());
            for (const auto actor : actors)
                if (const auto* npc = npc_combat().find(actor)) named.emplace_back(actor, *npc);
        }
        const auto creatures = tick.entering || tick.leaving
                 ? named
                 : creatures_near_for(tick.owner, tick.x, tick.y,
                    ((tick.record && tick.record->id == aoc::combat::kTankWallRecord && !(tick.radius > 0))
                         ? aoc::combat::kTankWallQueryReachCm
                         : aoc::world::LingeringZones::reach(tick.record, tick.radius))
                    + (paired_zone ? aoc::combat::kServerTargetExpansionCm : 0));
        // GetNumTargets(GetHitInProgress()) counts this hit's eligible
        // recipients before any of them are changed. Flare's heal and
        // Retributive damage have separate budgets (docs/cleric-fixes.md).
        aoc::net::ZoneHitBudget budgets;
        if (std::any_of(applies.begin(), applies.end(), [&](const auto& hit) {
                return aoc::net::ZoneHitBudget::needs_count(hit, effect_records());
            })) {
            std::vector<aoc::world::ZoneCandidate> candidates;
            for (const auto& [actor, npc] : creatures) {
                if (!npc.attackable() || !within_zone(actor, npc.x, npc.y, npc.body_radius_cm)) continue;
                aoc::world::ZoneCandidate candidate;
                candidate.actor = actor;
                candidate.alive = effect_world_.alive(actor);
                candidate.permissions = paired_zone ? pair_permissions(tick.owner, actor, false, tick.pvp_force, false).value_or(0)
                                                    : player_permissions_toward(npc);
                candidate.party = bots_.in_party(npc.id);
                candidates.push_back(candidate);
            }
            for (const auto& player : players) {
                if ((tick.spares_owner && player.character == tick.owner)
                    || beyond_zone(player) || !within_zone(player.actor, player.x, player.y, 0)) continue;
                aoc::world::ZoneCandidate candidate;
                candidate.actor = player.actor;
                candidate.player = true;
                candidate.owner = player.character == tick.owner;
                candidate.alive = effect_world_.alive(player.actor);
                if (paired_zone || !candidate.owner)
                    candidate.permissions = zone_player_permissions(player.actor);
                candidate.party = !candidate.owner && party && !duels_.active(player.character)
                    && std::find(party->begin(), party->end(), player.character) != party->end();
                candidates.push_back(candidate);
            }
            if (paired_zone)
                for (const auto& pet : pets)
                    if (!beyond_zone(pet) && within_zone(pet.actor, pet.x, pet.y, 0))
                        candidates.push_back(pet_candidate(pet));
            budgets.prepare(applies, candidates, effect_records(), [&](const auto& hit, uint64_t actor) {
                const auto* record = effect_records().hit(hit.hit);
                const auto found = std::find_if(candidates.begin(), candidates.end(),
                    [&](const auto& candidate) { return candidate.actor == actor; });
                if (found == candidates.end() || !aoc::combat::field_hit_target(definition, record,
                    {found->owner, found->player, found->alive, found->permissions.value_or(0), found->party})) return false;
                if (const auto* npc = npc_combat().find(actor)) {
                    auto candidate = aoc::world::selected_creature(paired_zone
                        ? pair_permissions(tick.owner, actor, false, tick.pvp_force, false).value_or(0) : player_permissions_toward(*npc));
                    candidate.alive = npc->alive();
                    candidate.party = bots_.in_party(npc->id);
                    if (!aoc::combat::friendly_creature_target(definition, hit, record,
                            damage_catalog().heals(hit.damage), candidate)) return false;
                }
                if (pet_owner_of(actor) || mount_owner_of(actor)) {
                    const auto found = std::find_if(pets.begin(), pets.end(),
                        [&](const auto& pet) { return pet.actor == actor; });
                    if (found == pets.end() || !pet_hit_allows(hit, pet_candidate(*found))) return false;
                }
                return !record || effects().passes(record->requirement, actor, now, hit.hit,
                                                   use ? &*use : nullptr);
            });
        }
        for (const auto& [actor, npc] : creatures) {
            // An untouchable actor (a huntable carcass) only ever goes
            // down to a harvest -- a lingering zone must not strike it
            // either (docs/gathering-wire.md "Hunting carcass").
            if (!npc.attackable()) continue;
            if (!within_zone(actor, npc.x, npc.y, npc.body_radius_cm)) continue;
            aoc::world::ZoneCandidate candidate;
            candidate.actor = actor;
            // What the zone's owner may do to it: a player's permissions
            // toward its class, without a hate map -- a player keeps none
            // here -- from the same resolver a cast asks
            // (`player_permissions_toward`, npc_attacks.inl), which also
            // looks a roster NPC's archetype up in the monster catalog the
            // way `!spawnmonster` does, so a captured template answers the
            // same way here as it does to a cast (review of
            // fix/casts-spare-friendly-creatures: this used to read only
            // `monster_definition`, so a roster villager burned under a
            // zone that a cast already spared). Only ever a player's: a
            // creature's own zone -- the goblin shaman's ooze -- went to
            // `land_creature_zone_tick` above. Nothing where the
            // design data defines none, or the catalog cannot name the
            // archetype: the creature is then read as one the owner may Harm
            // or Hunt -- struck by a hit for enemies or prey, never handed a
            // buff for friends or party unless it is in the owner's party
            // (a stand-in bot, below) (`LingeringZones::reaches`).
            candidate.permissions = paired_zone ? pair_permissions(tick.owner, actor, false, tick.pvp_force, false).value_or(0)
                                                : player_permissions_toward(npc);
            candidate.party = bots_.in_party(npc.id);
            for (const auto& applied : applies) {
                if (!aoc::combat::field_hit_target(definition, effect_records().hit(applied.hit),
                    {candidate.owner, candidate.player, candidate.alive, candidate.permissions.value_or(0), candidate.party})) continue;
                if (!aoc::world::LingeringZones::reaches(applied, candidate)) continue;
                const auto targets = budgets.count(applied.hit);
                if (targets && !budgets.includes(applied.hit, actor)) continue;
                // A hit whose recursion reaches one that spends the zone
                // (`walk_zone_recursion`), or a zone whose ExpireAfterAppliedHits
                // cap is met: the trap snaps shut and goes out before its lifetime.
                const bool spent_here = land_zone_hit_on_creature(tick, applied, actor, npc, key, owner, use, now, targets)
                    || (!tick.ending && lingering_zones_.note_hit(tick.instance));
                if (spent_here) {
                    lingering_zones_.consume(tick.instance);
                    spent.insert(tick.instance);
                    spdlog::info("[Combat] {} is spent on {}: it goes out {:.1f}s early",
                                 tick.name, npc.id, tick.seconds_left);
                    break;
                }
            }
            if (spent.count(tick.instance)) break;
        }
        // A zone spent on a creature does nothing more this pass, to a
        // player standing in it either.
        if (spent.count(tick.instance)) continue;
        for (const auto& player : players) {
            // A dance's field: what it would put on the dancer, the dance
            // already has (world/lingering_zones.h, `ZoneStand`).
            if (tick.spares_owner && player.character == tick.owner) continue;
            if (beyond_zone(player) || !within_zone(player.actor, player.x, player.y, 0)) continue;
            aoc::world::ZoneCandidate candidate;
            candidate.actor = player.actor;
            candidate.player = true;
            candidate.owner = player.character == tick.owner;
            if (paired_zone || !candidate.owner)
                candidate.permissions = zone_player_permissions(player.actor);
            candidate.party = !candidate.owner && party && !duels_.active(player.character)
                              && std::find(party->begin(), party->end(), player.character) != party->end();
            if (tick.record && tick.record->name == "Mage_ArcaneEye" && !candidate.owner && !candidate.party)
                candidate.permissions = candidate.permissions.value_or(0) | aoc::world::combat_action::kHarm;
            for (const auto& applied : applies) {
                if (!aoc::combat::field_hit_target(definition, effect_records().hit(applied.hit),
                    {candidate.owner, candidate.player, candidate.alive, candidate.permissions.value_or(0), candidate.party})) continue;
                if (!aoc::world::LingeringZones::reaches(applied, candidate)) continue;
                const auto targets = budgets.count(applied.hit);
                if (targets && !budgets.includes(applied.hit, player.actor)) continue;
                land_zone_hit_on_player(tick, applied, player, candidate, key, owner, use, now, targets);
                if (!tick.ending) lingering_zones_.note_hit(tick.instance);
                // Spent on this player (`walk_zone_recursion` or ExpireAfterAppliedHits): nothing more this pass.
                if (std::any_of(lingering_zones_.all().begin(), lingering_zones_.all().end(), [&](const auto& zone) {
                        return zone.instance() == tick.instance && zone.consumed();
                    })) {
                    spent.insert(tick.instance);
                    spdlog::info("[Combat] {} is spent on {}: it goes out {:.1f}s early",
                                 tick.name, player.key, tick.seconds_left);
                    break;
                }
            }
            if (spent.count(tick.instance)) break;
        }
        if (paired_zone)
            for (const auto& pet : pets) {
                if (beyond_zone(pet) || !within_zone(pet.actor, pet.x, pet.y, 0)) continue;
                const auto candidate = pet_candidate(pet);
                for (const auto& applied : applies) {
                    if (!pet_hit_allows(applied, candidate)
                        || !aoc::world::LingeringZones::reaches(applied, candidate)) continue;
                    const auto targets = budgets.count(applied.hit);
                    if (targets && !budgets.includes(applied.hit, pet.actor)) continue;
                    land_zone_hit_on_player(tick, applied, pet, candidate, key, owner, use, now, targets);
                }
            }
    }
}

std::vector<GameServer::ZonePlayer> GameServer::zone_players() {
    std::vector<ZonePlayer> out;
    for (auto& [client_key, cs] : clients_) {
        if (cs.phase < ClientState::CONNECTED || !cs.position_current) continue;
        // Its id and whether it is dead, read in place: a snapshot copied every character whole, every combat
        // tick while any zone stands.
        const auto alive_id = character_states_.read(client_key, [](const auto& c) {
            return c.dead() ? std::string{} : c.identity().id;
        });
        if (!alive_id || alive_id->empty() || cs.player_death.shown_dead()) continue;
        const auto& at = *cs.position_current;
        out.push_back({client_key, *alive_id, character_actor(client_key),
                       static_cast<double>(at[0]), static_cast<double>(at[1]), static_cast<double>(at[2])});
    }
    return out;
}

void GameServer::release_zone_effects(const aoc::world::ZoneTick& tick, const std::string& instigator,
                                      std::chrono::steady_clock::time_point now) {
    const uint64_t source_zone = tick.instance;
    // An effect the zone's entry hits put on that never runs out by itself
    // (`bInfiniteDuration`) lasts exactly as long as the target is inside:
    // Void's Silenced_Infinite says no duration and Keith saw it linger
    // after the field went out (round 1, 2026-10-03). Taken off by who put
    // it on (`EffectEngine::release`), with the key the field's hits landed
    // it with: `revoke`, which this used to call, takes off a granted
    // passive and nothing else, so nobody walking out lost anything -- the
    // caster who left an Arcane Circle kept its buff and every element
    // stack its end list takes away (board MR 6 client round, 2026-10-15).
    for (const auto& entry : tick.record->on_enter) {
        const auto* hit = effect_records().hit(entry.hit);
        if (!hit) continue;
        for (const auto& applied : hit->effects) {
            const auto* effect = applied.effect_id ? effect_records().find_by_id(applied.effect_id)
                                                   : effect_records().find(applied.effect);
            if (!effect || !effect->infinite_duration) continue;
            for (const auto actor : tick.targets) {
                if (effects().release(actor, effect->id, instigator, now, source_zone))
                    spdlog::info("[Combat] {} comes off actor {:#x}: it walked out of {}", effect->name, actor,
                                 tick.name);
            }
        }
    }
}

bool GameServer::stands_in(const aoc::world::ZoneTick& tick, uint64_t actor, double x, double y,
                      double body_radius) {
    if (tick.entering || tick.leaving)
        return std::find(tick.targets.begin(), tick.targets.end(), actor) != tick.targets.end();
    return aoc::world::LingeringZones::covers(tick, x, y, body_radius);
}

uint8_t GameServer::unforced_player_permissions() {
    const auto& relationships = relationship_catalog();
    const auto player = aoc::world::player_side(alignment_catalog());
    if (relationships.empty() || player.alignments.empty()) return 0;
    return aoc::world::between_players(relationships.permissions(player, player, false));
}

std::optional<GameServer::ZonePlayer> GameServer::selected_player(ClientState& cs, const std::string& client_key,
                                                                  uint64_t ability_id, bool check_range) {
    if (!cs.help_target().is_valid()) return std::nullopt;
    const auto character = remote_players_.character_at(cs.help_target().ObjectId);
    if (!character || *character == cs.char_id) return std::nullopt;
    for (const auto& player : zone_players()) {
        if (player.key == client_key) continue;
        const auto* other = clients_.find(player.key);
        if (!other || other->char_id != *character) continue;
        const auto permissions = pair_permissions(cs.char_id, player.actor, false, {}, true);
        if (!permissions || !(*permissions & aoc::world::combat_action::kHelp)) return std::nullopt;
        // The reach a creature at that point would be asked: no capsule of a
        // player's pawn is exported (`zone_players`), so a creature's default
        // body stands in for it.
        aoc::world::NpcCombatant at{};
        at.x = player.x;
        at.y = player.y;
        at.z = player.z;
        at.id = player.key;
        at.body_radius_cm = aoc::world::kDefaultNpcBodyRadiusCm;
        if (check_range && !target_in_reach(cs, ability_id, at)) {
            if (const auto* definition = ability_catalog().find(ability_id))
                spdlog::info("[Combat] {} is out of reach to help with {}", player.key, definition->name);
            return std::nullopt;
        }
        // A downed friend is not a help target. Out of reach already falls
        // back to the caster; a corpse must too, or the heal fizzles and a
        // lock-on buff lands on the body.
        if (const auto down = character_states_.snapshot(player.key); down && down->dead) {
            spdlog::info("[Combat] {} is down; help falls back to the caster", player.key);
            return std::nullopt;
        }
        return player;
    }
    return std::nullopt;
}

std::optional<aoc::world::Selection> GameServer::friendly_selection(
    ClientState& cs, const std::string& client_key, uint64_t ability_id) {
    // Resolve exactly the recipient strike_self will choose: a reachable
    // selected player or friendly creature, otherwise the caster. Barrier's activation and its
    // landing must count the same recipient's Barrier_ICD (ability-definitions.json).
    const auto record = aoc::abilities::hit_record_id_for(ability_id, 1, ability_hits());
    const auto selected = selected_friendly_target(cs, client_key, ability_id, record);
    const auto actor = selected ? selected->actor : character_actor(client_key);
    const auto view = effect_world_.view(actor);
    if (!view) return std::nullopt;
    aoc::world::HitCandidate candidate;
    candidate.is_source = !selected;
    candidate.player = !selected || !selected->character.empty();
    candidate.alive = effect_world_.alive(actor);
    const auto permissions = pair_permissions(cs.char_id, actor, false, {}, true);
    if (!permissions) return std::nullopt;
    candidate.permissions = *permissions & aoc::world::combat_action::kHelp;
    if (selected)
        candidate.party = candidate.player ? shares_party(cs, client_key, *selected)
            : npc_combat().find(actor) ? bots_.in_party(selected->key) : false;
    const std::array<double, 3> at = selected
        ? std::array<double, 3>{selected->x, selected->y, selected->z}
        : cs.position_current.value_or(std::array<double, 3>{});
    return aoc::world::Selection{candidate, at, *view};
}

std::optional<GameServer::ZonePlayer> GameServer::selected_friendly_target(
        ClientState& cs, const std::string& client_key, uint64_t ability_id, uint64_t record_id, bool check_range) {
    const auto* definition = ability_catalog().find(ability_id);
    const auto* record = effect_records().hit_by_id(record_id);
    if (!definition || !record) return std::nullopt;
    if (const auto player = selected_player(cs, client_key, ability_id, check_range)) {
        const auto permissions = pair_permissions(cs.char_id, player->actor, false, {}, true);
        if (!permissions) return std::nullopt;
        aoc::world::HitCandidate candidate;
        candidate.player = true;
        candidate.permissions = *permissions;
        candidate.party = shares_party(cs, client_key, *player);
        if (aoc::combat::friendly_hit_target(*definition, *record, candidate)) return player;
        return std::nullopt;
    }
    if (!cs.help_target().is_valid()) return std::nullopt;
    const auto* npc = npc_combat().find(cs.help_target().ObjectId);
    if (npc) {
        if (!npc->alive() || npc->untouchable || !npc->targetable() || !npc_observed(cs, npc->actor_guid)) return std::nullopt;
        const auto permissions = pair_permissions(cs.char_id, npc->actor_guid, false, {}, true);
        if (!permissions) return std::nullopt;
        auto candidate = aoc::world::selected_creature(*permissions);
        candidate.alive = npc->alive();
        candidate.party = bots_.in_party(npc->id);
        if (!aoc::combat::friendly_hit_target(*definition, *record, candidate)
            || (check_range && !target_in_reach(cs, ability_id, *npc))) return std::nullopt;
        return ZonePlayer{npc->id, {}, npc->actor_guid, npc->x, npc->y, npc->z};
    }
    for (const auto& pet : zone_companions()) {
        if (pet.actor != cs.help_target().ObjectId) continue;
        const auto permissions = pair_permissions(cs.char_id, pet.actor, false, {}, true);
        if (!permissions || !combat_actor_reference(client_key, pet.actor)) return std::nullopt;
        auto candidate = aoc::world::selected_creature(*permissions);
        if (!friendly_recipient(*definition, *record, candidate, pet.actor)) return std::nullopt;
        aoc::world::NpcCombatant at{};
        at.x = pet.x; at.y = pet.y; at.z = pet.z;
        at.body_radius_cm = aoc::world::kDefaultNpcBodyRadiusCm;
        if (mount_owner_of(pet.actor)) {
            const auto capsule = mount_capsule(pet.actor);
            if (!capsule) return std::nullopt;
            at.actor_guid = pet.actor;
            at.body_radius_cm = (*capsule)[0];
        }
        if (!check_range || target_in_reach(cs, ability_id, at)) return pet;
    }
    return std::nullopt;
}

std::optional<GameServer::ZonePlayer> GameServer::hostile_selected_player(
    ClientState& cs, const std::string& client_key, uint64_t ability_id) {
    const auto player = selected_hostile_player(cs, client_key);
    if (!player) return std::nullopt;
    // Where the player stands, z too: `target_in_reach` measures the height gap from the body. Left at z 0, a player
    // 10 m from a caster at z 7550 read as ~73 m away and the hit was refused ("out of reach to harm").
    const auto at = player_body(player->actor, player->key, player->x, player->y, player->z);
    if (!target_in_reach(cs, ability_id, at)) {
        if (const auto* definition = ability_catalog().find(ability_id))
            spdlog::info("[Combat] {} is out of reach to harm with {}", player->key, definition->name);
        return std::nullopt;
    }
    return player;
}

std::optional<GameServer::ZonePlayer> GameServer::selected_hostile_player(const ClientState& cs,
                                                                          const std::string& client_key) {
    const auto& target = cs.harm_target();
    if (!target.is_valid()) return std::nullopt;
    const auto character = remote_players_.character_at(target.ObjectId);
    if (!character || *character == cs.char_id) return std::nullopt;
    for (const auto& player : zone_players()) {
        if (player.key == client_key) continue;
        const auto* other = clients_.find(player.key);
        if (!other || other->char_id != *character) continue;
        const auto dead = character_states_.read(player.key, [](const aoc::world::Character& c) { return c.dead(); });
        if (!dead || *dead) return std::nullopt;
        const auto actual = pair_permissions(cs.char_id, player.actor, false, {}, true).value_or(0);
        if (!aoc::world::selection_is_hostile(actual, shares_party(cs, client_key, player))) return std::nullopt;
        return player;
    }
    return std::nullopt;
}

std::optional<GameServer::ZonePlayer> GameServer::reachable_dead_player(
        ClientState& cs, const std::string& client_key, uint64_t ability_id, uint64_t actor) {
    const auto character = character_effects_.character_of(actor);
    const auto key = character ? caster_of(*character) : std::nullopt;
    if (!key || *key == client_key) return std::nullopt;
    const auto* other = clients_.find(*key);
    const auto snapshot = character_states_.snapshot(*key);
    if (!other || other->phase < ClientState::CONNECTED || !other->position_current || !snapshot || !snapshot->dead
        || other->respawn.under_way(snapshot->died_at, std::chrono::steady_clock::now())) return std::nullopt;
    const auto permissions = pair_permissions(cs.char_id, actor, false, {}, true);
    if (!permissions || !(*permissions & aoc::world::combat_action::kHelp)) return std::nullopt;
    aoc::world::NpcCombatant at{};
    at.id = *key;
    at.x = (*other->position_current)[0];
    at.y = (*other->position_current)[1];
    at.z = (*other->position_current)[2];
    at.body_radius_cm = aoc::world::kDefaultNpcBodyRadiusCm;
    if (!target_in_reach(cs, ability_id, at)) return std::nullopt;
    return ZonePlayer{*key, snapshot->identity.id, actor, at.x, at.y, at.z};
}

std::optional<GameServer::ZonePlayer> GameServer::selected_dead_player(
        ClientState& cs, const std::string& client_key, uint64_t ability_id) {
    if (!cs.help_target().is_valid()) return std::nullopt;
    const auto character = remote_players_.character_at(cs.help_target().ObjectId);
    const auto key = character ? caster_of(*character) : std::nullopt;
    return key ? reachable_dead_player(cs, client_key, ability_id, character_actor(*key)) : std::nullopt;
}

bool GameServer::shares_party(const ClientState& cs, const std::string& client_key, const ZonePlayer& player) {
    // Either side in an active duel is out of the party for combat: retail takes both duelists out of their party when
    // the duel starts (aoc_rogue_pvp_duel_20260204_081930.pcap f606, docs/duels.md), and Duel is priority group 4 in
    // PlayerAlignmentContext_Default, above Party's 5. Neither duelist receives party-only buffs or friendly selection
    // from their opponent or from a third party member while the duel stands (#1249).
    if (duels_.active(cs.char_id) || (!player.character.empty() && duels_.active(player.character))) return false;
    // The caster's own party (features/party), read only when the server holds any.
    if (party_service_.has_parties())
        if (const auto party = party_service_.member_ids(cs.char_id);
            party && std::find(party->begin(), party->end(), player.character) != party->end())
            return true;
    // The test bots' party, when the caster stands in it.
    // The names alone, not two whole snapshots: asked for every player a hit or a zone considers.
    const auto caster = character_states_.name_of(client_key);
    if (!caster || !bots_.party_viewer(client_key, *caster)) return false;
    const auto other = character_states_.name_of(player.key);
    return other && bots_.in_party(*other);
}

std::optional<aoc::world::NpcCombatant> GameServer::player_stand_in(const ZonePlayer& player) {
    // The actor a queued hit must name: the one `character_of` knows.
    // `zone_players` reports `character_actor`; an aimed hit falls back
    // to that, and to the bound effect actor when it differs.
    uint64_t actor = player.actor;
    if (!character_effects_.character_of(actor)) {
        if (const auto bound = character_effects_.actor_of(player.character)) actor = *bound;
        else if (const auto bound = character_effects_.actor_of(player.key)) actor = *bound;
        else return std::nullopt;
    }
    // At the player's own z: a reach test reads the height gap off the body (`target_in_reach`, `floor_gap_cm`), and
    // a body left at z 0 is 75 m below a caster at z 7550.
    return player_body(actor, player.key, player.x, player.y, player.z);
}

std::vector<aoc::world::NpcCombatant> GameServer::hostile_players_in(const std::string& client_key, double x,
                                                                     double y, double reach_cm,
                                                                     std::optional<bool> force_override,
                                                                     bool direct_player_source,
                                                                     const std::optional<aoc::pvp::PvpAttackIntent>& aimed) {
    std::vector<aoc::world::NpcCombatant> out;
    // The caster's id is all this reads of it, and the other players' death flag all it
    // reads of them (zone_players() is every player in the zone): not a snapshot's copy of each (perf on the live
    // server, 2026-11-02).
    struct Caster { std::string id; };
    const auto caster = character_states_.read(client_key, [&](const aoc::world::Character& character) {
        return Caster{character.identity().id};
    });
    if (!caster) return out;
    // Every player's body is the default one (`player_stand_in`), which a caller scales by the server's
    // body_radius_scale or leaves as it is: the larger of the two, so the caller's own test sees everyone it takes in.
    const double reach = aoc::world::reach_with_body(reach_cm, aoc::world::kDefaultNpcBodyRadiusCm,
                                                     std::max(config_.combat.body_radius_scale, 1.0));
    // zone_players() has read each one alive already (`ZonePlayer`): the distance is all that is left to ask before
    // the pair rule.
    for (const auto& player : zone_players()) {
        if (player.key == client_key) continue;
        if (aoc::world::beyond_reach(player.x - x, player.y - y, reach)) continue;
        // Native permission resolution uses the actual actors/alignment and controller settings (146C1F6D0); a
        // dev-wide switch cannot replace this answer. Filter before callers price, cap or apply inline. A direct body
        // cast prices the pair with its parent's captured force; every other source reads the current flag.
        const bool targeted = aimed && aimed->attacker == caster->id && aimed->target == player.character;
        const auto permissions = pair_permissions(caster->id, player.actor, false,
                                                  direct_player_source ? force_override : std::optional<bool>{},
                                                  targeted);
        if (!(permissions.value_or(0) & aoc::world::combat_action::kHarm)) continue;
        if (auto body = player_stand_in(player)) out.push_back(std::move(*body));
    }
    return out;
}

std::vector<GameServer::AreaPlayer> GameServer::players_in_area(const ClientState& cs, const std::string& client_key,
                                                                const std::string& targeting, uint8_t targets) {
    std::vector<AreaPlayer> out;
    if (!cs.position_current) return out;
    if (!aoc::abilities::area_names_players(targets)) return out;
    if (!targeting_catalog().volumes_named(targeting)) return out;
    if (!character_states_.snapshot(client_key)) return out;
    const auto& at = *cs.position_current;
    for (auto& player : zone_players()) {
        if (player.key == client_key) continue;
        if (!target_volume_contains(0, targeting, at, cs.facing_deg, player.actor).value_or(false)) continue;
        const auto effective = pair_permissions(cs.char_id, player.actor, false, {}, false);
        if (!effective || !(*effective & aoc::world::combat_action::kHelp)) continue;
        aoc::world::HitCandidate candidate;
        candidate.player = true;
        candidate.permissions = *effective & aoc::world::combat_action::kHelp;
        candidate.party = shares_party(cs, client_key, player);
        if (aoc::world::hit_is_for(targets, 0, 0, candidate)) out.push_back({std::move(player), candidate.party});
    }
    return out;
}

bool GameServer::land_zone_hit_on_creature(const aoc::world::ZoneTick& tick, const aoc::abilities::LingeringHit& applied,
                               uint64_t actor, const aoc::world::NpcCombatant& npc,
                               const std::optional<std::string>& key,
                               const std::optional<aoc::world::CharacterSnapshot>& owner,
                               const std::optional<aoc::world::EffectUse>& use,
                               std::chrono::steady_clock::time_point now, std::optional<size_t> targets) {
    const auto* definition = ability_catalog().find(tick.left_by);
    auto candidate = aoc::world::selected_creature(player_permissions_toward(npc));
    if (key && owner)
        candidate.permissions = pair_permissions(tick.owner, actor, false, tick.pvp_force, false).value_or(0);
    candidate.alive = npc.alive();
    candidate.party = bots_.in_party(npc.id);
    if (!aoc::combat::field_hit_target(definition, effect_records().hit(applied.hit), candidate)) return false;
    if (!aoc::combat::friendly_creature_target(ability_catalog().find(tick.left_by), applied,
            effect_records().hit(applied.hit), damage_catalog().heals(applied.damage), candidate)) return false;
    // The hit's own requirement, asked once for both halves, as for a
    // player (`land_zone_hit_on_player`). Only the engine used to ask
    // it, for the effects, and the damage half went out whatever it
    // said: `Cleric_DivineFlare_EndHit_Retributive`, behind a skill
    // purchase, and `Ranger_VineField`, behind its own eight-second
    // lockout on the target, were dealt on every tick.
    if (const auto* record = effect_records().hit(applied.hit);
        !targets && record && !effects().passes(record->requirement, actor, now, applied.hit,
                                    use ? &*use : nullptr)) {
        spdlog::debug("[Combat] {}'s {} does not land on {}: its requirement", tick.name, applied.hit,
                      npc.id);
        return false;
    }
    const auto before_effects = aoc::world::effect_names(effect_world_, actor);
    std::optional<int64_t> dealt_here;
        std::optional<aoc::abilities::ScaledInputs> priced_here;
    const auto first_hit = zone_first_hit(tick, applied);
    // A field's hit rolls the owner's crit as a direct hit does (`crit_blow`), unless the native DamageMod priced it.
    const auto* owner_client = key ? clients_.find(*key) : nullptr;
    const auto owner_at = owner_client ? owner_client->position_current : std::nullopt;
    const auto field_crit = [&](HitRecords& records, int32_t amount) {
        return static_cast<int32_t>(std::lround(crit_blow(*owner, npc, records.hit, actor, amount,
                                                          records.heal_flags, owner_at)));
    };
    if (first_hit && owner) {
        auto records = first_hit->records;
        const auto amount = field_crit(records, scaled_damage(*owner, first_hit->coefficient, &npc,
                                                              hit_schools(first_hit->records.hit, *owner)));
        priced_here = inputs_just_priced(amount);
        burn(tick, records, actor, amount, key);
        dealt_here = static_cast<int64_t>(amount);
        spdlog::info("[Combat] {}'s first hit lands on {} for {} ({:.2f} x power), not on {}",
                     tick.name, npc.id, amount, first_hit->coefficient, first_hit->paid_stat);
    }
    // The damage half. A hit with no damage record deals none, which is
    // not the same as doing nothing.
    if (!applied.damage.empty()) {
        if (damage_catalog().heals(applied.damage)) {
            heal_in_zone(tick, applied, actor, key, use, targets);
        } else {
            const auto* record = effect_records().hit(applied.hit);
            const auto* magnitude = effect_records().magnitude(applied.damage);
            const bool tagged = owner && record && aoc::abilities::npc_hit_school(record->tags,
                aoc::abilities::DamageMath::sheet_stat(*owner, aoc::world::kPhysicalPowerStat),
                aoc::abilities::DamageMath::sheet_stat(*owner, aoc::world::kMagicalPowerStat)).tagged;
            const bool item_aware = record && record->critical && record->critical->uses_item_tags;
            const bool native_field = owner && use && magnitude && magnitude->stat == "Health"
                && magnitude->damages() && (tagged || item_aware);
            double amount = targets || native_field ? 0 : zone_damage(owner, applied.damage, npc);
            auto confirmed = zone_records(tick, applied);
            if (native_field) {
                auto current_use = *use;
                current_use.owner_key = key;
                const auto priced = native_field_damage(tick, applied, actor, *owner, current_use, now,
                                                      npc_level_factor(*owner, &npc), targets);
                if (!priced) return false;
                if (priced->heal_flags & aoc::protocol::emit::kHitMiss) {
                    confirm_field_miss(tick, applied, actor);
                    return false;
                }
                amount = std::max(0.0, priced->coefficient);
                confirmed.heal_flags = priced->heal_flags;
                confirmed.requested_health = -static_cast<float>(priced->coefficient);
            }
            aoc::net::EffectEngine::Placement placed;
            placed.pvp_force = tick.pvp_force;
            if (targets) placed.num_targets = static_cast<int>(*targets);
            // A field whose damage record is a formula, not a number, is
            // read the way an ability's is, at the landing, against the
            // caster and this creature (`EffectEngine::damage_coefficient`):
            // `Rogue_Caltrops_Tick` is 0.2 to 0.35 of the Rogue's damage a
            // bite, rolled each time, and read as a number it was zero and
            // the caltrops never hurt anything (merge of develop,
            // 2026-09-27; playtest had dealt a flat full hit every 0.2 s).
            if (!native_field && amount <= 0 && owner)
                if (const auto* magnitude = effect_records().magnitude(applied.damage))
                    if (const auto coefficient = effects().damage_coefficient(*magnitude, actor, *owner, now, false, placed);
                        coefficient && *coefficient > 0)
                        amount = scaled_damage(*owner, *coefficient, &npc, hit_schools(applied.hit_id, *owner));
            if (amount > 0 && owner && !native_field) amount = field_crit(confirmed, amount);
            if (amount > 0) {
                    priced_here = inputs_just_priced(amount);
                burn(tick, confirmed, actor, amount, key, native_field);
                dealt_here = static_cast<int64_t>(amount);
            }
        }
    }
    // And the half this server used to drop on the floor.
    // `Mage_MagmaField_LingeringHitBurning` is only ever this half: it
    // applies the burn the ability's own description promises, and the
    // burn deals damage of its own. Each landing under the records that
    // produced it: a burn tick is `Status_BurningStatTick_Dmg`, not the
    // lava hit, and the client reads the number off the magnitude.
    // The requirement was asked above, and the engine is told so rather
    // than asking again: `Tank_IntimidatingAura_LingerHit_StaggerChance`
    // rolled twice would stagger one time in twenty-five, not one in five.
    // What it puts on is bounded by what the field has left
    // (`ZoneTick::seconds_left`): an effect with no clock of its own that
    // a field grants lives as long as the field does.
    for (const auto& dealt : effects().apply_hit(key.value_or(std::string{}), applied.hit, actor, now,
                                                 tick.left_by, {}, /*requirement_passed=*/true,
                                                 tick.seconds_left, tick.instance,
                                                 first_hit ? first_hit->paid_stat : std::string{})) {
        const auto* struck = npc_combat().find(actor);
        if (!owner || !struck || !struck->attackable()) break;
        // Priced on the school its own hit names, as the field's first hit above is: `Auto` took the
        // greater power and its mitigation whatever the hit's Element tag said.
        auto amount = dealt.native_damage ? dealt.coefficient
                                          : scaled_damage(*owner, dealt.coefficient, struck,
                                                          hit_schools(dealt.hit_id, *owner));
        if (amount <= 0) continue;
        HitRecords confirmed{aoc::protocol::emit::AbilityComponentCodec::kAbilityTypeId,
                            tick.left_by, dealt.hit_id, dealt.damage_id};
        if (dealt.native_damage) {
            confirmed.heal_flags = dealt.heal_flags;
            confirmed.requested_health = -static_cast<float>(dealt.coefficient);
        } else amount = field_crit(confirmed, amount);
        burn(tick, confirmed, actor, amount, key, dealt.native_damage);
    }
    aoc::net::HitTrace trace;
    trace.field = fmt::format("{}#{}", tick.name, tick.instance);
    trace.hit = applied.hit;
    trace.target = npc.id;
    trace.damage = dealt_here;
        const auto after_names = aoc::world::effect_names(effect_world_, actor);
        aoc::net::effects_changed(before_effects, after_names, trace.added, trace.removed);
    spdlog::info("{}", aoc::net::hit_line(trace));
        log_hit_event({}, trace, nullptr, after_names, 0, tick.left_by, priced_here,
                      owner ? owner->identity.name : std::string());
    const auto* fired = effect_records().hit(applied.hit);
    return owner && fired && !fired->recursive.empty()
        && walk_zone_recursion(tick, key, use, *fired, actor, npc, now, 0);
}

bool GameServer::walk_zone_recursion(const aoc::world::ZoneTick& tick, const std::optional<std::string>& key,
                         const std::optional<aoc::world::EffectUse>& use,
                         const aoc::abilities::EffectHit& fired, uint64_t origin_actor,
                         const aoc::world::NpcCombatant& origin,
                         std::chrono::steady_clock::time_point now, int depth) {
    if (!key || depth >= kRecursionDepthMax) return false;
    const auto owner = character_states_.snapshot(*key);
    if (!owner) return false;
    bool spends = false;
    for (const auto& link : fired.recursive) {
        const auto* next = effect_records().hit_by_id(link.hit_id);
        if (!next) continue;
        if (next->stat_mods.empty() && next->effects.empty() && next->removes.empty() &&
            next->recursive.empty()) {
            spends = true;
            continue;
        }
        // A link aimed back at the caster is the caster's business, and a
        // field landing it would land it on a mob.
        if (link.targeting == "Default_Self") continue;
        // The struck mob when the link names no area, everyone standing
        // in the area around it when it does -- `walk_recursion`'s rule.
        const auto* area = targeting_catalog().volumes_named(link.targeting);
        std::vector<std::pair<uint64_t, const aoc::world::NpcCombatant*>> candidates;
        std::vector<aoc::world::NpcCombatant> held_players;
        if (!area) {
            candidates.emplace_back(origin_actor, &origin);
        } else {
            const auto* owner_cs = clients_.find(*key);
            const auto* targeting_rec = targeting_catalog().record_named(link.targeting);
            const bool check_los = targeting_rec && targeting_rec->asks_sight_on_hit();
            for (const auto& [actor, npc] : creatures_near_for(tick.owner, origin.x, origin.y, aoc::abilities::bound_of(*area),
                                                              config_.combat.body_radius_scale)) {
                if (!npc.attackable()) continue;
                const double body = npc.body_radius_cm * config_.combat.body_radius_scale;
                const bool inside = std::any_of(area->begin(), area->end(),
                    [&](const aoc::abilities::AbilityReach& shape) {
                        return shape.contains(npc.x - origin.x, npc.y - origin.y, 0.0,
                                              body, 1.0, false, false, npc.floor_cm() - origin.floor_cm());
                    });
                if (!inside) continue;
                if (actor != origin_actor && !(owner_cs ? player_may_harm(*owner_cs, npc) : player_may_harm(npc)))
                    continue;
                if (check_los && actor != origin_actor && !npc_sees_npc(origin, npc, now, false, false))
                    continue;
                candidates.emplace_back(actor, &npc);
            }
            for (const auto& body : hostile_players_in(*key, origin.x, origin.y,
                                                       aoc::abilities::bound_of(*area), tick.pvp_force)) {
                const double radius = body.body_radius_cm * config_.combat.body_radius_scale;
                if (aoc::abilities::inside_any_shape(*area, body.x - origin.x, body.y - origin.y, 0.0, radius, 1.0,
                                                     false, body.floor_cm() - origin.floor_cm()))
                    held_players.push_back(body);
            }
            if (const auto* owner_client = clients_.find(*key)) {
                // Every pet and mount online: one past the area and the widest body is outside it, skipped before
                // `hit_recipient_of` builds its view.
                const double companion_reach = aoc::world::reach_with_body(aoc::abilities::bound_of(*area),
                                                                           widest_zone_body_cm());
                for (const auto& companion : zone_companions()) {
                    if (aoc::world::beyond_reach(companion.x - origin.x, companion.y - origin.y, companion_reach))
                        continue;
                    const auto recipient = hit_recipient_of(*owner_client, *key, companion.actor, tick.pvp_force, false, false);
                    const auto body = pet_owner_of(companion.actor) ? pet_body(companion.actor) : mount_body(companion.actor);
                    if (!recipient || !body || !(recipient->candidate.permissions & aoc::world::combat_action::kHarm)
                        || !combat_actor_reference(*key, companion.actor)) continue;
                    if (aoc::abilities::inside_any_shape(*area, body->x - origin.x, body->y - origin.y, 0.0,
                            body->body_radius_cm, 1.0, false, body->floor_cm() - origin.floor_cm()))
                        held_players.push_back(*body);
                }
            }
            for (const auto& body : held_players)
                candidates.emplace_back(body.actor_guid, &body);
        }
        for (const auto& [actor, npc] : candidates) {
            // The no-area origin bypasses hostile_players_in. Recheck its
            // actual caster/player pair too before apply_hit can add effects.
            // Field recursion keeps the force captured by its originating field.
            const auto* owner_client = clients_.find(*key);
            const auto recipient = owner_client ? hit_recipient_of(*owner_client, *key, actor, tick.pvp_force, false, false) : std::nullopt;
            if (!recipient || !next->applicable_types || !next->life_states
                || !aoc::world::hit_is_for(next->targets, *next->applicable_types, *next->life_states, recipient->candidate))
                continue;
            auto target_use = use;
            if (target_use) {
                target_use->target_candidate = recipient->candidate;
                target_use->target_at = recipient->at;
                target_use->target_facing_deg = recipient->facing_deg;
                target_use->target_is_instigator = actor == character_actor(*key);
            }
            if (!effects().passes(next->requirement, actor, now, next->name, target_use ? &*target_use : nullptr)) {
                spdlog::debug("[Combat] {}'s {} does not land on {}: its requirement", tick.name,
                              next->name, npc->id);
                continue;
            }
            // `!god on`: a player stand-in under it takes neither the blow nor the effects (#928).
            if (npc) if (const auto* god = clients_.find(npc->id); god && god->invulnerable) continue;
            for (const auto& dealt : effects().apply_hit(*key, next->name, actor, now, tick.left_by, {},
                                                         /*requirement_passed=*/true, tick.seconds_left, tick.instance)) {
                HitRecords companion_records{aoc::protocol::emit::AbilityComponentCodec::kAbilityTypeId,
                    tick.left_by, dealt.hit_id, dealt.damage_id};
                companion_records.heal_flags = dealt.heal_flags;
                companion_records.requested_health = dealt.requested_health;
                if (pet_owner_of(actor)) {
                    land_effect_on_pet(*key, actor, dealt, companion_records, tick.left_by);
                    continue;
                }
                if (mount_owner_of(actor)) {
                    land_effect_on_mount(*key, actor, dealt, companion_records, tick.left_by);
                    continue;
                }
                // A player stand-in is not in the creature world. The effects
                // already landed through `apply_hit`; the blow is `land_on_player`,
                // the same road an aimed hit takes, not `burn`.
                const auto school = hit_schools(dealt.hit_id, *owner);
                if (npc && clients_.find(npc->id)) {
                    auto* victim = clients_.find(npc->id);
                    const auto before = character_states_.snapshot(npc->id);
                    const auto modified = dealt.native_damage ? std::optional<double>(dealt.coefficient)
                        : instigator_hit_mod_legacy_amount(*owner, *key, actor, dealt.damage_id, dealt.coefficient);
                    if (!modified) continue;
                    const auto* owner_client = clients_.find(*key);
                    const auto owner_at = owner_client ? owner_client->position_current : std::nullopt;
                    uint8_t crit_flags = 0;
                    const double amount = dealt.native_damage ? dealt.coefficient
                        : before ? crit_blow(*owner, *before, dealt.hit_id, actor,
                                             aoc::abilities::DamageMath::player_blow_on_player(stat_design_.get(),
                                                 *owner, *before, scaled_damage(*owner, *modified, npc, school), school),
                                             crit_flags, owner_at, victim ? victim->position_current : std::nullopt)
                                 : 0;
                    if (victim && before && !before->dead && amount > 0) {
                        // Priced above unless the native formula did it (`dealt.native_damage`): Corruption dampens it.
                        const auto* striker = dealt.native_damage ? nullptr : clients_.find(*key);
                        const double landed = striker
                            ? amount * corruption_dampening_of(striker->char_id, victim->char_id)
                            : amount;
                        const auto at = victim->position_current
                            ? *victim->position_current
                            : std::array<double, 3>{npc->x, npc->y, npc->z};
                        aoc::world::ReactionEvent event;
                        event.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(amount)}};
                        if (crit_flags) event.hit_flags = crit_flags;
                        if (dealt.native_damage) {
                            event.hit_record = dealt.hit_id; event.hit_name = next->name; event.tags = next->tags;
                            event.hit_flags = dealt.heal_flags;
                            event.source_type = aoc::protocol::emit::AbilityComponentCodec::kAbilityTypeId;
                            event.source_record = tick.left_by; event.landing_ability = tick.left_by;
                            event.pvp_force = tick.pvp_force;
                        }
                        // The zone's owner struck, not the creature the recursion came from: a Thorns or a
                        // Reflect answers the caster, and Rogue_DeathsMark_Lethal's instigator check reads it.
                        land_on_player(*victim, npc->id, actor, *before, landed,
                                       {aoc::protocol::emit::AbilityComponentCodec::kAbilityTypeId,
                                        tick.left_by, dealt.hit_id, dealt.damage_id},
                                       event, character_actor(*key), owner->identity.name, next->name, at,
                                       key ? &*key : nullptr);
                    }
                    continue;
                }
                const auto* struck = npc_combat().find(actor);
                if (!struck || !struck->attackable()) break;
                auto amount = dealt.native_damage ? static_cast<int32_t>(std::lround(dealt.coefficient))
                                                  : scaled_damage(*owner, dealt.coefficient, struck, school);
                if (amount <= 0) continue;
                HitRecords confirmed{aoc::protocol::emit::AbilityComponentCodec::kAbilityTypeId,
                                     tick.left_by, dealt.hit_id, dealt.damage_id};
                if (dealt.native_damage) {
                    confirmed.heal_flags = dealt.heal_flags;
                    confirmed.requested_health = -static_cast<float>(dealt.coefficient);
                } else if (const auto* owner_client = clients_.find(*key)) {
                    // A field's child rolls the owner's crit as a direct hit does (`crit_blow`).
                    amount = static_cast<int32_t>(std::lround(crit_blow(*owner, *struck, dealt.hit_id, actor, amount,
                        confirmed.heal_flags, owner_client->position_current)));
                }
                burn(tick, confirmed, actor, amount, key, dealt.native_damage);
            }
            spdlog::info("[Combat] {} recurses from {} into {} on {}", tick.name, origin.id,
                         next->name, npc->id);
            if (walk_zone_recursion(tick, key, use, *next, actor, *npc, now, depth + 1)) spends = true;
        }
    }
    return spends;
}

void GameServer::trace_hit(const std::string& client_key, const ClientState::PendingHit& hit, const std::string& target,
               std::optional<int64_t> damage, const std::vector<std::string>& before,
               const std::vector<std::string>& after) {
    aoc::net::HitTrace trace;
    trace.use = hit.instance;
    trace.key = hit.hit_key;
    trace.t = hit.planned;
    const auto* record = effect_records().hit_by_id(hit_record_of(hit));
    trace.hit = record ? record->name : std::string();
    trace.target = target;
    trace.damage = damage;
    trace.projectile = hit.projectile;
    aoc::net::effects_changed(before, after, trace.added, trace.removed);
    spdlog::info("{}", aoc::net::hit_line(trace));
    log_hit_event(client_key, trace, record, after, hit.animation, hit.ability_id, hit.inputs);
}

/// The same landing for the combat jsonl (net/combat_log_events.h); `after`
/// empty means the target's effects are unknown (it died).
void GameServer::log_hit_event(const std::string& client_key, const aoc::net::HitTrace& trace,
                   const aoc::abilities::EffectHit* record, const std::vector<std::string>& after, int animation,
                   uint64_t ability_id, const std::optional<aoc::abilities::ScaledInputs>& priced,
                   std::string caster) {
    auto& log = aoc::net::CombatLog::instance();
    if (!log.is_open()) return;
    if (caster.empty()) caster = caster_name(client_key);
    aoc::net::HitFacts facts{trace, client_key, {}, std::nullopt, record, after, std::nullopt};
    if (const auto* definition = ability_catalog().find(ability_id)) {
        facts.ability = ability_catalog().label(ability_id);
        if (definition->name.rfind("WeaponCombo_", 0) == 0) facts.combo_step = animation;
    }
    if (trace.damage && priced)
        facts.inputs = aoc::net::DamageInputs{priced->base, priced->power, priced->mitigation, priced->level, priced->result, priced->mult};
    log.emit(aoc::net::hit_event(facts));
}

std::string GameServer::caster_name(const std::string& client_key) {
    return character_states_.name_of(client_key).value_or(std::string());
}

/// A use that landed nothing, for the combat jsonl.
void GameServer::log_miss_event(const ClientState& cs, const std::string& client_key, uint64_t ability_id,
                    const std::string& target, const std::string& why) {
    std::optional<long long> use;
    if (cs.current_use.use) use = cs.current_use.use;
    aoc::net::CombatLog::instance().emit(
        aoc::net::miss_event(client_key, use, ability_catalog().label(ability_id), target, why));
}

void GameServer::land_zone_hit_on_player(const aoc::world::ZoneTick& tick, const aoc::abilities::LingeringHit& applied,
                             const ZonePlayer& player, const aoc::world::ZoneCandidate& candidate,
                             const std::optional<std::string>& key,
                             const std::optional<aoc::world::CharacterSnapshot>& owner,
                             const std::optional<aoc::world::EffectUse>& use,
                             std::chrono::steady_clock::time_point now, std::optional<size_t> targets) {
    // Still standing: an earlier hit of this same pass may have been the
    // last, and a player who logged out is no longer bound to the actor.
    if (!effect_world_.alive(player.actor)) return;
    const auto* definition = ability_catalog().find(tick.left_by);
    const bool pet = pet_owner_of(player.actor).has_value();
    const bool mount = mount_owner_of(player.actor).has_value();
    const auto* magnitude = effect_records().magnitude(applied.damage);
    const auto* applied_record = effect_records().hit(applied.hit);
    const bool tagged = owner && applied_record && aoc::abilities::npc_hit_school(applied_record->tags,
        aoc::abilities::DamageMath::sheet_stat(*owner, aoc::world::kPhysicalPowerStat),
        aoc::abilities::DamageMath::sheet_stat(*owner, aoc::world::kMagicalPowerStat)).tagged;
    const bool item_aware = applied_record && applied_record->critical && applied_record->critical->uses_item_tags;
    const bool native_field = owner && use && magnitude && magnitude->damages() && (tagged || item_aware);
    if (!aoc::combat::field_hit_target(definition, effect_records().hit(applied.hit),
        {candidate.owner, candidate.player, candidate.alive, candidate.permissions.value_or(0), candidate.party})) return;
    if (const auto* record = effect_records().hit(applied.hit);
        !targets && record && !effects().passes(record->requirement, player.actor, now, applied.hit,
                                    use ? &*use : nullptr)) {
        spdlog::debug("[Combat] {}'s {} does not land on {}: its requirement", tick.name, applied.hit,
                      player.key);
        return;
    }
    if (pet && native_field) {
        if (!key || !owner || !use) return;
        if (!land_field_on_pet(tick, applied, player.actor, *key, *owner, *use, now, targets)) return;
        if (!effect_world_.alive(player.actor)) return;
    } else if (native_field) {
        if (!owner || !use) return;
        const auto priced = native_field_damage(tick, applied, player.actor, *owner, *use, now, 1, targets);
        if (!priced) return;
        if (priced->heal_flags & aoc::protocol::emit::kHitMiss) {
            confirm_field_miss(tick, applied, player.actor);
            // A dodge's Evasion ends on the miss it bought (General_Stamina_Dodge_Evasion_Fragility); `!god on`
            // drops the swing before it lands, as npc_attacks does.
            if (const auto* struck = clients_.find(player.key); !struck || !struck->invulnerable)
                effects().owner_evaded(player.actor);
            return;
        }
        auto confirmed = zone_records(tick, applied);
        confirmed.heal_flags = priced->heal_flags;
        confirmed.requested_health = -static_cast<float>(priced->coefficient);
        if (mount) {
            if (!key) return;
            auto damage = *priced;
            damage.pvp_force = tick.pvp_force;
            land_effect_on_mount(*key, player.actor, damage, confirmed, tick.left_by);
            if (!effect_world_.alive(player.actor)) return;
        } else
            strike_player_in_zone(tick, confirmed, player, priced->coefficient, owner, nullptr, targets, true);
    } else if (!applied.damage.empty()) {
        if (damage_catalog().heals(applied.damage))
            heal_in_zone(tick, applied, player.actor, key, use, targets);
        else if (aoc::world::LingeringZones::harms(candidate)) {
            auto coefficient = damage_catalog().base_for(applied.damage);
            if ((targets || !(coefficient > 0)) && owner) {
                aoc::net::EffectEngine::Placement placed;
                placed.pvp_force = tick.pvp_force;
                if (targets) placed.num_targets = static_cast<int>(*targets);
                const auto* magnitude = effect_records().magnitude(applied.damage);
                coefficient = magnitude ? effects().damage_coefficient(*magnitude, player.actor, *owner,
                    now, false, placed).value_or(0.0f) : 0.0f;
            }
            if ((pet || mount) && key && magnitude) {
                EffectDamage damage{applied.hit, applied.hit_id, magnitude->id, coefficient};
                damage.pvp_force = tick.pvp_force;
                const auto confirmed = zone_records(tick, applied);
                if (pet) land_effect_on_pet(*key, player.actor, damage, confirmed, tick.left_by);
                else land_effect_on_mount(*key, player.actor, damage, confirmed, tick.left_by);
                if (!effect_world_.alive(player.actor)) return;
            } else
                strike_player_in_zone(tick, zone_records(tick, applied), player, coefficient, owner, nullptr, targets);
        }
        else
            spdlog::debug("[Combat] {}'s {} deals {} nothing: one player's zone does not harm another",
                          tick.name, applied.hit, player.key);
    }
    const auto first_hit = zone_first_hit(tick, applied);
    if (first_hit && aoc::world::LingeringZones::harms(candidate))
        strike_player_in_zone(tick, first_hit->records, player, first_hit->coefficient, owner, nullptr, targets);
    const auto& records = effect_records();
    std::function<bool(const aoc::abilities::EffectRecord&)> admits;
    if (!(tick.seconds_left > 0))
        admits = [&records](const aoc::abilities::EffectRecord& record) {
            return aoc::abilities::record_end(record, records) != aoc::abilities::EffectEnd::Nothing;
        };
    const auto dealt = effects().apply_hit(
        key.value_or(std::string{}), applied.hit, player.actor, now, tick.left_by, std::move(admits),
        /*requirement_passed=*/true, tick.seconds_left, tick.instance,
        first_hit ? first_hit->paid_stat : std::string{});
    if (!aoc::world::LingeringZones::harms(candidate)) return;
    for (const auto& one : dealt) {
        HitRecords confirmed{aoc::protocol::emit::AbilityComponentCodec::kAbilityTypeId,
                             tick.left_by, one.hit_id, one.damage_id};
        if (one.native_damage) {
            confirmed.heal_flags = one.heal_flags;
            confirmed.requested_health = -static_cast<float>(one.coefficient);
            if (one.confirmation_source) {
                confirmed.source_type = one.confirmation_source->type;
                confirmed.source = one.confirmation_source->record;
            }
        }
        strike_player_in_zone(tick, confirmed, player, one.coefficient, owner, nullptr, {}, one.native_damage);
    }
    // What the field's hit fires in turn, as on a creature (`land_zone_hit_on_creature`): a Bear Trap's bite roots
    // and snaps the trap shut (Ranger_BearTrap_TripHit -> _Root -> _Consume). Without it the trap bit a player every
    // tick for its whole life and never rooted. The caller stops the spent zone for the rest of the pass.
    const auto* fired = effect_records().hit(applied.hit);
    if (candidate.player && owner && fired && !fired->recursive.empty()
        && walk_zone_recursion(tick, key, use, *fired, player.actor,
               player_body(player.actor, player.key, player.x, player.y, player.z), now, 0))
        lingering_zones_.consume(tick.instance);
}

void GameServer::heal_in_zone(const aoc::world::ZoneTick& tick, const aoc::abilities::LingeringHit& applied,
                  uint64_t actor, const std::optional<std::string>& key,
                  const std::optional<aoc::world::EffectUse>& use, std::optional<size_t> targets) {
    auto base = damage_catalog().base_for(applied.damage);
    const auto caster = key ? character_states_.snapshot(*key) : std::nullopt;
    const auto now = aoc::world::EffectClock::now();
    uint8_t heal_flags = 0;
    double critical_multiplier = 1;
    aoc::world::ReactionEvent event;
    if (use && caster)
        if (const auto* record = effect_records().hit(applied.hit)) {
            auto critical_use = *use;
            critical_use.owner_key = key;
            const auto critical = effects().native_heal_critical(*record, actor, critical_use, now);
            heal_flags = critical.flags;
            critical_multiplier = critical.multiplier;
            event.hit_flags = heal_flags;
        }
    {
        if (targets) event.num_targets = static_cast<int>(*targets);
        const auto* magnitude = effect_records().magnitude(applied.damage);
        base = magnitude && use ? effects().heal_coefficient(*magnitude, actor, *use,
            now, &event).value_or(0.0f) : 0.0f;
    }
    if (!use || !(base > 0)) return;
    const auto amount = effects().scaled_heal(base, *use, actor);
    if (!amount) return;
    const auto requested = static_cast<float>(*amount * critical_multiplier);
    const auto restored = effect_world_.restore(actor, requested);
    EffectDamage shown{applied.hit, applied.hit_id, applied.damage_id, base};
    auto confirmed = zone_records(tick, applied);
    confirmed.heal_flags = heal_flags;
    bool can_confirm = true;
    if (caster) {
        shown.requested_health = confirmed.requested_health = requested;
        shown.heal_flags = heal_flags;
        // The capture names the lingering record and its actually opened
        // actor, rather than the ability/caster (Divine Flare frame 393).
        if (tick.record && tick.record->name == "Cleric_DivineFlare_Zone") {
            confirmed.source_type = aoc::abilities::AbilityHitCatalog::kLingeringType;
            confirmed.source = tick.record->id;
            confirmed.predicted = false;
            if (const auto* client = key ? clients_.find(*key) : nullptr) {
                const auto opened = client->lingering_actor.find(tick.instance);
                if (opened != client->lingering_actor.end()) confirmed.actor_source = opened->second;
            }
            // An uncompleted ActorOpen is not a resolvable Source.
            can_confirm = confirmed.actor_source != 0;
        }
    }
    if (can_confirm && (restored > 0 || shown.requested_health))
        show_effect_heal(key.value_or(std::string{}), actor, shown, restored, tick.left_by, &confirmed);
    // OwnerHits belongs to the caster even when the field healed an ally.
    // Keep the requested and effective Health separate for overhealing.
    if (!caster) return;
    // The captured Flare's hit event keeps its Lingering source record too;
    // the ability that placed it remains separate cast attribution.
    event.source_type = confirmed.source_type;
    event.source_record = confirmed.source;
    event.landing_ability = tick.left_by;
    event.hit_record = applied.hit_id;
    event.hit_name = applied.hit;
    if (const auto* record = effect_records().hit(applied.hit)) event.tags = record->tags;
    event.stat_mods.emplace_back(aoc::world::kHealthStat, requested);
    event.effective_stat_mods.emplace_back(aoc::world::kHealthStat, restored);
    if (key) {
        effects().owner_hits(*key, character_actor(*key), event, {actor});
        effects().applying_hit_reactions(*key, character_actor(*key), event, {actor});
    }
}

void GameServer::show_lingering_zones(std::chrono::steady_clock::time_point now) {
    if (lingering_zones_.all().empty()) return;
    // Zone by zone, then the connections: what a zone needs of its owner is asked once a pass, not once per connection
    // (a creature zone's owner was a walk of every combatant for each of them: the combat loop stood still for 90 s at
    // 72 players on 2026-11-01, zombies' PlagueVomit zones standing). Each connection still meets the zones in their own
    // order, so its channels are handed out as before.
    const double reach = player_radius_cm();
    const double reach_sq = reach * reach;
    for (const auto& zone : lingering_zones_.all()) {
        if (!zone.visible(now)) continue;
        // A creature's zone (`leave_creature_zones`) only to a connection
        // its creature is open on: a field's channel is never reused and
        // a shaman throws every few seconds.
        const auto* creature = zone.creature() ? npc_combat().find_id(zone.owner()) : nullptr;
        if (zone.creature() && !creature) continue;
        const auto caster = caster_of(zone.owner());
        if (caster) {
            // Wait one tick for the caster's queued init hit (e.g. Tank_Aegis_Init)
            // to apply the backing self-buff before opening the zone actor.
            if (const auto* owner_cs = clients_.find(*caster);
                owner_cs && aoc::combat::ZoneExpiryGate::awaiting_init_hit(
                    zone.record().expire_if, zone.left_by(), owner_cs->pending_hits))
                continue;
        }
        for (auto& [client_key, cs] : clients_) {
            if (cs.phase < ClientState::CONNECTED) continue;
            if (cs.lingering_shown.count(zone.instance())) continue;
            if (zone.creature() && !npc_observed(cs, creature->actor_guid)) continue;
            // Anyone else's zone only to a connection within the radius other players' bodies are drawn in
            // (`remote_players_`, `player_radius_cm`), as UE opens an actor to the connections it is relevant to:
            // every zone went to every connection in the world, each on a channel of its own. One that comes into
            // range later is opened then; a connection with no position yet keeps being shown everything.
            if (!zone.creature() && cs.position_current) {
                const double dx = (*cs.position_current)[0] - zone.x(), dy = (*cs.position_current)[1] - zone.y();
                if (dx * dx + dy * dy > reach_sq) continue;
            }
            const auto instigator = caster
                ? combat_actor_reference(client_key, character_actor(*caster)) : std::nullopt;
            // Attached/origin-dependent FX need the caster this viewer actually
            // knows (LingeringZone::reads_instigator, docs/fix-patterns.md P91).
            // A remote viewer never opens the caster's private owner pawn.
            if (!zone.creature() && (zone.record().reads_instigator() || zone.record().follows_owner())
                && !instigator) continue;
            if (zone.record().name == "Tank_Aegis") {
                // The attached bubble needs its actual mesh parent. Leave
                // the open pending until this viewer has that actor; never
                // consume a channel for a private pawn/root substitute.
                if (!instigator || !zone.record().attachment_offset) continue;
            }
            PendingZoneActor waiting;
            waiting.client_key = client_key;
            waiting.ticket_serial = cs.ticket_serial;
            waiting.addr = cs.addr;
            if (cs.lingering_next_channel >= aoc::net::kPopulationFirstChannel) {
                spdlog::warn("[Combat] Lingering actor channels exhausted for {}", client_key);
                continue;
            }
            const auto channel = cs.lingering_next_channel++;
            cs.lingering_shown.emplace(zone.instance(), channel);
            if (zone.record().name == "Tank_Aegis" || zone.record().name == "Tank_AbsorptionField")
                cs.lingering_unopened.insert(zone.instance());
            // Where it is opened, so `move_following_zones` measures the
            // first move from the point the client was actually sent.
            cs.lingering_seen_at[zone.instance()] = {zone.x(), zone.y()};
            waiting.channel = channel;
            waiting.instance = zone.instance();
            waiting.x = zone.x(); waiting.y = zone.y(); waiting.z = zone.z();
            waiting.name = zone.record().name;
            waiting.actor_class = zone.record().actor.empty()
                ? aoc::protocol::emit::LingeringEffectCodec::kClassPath
                : zone.record().actor;
            // `EAbilitySystemOrientation` Owner or Instigator means the
            // thing faces the way the caster was facing, which is the
            // difference between a wall across the corridor and a wall
            // along it (LingeringZone::faces_caster, #175); `Target`-oriented
            // directional box zones (e.g. `CyclopsShaman_RootFissures`) also
            // open at their placement yaw so client visuals align with server
            // `StandingZone::covers` boxes (`LingeringZone::uses_placement_yaw`).
            if (zone.record().uses_placement_yaw())
                waiting.yaw = zone.owner_yaw();
            waiting.state.record = zone.record().id;
            if (zone.record().name == "Tank_Aegis" || zone.record().name == "Tank_AbsorptionField")
                // All five complete retail bubble opens carry h1 u32 zero,
                // even though their actors' NetGUID server IDs differ.
                waiting.state.auth_server_id = 0;
            waiting.state.source_record = zone.left_by();
            waiting.state.source_type =
                aoc::protocol::emit::AbilityComponentCodec::kAbilityTypeId;
            if (zone.record().name == "Tank_AbsorptionField") {
                // Four complete retail opens name the projectile that
                // created this ground field, not the ability that launched it.
                std::set<uint64_t> sources;
                if (const auto* keys = ability_hits().find(zone.left_by()))
                    for (const auto& [key, projectile] : keys->projectiles) {
                        (void)key;
                        if (const auto* hits = ability_hits().projectile_hits(projectile))
                            for (const auto hit_id : *hits) {
                                const auto* hit = effect_records().hit_by_id(hit_id);
                                if (!hit) continue;
                                for (const auto* spawned : lingering_catalog().spawned_by(hit->name))
                                    if (spawned->id == zone.record().id) sources.insert(projectile);
                            }
                    }
                waiting.state.source_record = sources.size() == 1 ? *sources.begin() : 0;
                waiting.state.source_type = sources.size() == 1
                    ? aoc::abilities::AbilityHitCatalog::kProjectileType : 0;
                if (sources.size() != 1)
                    spdlog::warn("[Combat] Absorption field {} has no unique actual projectile source", zone.instance());
            }
            // The caster as this viewer knows it, which the field's FX
            // resolves through (protocol/emit/lingering_effect_codec.h).
            // Its two FGuids must be valid, stable for the zone's life and
            // different from each other: retail's are opaque and differ
            // per zone from the same caster.
            if (caster) {
                // Static field FX can run without an Instigator when the
                // caster is outside this viewer's relevance.
                waiting.state.instigator = instigator;
                // Attached player auras hang on `CharacterMesh0` (feet) rather
                // than the capsule root (+98 cm), matching protocol observations
                // (`Tank_Aegis` [-150,0,0], `Tank_IronAura` [0,0,0], and
                // `Mage_ArcaneEye` [0,0,+98]). `RelativeScale3D` travels with
                // `attached_to` so the client never draws the field at zero size.
                if (zone.record().follows_owner() && instigator) {
                    waiting.state.attached_to = *instigator;
                    waiting.state.attached_component =
                        aoc::protocol::emit::CaravanOpenCodec::character_mesh(*instigator);
                    waiting.state.attachment_offset =
                        aoc::world::LingeringZonePlacement::attachment_offset_for(zone.record());
                }
            } else if (creature) {
                // A field stood with no cast behind it has no caster's client to
                // run the hit that leaves it: it is drawn only with its owner named.
                waiting.state.instigator = {creature->actor_guid, creature->server_id, creature->randomizer};
                if (zone.record().follows_owner())
                    waiting.state.attached_to = *waiting.state.instigator;
            }
            waiting.state.effect_guid = zone_guid_words(zone.instance(), 1);
            waiting.state.zone_inst_guid = zone_guid_words(zone.instance(), 2);
            std::lock_guard<std::mutex> lk(zone_actor_mu_);
            zone_actors_.push_back(std::move(waiting));
        }
    }
}

void GameServer::erupt_shown_zones() {
    size_t total_shown = 0;
    size_t total_erupted = 0;
    for (const auto& [client_key, cs] : clients_) {
        (void)client_key;
        if (cs.phase < ClientState::CONNECTED) continue;
        total_shown += cs.lingering_shown.size();
        total_erupted += cs.lingering_erupted.size();
    }
    const uint64_t standing_rev = lingering_zones_.topology_revision();
    if (!zone_visibility_.needs_erupt_pass(standing_rev, total_shown, total_erupted)) return;
    bool any_pending_retry = false;
    for (auto& [client_key, cs] : clients_) {
        if (cs.phase < ClientState::CONNECTED) continue;
        if (cs.lingering_shown.empty() || cs.lingering_shown.size() <= cs.lingering_erupted.size()) continue;
        for (const auto& [instance, channel] : cs.lingering_shown) {
            if (cs.lingering_erupted.count(instance)) continue;
            const auto zone = std::find_if(lingering_zones_.all().begin(), lingering_zones_.all().end(),
                [&](const auto& standing) { return standing.instance() == instance; });
            // Native Tick increments this separate counter only after a
            // secondary tracking FX activation. Known null has none; a
            // known record also needs its actual activation, not a guessed1.
            // Unread foreign metadata keeps the existing manual send.
            if (zone != lingering_zones_.all().end()
                && zone->record().delayed_tracking_activation_fx.has_value()) continue;
            // Only marked once it has actually gone: the open is queued
            // here and drained later without the lock, so on the tick a
            // field appears its channel has no sequence yet and
            // `send_reliable_blocks` refuses. Leaving it unmarked makes
            // that a wait rather than a miss -- it goes on the next pass,
            // which is exactly the tick-later this wants anyway.
            const auto block = aoc::protocol::emit::LingeringEffectCodec::actor_block(
                aoc::protocol::emit::LingeringEffectCodec::activation_fx(1));
            if (send_reliable_blocks(cs, cs.addr, client_key, channel, block)) {
                cs.lingering_erupted.insert(instance);
                ++total_erupted;
                spdlog::info("[Combat] Field {} erupts for {} (ch {})", instance,
                             client_key, channel);
            } else {
                any_pending_retry = true;
            }
        }
    }
    zone_visibility_.record_erupt_pass(standing_rev, total_shown, total_erupted, any_pending_retry);
}

void GameServer::move_following_zones() {
    namespace emit = aoc::protocol::emit;
    std::vector<std::pair<std::string, uint64_t>> failed;
    {
        std::lock_guard<std::mutex> lk(zone_actor_mu_);
        failed.swap(zone_actors_failed_);
    }
    for (const auto& [key, instance] : failed)
        if (auto* client = clients_.find(key)) client->lingering_unopened.insert(instance);
    if (!lingering_zones_.has_following_zones()) return;
    for (auto& [client_key, cs] : clients_) {
        if (cs.phase < ClientState::CONNECTED || cs.lingering_shown.empty()) continue;
        for (const auto& zone : lingering_zones_.all()) {
            if (!zone.record().follows_owner()) continue;
            const auto shown = cs.lingering_shown.find(zone.instance());
            if (shown == cs.lingering_shown.end() || cs.lingering_unopened.count(zone.instance())) continue;
            const auto seen = cs.lingering_seen_at.find(zone.instance());
            if (seen == cs.lingering_seen_at.end()) continue;
            // This server's threshold for sending another zone position, in cm.
            if (std::hypot(zone.x() - seen->second[0], zone.y() - seen->second[1]) < 10.0) continue;
            emit::ActorMovement at;
            at.x = zone.x(); at.y = zone.y(); at.z = zone.z();
            if (!send_unreliable_block(cs, cs.addr, client_key, shown->second,
                                       emit::ActorMovementCodec::content_block(at)))
                continue;
            seen->second = {zone.x(), zone.y()};
            spdlog::debug("[Combat] Field {} moved to ({:.0f}, {:.0f}) on {} (ch {})", zone.record().name,
                          zone.x(), zone.y(), client_key, shown->second);
        }
    }
}

void GameServer::close_finished_zones() {
    size_t total_shown = 0;
    for (const auto& [client_key, cs] : clients_) {
        (void)client_key;
        total_shown += cs.lingering_shown.size();
    }
    const uint64_t standing_rev = lingering_zones_.topology_revision();
    if (!zone_visibility_.needs_close_pass(standing_rev, total_shown)) return;
    // Match the actual queued session/channel, not merely a reused address.
    // An initial native bubble open still delivering must finish before a
    // close can name that actor on the client (PopulationDelivery policy).
    std::set<std::tuple<std::string, uint64_t, uint64_t, uint32_t>> pending_bubbles;
    {
        std::lock_guard<std::mutex> pending(zone_actor_mu_);
        for (const auto& open : zone_actors_)
            if (open.name == "Tank_Aegis" || open.name == "Tank_AbsorptionField")
                pending_bubbles.emplace(open.client_key, open.ticket_serial, open.instance, open.channel);
    }
    std::set<uint64_t> standing;
    for (const auto& zone : lingering_zones_.all()) standing.insert(zone.instance());
    size_t remaining_shown = 0;
    bool had_deferred_bubbles = false;
    for (auto& [client_key, cs] : clients_) {
        if (cs.lingering_shown.empty()) continue;
        for (auto it = cs.lingering_shown.begin(); it != cs.lingering_shown.end();) {
            if (standing.count(it->first)) { ++it; continue; }
            if (pending_bubbles.contains({client_key, cs.ticket_serial, it->first, it->second})) {
                had_deferred_bubbles = true;
                ++it;
                continue;
            }
            cs.lingering_erupted.erase(it->first);
            cs.lingering_actor.erase(it->first);
            cs.lingering_seen_at.erase(it->first);
            cs.lingering_unopened.erase(it->first);
            // Kept for resending, as a population close is: a lost one left
            // the field on screen, and nothing opens its index again for a
            // resend to land on (send_channel_close, CloseKept).
            if (send_channel_close(cs, cs.addr, client_key, it->second, CloseKept::Kept))
                spdlog::info("[Combat] Field {} taken off {} (ch {})", it->first,
                             client_key, it->second);
            it = cs.lingering_shown.erase(it);
        }
        remaining_shown += cs.lingering_shown.size();
    }
    zone_visibility_.record_close_pass(standing_rev, remaining_shown, had_deferred_bubbles);
}

void GameServer::drain_zone_actors() {
    std::vector<PendingZoneActor> queued;
    {
        std::lock_guard<std::mutex> lk(zone_actor_mu_);
        if (zone_actors_.empty()) return;
        queued.swap(zone_actors_);
    }
    std::vector<PendingZoneActor> retry_bubbles;
    for (auto& waiting : queued) {
        // The two native bubbles use a session-fenced prepared open.
        // Every other field uses the emitter path below.
        if (waiting.name == "Tank_Aegis" || waiting.name == "Tank_AbsorptionField") {
            if (!waiting.actor && waiting.delivery.fragments.empty()) {
                try {
                    const auto block = allocate_player_block("class:zone:" + std::to_string(waiting.instance));
                    if (!block.is_valid()) throw std::runtime_error("native bubble NetGUID allocation failed");
                    const auto actor = aoc::net::NpcEmitter::mint(block, 0, false).actor;
                    const auto properties = aoc::protocol::emit::LingeringEffectCodec::initial_state(waiting.state);
                    std::vector<aoc::protocol::emit::ExportEntry> exports;
                    if (waiting.state.attached_component.is_valid())
                        exports.push_back(aoc::protocol::emit::CaravanRideCodec::character_mesh_export(
                            waiting.state.attached_to, 3094778671u));
                    aoc::protocol::emit::BunchWriter payload;
                    size_t split = 0;
                    aoc::net::NpcEmitter::build_class_payload(waiting.actor_class, actor,
                        waiting.x, waiting.y, waiting.z, waiting.yaw, payload, &split,
                        &properties, nullptr, std::move(exports));
                    waiting.delivery.fragments = aoc::net::NpcEmitter::open_fragments(
                        payload, split, waiting.channel, aoc::net::NpcEmitter::kFirstChannelSequence);
                    waiting.actor = actor.ObjectId;
                } catch (const std::exception& error) {
                    spdlog::warn("[Combat] {} open could not be prepared: {}", waiting.name, error.what());
                }
            }
            // Validate and send under ONE connection lock. An earlier
            // unlocked check or the post-send receipt cannot fence a new
            // session that reuses this key/address/channel.
            std::lock_guard<std::mutex> connection(client_mu_);
            auto* client = clients_.find(waiting.client_key);
            if (!client || client->phase != ClientState::CONNECTED
                || client->ticket_serial != waiting.ticket_serial) continue;
            const auto shown = client->lingering_shown.find(waiting.instance);
            if (shown == client->lingering_shown.end() || shown->second != waiting.channel) continue;
            const auto forget_unsent = [&] {
                client->lingering_shown.erase(waiting.instance);
                client->lingering_actor.erase(waiting.instance);
                client->lingering_unopened.erase(waiting.instance);
                client->lingering_seen_at.erase(waiting.instance);
                client->lingering_erupted.erase(waiting.instance);
                // The monotonic channel allocator is never rewound.
            };
            const auto field = std::find_if(lingering_zones_.all().begin(), lingering_zones_.all().end(),
                [&](const auto& zone) { return zone.instance() == waiting.instance; });
            const auto now = aoc::world::EffectClock::now();
            bool live = field != lingering_zones_.all().end() && field->record().id == waiting.state.record
                && field->visible(now) && !field->expired(now);
            bool parent_ready = waiting.name != "Tank_Aegis";
            if (live && waiting.name == "Tank_Aegis") {
                const auto caster = caster_of(field->owner());
                const auto state = caster ? character_states_.snapshot(*caster) : std::nullopt;
                const auto parent = caster ? combat_actor_reference(waiting.client_key, character_actor(*caster))
                    : std::nullopt;
                const auto equal = [](const auto& a, const auto& b) {
                    return a.ObjectId == b.ObjectId && a.ServerId == b.ServerId && a.Randomizer == b.Randomizer;
                };
                parent_ready = parent && waiting.state.instigator
                    && equal(*parent, *waiting.state.instigator) && equal(*parent, waiting.state.attached_to)
                    && equal(aoc::protocol::emit::CaravanOpenCodec::character_mesh(*parent),
                        waiting.state.attached_component);
                // Cancellation can remove the self buff before the next
                // field tick projects ExpireIf into the logical zone list.
                const auto* owner_cs = caster ? clients_.find(*caster) : nullptr;
                if (owner_cs && aoc::combat::ZoneExpiryGate::awaiting_init_hit(
                        field->record().expire_if, field->left_by(), owner_cs->pending_hits)) {
                    live = true;
                } else if (state) {
                    auto use = effects().use_of(*state, 1.0f, true);
                    use.owner_key = *caster; use.target_is_instigator = true;
                    const auto expired = effects().number_of(field->record().expire_if, character_actor(*caster),
                        now, field->record().name + " queued expiry", &use);
                    live = expired && *expired == 0;
                } else live = false;
            }
            const bool started = waiting.delivery.next != 0;
            if (!waiting.actor || waiting.delivery.fragments.empty()
                || (!started && (!live || !parent_ready))) {
                if (!started) forget_unsent();
                continue;
            }
            // Existing PopulationDelivery/RemotePlayers policy: a transport
            // failure resumes the SAME immutable chain. Once started, finish
            // it before the normal expired-field close; never close a client
            // channel whose initial open has not completed. Session fencing
            // above applies on EVERY retry, including started chains.
            const bool completed = waiting.delivery.deliver([&](const auto& fragment) {
                return send_kept(*client, client->addr, waiting.client_key, waiting.channel,
                    std::span<const aoc::protocol::emit::BunchWriter>(&fragment, 1));
            });
            if (!completed) {
                retry_bubbles.push_back(std::move(waiting));
                continue;
            }
            if (aoc::combat::remember_zone_actor(
                    {waiting.ticket_serial, waiting.instance, waiting.channel, waiting.actor},
                    client->ticket_serial, true, client->lingering_shown, client->lingering_actor)) {
                client->lingering_unopened.erase(waiting.instance);
                spdlog::info("[Combat] {} shown to {} on ch {} (session-fenced actor {:#x})",
                    waiting.name, waiting.client_key, waiting.channel, waiting.actor);
            }
            continue;
        }
        // The actor and what it is. The handles are the ones the client
        // named when a single-bool probe asked it to
        // (protocol/emit/lingering_effect_codec.h): it answered
        // "Property=SourceRecordGuid, Parent=16, Cmd=24, ReadHandle=25",
        // which fixes the block and agrees with all three refusals before
        // it.
        const auto properties =
            aoc::protocol::emit::LingeringEffectCodec::initial_state(waiting.state);
        aoc::net::NpcEmitter emitter(*this, waiting.client_key);
        aoc::net::NpcSpawnReceipt receipt;
        std::vector<aoc::protocol::emit::ExportEntry> extra_exports;
        if (waiting.state.attached_component.is_valid())
            extra_exports.push_back(aoc::protocol::emit::CaravanRideCodec::character_mesh_export(
                waiting.state.attached_to, 3094778671u));
        if (!emitter.spawn_class(waiting.addr, "zone:" + std::to_string(waiting.instance),
                                 waiting.actor_class.c_str(),
                                 waiting.x, waiting.y, waiting.z, waiting.yaw,
                                 waiting.channel, &receipt, &properties, std::move(extra_exports))) {
            spdlog::warn("[Combat] {} could not be shown to {}", waiting.name,
                         waiting.client_key);
            std::lock_guard<std::mutex> lk(zone_actor_mu_);
            zone_actors_failed_.emplace_back(waiting.client_key, waiting.instance);
            continue;
        }
        // ActorOpen sends without client_mu_. Publish its receipt only after
        // taking that lock again, and only into the session that queued it.
        // A reconnect can reuse the address, field instance and channel.
        {
            std::lock_guard<std::mutex> lk(client_mu_);
            if (auto* client = clients_.find(waiting.client_key))
                aoc::combat::remember_zone_actor(
                    {waiting.ticket_serial, waiting.instance, waiting.channel, receipt.actor_netguid},
                    client->ticket_serial, client->phase == ClientState::CONNECTED,
                    client->lingering_shown, client->lingering_actor);
        }
        spdlog::info("[Combat] {} shown to {} on ch {} as {} (record {:#x} on handle {}, "
                     "actor {:#x}, yaw {:.0f})", waiting.name, waiting.client_key,
                     waiting.channel, waiting.actor_class, waiting.state.record,
                     aoc::protocol::emit::LingeringEffectCodec::kLingeringEffectId,
                     receipt.actor_netguid, waiting.yaw);
    }
    // Retry the same immutable fragment chain on the next normal drain.
    // No new actor, export snapshot or channel sequence is generated.
    if (!retry_bubbles.empty()) {
        std::lock_guard<std::mutex> pending(zone_actor_mu_);
        for (auto& open : retry_bubbles) zone_actors_.push_back(std::move(open));
    }
}

std::optional<std::string> GameServer::caster_of(const std::string& character_id) {
    if (const auto key = character_states_.connection_of(character_id);
        key && clients_.find(*key) != nullptr)
        return key;
    return std::nullopt;
}

int32_t GameServer::zone_damage(const std::optional<aoc::world::CharacterSnapshot>& state,
                    const std::string& record, const aoc::world::NpcCombatant& target) {
    ensure_stat_design();
    return damage_math().zone_damage(stat_design_.get(), state, record, target);
}

const std::vector<aoc::abilities::LingeringHit>& GameServer::zone_hits(const aoc::world::ZoneTick& tick) const {
    static const std::vector<aoc::abilities::LingeringHit> nothing;
    if (tick.entering) return tick.record->on_enter;
    if (tick.leaving) return tick.record->on_leave;
    if (tick.ending) return tick.record->ending;
    if (tick.initial) return tick.record->initial;
    return tick.record->hits.empty() ? nothing : tick.record->hits;
}

double GameServer::effect_start_time(const aoc::world::StatusEffect& effect) {
    const auto now = synchronized_seconds();
    if (!effect.applied.time_since_epoch().count()) return now;
    const auto ago = std::chrono::duration<double>(std::chrono::steady_clock::now() - effect.applied).count();
    return now - std::max(0.0, ago);
}

void GameServer::retire_npc_effect_entry(uint64_t actor, const aoc::world::NpcEffect& effect) {
    namespace emit = aoc::protocol::emit;
    auto* npc = npc_combat().mutable_find(actor);
    if (!npc || !npc->stats_guid || !effect.item) return;
    if (npc->effect_array_key >= 0x7fffffff) return;
    send_npc_effect(*npc, [&](uint32_t key) {
        return emit::EffectInstanceCodec::effect_ended_at(
            npc->stats_guid, npc->server_id, npc->randomizer, key, effect.item);
    }, effect.name, "redrawn");
}

aoc::protocol::emit::EffectInstance GameServer::effect_entry(
        const aoc::world::StatusEffect& effect, double seconds) {
    // Keep the effect's original clock and its source in the same entry on
    // every recipient. NPC identity is the CharacterGuid from its spawn,
    // rather than a placement hash (docs/wounded-stacking.md).
    return aoc::combat::effect_instance(
        effect, effect_start_time(effect), shown_duration_for(effect.record, seconds), tick_seconds_of(effect.record),
        {[this](const std::string& owner) -> std::optional<std::array<uint32_t, 4>> {
             const auto id = character_states_.id_of(owner);
             if (!id) return std::nullopt;
             return character_guid_words(*id);
         },
         [this](uint64_t actor) -> std::optional<std::array<uint32_t, 4>> {
             if (const auto owner = mount_owner_of(actor))
                 if (const auto* client = clients_.find(*owner); client && client->active_mount && client->active_mount->summon)
                     return client->active_mount->summon->creature_guid;
             const auto* npc = npc_combat().find(actor);
             if (!npc) return std::nullopt;
             return aoc::world::npc_guid_words(npc->actor_guid, npc->server_id, npc->randomizer);
         }});
}

void GameServer::show_npc_effect(uint64_t actor, const aoc::world::NpcEffect& effect, double seconds, bool hidden) {
    namespace emit = aoc::protocol::emit;
    // Whoever humiliated it is who it fights now, for the eight seconds
    // the record gives. Done here rather than at the landing because
    // every path that puts an effect on a mob arrives here -- an
    // ability's hit, a field's tick, a reaction -- and a taunt applied
    // any of those ways is still a taunt.
    if (effect.name == kTauntEffect && effect.taunts) taunt_npc(actor, effect.instigator);
    auto* npc = npc_combat().mutable_find(actor);
    if (!npc || !npc->stats_guid) return;
    if (!hidden) {
        if (!effect.item || npc->effect_array_key >= 0x7fffffff) return;
        const auto entry = effect_entry(effect, seconds);
        send_npc_effect(*npc, [&](uint32_t key) {
            return emit::EffectInstanceCodec::current_effect_at(
                npc->stats_guid, npc->server_id, npc->randomizer, key, effect.item, entry);
        }, effect.name, "shown");
    }
    // A lock or a snare is also the stats component's CrowdControlState,
    // which is what retail sends beside the entry, and which the client
    // may animate a stun or a fall from (docs/abilities.md, "What makes
    // a tripped creature fall"). After the entry: retail sends both in
    // one block, whose RepNotify runs with the entry already in place.
    // Only with an end, as only such an effect locks (`world::standing_lock`):
    // one whose duration did not evaluate never comes off a living
    // creature, and would hold it down on the client for good.
    const auto* triggered = triggering_crowd_control(effect);
    bool infinite_status = false;
    if (!triggered) {
        const auto* own = aoc::world::own_crowd_control(effect, effect_records(), crowd_control_records());
        if (own && aoc::world::wire_status_crowd_control(*own)) {
            triggered = own;
            const auto* eff_record = effect_records().find(effect.name);
            infinite_status = eff_record && eff_record->infinite_duration;
        }
    }
    if (seconds > 0 || infinite_status) {
        if (triggered) {
            const auto now = std::chrono::steady_clock::now();
            send_crowd_control_state(*npc, *triggered, standing_crowd_control(*npc, now),
                                     effect.name, "crowd-controlled");
        } else if (const auto* push = displacing_crowd_control(effect)) {
            send_npc_displacement(*npc, *push, effect, true);
        }
    }
}

const aoc::abilities::CrowdControlRecord* GameServer::displacing_crowd_control(const aoc::world::NpcEffect& effect) {
    const auto* record = aoc::world::own_crowd_control(effect, effect_records(), crowd_control_records());
    return record && record->displaces_from_source() && !aoc::world::relevant_crowd_control(*record) ? record : nullptr;
}

void GameServer::send_npc_displacement(aoc::world::NpcCombatant& npc, const aoc::abilities::CrowdControlRecord& record,
                                       const aoc::world::NpcEffect& effect, bool starting) {
    namespace emit = aoc::protocol::emit;
    if (aoc::world::ignores_crowd_control(npc.monster_definition)) return;
    // The clear is every displacement field zero (frame 192). Another push
    // still standing keeps the state the client was last given, the newest
    // start: a clear now would end that one too.
    emit::CrowdControlDisplacement state;
    const auto now = std::chrono::steady_clock::now();
    if (!starting && !aoc::world::standing_displacements(npc.status.effects, now, effect_records(),
                                                         crowd_control_records()).empty()) {
        spdlog::info("[Combat] {} on {}: push ends under another, nothing sent", effect.name, npc.id);
        return;
    }
    const auto* caster = starting ? clients_.find(effect.instigator) : nullptr;
    if (starting) {
        const auto snapshot = character_states_.snapshot(effect.instigator);
        const auto built = caster && caster->position_current && snapshot
            ? aoc::combat::push_displacement(record, character_guid_words(snapshot->identity.id),
                                             *caster->position_current, caster->facing_deg,
                                             effect_start_time(effect))
            : std::nullopt;
        if (!built) {
            spdlog::info("[Combat] {} on {}: no push sent (origin {}/{}, caster {})", effect.name, npc.id,
                         record.origin_location, record.origin_orientation, effect.instigator);
            return;
        }
        state = *built;
    }
    // The OR of everything standing, the push itself included while it
    // stands (`standing_crowd_control` adds `standing_displacements`).
    auto flags = emit::CrowdControlStateCodec::combined(standing_crowd_control(npc, now)).status_flags;
    if (starting) flags |= record.applied_status;
    size_t told = 0;
    for_each_watcher(npc, [&](const std::string& client_key, ClientState& client, uint32_t channel) {
        const auto block = aoc::net::displacement_block(npc.stats_guid, npc.server_id, npc.randomizer, flags, state);
        if (!send_reliable_blocks(client, client.addr, client_key, channel, block)) {
            spdlog::warn("[Combat] {} on {}: the push could not be {}", effect.name, npc.id,
                         starting ? "started" : "ended");
            return;
        }
        // The same StatusFlags member the other crowd-control shapes write.
        client.crowd_control_sent[npc.actor_guid].status_flags = flags;
        ++told;
    });
    if (starting)
        spdlog::info("[Combat] {} on {}: push starts from ({:.0f}, {:.0f}, {:.0f}) yaw {:.1f}, "
                     "crowd-control state {:#x}, {} watcher(s)", effect.name, npc.id, state.origin_translation[0],
                     state.origin_translation[1], state.origin_translation[2],
                     2.0 * std::asin(state.origin_rotation_xyz[2]) * 180.0 / std::numbers::pi, flags, told);
    else
        spdlog::info("[Combat] {} on {}: push ends, crowd-control state {:#x}, {} watcher(s)", effect.name, npc.id,
                     flags, told);
    if (!starting) return;
    // The client draws a creature where the server's movement updates put
    // it and never moves it from that state itself, so the server carries
    // it down the push's own path, for as long as the effect stands and
    // then braking (docs/abilities.md, "Who moves a pushed creature").
    const double seconds = effect.expires > effect.applied
        ? std::chrono::duration<double>(effect.expires - effect.applied).count() : 0.0;
    const auto push = aoc::combat::creature_push(record, *caster->position_current, caster->facing_deg,
                                                 {npc.x, npc.y, npc.z}, seconds);
    if (push)
        push_creature(npc, *push, effect.name);
    else
        spdlog::info("[Combat] {} on {}: pushed 0 cm ({} push, which the server does not lay out)", effect.name,
                     npc.id, record.push_parameterization);
}

void GameServer::send_crowd_control_state(aoc::world::NpcCombatant& npc, const aoc::abilities::CrowdControlRecord& triggered,
                              const std::vector<aoc::protocol::emit::CrowdControlStateCodec::StandingLock>& standing,
                              const std::string& effect_name, const char* what) {
    namespace emit = aoc::protocol::emit;
    using aoc::net::CrowdControlSend;
    if (aoc::world::ignores_crowd_control(npc.monster_definition)) return;
    const auto state = emit::CrowdControlStateCodec::combined(standing);
    const bool snare_only = aoc::net::is_snare_only_change(triggered.snares(), triggered.request());
    bool sent_alone = false, sent_beside = false, skipped_unchanged = false;
    for_each_watcher(npc, [&](const std::string& client_key, ClientState& client, uint32_t channel) {
        auto& shadow = client.crowd_control_sent[npc.actor_guid];
        const auto decision = aoc::net::decide_crowd_control_send(shadow, snare_only,
                                                                  state.status_flags, state.snare_value);
        if (decision == CrowdControlSend::kNothing) {
            skipped_unchanged = true;
            return;
        }
        const auto block = aoc::net::crowd_control_block(decision, npc.stats_guid, npc.server_id,
                                                         npc.randomizer, state);
        if (!send_reliable_blocks(client, client.addr, client_key, channel, block)) {
            spdlog::warn("[Combat] {} on {} could not be {}", effect_name, npc.id, what);
            return;
        }
        shadow = aoc::net::shadow_after_send(shadow, decision, state.status_flags, state.snare_value);
        sent_alone = sent_alone || decision == CrowdControlSend::kSnareValueAlone;
        sent_beside = sent_beside || decision == CrowdControlSend::kFlagsAndSnareValue;
    });
    const char* detail = sent_alone ? " (snare value alone)"
        : sent_beside ? " (snare alone)"
        : skipped_unchanged ? " (unchanged, nothing sent)"
        : "";
    spdlog::info("[Combat] {} on {}: crowd-control state {:#x}{}", effect_name, npc.id, state.status_flags, detail);
}

std::vector<aoc::protocol::emit::CrowdControlStateCodec::StandingLock> GameServer::standing_crowd_control(
        const aoc::world::NpcCombatant& npc, std::chrono::steady_clock::time_point now) {
    if (aoc::world::ignores_crowd_control(npc.monster_definition)) return {};
    auto standing = aoc::world::standing_crowd_control(
        npc.status.effects, now, effect_records(), crowd_control_records(),
        [&](const aoc::world::StatusEffect& effect) { return effect_start_time(effect); });
    const auto pushes = aoc::world::standing_displacements(npc.status.effects, now, effect_records(),
                                                           crowd_control_records());
    standing.insert(standing.end(), pushes.begin(), pushes.end());
    const auto status_locks = aoc::world::standing_status_locks(npc.status.effects, now, effect_records(),
                                                                crowd_control_records());
    standing.insert(standing.end(), status_locks.begin(), status_locks.end());
    return standing;
}

void GameServer::publish_character_crowd_control(ClientState& cs, const std::string& client_key,
                                                 const aoc::world::StatusEffect& effect, bool ending,
                                                 const char* what) {
    namespace emit = aoc::protocol::emit;
    using aoc::net::CrowdControlSend;
    const auto* triggered = aoc::world::resolved_crowd_control(effect, effect_records(), crowd_control_records());
    if (!triggered) {
        const auto* own = aoc::world::own_crowd_control(effect, effect_records(), crowd_control_records());
        if (own && aoc::world::wire_status_crowd_control(*own)) triggered = own;
    }
    if (!triggered) return;
    // The snapshot may lag the engine by this callback. A show that is not
    // in it yet still counts; a clear that is still in it does not.
    std::vector<aoc::world::StatusEffect> effects;
    if (const auto held = character_states_.snapshot(client_key)) effects = held->status_effects;
    if (ending) {
        effects.erase(std::remove_if(effects.begin(), effects.end(),
                                      [&](const aoc::world::StatusEffect& one) { return one.item == effect.item; }),
                      effects.end());
    } else if (std::none_of(effects.begin(), effects.end(),
                            [&](const aoc::world::StatusEffect& one) { return one.item == effect.item; })) {
        effects.push_back(effect);
    }
    const auto now = std::chrono::steady_clock::now();
    auto standing = aoc::world::standing_crowd_control(
        effects, now, effect_records(), crowd_control_records(),
        [&](const aoc::world::StatusEffect& one) { return effect_start_time(one); });
    const auto status_locks = aoc::world::standing_status_locks(effects, now, effect_records(), crowd_control_records());
    standing.insert(standing.end(), status_locks.begin(), status_locks.end());
    const auto state = emit::CrowdControlStateCodec::combined(standing);
    const bool snare_only = aoc::net::is_snare_only_change(triggered->snares(), triggered->request());
    if (cs.character_replication.ready()) {
        auto& shadow = cs.own_crowd_control_sent;
        const auto decision = aoc::net::decide_crowd_control_send(shadow, snare_only,
                                                                  state.status_flags, state.snare_value);
        if (decision != CrowdControlSend::kNothing) {
            const uint64_t component = character_actor(client_key) + kStatsComponentOffset;
            const auto block = aoc::net::crowd_control_block(decision, component, 0, 0, state);
            if (send_pawn_blocks(cs, cs.addr, client_key, block))
                shadow = aoc::net::shadow_after_send(shadow, decision, state.status_flags, state.snare_value);
            else
                spdlog::warn("[Combat] {} on {} could not be {}", effect.name, client_key, what);
        }
    }
    remote_players_.crowd_control_changed(clients_, cs.char_id, snare_only, state, effect.name, what);
    spdlog::info("[Combat] {} on {}: crowd-control state {:#x} {}", effect.name, client_key,
                 state.status_flags, what);
}

void GameServer::show_character_effect(uint64_t actor, const aoc::world::StatusEffect& effect, double seconds) {
    namespace emit = aoc::protocol::emit;
    std::string key;
    auto* const client = connected_client_of_actor(actor, key);
    if (!client || !effect.item) return;
    auto& cs = *client;
    if (cs.active_mount && cs.active_mount->ridden) {
        const auto* own_cc = aoc::world::own_crowd_control(effect, effect_records(), crowd_control_records());
        if (own_cc && aoc::combat::MountCcPolicy::dismounts_rider(*own_cc)) {
            dismount_mount(cs, key, "crowd-controlled by " + effect.name);
        }
    }
    publish_character_crowd_control(cs, key, effect, false, "shown");
    // Phase Out drops the caster off every creature's hate map: a house
    // rule (Keith, 2026-10-14) beyond retail's own data, which keeps a
    // Phase Out'd player on it (fix-patterns.md P440). Done here rather
    // than at the landing, the same reasoning `taunt_npc`'s hookup at
    // `show_npc_effect` already uses: every path that puts an effect on a
    // character arrives here.
    if (effect.name == kPhaseOutEffect) phase_out_drops_aggro(key, effect.expires);
    // A press-path icon of the same record is a second entry on the wire:
    // retire it before showing the engine's entry so both stores never display
    // two icons for one effect record.
    if (const auto shown = cs.shown_buffs.find(effect.record);
        shown != cs.shown_buffs.end() && shown->second.item != effect.item)
        take_off_standing_icon(cs, cs.addr, key, effect.record, effect.name);
    const auto entry = effect_entry(effect, seconds);
    // Observers, including a bot's, receive the same attributed entry even
    // before the target's own connection is ready for pawn blocks.
    remote_players_.effect_shown(clients_, cs.char_id, effect.item, entry, effect.name);
    if (!cs.character_replication.ready() || cs.effect_array_key >= 0x7fffffff) return;
    const uint32_t array_key = ++cs.effect_array_key;
    try {
        const auto block = emit::EffectInstanceCodec::current_effect(
            character_actor(key) + kStatsComponentOffset, array_key, effect.item, entry);
        if (!send_pawn_blocks(cs, cs.addr, key, block)) {
            spdlog::warn("[Combat] {} on {} could not be shown", effect.name, key);
            return;
        }
        spdlog::info("[Combat] {} shown on {} for {:.2f}s (entry key {})", effect.name, key,
                     seconds, array_key);
    } catch (const std::exception& ex) {
        spdlog::warn("[Combat] {} on {} not built: {}", effect.name, key, ex.what());
    }
}

std::vector<aoc::net::IRemotePlayerSink::StandingEffect> GameServer::standing_character_effects(
        const std::string& char_id) {
    std::vector<aoc::net::IRemotePlayerSink::StandingEffect> out;
    const auto key = caster_of(char_id);
    if (!key) return out;
    const auto now = aoc::world::EffectClock::now();
    const auto standing = character_states_.read(*key, [&](const aoc::world::Character& character) {
        return character.standing_effects(now);
    });
    if (!standing) return out;
    std::unordered_set<uint64_t> emitted_records;
    emitted_records.reserve(standing->size());
    for (const auto& effect : *standing) {
        // The ability path's own entries carry no item: they are never on another player's view either.
        if (!effect.item || effect.removed) continue;
        if (effect.expires.time_since_epoch().count() && effect.expires <= now) continue;
        // `EffectRelay::effect_shown` sends no entry for a hidden record.
        if (const auto* record = effect_records().find_by_id(effect.record); record && record->hidden()) continue;
        emitted_records.insert(effect.record);
        out.push_back({effect.item, effect_entry(effect, aoc::net::EffectEngine::length_of(effect)), effect.name});
    }
    // Also expose unexpired non-hidden press-path buffs (`shown_buffs`, e.g. Enchant Weapon / timed
    // self-buffs not already emitted from `standing`, #1441) so nearby allies see them on join/view.
    if (const auto* client = clients_.find(*key)) {
        for (const auto& [record_id, shown] : client->shown_buffs) {
            if (!shown.item || emitted_records.count(record_id)) continue;
            const bool timed = shown.until.time_since_epoch().count() != 0;
            if (timed && shown.until <= now) continue;
            const auto* record = effect_records().find_by_id(record_id);
            if (record && record->hidden()) continue;
            aoc::world::StatusEffect view;
            view.record = record_id;
            view.name = record ? record->name : std::string{};
            view.instigator = *key;
            view.item = shown.item;
            view.applied = now;
            if (timed) view.expires = shown.until;
            const double seconds = timed ? std::max(0.0, std::chrono::duration<double>(shown.until - now).count()) : 0.0;
            if (timed && !(seconds > 0.0)) continue;
            out.push_back({shown.item, effect_entry(view, seconds), view.name});
        }
    }
    return out;
}

// The connected client whose character the effect engine knows as `actor`
// (`client_of_actor`), its key in `key`. Nothing for a creature, for anyone no
// longer here, or for a client still connecting: the door a character's effect
// is shown, hidden or redrawn through.
ClientState* GameServer::connected_client_of_actor(uint64_t actor, std::string& key) {
    const auto owner = client_of_actor(actor);
    auto* const client = owner ? clients_.find(*owner) : nullptr;
    if (!client || client->phase < ClientState::CONNECTED) return nullptr;
    key = *owner;
    return client;
}

// The one place a character's effect entry is ended on the wire: observers who
// were shown it, a press-path icon of the same record, then the owner's own
// list. `redraw` words the log and nothing else (a refresh and a removal send
// the same end).
void GameServer::end_character_effect_entry(ClientState& cs, const std::string& key,
                                            const aoc::world::StatusEffect& effect, bool redraw) {
    namespace emit = aoc::protocol::emit;
    // On a redraw, leave observers' CurrentEffects entry standing so the following `effect_shown`
    // updates in place (PostReplicatedChange) when duration is unchanged and only retires+re-adds
    // if duration actually changed (P220). The owner still retires+re-adds so its HUD timer resets.
    if (!redraw) remote_players_.effect_ended(clients_, cs.char_id, effect.item, effect.name);
    // A press-path icon of the same record is a second entry. Removal has to
    // take that one off too, or the engine's end leaves the other icon up.
    const auto shown = cs.shown_buffs.find(effect.record);
    if (shown != cs.shown_buffs.end()) {
        if (shown->second.item != effect.item)
            end_shown_buff(cs, cs.addr, key, shown->second.item, effect.name);
        cs.shown_buffs.erase(shown);
    }
    if (!cs.character_replication.ready() || cs.effect_array_key >= 0x7fffffff) return;
    const uint32_t array_key = ++cs.effect_array_key;
    try {
        const auto block = emit::EffectInstanceCodec::effect_ended(
            character_actor(key) + kStatsComponentOffset, array_key, effect.item);
        if (!send_pawn_blocks(cs, cs.addr, key, block)) {
            if (redraw) spdlog::warn("[Combat] {} on {} could not be redrawn", effect.name, key);
            else spdlog::warn("[Combat] {} on {} could not be taken off", effect.name, key);
            return;
        }
        if (redraw) spdlog::info("[Combat] {} redrawn on {} (entry key {})", effect.name, key, array_key);
        else spdlog::info("[Combat] {} taken off {} (entry key {})", effect.name, key, array_key);
    } catch (const std::exception& ex) {
        spdlog::warn("[Combat] {} on {} not built: {}", effect.name, key, ex.what());
    }
}

void GameServer::hide_character_effect(uint64_t actor, const aoc::world::StatusEffect& effect) {
    std::string key;
    auto* const client = connected_client_of_actor(actor, key);
    if (!client || !effect.item) return;
    publish_character_crowd_control(*client, key, effect, true, "cleared");
    end_character_effect_entry(*client, key, effect, /*redraw=*/false);
}

// A refresh, not an end: the effect still stands. The client keeps the
// Duration of an update, so the following effect_shown has to be an add.
// Same wire as hide_character_effect (`end_character_effect_entry`), without
// the crowd-control clear and with the "redrawn" log.
void GameServer::retire_character_effect_entry(uint64_t actor, const aoc::world::NpcEffect& effect) {
    std::string key;
    auto* const client = connected_client_of_actor(actor, key);
    if (!client || !effect.item) return;
    end_character_effect_entry(*client, key, effect, /*redraw=*/true);
}

void GameServer::show_effect_heal(const std::string& owner_key, uint64_t actor, const EffectDamage& heal,
                      float amount, uint64_t source, const HitRecords* confirmed) {
    note_event(actor, "heal", event_name_of(owner_key), heal.hit, amount);
    HitRecords records = confirmed ? *confirmed : HitRecords{
        aoc::protocol::emit::AbilityComponentCodec::kAbilityTypeId, source, heal.hit_id, heal.damage_id};
    records.requested_health = heal.requested_health;
    records.heal_flags |= heal.heal_flags;
    if (heal.confirmation_source) {
        records.source_type = heal.confirmation_source->type;
        records.source = heal.confirmation_source->record;
        records.predicted = heal.confirmation_source->predicted_autonomous;
        records.predicted_simulated = heal.confirmation_source->predicted_simulated;
    }
    if (const auto* npc = npc_combat().find(actor)) {
        spdlog::info("[Combat] {} heals {} for {:.0f} ({} of {})", heal.hit, npc->id, amount,
                     npc->health, npc->max_health);
        for (auto& [key, client] : clients_) {
            if (client.phase < ClientState::CONNECTED) continue;
            replicate_npc_health(client, client.addr, key, actor);
        }
        // Only reference a creature primitive already opened to the healer.
        auto* healer = clients_.find(owner_key);
        if (amount > 0 || records.requested_health.value_or(0) > 0) {
            if (healer && watching(*healer, *npc) && npc->capsule_guid)
                send_hit_confirmation(*healer, healer->addr, owner_key, records,
                    {npc->capsule_guid, npc->server_id, npc->randomizer}, {npc->x, npc->y, npc->z},
                    amount, amount, npc->id, static_cast<int32_t>(std::lround(amount)));
            // Direct, area and periodic friendly NPC heals meet here. Other
            // viewers need nonpredicted impacts too, especially Beam hops.
            tell_heal_viewers(owner_key, actor, records, {npc->x, npc->y, npc->z}, amount);
        }
        return;
    }
    if (pet_owner_of(actor) || mount_owner_of(actor)) {
        confirm_companion_heal(owner_key, actor, records, amount);
        return;
    }
    const auto character = character_effects_.character_of(actor);
    if (!character) return;
    if (const auto state = character_states_.find(*character))
        spdlog::info("[Combat] {} heals {} for {:.0f} ({:.0f} of {:.0f})", heal.hit,
                     state->identity.name, amount, state->health.current, state->health.maximum);
    // A heal on a player in a fight is threat on the healer, for every
    // creature fighting the healed (docs/game/threat.md 2).
    if (const auto healed = caster_of(*character)) heal_threat(owner_key, *healed, amount, heal.hit);
    // The number, on the healed character's own screen. Glee's ticks
    // are the Bard's own and the Bard is the one who sees them; a heal
    // on another player (`selected_player`, `players_in_area`) goes over
    // that player's body on the healer's screen.
    const auto key = caster_of(*character);
    const auto client = key ? clients_.find(*key) : nullptr;
    if (!client) return;
    if (*key != owner_key) {
        auto* healer = clients_.find(owner_key);
        if (!client->position_current) return;
        const auto& at = *client->position_current;
        if (!healer) {
            if (aoc::world::npc_owner_actor(owner_key))
                tell_heal_viewers(owner_key, actor, records, at, amount);
            return;
        }
        confirm_help_heal(*healer, healer->addr, owner_key, records,
                          {*key, *character, actor, static_cast<double>(at[0]), static_cast<double>(at[1])}, amount);
        return;
    }
    confirm_self_heal((*client), client->addr, *key, records, amount);
}

void GameServer::show_effect_move(const std::string& owner_key, uint64_t actor, const EffectDamage& moved,
                                  float gained, uint64_t reaction) {
    if (!(moved.coefficient > 0)) return;
    const char* kind = (moved.stat == "Stamina") ? "stamina" : "mana";
    note_event(actor, kind, event_name_of(owner_key), moved.hit, gained);
    const auto character = character_effects_.character_of(actor);
    if (!character) return;
    const auto key = caster_of(*character);
    const auto client = key ? clients_.find(*key) : nullptr;
    if (!client) return;
    const auto asked = static_cast<float>(moved.coefficient);
    if (*key != owner_key) {
        auto* giver = clients_.find(owner_key);
        if (!giver || !client->position_current) return;
        const auto& at = *client->position_current;
        HitRecords records{aoc::abilities::kReactionType, reaction, moved.hit_id, moved.damage_id, false, false};
        records.requested_health = asked;
        confirm_help_heal(*giver, giver->addr, owner_key, records,
                          {*key, *character, actor, static_cast<double>(at[0]), static_cast<double>(at[1])}, gained);
        return;
    }
    // Retail's own (Refreshing Followtrough.pcap t=14.988; aoc_tank_ability_rotation_20260203_165606.pcap t=75.171):
    // the struck component is the owner's pawn, the source the reaction,
    // predicted false (reaction hits are not predicted, hit_confirmation_codec.h:95),
    // and the stat mod the magnitude with what it asked and what the pool took --
    // 17.42 and 0 with the bar full (t=21.0), so a full bar is still told.
    std::array<double, 3> here{};
    if (client->position_current) {
        const auto& at = *client->position_current;
        here = {static_cast<double>(at[0]), static_cast<double>(at[1]), static_cast<double>(at[2])};
    }
    send_hit_confirmation(*client, client->addr, *key,
                          {aoc::abilities::kReactionType, reaction, moved.hit_id, moved.damage_id, false, false},
                          player_guid(allocate_player_block(*key).pawn), here, asked, gained, "themself",
                          static_cast<int32_t>(std::lround(gained)));
    spdlog::info("[Combat] {} confirmed to {}: {:.2f} asked, {:.2f} gained (reaction {:#x})", moved.hit, *key,
                 asked, gained, reaction);
}

void GameServer::show_effect_gain(const std::string& owner_key, uint64_t actor, const EffectDamage& moved,
                                  float gained, uint64_t source_type, uint64_t source) {
    if (!(moved.coefficient > 0)) return;
    const char* kind = (moved.stat == "Stamina") ? "stamina" : "mana";
    note_event(actor, kind, event_name_of(owner_key), moved.hit, gained);
    const auto character = character_effects_.character_of(actor);
    if (!character) return;
    const auto key = caster_of(*character);
    const auto client = key ? clients_.find(*key) : nullptr;
    if (!client) return;
    // The wire of a heal, under the landing's own source (`landing_source`:
    // the projectile that carried it, else the ability; Ward.pcap t=13.758).
    // Hymn's landing is struck directly (docs/fix-patterns.md P137): no
    // projectile rides its PendingHit, so its gain goes out under the ability.
    // No capture shows which record retail names for it. Predicted by the
    // caster's own client, whose stat mod is the Mana magnitude. As
    // `show_effect_move` does (Refreshing Followthrough.pcap t=21.0) and as
    // Quick Wit's heal does (#506), it says what was asked and what the pool
    // took, and is told on a full bar.
    HitRecords records{source_type ? source_type : aoc::protocol::emit::AbilityComponentCodec::kAbilityTypeId,
                       source, moved.hit_id, moved.damage_id};
    records.requested_health = static_cast<float>(moved.coefficient);
    if (*key == owner_key) {
        confirm_self_heal(*client, client->addr, *key, records, gained);
        return;
    }
    auto* giver = clients_.find(owner_key);
    if (!giver || !client->position_current) return;
    const auto& at = *client->position_current;
    confirm_help_heal(*giver, giver->addr, owner_key, records,
                      {*key, *character, actor, static_cast<double>(at[0]), static_cast<double>(at[1])}, gained);
}

void GameServer::hide_npc_effect(uint64_t actor, const aoc::world::NpcEffect& effect, bool hidden) {
    namespace emit = aoc::protocol::emit;
    auto* npc = npc_combat().mutable_find(actor);
    if (!npc || !npc->stats_guid) return;
    if (!hidden) {
        if (!effect.item || npc->effect_array_key >= 0x7fffffff) return;
        send_npc_effect(*npc, [&](uint32_t key) {
            return emit::EffectInstanceCodec::effect_ended_at(
                npc->stats_guid, npc->server_id, npc->randomizer, key, effect.item);
        }, effect.name, "taken off");
    }
    // And the lock's or the snare's crowd-control state, recomputed from
    // whatever else still stands -- send what still stands; nothing
    // left sends the cleared state (frames 4717, 839); only a snare left
    // sends flags 16 alone (frames 806, 5064). By the time this runs the
    // ended effect is already off `npc->status.effects` (`EffectHolder::reap`,
    // the override-stacking remove-then-add), so the recompute below sees
    // only what is still standing without having to name it and exclude it.
    const auto* triggered = triggering_crowd_control(effect);
    if (!triggered) {
        const auto* own = aoc::world::own_crowd_control(effect, effect_records(), crowd_control_records());
        if (own && aoc::world::wire_status_crowd_control(*own)) triggered = own;
    }
    if (triggered) {
        const auto now = std::chrono::steady_clock::now();
        send_crowd_control_state(*npc, *triggered, standing_crowd_control(*npc, now), effect.name, "stood up");
    } else if (const auto* push = displacing_crowd_control(effect)) {
        send_npc_displacement(*npc, *push, effect, false);
    }
}

void GameServer::burn(const aoc::world::ZoneTick& tick, const HitRecords& records,
          uint64_t actor, int32_t amount, const std::optional<std::string>& owner, bool native_damage) {
    auto& world = npc_combat();
    const auto* target = world.find(actor);
    if (!target || !target->attackable()) return;
    // Re-asked at the tick, not when the field was laid: the player may have
    // flagged, or dropped the flag, while it burned. A gone owner falls back
    // to the plain side, which never harms a guard — the same rule as
    // walk_zone_recursion. Skipping the check would let a Combatant who
    // disconnected keep burning the guard.
    if (owner)
        if (const auto* who = clients_.find(*owner);
            !(who ? player_may_harm(*who, *target) : player_may_harm(*target)))
            return;
    if (!native_damage && owner) {
        const auto source = character_states_.snapshot(*owner);
        if (source) {
            const auto modified = instigator_hit_mod_legacy_amount(*source, *owner, actor, records.damage, amount);
            if (!modified) return;
            amount = std::max(0, static_cast<int32_t>(std::lround(*modified)));
        }
    }
    const auto id = target->id;
    aoc::world::ReactionEvent incoming;
    incoming.hit_record = records.hit;
    incoming.source_type = records.source_type;
    incoming.source_record = records.source;
    incoming.hit_flags = records.heal_flags;
    incoming.pvp_force = tick.pvp_force;
    if (const auto* record = effect_records().hit_by_id(records.hit)) {
        incoming.hit_name = record->name; incoming.tags = record->tags;
    }
    const auto defended = aoc::net::apply_npc_effect_defenses(world, effects(), actor,
        -static_cast<double>(records.requested_health.value_or(-static_cast<float>(amount))), false,
        owner ? character_actor(*owner) : 0, std::move(incoming), aoc::world::EffectClock::now());
    const auto strike = defended ? defended->strike : world.strike(actor, amount);
    if (!strike.hit) return;
    // A field burns on its own, but the threat is the player's who left
    // it: the hate map names an instigator, not a pool of lava.
    if (owner) blame(actor, *owner, strike.damage, records.hit);
    note_strike(actor, strike, owner ? event_name_of(*owner) : std::string{}, tick.name);
    // Every owned field carries the same settled hit data as a direct landing.
    {
        aoc::world::ReactionEvent event;
        event.hit_record = records.hit;
        event.source_type = records.source_type;
        event.source_record = records.source;
        event.landing_ability = tick.left_by;
        if (const auto* record = effect_records().hit_by_id(records.hit)) {
            event.tags = record->tags;
            event.hit_name = record->name;
        }
        event.stat_mods = {{aoc::world::kHealthStat, records.requested_health.value_or(-static_cast<float>(amount))}};
        event.effective_stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(strike.damage)}};
        event.hit_flags = aoc::abilities::creature_blow_flags(strike.killed,
            (records.heal_flags & aoc::protocol::emit::kHitCrit) != 0);
        if (owner) {
            effects().owner_hits(*owner, character_actor(*owner), event, {actor});
            effects().applying_hit_reactions(*owner, character_actor(*owner), event, {actor});
            effects().settled_body_and_spirit_reactions(*owner, character_actor(*owner), actor, event);
        }
        if (!defended || !defended->incoming_notified)
            effects().owner_is_hit_npc(aoc::world::npc_owner_key(actor), actor,
                event, owner ? character_actor(*owner) : 0);
    }
    if (strike.damage > 0) {
        if (const auto* incap = effect_records().find("Status_Incapacitated"))
            if (const auto held = effects().standing_effect(actor, incap->id))
                effects().take_off(actor, *held);
    }
    if (tick.entering || tick.leaving)
        // Not "tick N of M": a crossing is not on the tick clock, and
        // saying it was would make a field look like it burnt more often
        // than it did.
        spdlog::info("[Combat] {} catches {} {} it for {} ({} left)", tick.name, id,
                     tick.entering ? "walking into" : "walking out of",
                     strike.damage, strike.remaining);
    else if (tick.ending)
        spdlog::info("[Combat] {} goes out on {} for {} ({} left)", tick.name, id,
                     strike.damage, strike.remaining);
    else if (!tick.record)   // a blast with no field record: a ship's potion launcher shot (ship_weapons.cpp)
        spdlog::info("[Combat] {} strikes {} for {} ({} left)", tick.name, id, strike.damage, strike.remaining);
    else {
        spdlog::info("[Combat] {} burns {} for {} ({} left), tick {} of {}", tick.name, id,
                     strike.damage, strike.remaining, tick.index + 1, tick.record->ticks());
        spdlog::debug("[Timing] {} {}", tick.name,
                      aoc::abilities::tick_text(tick.index, tick.record->ticks(),
                                                tick.since_previous < 0
                                                    ? std::nullopt
                                                    : std::optional<double>(tick.since_previous),
                                                tick.record->tick));
    }
    const bool wagon = caravans_.is_wagon(actor);   // a wagon's bar and fall are not a creature's: told to CaravanService below
    const bool hull = is_ship_hull(actor);          // nor are a ship's hull's (the boats' heartbeat, docs/boats.md 4.15)
    if (strike.killed) effects().owner_dies(aoc::world::npc_owner_key(actor), actor,
        owner ? character_actor(*owner) : 0);
    if (!wagon && strike.killed) ground_launched_creature_at_rest(actor);
    for (auto& [key, client] : clients_) {
        if (client.phase < ClientState::CONNECTED) continue;
        if (owner && key == *owner)
            confirm_hit(client, client.addr, key, actor, records, strike.damage,
                        aoc::abilities::creature_blow_flags(strike.killed,
                            (records.heal_flags & aoc::protocol::emit::kHitCrit) != 0));
        if (wagon) continue;
        if (hull) continue;
        replicate_npc_health(client, client.addr, key, actor);
        if (strike.killed) client.deaths_to_send.push_back(actor);
    }
    // A wagon's Health is CaravanService's (caravans.inl `wagon_struck`): its wound or death, and no experience for it.
    if (wagon_struck(actor)) return;
    if (hull) return;
    // And the experience, which a field's kill never paid. `land_hit`
    // awards it and this did not, so anything that died in the lava was
    // worth nothing -- the one case where a character kills something
    // without a hit of their own landing on it (docs/abilities.md).
    if (!strike.killed || !owner) return;
    const auto client = clients_.find(*owner);
    const auto state = character_states_.snapshot(*owner);
    if (!client || !state) return;
    credit_kill((*client), client->addr, *owner, *state, strike, actor);
}

bool GameServer::locked_out(const aoc::world::CharacterSnapshot& state, const ClientState::PendingHit& hit) {
    if (hit.extra_hit) return false;
    const auto* record = effect_records().hit_by_id(hit_record_of(hit));
    if (!record || record->requirement.empty() || record->effects.empty()) return false;
    const bool self_gated = std::any_of(record->effects.begin(), record->effects.end(),
        [&](const aoc::abilities::AppliedEffect& one) {
            return one.effect_id && record->requirement.find(":" + std::to_string(one.effect_id) + "$")
                             != std::string::npos;
        });
    if (!self_gated) return false;
    auto use = effects().use_of(state, hit.charge, false);
    use.pvp_force = hit.pvp_force;
    const auto result = requirement_result(record->name, record->requirement, hit.target,
                                           std::chrono::steady_clock::now(), &use);
    return result && !*result;
}

std::optional<float> GameServer::instigator_hit_mod_multiplier(const aoc::world::EffectUse& source,
    uint64_t instigator_actor, uint64_t target_actor,
    const aoc::world::CharacterSnapshot* borrowed_target) {
    ensure_stat_design();
    if (!stat_design_) return std::nullopt;
    auto target = effect_world_.view(target_actor);
    if (!target) {
        // Mounts have no EffectWorld entry. Their real actor still decides
        // the taunter comparison; borrowed pools never substitute its rider.
        target.emplace();
        if (borrowed_target) {
            target->health = borrowed_target->health.current;
            target->max_health = borrowed_target->health.maximum;
            target->level = borrowed_target->identity.level;
            target->effects = aoc::world::standing_effects(*borrowed_target);
        }
    }
    return aoc::combat::instigator_hit_mod_damage_multiplier(reactions(), *stat_design_, source, *target,
        instigator_actor, target_actor,
        [this](const std::string& key) { return effect_relay_.actor_of(key); }, aoc::world::EffectClock::now());
}

std::optional<double> GameServer::instigator_hit_mod_legacy_amount(const aoc::world::CharacterSnapshot& source,
    const std::string& source_key, uint64_t target_actor, uint64_t magnitude, double amount) {
    const auto* record = effect_records().magnitude(effect_records().magnitude_name(magnitude));
    if (!record || record->stat != "Health" || !record->damages()) return amount;
    auto use = effects().use_of(source, 1.0f, false);
    use.owner_key = source_key;
    const auto factor = instigator_hit_mod_multiplier(use, character_actor(source_key), target_actor);
    return factor ? std::optional<double>(amount * *factor) : std::nullopt;
}

std::optional<aoc::abilities::GuardedBlow> GameServer::guarded_player_blow(const ClientState& holder,
    const aoc::world::CharacterSnapshot& victim, double unblocked, bool legacy_magical,
    uint64_t hit_record, bool fractional, bool in_arc) {
    if (!in_arc || !aoc::abilities::guard_blocks(holder.drains))
        return aoc::abilities::guard_blow(holder.drains, unblocked, legacy_magical,
            victim.sheet_stats, victim.health.maximum, fractional, in_arc);
    ensure_stat_design();
    const auto* hit = effect_records().hit_by_id(hit_record);
    if (!stat_design_ || !hit) {
        spdlog::warn("[Combat] Native Guard on {} has unread hit/stat metadata ({:#x})", victim.identity.name, hit_record);
        return std::nullopt;
    }
    // Native protocol-ref tests ApplicableTargets Enemy (+0x51 bit 1).
    // ForceCantBlock gates the passive roll separately; it is not this gate.
    if (!(hit->targets & aoc::world::affected_target::kEnemy)) {
        aoc::abilities::GuardedBlow result;
        result.amount = unblocked;
        return result;
    }
    auto use = effects().use_of(victim, 1.0f, true);
    use.owner_key = caster_of(victim.identity.id);
    const auto result = aoc::combat::native_guard_blow(holder.drains, unblocked, hit->tags, victim, use,
        *stat_design_, reactions(), effect_records(), aoc::world::EffectClock::now(), fractional);
    if (!result) spdlog::warn("[Combat] Native Guard on {} could not price {}", victim.identity.name, hit->name);
    return result;
}

void GameServer::land_hit(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
              const std::optional<aoc::world::CharacterSnapshot>& state,
              const ClientState::PendingHit& hit) {
    if (!hit.weapon_admitted && !direct_hit_in_sight(cs, client_key, hit, hit.target)) return;
    // A landing that went to the player the caster helps instead
    // (`selected_player`): its trace names that player.
    if (hit.on_self && hit.helped) {
        const auto before = aoc::world::effect_names(effect_world_, hit.target);
        const auto character = character_effects_.character_of(hit.target);
        const auto helped = character ? character_states_.find(*character) : std::nullopt;
        const auto* helped_npc = npc_combat().find(hit.target);
        const auto whom = helped ? helped->identity.name
            : helped_npc ? helped_npc->id : fmt::format("{:#x}", hit.target);
        if (land_on_self(cs, addr, client_key, state, hit)) {
            trace_hit(client_key, hit, whom, std::nullopt, before, aoc::world::effect_names(effect_world_, hit.target));
        } else {
            const auto* record = effect_records().hit_by_id(hit_record_of(hit));
            spdlog::info("[Combat] {} key {} not landed on {}: they are gone, down, or it has nothing to land",
                         record ? record->name : std::string("a hit"), hit.hit_key, whom);
        }
        return;
    }
    if (hit.on_self) {
        const auto self = character_actor(client_key);
        const auto before = aoc::world::effect_names(effect_world_, self);
        // The trace says a hit landed only when it did: a key whose own
        // requirement refused it (`Bard_Dance_Passive_Power_Trigger`, the
        // Dance Power passive not bought) wrote "hit=... -> Muffzz" on
        // every dance and read as the passive working (Bard rounds 12-14).
        if (land_on_self(cs, addr, client_key, state, hit)) {
            // An allies-only key's lines are its allies' (`share_with_allies`).
            if (record_takes_caster(hit_record_of(hit)))
                    trace_hit(client_key, hit, state ? state->identity.name : client_key, std::nullopt, before,
                          aoc::world::effect_names(effect_world_, self));
        } else {
            const auto* record = effect_records().hit_by_id(hit_record_of(hit));
            spdlog::info("[Combat] {} key {} not landed on {}: its requirement is not met or it has nothing to land",
                         record ? record->name : std::string("a hit"), hit.hit_key,
                         state ? state->identity.name : client_key);
        }
        return;
    }
    auto& world = npc_combat();
    const auto* target = world.find(hit.target);
    const auto* definition = ability_catalog().find(hit.ability_id);
    const bool item_hit = state && aoc::combat::reviewed_item_hit(definition);
    // A dropped hit used to leave no trace at all, which made a session
    // where casts were scheduled and nothing ever landed impossible to
    // read from the log. Both ways out say so now.
    if (!target) {
        if (land_hit_on_pet(cs, addr, client_key, state, hit)) return;
        if (land_hit_on_mount(cs, addr, client_key, state, hit)) return;
        if (land_hit_on_player(cs, addr, client_key, state, hit)) return;
        spdlog::warn("[Combat] a hit for actor {:#x} found no such NPC; {} of {} dropped",
                     hit.target, hit.shot + 1, hit.shots);
        channel_death_service_.on_target_invalid(client_key, hit.ability_id, hit.instance, hit.target);
        return;
    }
    // Dead and untouchable both drop the hit, but say which: a
    // `moves_nothing` landing (below) never calls `strike` at all, so
    // without the untouchable branch an untouchable creature was still
    // confirmed and blamed for a hit that changed nothing.
    if (!target->alive()) {
        spdlog::info("[Combat] {} is already down; {} of {} dropped", target->id,
                     hit.shot + 1, hit.shots);
        channel_death_service_.on_target_invalid(client_key, hit.ability_id, hit.instance, hit.target);
        return;
    }
    if (!target->attackable()) {
        spdlog::info("[Combat] {} cannot be hit; {} of {} dropped", target->id,
                     hit.shot + 1, hit.shots);
        return;
    }
    // A direct notify's targeting record owns this flag. Its TargetingKey
    // is independent of HitKey (Judgment's enemy hit is 2, targeting is 1).
    // Recursive/projectile sources keep their existing path until their
    // native source and targeting are established separately.
    if (hit.depth == 0 && !ability_hit_visible(cs, client_key, hit.ability_id, hit_targeting_of(hit),
                                             hit.target, character_actor(client_key))) return;
    // An extra key lands only where its own requirement passes, asked
    // once for the whole landing, as a zone asks it: `Bard_Song_Lullaby_Stun`
    // is for a target already incapacitated, and without that there is
    // nothing to strike, confirm or put on. Its effects are not asked it
    // again (`land_effects`, `requirement_passed`), or a `RandDouble()`
    // would be rolled twice. The target is the struck enemy, not the
    // caster, as the effects half has it. A HitKey's is asked where it
    // always was, in its effects half.
    if (hit.extra_hit && !hit.weapon_admitted && !extra_passes(hit, hit.extra_hit, state, false, target->id)) return;
    // A point key gated the same way -- Chain Lightning's key 8, behind
    // Staggered -- is not an extra key of another notify, so its own
    // requirement is asked here instead, before anything else this
    // landing would do (`point_key_recurses_into_own_damage`, notify_hits.h).
    // Only asked of a landing the montage itself fired directly: a
    // recursive or projectile-carried hit's key means something else in
    // those maps (`AbilityTiming::hits` is the montage's own point
    // notifies), so depth 0 and no projectile skip the lookup rather than
    // resolve it to false.
    const bool point_gated = !hit.extra_hit && hit.depth == 0 && !hit.projectile
        && aoc::abilities::point_key_recurses_into_own_damage(
            hit.ability_id, hit.hit_key, ability_hits(), effect_records(), damage_catalog(),
            timing_catalog().timing_of(ability_catalog(), hit.ability_id));
    // Ground Pound's direct keys are alternatives, not cumulative damage:
    // Launch requires Tripped; Trip requires no Tripped (effect-records.json,
    // Tank_GroundPound_Launch Hit / Tank_GroundPound_Trip_Hit). Admit the whole
    // hit before damage/reactions, retaining each child's own effect gate.
    // Keep point_gated separate: only recursive carriers hide confirmations.
    const bool requirement_gated = point_gated || (!hit.extra_hit && hit.depth == 0 && !hit.projectile
        && definition && definition->name == "Tank_GroundPound");
    if (requirement_gated && !hit.weapon_admitted) {
        // Said at info, pass or fail: whether a gated key such as Chain
        // Lightning's Aftershock (skill + a Staggered target) was asked and
        // what it answered -- round 13 could not tell "not fired" from
        // "fired, not noticed" without it.
        const auto gate_id = aoc::abilities::hit_record_id_for(hit.ability_id, hit.hit_key, ability_hits());
        const auto* gate = effect_records().hit_by_id(gate_id);
        const bool passes = extra_passes(hit, gate_id, state, false, target->id);
        const auto* owner = ability_catalog().find(hit.ability_id);
        spdlog::info("[Combat] {}'s gated key {} ({}) on {}: {}", owner ? owner->name : std::string("?"),
                     hit.hit_key, gate ? gate->name : std::string("?"), target->id,
                     passes ? "requirement passes, hit admitted" : "requirement fails, nothing lands");
        if (!passes) return;
    }
    const auto id = target->id;
    const auto max_health = target->max_health;
    {
        auto candidate = aoc::world::selected_creature(
            pair_permissions(cs.char_id, hit.target, false, hit.pvp_force, hit.targeted).value_or(0));
        candidate.alive = target->alive();
        candidate.party = bots_.in_party(target->id);
        if (!aoc::combat::hostile_hit_target(definition,
                effect_records().hit_by_id(hit_record_of(hit)), candidate, true)) return;
    }
    if (state && locked_out(*state, hit)) {
        spdlog::info("[Combat] {} of {} from {} does not land on {}: its own lockout stands",
                     hit.shot + 1, hit.shots, definition ? definition->name : std::string("?"), id);
        return;
    }
    // Thundering Shot carries mutually exclusive normal/Explosive hits.
    // The purchased projectile is a bare gate into AOE_Big, not the normal
    // projectile's 2.0 damage plus an additional explosion (effect-records).
    if (definition && definition->name == "Ranger_ThunderingShot" && hit.projectile && !hit.extra_hit
        && !extra_passes(hit, hit_record_of(hit), state, false, id, hit.target)) {
        if (player_may_harm(cs, *target)) land_carried_hits(cs, addr, client_key, state, hit, *target);
        return;
    }
    // A landing that moves nothing takes no health and is not a miss:
    // it is confirmed without a stat mod, applies its effects and fires
    // what it recurses into, exactly as retail's does.
    const auto bare = [&] {
        aoc::world::NpcStrike out;
        out.hit = true;
        out.remaining = target->health;
        return out;
    };
    // Re-asked at the commit, not when the hit was queued: the flag, or the
    // target, may have changed while the shot was in the air.
    if (!hit.moves_nothing && !player_may_harm(cs, *target)) {
        spdlog::info("[Combat] {} of {} does not land on {}: {} may not be harmed", hit.shot + 1, hit.shots, id, id);
        return;
    }
    if (!hit_admitted(cs, client_key, state, hit)) return;
    // The player's own crit (#102): rolled here, where every landing of a direct hit comes through, and never
    // for a landing that moves nothing. A field's or an effect's tick keeps rolling none. It is rolled on the
    // school the damage scaled off: the landing's own hit record's, as `ability_damage` reads it.
    PlayerCrit crit;
    uint8_t resolved_flags = 0;
    std::optional<double> native_amount;
    const auto* priced_hit = effect_records().hit_by_id(hit_record_of(hit));
    const auto* priced_magnitude = effect_records().magnitude(effect_records().magnitude_name(ability_records(hit).damage));
    const bool item_aware = priced_hit && priced_hit->critical && priced_hit->critical->uses_item_tags;
    const bool tagged = state && priced_hit && aoc::abilities::npc_hit_school(priced_hit->tags,
        aoc::abilities::DamageMath::sheet_stat(*state, aoc::world::kPhysicalPowerStat),
        aoc::abilities::DamageMath::sheet_stat(*state, aoc::world::kMagicalPowerStat)).tagged;
    const bool native_damage = priced_hit && priced_magnitude && priced_magnitude->damages() && (tagged || item_aware);
    const auto count_contact = [&] {
        if (hit.depth != 0 || hit.weapon_admitted || (priced_hit && priced_hit->caps.any())) return;
        auto& tally = cs.hit_tallies[{hit.ability_id, hit.instance}][hit_record_of(hit)];
        ++tally.per_actor[hit.target];
        ++tally.total;
    };
    if (state && !hit.moves_nothing) {
        if (native_damage) {
            auto use = effects().use_of(*state, hit.charge, false);
            bind_hit_history(cs, hit, use);
            use.reviewed_item_hit = item_hit;
            if (item_hit && hit.source_actor) use.target_is_source = hit.source_actor == hit.target;
            use.pvp_force = hit.pvp_force;
            use.owner_key = client_key;
            use.caster_at = cs.position_current;
            use.target_at = std::array<double, 3>{target->x, target->y, target->z};
            use.target_facing_deg = npc_facing(*target);
            if (const auto* record = effect_records().hit_by_id(hit_record_of(hit))) {
                auto event = hit_event_of(hit, 0);
                if (record->miss && record->block) {
                    const auto miss = effects().hit_roll(*record, hit.target, use, event, false,
                                                         aoc::world::EffectClock::now());
                    if (!miss) return;
                    if (*miss) {
                        auto missed = ability_records(hit);
                        missed.moves_nothing = true;
                        confirm_hit(cs, addr, client_key, hit.target, missed, 0, aoc::protocol::emit::kHitMiss);
                        log_miss_event(cs, client_key, hit.ability_id, target->id, "miss roll");
                        event.hit_flags = aoc::protocol::emit::kHitMiss;
                        event.stat_mods.clear();
                        event.effective_stat_mods.clear();
                        applying_hit_groups_.add(client_key, hit.ability_id, hit.instance, hit.shot,
                            hit.projectile, event, hit.target);
                        // Native146BAECF9..ED16 broadcasts the unchanged hit
                        // to OwnerHits, including Miss targets (docs/tank-fixes.md).
                        effects().owner_hits(client_key, character_actor(client_key), event, {hit.target}, true);
                        effects().applying_hit_reactions(client_key, character_actor(client_key), event, {hit.target},
                            aoc::net::EffectEngine::HitReactionPhase::Settled);
                        count_contact();
                        if (const auto* origin = world.find(hit.target))
                            recurse_landing(cs, addr, client_key, state, hit, *origin);
                        return;
                    }
                    const auto block = effects().hit_roll(*record, hit.target, use, event, true,
                                                          aoc::world::EffectClock::now());
                    if (!block) return;
                    if (*block) resolved_flags |= aoc::protocol::emit::kHitBlock;
                }
                const auto rolled = effects().native_damage_critical(*record, hit.target,
                    use, std::chrono::steady_clock::now(), {}, event.source_record, event.source_type);
                crit = {(rolled.flags & aoc::protocol::emit::kHitCrit) != 0, rolled.multiplier};
                resolved_flags |= rolled.flags;
                event.hit_flags = resolved_flags;
                const auto source = ability_records(hit);
                const auto* magnitude = effect_records().magnitude(effect_records().magnitude_name(source.damage));
                if (magnitude)
                    native_amount = effects().native_damage_amount(*magnitude, hit.target, use,
                        std::chrono::steady_clock::now(), event);
            }
            if (!native_amount) return;
        } else {
            const auto* critical_hit = effect_records().hit_by_id(hit_record_of(hit));
            // A hit priced without native DamageMod rolls its miss as the native branch above does: the hit's own
            // rate or the profile's UniversalMissChance, the creature's Evasion less the striker's Accuracy (Weapon
            // Training feeds it), behind the native eligibility gate (`hit_roll`, player_hit_defense.cpp). A miss
            // lands nothing and still tells OwnerHits.
            if (critical_hit) {
                auto use = effects().use_of(*state, hit.charge, false);
                bind_hit_history(cs, hit, use);
                use.owner_key = client_key;
                use.caster_at = cs.position_current;
                use.target_at = std::array<double, 3>{target->x, target->y, target->z};
                use.target_facing_deg = npc_facing(*target);
                auto event = hit_event_of(hit, 0);
                if (effects().hit_roll(*critical_hit, hit.target, use, event, false,
                                       aoc::world::EffectClock::now()).value_or(false)) {
                    auto missed = ability_records(hit);
                    missed.moves_nothing = true;
                    confirm_hit(cs, addr, client_key, hit.target, missed, 0, aoc::protocol::emit::kHitMiss);
                    log_miss_event(cs, client_key, hit.ability_id, target->id, "miss roll");
                    event.hit_flags = aoc::protocol::emit::kHitMiss;
                    event.stat_mods.clear();
                    event.effective_stat_mods.clear();
                    applying_hit_groups_.add(client_key, hit.ability_id, hit.instance, hit.shot,
                        hit.projectile, event, hit.target);
                    effects().owner_hits(client_key, character_actor(client_key), event, {hit.target}, true);
                    effects().applying_hit_reactions(client_key, character_actor(client_key), event, {hit.target},
                        aoc::net::EffectEngine::HitReactionPhase::Settled);
                    count_contact();
                    if (const auto* origin = world.find(hit.target))
                        recurse_landing(cs, addr, client_key, state, hit, *origin);
                    return;
                }
            }
            crit = roll_player_crit(*state, *target, school_of_hit(hit_record_of(hit)),
                effect_records().hit_by_id(hit_record_of(hit)), hit.target, cs.position_current, hit.ability_id);
        }
    }
    const double legacy_amount = hit.damage * crit.multiplier;
    const auto legacy_modified = !native_amount && state
        ? instigator_hit_mod_legacy_amount(*state, client_key, hit.target, ability_records(hit).damage, legacy_amount)
        : std::optional<double>(legacy_amount);
    if (!legacy_modified) return;
    const int32_t dealt = native_amount ? std::max<int32_t>(0, static_cast<int32_t>(std::lround(*native_amount)))
        : std::max<int32_t>(crit.hit ? 1 : 0, static_cast<int32_t>(std::lround(*legacy_modified)));
    auto incoming = hit_event_of(hit, -static_cast<float>(native_amount.value_or(dealt)));
    incoming.hit_flags = static_cast<uint8_t>(resolved_flags | aoc::abilities::creature_blow_flags(false, crit.hit));
    const auto defended = hit.moves_nothing ? std::optional<aoc::net::NpcDamageResult>{}
        : aoc::net::apply_npc_effect_defenses(world, effects(), hit.target, native_amount.value_or(dealt), false,
            character_actor(client_key), std::move(incoming), aoc::world::EffectClock::now());
    const auto strike = defended ? defended->strike : hit.moves_nothing ? bare() : world.strike(hit.target, dealt);
    if (!strike.hit) {
        spdlog::warn("[Combat] {} took no hit from {} of {}", id, hit.shot + 1, hit.shots);
        return;
    }
    const auto name = definition ? definition->name : std::string("an unnamed record");
    // How far past its own schedule the drain got to this hit. The queue
    // is drained on every inbound packet and on the heartbeat, so this is
    // the resolution of those, and it is the only lateness the server can
    // see -- what the animation does with its play rate, and the curve a
    // homing projectile flies, it cannot (docs/abilities.md).
    const auto lag = std::chrono::duration<double>(std::chrono::steady_clock::now() - hit.due).count();
    const auto crit_word = crit.hit ? fmt::format(" (crit x{:.2f})", crit.multiplier) : std::string{};
    if (hit.shots > 1)
        spdlog::info("[Combat] {} of {} from {} hits {} for {}{} ({} left of {}), {:.0f} ms after "
                     "its {:.2f}s mark", hit.shot + 1, hit.shots, name, id, strike.damage, crit_word,
                     strike.remaining, max_health, lag * 1000.0, hit.planned);
    else
        spdlog::info("[Combat] {} hits {} for {}{} ({} left of {}), {:.0f} ms after its {:.2f}s mark",
                     name, id, strike.damage, crit_word, strike.remaining, max_health, lag * 1000.0, hit.planned);
    // The first landing only: every later shot of the same volley is on
    // the same schedule and says nothing new.
    if (hit.shot == 0)
        spdlog::info("[Timing] {} lands {:.2f}s planned, {:.0f} ms lag{}", name, hit.planned,
                     lag * 1000.0, hit.from_release ? " (from release)" : "");
    auto records = ability_records(hit);
    if (native_amount) records.requested_health = -static_cast<float>(*native_amount);
    blame(hit.target, client_key, strike.damage, records.hit);
    note_strike(hit.target, strike, event_name_of(client_key), name);
    // A landing whose own record recurses into the ability's real damage
    // -- the beam's `_Recurse`, key 11, or a point key of the same shape,
    // Chain Lightning's key 8 (`point_gated` above) -- is never confirmed
    // on the wire itself; only what it fires in turn is (pcaps/mage_combat_
    // ability_rotation.zip: nine `_Dmg` confirmations per cast, never one
    // for `_Recurse`; `aoc::abilities::key_recurses_into_own_damage`,
    // notify_hits.h). Everything else about the landing -- blame, the
    // health publish below, its effects and its own recursion -- still
    // runs; Slumber's and Blizzard's bare landings keep their
    // confirmation, the predicate being false for both.
    if (!aoc::abilities::key_recurses_into_own_damage(hit.ability_id, hit.hit_key, ability_hits(),
                                                      effect_records(), damage_catalog(),
                                                      timing_catalog().timing_of(ability_catalog(), hit.ability_id))
        && !point_gated)
        confirm_hit(cs, addr, client_key, hit.target, records, strike.damage,
                    static_cast<uint8_t>(resolved_flags | aoc::abilities::creature_blow_flags(strike.killed, crit.hit)));
    // A landing that moves nothing sends no health either: retail's carries
    // no stat mod, and a population actor needs no exception to that.
    if (!hit.moves_nothing) publish_npc_health(cs, addr, client_key, hit.target);
    // What the passives standing on the caster make of this hit, and
    // what the debuffs standing on the struck make of being hit.
    {
        auto event = hit_event_of(hit, -static_cast<float>(strike.damage));
        // Mana Poison's owner reward asks EffectiveValue. Carry the actual
        // health change, separately from the existing Value event field:
        // overkill must not reward health the enemy did not have. That is
        // `strike.damage`: `strike` cuts the blow to the health it had left.
        event.effective_stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(strike.damage)}};
        // Lethal on the blow that killed (`creature_blow_flags`): what the
        // Hex mark's `Summoner_Hex_KillReset` waits for (R3-5); Crit what
        // Keen Edge's proc waits for (#102).
        event.hit_flags = static_cast<uint8_t>(resolved_flags | aoc::abilities::creature_blow_flags(strike.killed, crit.hit));
        // Value is requested damage; EffectiveValue is actual Health lost, including overkill for every class.
        event.stat_mods = {{aoc::world::kHealthStat, hit.moves_nothing ? 0.0f
            : native_amount ? -static_cast<float>(*native_amount) : -static_cast<float>(dealt)}};
        event.effective_stat_mods = {{aoc::world::kHealthStat,
            hit.moves_nothing ? 0.0f : -static_cast<float>(strike.damage)}};
        event.target_views = {effect_world_.view(hit.target)};
        applying_hit_groups_.add(client_key, hit.ability_id, hit.instance, hit.shot,
                                 hit.projectile, event, hit.target);
        effects().owner_hits(client_key, character_actor(client_key), event, {hit.target}, true);
        // Grouped contacts dispatch once after their complete cohort is assembled.
        effects().applying_hit_reactions(client_key, character_actor(client_key), event, {hit.target},
            aoc::net::EffectEngine::HitReactionPhase::Settled);
        effects().settled_body_and_spirit_reactions(client_key, character_actor(client_key), hit.target, event);
        if (!defended || !defended->incoming_notified) effects().owner_is_hit_npc(aoc::world::npc_owner_key(hit.target), hit.target,
            event, character_actor(client_key));
    }
    // The other half of this hit, the same one a field's tick applies.
    // An ability's hits carry effects too -- Frostbolt chills, Lightning
    // Strike shocks, Firebolt staggers -- and none of them happened while
    // only the lingering path asked.
    const auto before_effects = aoc::world::effect_names(effect_world_, hit.target);
    const auto landing_now = aoc::world::EffectClock::now();
    if (!strike.killed) {
        land_effects(cs, addr, client_key, state, hit.target, hit.ability_id,
                     hit_record_of(hit), hit.charge, 0, hit.extra_hit != 0 || requirement_gated, false, {}, hit.pvp_force, true, &hit, landing_now);
        if (carried(hit)) land_carried_hits(cs, addr, client_key, state, hit, *target);
            trace_hit(client_key, hit, id, strike.damage, before_effects,
                      aoc::world::effect_names(effect_world_, hit.target));
        // And where its own teleport record stands what it struck:
        // `Tank_Grapple_Teleport_Hit` pulls the creature in front of the
        // tank in one step (`teleport_struck`, npc_movement.inl). Only a
        // creature this hit left standing: both captured uses struck a
        // living one (docs/grapple-pull.md), and nothing read says what
        // retail does with one its teleporting hit killed.
        teleport_struck(cs, client_key, hit.target, hit_record_of(hit));
    } else {
            trace_hit(client_key, hit, id, strike.damage, before_effects, {});
        // A hit that kills has still landed -- it is confirmed and
        // logged above like any other -- and its own caster still wants
        // whatever it puts on itself (`EffectsAppliedToSelf`,
        // Doublestrike's three buffs among them). Only the target-facing
        // half is skipped, as it always was: a debuff has nowhere to
        // stand on what this hit just killed (found in review,
        // 2026-09-24).
        land_effects(cs, addr, client_key, state, hit.target, hit.ability_id,
                     hit_record_of(hit), hit.charge, 0, hit.extra_hit != 0 || requirement_gated, true, {}, hit.pvp_force, true, &hit, landing_now);
    }
    // And what this hit fires in turn, around what it struck -- whether
    // or not that is still standing: the spread is around the spot.
    // A landing the animation itself made counts against its record's
    // caps; a recursive one was counted when it was queued.
    count_contact();
    recurse_landing(cs, addr, client_key, state, hit, *target, landing_now);
    if (!strike.killed) return;
    spdlog::info("[Combat] {} dies", id);
    effects().owner_dies(aoc::world::npc_owner_key(hit.target), hit.target, character_actor(client_key));
    queue_npc_death(cs, hit.target);
    if (state) credit_kill(cs, addr, client_key, *state, strike, hit.target);
}

void GameServer::land_effect_damage(const std::string& owner_key, uint64_t actor,
                        const std::vector<EffectDamage>& dealt, uint64_t source,
                        uint64_t effect_record) {
    if (dealt.empty()) return;
    // An effect a creature put on (owner key "npc:<actor>"; round 2,
    // stage 2.7): landed on the player as the creature's tick.
    if (const auto creature = aoc::world::npc_owner_actor(owner_key)) {
        land_creature_tick(*creature, actor, dealt, source, effect_record);
        return;
    }
    const auto client = clients_.find(owner_key);
    const auto state = character_states_.snapshot(owner_key);
    if (!client || !state) return;
    const bool supports_reflect_context = state->identity.class_name == "Tank";
    const auto reaction_source = effects().reaction_source();
    // A reaction's hit goes out under the reaction, predicted by no client: no
    // client ran it, and the ability that fired it is not its source
    // (aoc_mage_ability_rotation_frostbolt_shatter_proc.pcap, 2.699 and 2.731 s:
    // Reaction type, Mage_Status_Shocked_Reaction, (0, 0); hit_confirmation_codec.h:
    // a reaction's hit is (0, 0) in all 35).
    const auto under_reaction = [](HitRecords& records, uint64_t reaction) {
        records.source_type = aoc::abilities::kReactionType;
        records.source = reaction;
        records.predicted = false;
    };
    auto& cs = *client;
    auto& world = npc_combat();
    for (auto one : dealt) {
        if (!std::isfinite(one.coefficient)) continue;
        if (!one.native_damage) {
            const auto modified = instigator_hit_mod_legacy_amount(*state, owner_key, actor, one.damage_id, one.coefficient);
            if (!modified) continue;
            one.coefficient = *modified;
        }
        HitRecords confirmed{aoc::protocol::emit::AbilityComponentCodec::kAbilityTypeId, source,
                             one.hit_id, one.damage_id};
        if (effect_record) confirmed.origin_reaction = one.origin_reaction;
        confirmed.heal_flags = one.heal_flags;
        if (one.native_damage) confirmed.requested_health = -static_cast<float>(one.coefficient);
        if (one.confirmation_source) {
            confirmed.source_type = one.confirmation_source->type;
            confirmed.source = one.confirmation_source->record;
            confirmed.predicted = one.confirmation_source->predicted_autonomous;
            confirmed.predicted_simulated = one.confirmation_source->predicted_simulated;
        } else if (reaction_source) {
            under_reaction(confirmed, reaction_source);
        } else if (effect_record) {
            confirmed.source_type = aoc::stats::kEffectType;
            confirmed.source = effect_record;
        }
        const auto* struck = world.find(actor);
        if (struck && struck->attackable()) {
            // A tick scales off the school its hit names (`hit_schools`), as a cast's landing does: a
            // Bleed's Element.Physical on Physical Power and Physical Mitigation, not the greater power.
            auto amount = one.flat ? static_cast<int32_t>(std::lround(one.coefficient))
                                   : scaled_damage(*state, one.coefficient, struck,
                                                   hit_schools(one.hit_id, *state));
            if (amount <= 0) continue;
            // A DamageMod tick rolls its crit as a direct hit does (`crit_blow`); a flat one is no DamageMod.
            uint8_t crit_flags = 0;
            if (!one.flat && !one.native_damage)
                amount = static_cast<int32_t>(std::lround(crit_blow(*state, *struck, one.hit_id, actor, amount,
                                                                    crit_flags, cs.position_current)));
            const auto permissions = pair_permissions(cs.char_id, actor, false, one.pvp_force, true);
            if (!permissions || !(*permissions & aoc::world::combat_action::kHarm)) continue;
            const auto id = struck->id;
            aoc::world::ReactionEvent incoming;
            incoming.hit_record = one.hit_id; incoming.source_type = confirmed.source_type;
            incoming.source_record = confirmed.source; incoming.hit_flags = static_cast<uint8_t>(one.heal_flags | crit_flags);
            incoming.pvp_force = one.pvp_force;
            if (const auto* record = effect_records().hit_by_id(one.hit_id)) {
                incoming.hit_name = record->name; incoming.tags = record->tags;
            }
            const auto defended = aoc::net::apply_npc_effect_defenses(world, effects(), actor,
                one.native_damage ? one.coefficient : static_cast<double>(amount), false,
                character_actor(owner_key), std::move(incoming), aoc::world::EffectClock::now());
            const auto strike = defended ? defended->strike : world.strike(actor, amount);
            if (!strike.hit) continue;
            spdlog::info("[Combat] {} burns {} for {} ({} left)", one.hit, id,
                         strike.damage, strike.remaining);
            blame(actor, owner_key, strike.damage, one.hit_id);
            note_strike(actor, strike, state->identity.name, one.hit);
            confirm_hit(cs, cs.addr, owner_key, actor, confirmed, strike.damage,
                        static_cast<uint8_t>(one.heal_flags | crit_flags
                            | aoc::abilities::creature_blow_flags(strike.killed)));
            publish_npc_health(cs, cs.addr, owner_key, actor);
            {
                // A tick's hit is the effect's, not the ability's: a passive
                // that asks for the ability's own hits tells them apart by
                // the source type. `source_record` names the effect itself
                // when the caller knows which one (`effect_record`), not the
                // ability that put it on -- the two are different records,
                // and a trigger that compares `GetHitSourceRecord()` to a
                // record literal reads its guid, not what confirmed the hit.
                aoc::world::ReactionEvent event;
                event.hit_record = one.hit_id;
                event.source_record = effect_record ? effect_record : source;
                event.source_type = aoc::stats::kEffectType;
                if (const auto* record = effect_records().hit_by_id(one.hit_id)) {
                    event.tags = record->tags;
                    event.hit_name = record->name;
                }
                event.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(strike.damage)}};
                event.effective_stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(strike.damage)}};
                // The tick's cached force flag goes on to the reactions it fires, for every class
                // (docs/pvp-corruption.md, "Force flag caching").
                event.pvp_force = one.pvp_force;
                // Overkill changes EffectiveValue, never the requested Value, for every source.
                event.stat_mods = {{aoc::world::kHealthStat, one.native_damage
                    ? -static_cast<float>(one.coefficient) : -static_cast<float>(amount)}};
                event.effective_stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(strike.damage)}};
                event.target_views = {effect_world_.view(actor)};
                event.landing_ability = source;
                event.source_record = confirmed.source;
                event.source_type = confirmed.source_type;
                if (reaction_source && !one.confirmation_source) {
                    event.source_record = reaction_source;
                    event.source_type = aoc::abilities::kReactionType;
                }
                // Lethal on the tick that killed, as on a blow (`land_hit`):
                // retail's Spirit Shred tick that finished its mob was confirmed
                // flags=2 (aoc_summoner_ability_rotation_20260218_140035.pcap,
                // 39.432 s), and a hexed mob a tick kills resets Hex the same way.
                event.hit_flags = static_cast<uint8_t>(one.heal_flags | crit_flags
                    | aoc::abilities::creature_blow_flags(strike.killed));
                effects().owner_hits(owner_key, character_actor(owner_key), event, {actor});
                effects().applying_hit_reactions(owner_key, character_actor(owner_key), event, {actor});
                effects().settled_body_and_spirit_reactions(owner_key, character_actor(owner_key), actor, event);
                if (!defended || !defended->incoming_notified) effects().owner_is_hit_npc(aoc::world::npc_owner_key(actor), actor,
                    event, character_actor(owner_key));
            }
            if (!strike.killed) continue;
            spdlog::info("[Combat] {} dies", id);
            effects().owner_dies(aoc::world::npc_owner_key(actor), actor, character_actor(owner_key));
            queue_npc_death(cs, actor);
            credit_kill(cs, cs.addr, owner_key, *state, strike, actor);
            continue;
        }

        if (land_effect_on_pet(owner_key, actor, one, confirmed, source)) continue;
        if (land_effect_on_mount(owner_key, actor, one, confirmed, source)) continue;

        // What struck is not an NPC: check if actor is a player character (e.g. Tank Delay Pain self-damage).
        const auto character = character_effects_.character_of(actor);
        const auto target_key = character ? caster_of(*character) : std::nullopt;
        auto* const target_client = target_key ? clients_.find(*target_key) : nullptr;
        if (!target_client || !target_key) break;
        const auto target_state = character_states_.snapshot(*target_key);
        if (!target_state || target_state->dead || target_client->player_death.shown_dead()) break;
        if (target_client->invulnerable) continue;
        // Another player's pair rule is read again at every tick, for any class: a Combatant's flag wears off
        // (`PvpFlags::expire`), and a tick that outlived it must not keep landing on a player the rule now protects.
        // Authored self-damage is not a hostile act against another combatant.
        if (actor != character_actor(owner_key)
            && !(pair_permissions(cs.char_id, actor, false, one.pvp_force, true).value_or(0)
                       & aoc::world::combat_action::kHarm)) continue;

        // A DoT tick (Bleeding, Hemorrhage, Poisoned, Spirit Shred, Sap Drain, ...) is a DamageMod
        // coefficient, not flat health. Price it as the creature branch above does and apply the struck
        // player's own contested mitigation, as a direct legacy hit does. Only a DamageMod magnitude: another
        // positive Health coefficient is not damage (player_health_loss).
        auto loss = player_health_loss(one);
        uint8_t crit_flags = 0;
        const auto* tick_magnitude = effect_records().magnitude(effect_records().magnitude_name(one.damage_id));
        const bool damage_mod = tick_magnitude && tick_magnitude->id == one.damage_id && tick_magnitude->damages();
        if (!loss && !one.flat && !one.native_damage && one.coefficient > 0 && damage_mod) {
            const auto schools = hit_schools(one.hit_id, *state);
            const auto raw = scaled_damage(*state, one.coefficient, nullptr, schools);
            loss = static_cast<float>(crit_blow(*state, *target_state, one.hit_id, actor,
                aoc::abilities::DamageMath::player_blow_on_player(stat_design_.get(), *state, *target_state, raw, schools),
                crit_flags, cs.position_current, target_client->position_current));
        }
        if (!loss || !std::isfinite(*loss) || !(*loss > 0)) continue;

        aoc::world::ReactionEvent event;
        event.hit_record = one.hit_id;
        event.source_record = effect_record ? effect_record : source;
        event.source_type = aoc::stats::kEffectType;
        event.pvp_force = one.pvp_force;  // every class's, as on a creature above
        event.source_record = confirmed.source;
        event.source_type = confirmed.source_type;
        event.hit_flags = one.heal_flags;
        event.landing_ability = source;
        if (crit_flags) event.hit_flags = static_cast<uint8_t>(event.hit_flags.value_or(0) | crit_flags);
        if (const auto* record = effect_records().hit_by_id(one.hit_id)) {
            event.tags = record->tags;
            event.hit_name = record->name;
        }
        double landed_amount = *loss;
        // A tick the native formula priced carries Corruption's dampening already; any other is dampened here, before
        // the guard reads it.
        if (!one.native_damage) landed_amount *= corruption_dampening_of(cs.char_id, target_client->char_id);
        if (!one.native_damage && actor != character_actor(owner_key)) {
            if (const auto* hit_rec = effect_records().hit_by_id(one.hit_id)) {
                auto target_use = effects().use_of(*state, 1.0f, false);
                target_use.caster_effects = nullptr;
                landed_amount *= effects().hit_mod_damage_mult(*hit_rec, actor, target_use,
                    aoc::world::EffectClock::now(), effect_record ? effect_record : source,
                    effect_record ? aoc::stats::kEffectType : aoc::abilities::kAbilityRecordType);
            }
        }
        double deferred_guard_stamina = 0;
        std::shared_ptr<const aoc::world::ReactionEvent> causal_hit;
        if (one.current_hit || one.causal_hit) {
            // Only the shared native Reflect reader supplies this dual
            // context. A partial/aliased event cannot fall back to a flat hit.
            if (!supports_reflect_context || !one.current_hit || !one.causal_hit || !one.native_damage
                || one.hit != "Tank_Deflect_Reflect_Hit" || one.current_hit->hit_record != one.hit_id
                || !one.current_hit->native_hit || !one.current_hit->native_header
                || one.current_hit->native_hit->instigator_actor != character_actor(owner_key)
                || !one.current_hit->native_hit->source_actor
                || one.current_hit->native_hit->targets.size() != 1
                || !one.current_hit->native_hit->targets.front().valid
                || one.current_hit->native_hit->targets.front().actor != actor) continue;
            event = *one.current_hit;
            causal_hit = one.causal_hit;
            confirmed.actor_instigator = event.native_hit->instigator_actor;
            confirmed.actor_source = event.native_hit->source_actor;
            confirmed.source_type = event.source_type;
            confirmed.source = event.source_record;
            const auto* hit = effect_records().hit_by_id(event.hit_record);
            if (!hit) continue;
            // The Source is the reflecting character: its position and capsule radius. A projectile is its own
            // Source in native (radius 0, its location); this hit carries no projectile position, so the
            // caster's stands in (docs/guard-arc-native.md, "Not proven"). Facing is the actor yaw standing in
            // for native's mesh rotation.
            bool in_arc = true;
            if (target_client->position_current && cs.position_current)
                in_arc = aoc::abilities::guard_in_arc(target_client->facing_deg,
                    *target_client->position_current, *cs.position_current, aoc::world::kPlayerCapsuleRadiusCm);
            const bool guarding = in_arc && (hit->targets & aoc::world::affected_target::kEnemy)
                && aoc::abilities::guard_blocks(target_client->drains);
            if (guarding) {
                const auto guarded = guarded_player_blow(*target_client, *target_state, landed_amount,
                    false, hit->id, true);
                if (!guarded) continue;
                landed_amount = guarded->amount;
                deferred_guard_stamina = guarded->stamina_cost;
                event.hit_flags = aoc::combat::player_hit_block_flags(event.hit_flags.value_or(0), guarding, false);
            }
            event.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(landed_amount)}};
            if (deferred_guard_stamina > 0)
                event.stat_mods.emplace_back(aoc::world::kStaminaStat, -static_cast<float>(deferred_guard_stamina));
            auto raw = std::make_shared<aoc::combat::NativeHitEvent>(*event.native_hit);
            raw->targets.front().flags = event.hit_flags.value_or(0);
            raw->targets.front().stat_mods = event.stat_mods;
            raw->targets.front().effective_stat_mods.clear();
            event.native_hit = std::move(raw);
        }
        std::array<double, 3> here{};
        if (target_client->position_current) {
            const auto& at = *target_client->position_current;
            here = {static_cast<double>(at[0]), static_cast<double>(at[1]), static_cast<double>(at[2])};
        }
        land_on_player(*target_client, *target_key, actor, *target_state, landed_amount,
                       confirmed,
                       std::move(event), character_actor(owner_key), state->identity.name, one.hit, here,
                       &owner_key, nullptr, deferred_guard_stamina, std::move(causal_hit));
    }
}

void GameServer::land_effects(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                  const std::optional<aoc::world::CharacterSnapshot>& state,
                  uint64_t actor, uint64_t ability, uint64_t hit_record,
                  float charge, uint64_t source_actor, bool requirement_passed,
                  bool killed_by_this_hit,
                  const std::vector<std::pair<uint64_t, double>>& kept_terms,
                  std::optional<bool> pvp_force, bool press_applied_self,
                  const ClientState::PendingHit* source_hit,
                  std::optional<aoc::world::EffectClock::Clock::time_point> at,
                  bool allow_flat_health, bool targeted) {
    (void)addr;
    const bool hit_targeted = targeted && (!source_hit || source_hit->targeted);
    // Effect application may synchronously launch other hits. Retain this
    // use before those appends or another accepted trigger changes it.
    const auto targeted_hit = source_hit && source_hit->pvp_attack_intent
        ? std::optional(*source_hit) : std::nullopt;
    // An effect aimed at enemies that lands on another player is a hostile act though it deals no damage (a snare, a
    // stun): the caster turns Combatant and is told whom they hit (docs/pvp-flag.md; retail's trigger is not dumped).
    // Only where the pair rule lets the caster harm that player: an area that mixes enemies and allies lands its
    // allied half here too, and that is not harm. A blow that killed has flagged already (`land_on_player`).
    if (!killed_by_this_hit) {
        const auto* aimed = effect_records().hit_by_id(hit_record);
        const auto character = aimed && (aimed->targets & aoc::world::affected_target::kEnemy)
            ? character_effects_.character_of(actor) : std::nullopt;
        const auto victim_key = character ? caster_of(*character) : std::nullopt;
        if (victim_key && *victim_key != client_key
            && (pair_permissions(cs.char_id, actor, false, pvp_force, hit_targeted).value_or(0)
                & aoc::world::combat_action::kHarm)
            && !character_states_.read(*victim_key, [](const auto& sheet) { return sheet.dead(); }).value_or(true))
            note_player_harm(character_actor(client_key), *victim_key);
    }
    // An effect for allies that lands on another living player is a helpful act: the caster turns Combatant when
    // that player's alignment flags a Support, and is told whom they helped (`PvpFlags::acted`, docs/pvp-flag.md).
    // Not covered: what does not come through here, a heal over time's tick (`show_effect_heal`) and a reaction's
    // rescue, and an effect for a party or raid that does not name allies.
    if (!killed_by_this_hit) {
        const auto* aimed = effect_records().hit_by_id(hit_record);
        const auto character = aimed && (aimed->targets & aoc::world::affected_target::kAlly)
            ? character_effects_.character_of(actor) : std::nullopt;
        const auto helped_key = character ? caster_of(*character) : std::nullopt;
        if (helped_key && *helped_key != client_key
            && (pair_permissions(cs.char_id, actor, false, pvp_force, hit_targeted).value_or(0)
                & aoc::world::combat_action::kHelp)
            && !character_states_.read(*helped_key, [](const auto& sheet) { return sheet.dead(); }).value_or(true))
            note_player_help(character_actor(client_key), *helped_key);
    }
    // Where the two stand and how the caster sees the creature, for a
    // requirement that asks: Shadowstep's Advantage wants more than 15 m and
    // an enemy (`Rogue_ShadowStep_Target`).
    aoc::net::EffectEngine::Placement placed;
    placed.pvp_force = pvp_force;
    placed.now = at;
    placed.allow_flat_health = allow_flat_health;
    // A Mana gain this landing makes is confirmed under what carried it.
    if (source_hit) {
        const auto [gain_type, gain_record] = landing_source(*source_hit);
        placed.gain_source_type = gain_type;
        placed.gain_source = gain_record;
    }
    placed.reviewed_item_hit = state && aoc::combat::reviewed_item_hit(ability_catalog().find(ability));
    placed.caster_at = cs.position_current;
    // A gate fired back on the caster from the enemy its parent struck
    // (`Default_Self`): that enemy is its `GetSource()` (#1765, Barrage).
    if (source_actor && source_actor != actor && actor == character_actor(client_key))
        placed.source_view = effect_world_.view(source_actor);
    if (const auto target = hit_recipient_of(cs, client_key, actor, pvp_force, false, hit_targeted)) {
        placed.target_at = target->at;
        placed.target_facing_deg = target->facing_deg;
        placed.target_as = target->candidate;
    }
    const auto landing_ticket = cs.ticket_serial;
    const bool admitted = effects().land(client_key, state, actor, ability, hit_record, charge, source_actor == actor,
                   requirement_passed, character_actor(client_key), killed_by_this_hit,
                   [this, ability, press_applied_self](uint64_t effect_id) {
                       // An admitted instant choice skipped the press list;
                       // its hit must still apply that list's self effects.
                       return press_applied_self && ability_effect_already_applies(ability, effect_id);
                   },
                   kept_terms, placed);

    const auto* aimed = effect_records().hit_by_id(hit_record);
    const auto* live_caster = clients_.find(client_key);
    if (admitted && targeted_hit && !killed_by_this_hit && aimed
        && live_caster && live_caster->ticket_serial == landing_ticket
        && live_caster->char_id == targeted_hit->pvp_attack_intent->attacker
        && (aimed->targets & aoc::world::affected_target::kEnemy)
        && (pair_permissions(targeted_hit->pvp_attack_intent->attacker, actor, false, pvp_force, hit_targeted).value_or(0)
            & aoc::world::combat_action::kHarm))
        if (const auto character = character_effects_.character_of(actor))
            note_personal_pvp_harm(*targeted_hit, *character);

    // A hit's own knockback (bAppliesImpulse; #742 Get Off The Stage). Only an
    // admitted landing moves anyone.
    if (admitted)
        apply_hit_impulse(cs, client_key, state, actor, hit_record, killed_by_this_hit, pvp_force, landing_ticket,
                          hit_targeted);

    // Functional Charge knockback baseline. The accepted bare key3 shares
    // this effects landing on actual players and NPCs. Native physics is
    // still incomplete; this applies a bounded, nonfreezing endpoint.
    constexpr uint64_t charge_hit = 0x5429e5dc9c320819ULL;
    constexpr uint64_t charge_marker = 6064631108923951130ULL;
    const auto* definition = ability_catalog().find(ability);
    const auto* fired = effect_records().hit_by_id(hit_record);
    if (hit_record != charge_hit || !definition || definition->name != "Tank_Charge"
        || !state || state->dead || state->identity.class_name != "Tank" || killed_by_this_hit
        || !fired || !fired->requirement.empty() || !fired->stat_mods.empty()
        || actor == character_actor(client_key)) return;
    auto* caster = clients_.find(client_key);
    if (!caster || caster->ticket_serial != landing_ticket || !caster->position_current
        || caster->char_id != state->identity.id) return;
    const auto recipient = hit_recipient_of(*caster, client_key, actor, pvp_force, false, hit_targeted);
    if (!recipient || !recipient->candidate.alive
        || !(pair_permissions(state->identity.id, actor, false, pvp_force, hit_targeted).value_or(0)
             & aoc::world::combat_action::kHarm)) return;
    // Actual authored SelectInt(GetEffectCount(instigator,marker)>0,300,0).
    if (!effects().standing_effect(character_actor(client_key), charge_marker)) return;
    const auto body = knockable(actor);
    if (!body.player && !body.npc) return;
    const auto from = recipient->at;
    const auto destination = aoc::combat::charge_displacement_endpoint(*caster->position_current, from,
                                                                       body.player != nullptr);
    if (!destination) return;
    // Charge turns the struck to face its origin (ImpulseRotationBehavior FaceOrigin).
    const double yaw = std::atan2((*caster->position_current)[1]-from[1],
        (*caster->position_current)[0]-from[0]) * 180.0 / std::numbers::pi;
    displace_struck(body, actor, from, *destination, yaw);
}

GameServer::Knockable GameServer::knockable(uint64_t actor) {
    Knockable body;
    const auto owner = character_effects_.character_of(actor);
    const auto target_key = owner ? caster_of(*owner) : std::nullopt;
    auto* player = target_key ? clients_.find(*target_key) : nullptr;
    auto* npc = npc_combat().mutable_find(actor);
    if ((!player && !npc)
        || (player && aoc::combat::MountCcPolicy::blocks_knockback(player->invulnerable, player->teleport.has_value()))
        || (npc && (!npc->attackable() || aoc::world::ignores_crowd_control(npc->monster_definition)))) return body;
    body.player = player;
    if (player && target_key) body.player_key = *target_key;
    body.npc = player ? nullptr : npc;
    return body;
}

bool GameServer::displace_struck(const Knockable& body, uint64_t actor, const std::array<double, 3>& from,
                                 std::array<double, 3> to, std::optional<double> face_yaw_deg) {
    auto* player = body.player;
    auto* npc = body.npc;
    if (!player && !npc) return false;
    const double standing = player ? aoc::world::kPlayerStandingHeightCm
        : aoc::world::standing_height_of(npc->monster_definition);
    const auto agent = player ? aoc::world::creature_agent(aoc::world::kPlayerCapsuleRadiusCm) : npc_agent(*npc);
    const double feet_from[3]{from[0],from[1],from[2]-standing};
    const double feet_to[3]{to[0],to[1],to[2]-standing};
    // Existing body-aware navigation rays bound this short correction.
    // They are not a native airborne swept-capsule solver.
    if (world_ground().blocked(feet_from, feet_to, agent)) return false;
    const auto ground = world_ground().step(from[0],from[1],from[2]-standing,to[0],to[1],agent);
    if (ground.ok) to = {ground.x,ground.y,ground.feet_z+standing};
    if (player) {
        if (aoc::combat::MountCcPolicy::dismount_before_displacement(
                player->active_mount.has_value(),
                player->active_mount && player->active_mount->ridden) &&
            !body.player_key.empty()) {
            dismount_mount(*player, body.player_key, "displaced by crowd control");
        }
        const double yaw = face_yaw_deg.value_or(player->facing_deg);
        // Reuse the existing move-response conversation without its long
        // streaming hold. Stale pre-correction moves stay untrusted.
        player->teleport = aoc::net::PlayerTeleport::displaced(from,to,yaw,aoc::world::EffectClock::now());
        player->position_current = to;
        player->position_logged = to;
        player->facing_deg = yaw;
        player->fall.reset();
    } else {
        const double yaw = face_yaw_deg.value_or(npc_facing(*npc));
        aoc::world::apply_teleport(*npc, {to[0],to[1],to[2],yaw}, npc_walkers_, npc_facing_);
        npc_combat().moved(actor);
        npc->moving = false;
        send_npc_movement_to_watchers(*npc,yaw,0,0,NpcMoveOptions{.reliable=true});
    }
    return true;
}

bool GameServer::knock_back_struck(uint64_t actor, const aoc::abilities::EffectHit& fired, double speed, double angle,
                                   const ImpulseScene& scene, const std::string& who) {
    if (!fired.impulse || !std::isfinite(speed) || !std::isfinite(angle) || !(speed > 0)) return false;
    const auto& impulse = *fired.impulse;
    constexpr double kDegrees = std::numbers::pi / 180.0;
    const auto& target = scene.target;
    // The origin's location: Instigator / Owner the striker, Source the hit's
    // source (the striker here), Target the struck.
    const auto origin = impulse.origin_location == "Target" ? target
        : impulse.origin_location == "Source" ? scene.source : scene.instigator;
    const auto toward = [&](const std::array<double, 3>& from) -> std::optional<double> {
        if (origin[0] == from[0] && origin[1] == from[1]) return std::nullopt;
        return std::atan2(origin[1] - from[1], origin[0] - from[0]);
    };
    std::optional<double> yaw;
    const auto& orientation = impulse.origin_orientation;
    if (orientation == "Instigator" || orientation == "Owner") yaw = scene.instigator_facing_deg * kDegrees;
    else if (orientation == "Source") yaw = scene.source_facing_deg * kDegrees;
    else if (orientation == "Target") yaw = scene.target_facing_deg * kDegrees;
    else if (orientation == "TargetToOrigin") yaw = toward(target);
    else if (orientation == "InstigatorToOrigin") yaw = toward(scene.instigator);
    else if (orientation == "SourceToOrigin" || orientation == "SourceToOriginZ") yaw = toward(scene.source);
    // Straight up turns nothing: any yaw will do.
    if (!yaw && std::abs(angle - 90.0) < 1e-6) yaw = scene.target_facing_deg * kDegrees;
    if (!yaw) {
        spdlog::debug("[Combat] {}: impulse orientation {} has no direction here; no knockback", fired.name,
                      orientation);
        return false;
    }
    const auto body = knockable(actor);
    if (!body.player && !body.npc) return false;
    const bool player = body.player != nullptr;
    // The launch velocity: the local direction turned by the orientation, its
    // horizontal share `speed cos(angle)` and `speed sin(angle)` up (a
    // velocity change, so no mass).
    const double length = std::hypot(impulse.direction_x, impulse.direction_y);
    if (!(length > 0)) return false;
    const double across = speed * std::cos(angle * kDegrees) / length;
    std::array<double, 3> velocity{
        (impulse.direction_x * std::cos(*yaw) - impulse.direction_y * std::sin(*yaw)) * across,
        (impulse.direction_x * std::sin(*yaw) + impulse.direction_y * std::cos(*yaw)) * across,
        std::max(0.0, speed * std::sin(angle * kDegrees))};
    const double gravity = 980.0 * (player ? 2.5 : 1.0);
    const double flight_s = 2.0 * velocity[2] / gravity;
    const auto facing_origin = toward(target);
    const std::optional<double> face = impulse.rotation == "FaceOrigin" && facing_origin
        ? std::optional<double>(*facing_origin / kDegrees) : std::nullopt;
    const double horizontal = std::hypot(velocity[0], velocity[1]);
    if (player) {
        // The client flies it: one correction in place, into MOVE_Falling,
        // carrying the velocity. Its own movement draws the arc under its
        // 2.5x gravity and brakes on landing (GroundFriction 8 x
        // BrakingFrictionFactor 2, BrakingDecelerationWalking 2048).
        auto* client = body.player;
        if (aoc::combat::MountCcPolicy::dismount_before_displacement(
                client->active_mount.has_value(),
                client->active_mount && client->active_mount->ridden) &&
            !body.player_key.empty()) {
            dismount_mount(*client, body.player_key, "knocked back by " + fired.name);
        }
        const double yaw_deg = face.value_or(client->facing_deg);
        const auto slide = aoc::combat::knockback_slide(horizontal);
        const auto airborne = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(flight_s + slide.seconds()));
        client->teleport = aoc::net::PlayerTeleport::launched(target, velocity, yaw_deg, airborne,
                                                              aoc::world::EffectClock::now());
        client->position_current = target;
        client->facing_deg = yaw_deg;
        client->fall.reset();
        spdlog::info("[Combat] {}'s {} launches {} ({:.0f} at {:.0f} degrees: {:.0f} cm/s across, {:.0f} up, "
                     "{:.2f} s in the air)", who, fired.name, client->char_id, speed, angle, horizontal, velocity[2],
                     flight_s);
        return true;
    }
    // A creature the server moves: along its arc, tick by tick
    // (`settle_launched_creatures`), and no further than it could walk the
    // same way (#1297). Standing on known ground, the arc is cut to where a
    // walk from its feet along the throw stops (`WorldGround::step`): at a
    // wall, at a drop no walk takes, or at ground the collision fills, such
    // as the hall under an upper floor marked bFillCollisionUnderneathForNavmesh
    // in the Halls of Judication. Thrown past that, it landed where no walk
    // leads back, its chase found no way and it leashed. Off any known
    // floor, a wall in the way keeps it rising and falling where it stood.
    auto* npc = body.npc;
    const double standing = aoc::world::standing_height_of(npc->monster_definition);
    const auto agent = npc_agent(*npc);
    const double feet_from[3]{target[0], target[1], target[2] - standing};
    const double feet_to[3]{target[0] + velocity[0] * flight_s, target[1] + velocity[1] * flight_s,
                            target[2] - standing};
    if (horizontal > 0 && flight_s > 0) {
        double reach = 1.0;
        if (world_ground().climb(feet_from[0], feet_from[1], feet_from[2], agent)) {
            const auto walk =
                world_ground().step(feet_from[0], feet_from[1], feet_from[2], feet_to[0], feet_to[1], agent);
            if (!walk.ok) reach = walk.fraction;
        } else if (world_ground().blocked(feet_from, feet_to, agent)) {
            reach = 0.0;
        }
        velocity[0] *= reach;
        velocity[1] *= reach;
    }
    std::erase_if(launched_creatures_, [&](const auto& up) { return up.actor == actor; });
    npc_walkers_.erase(actor);
    npc->moving = false;
    const auto now = std::chrono::steady_clock::now();
    LaunchedCreature up;
    up.actor = actor;
    up.start = target;
    up.velocity = velocity;
    up.gravity = gravity;
    up.yaw_deg = face.value_or(npc_facing(*npc));
    up.launched = now;
    up.flight_s = flight_s;
    launched_creatures_.push_back(up);
    spdlog::info("[Combat] {}'s {} launches actor {:#x} ({:.0f} at {:.0f} degrees: {:.0f} cm/s across, {:.0f} up, "
                 "{:.2f} s in the air)", who, fired.name, actor, speed, angle, std::hypot(velocity[0], velocity[1]),
                 velocity[2], flight_s);
    settle_launched_creatures(now);   // a level shove has no flight: it slides at once
    return true;
}

void GameServer::ground_launched_creature_at_rest(uint64_t actor) {
    const auto it = std::find_if(launched_creatures_.begin(), launched_creatures_.end(),
                                 [actor](const LaunchedCreature& up) { return up.actor == actor; });
    if (it == launched_creatures_.end()) return;
    const LaunchedCreature up = *it;
    launched_creatures_.erase(it);
    auto* npc = npc_combat().mutable_find(actor);
    if (!npc) return;
    const double standing = aoc::world::standing_height_of(npc->monster_definition);
    double ground_z = up.start[2];
    if (const auto floor = world_ground().settle(npc->x, npc->y, npc->z - standing, npc_agent(*npc))) {
        ground_z = floor->z + standing;
    } else if (const auto left = world_ground().settle(up.start[0], up.start[1], up.start[2] - standing, npc_agent(*npc))) {
        ground_z = left->z + standing;
    }
    aoc::world::apply_teleport(*npc, {npc->x, npc->y, ground_z, up.yaw_deg}, npc_walkers_, npc_facing_);
    npc_combat().moved(actor);
    npc->moving = false;
    send_npc_movement_to_watchers(*npc, up.yaw_deg, 0, 0, NpcMoveOptions{.reliable = true});
}

void GameServer::settle_launched_creatures(std::chrono::steady_clock::time_point now) {
    if (launched_creatures_.empty()) return;
    constexpr auto kShowEvery = std::chrono::milliseconds(50);
    constexpr double kRadians = 180.0 / std::numbers::pi;
    std::erase_if(launched_creatures_, [&](LaunchedCreature& up) {
        auto* npc = npc_combat().mutable_find(up.actor);
        if (!npc) return true;
        if (!npc->alive()) {
            const double standing = aoc::world::standing_height_of(npc->monster_definition);
            double ground_z = up.start[2];
            if (const auto floor = world_ground().settle(npc->x, npc->y, npc->z - standing, npc_agent(*npc))) {
                ground_z = floor->z + standing;
            } else if (const auto left = world_ground().settle(up.start[0], up.start[1], up.start[2] - standing, npc_agent(*npc))) {
                ground_z = left->z + standing;
            }
            aoc::world::apply_teleport(*npc, {npc->x, npc->y, ground_z, up.yaw_deg}, npc_walkers_, npc_facing_);
            npc_combat().moved(up.actor);
            npc->moving = false;
            send_npc_movement_to_watchers(*npc, up.yaw_deg, 0, 0, NpcMoveOptions{.reliable = true});
            return true;
        }
        const double t = std::chrono::duration<double>(now - up.launched).count();
        const auto arc = [&](double s) {
            return std::array<double, 3>{up.start[0] + up.velocity[0] * s, up.start[1] + up.velocity[1] * s,
                                         up.start[2] + up.velocity[2] * s - 0.5 * up.gravity * s * s};
        };
        // The arc is flown over the ground, not through it (#1189). The floor
        // its feet stand on or are pushed out of (`WorldGround::settle`): a
        // throw up a slope meets the ground before the arc is back at the
        // height it left, and one down a slope comes down past that height.
        const double standing = aoc::world::standing_height_of(npc->monster_definition);
        auto at = arc(t);
        const auto floor = world_ground().settle(at[0], at[1], at[2] - standing, npc_agent(*npc));
        const bool falling = up.velocity[2] - up.gravity * t <= 0;
        bool landed = false;
        if (floor && floor->z >= at[2] - standing - aoc::world::WorldGround::kOnFloorCm) {
            // Its feet at the ground: coming down, it lands there. Going up,
            // feet in ground higher than it left (a slope it was thrown up)
            // land there too; in its own ground's rise it rides on over it.
            const bool in_ground = floor->z > at[2] - standing;
            const auto left = world_ground().settle(up.start[0], up.start[1], up.start[2] - standing, npc_agent(*npc));
            landed = falling || (in_ground && left && floor->z > left->z + aoc::world::WorldGround::kOnFloorCm);
            if (landed || in_ground) at[2] = floor->z + standing;
        } else if (!floor && t >= up.flight_s) {
            // No ground known here (off the heights and the collision): it
            // lands where its arc is back at the height it left.
            at = arc(up.flight_s);
            at[2] = up.start[2];
            landed = true;
        }
        if (!landed) {
            // In the air: where its arc has it now, its velocity shown with it.
            npc->x = at[0];
            npc->y = at[1];
            npc->z = at[2];
            npc->moving = true;
            npc_combat().moved(up.actor);
            if (now - up.last_shown >= kShowEvery) {
                up.last_shown = now;
                send_npc_movement_to_watchers(*npc, up.yaw_deg, up.velocity[0], up.velocity[1], NpcMoveOptions{});
            }
            return false;
        }
        // Landed: on the ground where the arc came down, then the slide its
        // braking leaves it (dv/dt = -16 v - 2048, UCharacterMovementComponent's).
        const std::array<double, 3> land = at;
        aoc::world::apply_teleport(*npc, {land[0], land[1], land[2], up.yaw_deg}, npc_walkers_, npc_facing_);
        npc_combat().moved(up.actor);
        npc->moving = false;
        send_npc_movement_to_watchers(*npc, up.yaw_deg, 0, 0, NpcMoveOptions{.reliable = true});
        const double across = std::hypot(up.velocity[0], up.velocity[1]);
        if (across > 0) {
            aoc::combat::CreaturePush slide;
            slide.heading_deg = std::atan2(up.velocity[1], up.velocity[0]) * kRadians;
            slide.path = aoc::combat::knockback_slide(across);
            push_creature(*npc, slide, "a knockback's landing");
        }
        return true;
    });
}

void GameServer::apply_hit_impulse(ClientState& cs, const std::string& client_key,
                                   const std::optional<aoc::world::CharacterSnapshot>& state, uint64_t actor,
                                   uint64_t hit_record, bool killed_by_this_hit, std::optional<bool> pvp_force,
                                   uint64_t landing_ticket, bool targeted) {
    const auto* fired = effect_records().hit_by_id(hit_record);
    if (!fired || !fired->impulse || killed_by_this_hit || !state || state->dead) return;
    // Tank Charge's own knockback hit keeps its reviewed, marker-gated path
    // (land_effects, below); its side hit comes through here.
    if (fired->name == "Tank_Charge_Knockback_Hit") return;
    const auto& impulse = *fired->impulse;
    // Every impulse a player's ability carries is a velocity change; a
    // mass-scaled impulse is not modelled.
    if (!impulse.velocity_change || actor == character_actor(client_key)) return;
    if (cs.ticket_serial != landing_ticket || !cs.position_current || cs.char_id != state->identity.id) return;
    const auto recipient = hit_recipient_of(cs, client_key, actor, pvp_force, false, targeted);
    if (!recipient || !recipient->candidate.alive
        || !(pair_permissions(state->identity.id, actor, false, pvp_force, targeted).value_or(0)
             & aoc::world::combat_action::kHarm)) return;
    const auto now = std::chrono::steady_clock::now();
    auto use = effects().use_of(*state, 1.0f, false);
    // An empty expression is none: no magnitude is no knockback (Meteor's
    // landing), no angle is level (FAoCExpression's zero).
    const auto speed = impulse.magnitude.empty() ? std::nullopt
        : effects().number_of(impulse.magnitude, actor, now, fired->name + " ImpulseMagnitude", &use);
    const auto angle = impulse.angle.empty() ? std::optional<double>(0.0)
        : effects().number_of(impulse.angle, actor, now, fired->name + " ImpulseAngle", &use);
    // A magnitude of nothing is the record's own "no knockback here" (Get Off
    // The Stage on a Siege_Channel_Buff target).
    if (!speed || !angle || !(*speed > 0)) return;
    ImpulseScene scene;
    scene.instigator = *cs.position_current;
    scene.instigator_facing_deg = cs.facing_deg;
    scene.source = scene.instigator;
    scene.source_facing_deg = cs.facing_deg;
    scene.target = recipient->at;
    scene.target_facing_deg = recipient->facing_deg;
    knock_back_struck(actor, *fired, *speed, *angle, scene, state->identity.name);
}

void GameServer::apply_creature_impulse(const aoc::world::NpcCombatant& npc, uint64_t hit_id,
                                        const std::string& target) {
    const auto* fired = effect_records().hit_by_id(hit_id);
    if (!fired || !fired->impulse || !fired->impulse->velocity_change) return;
    const auto* client = clients_.find(target);
    const auto state = character_states_.snapshot(target);
    if (!client || !client->position_current || !state || state->dead) return;
    const auto actor = character_actor(target);
    auto use = creature_use(npc);
    const auto now = std::chrono::steady_clock::now();
    const auto& impulse = *fired->impulse;
    const auto speed = impulse.magnitude.empty() ? std::nullopt
        : effects().number_of(impulse.magnitude, actor, now, fired->name + " ImpulseMagnitude",
                              use ? &*use : nullptr);
    const auto angle = impulse.angle.empty() ? std::optional<double>(0.0)
        : effects().number_of(impulse.angle, actor, now, fired->name + " ImpulseAngle", use ? &*use : nullptr);
    if (!speed || !angle || !(*speed > 0)) return;
    ImpulseScene scene;
    scene.instigator = {npc.x, npc.y, npc.z};
    scene.instigator_facing_deg = npc_facing(npc);
    scene.source = scene.instigator;
    scene.source_facing_deg = scene.instigator_facing_deg;
    scene.target = *client->position_current;
    scene.target_facing_deg = client->facing_deg;
    knock_back_struck(actor, *fired, *speed, *angle, scene, npc.id);
}

void GameServer::recurse_landing(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     const std::optional<aoc::world::CharacterSnapshot>& state,
                     const ClientState::PendingHit& landed, const aoc::world::NpcCombatant& origin,
                     std::optional<aoc::world::EffectClock::Clock::time_point> at,
                     const std::vector<std::pair<uint64_t, double>>* pre_kept_terms) {
    if (!state || landed.depth >= kRecursionDepthMax) return;
    const auto* fired = effect_records().hit_by_id(hit_record_of(landed));
    if (!fired || fired->recursive.empty()) return;
    // Whether the landing that started this chain is itself a window key
    // that recurses into the ability's own damage -- the beam's key 11,
    // never confirmed on the wire on its own
    // (`aoc::abilities::key_recurses_into_own_damage`, notify_hits.h) --
    // asked once here, from the root landing, and carried unchanged
    // through every level `walk_recursion` descends to (its own
    // recursive call passes it straight through): a link found deeper in
    // the chain, `Mage_EE_Lightning_Damage_Bounce` under
    // `_Lightning_Status` under `_Recurse`, is asked about the beam's own
    // key 11, never about `_Lightning_Status`'s own (which is not a
    // window key at all). A self hit's synthetic landing
    // (`land_on_self`) carries no window key of its own either, so this
    // is always false there.
    const bool root_recurses = aoc::abilities::key_recurses_into_own_damage(
        landed.ability_id, landed.hit_key, ability_hits(), effect_records(), damage_catalog(),
        timing_catalog().timing_of(ability_catalog(), landed.ability_id));
    walk_recursion(cs, addr, client_key, state, landed, *fired, landed.target, origin, landed.depth,
                   root_recurses, at, pre_kept_terms);
}

void GameServer::walk_recursion(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                    const std::optional<aoc::world::CharacterSnapshot>& state,
                    const ClientState::PendingHit& landed, const aoc::abilities::EffectHit& fired,
                    uint64_t origin_actor, const aoc::world::NpcCombatant& origin, int depth,
                    bool root_recurses,
                    std::optional<aoc::world::EffectClock::Clock::time_point> at,
                    const std::vector<std::pair<uint64_t, double>>* pre_kept_terms,
                    bool default_recursive_only) {
    if (!state || depth >= kRecursionDepthMax) return;
    const auto* definition = ability_catalog().find(landed.ability_id);
    const auto name = definition ? definition->name : std::string("an unnamed record");
    const bool item_hit = aoc::combat::reviewed_item_hit(definition);
    const auto now = at ? *at : aoc::world::EffectClock::now();
    // What `fired` bound with `keep_beyond_scope` on the actor it struck,
    // for the hits it fires in turn: `Bard_Misc_Gambit_Self` reads the
    // `Bard_Gambit` its parent bound (`EffectEngine::terms_kept_beyond`).
    const auto kept_terms = pre_kept_terms
        ? *pre_kept_terms
        : effects().terms_kept_beyond(client_key, state, fired, origin_actor, landed.charge);
    // The caster's use, for the caps below: `Rogue_Throw_Bounce`'s
    // max_global asks `GetSkillPurchased(GetInstigator(), Rogue,
    // Rogue_Passive_Throw_Ricochet)` (5 bounces bought, else 2), which a
    // use-less read answers 0 (world/npc_effect_context.cpp), so Ricochet
    // never counted (#1048). The struck actor the recursion spreads from
    // stands as the expression's source (`target_is_source`).
    auto cap_use = effects().use_of(*state, landed.charge, true);
    cap_use.pvp_force = landed.pvp_force;
    for (const auto& link : fired.recursive) {
        const auto* next = effect_records().hit_by_id(link.hit_id);
        if (!next) continue;
        // Who is in question: the struck actor itself when the targeting
        // names no area, everyone standing in the area around it when it
        // does. Read with the caster's own facing -- the only facing
        // this server tracks, `cs.facing_deg` -- because a sphere at the
        // record's own location zero is unmoved by it (every enemy-
        // struck recursion this walks today: `Mage_LightningStrike_AOE`,
        // `Mage_ChainLightning_Targeting_Recursive`, both offset
        // (0,0,0), design/targeting-volumes.json), but a box is not:
        // `Tank_AOE_Combo_Targeting` sits 250-500 cm *ahead*, and read
        // radially (no facing) that ahead collapsed to its leftover
        // `sphere_radius` field, 24 cm, plus a body -- catching nobody a
        // stomp was ever meant to reach (design/targeting-volumes.json:
        // 17170-17199). Not scaled by the operator's melee knob: an
        // area is the record's own size.
            const auto* area = targeting_catalog().volumes_named(link.targeting, link.targeting_id);
        // Friendly AoE sharing (`share_friendly_area` / `share_with_allies`) walks only
        // `Default_Recursive` child hits per reached ally (e.g., Bard_Dance_Nimble_Dispel_CC /
        // _Debuff, #2017); `Default_Self` links already fire once on the caster in `land_on_self`.
        if (default_recursive_only && (area || link.targeting == "Default_Self")) continue;
        const int key = damage_catalog().key_of_hit(landed.ability_id, next->id);
        const auto moved = effect_records().moved_by(next->name);
        const bool native_weapon_damage = item_hit && std::any_of(moved.begin(), moved.end(),
            [](const auto* magnitude) { return magnitude->stat == "Health" && magnitude->damages(); });
        // This child is not an ability hit key. Its own exported magnitude
        // is Ranger_ThunderingShot_2 (2.5), never the normal projectile's 2.0.
        const auto thunder_magnitude = definition && definition->name == "Ranger_ThunderingShot"
            && next->name == "Ranger_ThunderingShot_AOE_Big"
            ? std::find_if(moved.begin(), moved.end(), [](const auto* magnitude) {
                return magnitude->stat == "Health" && magnitude->damages();
            }) : moved.end();
        const bool thunder_damage = thunder_magnitude != moved.end();
        // A link whose landing deals damage (below), as against a gate whose effects and own recursion go on. A key whose
        // own row moves something other than Health is a gate like any effects-only link.
        const bool damaging_link = (key > 0 && !damage_catalog().moves_no_health(landed.ability_id, key))
            || native_weapon_damage || thunder_damage;
        // Whether a landing of this link on `actor` is priced as targeted (#1585), the one rule the gather below, the cap's
        // admission test and both landings ask, so they cannot drift: the body the parent landing was aimed at keeps its
        // aim, except where this link's damage is an area's (`!area &&`, card #1585): that hit lands untargeted, and
        // `land_hit_on_player` refuses it a Combatant without PVP leaf 49. A gate's landing keeps the aim on the origin
        // body, which is what `Mage_Slumber_Aoe` needs to put it to sleep.
        const auto aimed_landing = [&](uint64_t actor) {
            return landed.targeted && actor == origin_actor && !(area && damaging_link);
        };
        std::vector<std::pair<uint64_t, const aoc::world::NpcCombatant*>> candidates;
        // Lives through the candidate loop: the pointers below alias it.
        std::vector<aoc::world::NpcCombatant> held_players;
        if (!area) {
            // `Default_Self` (empty `volumes`, design/ability-targeting.json:
            // valid_angle 0, valid_distance 0) is the caster, not whoever this
            // landing struck. `Rogue_Stab`'s `Rogue_AdvantageRemove` and
            // `Rogue_Thrash_Complete`'s Advantage grant both recurse this way
            // (design/effect-records.json "hits"), and both were landing on
            // the creature instead (round 3, verify:stab-advantage: "the
            // struck actor itself, not the caster"). No `npc` stands for the
            // caster, so `nullptr` here and the two guards below.
            if (link.targeting == "Default_Self")
                candidates.emplace_back(character_actor(client_key), nullptr);
            else
                candidates.emplace_back(origin_actor, &origin);
        } else {
            for (const auto& [actor, npc] : creatures_near_for(cs.char_id, origin.x, origin.y, aoc::abilities::bound_of(*area),
                                                                         config_.combat.body_radius_scale)) {
                if (!npc.attackable()) continue;
                const double body = npc.body_radius_cm * config_.combat.body_radius_scale;
                const bool inside = std::any_of(area->begin(), area->end(),
                    [&](const aoc::abilities::AbilityReach& shape) {
                        return shape.contains(npc.x - origin.x, npc.y - origin.y, cs.facing_deg,
                                              body, 1.0, true, false, npc.floor_cm() - origin.floor_cm());
                    });
                if (inside) candidates.emplace_back(actor, &npc);
            }
            // The player the parent landing was aimed at is priced as targeted by the intent it carries (#1585) when
            // this link's landing on the origin body is (`aimed_landing`): its own area recursion (`Mage_Slumber_Aoe`)
            // keeps the aim on the origin body. A damaging area child lands on it untargeted, so it is gathered as such
            // and without PVP leaf 49 takes no cap slot it could not use. Everyone else in the area is priced untargeted,
            // and `recursion_allows` prices each again.
            const std::optional<aoc::pvp::PvpAttackIntent> gathered_aim =
                aimed_landing(origin_actor) ? landed.pvp_attack_intent : std::nullopt;
            for (const auto& body : hostile_players_in(client_key, origin.x, origin.y,
                                                       aoc::abilities::bound_of(*area), landed.pvp_force, true,
                                                       gathered_aim)) {
                if (aoc::abilities::inside_any_shape(*area, body.x - origin.x, body.y - origin.y, cs.facing_deg,
                                                     body.body_radius_cm, 1.0, true, body.floor_cm() - origin.floor_cm()))
                    held_players.push_back(body);
            }
                // Every pet and mount online: one past the area and the widest body is outside it, skipped before
                // `hit_recipient_of` builds its view.
                const double companion_reach = aoc::world::reach_with_body(aoc::abilities::bound_of(*area),
                                                                           widest_zone_body_cm());
                for (const auto& pet : zone_companions()) {
                    if (aoc::world::beyond_reach(pet.x - origin.x, pet.y - origin.y, companion_reach)) continue;
                    const auto recipient = hit_recipient_of(cs, client_key, pet.actor, landed.pvp_force, false, false);
                    const auto body = pet_owner_of(pet.actor) ? pet_body(pet.actor) : mount_body(pet.actor);
                    if (!recipient || !body || !(recipient->candidate.permissions & aoc::world::combat_action::kHarm)
                        || !combat_actor_reference(client_key, pet.actor)) continue;
                    if (aoc::abilities::inside_any_shape(*area, body->x - origin.x, body->y - origin.y, cs.facing_deg,
                            body->body_radius_cm, 1.0, true, body->floor_cm() - origin.floor_cm())) held_players.push_back(*body);
                }
            for (const auto& body : held_players)
                candidates.emplace_back(body.actor_guid, &body);
        }
        // A gate with no key, no stat_mods and no recursion of its own is
        // sometimes only there to spawn a further projectile -- Frostbolt's
        // passive shard, `Mage_Frostbolt_Shard_SpawnProj`
        // (design/effect-records.json) -- which the export does not
        // join to its projectile except by this link's targeting name
        // matching a `projectile_hits` row's own name
        // (`DamageCatalog::projectile_key_named`, damage_catalog.h; the
        // client's real join, `FAbilityHitRecordBase::ProjectilesToSpawn`,
        // is not exported). Zero for every gate this does not name.
        int shard_key = (!key && next->stat_mods.empty() && next->recursive.empty())
            ? damage_catalog().projectile_key_named(landed.ability_id, link.targeting) : 0;
        // A gate that names the projectile it launches
        // (`EffectHit::projectiles`, design generator):
        // `Bard_Misc_Discordance_Bounce1` launches the ability's projectile
        // key 2, whose `_Hit2` recurses into `_Bounce2`, key 3, `_Hit3`
        // (design/ability-hits.json). A bounce: it leaves from the struck
        // actor for someone this use has not struck yet, so the gate's
        // own candidates skip every actor already tallied (below) -- else
        // the nearest, the origin itself, took its one `max_targets`
        // landing and nothing flew (Bard rounds 1-2, "single target").
        // Pinned to checked bounces for Bard and Rogue_Throw.
        // Frostbolt's targeting-named shard is separate.
        const int launched = aoc::abilities::launched_projectile_key(
            landed.ability_id, *next, ability_hits(), damage_catalog());
        const bool launches = launched != 0;
        if (!shard_key) shard_key = launched;
        const auto struck_in_use = [&](uint64_t actor) {
            const auto found = cs.hit_tallies.find({landed.ability_id, landed.instance});
            if (found == cs.hit_tallies.end()) return false;
            for (const auto& [record, counted] : found->second) {
                const auto hit = counted.per_actor.find(actor);
                if (hit != counted.per_actor.end() && hit->second > 0) return true;
            }
            return false;
        };
        // The speed to fly the shard at, read once per link rather than
        // per candidate. No invented delay: a key the timing export never
        // priced (`AbilityTiming::speeds`) skips the spawn, warning once.
        float shard_speed = 0;
        if (shard_key) {
            const auto* timing = timing_catalog().timing_of(ability_catalog(), landed.ability_id);
            const auto found = timing ? timing->speeds.find(shard_key)
                                      : std::map<int, float>::const_iterator{};
            if (timing && found != timing->speeds.end() && found->second > 0) {
                shard_speed = found->second;
            } else if (guessed_rates_.insert("shard-speed:" + link.targeting).second) {
                spdlog::warn("[Combat] {} names no known speed for its shard's projectile "
                             "key {} ({})", name, shard_key, link.targeting);
            }
        }
        // The shard's targeting filter: its `Sorting[0].Filter`, which the
        // targeting export does not carry yet (design generator
        // reads no +0x40), read off the client's CacheDB record
        // 0x5429e63d08161f88 (an offline CacheDB probe):
        // `GetEffectCountByTag(GetSource(), "Debuff.Shocked") > 0` -- the
        // actor the Frostbolt struck must be Shocked, as the tooltip says.
        // Asked here of that actor, whom the recursion spreads from.
        if (shard_key && shard_speed > 0 && link.targeting == "Mage_Frostbolt_Shard") {
            const auto shocked = effects().number_of(
                "GetEffectCountByTag(GetTarget(), \"Debuff.Shocked\") > 0", origin_actor,
                std::chrono::steady_clock::now(), link.targeting + " filter");
            const bool passes = shocked && *shocked != 0;
            spdlog::info("[Combat] {}'s shards from {}: the struck target is {}Shocked{}", name,
                         origin.id, passes ? "" : "not ", passes ? ", spawning" : ", none spawn");
            if (!passes) shard_speed = 0;
        }
        // The record's own caps, each an expression: how many this
        // firing may strike, how often one target, how many in the use
        // in all. Chain Lightning is 1, 1 and 6. A hit that names no
        // per-target cap strikes each target once, because a chain that
        // could re-strike its own origin would never end.
        const auto cap = [&](const std::string& expression, const std::string& label) -> std::optional<int> {
            return recursion_cap(expression, origin_actor, now, label, &cap_use);
        };
        const auto max_targets = cap(next->caps.max_targets, next->name);
        const auto max_per_target = cap(next->caps.max_per_target, next->name).value_or(1);
        const auto max_global = cap(next->caps.max_global, next->name);
        // The shard's own caps, not the gate's -- `Mage_Frostbolt_Shard_
        // SpawnProj` carries none at all, and `Mage_Frostbolt_Hit_Shard`
        // (its projectile's landing) carries max_targets 4, max_per_target
        // 1 (design/effect-records.json). Read with the same
        // `cap` reader and tallied under the shard's own record id, so
        // max_per_target survives every firing of this link within one use.
        const aoc::abilities::EffectHit* shard_record = nullptr;
        std::optional<int> shard_max_targets, shard_max_global;
        int shard_max_per_target = 1;
        ClientState::HitTally* shard_tally = nullptr;
        if (shard_key) {
            if (const auto* thrown = damage_catalog().projectile_landing(landed.ability_id, shard_key))
                shard_record = effect_records().hit_by_id(thrown->hit_id);
            if (shard_record) {
                shard_max_targets = cap(shard_record->caps.max_targets, shard_record->name);
                shard_max_per_target = cap(shard_record->caps.max_per_target, shard_record->name).value_or(1);
                shard_max_global = cap(shard_record->caps.max_global, shard_record->name);
                shard_tally = &cs.hit_tallies[{landed.ability_id, landed.instance}][shard_record->id];
            }
        }
        // The link's own shape (abilities/notify_hits.h, `implicit_once_per_use`).
        const bool implicit_once =
            aoc::abilities::implicit_once_per_use(fired, area != nullptr, link.targeting);
        // The relaxation below only ever waives an *implicit*
        // once-per-target default -- `next->caps.max_per_target` empty,
        // so `max_per_target` above is this function's own default of 1,
        // never a number the data actually named -- and only for a chain
        // whose root landing is itself a window key that recurses into
        // the ability's own damage (`root_recurses`, from
        // `recurse_landing`): the beam's key 11, ticking every ~0.34 s
        // and letting the same one target take all nine `_Dmg`
        // confirmations of one cast
        // (pcaps/mage_combat_ability_rotation.zip,
        // aoc_mage_ability_rotation_lightning_prismatic_beam.pcap). An
        // *explicit* `max_per_target` always applies regardless --
        // `Mage_EE_Lightning_Damage_Bounce`'s 1, reached through
        // `_Lightning_Status` under that same `_Recurse`.
        // `Mage_ArcaneVolley`'s seven projectile landings into
        // `_Empowered` and `Ranger_RainingDeath_Landing`'s into `_Hit`
        // are not window keys of this shape -- their root landing does
        // not recurse into the ability's own damage -- so they keep the
        // ordinary once-per-target default even where their own `fired`
        // record carries no caps either; the two beam captures are the
        // only evidence for relaxing it.
        const bool enforce_per_target = !aoc::abilities::lands_per_parent_landing(*next, link.targeting)
            && (!next->caps.max_per_target.empty() || !root_recurses || implicit_once);
        auto& tally = cs.hit_tallies[{landed.ability_id, landed.instance}][next->id];
        // Proliferation's first exported sorting filter prefers a target
        // without THIS instigator's Spirit Shred; another summoner's mark
        // must not make it count as already marked. Its second filter
        // excludes the source (ability-targeting.json, same record name).
        const auto* spirit_shred = link.targeting == "Summoner_Passive_SpiritShred_Proliferation"
            ? effect_records().find("Summoner_SpiritShred") : nullptr;
        const auto has_own_shred = [&](uint64_t actor) {
            const auto view = effect_world_.view(actor);
            return spirit_shred && view && std::any_of(view->effects.begin(), view->effects.end(),
                [&](const auto& effect) {
                    return effect.record == spirit_shred->id && effect.instigator == client_key
                        && (!effect.expires.time_since_epoch().count() || effect.expires > now);
                });
        };
        std::sort(candidates.begin(), candidates.end(), [&](const auto& a, const auto& b) {
            if (spirit_shred) {
                const bool a_has = has_own_shred(a.first);
                const bool b_has = has_own_shred(b.first);
                if (a_has != b_has) return !a_has;
            }
            return std::hypot(a.second->x - origin.x, a.second->y - origin.y)
                 < std::hypot(b.second->x - origin.x, b.second->y - origin.y);
        });
        std::vector<uint64_t> actors;
        actors.reserve(candidates.size());
        for (const auto& candidate : candidates) actors.push_back(candidate.first);
        int shard_landings = 0;
        // The record's own caps, asked for a gate hit as much as a
        // damaging one: a `Default_Self` gate lands once per candidate
        // `walk_recursion` is called for, and the caster is the one
        // candidate on every call a multi-target parent hit makes --
        // `Rogue_Kick_AOE` calls this once per goblin struck, and without
        // them `Rogue_AdvantageRemove`'s `max_global "1"` did not stop the
        // second and third call from landing it on the caster again, each
        // stacking a fresh `Rogue_Trounce` (round 3, three-way review).
        // Per-tick, not per-use, only where `enforce_per_target` above
        // says the beam's own root recursion and an implicit cap both
        // allow it. A landing is counted before it runs
        // (abilities/recursion_caps.h): a gate's own recursion, walked
        // from inside it, has to see it -- Bounce into Bounce found its
        // own origin first and landed on it again at every depth.
        const aoc::abilities::RecursionCaps caps{max_targets, max_per_target, max_global, enforce_per_target};
        std::vector<ClientState::PendingHit> weapon_group;
        std::vector<ClientState::PendingHit> body_and_spirit_group;
        const auto& hit_reactions = reactions().reactions_of_hit(next->id);
        const bool body_and_spirit_cohort = area
            && std::any_of(hit_reactions.begin(), hit_reactions.end(), [](const auto& rule) {
                return rule.targets.hit_instigators_pet && std::any_of(rule.hits.begin(), rule.hits.end(),
                    [](const auto& hit) { return hit.name == "Summoner_Passive_BodyAndSpirit_HealthMana"; });
            });
        const int landings = aoc::abilities::land_capped(actors, caps, tally,
            [&](size_t i) {
                // A bounce leaves the struck actor for someone this use
                // has not struck yet (`launched_projectile_key`, above).
                if (launches && link.targeting != "Mage_Frostbolt_Shard"
                    && (candidates[i].first == origin_actor || struck_in_use(candidates[i].first)))
                    return false;
                if (area && (spirit_shred || next->id == fired.id)
                    && candidates[i].first == origin_actor)
                    return false;
                if (!recursive_hit_in_sight(cs, client_key, landed.ability_id,
                                                 link.targeting, candidates[i].first)) return false;
                const bool recursive_targeted = aimed_landing(candidates[i].first);
                return recursion_allows(*next, *state, landed, origin_actor, candidates[i].first,
                                        candidates[i].second, now, cs.position_current, recursive_targeted);
            },
            [&](size_t i) -> std::optional<std::function<void()>> {
                const uint64_t actor = candidates[i].first;
                const aoc::world::NpcCombatant* npc = candidates[i].second;
                // A key whose own row moves something other than Health --
                // `_Fire_Status` (Status_Burning), `_Arcane_Mana` (Mana) --
                // is a gate like any effects-only link, not a dropped
                // landing: `ability_damage` already answers 0 for it
                // (`DamageCatalog::moves_no_health`), and falling into the
                // `key > 0` branch below used to `continue` past its effects
                // and its own recursion along with the number
                // (arcane_circle_prismatic_fire.pcap: `_Fire_Status` rides
                // every one of ten `_Dmg` ticks). Same gate, same reason:
                // `Cleric_Judgment`'s key 3, `Cleric_Judgment_Enemy_Burn`,
                // now applies `Status_BurningStat` instead of being dropped
                // here, which the data says it does (round 2 review).
                if (damaging_link) {
                    // A hit that deals damage needs a struck creature to deal
                    // it to; `Default_Self`'s candidate is the caster, and
                    // neither `Rogue_AdvantageRemove` nor `Rogue_Thrash_Complete`
                    // moves a stat, so this is not reached for them today.
                    if (!npc) return std::nullopt;
                    // Back on the hit's own source the coefficient may be
                    // another: the book's split takes `primary` there.
                    auto damage = key > 0 ? ability_damage(*state, landed.ability_id, npc, key, 0,
                                                         actor == origin_actor) : 0;
                    if (thunder_damage) {
                        aoc::net::EffectEngine::Placement placed;
                        placed.caster_at = cs.position_current;
                        placed.target_at = std::array<double, 3>{npc->x, npc->y, npc->z};
                        placed.target_facing_deg = npc_facing(*npc);
                        const auto coefficient = effects().damage_coefficient(**thunder_magnitude, actor, *state,
                            now, false, placed);
                        if (!coefficient || !std::isfinite(*coefficient) || *coefficient <= 0) return std::nullopt;
                        damage = scaled_damage(*state, *coefficient, npc, hit_schools(next->id, *state));
                    }
                    if (damage <= 0 && !native_weapon_damage) return std::nullopt;
                        const auto priced = inputs_just_priced(damage);
                        return [&, actor, damage, priced] {
                        ClientState::PendingHit again{now, actor, landed.ability_id, damage, 0, 1, key,
                                                      landed.planned, false};
                        again.montage = landed.montage;
                        again.charge = landed.charge;
                        again.instance = landed.instance;
                        again.depth = depth + 1;
                        if (thunder_damage) again.extra_hit = next->id;
                        if (thunder_damage || (definition && definition->name == "Summoner_SoulFlare"))
                            again.source_actor = origin_actor;
                        if (native_weapon_damage) {
                            again.extra_hit = next->id;
                            again.source_actor = origin_actor;
                            again.weapon_requirement_passed = true;
                            if (const auto generation = pet_effects_.generation(actor)) again.pet_generation = generation;
                        }
                        // Its parent's projectile as its source, not as
                        // what carries it (`PendingHit::inherit_source`).
                        again.inherit_source(landed);
                        again.targeted = aimed_landing(actor);
                            again.inputs = priced;
                        if (native_weapon_damage) weapon_group.push_back(std::move(again));
                        else if (body_and_spirit_cohort) body_and_spirit_group.push_back(std::move(again));
                        else cs.pending_hits.push_back(again);
                    };
                }
                return [&, actor, npc] {
                    // A hit that deals nothing itself is a gate: its effects
                    // go on, and its own recursion is walked from here -- for
                    // whoever has an `npc` to walk it against. Nothing
                    // `Default_Self` reaches today recurses further.
                    // `requirement_passed` is true: `recursion_allows` above
                    // already asked this hit's own requirement for this
                    // candidate, and `land_effects` asking it again would
                    // roll a `RandDouble()` requirement a second time.
                    const bool origin_slain = !effect_world_.alive(actor);
                    const bool recursive_targeted = aimed_landing(actor);
                    land_effects(cs, addr, client_key, state, actor, landed.ability_id, next->id,
                                 landed.charge, origin_actor, true, origin_slain, kept_terms, landed.pvp_force, true, &landed, now,
                                 !(next->targets & aoc::world::affected_target::kEnemy), recursive_targeted);
                    // A gate that takes no health may still carry threat of its own:
                    // Bard_Misdirection_Recursive's -MagicalPower x 10 override sheds
                    // the Bard's threat on every creature it reaches (#1878,
                    // docs/game/threat.md 1.3). `blame` keeps only a hit that carries
                    // threat (`carries_own_threat`), so a control-only gate starts no fight.
                    if (npc && !origin_slain) blame(actor, client_key, 0, next->id);
                    if (launches && npc) confirm_launch(cs, addr, client_key, landed, next->id, actor, origin);
                    if (npc)
                        walk_recursion(cs, addr, client_key, state, landed, *next, actor, *npc, depth + 1,
                                       root_recurses, now);
                    // The gate's own shard, homed straight from the origin to
                    // this candidate at the projectile's own speed -- the
                    // montage never spawns it, so nothing else queues it
                    // (ability-gates.json, damage_catalog.h,
                    // `projectile_key_named`). Confirmed the same way any
                    // other projectile landing is: `carried_landing` finds
                    // Frostbolt's key-2 row on arrival, no new code for that.
                    // Frostbolt's active filter admits its Shocked source;
                    // GetSource()!=GetTarget() is commented out in
                    // design/targeting-volumes.json:17663. It shares the
                    // landing's four-target cap with the additional enemies.
                    // Other projectile bounces still exclude their origin.
                    if (shard_key && shard_speed > 0 && shard_record && npc
                        && (actor != origin_actor || link.targeting == "Mage_Frostbolt_Shard")
                        && (!shard_max_targets || shard_landings < *shard_max_targets)
                        && (!shard_max_global || shard_tally->total < *shard_max_global)
                        && shard_tally->per_actor[actor] < shard_max_per_target) {
                        const auto distance = std::hypot(npc->x - origin.x, npc->y - origin.y);
                        const auto damage = ability_damage(*state, landed.ability_id, npc, 0, shard_key);
                            const auto priced = inputs_just_priced(damage);
                        if (damage > 0) {
                            ClientState::PendingHit shard{
                                now + std::chrono::milliseconds(static_cast<int>(std::lround(
                                    distance / shard_speed * 1000.0))),
                                actor, landed.ability_id, damage, 0, 1, 0, landed.planned, false};
                            shard.projectile = shard_key;
                            shard.montage = landed.montage;
                            shard.charge = landed.charge;
                            shard.instance = landed.instance;
                            shard.depth = depth + 1;
                            shard.pvp_attack_intent = landed.pvp_attack_intent;
                            // Aimed only when it flies back at the body the parent hit was aimed at (#1585).
                            shard.targeted = recursive_targeted;
                                shard.inputs = priced;
                            cs.pending_hits.push_back(shard);
                            ++shard_tally->per_actor[actor];
                            ++shard_tally->total;
                            ++shard_landings;
                        }
                    }
                };
            });
        if (native_weapon_damage) land_weapon_hit_group(cs, addr, client_key, state, std::move(weapon_group));
        // A bounce gate's own OwnerHits reactions, once per firing from
        // `origin_actor`, with what it struck -- none at the end of a
        // chain. `Rogue_Throw_Bounce`'s `Rogue_Unstable_Affliction` (the
        // Unstable Compound passive, `Rogue_Passive_Shuriken`) puts
        // `Rogue_Throw_Explosive` on the HitSource -- the actor the bounce
        // leaves from -- when it finds nobody further
        // (`GetNumTargets(GetHitEvent()) == 0`) and that actor is not the
        // first one struck (no `Rogue_Throw_First` of this Rogue's on
        // `GetSource()`; design/effect-reactions.json, hit
        // 0x5429e7507eb80b46). The gate is no ability landing, so neither
        // `owner_hits` nor `applying_hit_reactions` ever saw it (#1046).
        // Read here as the recursion reads the gate's own requirement:
        // the actor in question is the source (`use_of(..., true)`), the
        // Rogue the instigator. Only HitSource is a target a bounce names.
        if (launches)
            for (const auto& reaction : reactions().reactions_of_hit(next->id)) {
                if (!reaction.events.owner_hits) continue;
                if (!reaction.targets.hit_source) {
                    spdlog::debug("[Combat] {} names no HitSource; a bounce lands nothing else", reaction.name);
                    continue;
                }
                auto use = effects().use_of(*state, landed.charge, true);
                use.owner_key = client_key;
                use.pvp_force = landed.pvp_force;
                aoc::world::ReactionEvent event;
                event.hit_record = next->id;
                event.hit_name = next->name;
                event.tags = next->tags;
                event.source_record = landed.ability_id;
                event.source_type = aoc::protocol::emit::AbilityComponentCodec::kAbilityTypeId;
                event.num_targets = landings;
                event.pvp_force = landed.pvp_force;
                const auto passed = effects().number_of(reaction.trigger, origin_actor, now, reaction.name,
                                                        &use, &next->tags, &event);
                if (!passed || *passed == 0) continue;
                spdlog::info("[Combat] {}'s {} from {} ({} struck): {} lands on its source", name, next->name,
                             origin.id, landings, reaction.name);
                for (const auto& hit : reaction.hits)
                    land_effects(cs, addr, client_key, state, origin_actor, landed.ability_id, hit.id,
                                 landed.charge, origin_actor, false, false, {}, landed.pvp_force, true, &landed);
            }
        // TargetCountScaling reads the constructed hit's admitted cohort,
        // after requirements/caps, before its individual damage settles.
        for (auto& hit : body_and_spirit_group) {
            hit.num_targets = static_cast<int>(body_and_spirit_group.size());
            cs.pending_hits.push_back(std::move(hit));
        }
        if (landings)
            spdlog::info("[Combat] {} recurses from {} into {}: {} landing(s) within {} ({} of {} in "
                         "this use)", name, origin.id, next->name, landings, link.targeting,
                         tally.total, max_global ? std::to_string(*max_global) : "no cap");
        else if (area)
            spdlog::debug("[Combat] {} recurses from {} into {}: nobody within {} qualifies",
                          name, origin.id, next->name, link.targeting);
        if (shard_landings)
            spdlog::info("[Combat] {} spawns {} {} shard(s)", name, shard_landings, link.targeting);
    }
}

std::optional<bool> GameServer::requirement_result(const std::string& name, const std::string& requirement,
                                       uint64_t actor, std::chrono::steady_clock::time_point now,
                                       const aoc::world::EffectUse* use) {
    const auto value = effects().number_of(requirement, actor, now, name, use);
    if (!value) {
        if (guessed_rates_.insert("requirement:" + name).second)
            spdlog::warn("[Combat] {}'s requirement could not be evaluated", name);
        return std::nullopt;
    }
    return *value != 0;
}

bool GameServer::recursion_allows(const aoc::abilities::EffectHit& next,
                      const aoc::world::CharacterSnapshot& state,
                      const ClientState::PendingHit& landed, uint64_t origin_actor,
                      uint64_t actor, const aoc::world::NpcCombatant* npc,
                      std::chrono::steady_clock::time_point now,
                      const std::optional<aoc::net::CharacterPosition>& caster_at,
                      bool targeted) {
    const auto key = caster_of(state.identity.id);
    const auto* client = key ? clients_.find(*key) : nullptr;
    auto recipient = client ? hit_recipient_of(*client, *key, actor, landed.pvp_force, false, targeted) : std::nullopt;
    if (!recipient && client && actor == origin_actor && npc && !npc->untouchable && !effect_world_.alive(actor)
        && !next.recursive.empty() && next.stat_mods.empty()) {
        // A killing primary hit (land_hit / land_hit_on_player) still spreads through an
        // origin-only gate (`Default_Recursive`, e.g. `Mage_LightningStrike_Hit_Recurse`)
        // to living targets around the spot (#1583). The origin was alive at contact before
        // `strike` zeroed its health; evaluate the gate's target mask and requirement against
        // that contact-time liveness while keeping dead non-origin targets excluded.
        if (const auto permissions = pair_permissions(client->char_id, actor, false, landed.pvp_force, targeted)) {
            HitRecipient slain{};
            slain.candidate.alive = true;
            slain.candidate.is_source = actor == character_actor(*key);
            slain.candidate.player = character_effects_.character_of(actor).has_value();
            if (slain.candidate.player) {
                if (const auto character = character_effects_.character_of(actor)) {
                    if (const auto owner = caster_of(*character))
                        slain.candidate.party = shares_party(*client, *key, {*owner, *character, actor});
                }
            } else {
                slain.candidate.party = bots_.in_party(npc->id);
            }
            slain.candidate.permissions = *permissions;
            recipient = slain;
        }
    }
    if (!recipient || !next.applicable_types || !next.life_states
        || !aoc::world::hit_is_for(next.targets, *next.applicable_types, *next.life_states, recipient->candidate))
        return false;
    const auto candidate = recipient->candidate;
    if (next.requirement.empty()) return true;
    auto use = effects().use_of(state, landed.charge, actor == origin_actor);
    use.pvp_force = landed.pvp_force;
    if (key && actor != origin_actor && actor == character_actor(*key)) use.source_view = effect_world_.view(origin_actor);
    // Where the two stand: `Rogue_AcrobaticStrike_Advantage` asks
    // `Rogue_Facing`, `GetAngleBetween(GetTarget(), GetInstigator()) < 90`
    // (design/stat-equations.json), and refused, AcrobaticStrike never gave
    // Advantage (Rogue kit round 2).
    use.caster_at = caster_at;
    if (npc) {
        use.target_at = std::array<double, 3>{npc->x, npc->y, npc->z};
        // A player's stand-in (`player_body`) has no creature yaw: `npc_facing` answered 0 for every player, so
        // Acrobatic Strike's Advantage on one turned on the map's axis, not on the way the player faced (#1248).
        const auto* player = clients_.find(npc->id);
        use.target_facing_deg = player ? player->facing_deg : npc_facing(*npc);
    }
    use.target_candidate = candidate;
    return requirement_result(next.name, next.requirement, actor, now, &use).value_or(false);
}

std::pair<uint64_t, uint64_t> GameServer::landing_source(const ClientState::PendingHit& hit) {
    // A recursion off a carried landing names its parent's projectile
    // (`PendingHit::source_projectile`): the Book's split hit is
    // `Weapon_Book_Projectile_N`'s in retail, not the chain's.
    return ability_hits().source_of(hit.ability_id, hit.source_projectile_key());
}

GameServer::HitRecords GameServer::ability_records(const ClientState::PendingHit& hit) {
    const auto [source_type, source] = landing_source(hit);
    // An extra key's own hit, and its own magnitude where it deals a
    // blow: the key was read with a coefficient (abilities/notify_hits.h).
    if (hit.extra_hit) {
        auto damage = hit.moves_nothing ? 0 : damage_catalog().damage_record(hit.ability_id, hit.hit_key);
        const auto* definition = ability_catalog().find(hit.ability_id);
        const auto* extra = effect_records().hit_by_id(hit.extra_hit);
        const bool thunder_area = definition && definition->name == "Ranger_ThunderingShot"
            && extra && extra->name == "Ranger_ThunderingShot_AOE_Big";
        if ((hit.hit_num_targets > 0 || thunder_area) && !hit.moves_nothing) {
            const auto* record = effect_records().hit_by_id(hit.extra_hit);
            const auto moved = record ? effect_records().moved_by(record->name)
                                      : std::vector<const aoc::abilities::EffectMagnitude*>{};
            const auto own = std::find_if(moved.begin(), moved.end(), [](const auto* magnitude) {
                return magnitude->stat == "Health" && magnitude->damages();
            });
            damage = own == moved.end() ? 0 : (*own)->id;
        }
        HitRecords out{source_type, source, hit.extra_hit, damage, hit.moves_nothing};
        if (thunder_area) {
            // Retail Archer thunderingshot reference trace packet203: the
            // previous recipient is Source, original projectile record,
            // prediction(0,0); only the damaging AOE_Big is confirmed.
            out.actor_source = hit.source_actor;
            out.predicted = false;
        }
        return out;
    }
    // A landing the ability names no hit of its own for is confirmed
    // under the projectile's hit and magnitude -- `Bard_Mockery_Apply`
    // and `Bard_QuickWit_Dmg` -- the same records `ability_damage` dealt
    // it by.
    if (const auto* thrown = damage_catalog().carried_landing(hit.ability_id, hit.hit_key, hit.projectile)) {
        HitRecords out{source_type, source, thrown->hit_id, thrown->damage_id, hit.moves_nothing};
        const auto* definition = ability_catalog().find(hit.ability_id);
        if (definition && definition->name == "Ranger_ThunderingShot"
            && thrown->hit == "Ranger_ThunderingShot_Projectile") {
            // Retail Archer thunderingshot attack reference trace packet210:
            // no resolvable Source actor, prediction(1,1).
            out.null_source = true;
            out.predicted_simulated = true;
        }
        return out;
    }
    // A dart that carries only effects in, which nothing above names:
    // Sleep Dart's, confirmed under `Rogue_SleepDart` with no magnitude.
    if (const auto* only = carried_effect_only(hit))
        return {source_type, source, only->hit_id, 0, hit.moves_nothing};
    // A bare landing names no magnitude, as an extra key's does not: what
    // `damage_record` picks for a key the join never read is the fallback's
    // -- `Cleric_Condemn_Infernal`'s for Condemn's key 1 -- and the
    // confirmation's log line named it although nothing sends it.
    return {source_type, source, own_hit_record(hit.ability_id, hit.hit_key),
            hit.moves_nothing ? 0 : damage_catalog().damage_record(hit.ability_id, hit.hit_key),
            hit.moves_nothing};
}

const aoc::abilities::ProjectileHit* GameServer::carried_effect_only(const ClientState::PendingHit& hit) {
    if (hit.extra_hit || key_lands_bare(hit.ability_id, hit.hit_key)) return nullptr;
    return damage_catalog().carried_effect_only(hit.ability_id, hit.hit_key, hit.projectile);
}

uint64_t GameServer::own_hit_record(uint64_t ability_id, int hit_key) {
    const auto* definition = ability_catalog().find(ability_id);
    const auto* timing = definition ? timing_catalog().find(definition->name) : nullptr;
    return aoc::abilities::landing_hit_record(ability_id, hit_key, ability_hits(), effect_records(),
                                              damage_catalog(), timing);
}

const aoc::abilities::EffectHit* GameServer::capping_hit_record(uint64_t ability_id, int hit_key) {
    const auto* definition = ability_catalog().find(ability_id);
    const auto* timing = definition ? timing_catalog().find(definition->name) : nullptr;
    return aoc::abilities::capping_hit_record(ability_id, hit_key, ability_hits(), effect_records(),
                                              damage_catalog(), timing);
}

aoc::world::ReactionEvent GameServer::hit_event_of(const ClientState::PendingHit& hit, float health_mod) {
    aoc::world::ReactionEvent event;
    event.pvp_force = hit.pvp_force;
    event.hit_record = hit_record_of(hit);
    // Its source is the one its confirmation names (`landing_source`): the
    // projectile that carried it, where one did. Retail's Book chain and
    // split hits are all `Weapon_Book_Projectile_N`'s (the Keen Edge
    // captures), so Keen Edge's `Ability || (Projectile && !weaponcombo)`
    // arms on Judgment and Smite and never on a chain swing (bug #14) --
    // stamped the ability, every damaging chain hit armed it.
    const auto [source_type, source] = landing_source(hit);
    event.source_type = source_type;
    event.source_record = source;
    event.landing_ability = hit.ability_id;
    event.num_targets = std::max(1, hit.num_targets);
    if (hit.hit_num_targets > 0) {
        event.num_targets = hit.hit_num_targets;
        event.hit_primary = hit.target == hit.hit_primary;
    }
    if (const auto* record = effect_records().hit_by_id(event.hit_record)) {
        event.tags = record->tags;
        event.hit_name = record->name;
    }
    event.stat_mods = {{aoc::world::kHealthStat, health_mod}};
    // A weapon combo's hit is one: every trigger of one carries
    // "Ability.weaponcombo", which `Weapon_Combo_Finisher` asks first.
    // "ComboStep.End", the other half, sits on the hit records of a
    // combo's finishing steps (WeaponCombo_1H_Sceptre_4 and _5, the axe
    // and dagger finishers), and which record a step fires is its
    // montage's own: the step's hit key, adopted from the client export
    // once that montage was played (docs/abilities.md, "Reactions").
    if (const auto* definition = ability_catalog().find(hit.ability_id);
        definition && definition->name.rfind("WeaponCombo_", 0) == 0)
        event.tags.push_back("Ability.weaponcombo");
    return event;
}

uint64_t GameServer::hit_record_of(const ClientState::PendingHit& hit) {
    if (hit.extra_hit) return hit.extra_hit;
    if (const auto* thrown = damage_catalog().carried_landing(hit.ability_id, hit.hit_key, hit.projectile))
        return thrown->hit_id;
    if (const auto* only = carried_effect_only(hit)) return only->hit_id;
    return own_hit_record(hit.ability_id, hit.hit_key);
}

bool GameServer::carried(const ClientState::PendingHit& hit) {
    return damage_catalog().carried_landing(hit.ability_id, hit.hit_key, hit.projectile) != nullptr
        || (hit.projectile && !damage_catalog().hit_record(hit.ability_id, hit.hit_key));
}

const aoc::abilities::EffectHit* GameServer::carried_hit_ready(const aoc::abilities::ProjectileHit& thrown,
                                                   uint64_t actor, std::chrono::steady_clock::time_point now,
                                                   const aoc::world::EffectUse* use, const std::string& whom) {
    const auto* record = effect_records().hit_by_id(thrown.hit_id);
    if (!record) {
        if (guessed_rates_.insert("carried-hit:" + thrown.hit).second)
            spdlog::warn("[Combat] {} names no effect-records row and is skipped", thrown.hit);
        return nullptr;
    }
    if (record->requirement.empty()) return record;
    const auto result = requirement_result(record->name, record->requirement, actor, now, use);
    if (!result) return nullptr;  // could not be evaluated; requirement_result already warned
    if (!*result) {
        spdlog::debug("[Combat] {} does not apply to {}: its requirement", record->name, whom);
        return nullptr;
    }
    return record;
}

void GameServer::land_carried_hits(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                       const std::optional<aoc::world::CharacterSnapshot>& state,
                       const ClientState::PendingHit& hit, const aoc::world::NpcCombatant& target) {
    // The landing's own record is put on by the landing (`land_hit`), so
    // it is skipped here: the projectile's landing, or the effect-only
    // hit that is its whole landing (Sleep Dart's, `carried_effect_only`).
    const auto* landing = damage_catalog().projectile_landing(hit.ability_id, hit.projectile);
    if (!landing) landing = carried_effect_only(hit);
    const auto now = aoc::world::EffectClock::now();
    std::optional<aoc::world::EffectUse> use;
    if (state) {
        use = effects().use_of(*state, hit.charge, false);
        use->pvp_force = hit.pvp_force;
        use->caster_at = cs.position_current;
        use->target_at = std::array<double, 3>{target.x, target.y, target.z};
        use->target_facing_deg = npc_facing(target);
    }
    for (const auto* thrown : damage_catalog().projectile_hits(hit.ability_id, hit.projectile)) {
        if (!thrown->for_enemies() || (landing && thrown->hit_id == landing->hit_id)) continue;
        const auto* record = carried_hit_ready(*thrown, hit.target, now, use ? &*use : nullptr, target.id);
        if (!record) continue;
        land_effects(cs, addr, client_key, state, hit.target, hit.ability_id, thrown->hit_id,
                     hit.charge, 0, true, false, {}, hit.pvp_force, true, &hit, now);
        const auto* definition = ability_catalog().find(hit.ability_id);
        if (definition && definition->name == "Ranger_ThunderingShot"
            && record->name == "Ranger_ThunderingShot_Projectile_Big") {
            auto gate = hit;
            gate.extra_hit = record->id;
            recurse_landing(cs, addr, client_key, state, gate, target, now);
        }
    }
}

GameServer::HitRecords GameServer::zone_records(const aoc::world::ZoneTick& tick, const aoc::abilities::LingeringHit& applied) {
    return {aoc::protocol::emit::AbilityComponentCodec::kAbilityTypeId, tick.left_by,
            applied.hit_id, applied.damage_id};
}

std::optional<GameServer::ZoneFirstHit> GameServer::zone_first_hit(const aoc::world::ZoneTick& tick,
                                                                   const aoc::abilities::LingeringHit& applied) {
    if (!tick.initial || !tick.record || !tick.record->first_hit) return std::nullopt;
    const auto& first = *tick.record->first_hit;
    if (first.row != applied.hit) return std::nullopt;
    const auto* row = effect_records().hit(first.row);
    const auto* shown = effect_records().hit(first.hit);
    const auto* number = effect_records().magnitude(first.magnitude);
    if (!row || !shown || !number) return std::nullopt;
    for (const auto& name : row->stat_mods)
        if (const auto* magnitude = effect_records().magnitude(name); magnitude && magnitude->stat == first.stat)
            return ZoneFirstHit{damage_catalog().base_for(name),
                                {aoc::protocol::emit::AbilityComponentCodec::kAbilityTypeId, tick.left_by,
                                 shown->id, number->id},
                                first.stat};
    return std::nullopt;
}

aoc::abilities::RedirectedBlow GameServer::process_damage_redirects(const std::string& target_key,
                                                                    const aoc::world::CharacterSnapshot& struck,
                                                                    double amount,
                                                                    const aoc::world::ReactionEvent& blow,
                                                                    uint64_t striker,
                                                                    bool is_redirect,
                                                                    const aoc::net::HitPricingSource* native_source) {
    aoc::abilities::RedirectedBlow result{amount, struck.health.current};
    const auto append_receipt = [&](aoc::combat::NativeHitTarget row) {
        if (!result.receipt) {
            result.receipt = std::make_shared<aoc::combat::NativeHitEvent>();
            result.receipt->instigator_actor = striker;
            result.receipt->source_actor = native_source ? native_source->source_actor : 0;
        }
        result.receipt->targets.push_back(std::move(row));
        ++result.redirect_entries;
    };
    if (is_redirect || !(amount > 0) || !std::isfinite(amount) || struck.dead) {
        return result;
    }
    // Only the legacy result projection uses whole points. Native selection
    // keeps ratios and actual float stat mods through the recipient price.
    const auto whole = static_cast<int32_t>(std::min<double>(std::numeric_limits<int32_t>::max(), std::round(amount)));

    // Both of the struck player's effect lists, as everything else reads
    // them (`standing_effects`): an ally buff is on either.
    std::vector<aoc::abilities::StandingRedirectEffect> standing;
    for (const auto& eff : aoc::world::standing_effects(struck))
        standing.push_back({eff.record, eff.name, eff.instigator});

    // Summoner's Bond on a Summoner with a live pet out: a share of the blow
    // goes to the pet (`Summoner_Bond_Caster`, abilities/summoner_bond.h). A
    // blow on the pet comes in with `Summoner_Bond_Pet` among its standing
    // effects instead (`pet_redirect_effects`) and needs nothing here.
    if (!target_key.empty()) {
        const auto* owner_client = clients_.find(target_key);
        const auto* bond = effect_records().find(aoc::abilities::kSummonerBond);
        if (owner_client && owner_client->active_pet && owner_client->active_pet->pools.health > 0 && bond
            && std::any_of(standing.begin(), standing.end(), [&](const auto& effect) {
                   return effect.effect_record == bond->id || effect.effect_name == aoc::abilities::kSummonerBond;
               }))
            standing.push_back(aoc::abilities::bond_caster_share(target_key));
    }

    if (standing.empty()) {
        return result;
    }

    std::optional<std::array<double, 3>> target_pos;
    if (auto* client = clients_.find(target_key)) {
        target_pos = client->position_current;
    }

    const auto resolve_redirect_recipient = [&](const std::string& key) -> std::optional<aoc::abilities::RedirectCombatantState> {
        // A Summoner's pet answers under its hate-map key (`bond_caster_share`), from its owner's connection.
        if (const auto pet_owner = aoc::world::pet_hate_owner(key)) {
            const auto* owner_client = clients_.find(*pet_owner);
            if (!owner_client || !owner_client->active_pet) return std::nullopt;
            const auto& pet = *owner_client->active_pet;
            aoc::abilities::RedirectCombatantState st;
            st.key = key;
            st.char_id = aoc::world::npc_owner_key(pet.actor.ObjectId);
            st.name = pet.name;
            st.dead = !(pet.pools.health > 0);
            st.invulnerable = false;
            return st;
        }
        auto snap = character_states_.snapshot(key);
        if (!snap) snap = character_states_.find(key);
        if (!snap) return std::nullopt;
        // Do not redirect player damage onto or away from an active duelist (neither back onto a duel
        // opponent nor onto a third-party protector; a Summoner's own pet Bond already returned above).
        if (duels_.active(struck.identity.id) || duels_.active(snap->identity.id)) return std::nullopt;

        aoc::abilities::RedirectCombatantState st;
        st.key = key;
        st.char_id = snap->identity.id;
        st.name = snap->identity.name;
        st.dead = snap->dead;
        if (auto* c = clients_.find(key)) {
            st.position = c->position_current;
            st.invulnerable = c->invulnerable;
        }

        // Tank_Passive_Protect_Extended on either of the Tank's own lists.
        const auto& held = aoc::world::standing_effects(*snap);
        const auto* protect_extended = effect_records().find("Tank_Passive_Protect_Extended");
        const uint64_t protect_extended_id = protect_extended ? protect_extended->id : 0;
        st.has_protect_extended = std::any_of(held.begin(), held.end(), [protect_extended_id](const auto& e) {
            return (protect_extended_id && e.record == protect_extended_id) || e.name == "Tank_Passive_Protect_Extended";
        });
        return st;
    };

    const auto& catalog = redirects();
    const bool native_redirect = std::any_of(standing.begin(), standing.end(), [&](const auto& effect) {
        const auto* record = catalog.find_for_effect(effect.effect_record);
        if (!record && !effect.effect_name.empty()) record = catalog.find_for_effect_name(effect.effect_name);
        return record && (record->name == "Tank_Protect" || record->name == "Tank_Aegis");
    });
    const auto calc = aoc::abilities::calculate_damage_redirects(
        native_redirect ? std::max(1, whole) : whole, is_redirect, target_pos, standing, catalog, resolve_redirect_recipient,
        native_redirect ? aoc::abilities::RedirectCalculationMode::Native
                    : aoc::abilities::RedirectCalculationMode::Legacy,
        struck.identity.id);
    result.retained_ratio = calc.retained_ratio;
    result.amount = native_redirect ? static_cast<double>(static_cast<float>(amount) * calc.retained_ratio)
        : aoc::abilities::redirected_rest(amount, calc.remaining_damage);

    for (const auto& transfer : calc.transfers) {
        // The pet share uses its own pools without player-target pricing or a character snapshot.
        if (const auto pet_owner = aoc::world::pet_hate_owner(transfer.recipient_key)) {
            // Native selection keeps the original's float remainder (`retained_ratio`): the pet takes the rest of it.
            if (auto receipt = land_redirect_on_pet(*pet_owner, transfer,
                    native_redirect ? amount - result.amount : transfer.amount, struck.identity.name, striker, blow))
                append_receipt(std::move(*receipt));
            continue;
        }
        auto recipient_snapshot = character_states_.snapshot(transfer.recipient_key);
        if (!recipient_snapshot) recipient_snapshot = character_states_.find(transfer.recipient_key);
        if (!recipient_snapshot || recipient_snapshot->dead) {
            if (native_redirect) { result.amount = amount; result.retained_ratio = 1.0f; }
            continue;
        }
        // `!god on`: the share is dropped before it lands, as a creature's blow on them is (`land_npc_attack`).
        if (!transfer.lands) {
            spdlog::info("[Combat] {} redirects {} damage from {} to recipient {}: dropped under !god",
                         transfer.redirect_name, transfer.amount, struck.identity.name, recipient_snapshot->identity.name);
            continue;
        }

        auto* recipient_client = clients_.find(transfer.recipient_key);
        std::optional<aoc::net::HitPrice> native_price;
        if (native_redirect && native_source) {
            ensure_stat_design();
            if (!stat_design_) { result.amount = amount; result.retained_ratio = 1.0f; continue; }
            aoc::net::HitPricingTarget target;
            target.actor = character_actor(transfer.recipient_key);
            target.state = &*recipient_snapshot;
            static const aoc::abilities::HeldDrains kNoDrains;
            target.drains = recipient_client ? &recipient_client->drains : &kNoDrains;
            target.guard_use = effects().use_of(*recipient_snapshot, 1.0f, true);
            target.guard_use.owner_key = transfer.recipient_key;
            if (recipient_client) {
                target.at = recipient_client->position_current;
                target.facing_deg = recipient_client->facing_deg;
            }
            native_price = aoc::net::price_redirect_hit(effects(), effect_records(), *stat_design_,
                reactions(), *native_source, target, static_cast<float>(transfer.ratio),
                aoc::world::EffectClock::now());
            if (!native_price) {
                spdlog::warn("[Combat] Native redirect {} onto {} has unread pricing metadata",
                    transfer.redirect_name, recipient_snapshot->identity.name);
                // No native target was constructed. Do not discard the
                // original stat-mod fraction or charge its Guard share.
                result.amount = amount;
                result.retained_ratio = 1.0f;
                continue;
            }
        }
        const double share_amount = native_price ? native_price->health_amount() : transfer.amount;
        // Native protocol-ref appends each admitted Redirect
        // entry to this same hit before OwnerHits. Absorption or a lethal
        // share does not remove that entry; repeated protector actors count.
        const auto recipient_shield_before = character_states_.temporary_health(recipient_snapshot->identity.id);
        std::vector<std::pair<uint64_t, float>> share_effective;
        character_states_.record_health_hit(recipient_snapshot->identity.id, -static_cast<float>(share_amount));
        character_states_.damage(recipient_snapshot->identity.id, static_cast<float>(share_amount), health_floor(transfer.recipient_key));
        if (native_price) {
            for (const auto& [stat, value] : native_price->event.stat_mods) {
                if (stat == aoc::world::kHealthStat) continue;
                if (stat == aoc::world::kStaminaStat && value < 0 && native_price->guarded && recipient_client) {
                    const auto paid = pay_guard_stamina(*recipient_client, transfer.recipient_key, *recipient_snapshot, -value);
                    share_effective.emplace_back(stat, -paid);
                } else if (const auto* definition = stat_design_->definition(stat)) {
                    const auto [low, high] = effects().stat_bounds(definition->name,
                        character_actor(transfer.recipient_key), aoc::world::EffectClock::now(), &native_source->use);
                    const auto moved = effect_world_.move_stat(character_actor(transfer.recipient_key), definition->name, value, low, high);
                    share_effective.emplace_back(stat, moved);
                }
            }
        }
        auto recipient_after = character_states_.snapshot(transfer.recipient_key);
        if (!recipient_after) recipient_after = character_states_.find(transfer.recipient_key);
        const auto recipient_shield_after = character_states_.temporary_health(recipient_snapshot->identity.id);
        const auto recipient_absorbed = std::max(0.0f, recipient_shield_before - recipient_shield_after);
        const auto recipient_taken = recipient_after ? recipient_snapshot->health.current - recipient_after->health.current : 0.0f;

        spdlog::info("[Combat] {} redirects {} damage from {} to recipient {} ({:.0f} absorbed, {:.0f} off health, {:.0f} left)",
                     transfer.redirect_name, share_amount, struck.identity.name, recipient_snapshot->identity.name,
                     recipient_absorbed, recipient_taken, recipient_after ? recipient_after->health.current : 0.0f);

        note_blow(recipient_snapshot->identity.name, recipient_absorbed, recipient_taken, struck.identity.name, transfer.redirect_name);

        // The share is a hit of its own on the recipient (retail's hit carries `RedirectOwner` and EHitFlag Redirect,
        // docs/abilities.md, "1260 is Flags"), so the recipient's own reactions see it: Health less the share, Redirect,
        // and Lethal by what would have killed, held up by an unkillable effect or not (`land_npc_attack`) --
        // without it a Tank under Defiant Light was held at one point with no save (bug #15). A corpse takes no
        // effect.
        const bool would_kill = aoc::abilities::blow_would_kill(static_cast<float>(share_amount), recipient_absorbed,
                                                                recipient_snapshot->health.current);
        auto share = native_price ? native_price->event : blow;
        if (!native_price) share.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(share_amount)}};
        share.effective_stat_mods = share_effective;
        share.effective_stat_mods.insert(share.effective_stat_mods.begin(), {aoc::world::kHealthStat, -recipient_taken});
        share.hit_flags = static_cast<uint8_t>((native_price ? share.hit_flags.value_or(0) : 0)
            | aoc::abilities::redirect_share_flags(would_kill));
        append_receipt({character_actor(transfer.recipient_key), true, *share.hit_flags, share.stat_mods,
            share.effective_stat_mods, effect_world_.view(character_actor(transfer.recipient_key))});
        if (would_kill && recipient_after && !recipient_after->dead)
            spdlog::info("[Combat] {} is held at {:.0f} by an unkillable effect: {}'s share would have killed",
                         recipient_snapshot->identity.name, recipient_after->health.current, transfer.redirect_name);
        if (recipient_after && !recipient_after->dead) {
            if (native_price && native_source->event.native_header) {
                share.native_header = native_source->event.native_header;
                share = measured_incoming_hit(std::move(share), native_source->instigator_actor,
                    native_source->source_actor, character_actor(transfer.recipient_key),
                    effect_world_.view(character_actor(transfer.recipient_key)));
            }
            auto* recipient = clients_.find(transfer.recipient_key);
            const auto branch = recipient
                ? reflect_hit_branch(*recipient, recipient->addr, transfer.recipient_key, share, striker) : 0;
            effects().owner_is_hit(transfer.recipient_key, character_actor(transfer.recipient_key), share, striker);
            if (branch) end_held_effect_windows(*recipient, transfer.recipient_key, branch);
        }

        if (recipient_client) {
            // The share is a PvP blow on the recipient too (retail's victim side, protocol-ref).
            mark_pvp_combat(*recipient_client, transfer.recipient_key, striker, transfer.amount);
            replicate_character_state(*recipient_client, recipient_client->addr, transfer.recipient_key);
            replicate_shields(*recipient_client, recipient_client->addr, transfer.recipient_key);
            interrupt_gathering_on_blow(*recipient_client, recipient_client->addr, transfer.recipient_key, "was hit by redirect");
            if (recipient_after && recipient_after->dead) {
                spdlog::info("[Combat] Redirect recipient {} fell taking redirected damage from {}",
                             recipient_snapshot->identity.name, transfer.redirect_name);
                if (telemetry_.on(aoc::telemetry::Family::Combat)) telemetry_death_by(transfer.recipient_key, striker);
                effects().owner_dies(transfer.recipient_key, character_actor(transfer.recipient_key), striker);
                // A player who brought the recipient down took Corruption if the recipient was a NonCombatant: before the
                // death is settled, which takes the tier off (docs/pvp-corruption.md).
                note_player_kill(striker, transfer.recipient_key);
                settle_player_death(*recipient_client, recipient_client->addr, transfer.recipient_key);
            }
        }

    }

    // A recipient standing in their own Aegis has just taken their own share as a
    // hit of its own (`land_npc_attack`): what the rest of the blow takes
    // off, and whether it would kill, are read from the health that left.
    if (!calc.transfers.empty()) {
        if (const auto after = character_states_.snapshot(target_key)) result.health = after->health.current;
    }
    return result;
}

void GameServer::strike_player_in_zone(const aoc::world::ZoneTick& tick, const HitRecords& records,
                           const ZonePlayer& player, double coefficient,
                           const std::optional<aoc::world::CharacterSnapshot>& owner,
                           const aoc::world::NpcCombatant* creature, std::optional<size_t> targets,
                           bool native_damage) {
    const auto owner_key = caster_of(tick.owner);
    if (pet_owner_of(player.actor) || mount_owner_of(player.actor)) {
        if (!owner || !owner_key || !std::isfinite(coefficient) || !(coefficient > 0)) return;
        const auto* hit = effect_records().hit_by_id(records.hit);
        if (!hit) return;
        EffectDamage damage{hit->name, records.hit, records.damage, coefficient};
        damage.native_damage = native_damage;
        damage.heal_flags = records.heal_flags;
        damage.requested_health = records.requested_health;
        damage.pvp_force = tick.pvp_force;
        if (pet_owner_of(player.actor)) land_effect_on_pet(*owner_key, player.actor, damage, records, tick.left_by);
        else land_effect_on_mount(*owner_key, player.actor, damage, records, tick.left_by);
        return;
    }
    auto* const client = clients_.find(player.key);
    const auto before = character_states_.snapshot(player.key);
    if (!client || !(owner || creature) || !before || before->dead || client->player_death.shown_dead()
        || client->invulnerable || !(coefficient > 0)) return;   // `!god on`
    auto confirmed = records;
    aoc::world::ReactionEvent event;
    event.hit_record = records.hit;
    event.source_record = records.source;
    event.source_type = records.source_type;
    event.pvp_force = tick.pvp_force;
    event.landing_ability = tick.left_by;
    event.hit_flags = records.heal_flags;
    if (targets) event.num_targets = static_cast<int>(*targets);
    const auto* record = effect_records().hit_by_id(records.hit);
    const auto* magnitude = effect_records().magnitude(effect_records().magnitude_name(records.damage));
    const bool tagged = owner && record && aoc::abilities::npc_hit_school(record->tags,
        aoc::abilities::DamageMath::sheet_stat(*owner, aoc::world::kPhysicalPowerStat),
        aoc::abilities::DamageMath::sheet_stat(*owner, aoc::world::kMagicalPowerStat)).tagged;
    const bool item_aware = record && record->critical && record->critical->uses_item_tags;
    const bool paid_first = tick.initial && tick.record && tick.record->first_hit && record && magnitude
        && tick.record->first_hit->hit == record->name && tick.record->first_hit->magnitude == magnitude->name;
    const bool native_field = owner && record && magnitude && magnitude->stat == "Health"
        && magnitude->damages() && (tagged || item_aware) && !paid_first;
    if (record) { event.tags = record->tags; event.hit_name = record->name; }
    // The Source of a zone's hit is the zone actor, a player's or a creature's alike: the zone's own position
    // and radius 0 (docs/guard-arc-native.md, "The other actor is the Source"). `zone_players` only lists a
    // player whose position is known, so the position is always at hand here. Facing is the actor yaw standing
    // in for native's mesh rotation.
    const bool in_arc = aoc::abilities::guard_in_arc(client->facing_deg,
        {player.x, player.y, player.z}, {tick.x, tick.y, tick.z}, 0.0);
    const bool guarding = record
        && in_arc
        && (record->targets & aoc::world::affected_target::kEnemy)
        && aoc::abilities::guard_blocks(client->drains);
    bool magical_defense = false;
    if (guarding) {
        if (!record) return;
        const auto school = aoc::abilities::npc_hit_school(record->tags,
            owner ? aoc::abilities::DamageMath::sheet_stat(*owner, aoc::world::kPhysicalPowerStat) : 0,
            owner ? aoc::abilities::DamageMath::sheet_stat(*owner, aoc::world::kMagicalPowerStat) : 0);
        magical_defense = school.defence == aoc::abilities::NpcSchool::Magical;
        event.hit_flags = aoc::combat::player_hit_block_flags(event.hit_flags.value_or(0), true, false);
    }
    double dealt = 0;
    if (creature) {
        const auto blow = npc_blow(*creature, coefficient, records.hit, *before, false, false, false, player.actor);
        dealt = blow.amount;
        magical_defense = blow.magical;
        if (!(dealt > 0)) return;
    } else if (native_damage) {
        dealt = coefficient;
    } else if (native_field) {
        if (!owner_key) return;
        auto use = effects().use_of(*owner, 1.0f, false);
        use.owner_key = owner_key;
        use.pvp_force = tick.pvp_force;
        use.consumed_ability = tick.left_by;
        aoc::abilities::LingeringHit applied;
        applied.hit = record->name;
        applied.hit_id = record->id;
        applied.damage = effect_records().magnitude_name(records.damage);
        applied.damage_id = records.damage;
        const auto now = aoc::world::EffectClock::now();
        const auto priced = native_field_damage(tick, applied, player.actor, *owner, use, now, 1, targets);
        if (!priced) return;
        if (priced->heal_flags & aoc::protocol::emit::kHitMiss) {
            confirm_field_miss(tick, applied, player.actor);
            effects().owner_evaded(player.actor);
            return;
        }
        dealt = priced->coefficient;
        event.hit_flags = priced->heal_flags;
        confirmed.heal_flags = event.hit_flags.value_or(0);
        confirmed.requested_health = -static_cast<float>(dealt);
    } else {
        // A player-owned zone follows the hit's tags, not whichever power
        // the owner has more of. Untagged stays the greater, as before.
        const auto school = hit_schools(records.hit, *owner);
        const auto modified = owner_key
            ? instigator_hit_mod_legacy_amount(*owner, *owner_key, player.actor, records.damage, coefficient)
            : std::optional<double>(coefficient);
        if (!modified) return;
        const auto raw = scaled_damage(*owner, *modified, nullptr, school);
        if (raw <= 0) return;
        dealt = aoc::abilities::DamageMath::player_blow_on_player(stat_design_.get(), *owner, *before, raw, school);
        // A field's hit rolls the owner's crit as a direct hit does (`crit_blow`).
        uint8_t crit_flags = 0;
        const auto* owner_client = owner_key ? clients_.find(*owner_key) : nullptr;
        dealt = crit_blow(*owner, *before, records.hit, player.actor, dealt, crit_flags,
            owner_client ? owner_client->position_current : std::nullopt,
            std::array<double, 3>{player.x, player.y, player.z});
        if (crit_flags) {
            event.hit_flags = static_cast<uint8_t>(event.hit_flags.value_or(0) | crit_flags);
            confirmed.heal_flags |= crit_flags;
        }
        // Priced here, not by the native formula: Corruption dampens it, before the guard takes its share of it.
        if (const auto* striker = owner_key ? clients_.find(*owner_key) : nullptr)
            dealt *= corruption_dampening_of(striker->char_id, client->char_id);
        if (const auto* hit_rec = effect_records().hit_by_id(records.hit)) {
            auto target_use = effects().use_of(*owner, 1.0f, false);
            target_use.caster_effects = nullptr;
            dealt *= effects().hit_mod_damage_mult(*hit_rec, player.actor, target_use,
                aoc::world::EffectClock::now(), tick.left_by);
        }
    }
    double deferred_guard_stamina = 0;
    if (guarding) {
        const auto resolved = guarded_player_blow(*client, *before, dealt, magical_defense,
            records.hit, true);
        if (!resolved) return;
        const auto& guarded = *resolved;
        dealt = guarded.amount;
        deferred_guard_stamina = guarded.stamina_cost;
    }
    const double amount = native_field || native_damage || guarding ? dealt
        : std::max(1, static_cast<int32_t>(std::lround(dealt)));
    // The blow as the struck player's reactions read it, but for its stat
    // mod and flags: a redirect recipient reacts to its own share with it
    // (`process_damage_redirects`), the player to the rest (`land_on_player`).
    // Where the player stands, z included: `zone_players` reads all three off the one position.
    const std::array<double, 3> at{player.x, player.y, player.z};
    // The zone's owner the striker -- the player themself, where their own
    // zone reached them.
    land_on_player(*client, player.key, player.actor, *before, amount, confirmed, std::move(event),
                   creature ? creature->actor_guid : (owner_key ? character_actor(*owner_key) : 0),
                   creature ? event_name_of(creature->id) : owner->identity.name, tick.name, at,
                   owner_key ? &*owner_key : nullptr,
                   nullptr, deferred_guard_stamina);
}

bool GameServer::land_hit_on_player(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                    const std::optional<aoc::world::CharacterSnapshot>& state,
                                    const ClientState::PendingHit& hit) {
    const auto character = character_effects_.character_of(hit.target);
    if (!character) return false;
    ClientState* victim = nullptr;
    std::string victim_key;
    // The queued actor is the effect actor, which is not always the
    // `character_actor` `zone_players` reports. Resolve the client the same
    // way a drained hit does (`caster_of`), then fall back to a standing match.
    if (const auto key = caster_of(*character)) {
        victim = clients_.find(*key);
        if (victim) victim_key = *key;
    }
    if (!victim) {
        for (const auto& player : zone_players()) {
            if (player.actor != hit.target && player.character != *character && player.key != *character) continue;
            victim = clients_.find(player.key);
            victim_key = player.key;
            break;
        }
    }
    // An effect actor that belongs to a player who is not standing in the
    // zone this tick is still not a creature: do not warn about a missing NPC.
    if (!victim) return true;
    if (victim_key == client_key) return false;
    const auto before = character_states_.snapshot(victim_key);
    if (!before || before->dead) {
        spdlog::info("[Combat] {} of {} dropped: {} is already down", hit.shot + 1, hit.shots,
                     before ? before->identity.name : victim_key);
        return true;
    }
    // `!god on`: another player's blow is dropped before it lands, as a creature's is (`land_npc_attack`). Without
    // this, only the Cleric, Tank and Rogue roads below read the flag and every other class's hit took the player's
    // health (#928).
    if (victim->invulnerable) {
        spdlog::info("[Combat] {} of {} on {} dropped under !god", hit.shot + 1, hit.shots, before->identity.name);
        return true;
    }
    const auto* definition = ability_catalog().find(hit.ability_id);
    const auto name = definition ? definition->name : std::string("an unnamed record");
    const bool item_hit = state && aoc::combat::reviewed_item_hit(definition);
    const bool requires_native_rolls = definition && (definition->class_name == "Tank" || item_hit);
    {
        aoc::world::HitCandidate candidate;
        candidate.player = true;
        candidate.alive = !before->dead;
        candidate.party = shares_party(cs, client_key,
            ZonePlayer{victim_key, before->identity.id, hit.target, 0, 0, 0});
        candidate.permissions = pair_permissions(cs.char_id, hit.target, false, hit.pvp_force, hit.targeted).value_or(0);
        const bool visible = hit.depth != 0 || ability_hit_visible(cs, client_key,
            hit.ability_id, hit_targeting_of(hit), hit.target, character_actor(client_key));
        if (!aoc::combat::hostile_hit_target(definition,
                effect_records().hit_by_id(hit_record_of(hit)), candidate, visible)) return true;
    }
    const bool duel_pair = duels_.fighting(cs.char_id, victim->char_id);

    if (state && locked_out(*state, hit)) {
        spdlog::info("[Combat] {} of {} from {} does not land on {}: its own lockout stands",
                     hit.shot + 1, hit.shots, name, before->identity.name);
        return true;
    }
    if (definition && definition->name == "Ranger_ThunderingShot" && hit.projectile && !hit.extra_hit
        && !extra_passes(hit, hit_record_of(hit), state, false, before->identity.name, hit.target)) {
        if (victim->position_current
            && (pair_permissions(cs.char_id, hit.target, false, hit.pvp_force, hit.targeted).value_or(0)
                & aoc::world::combat_action::kHarm)) {
            const auto& at = *victim->position_current;
            land_carried_hits(cs, addr, client_key, state, hit,
                player_body(hit.target, victim_key, at[0], at[1], at[2]));
        }
        return true;
    }
    const bool point_gated = !hit.extra_hit && hit.depth == 0 && !hit.projectile
        && aoc::abilities::point_key_recurses_into_own_damage(
            hit.ability_id, hit.hit_key, ability_hits(), effect_records(), damage_catalog(),
            timing_catalog().timing_of(ability_catalog(), hit.ability_id));
    // Match the creature route's whole-hit Ground Pound admission. Its
    // authored Trip/Launch effect requirements still run after admission.
    const bool requirement_gated = point_gated || (!hit.extra_hit && hit.depth == 0 && !hit.projectile
        && definition && definition->name == "Tank_GroundPound");
    if (hit.extra_hit && !hit.weapon_admitted
        && !extra_passes(hit, hit.extra_hit, state, false, before->identity.name)) return true;
    if (requirement_gated && !hit.weapon_admitted
        && !extra_passes(hit, hit_record_of(hit), state, false, before->identity.name)) return true;

    if (!hit_admitted(cs, client_key, state, hit)) return true;

    const auto records = ability_records(hit);
    const auto at = victim->position_current
        ? std::array<double, 3>{(*victim->position_current)[0], (*victim->position_current)[1],
                                (*victim->position_current)[2]}
        : std::array<double, 3>{0.0, 0.0, 0.0};
    const auto* actual_hit = effect_records().hit_by_id(hit_record_of(hit));
    const auto* magnitude = effect_records().magnitude(effect_records().magnitude_name(records.damage));
    const bool item_aware = actual_hit && actual_hit->critical && actual_hit->critical->uses_item_tags;
    const bool tagged = state && actual_hit && aoc::abilities::npc_hit_school(actual_hit->tags,
        aoc::abilities::DamageMath::sheet_stat(*state, aoc::world::kPhysicalPowerStat),
        aoc::abilities::DamageMath::sheet_stat(*state, aoc::world::kMagicalPowerStat)).tagged;
    const bool native_damage = state && actual_hit && magnitude && magnitude->damages()
        && (tagged || item_aware);
    // Count every uncapped direct contact once, including misses; capped contacts were admitted above.
    const bool tally_direct_contact = hit.depth == 0 && !hit.weapon_admitted
        && !(actual_hit && actual_hit->caps.any());
    const auto count_direct_contact = [&] {
        if (!tally_direct_contact) return;
        auto& tally = cs.hit_tallies[{hit.ability_id, hit.instance}][hit_record_of(hit)];
        ++tally.per_actor[hit.target];
        ++tally.total;
    };
    const bool known_rolls = state && actual_hit && actual_hit->miss && actual_hit->block;
    if (requires_native_rolls && !known_rolls) return true;
    bool reviewed_defense = known_rolls;
    if (known_rolls) {
        auto use = effects().use_of(*state, hit.charge, false);
        bind_hit_history(cs, hit, use);
        use.reviewed_item_hit = item_hit;
        use.owner_key = client_key;
        use.caster_at = cs.position_current;
        use.target_at = victim->position_current;
        use.target_facing_deg = victim->facing_deg;
        const auto event = hit_event_of(hit, 0);
        const auto miss = effects().hit_roll(*actual_hit, hit.target, use, event, false,
            aoc::world::EffectClock::now());
        if (!miss) {
            if (requires_native_rolls) return true;
            reviewed_defense = false;
        } else if (*miss) {
            auto confirmed = records;
            confirmed.actor_instigator = character_actor(client_key);
            send_hit_confirmation(*victim, victim->addr, victim_key, confirmed,
                player_guid(allocate_player_block(victim_key).pawn), at, 0, 0, before->identity.name,
                0, nullptr, aoc::protocol::emit::kHitMiss);
            auto missed_event = event;
            missed_event.hit_flags = aoc::protocol::emit::kHitMiss;
            missed_event.stat_mods.clear();
            missed_event.effective_stat_mods.clear();
            applying_hit_groups_.add(client_key, hit.ability_id, hit.instance, hit.shot,
                hit.projectile, missed_event, hit.target);
            effects().owner_hits(client_key, character_actor(client_key), missed_event, {hit.target}, true);
            effects().applying_hit_reactions(client_key, character_actor(client_key), missed_event, {hit.target},
                aoc::net::EffectEngine::HitReactionPhase::Settled);
            // A dodge's Evasion ends on the miss it bought (General_Stamina_Dodge_Evasion_Fragility); `!god on`
            // drops the swing before it lands (the early return at the top of this function).
            effects().owner_evaded(hit.target);
            count_direct_contact();
            if (victim->position_current) {
                const auto& p = *victim->position_current;
                recurse_landing(cs, addr, client_key, state, hit,
                    player_body(hit.target, victim_key, p[0], p[1], p[2]));
            }
            return true;
        }
    } else if (!known_rolls) {
        // Unknown foreign roll metadata retains its existing route. Native
        // item-tag reads themselves are checked by hit_roll above.
        reviewed_defense = false;
    }
    std::optional<aoc::net::PreparedHitPayload> nc_immune_payload;
    if (!hit.moves_nothing && (hit.damage != 0 || (native_damage && state))) {
        double dealt = 0.0;
        if (!native_damage) {
            // Priced on the stand-in, which keeps nothing off; the struck player's own mitigation is taken here.
            // The caster's hit mods' Penetration rows ride along, as `ability_damage` reads them for a creature.
            auto blow_schools = state ? hit_schools(hit_record_of(hit), *state) : aoc::abilities::DamageMath::Schools{};
            if (const auto* record = state ? effect_records().hit_by_id(hit_record_of(hit)) : nullptr)
                blow_schools.penetration = effects().hit_mod_penetration(*record, hit.target,
                    effects().use_of(*state, 1.0f, false), std::chrono::steady_clock::now(), hit.ability_id);
            dealt = state ? aoc::abilities::DamageMath::player_blow_on_player(
                                stat_design_.get(), *state, *before, hit.damage, blow_schools)
                          : hit.damage;
        }
        auto event = hit_event_of(hit, -static_cast<float>(dealt));
        // Every class's blow on a player rolls its crit, as on a creature (`land_hit`): the natives read whoever is
        // struck. Only the Cleric's and the Tank's used to, through the native DamageMod below.
        if (!native_damage && state) {
            uint8_t flags = event.hit_flags.value_or(0);
            dealt = crit_blow(*state, *before, hit_record_of(hit), hit.target, dealt, flags, cs.position_current,
                              victim->position_current, hit.ability_id);
            event.hit_flags = flags;
            if (const auto* hit_rec = effect_records().hit_by_id(hit_record_of(hit))) {
                auto target_use = effects().use_of(*state, 1.0f, false);
                target_use.caster_effects = nullptr;
                dealt *= effects().hit_mod_damage_mult(*hit_rec, hit.target, target_use,
                    aoc::world::EffectClock::now(), hit.ability_id);
            }
        }
        // Whether `dealt` is the native DamageMod's, which carries Corruption's dampening: per blow, not per class (a
        // Cleric's WeaponCombo, a Tank's General ability or a record the formula has no magnitude for is priced above).
        bool formula_priced = false;
        const bool target_defense = state && actual_hit
            && (reviewed_defense || aoc::abilities::guard_blocks(victim->drains));
        bool magical_defense = false;
        // A direct ability's Source is the character: its position and capsule radius. A projectile is its own
        // Source in native (radius 0, its location); `PendingHit` carries no projectile position, so the
        // caster's stands in (docs/guard-arc-native.md, "Not proven"). Facing is the actor yaw standing in for
        // native's mesh rotation.
        bool in_arc = true;
        if (victim->position_current && cs.position_current)
            in_arc = aoc::abilities::guard_in_arc(victim->facing_deg,
                *victim->position_current, *cs.position_current, aoc::world::kPlayerCapsuleRadiusCm);
        const bool guarding = target_defense && actual_hit
            && in_arc
            && (actual_hit->targets & aoc::world::affected_target::kEnemy)
            && aoc::abilities::guard_blocks(victim->drains);
        if (target_defense) {
            if (!actual_hit) return true;
            const auto school = aoc::abilities::npc_hit_school(actual_hit->tags,
                state ? aoc::abilities::DamageMath::sheet_stat(*state, aoc::world::kPhysicalPowerStat) : 0,
                state ? aoc::abilities::DamageMath::sheet_stat(*state, aoc::world::kMagicalPowerStat) : 0);
            if (native_damage && !item_aware && !school.tagged) return true;
            magical_defense = school.defence == aoc::abilities::NpcSchool::Magical;
        }
        if (native_damage && state) {
            auto use = effects().use_of(*state, hit.charge, false);
            bind_hit_history(cs, hit, use);
            use.reviewed_item_hit = item_hit;
            if (item_hit && hit.source_actor) use.target_is_source = hit.source_actor == hit.target;
            use.pvp_force = hit.pvp_force;
            use.owner_key = client_key;
            use.caster_at = cs.position_current;
            use.target_at = victim->position_current;
            use.target_facing_deg = victim->facing_deg;
            if (const auto* record = effect_records().hit_by_id(hit_record_of(hit))) {
                if (target_defense) {
                    const auto block = guarding && !requires_native_rolls ? std::optional<bool>(false)
                        : effects().hit_roll(*record, hit.target, use, event, true,
                            aoc::world::EffectClock::now());
                    if (!block) {
                        if (requires_native_rolls) return true;
                    } else event.hit_flags = aoc::combat::player_hit_block_flags(event.hit_flags.value_or(0),
                        guarding, *block);
                }
                const auto critical = effects().native_damage_critical(*record, hit.target,
                    use, std::chrono::steady_clock::now(), {}, event.source_record, event.source_type);
                event.hit_flags = static_cast<uint8_t>(event.hit_flags.value_or(0) | critical.flags);
                const auto* magnitude = effect_records().magnitude(effect_records().magnitude_name(records.damage));
                const auto amount = magnitude ? effects().native_damage_amount(*magnitude, hit.target, use,
                    std::chrono::steady_clock::now(), event) : std::nullopt;
                if (!amount) return true;
                dealt = *amount;
                formula_priced = true;
            }
        } else if (target_defense) {
            auto use = effects().use_of(*state, hit.charge, false);
            bind_hit_history(cs, hit, use);
            use.owner_key = client_key;
            auto block = guarding ? std::optional<bool>(false)
                : effects().hit_roll(*actual_hit, hit.target, use, event, true,
                    aoc::world::EffectClock::now());
            bool block_magical = magical_defense;
            if (block && *block && actual_hit->critical && actual_hit->critical->uses_item_tags) {
                const auto school = aoc::combat::item_damage_school(actual_hit->tags, use.caster_item_tags,
                    aoc::abilities::DamageMath::sheet_stat(*state, aoc::world::kPhysicalPowerStat),
                    aoc::abilities::DamageMath::sheet_stat(*state, aoc::world::kMagicalPowerStat));
                if (!school) block.reset(); // unread foreign item keeps its prior price/crit route
                else block_magical = school->school.defence == aoc::abilities::NpcSchool::Magical;
            }
            if (block) event.hit_flags = aoc::combat::player_hit_block_flags(event.hit_flags.value_or(0),
                guarding, *block);
            // The legacy caster's existing price has no block term. Native
            // DamageMod above already folded passive block before returning.
            if (!guarding && (event.hit_flags.value_or(0) & aoc::protocol::emit::kHitBlock))
                dealt = aoc::abilities::blocked_amount(dealt,
                    aoc::abilities::block_mitigation_of(before->sheet_stats, block_magical));
        }
        if (!native_damage && state) {
            const auto modified = instigator_hit_mod_legacy_amount(*state, client_key, hit.target, records.damage, dealt);
            if (!modified) return true;
            dealt = *modified;
        }
        // Priced here, not by the formula: Corruption dampens it, and the guard below takes its stamina of what is left.
        if (!formula_priced)
            dealt *= corruption_dampening_of(cs.char_id, victim->char_id);
        double deferred_guard_stamina = 0;
        if (guarding) {
            const auto resolved = guarded_player_blow(*victim, *before, dealt, magical_defense,
                records.hit, true);
            if (!resolved) return true;
            const auto& guarded = *resolved;
            dealt = guarded.amount;
            deferred_guard_stamina = guarded.stamina_cost;
        }
        // Freeze this definite immunity before Health or incoming reactions
        // can change target tier/effects. Unsupported/unknown stays legacy;
        // the exact shape gate makes that preparation fallback zero-RNG.
        nc_immune_payload = prepare_noncombatant_immunity(cs, client_key, hit, event);
        land_on_player(*victim, victim_key, hit.target, *before, dealt, records,
                       std::move(event), character_actor(client_key),
                       state ? state->identity.name : client_key, name, at, &client_key, &hit, deferred_guard_stamina);
    } else if (state) {
        // Bare PvP hits (e.g. Wand Beam keys 12 & 18 finisher/proc triggers with 0 direct Health delta)
        // still notify OwnerHits & applying-hit reactions, matching land_hit on creatures.
        auto bare_event = hit_event_of(hit, 0.0f);
        applying_hit_groups_.add(client_key, hit.ability_id, hit.instance, hit.shot,
            hit.projectile, bare_event, hit.target);
        effects().owner_hits(client_key, character_actor(client_key), bare_event, {hit.target}, true);
        effects().applying_hit_reactions(client_key, character_actor(client_key), bare_event, {hit.target},
            aoc::net::EffectEngine::HitReactionPhase::Settled);
    }
    count_direct_contact();
    const bool killed = character_states_.read(victim_key, [](const aoc::world::Character& c) {
        return c.dead();
    }).value_or(false);
    // As `land_hit`: a blow that kills puts nothing on the corpse. The death
    // reactions already fired inside `land_on_player`.
    const auto landing_now = aoc::world::EffectClock::now();
    // A landed player->player Enemy hit, once. depth != 0 is a reaction
    // re-entry (the dump's unnamed effect-source skip, INFERRED). Zone and
    // effect landings are not this path. Flag off is a no-op; this does not swing.
    // Capture duel_pair before land_on_player, which may have just settled the duel on this blow.
    if (hit.depth == 0 && !duel_pair)
        protect_struck_player_by_player(victim_key, client_key, hit_record_of(hit), landing_now);
    const bool duel_ended = duel_pair && !duels_.fighting(cs.char_id, victim->char_id);
    if (!killed && !duel_ended) {
        if (nc_immune_payload && state) {
            const auto use = effects().use_of(*state, hit.charge, false);
            // Every prepared application is already Immune2. The existing
            // commit keeps it immutable; no reprice or resistance draw.
            effects().commit_hit_payload(client_key, hit.ability_id, *nc_immune_payload,
                landing_now, use, hit_event_of(hit, 0), {});
        } else {
            land_effects(cs, addr, client_key, state, hit.target, hit.ability_id, hit_record_of(hit),
                         hit.charge, 0, hit.extra_hit != 0 || requirement_gated, false, {}, hit.pvp_force, true, &hit, landing_now);
        }
        if (carried(hit) && victim->position_current) {
            const auto& p = *victim->position_current;
            land_carried_hits(cs, addr, client_key, state, hit,
                              player_body(hit.target, victim_key, p[0], p[1], p[2]));
        }
        if (aoc::world::teleports_in_front_of_instigator(hit_record_of(hit)))
            pull_player(cs, client_key, *victim, victim_key);
    }
    if (!duel_ended && state && victim->position_current) {
        const auto& p = *victim->position_current;
        recurse_landing(cs, addr, client_key, state, hit,
            player_body(hit.target, victim_key, p[0], p[1], p[2]), landing_now);
    }
    return true;
}

void GameServer::pull_player(ClientState& caster, const std::string& caster_key,
                             ClientState& victim, const std::string& victim_key) {
    if (!caster.position_current || !victim.position_current) return;
    const auto& at = *caster.position_current;
    double caster_z = at[2];
    if (creature_ai().grounding.enabled)
        if (const auto ground = contender_floor(caster, std::chrono::steady_clock::now());
            ground.grounded && ground.floor_cm)
            caster_z = *ground.floor_cm + aoc::world::kPlayerStandingHeightCm;
    const aoc::world::TeleportAnchor caster_anchor{at[0], at[1], caster_z, caster.facing_deg,
                                          aoc::world::kPlayerCapsuleRadiusCm};
    auto to = aoc::world::in_front_of_instigator(
        caster_anchor, aoc::world::kPlayerCapsuleRadiusCm, aoc::world::kPlayerStandingHeightCm, terrain());
    if (creature_ai().collision.enabled) {
        auto placed = aoc::world::place_spawn(
            world_ground(), to.x_cm, to.y_cm, to.z_cm, aoc::world::kPlayerStandingHeightCm,
            /*agent=*/{}, aoc::world::kInFrontOfInstigatorFloorSearchCm, false);
        // A floor past VerticalTolerance from the caster's: the caster's own spot, else no pull
        // (`teleport_struck`; docs/grapple-pull.md:136-146, #1719).
        const double caster_feet = caster_z - aoc::world::kPlayerStandingHeightCm;
        if (aoc::world::pull_floor_too_far(placed, caster_feet, aoc::world::kPlayerStandingHeightCm)) {
            const auto at_anchor = aoc::world::place_spawn(
                world_ground(), at[0], at[1], caster_z, aoc::world::kPlayerStandingHeightCm,
                /*agent=*/{}, aoc::world::kInFrontOfInstigatorFloorSearchCm, false);
            if (!at_anchor.known || aoc::world::pull_keeps_height(at_anchor) ||
                aoc::world::pull_floor_too_far(at_anchor, caster_feet, aoc::world::kPlayerStandingHeightCm)) {
                spdlog::info("[Combat] {} does not pull {}: the floor in front is {:.0f} cm off the caster's, and none is at its own spot",
                             caster_key, victim_key, placed.z - aoc::world::kPlayerStandingHeightCm - caster_feet);
                return;
            }
            placed = at_anchor;
        }
        if (placed.known && aoc::world::pull_keeps_height(placed))
            spdlog::info("[Combat] {} pulls {}: the only floor is {:.0f} cm down, past the settle's reach; kept at the caster's height",
                         caster_key, victim_key, to.z_cm - placed.z);
        to = aoc::world::pull_destination(to, placed);
    }
    // A mounted rider must be dismounted onto their character pawn before the
    // pull correction arms, otherwise the next mount move overwrites the pull (#1947).
    if (aoc::combat::MountCcPolicy::dismount_before_displacement(
            victim.active_mount.has_value(),
            victim.active_mount && victim.active_mount->ridden)) {
        dismount_mount(victim, victim_key, "pulled by " + caster_key);
    }
    // Combat displacement, not a streaming shrine teleport (#2056): send a single
    // MOVE_Falling correction (matching displace_struck) so a pulled victim is not
    // frozen in MOVE_None / Stage::Hold and can immediately break CC or Blink away.
    const auto destination = aoc::net::CharacterPosition{to.x_cm, to.y_cm, to.z_cm};
    if (!aoc::net::valid_character_position(destination)) return;
    const auto from = victim.position_current ? *victim.position_current : destination;
    victim.teleport = aoc::net::PlayerTeleport::displaced(
        from, destination, victim.facing_deg, aoc::world::EffectClock::now());
    victim.position_current = destination;
    victim.position_logged = destination;
    victim.fall.reset();
    spdlog::info("[Combat] {} pulls {} to ({:.0f}, {:.0f}, {:.0f})", caster_key, victim_key,
                 to.x_cm, to.y_cm, to.z_cm);
}

void GameServer::mark_pvp_combat(ClientState& victim, const std::string& victim_key, uint64_t striker,
                                 double amount) {
    // Retail's hit processing (protocol-ref instigator side, protocol-ref victim side) calls SetInCombat for any hit
    // whose damage is above zero on another character -- one bInCombat with bInPVPCombat beside it, so a duel gives
    // up the out-of-combat regeneration bonus for both players until InCombatTimer (6 s) after the last blow.
    // A creature's blow, a player's own zone reaching them, or a fully negated hit (nothing to deal) mark nothing.
    if (!(amount > 0.0) || striker == 0) return;
    std::string attacker_key;
    auto* attacker = connected_client_of_actor(striker, attacker_key);
    if (!attacker || attacker_key == victim_key) return;
    const auto now = std::chrono::steady_clock::now();
    victim.pvp_combat.stamp(now);
    attacker->pvp_combat.stamp(now);
    if (victim.logout_linger.active() && victim.logout_linger.extend_on_pvp_damage(now, combat_logout_linger_policy())) {
        spdlog::debug("[PvP] {} took PvP damage while combat-logout lingering: {}s remaining",
                      victim.char_id, victim.logout_linger.remaining(now).count());
    }
}

bool GameServer::player_in_combat(const std::string& client_key) const {
    if (npc_aggro_.hated_by_any(client_key)) return true;
    const auto* cs = clients_.find(client_key);
    return cs && cs->pvp_combat.active(std::chrono::steady_clock::now());
}

float GameServer::pay_guard_stamina(ClientState& client, const std::string& key,
    const aoc::world::CharacterSnapshot& before, double requested, float retained_ratio,
    const aoc::net::world_state::WorldState::NativeDeathLease* native_lease) {
    const auto ticket = client.ticket_serial;
    if (native_lease && native_lease->character != before.identity.id)
        throw std::logic_error("native Guard lease belongs to another Character");
    const auto debit = static_cast<float>(requested) * retained_ratio;
    const float paid = debit > 0 ? native_lease
        ? character_states_.take_native(*native_lease, aoc::world::Vital::Stamina, debit)
        : character_states_.take(before.identity.id, aoc::world::Vital::Stamina, debit) : 0.0f;
    const auto live_client = [&]() -> ClientState* {
        if (!native_lease) return &client;
        if (!character_states_.native_death_lease_current(*native_lease)) return nullptr;
        auto* live = clients_.find(key);
        return live && live->ticket_serial == ticket ? live : nullptr;
    };
    if (before.stamina.current - paid < 1.0f) {
        auto* live = live_client();
        if (!live) return paid;
        end_ability(*live, live->addr, key, aoc::abilities::kGeneralGuard);
        live = live_client();
        if (!live) return paid;
        if (const auto ended = live->drains.stop(aoc::abilities::kGeneralGuard)) {
            end_drain(*live, key, *ended, "ran out");
            live = live_client();
            if (!live) return paid;
            send_client_end_ability(*live, live->addr, key, ended->instance);
        }
        live = live_client();
        if (!live) return paid;
        live->holding = aoc::abilities::let_go(live->holding, aoc::abilities::kGeneralGuard,
            std::chrono::steady_clock::now());
        // Guard-break stun: when an incoming hit overdrafts Guard stamina (native_guard requests current+1),
        // apply General_Guard_GuardBreak_Stun (2s stun + NoBlock) resolved by name from effect_records().
        if (aoc::balance::guard_break_stun_enabled() && debit > before.stamina.current + 0.001f) {
            if (const auto* stun_rec = effect_records().find(aoc::balance::guard_break_stun_effect())) {
                aoc::balance::set_guard_break_stun_effect_id(stun_rec->id);
                if (const uint64_t self_actor = character_actor(key)) {
                    effects().put_on_caster(key, self_actor, aoc::abilities::kGeneralGuard, stun_rec->id,
                                            {}, std::chrono::steady_clock::now());
                    spdlog::debug("[Combat] {} guard-broken (debit {:.1f} > stamina {:.1f}): applied {}",
                                  before.identity.name, debit, before.stamina.current, stun_rec->name);
                }
            }
        }
    }
    return paid;
}

void GameServer::land_on_player(ClientState& client, const std::string& key, uint64_t actor,
                                const aoc::world::CharacterSnapshot& before, double amount,
                                const HitRecords& records, aoc::world::ReactionEvent event, uint64_t striker,
                                const std::string& from, const std::string& what,
                                const std::array<double, 3>& at, const std::string* striker_key,
                                const ClientState::PendingHit* source_hit, double deferred_guard_stamina,
                                std::shared_ptr<const aoc::world::ReactionEvent> causal_hit) {
    // `amount` is the blow as the caller priced it, Corruption's dampening already in it where it applies: a caller that
    // prices a blow itself dampens it right there, before the guard reads it, and a blow priced by the native formula
    // carries the term already (`aoc::pvp::corruption_dampening`, docs/pvp-corruption.md "Dampening").
    // `!god on`: a backstop for the callers that price a blow themselves (zone recursion, inventory bombs, a pet's
    // strike) and did not read the flag; they skip a god-mode victim before applying anything, so this drops only the
    // Health debit. A creature's swing never gets here: it debits through `character_states_.damage` (npc_attacks.inl).
    if (client.invulnerable) {
        spdlog::info("[Combat] {} on {} dropped under !god", what, before.identity.name);
        return;
    }
    if (causal_hit && striker_key && land_reflect_cohort(*striker_key, actor, amount,
            deferred_guard_stamina, records, event, causal_hit)) return;
    const auto source_state = striker_key ? character_states_.snapshot(*striker_key) : std::nullopt;
    bool native_incoming_context = false;
    auto native_incoming_header = event.native_header;
    uint64_t actual_source = 0;
    if (source_state && striker_key && striker == character_actor(*striker_key)) {
        const auto* hit = effect_records().hit_by_id(event.hit_record);
        const auto* ability = source_hit ? ability_catalog().find(source_hit->ability_id) : nullptr;
        // This is the actual direct ability landing contract: no projectile,
        // recursive source or extra payload is being inferred from zero.
        if (source_hit && !source_hit->projectile && source_hit->depth == 0 && !source_hit->extra_hit
            && (!source_hit->source_actor || source_hit->source_actor == striker)
            && ability && hit
            && actor == character_actor(key) && source_hit->target == actor
            && !source_hit->source_projectile && !source_hit->pet_generation
            && !source_hit->on_self && !source_hit->helped
            && event.source_type == aoc::world::EffectContext::kAbilityRecordType
            && event.source_record == ability->id && event.hit_record == hit_record_of(*source_hit)
            && hit->stat_mods.size() == 1) {
            const auto* magnitude = effect_records().magnitude(hit->stat_mods.front());
            if (magnitude && magnitude->stat == "Health" && magnitude->damages()
                && records.damage == magnitude->id) {
                native_incoming_header = aoc::world::NativeHitExpressionHeader{
                    aoc::stats::RecordRef{aoc::world::EffectContext::kHitRecordType, hit->id}, hit->name, hit->tags,
                    aoc::stats::RecordRef{aoc::world::EffectContext::kAbilityRecordType, ability->id},
                    ability->name, ability->tags};
                // Foreign source pricing/outgoing callbacks retain their
                // scalar metadata. Only this recipient's incoming
                // slice gets the new typed source/header below.
                event.native_header = native_incoming_header;
                native_incoming_context = true;
                actual_source = striker;
            }
        } else if (causal_hit && event.native_hit && event.native_header && hit
            && hit->name == "Tank_Deflect_Reflect_Hit" && event.native_hit->instigator_actor == striker
            && event.native_hit->source_actor && event.native_hit->targets.size() == 1
            && event.native_hit->targets.front().valid && event.native_hit->targets.front().actor == actor) {
            native_incoming_context = true;
            actual_source = event.native_hit->source_actor;
        }
    }
    std::optional<aoc::net::HitPricingSource> native_source;
    if (source_state && (native_incoming_context || source_state->identity.class_name == "Tank")) {
        native_source.emplace();
        auto& source = *native_source;
        source.use = effects().use_of(*source_state, source_hit ? source_hit->charge : 1.0f, false);
        source.use.owner_key = *striker_key;
        source.use.consumed_ability = event.landing_ability;
        source.use.reviewed_item_hit = aoc::combat::reviewed_item_hit(ability_catalog().find(event.landing_ability));
        source.use.pvp_force = event.pvp_force;
        if (const auto* caster = clients_.find(*striker_key)) source.use.caster_at = caster->position_current;
        source.event = event;
        source.causal_hit = causal_hit;
        source.instigator_actor = striker;
        source.source_actor = actual_source ? actual_source
            : source_hit && source_hit->source_actor ? source_hit->source_actor : striker;
        source.hit_primary_actor = source_hit ? source_hit->hit_primary : 0;
    }
    const auto redirected = process_damage_redirects(key, before, amount, event, striker, false,
        native_source ? &*native_source : nullptr);
    const float guard_paid = deferred_guard_stamina > 0
        ? pay_guard_stamina(client, key, before, deferred_guard_stamina, redirected.retained_ratio) : 0.0f;
    mark_pvp_combat(client, key, striker, amount);
    if (native_source && !source_hit) event.num_targets += static_cast<int>(redirected.redirect_entries);
    // A whole blow keeps whole points (`redirected_rest`).
    const double net_amount = redirected.amount;
    // A recipient in their own Aegis has just taken their own share
    // (`land_npc_attack`): the rest is read from the health it left.
    const auto health_before = redirected.health;
    const auto shield_before = character_states_.temporary_health(before.identity.id);
    character_states_.record_health_hit(before.identity.id, -static_cast<float>(net_amount));
    character_states_.damage(before.identity.id, static_cast<float>(net_amount), health_floor(key, striker_key ? *striker_key : std::string{}));
    const auto after = character_states_.snapshot(key);
    const auto absorbed = std::max(0.0f, shield_before - character_states_.temporary_health(before.identity.id));
    const auto taken = after ? health_before - after->health.current : 0.0f;
    if (source_hit && (taken > 0 || absorbed > 0))
        note_personal_pvp_harm(*source_hit, before.identity.id);
    const bool lethal = after && after->dead;
    const bool duel_blow = striker_key && duel_health_floor(key, *striker_key) > 0.0f;
    // As a creature's blow (`land_npc_attack`): Lethal for what would have
    // killed, held up by an unkillable effect or not (bug #15). A duel
    // opponent's blow stops at the 10% duel floor and is never fatal
    // (docs/duels.md), so it never marks Lethal or triggers Defiant Light.
    const bool would_kill = !duel_blow
        && aoc::abilities::blow_would_kill(static_cast<float>(net_amount), absorbed, health_before);
    spdlog::info("[Combat] {} catches {} for {:.1f} ({:.0f} absorbed, {:.1f} off health, {:.0f} left)",
                 what, before.identity.name, net_amount, absorbed, taken, after ? after->health.current : 0.0f);
    if (would_kill && after && !after->dead)
        spdlog::info("[Combat] {} is held at {:.0f} by an unkillable effect: {} would have killed",
                     before.identity.name, after->health.current, what);
    note_blow(before.identity.name, absorbed, taken, from, what);
    // A blow that came to something is a hostile act on a player: whoever struck turns Combatant and is told whom
    // they hit (docs/pvp-flag.md). A creature's blow and a zone nobody owns have no character to flag
    // (`note_player_harm`). Every road here refused a dead victim first, so a killing blow flags too.
    const bool defensive_thorns = [&] {
        const bool direct = records.source_type == aoc::abilities::kReactionType && records.source
            && effects().reaction_source() == records.source;
        const auto cause = direct ? records.source : records.origin_reaction;
        if (!cause) return false;
        if (direct) {
            const auto* stat_thorns = effect_records().find("Passive_Stat_Thorns");
            const auto* stat_hit = effect_records().hit("Passive_Stat_Thorns_Hit");
            if (stat_thorns && stat_hit && records.hit == stat_hit->id) {
                const auto& stat_rules = reactions().reactions_of(stat_thorns->id);
                if (std::any_of(stat_rules.begin(), stat_rules.end(), [&](const auto& rule) {
                        return rule.id == cause && rule.events.owner_is_hit && rule.instigator.instigator
                            && rule.targets.hit_instigator && std::any_of(rule.hits.begin(), rule.hits.end(),
                                [&](const auto& delivered) { return delivered.id == stat_hit->id; });
                    }))
                    return true;
            }
        }
        const auto* thorns = effect_records().find("Ranger_Thorns");
        const auto* reflect = effect_records().hit("Ranger_Thorns_Damage");
        if (!thorns || !reflect) return false;
        // effect-reactions.json: this buff's OwnerIsHit reaction applies
        // Ranger_Thorns_Damage as Owner, to HitInstigator. Its recorded
        // recursive BleedChance may also leave a later effect tick.
        const auto& rules = reactions().reactions_of(thorns->id);
        const bool authored = std::any_of(rules.begin(), rules.end(), [&](const auto& rule) {
            return rule.id == cause && rule.events.owner_is_hit && rule.instigator.owner
                && rule.targets.hit_instigator && std::any_of(rule.hits.begin(), rule.hits.end(),
                    [&](const auto& delivered) { return delivered.id == reflect->id; });
        });
        if (!authored) return false;
        if (direct) return records.hit == reflect->id;
        // The cause is retained only by effects actually applied on that
        // reaction chain. Qualify their exported tick, so an ordinary
        // Bleeding application (no cause) still flags its voluntary caster.
        for (const auto& link : reflect->recursive) {
            const auto* proc = effect_records().hit_by_id(link.hit_id);
            if (!proc) continue;
            for (const auto& applied : proc->effects) {
                const auto* effect = effect_records().find_by_id(applied.effect_id);
                if (!effect) continue;
                for (const auto& tick : effect->tick)
                    if (const auto* hit = effect_records().hit(tick); hit && hit->id == records.hit) return true;
            }
        }
        return false;
    }();
    if (net_amount > 0 && !defensive_thorns) note_player_harm(striker, key);
    if (net_amount > 0 && !defensive_thorns && striker_key && taken > 0.0f)
        record_pvp_damage_for_assist(*striker_key, key, taken);
    // Value what the blow came to, EffectiveValue what the player lost
    // (`npc_hit_target`).
    auto confirmed = records;
    confirmed.requested_health = -static_cast<float>(net_amount);
    if (striker && !confirmed.actor_instigator) confirmed.actor_instigator = striker;
    send_hit_confirmation(client, client.addr, key, confirmed, player_guid(allocate_player_block(key).pawn), at,
                          static_cast<float>(-net_amount), -taken, before.identity.name,
                          static_cast<int32_t>(std::lround(net_amount)), nullptr,
                          aoc::combat::player_hit_lethal_flags(event.hit_flags.value_or(0), lethal), nullptr,
                          (event.hit_flags.value_or(0) & aoc::protocol::emit::kHitActiveBlock) != 0);
    // Settle a duel brought down to the 10% floor synchronously after harm flagging and hit confirmation
    // (preserving retail f1694/f1695 order) and before incoming OwnerIsHit reactions or any later tick's HoT.
    const bool duel_ended = duel_blow && duels_.settle_health(key);
    // The struck player's own reactions to it, as to a creature's blow
    // (`land_npc_attack`). Without them a save under Defiant Light held the
    // player at one point with no heal, no ICD and no Expire, and every
    // later tick that would have killed was held too until the 10 s ran out
    // (bug #15). A killing blow still notifies: Hex's KillReset is an
    // OwnerIsHit reaction that targets the instigator, and `apply_hit`
    // refuses anything that would land on the corpse itself (the owner is
    // not alive), so Courage and Defiant Light's heal are not spent on one.
    if (after) {
        event.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(net_amount)}};
        event.hit_flags = aoc::combat::player_hit_lethal_flags(event.hit_flags.value_or(0), would_kill);
        // Consuming reads half of requested minus effective damage, just as
        // on the NPC path (Fighter_LethalBlow_KillTrigger_Heal/Mana in
        // design/effect-records.json). A killing player hit needs both.
        event.effective_stat_mods = {{aoc::world::kHealthStat, -taken}};
        event.target_views = {effect_world_.view(actor)};
        if (deferred_guard_stamina > 0) {
            event.stat_mods.emplace_back(aoc::world::kStaminaStat,
                -static_cast<float>(deferred_guard_stamina) * redirected.retained_ratio);
            event.effective_stat_mods.emplace_back(aoc::world::kStaminaStat, -guard_paid);
        }
        auto incoming = event;
        if (native_incoming_context) {
            incoming.native_header = native_incoming_header;
            const auto health = std::find_if(incoming.effective_stat_mods.begin(), incoming.effective_stat_mods.end(),
                [](const auto& mod) { return mod.first == aoc::world::kHealthStat; });
            if (health == incoming.effective_stat_mods.end())
                incoming.effective_stat_mods.insert(incoming.effective_stat_mods.begin(), {aoc::world::kHealthStat, -taken});
            else health->second = -taken;
            incoming = measured_incoming_hit(std::move(incoming), striker, actual_source,
                actor, effect_world_.view(actor));
        }
        const auto reaction_key = striker_key ? std::optional<std::string>(*striker_key) : effect_relay_.key_of(striker);
        if (reaction_key) {
            auto outgoing = event;
            auto receipt = std::make_shared<aoc::combat::NativeHitEvent>();
            receipt->instigator_actor = striker;
            receipt->source_actor = actual_source ? actual_source
                : source_hit && source_hit->source_actor ? source_hit->source_actor
                : source_hit && !source_hit->projectile && !source_hit->source_projectile ? striker : 0;
            receipt->targets.push_back({actor, true, event.hit_flags.value_or(0), event.stat_mods,
                event.effective_stat_mods, effect_world_.view(actor)});
            if (redirected.receipt)
                receipt->targets.insert(receipt->targets.end(), redirected.receipt->targets.begin(), redirected.receipt->targets.end());
            outgoing.native_hit = std::move(receipt);
            const bool grouped = striker_key && source_hit;
            if (grouped)
                applying_hit_groups_.add(*reaction_key, source_hit->ability_id, source_hit->instance,
                                         source_hit->shot, source_hit->projectile, outgoing, actor,
                                         redirected.redirect_entries);
            effects().owner_hits(*reaction_key, striker, outgoing, {actor}, grouped);
            effects().applying_hit_reactions(*reaction_key, striker, outgoing, {actor}, grouped
                ? aoc::net::EffectEngine::HitReactionPhase::Settled : aoc::net::EffectEngine::HitReactionPhase::Both);
            effects().settled_body_and_spirit_reactions(*reaction_key, striker, actor, event);
        }
        if (!duel_ended) {
            const auto branch = reflect_hit_branch(client, client.addr, key, incoming, striker);
            effects().owner_is_hit(key, actor, incoming, striker);
            if (branch) end_held_effect_windows(client, key, branch);
        }
    }
    replicate_character_state(client, client.addr, key);
    replicate_shields(client, client.addr, key);
    flush_broken_stealth(client, client.addr, key);
    // Harm ends a harvest in progress, as a creature's blow does
    // (`land_npc_attack`, docs/gathering-wire.md "Interrupt: 175"),
    // except a hunting catch, which only a killing blow ends here
    // (`world::harvest_ended_by_blow`).
    interrupt_gathering_on_blow(client, client.addr, key, "was hit");
    // A kill is a creature's kill (`land_npc_attack`): the character is
    // dead from this instant, and `settle_player_death` shows it a combat
    // tick later, as it does whichever road led to zero.
    if (lethal) {
        spdlog::info("[Combat] {} is brought down by {}", before.identity.name, what);
        if (telemetry_.on(aoc::telemetry::Family::Combat)) telemetry_death_by(key, striker);
        effects().owner_dies(key, actor, striker);
        // A player who brought a NonCombatant player down takes Corruption (docs/pvp-corruption.md); a creature or a
        // zone nobody owns has no character to take it. Before `settle_player_death` takes the tier off.
        note_player_kill(striker, key);
    }
}

void GameServer::land_fall(ClientState& client, const std::string& key, const aoc::players::FallLanding& landing) {
    const auto before = character_states_.snapshot(key);
    if (!before || before->dead || client.player_death.shown_dead() || client.invulnerable) return;
    const auto& name = before->identity.name;
    const double metres = landing.distance_cm / 100.0;
    const double impact = -landing.velocity_cm_s[2] / 100.0;
    const auto design = character_states_.stat_design();
    auto input = character_states_.sheet_input(before->identity.id);
    if (!design || !input) {
        spdlog::warn("[Fall] {} lands {:.1f} m lower and nothing prices it: no stat sheet", name, metres);
        return;
    }
    // Rogue_Rope's Fall_Damage_Immune, held on the connection until a landing spends it (ClientState
    // `fall_immune_until`): on this landing's sheet, where the formula's own GetEffectCount finds it.
    const bool held = client.fall_immune_until && std::chrono::steady_clock::now() < *client.fall_immune_until;
    client.fall_immune_until.reset();
    if (held) input->standing_effects.push_back(aoc::world::kFallDamageImmuneEffect);
    const bool immune = std::find(input->standing_effects.begin(), input->standing_effects.end(),
                                  aoc::world::kFallDamageImmuneEffect) != input->standing_effects.end();
    const auto price = aoc::world::evaluate_fall_damage(*design, std::move(*input), landing);
    // The formula failing in itself reads as zero (the sheet's EvalFormula), so nothing is ever dealt on a guess. An
    // error deeper down -- a stat MaxHealth reads -- is the same error the character's own health pool was built
    // with (`Character::refresh_sheet`), so a price that came out is still dealt, and the error said.
    const bool priced = std::isfinite(price.value) && price.value >= 0;
    if (!price.ok())
        spdlog::warn("[Fall] {} lands {:.1f} m lower; {} reports {}{}", name, metres, aoc::world::kFallDamageFormula,
                     price.errors.front(), priced && price.value > 0 ? "" : ", nothing dealt");
    if (!priced) return;
    // ApplyFallDamage's own test: only a price over zero reaches TakeDamage.
    if (!(price.value > 0)) {
        if (metres >= 5.0)
            spdlog::info("[Fall] {} lands {:.1f} m lower (impact {:.1f} m/s): {} costs nothing{}", name, metres, impact,
                         aoc::world::kFallDamageFormula, immune ? " (Fall_Damage_Immune stands)" : "");
        return;
    }
    const auto health_before = before->health.current;
    const auto shield_before = character_states_.temporary_health(before->identity.id);
    character_states_.damage(before->identity.id, static_cast<float>(price.value), health_floor(key));
    const auto after = character_states_.snapshot(key);
    const auto absorbed = std::max(0.0f, shield_before - character_states_.temporary_health(before->identity.id));
    const auto lost = after ? health_before - after->health.current : 0.0f;
    spdlog::info("[Fall] {} lands {:.1f} m lower (impact {:.1f} m/s, {:.2f} s at terminal): {} is {:.1f}% of {:.0f}, "
                 "{:.1f} ({:.0f} absorbed, {:.1f} off health, {:.0f} left)",
                 name, metres, impact, landing.terminal_seconds, aoc::world::kFallDamageFormula,
                 price.max_health > 0 ? 100.0 * price.value / price.max_health : 0.0, price.max_health, price.value,
                 absorbed, lost, after ? after->health.current : 0.0f);
    note_blow(name, absorbed, lost, "the fall", aoc::world::kFallDamageFormula);
    // The number over the pawn. Retail's TakeDamage lands the price as a hit of its own -- the hit GameStatProfile
    // names for native damage, with the fallen character as Instigator and as the struck -- so the client hears of a
    // fall as of any blow, by a ClientHitConfirmation, and draws its number from that (players/net/fall_number.h;
    // docs/fall-damage.md, "The fall as a hit"). Before the health is replicated, as a blow's is (`land_on_player`).
    try {
        namespace emit = aoc::protocol::emit;
        const auto hit = aoc::players::fall_hit(
            emit::HitConfirmationCodec::instance_id(static_cast<uint32_t>(++hit_instance_counter_)),
            player_guid(allocate_player_block(key).pawn), client.position_current.value_or(aoc::net::CharacterPosition{}),
            price.value, lost, after && after->dead, client.pvp_force_flag);
        if (!send_controller_rpc(client, client.addr, key, emit::HitConfirmationCodec::kFieldIndex,
                                 emit::HitConfirmationCodec::batch({hit})))
            spdlog::warn("[Fall] The hit confirmation for {}'s fall could not be sent", name);
        else
            spdlog::info("[Fall] {}'s fall confirmed as the hit {:#x}: {:.1f} priced, {:.1f} off health, flags {:#04x} "
                         "(inst {:#x})",
                         name, hit.hit_record, price.value, lost, hit.target.flags, hit.instance);
    } catch (const std::exception& ex) {
        spdlog::warn("[Fall] Hit confirmation not built: {}", ex.what());
    }
    replicate_character_state(client, client.addr, key);
    replicate_shields(client, client.addr, key);
    // The older floating text, which retail's ApplyFallDamage sends as well, truncated and at most once per 0.1 s:
    // ClientDisplayFloatingTextWidget on the pawn's FloatingText (players/net/fall_number.h). The pawn's open names
    // no FloatingText, so it is exported beside the capsule first. Client CL439850 draws nothing for it.
    if (const auto number = aoc::players::fall_number(price.value, std::chrono::steady_clock::now(), client.fall_number_at)) {
        if (const auto component = cast_target_capsules_.own_floating_text(key, pawn_reference(key))) {
            const auto text = aoc::players::fall_floating_text(
                {component->object_id, component->server_id, component->randomizer}, *number);
            send_controller_rpc(client, client.addr, key, aoc::protocol::emit::FloatingTextCodec::kFieldIndex,
                                aoc::protocol::emit::FloatingTextCodec::display(text));
        }
    }
    // Harm ends a harvest in progress, as a blow does (`land_on_player`).
    interrupt_gathering(client, client.addr, key, "fell");
    if (after && after->dead) spdlog::info("[Combat] {} dies from the fall", name);
    if (after && after->dead && telemetry_.on(aoc::telemetry::Family::Combat)) telemetry_death(key, aoc::telemetry::DeathCause::Fall, {});
}

void GameServer::land_creature_zone_tick(const aoc::world::ZoneTick& tick, const std::vector<ZonePlayer>& players,
                                         std::chrono::steady_clock::time_point now) {
    const auto* npc = npc_combat().find_id(tick.owner);
    if (!npc) return;
    auto use = creature_use(*npc);
    if (!use) return;
    const auto source_actor = npc->actor_guid;
    const auto owner_key = aoc::world::npc_owner_key(source_actor);
    use->owner_key = owner_key;
    use->consumed_ability = tick.left_by;
    if (const auto source = effect_world_.view(source_actor)) use->caster_alignments = source->alignments;
    const auto hostility = npc->monster_definition ? player_relationship_of(*npc, *npc->monster_definition).hostility
                                                   : aoc::world::Hostility{};
    const auto& applies = zone_hits(tick);
    const auto player_candidate = [&](uint64_t actor, const std::string& hate_key, bool player) {
        aoc::world::ZoneCandidate candidate;
        candidate.actor = actor;
        candidate.player = player;
        candidate.alive = effect_world_.alive(actor);
        const auto* fight = npc_aggro_.find(source_actor);
        const bool grudge = fight && fight->hate.count(hate_key) != 0;
        candidate.permissions = hostility.harms_strangers || (hostility.finishes && grudge)
            ? aoc::world::combat_action::kHarm : uint8_t{0};
        return candidate;
    };
    const auto land = [&](uint64_t actor, const aoc::world::ZoneCandidate& candidate,
                          const std::array<double, 3>& at, const ZonePlayer* player) {
        for (const auto& applied : applies) {
            if (!effect_world_.alive(actor)) break;
            const auto* record = effect_records().hit(applied.hit);
            if (!record || !record->applicable_types || !record->life_states
                || !aoc::world::hit_is_for(record->targets, *record->applicable_types, *record->life_states,
                    {candidate.owner, candidate.player, candidate.alive, candidate.permissions.value_or(0), candidate.party}))
                continue;
            if (mount_owner_of(actor) && mount_stats_catalog().switches().applicable_types
                && !aoc::world::hit_applies_to_mount(*record->applicable_types)) continue;
            auto target_use = *use;
            target_use.target_at = at;
            target_use.target_is_instigator = actor == source_actor;
            target_use.target_candidate = aoc::world::HitCandidate{candidate.owner, candidate.player, candidate.alive,
                candidate.permissions.value_or(0), candidate.party};
            if (!effects().passes(record->requirement, actor, now, applied.hit, &target_use)) continue;
            if (!applied.damage.empty() && !damage_catalog().heals(applied.damage)) {
                const auto* magnitude = effect_records().magnitude(applied.damage);
                const auto view = effect_world_.view(actor);
                if (!magnitude || !view) continue;
                aoc::world::ReactionEvent event;
                event.hit_record = record->id; event.hit_name = record->name; event.tags = record->tags;
                event.source_type = aoc::abilities::kAbilityRecordType;
                event.source_record = event.landing_ability = tick.left_by;
                aoc::world::EffectContext context(*view, stat_design_.get(), now, &target_use, nullptr,
                    &effects(), &event, expression_relationships());
                const auto coefficient = aoc::abilities::damage_mod_coefficient(*magnitude, context,
                    aoc::abilities::EffectMagnitude::kDamageModFormulaId, "DamageMod", "Base").value;
                if (coefficient) {
                    if (player) strike_player_in_zone(tick, zone_records(tick, applied), *player, *coefficient,
                                                      std::nullopt, npc);
                    else land_creature_damage(source_actor, actor,
                        {applied.hit, applied.hit_id, applied.damage_id, *coefficient}, zone_records(tick, applied));
                } else if (magnitude->stat == "Health" && !magnitude->scaled() && !magnitude->native_value()) {
                    // Direct flat/percent Health heal from a creature zone (e.g. Tumok's killed mushroom
                    // `CyclopsShamanMushroom_DeathHeal_LingeringEffect` restoring 30% Health + 30% Mana).
                    try {
                        const double heal = aoc::stats::evaluate(magnitude->value, context);
                        if (std::isfinite(heal) && heal > 0.0) {
                            const float restored = effect_world_.restore(actor, static_cast<float>(heal));
                            if (restored > 0.0f) {
                                aoc::net::EffectDamage shown{applied.hit, applied.hit_id, applied.damage_id, heal};
                                auto confirmed = zone_records(tick, applied);
                                shown.requested_health = confirmed.requested_health = static_cast<float>(heal);
                                show_effect_heal(owner_key, actor, shown, restored, tick.left_by, &confirmed);
                            }
                        }
                    } catch (const std::exception&) {
                    }
                } else {
                    continue;
                }
            }
            if (!effect_world_.alive(actor)) break;
            auto extra = effects().apply_hit(owner_key, applied.hit, actor, now, tick.left_by, {},
                                             /*requirement_passed=*/true, tick.seconds_left, tick.instance);
            // The field already paid its own damage; only effect-application child hits remain.
            extra.erase(std::remove_if(extra.begin(), extra.end(), [&](const auto& one) {
                return one.hit_id == applied.hit_id && one.damage_id == applied.damage_id;
            }), extra.end());
            if (!extra.empty()) land_creature_tick(source_actor, actor, extra, tick.left_by, 0);
        }
    };
    for (const auto& player : players) {
        if (!quest_spawn_actors_.visible_to(player.character, source_actor)) continue;
        if (!character_effects_.character_of(player.actor)
            || !stands_in(tick, player.actor, player.x, player.y, 0)) continue;
        const auto candidate = player_candidate(player.actor, player.key, true);
        if (!aoc::world::LingeringZones::harms(candidate)) continue;
        land(player.actor, candidate, {player.x, player.y, player.z}, &player);
    }
    for (const auto& pet : zone_pets()) {
        const auto* owner = clients_.find(pet.key);
        if (!owner || !quest_spawn_actors_.visible_to(owner->char_id, source_actor)) continue;
        const auto body = pet_body(pet.actor);
        if (!body || !stands_in(tick, pet.actor, pet.x, pet.y, body->body_radius_cm)) continue;
        const auto candidate = player_candidate(pet.actor, aoc::world::pet_hate_key(pet.key), false);
        if (aoc::world::LingeringZones::harms(candidate) && candidate.permissions.value_or(0))
            land(pet.actor, candidate, {pet.x, pet.y, pet.z}, nullptr);
    }
    if (mount_stats_catalog().switches().area_hits)
        for (const auto& mount : zone_companions()) {
            const auto* owner = clients_.find(mount.key);
            if (!owner || !quest_spawn_actors_.visible_to(owner->char_id, source_actor)) continue;
            if (!mount_owner_of(mount.actor)) continue;
            const auto body = mount_body(mount.actor);
            if (!body || !stands_in(tick, mount.actor, mount.x, mount.y, body->body_radius_cm)) continue;
            const auto candidate = player_candidate(mount.actor, mount.key, false);
            if (candidate.permissions.value_or(0)) land(mount.actor, candidate, {mount.x, mount.y, mount.z}, nullptr);
        }
    for (const auto& [actor, target] : npc_combat().nearby(tick.x, tick.y, tick.radius)) {
        if (!quest_spawn_actors_.same_owner(source_actor, actor)) continue;
        if (!target.alive() || target.dummy || !target.monster_definition || !npc->monster_definition
            || !stands_in(tick, actor, target.x, target.y, target.body_radius_cm)) continue;
        aoc::world::ZoneCandidate candidate;
        candidate.actor = actor;
        candidate.owner = actor == source_actor;
        candidate.alive = target.alive();
        if (candidate.owner) {
            if (tick.spares_owner) continue;
            candidate.permissions = aoc::world::combat_action::kHelp;
        } else {
            const auto source_side = creature_alignments_.side(source_actor,
                aoc::world::spawn_side(*npc->monster_definition, npc->spawn_alignments));
            const auto target_side = creature_alignments_.side(actor,
                aoc::world::spawn_side(*target.monster_definition, target.spawn_alignments));
            const auto* fight = npc_aggro_.find(source_actor);
            const bool grudge = fight && fight->hate.count(aoc::world::npc_hate_key(actor)) != 0;
            candidate.permissions = relationship_catalog().resolve(source_side, target_side).permits(grudge);
            // Enemy contact retains the existing NPC combat policy; authored Self/Ally contact uses its own mask.
            if (!(candidate.permissions.value_or(0) & aoc::world::combat_action::kHelp)
                && !npc_may_harm_npc(*npc, target)) continue;
        }
        land(actor, candidate, {target.x, target.y, target.z}, nullptr);
    }
}

void GameServer::confirm_hit(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                 uint64_t actor, const HitRecords& records, int32_t damage, uint8_t flags) {
    if (!npc_observed(cs, actor)) return;
    const auto* npc = npc_combat().find(actor);
    if (!npc || !npc->capsule_guid) return;
    // Negative: a hit is a stat modifier and the game's own DamageMod
    // carries a flat -1.0 for exactly that reason.
    send_hit_confirmation(cs, addr, client_key, records,
                          {npc->capsule_guid, npc->server_id, npc->randomizer},
                          {npc->x, npc->y, npc->z}, static_cast<float>(-damage),
                          static_cast<float>(-damage), npc->id, damage, nullptr, flags, npc);
}

void GameServer::confirm_launch(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                    const ClientState::PendingHit& parent, uint64_t gate, uint64_t actor,
                    const aoc::world::NpcCombatant& origin) {
    if (!npc_observed(cs, actor)) return;
    const auto* npc = npc_combat().find(actor);
    if (!npc || !npc->capsule_guid || !origin.actor_guid) return;
    const auto [source_type, source] = landing_source(parent);
    send_hit_confirmation(cs, addr, client_key, {source_type, source, gate, 0, true},
                          {npc->capsule_guid, npc->server_id, npc->randomizer},
                          {npc->x, npc->y, npc->z}, 0, 0, npc->id, 0, &origin);
}

void GameServer::confirm_self_heal(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                       const HitRecords& records, float restored) {
    if (!(restored > 0) && !(records.requested_health.value_or(0) > 0)) return;
    std::array<double, 3> here{};
    if (cs.position_current) {
        const auto& at = *cs.position_current;
        here = {static_cast<double>(at[0]), static_cast<double>(at[1]), static_cast<double>(at[2])};
    }
    send_hit_confirmation(cs, addr, client_key, records, player_guid(allocate_player_block(client_key).pawn),
                          here, restored, restored, "themself", static_cast<int32_t>(std::lround(restored)));
    tell_heal_viewers(client_key, character_actor(client_key), records, here, restored);
}

void GameServer::confirm_help_heal(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                       const HitRecords& records, const ZonePlayer& helped, float restored) {
    if (!(restored > 0) && !(records.requested_health.value_or(0) > 0)) return;
    const auto* body = remote_players_.body_of(helped.character);
    if (!body) return;
    // Only to a healer whose client holds the body: a reference it cannot
    // resolve draws nothing at best.
    const auto view = cs.remote_player_views.find(body->ObjectId);
    if (view == cs.remote_player_views.end() || !view->second.opened) return;
    const auto* other = clients_.find(helped.key);
    const double z = other && other->position_current ? static_cast<double>((*other->position_current)[2]) : 0.0;
    send_hit_confirmation(cs, addr, client_key, records, *body, {helped.x, helped.y, z}, restored, restored,
                          helped.key, static_cast<int32_t>(std::lround(restored)));
    tell_heal_viewers(client_key, helped.actor, records, {helped.x, helped.y, z}, restored);
}

std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> GameServer::combat_actor_reference(
        const std::string& viewer, uint64_t actor) {
    const auto* client = clients_.find(viewer);
    if (!client || !actor) return std::nullopt;
    if (actor == character_actor(viewer)) return player_guid(allocate_player_block(viewer).pawn);
    if (const auto mount = mount_actor_reference(viewer, actor)) return mount;
    if (const auto* npc = npc_combat().find(actor)) {
        if (!watching(*client, *npc)) return std::nullopt;
        return aoc::protocol::emit::FIntrepidNetworkGUID{npc->actor_guid, npc->server_id, npc->randomizer};
    }
    if (client->active_pet && client->active_pet->actor.ObjectId == actor) return client->active_pet->actor;
    if (const auto pet = client->pet_actor_views.find(actor); pet != client->pet_actor_views.end()
        && pet->second.known(pet_effects_.generation(actor)))
        return pet->second.actor;
    // spawn_class uses player_guid's server/randomizer convention. Retain
    // the successful receipt, never manufacture a zone ActorOpen.
    for (const auto& [instance, opened] : client->lingering_actor)
        if (opened == actor && client->lingering_shown.count(instance)) return player_guid(opened);
    const auto character = character_effects_.character_of(actor);
    const auto* body = character ? remote_players_.body_of(*character) : nullptr;
    if (!body) return std::nullopt;
    const auto open = client->remote_player_views.find(body->ObjectId);
    if (open == client->remote_player_views.end() || !open->second.opened) return std::nullopt;
    return *body;
}

void GameServer::send_hit_confirmation(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                           const HitRecords& records,
                           const aoc::protocol::emit::FIntrepidNetworkGUID& struck,
                           const std::array<double, 3>& at, float value, float effective,
                           const std::string& label, int32_t amount,
                           const aoc::world::NpcCombatant* launched_from, uint8_t flags,
                           const aoc::world::NpcCombatant* seen_on, bool guarded) {
    namespace emit = aoc::protocol::emit;
    const auto component = ability_component_guid(client_key);
    if (!component) return;
    emit::HitInstance instance;
    instance.instance = emit::HitConfirmationCodec::instance_id(
        static_cast<uint32_t>(++hit_instance_counter_));
    // `SourceRecordType` says what *kind* of record caused the hit, not
    // that it was an ability. A retail cast of Arcane Volley puts seven
    // confirmations on the wire whose `SourceRecordGuid` differs per
    // projectile -- end bytes 0000 through 0005 -- and whose
    // `SourceRecordType` is 0x0d982bf662f617af, the projectile's type,
    // never the 0x198cb7f1dd552cb7 that `ability-definitions.json` exports
    // as an ability's. The hit and damage records are identical across all
    // seven; the spread comes from the throw, not from seven damage
    // records. `ability_records` says which: the projectile a landing's
    // key launched, where one did, and the ability otherwise.
    instance.source_type = records.source_type;
    instance.source_record = records.source;
    // Two records, not one twice. `RecordGuid` names which hit landed and
    // the client resolves it among the stats; `StatMod.Guid` names what it
    // did and resolves among the damage records. They are adjacent for
    // Firebolt and plainly two things -- ability ...07e4, hit ...07e6,
    // damage ...07e7 -- and sending the damage id for both left the client
    // looking up a hit that does not exist, and drawing nothing.
    instance.hit_record = records.hit;
    // There is no delay to send. `FHitInst::DelayTime` does not reach the
    // wire -- bit 256 of the blob carries a bool and `Instigator` starts
    // 32 bits later, where a written float would have pushed it -- so the
    // client derives the timing itself and the server has to land the blow
    // at the right moment rather than describe when it should land.
    // `drain_pending_hits` already does that off the montage's notifies.
    // Whole, not just the object id. This used to send {pawn, 0, 0} on the
    // reasoning that a content block addressed to one of the player's own
    // components does -- but a content block names a subobject the client
    // already holds, while this is a package-map lookup, and there the
    // last two words are half the key.
    instance.instigator = player_guid(allocate_player_block(client_key).pawn);
    if (records.actor_instigator) {
        const auto instigator = combat_actor_reference(client_key, records.actor_instigator);
        if (!instigator) return;
        instance.instigator = *instigator;
    }
    instance.source = instance.instigator;
    if (records.null_source) instance.source = {};
    if (records.actor_source) {
        // The recorded Thundering explosion's Source equals the original
        // NPC HitComp, not its containing actor (retail AOE packet203).
        const auto* hit = effect_records().hit_by_id(records.hit);
        const auto* source_npc = npc_combat().find(records.actor_source);
        const auto source = hit && hit->name == "Ranger_ThunderingShot_AOE_Big" && source_npc
            && source_npc->capsule_guid && watching(cs, *source_npc)
            ? std::optional(emit::FIntrepidNetworkGUID{source_npc->capsule_guid, source_npc->server_id,
                                                    source_npc->randomizer})
            : combat_actor_reference(client_key, records.actor_source);
        if (!source) return;
        instance.source = *source;
    }
    instance.target.component = struck;
    instance.target.x_cm = at[0];
    instance.target.y_cm = at[1];
    instance.target.z_cm = at[2];
    // A hit that moves nothing carries no stat mod at all: a count of
    // zero and nothing after it, which is what retail writes for the
    // book's bolt -- 152 bytes to the usual 168. A miss is the same: its
    // flag alone, as a creature's miss is (`abilities::npc_hit_target`).
    instance.target.flags = flags | records.heal_flags;
    if (!records.moves_nothing && !(flags & emit::kHitMiss))
        instance.target.stat_mods = {{records.damage, records.requested_health.value_or(value), effective}};
    instance.unnamed_first = records.predicted;
    instance.unnamed_second = records.predicted_simulated;
    if (launched_from) instance = emit::HitConfirmationCodec::launch(instance, *launched_from);
    auto batch = guarded ? aoc::combat::player_guard_confirmations(instance, guard_records(),
        emit::HitConfirmationCodec::instance_id(static_cast<uint32_t>(++hit_instance_counter_)))
        : std::vector<emit::HitInstance>{instance};
    try {
        const auto payload = emit::HitConfirmationCodec::batch(batch);
        if (!send_controller_rpc(cs, addr, client_key,
                                 emit::HitConfirmationCodec::kFieldIndex, payload))
            spdlog::warn("[Combat] The hit confirmation for {} could not be sent", label);
        else
            // Every id the client has to look up, because one of them
            // being zero looks exactly like a format problem from here.
            spdlog::info("[Combat] Hit confirmation for {} sent: {} on record {:#x}"
                         " (inst {:#x}, source {:#x} type {:#x}, stat {:#x}, flags {:#04x}), {} parameter bits",
                         label, amount, instance.hit_record, instance.instance,
                         instance.source_record, instance.source_type,
                         records.damage, flags, payload.bit_pos());
    } catch (const std::exception& ex) {
        spdlog::warn("[Combat] Hit confirmation not built: {}", ex.what());
        return;
    }
    // Retail purple-hit capture pkt296 sends this hit to the controller
    // receiving NotifyFlaggingReason(Harm, target): the attacker, too
    // (docs/pvp-flag.md:164; src/net/captured_pvp_flag.h:29-33). The client
    // draws a number only for a hit's Instigator or struck actor (protocol-ref,
    // docs/abilities.md "Who handles a confirmation"), so the player who struck
    // sees none from the copy this connection gets. Keep the original victim
    // cohort and mirror every blow on a player, whichever record carried it; no
    // hit is priced or landed a second time. Only a blow: the stat the hit puts
    // on the wire says so, since a heal on a full bar restores nothing and its
    // healer has their own confirmation (`tell_heal_viewers`). Launch,
    // miss and zero-payload receipts stay on their existing paths.
    const auto tell_instigator = [&] {
        if (!(records.requested_health.value_or(value) < 0) || launched_from || seen_on
            || records.moves_nothing || records.null_source
            || (instance.target.flags & emit::kHitMiss) || !records.actor_instigator
            || records.actor_instigator == character_actor(client_key)) return;
        const auto character = character_effects_.character_of(records.actor_instigator);
        const auto source_key = character ? caster_of(*character) : std::nullopt;
        if (!source_key || *source_key == client_key) return;
        auto* source_client = clients_.find(*source_key);
        if (!source_client || source_client->phase < ClientState::CONNECTED
            || !source_client->world_bootstrap_complete || source_client->char_id != *character
            || records.actor_instigator != character_actor(*source_key)) return;
        const auto same = [](const auto& a, const auto& b) {
            return a.ObjectId == b.ObjectId && a.ServerId == b.ServerId && a.Randomizer == b.Randomizer;
        };
        const auto victim_actor = character_actor(client_key);
        const auto own_victim = combat_actor_reference(client_key, victim_actor);
        if (!own_victim || !same(struck, *own_victim)) return;
        // A PvP damage HitComp is the body: pkt296's full triple equals
        // NotifyFlaggingReason's ABaseCharacter target. Ability Targets'
        // CollisionCylinder reference is a separate native field.
        const auto target = combat_actor_reference(*source_key, victim_actor);
        const auto instigator = combat_actor_reference(*source_key, records.actor_instigator);
        const auto from = records.actor_source
            ? combat_actor_reference(*source_key, records.actor_source) : instigator;
        if (!target || !target->is_valid() || !instigator || !instigator->is_valid()
            || !from || !from->is_valid() || batch.empty()) return;
        auto shown = batch.front(); // Guard may have amended the primary hit.
        if (shown.instance != instance.instance || !shown.additional_targets.empty()) return;
        for (auto& mod : shown.target.hit_mods) {
            if (same(mod.owner, struck)) mod.owner = *target;
            else if (same(mod.owner, instance.instigator)) mod.owner = *instigator;
            else if (same(mod.owner, instance.source)) mod.owner = *from;
            else return; // Never forward an unread viewer-specific owner.
        }
        shown.instigator = *instigator;
        shown.source = *from;
        shown.target.component = *target;
        try {
            if (!send_controller_rpc(*source_client, source_client->addr, *source_key,
                    emit::HitConfirmationCodec::kFieldIndex, emit::HitConfirmationCodec::batch({shown})))
                spdlog::warn("[Combat] The hit confirmation for {} could not reach its instigator", label);
            else
                spdlog::info("[Combat] Hit confirmation for {} told to its instigator {}: {} on record {:#x}"
                             " (inst {:#x})", label, *source_key, amount, instance.hit_record, instance.instance);
        } catch (const std::exception& ex) {
            spdlog::warn("[Combat] Instigator confirmation not built: {}", ex.what());
        }
    };
    tell_instigator();
    // A launch is the caster's own business (its client fires the
    // projectile); a hit with a number on it is everyone's who sees it,
    // with the attacker renamed to the body they are shown of it
    // (`RemotePlayers::body_of`) -- this connection's pawn guid is nothing
    // on theirs -- and told only once that body is open there.
    // Hit actor overrides are viewer-specific. Do not replace a
    // Beam's prior recipient or remote healer with the viewing pawn.
    if (seen_on && !launched_from && !records.actor_source && !records.actor_instigator && !records.null_source)
        if (const auto* body = remote_players_.body_of(cs.char_id)) {
            auto shown = instance;
            shown.instigator = *body;
            shown.source = *body;
            tell_hit_watchers(client_key, *seen_on, {shown}, label, body->ObjectId);
        }
}

size_t GameServer::tell_hit_watchers(const std::string& except_key, const aoc::world::NpcCombatant& npc,
                                     const std::vector<aoc::protocol::emit::HitInstance>& hits,
                                     const std::string& label, uint64_t body) {
    namespace emit = aoc::protocol::emit;
    const auto& rule = creature_ai().guards;
    if (!rule.third_party_hits || hits.empty()) return 0;
    const bool wide_boss = npc.world_boss_tuned ||
                           (npc.monster_definition && npc.monster_definition->always_relevant);
    // Retail ThirdPartyHitDistanceOverride on Firebrand Blueprint display/beam hits is 10000 cm.
    const double radius = wide_boss ? std::max(rule.third_party_radius_cm, 10000.0)
                                    : std::max(0.0, rule.third_party_radius_cm);
    const auto field = static_cast<uint32_t>(rule.third_party_field);
    std::optional<emit::BunchWriter> payload;
    size_t told = 0;
    for (auto& [key, viewer] : clients_) {
        if (key == except_key || viewer.bot || viewer.phase < ClientState::CONNECTED || !viewer.position_current) continue;
        if (!watching(viewer, npc)) continue;
        if (body) {
            const auto view = viewer.remote_player_views.find(body);
            if (view == viewer.remote_player_views.end() || !view->second.opened) continue;
        }
        const auto& at = *viewer.position_current;
        const double dx = at[0] - npc.x, dy = at[1] - npc.y, dz = at[2] - npc.z;
        if (dx * dx + dy * dy + dz * dz > radius * radius) continue;
        try {
            if (!payload) payload = emit::HitConfirmationCodec::batch(hits);
            if (send_controller_rpc(viewer, viewer.addr, key, field, *payload)) ++told;
            else spdlog::warn("[Combat] The hit confirmation for {} could not be told to {}", label, key);
        } catch (const std::exception& ex) {
            spdlog::warn("[Combat] The hit confirmation for {} was not built for {}: {}", label, key, ex.what());
            return told;
        }
    }
    if (told)
        spdlog::debug("[Combat] Hit confirmation for {} told to {} watcher(s) within {:.0f} cm (field {})", label,
                      told, radius, field);
    return told;
}

void GameServer::replicate_npc_health(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                          uint64_t actor_guid) {
    namespace emit = aoc::protocol::emit;
    // `watching`, not `npc_observed` + `channel_for`: a GM spawn is open
    // only on the connection that spawned it, and `npc_observed` alone
    // says yes for anything outside the population, so `channel_for`'s
    // fallback to `npc.channel` would send another connection a block
    // for this actor on a channel of theirs that holds something else
    // (npc_attacks.inl, `watching`).
    auto* npc = npc_combat().mutable_find(actor_guid);
    const auto channel = npc ? watching(cs, *npc) : 0;
    if (!npc || !npc->stats_guid || !channel) return;
    if (npc->stat_array_key >= 0x7fffffff) return;
    const uint32_t key = ++npc->stat_array_key;
    // The whole array every time, not a delta: a lost update would
    // otherwise leave the bar wrong until the next hit.
    const std::vector<aoc::wire::StatArrayItem> items{
        {1, aoc::world::kMaxHealthStat, static_cast<float>(npc->max_health)},
        {2, aoc::world::kHealthStat, static_cast<float>(npc->health)}};
    const auto block = emit::CharacterReplicationCodec::stats_component_at(
        items, npc->stats_guid, npc->server_id, npc->randomizer, key, -1);
    const auto before = cs.last_outgoing_reliable_chseq.count(channel)
                      ? cs.last_outgoing_reliable_chseq[channel] : 0xffff;
    if (!send_reliable_blocks(cs, addr, client_key, channel, block)) {
        if (cs.bot)
            spdlog::debug("[Combat] Health of {} could not be sent", npc->id);
        else
            spdlog::warn("[Combat] Health of {} could not be sent", npc->id);
        return;
    }
    // Debug, not info: one line per viewer per hit, written synchronously on the combat thread (live 2026-11-22: the
    // logging of this and the [Event] lines was ~2.5 % of the thread at 186 players).
    spdlog::debug("[Combat] Health of {} sent: {} of {} on ch {} (array key {}, "
                 "reliable seq {} -> {})", npc->id, npc->health, npc->max_health,
                 channel, key, before,
                 cs.last_outgoing_reliable_chseq.count(channel)
                     ? cs.last_outgoing_reliable_chseq[channel] : 0xffff);
}

void GameServer::kill_npc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
              uint64_t actor_guid) {
    namespace emit = aoc::protocol::emit;
    // See `replicate_npc_health`: gate on `watching`, the one rule
    // `for_each_watcher` already uses, not `npc_observed` + `channel_for`.
    const auto* npc = npc_combat().find(actor_guid);
    const auto channel = npc ? watching(cs, *npc) : 0;
    if (!npc || !npc->combat_guid || !channel) return;
    // A corpse that holds loot dies in the same bunch that makes it
    // lootable, as retail's does (mob_loot.inl).
    if (send_corpse_loot(cs, addr, client_key, *npc, channel)) return;
    const auto block = emit::NpcCombatCodec::is_dead(npc->combat_guid, npc->server_id,
                                                     npc->randomizer, true);
    if (!send_reliable_blocks(cs, addr, client_key, channel, block))
        spdlog::warn("[Combat] The death of {} could not be sent", npc->id);
}

int64_t GameServer::kill_experience(const aoc::world::NpcStrike& strike, uint32_t player_level) {
    ensure_stat_design();
    return damage_math().kill_experience(stat_design_.get(), strike, player_level);
}

void GameServer::credit_kill(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                const aoc::world::CharacterSnapshot& state, const aoc::world::NpcStrike& strike, uint64_t killed) {
    // A wagon's death is CaravanService's (`wagon_struck`): it pays no experience, drops no loot and counts for no commission, and the blows dealt to it are nobody's credit.
    if (caravans_.is_wagon(killed)) { damage_ledger_.erase(killed); return; }
    // A ship's hull is no creature either: its sinking charges its striker (sink_ship), and nothing here pays for it.
    if (is_ship_hull(killed)) { damage_ledger_.erase(killed); return; }
    const auto& rule = anticheat_tuning_.kill_credit;
    const auto killer_only = [&] {
        award_kill(cs, addr, client_key, state, kill_experience(strike, state.identity.level), killed);
        damage_ledger_.erase(killed);
    };
    // Replay mode plays the captured stream and decides nothing: the killer, as it always was.
    if (!config_.native_mode || !rule.enabled) return killer_only();
    const auto* creature = npc_combat().find(killed);
    // Tag unit key for `exclusive_tag` (#1514): announced party/raid members aggregate under their group GUID so a
    // grouped fight out-damages a lone outsider, while ungrouped characters compete individually without collisions.
    const auto unit_of = [&](const std::string& character) -> std::string {
        if (party_service_.has_parties()) {
            if (const auto guid = party_service_.group_guid_of(character))
                return "party:" + aoc::protocol::emit::guid_text(*guid);
        }
        return "char:" + character;
    };
    const auto earned = !creature ? std::vector<std::string>{}
        : (rule.exclusive_tag
               ? damage_ledger_.exclusive_credited(killed, creature->max_health, rule.min_share, unit_of)
               : damage_ledger_.credited(killed, creature->max_health, rule.min_share));
    struct Payee {
        ClientState* client;
        std::string key;
        aoc::world::CharacterSnapshot state;
    };
    std::vector<Payee> payees;
    std::vector<Payee> quest_only_payees;
    std::set<std::string> listed;
    const auto credit_now = std::chrono::steady_clock::now();
    // Live clients send ~30-34 pps (connection_teardown.h:145-149); an abrupt drop keeps ClientState alive
    // for 60-300 s, so exclude closing, bootstrapping, or >10 s silent players from kill credit (#1423).
    constexpr auto kActiveCreditTimeout = std::chrono::seconds(10);
    const auto active_for_credit = [&](const ClientState* client) {
        if (!client || client->phase < ClientState::CONNECTED) return false;
        if (client->closed_by_client || client->gm_disconnect_requested) return false;
        if (!client->bot) {
            if (!client->world_bootstrap_complete) return false;
            if (client->last_activity.time_since_epoch().count() != 0 &&
                credit_now - client->last_activity > kActiveCreditTimeout)
                return false;
        }
        return true;
    };
    // A character online and alive, once; client_mu_ is held here (the combat pass).
    // `party_only`: the character earned nothing by damage and is here for its party -- skipped from XP and loot
    // when the creature is far above its level, where the kill experience is a multiple of the killer's
    // (kill_credit.h `party_member_fits`), while still receiving commission/story kill credit (#1399).
    // Characters who earned it by damage are exempt.
    const auto list = [&](const std::string& character, bool party_only) {
        if (!listed.insert(character).second) return;
        const auto key = caster_of(character);
        auto* client = key ? clients_.find(*key) : nullptr;
        if (!active_for_credit(client)) return;
        auto snapshot = character_states_.snapshot(*key);
        if (!snapshot || snapshot->dead) return;
        if (party_only && !aoc::combat::party_member_fits(strike.level, snapshot->identity.level,
                                                          static_cast<int32_t>(rule.party_level_gap))) {
            quest_only_payees.push_back({client, *key, std::move(*snapshot)});
            return;
        }
        payees.push_back({client, *key, std::move(*snapshot)});
    };
    const auto expand_parties = [&](const std::vector<std::string>& source) {
        if (!creature || !party_service_.has_parties()) return;
        for (const auto& character : source) {
            const auto party = party_service_.member_ids(character);
            if (!party) continue;
            for (const auto& member : *party) {
                if (listed.count(member)) continue;
                const auto member_key = caster_of(member);
                const auto* member_client = member_key ? clients_.find(*member_key) : nullptr;
                if (!active_for_credit(member_client) || !member_client->position_current) continue;
                const auto& at = *member_client->position_current;
                if (std::hypot(creature->x - at[0], creature->y - at[1]) > rule.party_radius_cm) continue;
                list(member, true);
            }
        }
    };
    for (const auto& character : earned) list(character, false);
    size_t earners = payees.size();
    // Their parties, near the creature: the party that fought it shares what it killed.
    expand_parties(earned);
    if (payees.empty()) {
        // Nobody recorded: the killer, as before. The killer is the only one who earned it (a solo player whose field or damage-over-time finished the
        // creature after they died): the killer, as before -- nobody else's share is being taken. Somebody ELSE earned it and none of them can be paid
        // (offline, dead): nobody -- the last blow must not take what its owner left behind (#63).
        if (earned.empty() || std::all_of(earned.begin(), earned.end(), [&](const std::string& character) { return character == cs.char_id; }))
            return killer_only();
        // Only the top damager's fallback slot (under min_share) went unpaid: the top attacker (or tag unit) who can be paid takes it, so a dead top damager does not
        // leave the living attackers of a raid with nothing (#572). A share holder who cannot be paid still leaves nobody paid (#63).
        const auto payable = [&](const std::string& character) {
            const auto key = caster_of(character);
            const auto* client = key ? clients_.find(*key) : nullptr;
            if (!active_for_credit(client)) return false;
            const auto snapshot = character_states_.snapshot(*key);
            return snapshot && !snapshot->dead;
        };
        if (creature) {
            const auto fallback = rule.exclusive_tag
                ? damage_ledger_.exclusive_payable_fallback(killed, creature->max_health, rule.min_share, unit_of, payable)
                : damage_ledger_.payable_fallback(killed, creature->max_health, rule.min_share, payable);
            if (!fallback.empty()) {
                quest_only_payees.clear();
                listed.clear();
                for (const auto& character : fallback) list(character, false);
                earners = payees.size();
                if (rule.exclusive_tag) expand_parties(fallback);
            }
        }
    }
    if (payees.empty()) {
        spdlog::info("[Combat] {}'s kill of {} pays nobody: {} character(s) earned it and none is online and alive", state.identity.name,
                     creature ? creature->id : fmt::format("{:#x}", killed), earned.size());
        damage_ledger_.erase(killed);
        return;
    }
    if (payees.size() > 1 || payees.front().key != client_key)
        spdlog::info("[Combat] {}'s kill of {} is credited to {} character(s) ({} by damage, {} by party), not to {} alone",
                     state.identity.name, creature ? creature->id : fmt::format("{:#x}", killed), payees.size(), earners,
                     payees.size() - earners, state.identity.name);
    if (party_service_.has_parties()) {
        std::vector<std::string> payee_ids;
        payee_ids.reserve(payees.size());
        for (const auto& payee : payees) payee_ids.push_back(payee.state.identity.id);
        if (const size_t loot_owner = party_service_.next_loot_payee(payees.front().state.identity.id, payee_ids);
            loot_owner > 0 && loot_owner < payees.size())
            std::rotate(payees.begin(), payees.begin() + static_cast<std::ptrdiff_t>(loot_owner),
                        payees.begin() + static_cast<std::ptrdiff_t>(loot_owner) + 1);
    }
    // A party's kill: the corpse the owner's kill rolls keeps who of the owner's party shares it, the owner first, for the
    // group Need / Greed / Pass (mob_loot.inl drop_mob_loot; docs/mob-drops.md "Party loot"). Off with AOC_PARTY_LOOT_ROLLS_OFF.
    if (payees.size() > 1 && party_loot_rolls_on()) {
        if (const auto party = party_service_.member_ids(payees.front().state.identity.id)) {
            std::vector<std::string> sharing;
            for (const auto& payee : payees)
                if (std::find(party->begin(), party->end(), payee.state.identity.id) != party->end())
                    sharing.push_back(payee.state.identity.id);
            if (sharing.size() > 1) kill_party_[killed] = std::move(sharing);
        }
    }
    // A kill is one reward, shared across all credited payees (grouped or not, #1302, #1380): grouped payees scale the
    // base reward by retail `PartyExperienceMultCurve` (CacheDB `FLevelingTypeDefRecord` `Adventuring`, #1419) for the
    // count of credited payees in their announced party (1.0 when ungrouped/solo), then divide by total credited payees,
    // rounded down with a floor of 1 when positive (0 when the curve is 0, e.g. 9+). Weapons earn the same. Node XP is
    // shared by all the credited payees too, with its own curve (award_kill, kill_credit.h party_node_share).
    // A grouped payee under the highest level among its group's payees also takes retail's `ExperienceLevelDisparityMultCurve` at the gap
    // (the same record; 1.0 up to 5 levels, 0.8 .. 0.2 at 6 .. 9, nothing from 10; #1838): a low character carried by a high party is
    // no longer paid the creature's level bonus in full. That the curve's input is this gap is INFERRED (docs/anticheat.md section 9); the
    // live rate party_disparity scales the cut (live_rates.h disparity_share).
    const auto payee_count = std::max<int64_t>(1, static_cast<int64_t>(payees.size()));
    for (size_t i = 0; i < payees.size(); ++i) {
        auto& payee = payees[i];
        int64_t same_group_count = 1;
        uint32_t group_highest = payee.state.identity.level;
        if (party_service_.has_parties() && party_service_.in_party(payee.state.identity.id)) {
            same_group_count = 0;
            for (const auto& other : payees)
                if (other.state.identity.id == payee.state.identity.id
                    || party_service_.same_group(payee.state.identity.id, other.state.identity.id)) {
                    ++same_group_count;
                    group_highest = std::max(group_highest, other.state.identity.level);
                }
        }
        const double group_mult = same_group_count > 1
            ? leveling_catalog().party_experience_multiplier(same_group_count)
                  * aoc::live_rates::disparity_share(leveling_catalog().level_disparity_multiplier(
                        static_cast<int64_t>(group_highest) - static_cast<int64_t>(payee.state.identity.level)))
            : 1.0;
        const auto experience = aoc::combat::party_experience_share(
            kill_experience(strike, payee.state.identity.level), payee_count, group_mult);
        // The first is the loot's owner (the party's round-robin turn, or the top damager online when solo), and every one has the quest credit.
        // Every payee earns its share of the kill's node experience, so the node is paid Loot_PartyMult(n) x one kill,
        // never n x (owner decisions 2026-11-25 and 2026-12-05, #1803).
        award_kill(*payee.client, payee.client->addr, payee.key, payee.state, experience, killed, /*roll_loot=*/i == 0,
                   /*count_kill=*/true, /*node_payees=*/payee_count);
    }
    kill_party_.erase(killed);
    for (auto& qp : quest_only_payees) {
        award_kill(*qp.client, qp.client->addr, qp.key, qp.state, /*experience=*/0, killed, /*roll_loot=*/false,
                   /*count_kill=*/true, /*node_payees=*/0);
    }
    damage_ledger_.erase(killed);
}

void GameServer::award_kill(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                const aoc::world::CharacterSnapshot& state, int64_t experience, uint64_t killed,
                bool roll_loot, bool count_kill, int64_t node_payees) {
    if (caravans_.is_wagon(killed)) return;   // a wagon pays nothing, whichever road killed it (credit_kill's own guard; the pet's blow comes here directly)
    if (is_ship_hull(killed)) return;          // nor does a ship's hull (docs/boats.md 4.15)
    const bool in_raid = party_service_.in_raid(state.identity.id);
    if (in_raid) experience = 0;   // #1304: raids grant no kill experience (Adventuring, weapon mastery, or node kill XP)
    if (telemetry_.on(aoc::telemetry::Family::Combat)) telemetry_kill(cs, state, experience, killed, roll_loot, count_kill);
    // The kill counts toward the killer's commissions whose target sets
    // placed the creature (docs/crafting.md C5c, commissions.inl), what
    // ever it is worth. Nothing it does may take this path down.
    if (count_kill) {
        // And toward a world event's Kill objective, when the creature is one of a run's: handed over with its death
        // (dynamic_events.inl, note_dynamic_event_deaths).
        note_dynamic_event_credit(client_key, killed);
        try {
            credit_commission_kill(cs, client_key, state, killed);
        } catch (const std::exception& failure) {
            spdlog::warn("[Commission] {}'s kill of {:#x} could not be credited: {}", state.identity.name,
                         killed, failure.what());
        }
        // And toward the Destinies' kill tasks, an elite creature (EliteRank above 0) for the ones that ask for it (features/destinies).
        const auto* slain = npc_combat().find(killed);
        destinies_.on_event(client_key, aoc::destinies::event::kill(slain && slain->elite_rank > 0));
        // And toward the node whose zone the creature stands in (none in no node's zone; owner decision 2026-12-05, so every
        // payee of one kill, wherever it stands, pays the same node): Base_Kill_Node_Activity, 34 x the
        // creature's reward multiplier (NodeXpRules::kill_amount, config/nodes.json; docs/node-growth.md "Sources built"). Native
        // mode only -- the replay plays the captured stream, whose own PlayerNodeExperience lines it already carries. A kill of
        // `node_payees` credited payees pays this one its share, Loot_PartyMult(n) x the kill / n (kill_credit.h
        // party_node_share; the curve's use here is inferred, docs/node-growth.md), and its own callout says so: solo the
        // whole kill. earn_node_experience and the callout apply AOC_NODE_XP_RATE themselves.
        if (config_.native_mode && slain) {
            if (!in_raid && node_payees > 0) {
                ensure_stat_design();
                if (stat_design_) {
                    const auto multiplier = damage_math().reward_multiplier(
                        *stat_design_, slain->archetype, slain->level, slain->elite_rank, slain->monster_definition.get(),
                        slain->rare_spawn);
                    const auto* party_curve = node_payees > 1 ? stat_design_->curve_named("Loot_PartyMult") : nullptr;
                    const auto amount = clamp_node_xp(aoc::combat::party_node_share(
                        node_xp_for_kill(multiplier, client_key), node_payees,
                        party_curve ? party_curve->evaluate(static_cast<float>(node_payees)) : 1.0));
                    const auto node = zone_node_at(slain->x, slain->y, slain->z);
                    if (earn_node_experience(node, amount))
                        send_node_experience_callout(cs, client_key, story_node_name(node), amount);
                }
            }
            // CorruptionReductionOnKillNPC (GameStatProfile 0x636A8AD25678, docs/pvp-corruption.md:210-212):
            // Every credited non-raid payee earning kill XP works off held Corruption (or held Blight when clean),
            // independent of `node_payees`.
            if (!in_raid && experience > 0) {
                const auto held_pvp = pvp_flags_.held(state.identity.id);
                if (held_pvp.corruption > 0.0f ||
                    (held_pvp.blight > 0.0f && aoc::balance::corruption_blight_decay_enabled())) {
                    ensure_stat_design();
                    if (stat_design_) {
                        const auto multiplier = damage_math().reward_multiplier(
                            *stat_design_, slain->archetype, slain->level, slain->elite_rank, slain->monster_definition.get(),
                            slain->rare_spawn);
                        const float level_delta = aoc::world::NpcStatCatalog::experience_decay(
                            *stat_design_, static_cast<uint32_t>(slain->level), state.identity.level);
                        const float reduction = aoc::pvp::corruption_rules::reduction_on_kill_npc(
                            static_cast<float>(multiplier), 1.0f, level_delta);
                        if (reduction > 0.0f) {
                            if (held_pvp.corruption > 0.0f)
                                pvp_flags_.reduced_by_npc_kill(client_key, state.identity.id, state.identity.name, reduction);
                            else
                                pvp_flags_.decay_blight_by_npc_kill(client_key, state.identity.id, state.identity.name, reduction);
                        }
                    }
                }
            }
        }
        // And toward its story quests' Kill objectives, and a Collect
        // objective's quest drops (story_quests.inl).
        try {
            credit_story_kill(cs, client_key, state, killed);
        } catch (const std::exception& failure) {
            spdlog::warn("[Quest] {}'s kill of {:#x} could not be credited: {}", state.identity.name, killed,
                         failure.what());
        }
        // A credited character who did not roll the corpse (the loot owner did) is rolled the creature's quest-item
        // tables their own Collect objectives want (mob_loot.inl; #452). Ahead of settle_quest_drops below,
        // which gives what it leaves in pending_quest_drops_ to this character; the corpse's roll was this kill's
        // first award_kill, so its entry is taken and erased already.
        if (killed && !roll_loot) {
            try {
                roll_party_quest_loot(cs, state, killed);
            } catch (const std::exception& failure) {
                spdlog::warn("[Quest] {}'s party quest loot from {:#x} could not be rolled: {}", state.identity.name,
                             killed, failure.what());
            }
        }
    }
    // And it drops what the creature's own tables roll, for its killer
    // (mob_loot.inl). The death goes out a pass later (`flush_deaths`),
    // with the loot on the corpse.
    if (killed) {
        if (roll_loot) {
            try {
                drop_mob_loot(client_key, state, killed);
            } catch (const std::exception& failure) {
                spdlog::warn("[Loot] {}'s kill of {:#x} could not roll its loot: {}", state.identity.name,
                             killed, failure.what());
            }
        }
        // Its story-quest drops that no corpse took, into the bags
        // (story_quests.inl).
        if (count_kill) {
            try {
                settle_quest_drops(cs, client_key, state, killed);
            } catch (const std::exception& failure) {
                spdlog::warn("[Quest] {}'s quest drops from {:#x} could not be given: {}", state.identity.name,
                             killed, failure.what());
            }
        }
    }
    if (experience <= 0) return;
    // A kill lands on the combat thread, the keepalive or the receive
    // path, none of which has a try above it. `add_experience` can throw
    // for a class outside the eight rules know (world_state.cpp) or for
    // a database that has just gone away (CharacterStore::save_experience);
    // either used to reach std::terminate and take the whole server down
    // for every connection (docs/open-defects.md). `mutate` already
    // leaves the character exactly as it was when the save fails, so the
    // only thing missing here was catching what it throws.
    // Adventuring's share is x its XPMultiplier (an Adventuring XP scroll's
    // buff, world/adventuring_experience.h); the weapon's below is the kill's
    // own amount.
    int64_t adventuring = experience;
    try {
        character_states_.add_experience(state.identity.id, experience, &adventuring);
        if (telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.xp(state.identity.id, aoc::telemetry::XpSource::Kill, {}, 0, experience, adventuring, killed);
        if (adventuring != experience)
            spdlog::info("[Combat] {} earns {} Adventuring experience: the kill's {} x its XPMultiplier",
                         state.identity.name, adventuring, experience);
    } catch (const std::exception& failure) {
        spdlog::warn("[Combat] {} cannot be paid {} experience: {}", state.identity.name,
                    experience, failure.what());
        // The adventuring write is the only one that can fail here:
        // set_leveling_experience below never touches Postgres (mutate
        // only calls save_experience when the adventuring total itself
        // changes), so a lost kill's weapon experience should not be
        // lost with it.
    }
    // Both sets' weapons earn the kill's whole experience, drawn or not: every retail kill's ExperienceFastMap
    // delta raises two Weapon_* types by the Adventuring amount (docs/experience-progress.md "Both weapon sets").
    // Each set's weapon by `drawn_weapon`'s rule -- an empty set yields to the other -- and a type paid once.
    std::vector<std::string> lines;
    if (cs.equipped_known) {
        using aoc::abilities::AbilityLoadout;
        const AbilityLoadout loadout(ability_catalog(), &weapon_attack_catalog());
        AbilityLoadout::Character worn;
        worn.primary_weapon = cs.equipped_primary;
        worn.ranged_weapon = cs.equipped_ranged;
        for (const bool ranged : {false, true}) {
            worn.ranged_drawn = ranged;
            if (const auto* weapon = loadout.drawn_weapon(worn)) lines.push_back(weapon->skill_line_name);
        }
    } else if (!cs.weapon_skill_line.empty()) {
        lines.push_back(cs.weapon_skill_line);
    }
    std::vector<uint64_t> paid;
    for (const auto& line : lines) {
        const auto* tree = skill_tree_catalog().find(line);
        if (!tree || !tree->leveling_type ||
            std::find(paid.begin(), paid.end(), tree->leveling_type) != paid.end())
            continue;
        paid.push_back(tree->leveling_type);
        // Additive against the store's own current total, not `state`'s: two
        // kills due in the same `drain_pending_hits` pass share one stale
        // snapshot (taken once at the top of that drain), and writing
        // `before + experience` from it would let the second kill's write
        // erase the first kill's credit.
        int64_t weapon_paid = experience;  // x a custom item's multiplier (Character::custom_xp_multiplier)
        character_states_.add_leveling_experience(state.identity.id, tree->leveling_type, experience, &weapon_paid);
        if (telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.xp(state.identity.id, aoc::telemetry::XpSource::Kill, {}, tree->leveling_type, experience, weapon_paid, killed);
        spdlog::info("[Combat] {} earns {} experience, adventuring and {}", state.identity.name, weapon_paid, line);
    }
    (void)addr; (void)client_key; // the heartbeat stores and reconciles what changed
}
