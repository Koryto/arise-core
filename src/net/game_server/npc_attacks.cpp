// Out-of-line GameServer members split from npc_attacks.inl (#35 phase B).
#include <algorithm>
#include <random>
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "config/dev_settings.h"
#include "features/combat/data/brace_redirect.h"
#include "features/world_bosses/data/firebrand_kit.h"
#include "features/live_rates/data/balance_settings.h"
#include "world/npc_turn.h"
#include "world/npc_lunge.h"
#include "world/pet_kit.h"
#include "abilities/npc_swing_cycle.h"
#include "abilities/npc_hit_volume.h"
#include "abilities/npc_hit_volume_policy.h"
#include "abilities/npc_projectile_aim_policy.h"
#include "abilities/npc_chase_goal_resolver.h"
#include "abilities/npc_landing_range_policy.h"
#include "abilities/npc_sight_policy.h"
#include "abilities/npc_swing_motion_policy.h"
#include "abilities/npc_heal_landing_policy.h"
#include "abilities/npc_volume_scale_policy.h"
#include "abilities/npc_tail_branch.h"
#include "features/combat/data/creature_zone_lifecycle_policy.h"
#include "features/combat/data/npc_silence_policy.h"
#include "world/npc_perception.h"
#include "world/lingering_zone_placement.h"
#include "world/npc_spawn_grants.h"
#include "util/random_hex.h"

#include <algorithm>

namespace {
/// #1790 ("auto-attacks pull mobs through floors"): one line, under a tag Loki keeps, when a creature takes hate from
/// a player on another storey (`on_other_storey`) whom it cannot see, naming the road the hate came by -- a hit's
/// record, a threat term, a linked pull, a notice. The [Combat] lines that would say it are quiet. `sees` is asked
/// last, so the trace is paid only for such a player.
void say_unseen_hate(const aoc::world::NpcCombatant& npc, const std::string& key, const ClientState* cs,
                     std::string_view path, const std::function<bool(const aoc::world::Contender&)>& sees) {
    if (!cs || !cs->position_current) return;
    const auto& at = *cs->position_current;
    const double own_floor = npc.z - aoc::world::standing_height_of(npc.monster_definition);
    const double their_floor = at[2] - aoc::world::kPlayerStandingHeightCm;
    if (!aoc::world::on_other_storey(own_floor, their_floor)) return;
    aoc::world::Contender who{aoc::world::hate_connection(key), at[0], at[1], at[2], true};
    if (sees(who)) return;
    spdlog::info("[Aggro] {} takes hate from {} through {}: {:+.0f} cm floor to floor, {:.1f} m flat, out of its sight",
                 npc.id, key, path, their_floor - own_floor, std::hypot(at[0] - npc.x, at[1] - npc.y) / 100.0);
}

/// Applies one self-targeted montage effect record onto `actor` (`tail_effect_owed`
/// and `NpcSwing::montage_effects`). When `override_duration_s > 0`, an
/// `AoCAnimNotifyState_Effect` span bounds the effect's lifetime even when the
/// underlying `EffectRecord` sets `infinite_duration` (e.g. `BanditCaptain_Block_Effect`).
std::pair<aoc::world::HoldResult, double> hold_npc_montage_effect(
    aoc::world::NpcCombatWorld& npc_combat, uint64_t actor, const aoc::abilities::EffectRecord& rec,
    double override_duration_s = 0.0) {
    const auto effect_now = aoc::world::EffectClock::now();
    aoc::world::StatusEffect effect;
    effect.name = rec.name;
    effect.record = rec.id;
    effect.instigator = aoc::world::npc_owner_key(actor);
    effect.applied = effect_now;
    effect.tags = rec.tags;
    effect.category = rec.category;
    effect.persists_through_death = rec.persists_through_death;
    effect.stacks = 1;
    double seconds = 0.0;
    bool infinite = rec.infinite_duration;
    if (override_duration_s > 0.0 && std::isfinite(override_duration_s)) {
        seconds = override_duration_s;
        infinite = false;
        effect.expires = effect_now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                          std::chrono::duration<double>(seconds));
    } else if (!rec.infinite_duration && !rec.duration.empty()) {
        try {
            size_t consumed = 0;
            const double parsed = std::stod(rec.duration, &consumed);
            if (consumed == rec.duration.size() && std::isfinite(parsed) && parsed > 0.0) {
                seconds = parsed;
                effect.expires = effect_now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                                  std::chrono::duration<double>(seconds));
            }
        } catch (const std::exception&) {
        }
    }
    aoc::world::StackOrder order;
    order.count = 1;
    order.infinite = infinite;
    order.compare_source = rec.stack.compare_source;
    order.global_limit = rec.stack.global_limit;
    order.extended_maximum = rec.stack.extended_maximum;
    order.limit_stacks_from_instigator = rec.stack.limit_stacks_from_instigator;
    order.instigator_stack_limit = rec.stack.instigator_stack_limit;
    order.group = rec.stack.group;
    if (rec.stack.rule.find("StackInPlace") != std::string::npos) {
        order.rule = aoc::world::StackRule::StackInPlace;
        if (!rec.stack.in_place_limit.empty()) {
            try {
                order.in_place_limit = std::stoi(rec.stack.in_place_limit);
            } catch (const std::exception&) {
            }
        }
    }
    return {npc_combat.hold_effect(actor, std::move(effect), order), seconds};
}
}  // namespace

// Included inside GameServer (net/game_server/game_server.h). Creatures
// fighting back: who they are angry at, what they swing and when, and what
// the client is told about it (docs/abilities.md, "Creatures that fight
// back").
//
// The other half of game_server_combat.inl, which is how a player's use
// becomes damage: this is a creature's. It keeps to the same arrangement --
// still GameServer's code, still reaching its members -- and sits beside
// monster_population.inl, which stands the creatures up in the first place.
//
// It is the one creature brain. The playtest branch had its own
// (net/monster_minds.inl over world/npc_brain.h: notice, chase, leash, a
// swing every two seconds for one point of health, never lethal), and when
// develop was merged into playtest (2026-09-27) this engine was kept and that
// one retired -- this one deals the creature's own damage, keeps a hate map,
// honours Guard, kills, confirms its hits, asks relationships and stealth,
// and leashes from where the fight began. What the playtest brain did that
// this did not came across as parts of this one: its live-tuned notice,
// leash and give-up limits (world/npc_aggro.h), a taunt that moves the target
// (`taunt_npc`), archers and casters that shoot from their range with the
// blow landing after the flight (`NpcAttackCatalog::rotation_with_shots`), every player's client
// loading those shots (`with_monster_records`), timid wildlife that does not
// fight, the Summoner's pet defending its owner from a blow (`pet_defends`),
// and, in npc_movement.inl, the faster walk home, the step back and the turn
// to face. At the second merge (2026-10-01) develop's own snare pace, leash
// and its reset on arrival (which heals) replaced the playtest versions of
// the same things; a give-up that empties the map leashes now.


/// What each creature swings (abilities/npc_attack_catalog.h). Read once,
/// from beside the Blueprints it keys on; a missing file leaves it empty,
/// which means nothing attacks and is the state this server was in until
/// this was written.
const aoc::abilities::NpcAttackCatalog& GameServer::npc_attacks() {
    if (npc_attacks_loaded_) return npc_attacks_;
    npc_attacks_loaded_ = true;
    const auto path = aoc::util::resolve_runtime_directory("config/monsters") / "npc-attacks.json";
    npc_attacks_ = aoc::abilities::NpcAttackCatalog::load(path);
    if (!npc_attacks_.problem().empty())
        spdlog::warn("[Combat] {} was not read whole: {}", path.string(), npc_attacks_.problem());
    // Then what each class's StateTree uses, for the lineages the file
    // does not name (NpcAttackCatalog::for_lineage). The catalogs are
    // what `add_rotations` resolves a class's rotation against, to know
    // whether closing what its own gates shut still leaves it something
    // to swing (`NpcAttackCatalog::rotation`) -- the same ones
    // `npc_rotation` below asks for a creature's own swing.
    // One problem() serves both files, so only a new one is the trees'.
    const auto trees = config_.design_directory / "npc-rotations.json";
    const auto before = npc_attacks_.problem();
    const auto from_trees = npc_attacks_.add_rotations(trees, ability_catalog(), effect_records(),
                                                        timing_catalog(), cast_sections(), &targeting_catalog(),
                                                        &ability_hits(), npc_resolve_rules(false));
    if (npc_attacks_.problem() != before)
        spdlog::warn("[Combat] {} was not read whole: {}", trees.string(), npc_attacks_.problem());
    if (npc_attacks_.empty())
        spdlog::info("[Combat] No creature attacks read from {} or {}: nothing in this world fights back",
                     path.string(), trees.string());
    else
        spdlog::info("[Combat] {} creature attacks read from {}, and {} classes' from their StateTrees ({})",
                     npc_attacks_.size(), path.string(), from_trees, trees.string());
    // A class whose own gates close the only ability that ever landed a
    // blow keeps its whole, ungated rotation instead of standing mute --
    // said once here, by name, rather than left to be noticed as a
    // silence. A shot counts as a blow (`NpcAttackCatalog::lands_a_blow`):
    // the projectiles this server does model (`NpcAttackCatalog::rotation_with_shots`) no longer
    // close a class out, so the Highwayman archer keeps its gated bow and
    // the healer its Divine Shot rather than the Airstrike and the Withered
    // Maw their own gates shut (bug #2, 2026-10-09).
    if (const auto closed_out = npc_attacks_.closed_out()) {
        std::string names;
        for (const auto& class_path : npc_attacks_.closed_out_classes()) {
            const auto dot = class_path.rfind('.');
            if (!names.empty()) names += ", ";
            names += dot == std::string::npos ? class_path : class_path.substr(dot + 1);
        }
        spdlog::info("[Combat] {} of {}'s classes keep their ungated rotation because their own gates would"
                     " close the only ability they ever land a blow with: {}", closed_out, trees.string(),
                     names);
    }
    return npc_attacks_;
}


/// What every creature swing is resolved by (`abilities::NpcResolveRules`;
/// round 2, stage 2), from config/creature-ai.json: hit windows land
/// (`attacks.hit_windows`), a hit that only applies effects or lands on
/// the creature is a landing (`creature_effects.on_hit`, `.self`). A swing
/// that deals no damage at all -- a roar, a buff -- only for a StateTree
/// plan's option (`for_options`), whose tree holds it back
/// (`abilities::build_class_plan`): a legacy rotation cycles its swings and
/// would throw a roar every other swing.
aoc::abilities::NpcResolveRules GameServer::npc_resolve_rules(bool for_options) const {
    return aoc::abilities::npc_resolve_rules(creature_ai(), for_options);
}


/// Each class's StateTree combat plan and the aggro level curve
/// (world/creature_ai_records.h, docs/creature-ai.md "Per-creature
/// plans"). Read once, from the design directory; a missing or
/// unreadable file leaves it empty, and every creature keeps the legacy
/// rotation, chase and leash it had before the file existed.
const aoc::world::CreatureAiRecords& GameServer::creature_ai_records() {
    if (creature_ai_records_loaded_) return creature_ai_records_;
    creature_ai_records_loaded_ = true;
    const auto path = config_.design_directory / "creature-ai-records.json";
    creature_ai_records_ = aoc::world::CreatureAiRecords::load(path);
    if (creature_ai_records_.empty()) {
        spdlog::warn("[Combat] No creature AI records read from {} ({}): every creature keeps its legacy "
                     "rotation, chase and leash", path.string(), creature_ai_records_.problem());
        return creature_ai_records_;
    }
    if (!creature_ai_records_.problem().empty())
        spdlog::warn("[Combat] {} was not read whole: {}", path.string(), creature_ai_records_.problem());
    spdlog::info("[Combat] Creature AI records: {} classes, {} plans, {} options dropped ({})",
                 creature_ai_records_.classes(), creature_ai_records_.plans(), creature_ai_records_.dropped(),
                 path.string());
    return creature_ai_records_;
}


/// The population placement a world creature stands on now (a reroll
/// changes it), or null for a roster, GM or plot creature.
const aoc::world::NpcPlacement* GameServer::npc_population_placement(uint64_t actor) const {
    const auto it = population_actors_.find(actor);
    return it == population_actors_.end() ? nullptr : &it->second.placement;
}


/// The AggroRadius its spawn gives a creature in place of its class's
/// (NpcPlacement::aggro_radius_override_cm, its population asset's or its
/// instance's; design/population-placements.json), with
/// `notice.spawn_override` on; nothing for one whose spawn gives none or
/// that stands on no spawn at all, or whose 0 its switch or its region's
/// listing ignores (`ignores_zero_spawn_override`).
std::optional<double> GameServer::npc_spawn_aggro_radius(const aoc::world::NpcCombatant& npc) const {
    const auto& rule = creature_ai().notice;
    if (!rule.spawn_override) return std::nullopt;
    const auto* placement = npc_population_placement(npc.actor_guid);
    if (!placement || !placement->aggro_radius_override_cm) return std::nullopt;
    if (aoc::world::ignores_zero_spawn_override(rule.ignore_zero_spawn_override, rule.ignore_zero_override_regions,
                                                placement->region) &&
        *placement->aggro_radius_override_cm <= 0.0)
        return std::nullopt;
    return placement->aggro_radius_override_cm;
}

std::optional<double> GameServer::npc_spawn_leash_radius(const aoc::world::NpcCombatant& npc) const {
    const auto& rule = creature_ai().leash;
    const auto* placement = npc_population_placement(npc.actor_guid);
    return aoc::world::resolve_spawn_leash_radius_cm(
        placement ? placement->leash_radius_override_cm : std::nullopt,
        rule.spawn_override, rule.min_spawn_override_cm);
}

void GameServer::apply_npc_spawn_effects(uint64_t actor) {
    const auto* npc = npc_combat_.find(actor);
    if (!npc || !npc->alive() || !npc->monster_definition) return;
    for (const auto& entry : npc->monster_definition->intelligence.on_spawn_effects)
        hold_npc_self_effect(actor, {entry.effect_id, {}, static_cast<int>(std::max<uint32_t>(1, entry.stacks)), false},
                             {});
    // The tree's own spawn ApplyEffect rolls (W43, `NpcCombatPlan::spawn_grants`): seeded by the actor and its spawn
    // count, so a spawn's draws are fixed. An effect already held is not granted again (and does not move the later
    // draws). Not behind AOC_TREE_SELF_EFFECTS_OFF: that switch is for W37/W42's `spawn_effects` below.
    if (const auto* plan = creature_ai_records().plan_for(npc->monster_definition->inheritance);
        plan && !plan->spawn_grants.empty()) {
        const int level = std::max(1, npc->level);
        const auto count_it = npc_spawn_counts_.find(actor);
        // splitmix64's finalizer: adjacent actors and counts do not correlate.
        const uint64_t seed = aoc::util::splitmix64(
            actor + (count_it == npc_spawn_counts_.end() ? 0 : static_cast<uint64_t>(count_it->second)) *
                        0x9E3779B97F4A7C15ull);
        std::mt19937 rng(static_cast<uint32_t>(seed ^ (seed >> 32)));
        std::uniform_real_distribution<double> unit(0.0, 1.0);
        const auto holds = [&](uint64_t id) {
            const auto* now_npc = npc_combat_.find(actor);
            return now_npc && std::any_of(now_npc->status.effects.begin(), now_npc->status.effects.end(),
                                          [&](const auto& e) { return e.record == id; });
        };
        for (const auto& granted : aoc::world::roll_spawn_grants(*plan, level, [&] { return unit(rng); }, holds))
            hold_npc_self_effect(
                actor, {granted.effect_id, {}, static_cast<int>(std::max<uint32_t>(1, granted.stacks)), false}, {});
    }
    // StateTree spawn effects (W37/W42, `NpcCombatPlan::spawn_effects`): Skla'Risha's 9-stack Caliche Carapace, etc.
    if (aoc::config::dev_settings::flag("AOC_TREE_SELF_EFFECTS_OFF")) return;
    if (const auto* plan = npc_plan(*npc))
        for (const auto& self : plan->spawn_effects) hold_npc_self_effect(actor, self, "its spawn");
}

void GameServer::hold_npc_self_effect(uint64_t actor, const aoc::world::NpcPlanSelfEffect& self, const std::string& why) {
    const auto* npc = npc_combat_.find(actor);
    if (!npc || !npc->alive()) return;
    const auto now = aoc::world::EffectClock::now();
    const auto& records = effect_records();
    const auto* rec = records.find_by_id(self.effect_id);
    if (!rec) return;
    if (self.remove) {
        std::vector<aoc::world::StatusEffect> standing;
        for (const auto& on : npc->status.effects)
            if (!on.removed && on.record == self.effect_id) standing.push_back(on);
        for (const auto& on : standing) effects().take_off(actor, on, now);
        if (!why.empty() && !standing.empty())
            spdlog::info("[Combat] {} loses {} ({})", npc->id, rec->name, why);
        return;
    }
    const auto owner = aoc::world::npc_owner_key(actor);
    aoc::world::StatusEffect effect;
    effect.name = rec->name;
    effect.record = rec->id;
    effect.instigator = owner;
    effect.applied = now;
    effect.tags = rec->tags;
    effect.category = rec->category;
    effect.persists_through_death = rec->persists_through_death;
    effect.stacks = std::max(1, self.stacks);
    double seconds = 0.0;
    if (!rec->infinite_duration && !rec->duration.empty()) {
        try {
            size_t consumed = 0;
            const double parsed = std::stod(rec->duration, &consumed);
            if (consumed == rec->duration.size() && std::isfinite(parsed) && parsed > 0.0) {
                seconds = parsed;
                effect.expires = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                           std::chrono::duration<double>(seconds));
            }
        } catch (const std::exception&) {
        }
    }
    // Stack by the record's own rule: StackInPlace lands its stacks on one entry held to the global limit
    // (`EffectEngine::placed_stacks`), e.g. Skla'Risha's 9-stack Caliche Carapace.
    const auto held =
        npc_combat_.hold_effect(actor, std::move(effect), aoc::net::EffectEngine::placed_stacks(*rec, self.stacks));
    if (creature_adds_) creature_adds_->apply_direct_effect(actor, actor, rec->id, std::chrono::steady_clock::now());
    if ((!rec->hidden() || rec->has_fx()) && !clients_.empty())
        for (const auto& shown : held.added) show_npc_effect(actor, shown, seconds);
    if (!why.empty() && (!held.added.empty() || !held.changed.empty()))
        spdlog::info("[Combat] {} puts {} x{} on itself ({})", npc->id, rec->name, std::max(1, self.stacks), why);
}

void GameServer::clear_target_locks_on(uint64_t actor) {
    for (auto& [key, cs] : clients_) {
        if (cs.phase < ClientState::CONNECTED) continue;
        if (cs.active_target.is_valid() && cs.active_target.ObjectId == actor) {
            cs.active_target = {};
            remote_players_.target_changed(clients_, cs.char_id, cs.active_target, pawn_reference(key).object_id);
        }
        if (cs.defensive_target.is_valid() && cs.defensive_target.ObjectId == actor) {
            cs.defensive_target = {};
        }
    }
}

void GameServer::set_npc_targetability(uint64_t actor, bool invulnerable, bool not_targetable) {
    auto* npc = npc_combat_.mutable_find(actor);
    if (!npc) return;
    npc_combat_.set_targetability(actor, invulnerable, not_targetable);
    if (npc->combat_guid) {
        const auto block = aoc::protocol::emit::CombatInfoCodec::creature_targetability(
            npc->combat_guid, npc->server_id, npc->randomizer, !npc->alive(), invulnerable, not_targetable);
        for (auto& [key, cs] : clients_) {
            const auto channel = watching(cs, *npc);
            if (!channel) continue;
            send_reliable_blocks(cs, cs.addr, key, channel, block);
        }
    }
    if (not_targetable) clear_target_locks_on(actor);
}


/// A creature's adjusted aggro radius (world/npc_perception.h,
/// `notice_radius_cm`; docs/creature-ai.md, "Notice"): its AggroRadius --
/// its spawn's own where its population data overrides the class's
/// (`notice.spawn_override`, `base_aggro_radius_cm`), as retail's
/// ApplyPopulationRecordData writes it (protocol-ref, SEEN) --
/// times its level curve at its perception level, held to `notice.cap_cm`
/// when that is set. Computed once per spawn, as retail computes
/// AdjustedAggroRadius once when its character first resolves
/// (protocol-ref, SEEN), and kept until it dies, stands up again or is
/// rerolled (`forget_creature_ai`) -- or until its level is no longer the
/// one it was computed at, when it is computed again at the new one
/// (`NpcNoticeRadii`; retail would keep the old one).
///
/// The perception level is its population set's own level range where the
/// set overrides one (`notice.use_set_level`): retail's level roll reads
/// the set's min/maxLevelOverride before the instance's own range
/// (protocol-ref, SEEN), and this server keeps the level it already rolls
/// for health, damage and rank, so it rolls the set's range for the curve
/// alone, once per spawn, seeded by actor and spawn count. Else its own
/// level. A curve the records do not carry is a scale of one, said once.
const aoc::world::NpcNoticeRadius& GameServer::npc_notice_radius(const aoc::world::NpcCombatant& npc,
                                                     const aoc::world::NpcIntelligence& temper) {
    return npc_adjusted_aggro_.get(npc.actor_guid, npc.level, [&] {
        const auto& rule = creature_ai().notice;
        const auto* placement = npc_population_placement(npc.actor_guid);
        aoc::world::NpcNoticeRadius found;
        found.level = std::max(1, npc.level);
        if (rule.use_set_level && placement && placement->perception_level_range) {
            auto [low, high] = *placement->perception_level_range;
            if (high < low) std::swap(low, high);
            const uint64_t seed = npc.actor_guid ^ static_cast<uint64_t>(npc_spawn_counts_[npc.actor_guid]);
            std::mt19937 roll(static_cast<uint32_t>(seed ^ (seed >> 32)));
            found.level = std::max(1, std::uniform_int_distribution<int32_t>(low, high)(roll));
            found.set_level = true;
        }
        std::span<const aoc::stats::RichKey> curve;
        if (rule.level_curve && !temper.level_curve_path.empty()) {
            if (const auto* keys = creature_ai_records().curve(temper.level_curve_path)) {
                curve = *keys;
                found.curve = true;
            } else if (missing_aggro_curves_.insert(temper.level_curve_path).second) {
                spdlog::warn("[Combat] No aggro level curve {} in the creature AI records: creatures that name "
                             "it notice at their AggroRadius as written", temper.level_curve_path);
            }
        }
        const auto spawn = placement ? placement->aggro_radius_override_cm : std::nullopt;
        // The same answer for the radius and for the notice line: its 0 is ignored by the global switch or by the
        // listing of its region (OURS, `notice.ignore_zero_override_regions`).
        const bool ignore_zero = placement && aoc::world::ignores_zero_spawn_override(
                                                  rule.ignore_zero_spawn_override, rule.ignore_zero_override_regions,
                                                  placement->region);
        const bool spawn_used = rule.spawn_override && spawn.has_value() && !(ignore_zero && *spawn <= 0.0);
        found.spawn = spawn_used;
        found.asset = spawn_used && placement->aggro_radius_from_asset;
        found.radius_cm = aoc::world::notice_radius_cm(
            aoc::world::base_aggro_radius_cm(temper, spawn, rule.spawn_override, ignore_zero), curve, found.level,
            rule.cap_cm);
        return found;
    });
}


/// The StateTree plan a creature fights by (abilities/npc_attack_plan.h;
/// docs/creature-ai.md, "Attacks"), or null for the legacy rotation,
/// chase and leash: `attacks.tree_plans` off, a class with no plan, a plan
/// none of whose options resolve into a swing, or one that is refused
/// (`plan_unsound`). The class's own copy (`npc_class_plan`): the tree's
/// plan with any legacy timer it keeps.
const aoc::world::NpcCombatPlan* GameServer::npc_plan(const aoc::world::NpcCombatant& npc) {
    if (!creature_ai().attacks.tree_plans || !npc.monster_definition) return nullptr;
    const auto* entry = npc_class_plan(*npc.monster_definition);
    return entry ? &entry->plan : nullptr;
}


/// The swings of the plan `npc_plan` gives the same class, by option.
const aoc::abilities::NpcPlannedRotation* GameServer::npc_plan_rotation(const aoc::world::MonsterDefinition& definition) {
    const auto* entry = npc_class_plan(definition);
    return entry ? &entry->planned : nullptr;
}


const GameServer::NpcClassPlan* GameServer::npc_class_plan(const aoc::world::MonsterDefinition& definition) {
    auto it = npc_class_plans_.find(definition.class_path);
    if (it == npc_class_plans_.end())
        it = npc_class_plans_.emplace(definition.class_path, build_class_plan(definition)).first;
    return it->second.usable ? &it->second : nullptr;
}


/// The plan a creature of this class fights by, as `npc_plan` asks it --
/// null with `attacks.tree_plans` off -- but of the class alone, for what
/// `!spawnmonster` says before any creature of it stands.
const GameServer::NpcClassPlan* GameServer::npc_fought_plan(const aoc::world::MonsterDefinition& definition) {
    return creature_ai().attacks.tree_plans ? npc_class_plan(definition) : nullptr;
}


bool GameServer::commander_kits_on() const { return dynamic_events_ && dynamic_events_->config().harbinger_commander_kits; }

bool GameServer::commander_wardens_on() const { return commander_kits_on() && dynamic_events_->config().harbinger_wardens; }

const aoc::abilities::CommanderKitCatalog& GameServer::commander_kits() {
    if (commander_kits_loaded_) return commander_kits_;
    commander_kits_loaded_ = true;
    const auto path = aoc::util::resolve_runtime_directory("config/monsters") / "npc-attacks.json";
    commander_kits_ = aoc::abilities::CommanderKitCatalog::load(path);
    // A kit is a class plan, and `npc_plan` asks none with config/creature-ai.json attacks.tree_plans off: the switch
    // on with it off fights by no kit, said as a warning.
    const bool tree_plans = creature_ai().attacks.tree_plans;
    const auto note = aoc::abilities::kit_switch_note(commander_kits_on(), tree_plans);
    if (!commander_kits_.problem().empty())
        spdlog::warn("[Combat] {}: {}; every Harbinger commander keeps its legacy rotation", path.string(),
                     commander_kits_.problem());
    else if (commander_kits_on() && !aoc::abilities::kits_fought(commander_kits_on(), tree_plans))
        spdlog::warn("[Combat] {} Harbinger commander kits read from {} (config/world-events.json "
                     "harbinger_commander_kits {})", commander_kits_.kits().size(), path.string(), note);
    else
        spdlog::info("[Combat] {} Harbinger commander kits read from {} (config/world-events.json "
                     "harbinger_commander_kits {})", commander_kits_.kits().size(), path.string(), note);
    return commander_kits_;
}

void GameServer::say_kit_approximation(const std::string& line) {
    if (kit_approximations_said_.insert(line).second) spdlog::info("[Combat] {}", line);
}

void GameServer::say_kit(const aoc::world::NpcCombatant& npc, const std::string& commander, const aoc::world::NpcKitState& kit,
             std::chrono::steady_clock::time_point now) {
    spdlog::info("[Combat] {} ({}) commander kit: {}", npc.id, commander, aoc::abilities::describe_kit(kit, now));
}

void GameServer::clear_commander_essence(aoc::world::NpcCombatant& npc, const aoc::world::NpcKitRules& rules, const char* why) {
    const int stacks = aoc::abilities::kit_essence_to_clear(rules, &npc.status.effects, aoc::world::EffectClock::now());
    if (stacks <= 0) return;
    spdlog::info("[Combat] {} ({}) takes {} stack(s) of Abundant Essence off itself: {}", npc.id, rules.commander,
                 stacks, why);
    aoc::abilities::NpcSwing none;   // the tree's own task, not an ability's
    aoc::abilities::NpcSwingLanding landing;
    landing.hit_id = rules.essence_clear_hit_id;
    landing.kind = aoc::abilities::NpcLandingKind::Self;
    apply_creature_hit_on_self(npc, none, landing);
}

void GameServer::serve_commander_summon(const aoc::world::NpcCombatant& npc, aoc::world::NpcFight& fight,
                            const aoc::world::NpcKitRules& rules) {
    const int count = fight.kit.summon_owed;
    fight.kit.summon_owed = 0;
    if (count <= 0 || !dynamic_events_) return;
    aoc::dynamic_events::EventSummon what;
    what.class_path = rules.warden_class;
    const auto dot = what.class_path.rfind('.');
    what.class_name = dot == std::string::npos ? what.class_path : what.class_path.substr(dot + 1);
    what.level = npc.level;
    try {
        const auto definition = monster_spawns_.catalog(config_.monster_blueprints).find(what.class_path);
        what.blueprint = definition && definition->class_path == what.class_path;
        if (what.blueprint) what.display_name = definition->display_name;
    } catch (const std::exception&) {
        what.blueprint = false;   // the stand says why it cannot
    }
    std::vector<aoc::dynamic_events::EventSpot> spots;
    for (const auto& spot : aoc::abilities::warden_spots(rules, count, npc.x, npc.y, npc.z, npc_facing(npc)))
        spots.push_back({{spot.x_cm, spot.y_cm, spot.z_cm}, spot.yaw_deg});
    spdlog::info("[Combat] {} ({}) summons {} Void Warden(s) of {}", npc.id, rules.commander, count, what.class_name);
    dynamic_events_->summon(npc.id, what, spots, aoc::abilities::warden_approximations(rules));
}

void GameServer::retire_commander_wardens(const aoc::world::NpcCombatant& npc, const aoc::world::NpcKitRules& rules,
                              const char* why) {
    if (!rules.wardens || !dynamic_events_ || !dynamic_events_->summoned(npc.id)) return;
    dynamic_events_->retire_summoned(npc.id, why);
}

GameServer::NpcClassPlan GameServer::build_kit_class_plan(const aoc::world::MonsterDefinition& definition,
                                  const aoc::abilities::CommanderKit& kit) {
    NpcClassPlan built;
    const auto& ai = creature_ai();
    const double radii = aoc::world::reach_radii_cm(definition.body_radius_cm);
    const aoc::abilities::ClassPlanData data{npc_attacks(),    ability_catalog(),   effect_records(),
                                             timing_catalog(), cast_sections(),     targeting_catalog(),
                                             ability_hits()};
    // Each ability on its own (no legacy rotation: the commanders' is the shared stand-in), a shot through
    // `npc_shot` so its speed is kept.
    const auto inputs = aoc::abilities::class_plan_inputs(
        definition.class_path, nullptr, radii, data, npc_resolve_rules(true), ai.attacks.motion_only, false,
        [this](const aoc::abilities::NpcAttack& attack, const std::string& name, std::string& why) {
            return npc_shot(attack, name, why);
        });
    auto made = aoc::abilities::build_kit_plan(kit, creature_ai_records().plan_for(definition.inheritance), inputs,
                                               data, commander_kits().foreign(kit), false, commander_wardens_on());
    const auto dot = definition.class_path.rfind('.');
    const auto name = dot == std::string::npos ? definition.class_path : definition.class_path.substr(dot + 1);
    if (!made.fought_by()) {
        spdlog::warn("[Combat] {} does not fight by its commander kit: {}", name,
                     made.refused.empty() ? std::string("none of its roles swings") : made.refused);
        return built;
    }
    std::string names;
    size_t swinging = 0;
    for (size_t role = 0; role < made.plan.options.size(); ++role)
        if (made.planned.swings[role]) {
            ++swinging;
            names += fmt::format("{}{} {}", names.empty() ? "" : ", ",
                                 aoc::abilities::kit_role_key(static_cast<aoc::abilities::KitRole>(role)),
                                 made.plan.options[role].ability);
        }
    std::string motions;
    for (const auto& one : made.motions) motions += (motions.empty() ? "" : ", ") + one;
    spdlog::info("[Combat] {} fights by its commander kit ({}, {} of {} roles: {}){}{}", name, kit.rules.commander,
                 swinging, made.plan.options.size(), names,
                 motions.empty() ? std::string() : fmt::format("; {} only play their montage", motions),
                 made.planned.unresolved.empty()
                     ? std::string()
                     : fmt::format("; {} do not resolve", made.planned.unresolved.size()));
    for (const auto& why : made.planned.unresolved)
        spdlog::warn("[Combat] {}'s commander kit leaves a role out: {}", name, why);
    for (const auto& line : made.approximations) say_kit_approximation(line);
    // What the kit leaves out of the tree, whatever resolved (docs/harbinger/commander-kits.md, "Approximations").
    for (const auto& line : aoc::abilities::kit_approximations(kit.rules, made.plan.kit->wardens))
        say_kit_approximation(line);
    built.plan = std::move(made.plan);
    built.planned = std::move(made.planned);
    built.usable = true;
    return built;
}

int GameServer::firebrand_zones_within(const aoc::world::NpcCombatant& npc, double range_cm,
                                       bool flame_patches_only) const {
    constexpr const char* kFlamePatch = "ElderDragon_Fire_FlamePatch_LingeringEffect";
    int count = 0;
    const auto now = aoc::world::ZoneClock::now();
    for (const auto& zone : lingering_zones_.all()) {
        if (zone.owner() != npc.id || zone.expired(now)) continue;
        if (flame_patches_only && zone.record().name != kFlamePatch) continue;
        const double dx = zone.x() - npc.x, dy = zone.y() - npc.y, dz = zone.z() - npc.z;
        if (std::sqrt(dx * dx + dy * dy + dz * dz) < range_cm) ++count;
    }
    return count;
}

GameServer::NpcClassPlan GameServer::build_firebrand_class_plan(const aoc::world::MonsterDefinition& definition) {
    NpcClassPlan built;
    const auto& ai = creature_ai();
    const double radii = aoc::world::reach_radii_cm(definition.body_radius_cm);
    const aoc::abilities::ClassPlanData data{npc_attacks(),    ability_catalog(),   effect_records(),
                                             timing_catalog(), cast_sections(),     targeting_catalog(),
                                             ability_hits()};
    const auto inputs = aoc::abilities::class_plan_inputs(
        definition.class_path, nullptr, radii, data, npc_resolve_rules(true), ai.attacks.motion_only, false,
        [this](const aoc::abilities::NpcAttack& attack, const std::string& name, std::string& why) {
            return npc_shot(attack, name, why);
        });
    auto made = aoc::world_bosses::build_firebrand_plan(creature_ai_records().plan_for(definition.inheritance), inputs, data);
    if (!made.fought_by()) {
        spdlog::warn("[Combat] Firebrand does not fight by its kit: none of its roles swings");
        return built;
    }
    std::string names;
    size_t swinging = 0;
    for (size_t role = 0; role < made.plan.options.size(); ++role)
        if (made.planned.swings[role]) {
            ++swinging;
            names += (names.empty() ? "" : ", ") + made.plan.options[role].ability;
        }
    std::string motions;
    for (const auto& one : made.motions) motions += (motions.empty() ? "" : ", ") + one;
    spdlog::info("[Combat] Firebrand fights by its kit ({} of {} roles: {}){}", swinging, made.plan.options.size(), names,
                 motions.empty() ? std::string() : fmt::format("; {} only play their montage", motions));
    for (const auto& why : made.planned.unresolved) spdlog::warn("[Combat] Firebrand's kit leaves a role out: {}", why);
    built.plan = std::move(made.plan);
    built.planned = std::move(made.planned);
    built.usable = true;
    return built;
}

GameServer::NpcClassPlan GameServer::build_class_plan(const aoc::world::MonsterDefinition& definition) {
    // Firebrand fights by its own StateTree kit (`features/world_bosses/data/firebrand_kit.h`).
    if (std::find(definition.inheritance.begin(), definition.inheritance.end(), aoc::world_bosses::kFirebrandClass) !=
        definition.inheritance.end()) {
        auto from_kit = build_firebrand_class_plan(definition);
        if (from_kit.usable) return from_kit;
    }
    // A Harbinger commander, with `harbinger_commander_kits` on, fights by its own kit.
    if (commander_kits_on())
        if (const auto* kit = commander_kits().for_lineage(definition.inheritance)) {
            auto from_kit = build_kit_class_plan(definition, *kit);
            if (from_kit.usable) return from_kit;
        }
    NpcClassPlan built;
    const auto* tree_plan = creature_ai_records().plan_for(definition.inheritance);
    if (!tree_plan) return built;
    const auto& ai = creature_ai();
    const auto& plan = *tree_plan;
    const auto* legacy_attack = npc_attacks().for_lineage(definition.inheritance);
    const auto* legacy = legacy_attack ? npc_rotation(definition) : nullptr;
    const double radii = aoc::world::reach_radii_cm(definition.body_radius_cm);
    const aoc::abilities::ClassPlanData data{npc_attacks(),    ability_catalog(),   effect_records(),
                                             timing_catalog(), cast_sections(),     targeting_catalog(),
                                             ability_hits(),   &lingering_catalog()};
    // The server's shot keeps its projectile's speed (`npc_shot`).
    auto inputs = aoc::abilities::class_plan_inputs(
        definition.class_path, legacy, radii, data, npc_resolve_rules(true), ai.attacks.motion_only,
        ai.attacks.legacy_timers,
        [this](const aoc::abilities::NpcAttack& attack, const std::string& name, std::string& why) {
            return npc_shot(attack, name, why);
        });
    if (!ai.attacks.refuse_stuck_stances) inputs.stuck = nullptr;
    auto made = aoc::abilities::build_class_plan(plan, inputs);
    const auto dot = definition.class_path.rfind('.');
    const auto name = dot == std::string::npos ? definition.class_path : definition.class_path.substr(dot + 1);
    for (const auto& one : made.kept) {
        const auto& dropped = plan.unmodelled[one.drop];
        // Its own readable distance where its tree says one, else its
        // legacy swing's reach (`keep_legacy_timers`).
        const double within = dropped.partial && dropped.partial->within_cm ? *dropped.partial->within_cm
                                                                            : one.reach_edge_cm;
        spdlog::info("[Combat] {} keeps {} on its legacy timer {} ({:.1f} s, within {:.0f} cm edge to edge): "
                     "its tree gates it on what this server does not read ({})", name, dropped.ability, one.task,
                     one.threshold_s, within, dropped.why);
    }
    std::string names, motions;
    size_t swinging = 0;
    for (size_t index = 0; index < made.plan.options.size(); ++index)
        if (made.planned.swings[index]) {
            ++swinging;
            if (!names.empty()) names += ", ";
            names += made.plan.options[index].ability;
        }
    for (const auto& one : made.motions) motions += (motions.empty() ? "" : ", ") + one;
    // Fought by, or the legacy rotation kept (`ClassPlan::fought_by`, which
    // test_npc_attack_plan asks of a plan none of whose options swings).
    built.usable = made.fought_by(ai.attacks.refuse_unsound);
    if (!made.planned.any()) {
        spdlog::info("[Combat] {} keeps its legacy rotation: none of its StateTree plan {}'s {} options "
                     "swings", name, plan.id, plan.options.size());
    } else if (!built.usable) {
        spdlog::warn("[Combat] {} keeps its legacy rotation: its StateTree plan {} is refused, {}", name, plan.id,
                     made.unsound);
    } else {
        spdlog::info("[Combat] {} fights by its StateTree plan {} ({} of {} options swing: {}){}{}", name,
                     plan.id, swinging, made.plan.options.size(), names,
                     motions.empty() ? std::string() : fmt::format("; {} only plays its montage", motions),
                     made.planned.unresolved.empty()
                         ? std::string()
                         : fmt::format("; {} do not", made.planned.unresolved.size()));
    }
    for (const auto& why : made.planned.unresolved)
        spdlog::debug("[Combat] {}'s plan leaves an option out: {}", name, why);
    // Its look before the fight (#1829): every ability it uses resolved as a plan option's is.
    if (made.plan.alert && made.plan.alert->runnable && built.usable) {
        std::string missing;
        for (const auto& state : made.plan.alert->states)
            for (const auto& task : state.tasks) {
                if (task.kind != aoc::world::NpcAlertTask::Kind::UseAbility) continue;
                aoc::world::NpcPlanOption option;
                option.ability = task.ability;
                option.ability_id = task.ability_id;
                option.state = state.name;
                std::string why;
                // A rear-up fires no hit: it only plays its montage (`resolve_motion`), as a plan's motion does.
                auto swing = inputs.resolve ? inputs.resolve(option, why) : std::nullopt;
                if (!swing && inputs.motion) swing = inputs.motion(task.ability);
                if (swing)
                    built.alert_swings.emplace(task.ability_id, std::move(*swing));
                else
                    missing += (missing.empty() ? "" : ", ") + task.ability + (why.empty() ? "" : " (" + why + ")");
            }
        built.alert = missing.empty();
        if (built.alert)
            spdlog::info("[Combat] {} looks before it fights: {} ({} states)", name, made.plan.alert->state,
                         made.plan.alert->states.size());
        else
            spdlog::info("[Combat] {} fights at once: its look before the fight uses {}, which no swing plays", name,
                         missing);
    }
    built.plan = std::move(made.plan);
    built.planned = std::move(made.planned);
    return built;
}


/// What a class casts as it dies (`aoc::abilities::death_swings`: the Mycellette's and Mycokid's
/// SporeRelease, the scorpion's DeathExplosion), resolved once and kept, like a plan.
const aoc::abilities::NpcDeathSwings& GameServer::npc_death_swings(const aoc::world::MonsterDefinition& definition) {
    auto it = npc_death_swings_.find(definition.class_path);
    if (it != npc_death_swings_.end()) return it->second;
    aoc::abilities::NpcDeathSwings made;
    if (const auto* plan = creature_ai_records().plan_for(definition.inheritance)) {
        const aoc::abilities::ClassPlanData data{npc_attacks(),    ability_catalog(),   effect_records(),
                                                 timing_catalog(), cast_sections(),     targeting_catalog(),
                                                 ability_hits()};
        made = aoc::abilities::death_swings(*plan, definition.class_path, data, npc_resolve_rules(true));
        for (const auto& swing : made.swings)
            spdlog::info("[Combat] {} bursts with {} when it dies", definition.class_path, swing.ability);
        for (const auto& why : made.why) spdlog::debug("[Combat] {}'s death leaves out {}", definition.class_path, why);
    }
    return npc_death_swings_.emplace(definition.class_path, std::move(made)).first->second;
}


/// A creature dies and bursts: each of its class's death swings (`npc_death_swings`) is cast now, at the spot it
/// died, and its landings are put on the clock (`npc_death_bursts_`): `land_due_death_bursts` lets each fall at its
/// own montage notify, as `tick_npc_attacks` does an ordinary swing's -- the Mycellette's Spore Explosion lands at
/// Mycellion_Kid_SporeRelease's hit notify, 3.05 s after the death (design/ability-gates.json), while the client
/// plays the blow-up; landing it at the death drew the cloud twice (#1711). Called by `queue_npc_death`, once per
/// death (`NpcCombatant::death_burst_fell`, which a respawn clears).
void GameServer::land_npc_death_burst(uint64_t actor) {
    auto* const npc = npc_combat_.mutable_find(actor);
    if (!npc || !npc->monster_definition || npc->dummy || npc->death_burst_fell) return;
    // Tumok's Totem Tree Mushrooms (`CyclopsShaman_TotemTreeMushroom_C`): when killed by players
    // (not stomped by Tumok), fire `CyclopsShamanMushroom_DeathHeal_Hit` (0x5429e3dd256a0000) to
    // place the 300 cm, 10 s healing pool (`CyclopsShamanMushroom_DeathHeal_LingeringEffect`).
    constexpr const char* kMushroomClass =
        "/Game/DesignAssets/Population/NPC/Monster/Plantoid/Mycellion/CyclopsShaman_TotemTreeMushroom.CyclopsShaman_TotemTreeMushroom_C";
    if (npc->monster_definition->class_path == kMushroomClass ||
        npc->archetype == "CyclopsShaman_TotemTreeMushroom") {
        const auto* fight = npc_aggro_.find(actor);
        const bool stomped = fight && fight->flags.count("StompedByCyclops") && fight->flags.at("StompedByCyclops") != 0;
        npc->death_burst_fell = true;
        if (!stomped) {
            aoc::abilities::NpcSwing death_heal;
            death_heal.ability = "CyclopsShamanMushroom_DeathHeal";
            death_heal.ability_id = 0x5429e41c79520004ULL;
            aoc::abilities::NpcSwingLanding landing;
            landing.hit_id = 0x5429e3dd256a0000ULL;
            landing.kind = aoc::abilities::NpcLandingKind::Self;
            leave_creature_zones(*npc, death_heal, landing, 0, {npc->x, npc->y, npc->z}, {},
                                 aoc::world::standing_height_of(npc->monster_definition));
        }
        return;
    }
    const auto& burst = npc_death_swings(*npc->monster_definition);
    if (burst.swings.empty()) return;
    npc->death_burst_fell = true;
    // The cast first, once per swing and to everyone watching, before any landing: the client plays the
    // burst's montage from this use, and the poison it puts on a player is a landing of the same swing
    // (the same order `tick_npc_attacks` keeps: `announce_npc_attack`, then the timed landings). Without
    // it the effect lands with no visible cast. It is the creature's own spot it is announced at, a
    // burst having no target to aim at.
    {
        aoc::world::Contender spot;
        spot.x_cm = npc->x;
        spot.y_cm = npc->y;
        spot.z_cm = npc->z;
        for (const auto& swing : burst.swings) announce_npc_attack(*npc, swing, spot, 0.0);
    }
    npc_death_bursts_[actor] = NpcDeathBurst{std::chrono::steady_clock::now(), std::nullopt};
}


/// The death bursts due (`land_npc_death_burst` put them on the clock), from `tick_npc_attacks`: each landing falls
/// once, when its montage time since the death has passed, on whoever stands in its volume then.
void GameServer::land_due_death_bursts(std::chrono::steady_clock::time_point now) {
    if (npc_death_bursts_.empty()) return;
    // The actors are taken first: a reaction to a landing (a Reflect) may kill another creature, whose own burst then
    // joins the map mid-walk.
    std::vector<uint64_t> due;
    due.reserve(npc_death_bursts_.size());
    for (const auto& entry : npc_death_bursts_) due.push_back(entry.first);
    for (const auto actor : due) {
        const auto pending = npc_death_bursts_.find(actor);
        if (pending == npc_death_bursts_.end()) continue;
        auto* const npc = npc_combat_.mutable_find(actor);
        // Gone, or on its feet again (a respawn inside the burst's montage): what is left of it is not cast.
        if (!npc || !npc->monster_definition || npc->health > 0) {
            npc_death_bursts_.erase(pending);
            continue;
        }
        const auto& burst = npc_death_swings(*npc->monster_definition);
        const double since = std::chrono::duration<double>(now - pending->second.cast_at).count();
        const auto before = pending->second.fallen_through;
        const auto falls_now = [&](double at) { return at <= since && (!before || at > *before); };
        const auto npc_floor = npc_reach_floor(*npc);
        const double reach_slack = npc_reach_slack_cm(*npc);
        const double reach_slack_up = npc_reach_slack_up_cm(*npc);
        const double yaw = npc_facing(*npc);
        const double scale = aoc::abilities::NpcVolumeScalePolicy::effective_volume_scale(
            config_.combat.melee_reach_scale,
            npc->monster_definition ? npc->monster_definition->scale : 1.0);
        bool fell = false, left = false;
        std::vector<std::string> struck;
        for (const auto& swing : burst.swings)
            for (const auto& landing : swing.landings) {
                if (landing.kind == aoc::abilities::NpcLandingKind::Self) continue;
                if (landing.at > since) left = true;
                if (falls_now(landing.at)) fell = true;
            }
        if (fell) {
            for (auto& [key, cs] : clients_) {
                if (cs.phase < ClientState::CONNECTED || !cs.position_current) continue;
                const auto who = contender_of(cs, key, now);
                if (!who.alive) continue;
                const double dz = aoc::world::NpcAggro::reach_dz_cm(npc_floor, who, reach_slack, reach_slack_up);
                for (const auto& swing : burst.swings) {
                    for (size_t index = 0; index < swing.landings.size(); ++index) {
                        const auto& landing = swing.landings[index];
                        if (landing.kind == aoc::abilities::NpcLandingKind::Self || !falls_now(landing.at)) continue;
                        const bool inside =
                            landing.volumes.empty()
                                ? aoc::world::NpcAggro::within_reach_3d(npc->x, npc->y, npc_floor, swing.reach_cm, who,
                                                                        reach_slack, reach_slack_up)
                                : aoc::abilities::in_volumes(landing.volumes, who.x_cm - npc->x, who.y_cm - npc->y, dz,
                                                             yaw, aoc::world::kPlayerCapsuleRadiusCm, scale);
                        if (!inside) continue;
                        land_npc_attack(*npc, swing, landing, index, key);
                        struck.push_back(key);
                    }
                }
            }
            spdlog::info("[Combat] {} bursts as it dies: {} struck, {:.2f} s after its death", npc->id, struck.size(),
                         since);
        }
        // `land_npc_attack` may have put another death's burst on the map: look this entry up again.
        if (const auto still = npc_death_bursts_.find(actor); still != npc_death_bursts_.end()) {
            if (left) still->second.fallen_through = since;
            else npc_death_bursts_.erase(still);
        }
    }
}


/// A creature's LeashDistance as its fight is held to it: the class's
/// own, under `leash.cap_cm` when that is set, or the playtest brain's
/// 6000 cm with `leash.class_distance` off (`NpcAggro::limited`).
double GameServer::npc_leash_distance_cm(const aoc::world::NpcCombatant& npc) const {
    if (!npc.monster_definition) return 0.0;
    const auto& rule = creature_ai().leash;
    const double cap = rule.class_distance ? rule.cap_cm : aoc::world::NpcAggro::kLeashLimitCm;
    double leash = npc_spawn_leash_radius(npc).value_or(npc.monster_definition->intelligence.leash_distance_cm);
    if (leash > 0 && cap > 0) leash = std::min(leash, cap);
    return leash;
}


/// A creature's own capsule radius, for an edge-to-edge distance.
double GameServer::npc_body_radius(const aoc::world::NpcCombatant& npc) {
    if (npc.body_radius_cm > 0) return npc.body_radius_cm;
    return npc.monster_definition ? npc.monster_definition->body_radius_cm : aoc::world::kDefaultNpcBodyRadiusCm;
}


/// What a hit puts on the struck creature's hate map.
///
/// `ThreatToTarget` (design/stat-formulas.json) is `base * mult + add`
/// with base the health the hit took off, add zero, and mult the
/// instigator's own `ThreatGeneration` -- except for a weapon combo,
/// which the record pins at 1.0 outright:
///
///     var mult = 1.0;
///     if(!HitHasTag(GetHitEvent(), "ability.weaponcombo")) {
///         set mult = GetStat(GetInstigator(), ThreatGeneration);
///     }
///
/// A sheet that carries no `ThreatGeneration` gives one, which is what
/// the stat's own base comes to for a character with no threat rating
/// (`1 + rating / 1000`) -- so an unread stat and a read one agree here,
/// and neither is invented.
///
/// Retail's `AddHate` takes a third number, Healing, between these two;
/// a hit puts nothing in it -- heals do, through `heal_threat`
/// (`NpcAggro::add_healing`).
///
/// No grudge is kept when nothing fights back. With no attack catalog --
/// the file missing, or of a `schema_version` this does not read --
/// `tick_npc_attacks` returns before it looks at a hate map at all, so a
/// grudge put here would never be let go: every creature a player ever
/// hit would keep a fight on the map for the life of the process. Only
/// the respawn path forgets one outside the tick, and the loader
/// refusing a whole file on its `schema_version` made the empty catalog
/// easy to reach -- bump the config and it happened (review of !23).
void GameServer::blame(uint64_t actor, const std::string& owner_key, int32_t damage, uint64_t hit_record) {
    if (owner_key.empty()) return;
    // Who dealt what, for the kill's credit (features/combat/data/kill_credit.h, `credit_kill`). Before every early return below: a
    // training dummy, a leashing creature and a world without an attack catalog keep no grudge, but the damage was still dealt. The
    // creature was at full health before this hit when what it has left plus the hit is its maximum.
    if (damage > 0) {
        // A pet strikes under its own hate key (`pet:<owner>`); the damage is its owner's, so the kill pays the owner (#917).
        const auto payer = aoc::world::pet_hate_owner(owner_key).value_or(owner_key);
        const auto* dealer = clients_.find(payer);
        const auto* struck = npc_combat_.find(actor);
        damage_ledger_.add(actor, dealer && !dealer->char_id.empty() ? dealer->char_id : payer, damage,
                           struck && struck->health + damage >= struck->max_health);
        // A ship's hull: who struck it, for its sinking and the owner's harm (docs/boats.md 4.15).
        if (is_ship_hull(actor)) note_ship_blow(actor, payer, damage);
    }
    const auto* record = hit_record ? effect_records().hit_by_id(hit_record) : nullptr;
    // A blow that took nothing still counts when its hit carries threat of
    // its own -- Tank_Taunt_Hit's 2 x MaxHealth, Tank_Grapple_Hit's
    // CharacterLevel x 100 (docs/game/threat.md 4) -- and only then: a
    // control-only hit starts no fight, as in retail (`carries_own_threat`).
    const bool threat_data = record && aoc::world::threat::carries_own_threat(*record);
    if (damage <= 0 && !threat_data) return;
    // Retail's `Threat` equation for this hit (world/threat_rules.h):
    // Base (the health taken) x Multiplier (the striker's ThreatGeneration,
    // 2.0 on a Tank's sheet; 1.0 on a weapon combo hit) + Additive, each
    // term replaced or merged by the hit's own `InputTerms` -- or the hit's
    // whole-value override where retail has one.
    const auto state = character_states_.snapshot(owner_key);
    // Pet hits use their own sheet and terms on their own hate row. Reading
    // the owner's sheet here turned the Guardian's authored x10 into x1.
    std::optional<aoc::world::EffectUse> pet_use;
    if (const auto owner = aoc::world::pet_hate_owner(owner_key))
        if (const auto* client = clients_.find(*owner); client && client->active_pet)
            pet_use = pet_effect_use(client->active_pet->actor.ObjectId);
    const auto stat = [&](uint64_t id) -> std::optional<double> {
        if (pet_use && pet_use->caster_stat) {
            const auto value = pet_use->caster_stat(id);
            return value ? std::optional<double>(*value) : std::nullopt;
        }
        if (!state) return std::nullopt;
        const auto it = std::find_if(state->sheet_stats.begin(), state->sheet_stats.end(),
                                     [id](const auto& value) { return value.stat_id == id; });
        if (it != state->sheet_stats.end()) return it->value;
        const auto hit = std::find_if(state->hidden_combat_stats.begin(), state->hidden_combat_stats.end(),
                                      [id](const auto& value) { return value.stat_id == id; });
        if (hit != state->hidden_combat_stats.end()) return hit->value;
        return std::nullopt;
    };
    const bool weapon_combo = record && std::find(record->tags.begin(), record->tags.end(),
                                                  "ability.weaponcombo") != record->tags.end();
    const auto mult = aoc::world::threat::threat_generation_or_default(stat(aoc::world::kThreatGenerationStat));
    std::vector<aoc::world::threat::BoundTerm> terms;
    if (record && pet_use) {
        const auto now = aoc::world::EffectClock::now();
        for (const auto& term : record->input_terms) {
            const auto which = aoc::world::threat::term_of(term.term_id);
            if (!which || (term.optional && !effects().passes(term.filter, actor, now, record->name, &*pet_use))) continue;
            if (const auto value = effects().number_of(term.value, actor, now, record->name, &*pet_use))
                terms.push_back({*which, aoc::world::threat::merge_of(term.merge), *value});
        }
    } else if (record) {
        terms = effects().threat_terms(owner_key, state, *record, actor);
    }
    double amount = 0;
    if (const auto whole = record ? aoc::world::threat::whole_override(record->name, false,
                                                           stat(aoc::world::kMagicalPowerStat).value_or(0))
                                  : std::nullopt)
        amount = *whole;
    else
        amount = aoc::world::threat::damage_threat(std::max(damage, 0), mult, weapon_combo,
                                       terms);
    // Stamped with when it landed, so a player who keeps hitting a
    // creature is never given up on (`NpcAggro::give_up`). With
    // `targeting.soft_claim` a positive amount takes develop's
    // max(damage, threat), as `NpcAggro::hit_threat` does,
    // and is all the map sorts on; a negative one comes off as it is.
    const auto dealt = static_cast<float>(std::max(damage, 0));
    const auto threat_amount = static_cast<float>(amount);
    // A hit that took no health and gives no threat (Ranger Thorns' 0,
    // Bard_Misdirection_Recursive's negative override) starts nothing: it
    // only takes threat off a row the creature already holds. Through
    // `add_hate` it would make a row and, on an empty map, the target.
    // Nor is it a hand in the fight: Misdirection reaches every enemy within
    // 20 m of the Bard, so counting it would make the Bard a dynamic event
    // contributor and send an assisting pet at creatures it never fought.
    const bool sheds_only = dealt <= 0 && threat_amount <= 0;
    if (!sheds_only && dynamic_events_ && !dynamic_event_actor_ids_.empty()) {
        if (const auto event_actor = dynamic_event_actor_ids_.find(actor);
            event_actor != dynamic_event_actor_ids_.end()) {
            const auto payer = aoc::world::pet_hate_owner(owner_key).value_or(owner_key);
            dynamic_events_->note_contribution(event_actor->second, payer);
        }
    }
    // Assist stance: the pet joins whatever its owner hits (a dummy too).
    if (!sheds_only) pet_assists(owner_key, actor);
    // A training dummy (`!spawn dummy`) keeps no grudge, so it never
    // chases or swings; every blow on it is one line instead.
    if (const auto* npc = npc_combat_.find(actor); npc && npc->dummy) {
        if (damage <= 0) return;
        spdlog::info("[Dummy] {} took {} from {} ({}), {} left", npc->id, damage,
                     character_states_.name_of(owner_key).value_or(owner_key),
                     record ? record->name : hit_record ? fmt::format("{:#x}", hit_record) : std::string("?"),
                     npc->health);
        return;
    }
    if (npc_attacks().empty()) return;
    // A leashing creature is still hittable -- nothing makes it
    // untargetable or invulnerable (docs/creature-leash.md) -- but takes
    // no new grudge from it: retail's own `SetIsLeashing(true)` clears
    // `PrimaryTarget` at once (protocol-ref), so it re-engages nobody
    // on the way home.
    if (npc_leash_.leashing(actor)) return;
    if (sheds_only) {
        npc_aggro_.reduce_threat(actor, owner_key, -threat_amount);
        return;
    }
    const auto* held = npc_aggro_.find(actor);
    if (const auto* struck = npc_combat_.find(actor); struck && !(held && held->hate.count(owner_key)))
        say_unseen_hate(*struck, owner_key, clients_.find(aoc::world::hate_connection(owner_key)),
                        record ? fmt::format("hit {}", record->name) : fmt::format("hit {:#x}", hit_record),
                        [&](const aoc::world::Contender& who) {
                            return npc_sees_player(*struck, who, false, true, std::chrono::steady_clock::now());
                        });
    npc_aggro_.add_hate(actor, owner_key, dealt,
                        threat_amount > 0 && creature_ai().targeting.soft_claim
                            ? std::max(dealt, threat_amount)
                            : threat_amount,
                        std::chrono::steady_clock::now());
}


/// Threat with no blow behind it -- a hit's `ThreatBase` term (world/
/// pet_hate.h) -- on `key`'s line of the creature's hate map, under the
/// same refusals `blame` makes: a dummy, an empty attack table, a leash.
void GameServer::add_threat(uint64_t actor, const std::string& key, float threat) {
    if (!(threat > 0) || key.empty() || npc_attacks().empty() || npc_leash_.leashing(actor)) return;
    const auto* npc = npc_combat_.find(actor);
    if (!npc || npc->dummy) return;
    if (const auto* held = npc_aggro_.find(actor); !(held && held->hate.count(key)))
        say_unseen_hate(*npc, key, clients_.find(aoc::world::hate_connection(key)), "threat with no blow",
                        [&](const aoc::world::Contender& who) {
                            return npc_sees_player(*npc, who, false, true, std::chrono::steady_clock::now());
                        });
    npc_aggro_.add_hate(actor, key, 0.0f, threat, std::chrono::steady_clock::now());
    if (dynamic_events_ && !dynamic_event_actor_ids_.empty()) {
        if (const auto event_actor = dynamic_event_actor_ids_.find(actor);
            event_actor != dynamic_event_actor_ids_.end()) {
            const auto payer = aoc::world::pet_hate_owner(key).value_or(key);
            dynamic_events_->note_contribution(event_actor->second, payer);
        }
    }
    spdlog::info("[Combat] {} takes {:.0f} threat from {}", npc->id, threat, key);
}


/// `healer_key` healed `restored` health on the player `healed_key` through
/// `hit_name`: every creature fighting the healed player takes the heal's
/// threat on the healer -- retail's `ObservedThreat`, 30 % of the health
/// restored times the healer's ThreatGeneration (world/threat_rules.h
/// `heal_threat`) -- and the health in its Healing column. That the heal is
/// seen by every creature fighting the healed, rather than some other set,
/// is an INFERENCE (docs/game/threat.md 2). A leashing creature takes none
/// (`blame`), and an overheal is not threat: `restored` is what was put back.
void GameServer::heal_threat(const std::string& healer_key, const std::string& healed_key, float restored,
                 const std::string& hit_name) {
    if (healer_key.empty() || healed_key.empty() || !(restored > 0)) return;
    const auto seen = npc_aggro_.holding(healed_key);
    if (seen.empty()) return;
    const auto state = character_states_.snapshot(healer_key);
    std::optional<double> generation;
    if (state) {
        for (const auto& value : state->sheet_stats)
            if (value.stat_id == aoc::world::kThreatGenerationStat) generation = value.value;
        if (!generation)
            for (const auto& value : state->hidden_combat_stats)
                if (value.stat_id == aoc::world::kThreatGenerationStat) generation = value.value;
    }
    const auto whole = aoc::world::threat::whole_override(hit_name, true, 0);
    const auto amount = static_cast<float>(
        whole ? *whole
              : aoc::world::threat::heal_threat(restored, aoc::world::threat::threat_generation_or_default(generation)));
    const auto now = std::chrono::steady_clock::now();
    for (const auto actor : seen) {
        if (npc_leash_.leashing(actor)) continue;
        npc_aggro_.add_healing(actor, healer_key, restored, amount, now);
        if (dynamic_events_ && !dynamic_event_actor_ids_.empty()) {
            if (const auto event_actor = dynamic_event_actor_ids_.find(actor);
                event_actor != dynamic_event_actor_ids_.end())
                dynamic_events_->note_contribution(event_actor->second, healer_key);
        }
    }
}


/// A taunt landed on a creature: `Status_Humiliated` went on it, and the
/// one who put it there is who it fights now (`NpcAggro::taunt`), for as
/// long as the effect stands. Called from `show_npc_effect`, because
/// every path that puts an effect on a mob arrives there -- an ability's
/// hit, a field's tick, a reaction -- and a taunt applied any of those
/// ways is still a taunt.
///
/// Nothing in the design data says "taunt": there is no threat table, no
/// forced-target record, and the only ThreatGeneration magnitude in the
/// whole 3101-row table is `Tank_Grit_ThreatBonus`. What the data DOES say
/// is that `Tank_Taunt_Hit` applies `Status_Humiliated` --
/// `Debuff.Humiliated`, eight seconds -- so that effect standing is the
/// taunt, and the server reads it rather than matching on an ability's
/// name (docs/abilities.md).
///
/// Ported from the playtest branch's `taunt_monster` (aaae51fa), which
/// moved the blame on the creature brain this engine replaced. There a hit
/// only blamed a creature nobody held -- first come, first fought -- so
/// `Tank_Taunt` landing on something already chasing the Cleric did
/// nothing at all, which is the one thing a Tank is for. Here it is the
/// hate map's own target that moves, at once, and nothing else keeps a
/// target: one target system.
///
/// Nothing for a creature that could never fight a player -- no
/// Blueprint temper, a relationship that forbids it --
/// nor for an instigator that is not a connected player, nor when nothing
/// fights back at all (`blame` says why a grudge is not kept then).
void GameServer::taunt_npc(uint64_t actor, const std::string& instigator_key) {
    static constexpr const char* kTaunt = "Status_Humiliated";
    // The record's own eight seconds, for a taunt whose effect is not on
    // the creature by the time this is asked.
    static constexpr auto kTauntFallback = std::chrono::seconds(8);
    if (instigator_key.empty() || !clients_.find(instigator_key)) return;
    if (npc_attacks().empty()) return;
    const auto* npc = npc_combat().find(actor);
    if (!npc || !npc->alive()) return;
    const auto& definition = npc->monster_definition;
    if (!definition || !definition->intelligence.read) return;
    // Only one that may swing at a player is made to want one: the same
    // gate as the tick's (`fight_back_gate`, world/npc_fight_back.h), so a
    // guard or a timid creature is not held on a player it never picks --
    // unless that player is flagged and the guard would (`flagged_relationship`).
    const auto flagged_one = flagged_relationship(*npc, *definition, instigator_key);
    if (!aoc::world::may_swing_at_player(
            fight_back_gate(*definition, flagged_one ? *flagged_one : player_relationship_of(*npc, *definition))))
        return;
    // A creature on its way home takes no taunt, as it takes no grudge
    // (`blame`): retail's `SetIsLeashing(true)` clears its PrimaryTarget.
    if (npc_leash_.leashing(actor)) return;
    const auto now = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point until{};
    for (const auto& on : npc->status.effects)
        if (on.name == kTaunt && on.instigator == instigator_key && on.expires > until) until = on.expires;
    if (until <= now) until = now + kTauntFallback;
    // A taunt the pet's own hit put on (Guardian Taunt, `land_pet_hit`)
    // pulls the creature onto the pet, not onto its owner: the effect is
    // the owner's on the books, but the pet is who taunted.
    const std::string onto = taunt_hate_key_.empty() ? instigator_key : taunt_hate_key_;
    const auto before = npc_aggro_.taunt(actor, onto, now, until);
    if (dynamic_events_ && !dynamic_event_actor_ids_.empty()) {
        if (const auto event_actor = dynamic_event_actor_ids_.find(actor);
            event_actor != dynamic_event_actor_ids_.end())
            dynamic_events_->note_contribution(event_actor->second, instigator_key);
    }
    if (before != onto)
        spdlog::info("[Combat] {} is taunted off {} and onto {} for {:.1f} s", npc->id,
                     before.empty() ? std::string("nobody") : before, onto,
                     std::chrono::duration<double>(until - now).count());
    turn_to_taunter(*npc, onto, now);
}


/// A player as the creatures see them, from their client's position. A dead
/// player is nobody's contender: every hate map lets them go on its next
/// scanning pass and no swing starts or lands on them (world/npc_aggro.h).
/// Revived, they are noticed again the way anybody is, by walking into a
/// radius -- once their own client has been shown the revive. Until then it
/// still draws a corpse, and a blow would carry the refilled health to it.
/// The floor under them, as far as anything here can tell, and whether they
/// are on it (`contender_floor`, npc_movement.inl): what reach is measured
/// against in three dimensions, what the grounded chase aims at, and -- in
/// the air past a jump, or on a mount flying, swimming or falling past the
/// grace (world/contender_ground.h) -- not noticed at all
/// (docs/creature-ai.md).
aoc::world::Contender GameServer::contender_of(const ClientState& cs, const std::string& key,
                                   std::chrono::steady_clock::time_point now) {
    // Per player per tick: only the death flag, not a whole snapshot.
    const bool alive = character_states_.read(key, [](const auto& c) { return !c.dead(); }).value_or(false);
    const auto& at = *cs.position_current;
    aoc::world::Contender one{key, static_cast<double>(at[0]), static_cast<double>(at[1]),
                              static_cast<double>(at[2]),
                              alive && !cs.player_death.shown_dead()};
    const auto ground = contender_floor(cs, now);
    one.floor_cm = ground.floor_cm;
    one.floor_grounded = ground.grounded;
    one.mounted = ground.mounted;
    one.unnoticeable = ground.unnoticeable || cs.unnoticed;   // `!unnoticed` (client_state.h)
    one.trail = &cs.ground_trail;
    return one;
}


/// The taunted creature turns on its taunter in this call, not on the next
/// combat tick (docs/game/threat.md 4): out of its reach, it starts after
/// them at once (`chase`, npc_movement.inl); in it, or held where it stands,
/// it faces them (`face_target`). The swing is still the tick's to throw. A
/// swing already in flight runs to its end, blow and all, on whoever it was
/// aimed at -- the client is playing it, and whether retail cuts one short
/// on a taunt has not been seen -- and the next one goes at the taunter.
void GameServer::turn_to_taunter(const aoc::world::NpcCombatant& npc, const std::string& key,
                     std::chrono::steady_clock::time_point now) {
    auto& fight = npc_aggro_.fight(npc.actor_guid);
    if (fight.swinging || fight.target != key) return;
    const auto* cs = clients_.find(key);
    if (!cs || !cs->position_current || !npc.monster_definition) return;
    const auto who = contender_of(*cs, key, now);
    if (!who.alive) return;
    const auto& definition = *npc.monster_definition;
    const auto* plan = npc_plan(npc);
    const auto* planned = plan ? npc_plan_rotation(definition) : nullptr;
    const auto* rotation = npc_rotation(definition);
    ChaseStop stop;
    if (plan && planned) {
        stop = plan_chase_stop(npc, *plan);
    } else if (rotation && !rotation->empty()) {
        // The swing the tick throws next (`next_swing`), asked of a copy of
        // the fight: asking starts a timer group's clock, the tick's to start.
        auto asked = fight;
        const auto& swing = *aoc::abilities::next_swing(asked, *rotation, now).swing;
        stop.reach_cm = swing.reach_cm * config_.combat.melee_reach_scale;
    } else {
        return;
    }
    const bool immune = aoc::world::ignores_crowd_control(npc.monster_definition);
    const bool ability_locked =
        !immune && aoc::world::locks_abilities(npc.status, now, effect_records(), crowd_control_records());
    const bool movement_locked =
        !immune && aoc::world::locks_movement(npc.status, now, effect_records(), crowd_control_records());
    const bool within = aoc::world::NpcAggro::within_reach_3d(npc.x, npc.y, npc_reach_floor(npc), stop.reach_cm, who,
                                                              npc_reach_slack_cm(npc), npc_reach_slack_up_cm(npc));
    ChaseOutcome outcome;
    if (!within && !movement_locked) outcome = chase(npc, who, stop);
    if ((within || movement_locked || outcome.standing) && !ability_locked) face_target(npc, who, now);
}


/// What a creature swings, resolved once per entry of the file and kept:
/// the design data does not change under a running server, so neither
/// does what resolves out of it. Null for a creature whose lineage has
/// neither a file entry nor a StateTree rotation, and for one none of
/// whose swings resolve.
///
/// A swing that does not resolve is said once, here, and left out of the
/// rotation; the others still swing (`NpcRotation`). So is a hit the
/// entry names where the ability's own `HitsIds` name another for the key
/// its montage lands on: the file's is swung, and the join's is said
/// (design/ability-hits.json).
const aoc::abilities::NpcRotation* GameServer::npc_rotation(const aoc::world::MonsterDefinition& definition) {
    const auto* attack = npc_attacks().for_lineage(definition.inheritance);
    if (!attack) return nullptr;
    auto it = npc_rotations_.find(attack->class_path);
    if (it == npc_rotations_.end()) {
        // With the shots `rotation()` turns down for having no hit notify
        // spliced back in -- a bow's or a bolt's blow lands where its
        // projectile does -- and each shot's speed kept for the flight
        // (`npc_shot_speeds_`). The same function `add_rotations` armed
        // the class by (`NpcAttackCatalog::lands_a_blow`), so a class that
        // is armed has something here. A timer's shot whose damage is only
        // its ground resolves with `attacks.zone_shots`, so a plan keeps it
        // on its timer (`keep_legacy_timers`): the Zombie Scholars' Vomit.
        auto rotation = aoc::abilities::NpcAttackCatalog::rotation_with_shots(
            *attack, ability_catalog(), effect_records(), timing_catalog(), cast_sections(),
            &targeting_catalog(), &ability_hits(), npc_resolve_rules(false), &npc_shot_speeds_,
            creature_ai().attacks.zone_shots ? &lingering_catalog() : nullptr);
        const auto dot = attack->class_path.rfind('.');
        const auto name = dot == std::string::npos ? attack->class_path : attack->class_path.substr(dot + 1);
        for (const auto& why : rotation.disagreements)
            spdlog::warn("[Combat] {} names a hit its ability does not: {}", name, why);
        for (const auto& why : rotation.unresolved_landings)
            spdlog::warn("[Combat] {} leaves a landing out: {}", name, why);
        // Not a fault: a window of a kind this server does not yet drive
        // (docs/creature-lunges.md, "Which windows") is left unmoved
        // rather than refusing the swing, the same as a projectile or a
        // self-buff a rotation's own gates could not close around.
        for (const auto& why : rotation.unresolved_lunges)
            spdlog::info("[Combat] {} leaves a lunge window unmoved: {}", name, why);
        // A file entry's swing that does not resolve is a fault; a tree's
        // is mostly a roar or a buff, which lands no blow by design.
        for (const auto& why : rotation.refused) {
            if (attack->from_tree) spdlog::debug("[Combat] {} leaves a tree ability out: {}", name, why);
            else spdlog::warn("[Combat] {} leaves a swing out: {}", name, why);
        }
        // `attack->timers` are not in `abilities` any more (`add_rotations`),
        // so the StateTree's own total, and what actually lands, both add
        // them back in for the log.
        size_t tree_abilities = attack->abilities.size(), timer_swings = 0;
        for (const auto& gate : attack->timers) tree_abilities += gate.abilities.size();
        for (const auto& built : rotation.timers) timer_swings += built.swings.size();
        if (rotation.empty() && attack->from_tree)
            spdlog::info("[Combat] {} cannot attack: none of its StateTree's {} abilities lands a blow", name,
                         tree_abilities);
        else if (rotation.empty())
            spdlog::warn("[Combat] {} cannot attack: none of its swings resolve", name);
        else if (attack->from_tree)
            spdlog::info("[Combat] {} swings {} of its StateTree's {} abilities ({} under a timer)", name,
                         rotation.swings.size() + timer_swings, tree_abilities, timer_swings);
        it = npc_rotations_.emplace(attack->class_path, std::move(rotation)).first;
    }
    return it->second.empty() ? nullptr : &it->second;
}


/// One shot of `attack` (`NpcAttackCatalog::resolve_shot`, which says
/// what makes one and what it reaches), with its projectile's speed kept
/// for the flight (`npc_shot_speeds_`). Nothing, and `why` left empty, for
/// an ability that launches nothing; nothing with `why` said for one that
/// launches something that cannot be a shot.
///
/// A StateTree plan's option (`build_class_plan`): with
/// `attacks.zone_shots`, a shot whose damage is only the ground it leaves
/// resolves too, its landing bare and naming the zone, which
/// `leave_creature_zones` stands where it falls -- the goblin shamans'
/// Oozing Bomb, without which the ten ST_GoblinShaman classes kept their
/// legacy Bludgeon and walked into melee (bug 3, the Gravehide Druid). A
/// legacy rotation (`npc_rotation`, `rotation_with_shots`) asks the zones
/// for its timers' shots only, which a plan keeps for an ability it
/// dropped (the Zombie Scholars' PlagueVomit); its plain cycle never.
std::optional<aoc::abilities::NpcSwing> GameServer::npc_shot(const aoc::abilities::NpcAttack& attack,
                                                 const std::string& name, std::string& why) {
    double speed = 0;
    auto shot = aoc::abilities::NpcAttackCatalog::resolve_shot(
        attack, name, ability_catalog(), effect_records(), timing_catalog(), cast_sections(),
        targeting_catalog(), ability_hits(), why, &speed, creature_ai().attacks.recursive_damage,
        creature_ai().attacks.zone_shots ? &lingering_catalog() : nullptr);
    if (shot) npc_shot_speeds_[shot->ability_id] = speed;
    return shot;
}


/// `abilities` with every creature attack a player's client must have
/// loaded appended, each once: what `loadout_for` hands
/// `ReplicatedRecordsToLoad`.
///
/// The client spawns a projectile off the animation, from the ability
/// record's projectiles -- and only records named in
/// ReplicatedRecordsToLoad are ever loaded, which for a player is their
/// own kit. A creature's shot was never among them, so the healer's and
/// the arsonist's bolts, whose keys line up, were dropped as silently as
/// the archer's arrow ("UAoCAbilityComponent::FireProjectile(): Invalid
/// projectile." in AOC.log). Loading is the client's and not the
/// component's, so the player's own list carries them (playtest 24e7e2a6).
///
/// What throws a projectile is what has a projectile speed
/// (`TimingCatalog`), asked of every ability each class's attack entry --
/// npc-attacks.json's or its StateTree's (`NpcAttackCatalog::for_lineage`)
/// -- names, for every class the standing monster catalog holds. Not
/// `DamageCatalog::launches`: that one passes over key 0, which a
/// player's ability uses for "nothing carried", and the archer's and the
/// healer's shots carry their projectile under exactly that key. Asked of
/// the entry's names rather than of its resolved rotation, so listing
/// them resolves and logs nothing for classes nobody is fighting; an
/// extra record loaded is harmless. Its timers' names too: develop's
/// `add_rotations` keeps a StateTree's cooldown-gated abilities in
/// `NpcAttack::timers` and no longer in `abilities`, and a shot under a
/// timer is spliced into that timer's cycle (`NpcAttackCatalog::rotation_with_shots`) -- unloaded,
/// its projectile would be dropped the way the archer's was (merge of
/// 2026-10-01).
///
/// Listed once, from the catalog that already stands
/// (`MonsterSpawnModule::loaded`): this runs on the login path with
/// `client_mu_` held, and must not be the first thing to parse every
/// Blueprint when the population is off. Until one stands nothing is
/// cached, and the next loadout asks again.
std::vector<uint64_t> GameServer::with_monster_records(std::vector<uint64_t> abilities) {
    if (!npc_shot_records_) {
        const auto* catalog = monster_spawns_.loaded();
        if (catalog && !npc_attacks().empty()) {
            std::vector<uint64_t> records;
            std::set<std::string> seen;
            try {
                for (const auto& [path, definition] : catalog->definitions()) {
                    if (!definition) continue;
                    // A StateTree plan's options too (`attacks.tree_plans`):
                    // the goblin's RockThrow is in its plan and not in
                    // Goblin_C's file entry, and its rock would be dropped
                    // as "Invalid projectile" unloaded.
                    if (creature_ai().attacks.tree_plans)
                        if (const auto* plan = creature_ai_records().plan_for(definition->inheritance);
                            plan && seen.insert("plan:" + plan->id).second)
                            for (const auto& option : plan->options) {
                                const auto* timing = option.ability.empty() ? nullptr
                                                                            : timing_catalog().find(option.ability);
                                if (!timing || timing->speeds.empty()) continue;
                                const auto* ability = ability_catalog().find_by_name(option.ability);
                                if (ability && std::find(records.begin(), records.end(), ability->id) == records.end())
                                    records.push_back(ability->id);
                            }
                    const auto* attack = npc_attacks().for_lineage(definition->inheritance);
                    if (!attack || !seen.insert(attack->class_path).second) continue;
                    const auto list = [&](const std::vector<std::string>& names) {
                        for (const auto& name : names) {
                            const auto* timing = timing_catalog().find(name);
                            // A speed alone is a shot (`npc_shot`): the
                            // healer's Divine Shot names no launch.
                            if (!timing || timing->speeds.empty()) continue;
                            const auto* ability = ability_catalog().find_by_name(name);
                            if (ability && std::find(records.begin(), records.end(), ability->id) == records.end())
                                records.push_back(ability->id);
                        }
                    };
                    list(attack->abilities);
                    for (const auto& gate : attack->timers) list(gate.abilities);
                }
                // The Harbinger commanders' own kits, when they fight by them (`harbinger_commander_kits`):
                // a kit's projectiles are in no file entry the loop above reads.
                if (commander_kits_on())
                    for (const auto& kit : commander_kits().kits())
                        for (const auto& name : kit.abilities) {
                            const auto* timing = timing_catalog().find(name);
                            if (!timing || timing->speeds.empty()) continue;
                            const auto* ability = ability_catalog().find_by_name(name);
                            if (ability && std::find(records.begin(), records.end(), ability->id) == records.end())
                                records.push_back(ability->id);
                        }
                spdlog::info("[Combat] {} creature projectile attacks go into every player's records to load",
                             records.size());
                npc_shot_records_ = std::move(records);
            } catch (const std::exception& ex) {
                // Said once, not at every login: what was listed before
                // the fault is what goes out.
                spdlog::warn("[Combat] Creature attacks to load could not be listed: {}", ex.what());
                npc_shot_records_ = std::move(records);
            }
        }
    }
    if (npc_shot_records_)
        for (const auto id : *npc_shot_records_)
            if (std::find(abilities.begin(), abilities.end(), id) == abilities.end()) abilities.push_back(id);
    return abilities;
}


/// The ability record IDs a monster class may swing (from its StateTree plan and legacy attack/timer lists),
/// cached per Blueprint class path. Replicated onto the creature's own AbilityComponent (`guids.components[4]`)
/// at open (`NpcEmitter::build_monster_payload`) so the client's `OnRep_RecordsToLoad` (protocol-ref) loads soft
/// AbilityFX and projectile assets before combat starts (#1288, #1284).
std::vector<aoc::protocol::emit::AbilityComponentCodec::DesignRecord> GameServer::monster_ability_records(
    const aoc::world::MonsterDefinition& definition) {
    using Codec = aoc::protocol::emit::AbilityComponentCodec;
    const std::string& cache_key = !definition.class_path.empty() ? definition.class_path : definition.archetype;
    if (const auto found = monster_ability_records_.find(cache_key); found != monster_ability_records_.end())
        return found->second;
    std::vector<Codec::DesignRecord> records;
    const auto add_record = [&](uint64_t guid, uint64_t type_id) {
        if (!guid) return;
        const Codec::DesignRecord entry{guid, type_id};
        if (std::find(records.begin(), records.end(), entry) == records.end()) records.push_back(entry);
    };
    const auto add_name = [&](const std::string& name) {
        if (name.empty()) return;
        if (const auto* ability = ability_catalog().find_by_name(name)) {
            add_record(ability->id, Codec::kAbilityTypeId);
        }
    };
    try {
        if (std::find(definition.inheritance.begin(), definition.inheritance.end(),
                      aoc::world_bosses::kFirebrandClass) != definition.inheritance.end()) {
            for (size_t i = 0; i < aoc::world_bosses::kFirebrandRoles; ++i) {
                add_name(aoc::world_bosses::firebrand_ability(static_cast<aoc::world_bosses::FirebrandRole>(i)));
            }
            for (const uint64_t hit_id : aoc::world_bosses::FirebrandKit::preload_hit_records()) {
                add_record(hit_id, Codec::kAbilityHitTypeId);
            }
        }
        if (std::find(definition.inheritance.begin(), definition.inheritance.end(),
                      aoc::world_bosses::kTumokClass) != definition.inheritance.end()) {
            add_name("CyclopsShaman_MushroomGrab");
        }
        if (creature_ai().attacks.tree_plans)
            if (const auto* plan = creature_ai_records().plan_for(definition.inheritance)) {
                for (const auto& option : plan->options) add_name(option.ability);
                for (const auto& one : plan->death) add_name(one.ability);
            }
        if (const auto* attack = npc_attacks().for_lineage(definition.inheritance)) {
            for (const auto& name : attack->abilities) add_name(name);
            for (const auto& gate : attack->timers)
                for (const auto& name : gate.abilities) add_name(name);
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Combat] {} ability records could not be listed: {}", cache_key, ex.what());
    }
    monster_ability_records_.emplace(cache_key, records);
    return records;
}


/// Whether a non-projectile, non-lunge swing closes a gap from its StateTree distance gate to its hit volume:
/// either `swing.charges` or a StateTree option whose `beyond_cm` gate starts strictly farther out than the
/// ability's own targeting-volume reach plus `volume_slack_cm` (e.g. `Rabid_RabidPursuit`: beyond 800 cm,
/// sphere reach 139 cm; #1284).
bool GameServer::closes_gap_travel(const aoc::world::NpcPlanOption* option, const aoc::abilities::NpcSwing& swing,
                       double flight) const {
    return aoc::abilities::NpcSwingMotionPolicy::is_gap_closing_travel(
        option, swing, flight, creature_ai().attacks.volume_slack_cm);
}

const GameServer::PlayerRelationship& GameServer::player_relationship(const aoc::world::MonsterDefinition& definition,
                                              const std::vector<uint64_t>& spawn_alignments) {
    auto key = aoc::world::spawn_side_key(definition, spawn_alignments);
    if (const auto it = player_relationships_.find(key); it != player_relationships_.end())
        return it->second;
    PlayerRelationship found;   // undefined both ways: as before
    const auto& relationships = relationship_catalog();
    const auto player = aoc::world::player_side(alignment_catalog());
    if (relationships.empty() || player.alignments.empty()) {
        if (!player_relationships_unknown_said_) {
            player_relationships_unknown_said_ = true;
            spdlog::warn("[Combat] No {} in the design data: no creature can tell what it is to a player,"
                         " so every one that swings fights every player, and a zone reaches a creature"
                         " only with a hit for enemies or prey",
                         relationships.empty() ? "character-relationships.json"
                                               : "starting alignments for the player");
        }
    } else {
        found = aoc::world::player_relationship_of(relationships, aoc::world::spawn_side(definition, spawn_alignments),
                                                   player);
        if (found.defined) {
            const auto& hostility = found.hostility;
            spdlog::debug("[Combat] {} is {} to a player: {}", definition.archetype,
                          found.to_player->name,
                          hostility.starts     ? "it starts fights"
                          : hostility.finishes ? "it only fights back"
                                               : "it never fights one");
        } else {
            // A player's question is never the only one without an answer:
            // it finds the same pairs as the creature's, and then tries the
            // creature's own default (`RelationshipCatalog::resolve`). So
            // this is every class that falls back, said once.
            spdlog::warn("[Combat] {} has no relationship to a player in the design data; it fights as it"
                         " did before there was one{}", definition.archetype,
                         found.from_player ? "" : ", and a zone reaches it only with a hit for enemies or prey");
        }
    }
    return player_relationships_.emplace(std::move(key), found).first->second;
}

/// What this creature is to a player, and a player to it: its spawn's answer
/// (`player_relationship` of its class and the alignments its record adds,
/// `NpcCombatant::spawn_alignments`), unless a dialogue has changed its alignments
/// (`creature_alignments_`, world/creature_alignments.h, creature_alignments.inl),
/// when the same derivation is run on the alignments it holds now. Asked of
/// every actor each combat tick, so the common case is one map lookup that
/// finds nothing. `definition` is the class of `npc` (`npc.monster_definition`,
/// or the one `player_permissions_toward` resolves by archetype); only a creature
/// with a class of its own can have its alignments changed.
GameServer::PlayerRelationship GameServer::player_relationship_of(const aoc::world::NpcCombatant& npc,
                                          const aoc::world::MonsterDefinition& definition) {
    if (!creature_alignments_.changed(npc.actor_guid)) return player_relationship(definition, npc.spawn_alignments);
    return aoc::world::player_relationship_of(
        relationship_catalog(),
        creature_alignments_.side(npc.actor_guid, aoc::world::spawn_side(definition, npc.spawn_alignments)),
        aoc::world::player_side(alignment_catalog()));
}

/// The inputs of the gate that decides whether `definition` may act
/// against, and swing at, a player -- the same `aoc::world::FightBackInputs`
/// the fight-back audit (tools/audit_creature_fight_back) reports from, so
/// the audit and the server cannot drift apart.
aoc::world::FightBackInputs GameServer::fight_back_gate(const aoc::world::MonsterDefinition& definition,
                                            const PlayerRelationship& relationship) {
    aoc::world::FightBackInputs gate;
    gate.player_enemy = definition.player_enemy();
    gate.relationship_defined = relationship.defined;
    gate.hostility = relationship.hostility;
    gate.friendly = relationship.friendly;
    return gate;
}


/// What a player may do to this creature's class (`player_relationship`'s
/// `from_player`), for an actor whose `NpcCombatant` may carry no class of
/// its own -- a roster NPC, a captured template
/// (net/npc/npc_roster_file.h). Its archetype is then looked up in the
/// same catalog `!spawnmonster` reads (monster_commands.inl) -- but only
/// one that already stands (`MonsterSpawnModule::loaded`): this runs on
/// the packet path with `client_mu_` held, and must not be the first
/// thing to parse every Blueprint when the population is off
/// (`--no-monster-population`; review of fix/casts-spare-friendly-creatures).
/// Not cached: `MonsterCatalog::find` is already a map lookup once the
/// catalog stands, and a member cache kept a null answer across
/// `!spawnmonster reload`, which swaps the whole catalog (same review).
/// Nothing for a catalog that has not loaded yet, an archetype it does
/// not name, or one whose name resolves to more than one class
/// (`MonsterCatalog::find`'s "Ambiguous monster name") -- undefined, the
/// state every creature was struck in before this existed.
std::optional<uint8_t> GameServer::player_permissions_toward(const aoc::world::NpcCombatant& npc) {
    // A bot's body is its bot: a friend the player may Help, an enemy it
    // may Harm (net/test_bots.h), whatever creature draws it.
    if (const auto bot = bots_.permissions_of(npc.id)) return bot;
    // A wagon (CaravanDamage::body) has no class: what a player may do to it is that player's pair with the wagon's alignments (`pair_permissions`, `player_may_harm(cs, npc)`), so the roads that
    // ask for a class's answer with no player in hand get none to act on -- 0, not "undefined", which every road reads as a creature to strike.
    if (caravans_.is_wagon(npc.actor_guid)) return uint8_t{0};
    if (is_ship_hull(npc.actor_guid)) return uint8_t{0};   // a ship's hull too: its owner's pair decides (`pair_permissions`)
    const aoc::world::MonsterDefinition* definition = npc.monster_definition.get();
    std::shared_ptr<const aoc::world::MonsterDefinition> resolved;
    if (!definition && !npc.archetype.empty()) {
        if (const auto* loaded = monster_spawns_.loaded()) {
            try {
                resolved = loaded->find(npc.archetype);
            } catch (const std::exception&) {
                resolved = nullptr;   // ambiguous name: undefined, as before
            }
            definition = resolved.get();
        }
    }
    if (!definition) return std::nullopt;
    return player_relationship_of(npc, *definition).from_player;
}


/// The player's side as the relationship records see it now. The catalog's
/// player carries NonCombatant; a Combatant or Corrupted tier stands in that
/// slot, the swap `PvpFlags::apply` writes onto the pawn of a FLAGGED character. A character held by a lawless zone
/// is written differently on the pawn (NonCombatant stays, Combatant is appended with the zone's guid and no timer),
/// but reads the same here, because the tier it reports is Combatant: it gets the swap too, and no guard relationship
/// names NonCombatant, so the answer is the one the pawn's two entries would give (INFERRED, docs/lawless-zones.md
/// section 5.3). That is what flips a guard: `HatesCombatants` and `HatesCorrupted` name those tiers,
/// not the Player alignment the catalog always has. Node war is not a tier
/// here -- no player side carries `NodeWarInstigator`, and no town-guard
/// alignment names it -- so it does not flip a town guard.
aoc::world::RelationshipSide GameServer::player_side_now(const ClientState& cs) {
    auto side = aoc::world::player_side(alignment_catalog());
    const auto tier = pvp_flags_.state(cs.char_id).tier;
    if (tier == aoc::pvp::PvpTier::NonCombatant) return side;
    const auto* next = relationship_catalog().alignment(aoc::pvp::tier_name(tier));
    if (!next) return side;
    if (const auto* plain = relationship_catalog().alignment("NonCombatant"))
        for (auto& id : side.alignments)
            if (id == plain->id) id = next->id;
    if (!side.carries(next->id))
        side.alignments.insert(side.alignments.begin() + (side.alignments.empty() ? 0 : 1), next->id);
    return side;
}


/// What `npc` is to the player on connection `cs` as they stand now, when they are flagged: the same derivation as
/// `player_relationship_of`, on the side `player_side_now` gives them. That is what makes a Combatant or Corrupted
/// player a town guard's enemy -- its HatesCombatants and HatesCorrupted name those tiers, so IsEnemy unprovoked,
/// where a plain player is Guard_GuardToPlayer's Help (test_relationships pins both) -- and a guard notices and
/// fights them. Nothing for a NonCombatant, or when the flagged side leaves the pair undefined: the class's answer
/// stands. Kept per spawn side (`spawn_side_key`) and tier; a creature whose alignments a dialogue changed is worked
/// out each time.
std::optional<GameServer::PlayerRelationship> GameServer::flagged_relationship(const aoc::world::NpcCombatant& npc,
                                                       const aoc::world::MonsterDefinition& definition,
                                                       const ClientState& cs) {
    const auto tier = pvp_flags_.state(cs.char_id).tier;
    if (tier == aoc::pvp::PvpTier::NonCombatant) return std::nullopt;
    const bool changed = creature_alignments_.changed(npc.actor_guid);
    const auto key = std::make_pair(aoc::world::spawn_side_key(definition, npc.spawn_alignments), static_cast<int>(tier));
    if (!changed)
        if (const auto it = flagged_relationships_.find(key); it != flagged_relationships_.end())
            return it->second.defined ? std::optional<PlayerRelationship>(it->second) : std::nullopt;
    const auto spawn = aoc::world::spawn_side(definition, npc.spawn_alignments);
    const auto creature = changed ? creature_alignments_.side(npc.actor_guid, spawn) : spawn;
    const auto found = aoc::world::player_relationship_of(relationship_catalog(), creature, player_side_now(cs));
    if (!changed) flagged_relationships_.emplace(key, found);
    return found.defined ? std::optional<PlayerRelationship>(found) : std::nullopt;
}


/// `flagged_relationship` for a hate-map key: a connected player's, nothing for a creature, a mount or a pet.
std::optional<GameServer::PlayerRelationship> GameServer::flagged_relationship(const aoc::world::NpcCombatant& npc,
                                                       const aoc::world::MonsterDefinition& definition,
                                                       const std::string& key) {
    const auto* cs = clients_.find(key);
    return cs ? flagged_relationship(npc, definition, *cs) : std::nullopt;
}


/// Whether this player's attack may harm `npc` right now. Both records,
/// aggro not assumed (`player_attack_may_harm`). A test bot is not a class:
/// its own permissions stand, as before. No definition is still struck, as
/// an undefined class always was.
bool GameServer::player_may_harm(const aoc::world::RelationshipSide& player, const aoc::world::NpcCombatant& npc) {
    // A wagon is harmed by the player its event sets against it, which a bare side cannot say (no character, no event instance): refused here, answered by the connection's overload below.
    if (caravans_.is_wagon(npc.actor_guid)) return false;
    if (is_ship_hull(npc.actor_guid)) return false;   // a ship's hull, as a wagon: answered by the connection's overload
    if (const auto bot = bots_.permissions_of(npc.id))
        return aoc::world::hit_is_for(aoc::world::affected_target::kEnemy, 0, 0,
                                      aoc::world::selected_creature(bot));
    std::optional<uint8_t> from_player;
    std::optional<uint8_t> from_creature;
    const aoc::world::MonsterDefinition* definition = npc.monster_definition.get();
    std::shared_ptr<const aoc::world::MonsterDefinition> resolved;
    if (!definition && !npc.archetype.empty()) {
        if (const auto* loaded = monster_spawns_.loaded()) {
            try {
                resolved = loaded->find(npc.archetype);
            } catch (const std::exception&) {
                resolved = nullptr;
            }
            definition = resolved.get();
        }
    }
    if (definition) {
        const auto creature = aoc::world::spawn_side(*definition, npc.spawn_alignments);
        const auto forward = relationship_catalog().resolve(player, creature);
        if (forward.defined()) from_player = forward.permits(false);
        const auto back = relationship_catalog().resolve(creature, player);
        if (back.defined()) from_creature = back.permits(false);
    }
    return aoc::world::player_attack_may_harm(from_player, from_creature);
}


bool GameServer::player_may_harm(const ClientState& cs, const aoc::world::NpcCombatant& npc) {
    // Current actor alignments, ownership and controller rules apply to every connected player's cast.
    return pair_permissions(cs.char_id, npc.actor_guid, false, {}, true).value_or(0) & aoc::world::combat_action::kHarm;
}


/// No player in hand: the catalog's plain side. A bounce or a scan that has
/// not been told whose cast this is still spares a town guard.
bool GameServer::player_may_harm(const aoc::world::NpcCombatant& npc) {
    return player_may_harm(aoc::world::player_side(alignment_catalog()), npc);
}

uint64_t GameServer::npc_combat_cell(double x_cm, double y_cm) {
    const auto cx = static_cast<int32_t>(std::floor(x_cm / kNpcCombatCellCm));
    const auto cy = static_cast<int32_t>(std::floor(y_cm / kNpcCombatCellCm));
    return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cy);
}

/// The farthest a creature can notice anybody from: its sight's radius or
/// its hearing's, whichever is on and farther, or its aggro radius where
/// that is farther still (a GM's `!mob` behaviour word notices on it flat).
/// Reads the creature alone, so the scan's workers may ask it at once
/// (`npc_scan_candidates`).
double GameServer::npc_scan_reach(const aoc::world::NpcCombatant& npc) {
    const auto* definition = npc.monster_definition.get();
    if (!definition) return 0.0;
    const auto reach_of = [](const aoc::world::NpcIntelligence& intel) {
        return std::max({intel.sight_enabled ? intel.sight_radius_cm : 0.0,
                         intel.hearing_enabled ? intel.hearing_radius_cm : 0.0, intel.aggro_radius_cm});
    };
    if (npc.behaviour != aoc::world::MobBehaviour::Data)
        return reach_of(aoc::world::temper(npc.behaviour, definition->intelligence));
    return reach_of(definition->intelligence);
}

/// The farthest reach and the fighters, gathered again when they are
/// `kScanGridSeconds` old -- in the same walk as `NpcCombatWorld::reindex`,
/// the backstop of its grid: a creature found out of place there was moved
/// by a writer that did not call `moved`, and an area hit or a notice could
/// have missed it until now.
void GameServer::ensure_npc_scan_grid(std::chrono::steady_clock::time_point now) {
    auto& grid = npc_scan_grid_;
    if (grid.built && !grid.full_rebuild && now - grid.built_at <= std::chrono::duration<double>(kScanGridSeconds)) return;
    const bool guards = guards_on();
    uint64_t stray_actor = 0;
    size_t stray = 0;
    if (!grid.built || grid.full_rebuild || guards != grid.guards_was) {
        (void)npc_combat_.take_scan_dirty();
        grid.max_reach_cm = 0;
        grid.fighter_candidates.clear();
        grid.fighters.clear();
        grid.npc_combat_cells.clear();
        grid.stray_cursor = 0;
        stray = npc_combat_.reindex(stray_actor, [&](uint64_t actor, const aoc::world::NpcCombatant& npc) {
            if (!npc.monster_definition) return;
            grid.max_reach_cm = std::max(grid.max_reach_cm, npc_scan_reach(npc));
            if (guards && npc_can_fight_npcs(npc)) {
                grid.fighter_candidates.insert(actor);
                if (npc.alive()) {
                    grid.fighters.push_back(actor);
                    grid.npc_combat_cells[npc_combat_cell(npc.x, npc.y)].push_back(actor);
                }
            }
        });
        grid.guards_was = guards;
        grid.full_rebuild = false;
    } else {
        for (const uint64_t actor : npc_combat_.take_scan_dirty()) {
            const auto* npc = npc_combat_.find(actor);
            if (!npc || !npc->monster_definition) continue;
            grid.max_reach_cm = std::max(grid.max_reach_cm, npc_scan_reach(*npc));
            if (guards && npc_can_fight_npcs(*npc)) grid.fighter_candidates.insert(actor);
        }
        stray = npc_combat_.reindex_slice(grid.stray_cursor, kScanReindexSliceBudget, stray_actor,
            [&](uint64_t actor, const aoc::world::NpcCombatant& npc) {
                if (!npc.monster_definition) return;
                grid.max_reach_cm = std::max(grid.max_reach_cm, npc_scan_reach(npc));
                if (guards && npc_can_fight_npcs(npc)) grid.fighter_candidates.insert(actor);
            });
        grid.fighters.clear();
        grid.npc_combat_cells.clear();
        if (guards) {
            for (auto it = grid.fighter_candidates.begin(); it != grid.fighter_candidates.end();) {
                const uint64_t actor = *it;
                const auto* found = npc_combat_.find(actor);
                if (!found) { it = grid.fighter_candidates.erase(it); continue; }
                const auto& npc = *found;
                if (npc.alive() && npc.monster_definition && npc_can_fight_npcs(npc)) {
                    grid.fighters.push_back(actor);
                    grid.npc_combat_cells[npc_combat_cell(npc.x, npc.y)].push_back(actor);
                }
                ++it;
            }
        }
    }
    if (stray)
        spdlog::warn("[Combat] {} creature(s) moved without NpcCombatWorld::moved, first {}: area hits and notices "
                     "could miss them until this pass", stray, stray_actor);
    grid.built_at = now;
    grid.built = true;
}

/// Whether `npc` is one the notice scan asks: alive, of a class, and able to
/// notice anybody at all.
bool GameServer::npc_scanned(const aoc::world::NpcCombatant& npc) {
    return npc.alive() && npc.monster_definition && npc_scan_reach(npc) > 0;
}

void GameServer::npc_scan_candidates(const std::vector<aoc::world::Contender>& world, std::vector<uint64_t>& actors) {
    const auto now = std::chrono::steady_clock::now();
    auto& grid = npc_scan_grid_;
    ensure_npc_scan_grid(now);
    // Every fighter some connection has open (`guards.active` "open";
    // docs/creature-ai.md, "Guards"): it gathers creatures whether or not
    // a player is within its senses -- the capture's player saw guards
    // kill 22-109 m away.
    // Who has it open is `npc_watched_lately`'s, up to 100 ms old: a fighter that comes into a viewer's sight joins at
    // most that much later; one that left it, or died, is the pass's own to skip as before.
    if (guards_on() && creature_ai().guards.active == "open")
        for (const auto actor : grid.fighters)
            if (const auto* fighter = npc_combat().find(actor); fighter && npc_watched_lately(*fighter))
                actors.push_back(actor);
    // The creatures within the senses of each player, one job per player on the tick's workers where there are
    // some (util/tick_workers.h): 3.4 ms of every scanning pass on one thread at 600 swarm bots (docs/load-test.md).
    // A job reads the creatures and the grid, which nothing changes meanwhile, and lists into its worker's own vector.
    const double margin = std::max(0.0, creature_ai().activity.margin_cm);
    const auto& combatants = npc_combat_;
    const size_t worker_count = tick_workers_ ? tick_workers_->workers() : 1;
    if (npc_scan_found_.size() < worker_count) npc_scan_found_.resize(worker_count);
    for (size_t w = 0; w < worker_count; ++w) npc_scan_found_[w].clear();
    const auto gather = [&](size_t i, size_t worker) {
        const auto& who = world[i];
        combatants.for_each_nearby(who.x_cm, who.y_cm, grid.max_reach_cm + margin, 0.0,
            [&](uint64_t actor, const aoc::world::NpcCombatant& npc) {
                if (!npc_scanned(npc)) return;
                const double within = npc_scan_reach(npc) + margin;
                const double ex = npc.x - who.x_cm, ey = npc.y - who.y_cm;
                if (ex * ex + ey * ey <= within * within) npc_scan_found_[worker].push_back(actor);
            });
    };
    if (tick_workers_)
        tick_workers_->run(world.size(), gather);
    else
        for (size_t i = 0; i < world.size(); ++i) gather(i, 0);
    for (size_t w = 0; w < worker_count; ++w)
        actors.insert(actors.end(), npc_scan_found_[w].begin(), npc_scan_found_[w].end());
    for (const auto& entry : npc_aggro_.all()) actors.push_back(entry.first);
    for (const auto& entry : npc_walkers_) actors.push_back(entry.first);
    std::sort(actors.begin(), actors.end());
    actors.erase(std::unique(actors.begin(), actors.end()), actors.end());
}


/// The whole of a creature's fighting, once per combat tick.
///
/// Nothing here moves anybody: this server does not walk a mob, so a
/// creature fights whatever comes inside its own `AggroRadius` and its
/// swing's own reach, and stops when that player leaves. What it does do
/// is the three moments a protocol observations of a guard killing a player
/// shows, in that order and on that clock -- the ability announced on the
/// creature's own ability component, the blow landing at the montage's
/// hit notify, and an update with a null montage when the animation is
/// over (protocol/emit/active_ability_codec.h).
void GameServer::tick_npc_attacks() {
    if (npc_attacks().empty()) return;
    const auto now = std::chrono::steady_clock::now();
    // A pair armed by a landing whose delivery threw (TickStageGuard lets the
    // server go on) was never flushed. Left standing, it would swallow that
    // rider's next confirmation, so no pair outlives its tick.
    area_pairs_.clear();
    // The line-of-sight cache's sweep and its line (npc_sight.inl).
    tick_npc_sight(now);
    // Creatures a knockback launched straight up come back down (`knock_back_struck`).
    settle_launched_creatures(now);
    // The dead creatures' bursts fall at their own notify (`land_npc_death_burst`), the Mycellette's 3.05 s on.
    land_due_death_bursts(now);
    // Everyone in the world, built once and asked of every creature -- of each creature, the part of it that is its to meet
    // (`world` below: a character's own quest creature has its owner and its owner's pet alone, `quest_spawn_contenders`).
    std::vector<aoc::world::Contender> everyone;
    everyone.reserve(clients_.size() + 16);
    // The Combatant and Corrupted players among them, whom a creature asks about as they stand now
    // (`flagged_relationship`); nobody, most of the time, and then nothing below asks more than it did.
    std::unordered_map<std::string, const ClientState*> flagged;
    const auto& mount_switches = mount_stats_catalog().switches();
    for (auto& [client_key, cs] : clients_) {
        if (cs.phase < ClientState::CONNECTED || !cs.position_current) continue;
        const size_t owner_at = everyone.size();
        everyone.push_back(contender_of(cs, client_key, now));
        if (pvp_flags_.state(cs.char_id).tier != aoc::pvp::PvpTier::NonCombatant) flagged.emplace(client_key, &cs);
        // The mount out, under a key of its own (world/pet_hate.h; docs/mounts.md "Health"): what a creature's area
        // blow strikes besides its rider, as it strikes any character standing in it. Noticed by nobody unprovoked
        // (`mount_contender`), so a creature still aims at the rider.
        if (cs.active_mount && (mount_switches.area_hits || mount_switches.target_standing_mounts))
            everyone.push_back(mount_contender(cs, client_key, everyone[owner_at]));
        // The Summoner's pet, under a key of its own (world/pet_hate.h): what
        // it hits or taunts hates it and comes for it, not for its owner.
        if (cs.active_pet && cs.active_pet->brain) {
            const auto& pet = *cs.active_pet;
            aoc::world::Contender one{aoc::world::pet_hate_key(client_key), pet.where[0], pet.where[1],
                                      pet.where[2], pet.pools.health > 0};
            // The server's walking-pet model supplies its own capsule footing,
            // with no client GroundTrail. Keep that hint with the pet's identity;
            // the ordinary chase still applies its nav and vertical checks.
            one.floor_cm = pet.where[2] - pet.standing_cm;
            one.floor_grounded = true;
            everyone.push_back(std::move(one));
        }
    }
    // Who is worth looking at this pass. A creature already in a fight
    // is looked at every tick, because its swing is on the animation's
    // clock and sixteen milliseconds is as close as a player can tell
    // (`kCombatTick`). Noticing somebody new is a scan of every creature
    // in the world, and the world is tens of thousands of them, so that
    // half runs every eighth tick -- about eight times a second.
    //
    // That cadence is this server's. Who a scan tests is retail's since
    // hotfix 2 (`notice.detection_interval`, world/npc_perception.h): the
    // players each creature gathered within its senses' reach at its
    // last PCDetectionInterval (2.0 s, the UAIIntelligenceComponent
    // constructor's own, protocol-ref, SEEN), and only those.
    const bool scanning = ++npc_scan_tick_ % 8 == 0;
    const auto& ai = creature_ai();
    auto& actors = npc_scan_actors_;
    actors.clear();
    if (scanning && ai.activity.near_players_only) {
        // Only the creatures somebody is within the senses of, and every
        // one in a fight or on a walk (`npc_scan_candidates`): the rest
        // could notice nobody, so asking them changes nothing.
        npc_scan_candidates(everyone, actors);
    } else if (scanning) {
        actors.reserve(npc_combat().size());
        for (const auto& entry : npc_combat().all()) actors.push_back(entry.first);
    } else {
        actors.reserve(npc_aggro_.size());
        for (const auto& entry : npc_aggro_.all()) actors.push_back(entry.first);
    }
    // Single-lock pre-pass identifying the small subset of seated players currently holding any stealth effect.
    // Players cannot enter stealth mid-tick_npc_attacks(), so any key absent here is guaranteed unstealthed for the
    // whole pass (zero WorldState locks and zero standing_effects() allocations inside the actor loop).
    npc_stealthed_keys_.clear();
    if (!actors.empty() && !everyone.empty()) {
        character_states_.for_each_seated_connection([this](const std::string& conn, const aoc::world::Character& c) {
            if (c.any_effect_record([](uint64_t id) { return aoc::world::grants_stealth(id); }))
                npc_stealthed_keys_.insert(conn);
        });
    }
    for (const auto actor : actors) {
        auto* npc = npc_combat().mutable_find(actor);
        if (!npc) { npc_aggro_.forget(actor); continue; }
        // In the air from a knockback (`settle_launched_creatures`): it neither
        // chases nor swings until it lands, as a creature knocked down does not.
        if (npc->alive() && std::any_of(launched_creatures_.begin(), launched_creatures_.end(),
                                        [&](const auto& up) { return up.actor == actor; }))
            continue;
        // Whom it may notice and hate: everyone, or -- another character's own quest creature, the Helot of The Final Call --
        // that character and its pet alone. Every question below is asked of `world`.
        std::vector<aoc::world::Contender> owner_only;
        const auto& world = quest_spawn_contenders(actor, everyone, owner_only);
        const aoc::world::NpcFight* standing = npc_aggro_.find(actor);
        if (!npc->alive()) {
            if (standing) npc_aggro_.forget(actor);
            ambient_walk_.forget(actor);
            npc_leash_.forget(actor);
            // Its corpse is drawn on its channel still: as its class again, not as a dialogue left it
            // (creature_alignments.inl). The forget below says nothing to a client.
            creature_alignments_.restore(actor);
            forget_creature_ai(actor);
            npc_aggro_.forget_ignores(actor);
            continue;
        }
        // A training dummy never fights (`blame` gives it no grudge).
        if (npc->dummy) {
            if (standing) npc_aggro_.forget(actor);
            continue;
        }
        // Where it stands before anything is measured from it: a creature
        // nobody has opened yet is still at its raw placement, perhaps in
        // a rock, and the leash point its fight records below is where it
        // stands (`ground_unopened`, npc_movement.inl).
        ground_unopened(*npc);
        const auto& definition = npc->monster_definition;
        // A creature spawned from a captured template carries no
        // Blueprint, so nothing is known about its temper and it does
        // not fight. That is the export missing, not the game saying so.
        // Nor does it keep a grudge: a blow puts one on its map
        // (`blame`), and with no component read there is no leash
        // distance to hold it by (`world/npc_leash.h`), so it is let go
        // here rather than kept by a creature nothing else looks at again.
        if (!definition || !definition->intelligence.read) {
            if (standing) npc_aggro_.forget(actor);
            continue;
        }
        // A GM's `!mob ... passive` never fights, not even back: the
        // grudge a blow gave it is dropped here. Any other behaviour word
        // is the data's temper with the radius changed (world/mob_spawn.h).
        if (npc->behaviour == aoc::world::MobBehaviour::Passive) {
            if (standing) npc_aggro_.forget(actor);
            continue;
        }
        // The data's own temper, held to whatever caps config/creature-ai.json
        // sets -- none by default since hotfix 2: retail notices out to the
        // class's own AggroRadius times its level curve and leashes at its
        // own LeashDistance, 140 m for nearly everything (docs/creature-ai.md;
        // `NpcAggro::limited`). The playtest brain's 15 m and 60 m are
        // `notice.cap_cm` 1500 and `leash.cap_cm` 6000 (or
        // `leash.class_distance` off). With retail senses the notice cap
        // is applied to the adjusted radius instead (`npc_notice_radius`).
        // A GM's `!mob` behaviour word is honoured as typed (merge of
        // 2026-10-01), with the flat notice test of before.
        const bool data_temper = npc->behaviour == aoc::world::MobBehaviour::Data;
        const bool retail_notice = data_temper && ai.notice.retail_senses;
        const double leash_cap = ai.leash.class_distance ? ai.leash.cap_cm : aoc::world::NpcAggro::kLeashLimitCm;
        // Its spawn's own AggroRadius in place of its class's
        // (`notice.spawn_override`; docs/creature-ai.md, "Notice"), the
        // way retail's ApplyPopulationRecordData writes it over the
        // component's: what the adjusted radius starts from
        // (`npc_notice_radius`), what the flat test of `retail_senses` off
        // measures, and -- at 0, most of the starting areas' creatures --
        // a creature that starts nothing, as the Sickly Goblin's class
        // radius of 0 does (`aggressive`, below): it notices nobody, players
        // or guards, and still fights back when hit.
        auto own_temper = aoc::world::temper(npc->behaviour, definition->intelligence);
        if (data_temper) {
            if (const auto spawn = npc_spawn_aggro_radius(*npc)) own_temper.aggro_radius_cm = *spawn;
            if (const auto leash_override = npc_spawn_leash_radius(*npc))
                own_temper.leash_distance_cm = *leash_override;
        }
        const auto intelligence = data_temper
            ? aoc::world::NpcAggro::limited(own_temper, retail_notice ? 0.0 : ai.notice.cap_cm, leash_cap)
            : own_temper;
        // Creatures it is an enemy of (docs/creature-ai.md, "Guards";
        // npc_guards.inl): a guard's NPC gather on its own beat -- every
        // 10 s, 2 s while it fights or after it spotted one -- and a
        // creature that starts fights noticing the guards near it, through
        // the same senses. Whoever it notices is on its map from here on.
        if (scanning && guards_on()) {
            notice_npcs(*npc, intelligence, now);
            standing = npc_aggro_.find(actor);
        }
        // A creature that does not *start* fights still finishes one it
        // was dragged into. The Sickly Goblin -- `Goblin_LanguidGoblin`,
        // `AggroRadius` 0 -- stood still under a beating because this
        // line used to ask `aggressive()` and skip it outright: its hate
        // map fills from `blame`, never from proximity, and until it has
        // one there is nothing here for it to do.
        if (!intelligence.aggressive() && !standing) continue;
        // Whom it notices (docs/creature-ai.md, "Notice"): retail's own
        // test with `notice.retail_senses` -- 3D within its adjusted
        // radius, then seen in its cone or heard all round
        // (`aoc::world::perceives_unprovoked`) -- and only of the players
        // its last gather found (`notice.detection_interval`,
        // `NpcDetection`), gathered when first asked this pass.
        //
        // Cheapest first, since every idle creature in the world is asked
        // on every scan: a player beyond its farther sense in 3D can be
        // neither seen nor heard, whatever its gather or its radius says,
        // so nothing else -- the gather, the adjusted radius, its facing --
        // is looked up until somebody is that near. A creature's first
        // gather therefore falls when somebody first comes near it, its
        // phase after that (`NpcDetection::candidates`).
        const double senses_cm =
            std::max(intelligence.sight_enabled ? intelligence.sight_radius_cm : 0.0,
                     intelligence.hearing_enabled ? intelligence.hearing_radius_cm : 0.0);
        const auto within_senses = [&](const aoc::world::Contender& who) {
            const double dx = who.x_cm - npc->x, dy = who.y_cm - npc->y, dz = who.z_cm - npc->z;
            return dx * dx + dy * dy + dz * dz < senses_cm * senses_cm;
        };
        std::optional<aoc::world::NpcPose> facing;
        const auto pose = [&]() -> const aoc::world::NpcPose& {
            if (!facing) facing = aoc::world::NpcPose{npc->x, npc->y, npc->z, npc_facing(*npc)};
            return *facing;
        };
        std::optional<double> adjusted;
        const auto notice_radius = [&]() {
            if (!adjusted) adjusted = npc_notice_radius(*npc, intelligence).radius_cm;
            return *adjusted;
        };
        // Heard or seen, and then in sight (`sight.notice`; round 2): retail
        // ANDs IsWithinLineOfSight after the senses (protocol-ref), cached
        // 2 s per creature and player, from its eye to their actor centre
        // and once more to the top of their capsule within 80 m
        // (npc_sight.inl) -- so a player heard through a wall is not
        // noticed either (`aoc::world::notices_in_sight`).
        const bool notice_sight = ai.sight.asks(ai.sight.notice);
        const auto sees_fn = [&](const aoc::world::Contender& who) {
            return npc_sees_player(*npc, who, false, true, now);
        };
        std::optional<aoc::world::NpcSeesPredicate> sees;
        if (notice_sight) sees.emplace(std::ref(sees_fn));
        const aoc::world::NpcSeesPredicate* sight_test = sees ? &*sees : nullptr;
        // Stealth perception (`UCombatHelper::StealthPerceptionCheck`,
        // world/stealth_perception.h): the last step of retail's test
        // (protocol-ref). `NpcAggro::choose` asks it of a
        // notice and of the target it keeps (`perceives`, below); a gather
        // asks it of a player it does not know yet.
        const auto stealth_sees = [&](const aoc::world::Contender& who) -> bool {
            // Fast path: non-stealthed majority skips WorldState lock and effect checks completely.
            // Players who entered this tick stealthed still re-read live (zero-alloc) so a mid-tick
            // hit that breaks stealth takes effect immediately on the same pass.
            if (npc_stealthed_keys_.empty() || !npc_stealthed_keys_.count(who.key)) return true;
            aoc::world::StealthGeometry geometry;
            geometry.observer_x = npc->x; geometry.observer_y = npc->y; geometry.observer_z = npc->z;
            geometry.observer_yaw_deg = npc_facing(*npc);
            geometry.stealther_x = who.x_cm; geometry.stealther_y = who.y_cm;
            geometry.stealther_z = who.z_cm;
            const double perception_level =
                aoc::world::npc_stealth_perception_level(definition->stat_scaling, npc->level);
            return character_states_.read(who.key, [&](const aoc::world::Character& character) {
                return aoc::world::perceives_stealther(character, geometry, perception_level);
            }).value_or(true);
        };
        // Retail's admission at a gather (`notice.gather_perceives`; aggro
        // calibration C1, world/npc_perception.h): a player it does not
        // know is listed -- and known from then on -- only if the whole
        // test passes at that moment, the way it faces now; one it knows
        // is listed untested. So a creature first notices somebody only on
        // its 2 s beat, not the instant they cross the edge of its radius.
        const auto gather_admits_fn = [&](const aoc::world::Contender& who) {
            return who.alive && !who.unnoticeable && within_senses(who) &&
                   aoc::world::notices_in_sight(intelligence, notice_radius(), pose(), who, sight_test) !=
                       aoc::world::NpcSense::None &&
                   stealth_sees(who);
        };
        const std::vector<std::string>* gathered = nullptr;
        const auto candidates = [&]() -> const std::vector<std::string>* {
            if (!retail_notice || !ai.notice.detection_interval) return nullptr;
            if (!gathered) {
                if (ai.notice.gather_perceives) {
                    const aoc::world::NpcDetection::Perceive gather_admits(std::ref(gather_admits_fn));
                    gathered = &npc_detection_.candidates(actor, intelligence, pose(), world, now, &gather_admits);
                } else {
                    gathered = &npc_detection_.candidates(actor, intelligence, pose(), world, now, nullptr);
                }
            }
            return gathered;
        };
        const auto noticer_fn = [&](const aoc::world::Contender& who) {
            if (!who.alive || who.unnoticeable || !within_senses(who)) return false;
            if (const auto* list = candidates();
                list && std::find(list->begin(), list->end(), who.key) == list->end())
                return false;
            return aoc::world::notices_in_sight(intelligence, notice_radius(), pose(), who, sight_test) !=
                   aoc::world::NpcSense::None;
        };
        const auto would_notice = [&](const aoc::world::Contender& who) {
            return retail_notice ? noticer_fn(who) : npc_aggro_.notices(intelligence, npc->x, npc->y, npc->z, who);
        };
        // A guard protects the friendly players its own notice test passes
        // (bProtectFriendlyPlayers; npc_guards.inl), on the scanning passes
        // its player gather is asked on anyway.
        if (scanning && guards_on() && definition->intelligence.protect_friendly_players) {
            const std::function<bool(const aoc::world::Contender&)> noticed(std::ref(would_notice));
            protect_noticed_players(*npc, world, noticed, now);
        }
        // The cheap question first, so a world full of goblins nobody is
        // near costs one distance check each rather than a catalog walk.
        // Only asked of a creature with no grudge: one that holds one is
        // in a fight already, and who is near is its hate map's question.
        // Nobody it evaded and still ignores counts (`NpcAggro::ignore_noticing`).
        if (!standing && std::none_of(world.begin(), world.end(), [&](const auto& who) {
                return would_notice(who) && !npc_aggro_.noticing_ignored(actor, who.key, now);
            }))
            continue;
        // Whom the design data lets it harm (world/relationships.h),
        // asked only now that somebody is near or it holds a grudge, and
        // once per class (`player_relationship_of`; a creature a dialogue has
        // changed the alignments of is worked out again). It used to be the attack
        // table's alone: anything with an entry fought everyone. A guard
        // may harm a player only once the player is on its hate map, so
        // it notices nobody and finishes the fights a player starts; a
        // villager may never harm one, so whatever its lineage swings it
        // has nothing to swing at a player and only lets go of a grudge.
        const auto relationship = player_relationship_of(*npc, *definition);
        const auto hostility = relationship.hostility;
        // A Combatant or Corrupted player is asked about as they stand now (`flagged_relationship`): a town guard
        // notices and fights them, where it only finishes a plain player's fight. Every other key keeps the class's
        // answer. `starts_on` is whether it puts that one on its map unprovoked, `hunts_flagged` whether one it
        // would start on is near.
        const auto toward = [&](const std::string& key) -> std::optional<PlayerRelationship> {
            const auto it = flagged.find(key);
            return it == flagged.end() ? std::nullopt : flagged_relationship(*npc, *definition, *it->second);
        };
        const auto starts_on = [&](const std::string& key) {
            const auto flagged_one = toward(key);
            return flagged_one ? flagged_one->hostility.starts : hostility.starts;
        };
        const bool hunts_flagged =
            !flagged.empty() && !hostility.notices_strangers(intelligence) &&
            std::any_of(world.begin(), world.end(), [&](const aoc::world::Contender& who) {
                const auto flagged_one = toward(who.key);
                return flagged_one && flagged_one->hostility.notices_strangers(intelligence) && would_notice(who);
            });
        if (!standing && !hostility.notices_strangers(intelligence) && !hunts_flagged) continue;
        // What it swings -- nothing, for a class with no entry in the
        // file or none of whose swings resolve (`npc_rotation`), and
        // nothing at a player for one that may not harm them.
        //
        // Nor for a creature that is neither a player's enemy by alignment
        // (`MonsterDefinition::player_enemy`, NPC_PlayerEnemy) nor one
        // whose own relationship to a player, as the design data defines
        // it, starts fights. A guard replaces its alignment list without
        // NPC_PlayerEnemy and only finishes a fight a player starts, and a
        // hunting or tamable animal carries its own alignment; here a
        // guard that was hit swung back and chased to its 60 m leash. The
        // playtest branch let only a player's enemy act at all (66dda67f,
        // "friendly creatures stand still", verified live: a guard with
        // its 100 m aggro radius had been following players out of town),
        // so guards, villagers and hunting animals stand where they were
        // placed, hit or not. Merge of develop, 2026-09-27: kept that for
        // every creature that would only finish a fight, or whose
        // relationship the data leaves undefined -- but not for one the
        // data defines as starting fights with players without the
        // alignment (201 of the 916 classes lack it, cultists and a few
        // bandit and golem variants among them), which develop's engine
        // lets fight and the playtest brain, which could not read a
        // relationship, never had the means to tell apart. Like a deer,
        // a creature that may not act keeps a grudge and lets it go.
        // The same gate the fight-back audit applies (world/npc_fight_back.h).
        const bool may_swing = aoc::world::may_swing_at_player(fight_back_gate(*definition, relationship));
        // The same gate for one player: a flagged one's own answer, everybody else the class's.
        const auto may_swing_on = [&](const std::string& key) {
            const auto flagged_one = toward(key);
            return flagged_one ? aoc::world::may_swing_at_player(fight_back_gate(*definition, *flagged_one))
                               : may_swing;
        };
        const bool swings_flagged =
            !flagged.empty() && std::any_of(world.begin(), world.end(), [&](const aoc::world::Contender& who) {
                return flagged.count(who.key) && may_swing_on(who.key);
            });
        // And at creatures (docs/creature-ai.md, "Guards"; npc_guards.inl):
        // a fighter -- a guard -- whatever it may do to a player, and any
        // armed creature whose map names a creature (one that struck it,
        // one it noticed). Whom each swing may be at is its target's own
        // question (`swings_at`, below): a guard's never a plain player.
        const bool holds_creature =
            standing && std::any_of(standing->hate.begin(), standing->hate.end(),
                                    [](const auto& entry) { return aoc::world::is_npc_key(entry.first); });
        const bool fights_creatures =
            guards_on() && (holds_creature ? npc_armed(*npc) : npc_can_fight_npcs(*npc));
        const bool armed = may_swing || fights_creatures || swings_flagged;
        const auto* rotation = armed ? npc_rotation(*definition) : nullptr;
        // Its StateTree's own plan, where it has one whose options swing
        // (`attacks.tree_plans`, abilities/npc_attack_plan.h): what it
        // swings and when, how close it chases and its leash's own delay,
        // walk and reset. Without one, the legacy rotation, chase and
        // leash, as before.
        const auto* plan = armed ? npc_plan(*npc) : nullptr;
        const auto* planned = plan ? npc_plan_rotation(*definition) : nullptr;
        if (!planned) plan = nullptr;
        // Nor for a creature with nowhere to show a swing. Without its
        // ability component nobody sees one, and a swing nobody sees
        // must not land either -- so it is refused here, before anything
        // can start the clock the blow falls on. Refused only when the
        // swing was announced, the blow still fell: health taken, the
        // number drawn, no animation sent (review of !23).
        if ((rotation || planned) && !npc->ability_guid) {
            if (mute_creatures_.insert(definition->archetype).second)
                spdlog::warn("[Combat] {} has no ability component to swing from; it will not swing",
                             definition->archetype);
            rotation = nullptr;
            plan = nullptr;
            planned = nullptr;
        } else if (armed && !rotation && !planned && swingless_classes_.insert(definition->class_path).second) {
            // One that may swing, with somebody near or a grudge, and
            // nothing to swing: said once per class rather than left to be
            // noticed as a creature that stands idle while it is hit, which
            // is all it can do (bug #2, 2026-10-09: every Highwayman
            // Arsonist and Healer, until a shot counted as a blow).
            spdlog::info("[Combat] {} ({}) may fight but has nothing to swing: no StateTree plan of its own that "
                         "swings{} and no legacy rotation that lands a blow, so it only keeps and lets go of its "
                         "grudges", definition->archetype, definition->class_path,
                         creature_ai().attacks.tree_plans ? "" : " (attacks.tree_plans is off)");
        }
        // A creature that cannot swing is looked at only to keep or let
        // go of the grudge a blow gave it, which is a question for the
        // scanning passes -- nothing about it changes between them. It
        // used to be skipped before that question was asked, so a deer
        // a player hit and walked away from stayed angry, and on the
        // list looked at every tick, until it died (review of !23).
        // `let_go` keeps the grudge to the leash, adds nobody for coming
        // close to a creature that could never swing at them, and
        // forgets the creature once its map is empty; a creature without
        // a grudge is not given one.
        // A GM spawn on the queue path (`spawn_for_gm`: a bot's body, or any
        // spawn on a server with no world population; a creature class's, a
        // `!spawn` template's and a dummy's stand in the population and are
        // everyone's) is open only on the connection that spawned it
        // (`watching`): it can chase and swing at nobody else, so nobody
        // else goes on its map. A stranger who won a tie, or who hit it
        // with an area, left it standing idle, and in a fight. Pets and
        // mounts are asked through their owner's connection (`hate_client`):
        // their own hate keys are not player connections.
        std::vector<aoc::world::Contender> spawner;
        const bool gm_spawned = !population_actors_.count(actor) && gm_spawn(*npc);
        if (gm_spawned)
            for (const auto& one : world)
                if (const auto* client = hate_client(one.key); client && opened_here(*client, *npc))
                    spawner.push_back(one);
        const std::vector<aoc::world::Contender>* listed = gm_spawned ? &spawner : &world;
        // The creatures its map names, beside the players: a guard's
        // goblin, a goblin's guard (docs/creature-ai.md, "Guards";
        // `add_npc_contenders`). One that is gone or dead is not among
        // them, and `choose` takes it off the map.
        std::vector<aoc::world::Contender> with_creatures;
        if (holds_creature) {
            with_creatures = *listed;
            add_npc_contenders(actor, with_creatures);
            listed = &with_creatures;
        }
        const auto& contenders = *listed;
        // Whom it may swing at, of those its map holds: a player only as
        // its relationship to that player says (`may_swing_on`) -- for a
        // guard, a Combatant or Corrupted one and never a plain one -- and a
        // creature it is IsEnemy of with it on its map
        // (`npc_may_harm_npc`). One it may not is kept on the map and never
        // picked, as a stealthed player is (`perceives`, below).
        const auto swings_at = [&](const std::string& key) -> bool {
            if (const auto other = aoc::world::npc_of(key)) {
                const auto* victim = npc_combat().find(*other);
                return victim && npc_may_harm_npc(*npc, *victim);
            }
            return may_swing_on(key);
        };
        // Whoever the creature has neither reached nor been hit by for
        // 20 s is let go (`NpcAggro::give_up`), on a scanning pass, before
        // the map is looked at: the playtest brain's give-up, which ended
        // a chase that could not close. Asked of a creature that cannot
        // swing too -- nobody is ever in its reach, so what keeps the
        // striker on a deer's map is striking it, and a player who hit
        // one and walked on is out of its fight, and out of combat
        // (`hated_by_any`), 20 s later rather than 60 m later. A map it
        // empties is a fight that had somebody and lost them all, which
        // leashes (`read_fight`): to where the fight began, noticing
        // nobody on the way, and whole again on arrival
        // (`arrive_at_leash_point`) -- what the playtest brain's walk
        // home after a give-up did (merge of 2026-10-01).
        //
        // Off by default since hotfix 2 (`give_up.enabled`) for a creature
        // that fights: retail has no such rule -- one that cannot reach its
        // target leashes through the unreachable clock, one that can keeps
        // fighting to its leash -- and a player who hit a creature and
        // stood off out of its reach was let go of after 20 s rather than
        // chased. Kept for one that can never swing (a deer, a guard, a
        // villager, SERVER): nothing else lets its grudge go short of its
        // whole LeashDistance, and the player stays in combat until then.
        const bool passive_tracked_add = [&] {
            if (rotation || planned || !creature_adds_ || !creature_adds_->is_tracked(actor)) return false;
            const auto instigator = creature_adds_->instigator_of(actor);
            if (!instigator) return false;
            const auto* owner = npc_combat_.find(*instigator);
            const auto* owner_fight = npc_aggro_.find(*instigator);
            return owner && owner->alive() && owner_fight && !owner_fight->hate.empty();
        }();
        if (standing && scanning && !passive_tracked_add && (ai.give_up.enabled || (!rotation && !planned)))
            for (const auto& key : npc_aggro_.give_up(actor, now, ai.give_up.seconds)) {
                spdlog::info("[Combat] {} gives up on {}: neither in its reach nor hitting it for {:.0f} s",
                             npc->id, key, ai.give_up.seconds);
            }
        // A creature it let go of everybody is whole again
        // (`heal.on_let_go`): a deer or a guard hit and walked away from
        // is not left at partial health until it dies (docs/creature-ai.md).
        if (!rotation && !planned) {
            if (standing && scanning && !passive_tracked_add) {
                npc_aggro_.let_go(actor, intelligence, npc->x, npc->y, npc->z, contenders, now);
                if (creature_ai().heal.on_let_go && !npc_aggro_.find(actor) && restore_full_health(*npc))
                    spdlog::info("[Combat] {} lets go of everyone: full health", npc->id);
            }
            continue;
        }
        auto& fight = npc_aggro_.fight(actor);
        // Stealth perception, asked of `choose` as a per-creature
        // predicate (`NpcAggro::choose`, "perceives"): a contender this
        // creature cannot see through their stealth is skipped as a
        // target, the probe's own reading of `UCombatHelper::
        // StealthPerceptionCheck` and its callers (protocol notes
        // client_routine.txt, client_routine.txt; world/stealth_perception.h).
        // Position comes off `contenders`, the same list `choose` walks,
        // so a key it does not carry this tick -- already dropped by
        // `within_hate_reach` -- is not asked and defaults to perceived,
        // as before this fix.
        //
        // Built every tick, not only a scanning one: `choose` only asks
        // it on a scan, but a held `fight.target` is asked again below,
        // on the seven ticks between scans too, so a swing does not
        // start at somebody who went Hidden or Detected since the last
        // one (review of this fix; the probe's own `AoCSTE_
        // UpdateMostHated` re-picks on every update, not only a scan's
        // worth of them).
        // And whom it may swing at at all (`swings_at`): a guard's player,
        // a goblin its relationship does not let it harm, stay on the map
        // unpicked the same way.
        const auto perceives_fn = [&](const std::string& key) -> bool {
            if (!swings_at(key)) return false;
            const auto who = std::find_if(contenders.begin(), contenders.end(),
                                          [&](const auto& one) { return one.key == key; });
            if (who == contenders.end()) return true;
            return stealth_sees(*who);
        };
        const std::function<bool(const std::string&)> perceives(std::ref(perceives_fn));
        // The operator's melee scale applies, the same one a player's
        // swing honours (abilities/combat_settings.h).
        const auto reach = [&](const aoc::abilities::NpcSwing& swing) {
            return swing.reach_cm * config_.combat.melee_reach_scale;
        };
        // How the target is picked (`aoc::world::ChooseRule`;
        // docs/creature-ai.md, "Notice" and "Target"): retail's notice
        // test above, nobody new while the map holds anybody
        // (`notice.not_while_fighting`), and the soft claim with threat in
        // one column (`targeting.soft_claim`), the record's own constants.
        std::vector<std::string> noticed;
        aoc::world::ChooseRule choose_rule;
        std::optional<std::function<bool(const aoc::world::Contender&)>> noticer;
        if (retail_notice && flagged.empty()) {
            noticer.emplace(std::ref(noticer_fn));
            choose_rule.noticer = &*noticer;
        }
        // With a flagged player near, each one is noticed only if it starts on them (`starts_on`): a guard puts
        // the Corrupted player on its map and still nobody plain.
        const auto flagged_noticer_fn =
            [&](const aoc::world::Contender& who) { return starts_on(who.key) && would_notice(who); };
        std::optional<std::function<bool(const aoc::world::Contender&)>> flagged_noticer;
        if (!flagged.empty()) {
            flagged_noticer.emplace(std::ref(flagged_noticer_fn));
            choose_rule.noticer = &*flagged_noticer;
        }
        const bool starts_any = hostility.starts || hunts_flagged;
        choose_rule.notice_only_when_idle = ai.notice.not_while_fighting;
        choose_rule.soft_claim = ai.targeting.soft_claim;
        {
            const auto& constants = creature_ai_records().constants();
            choose_rule.noticed_threat = ai.targeting.soft_claim ? static_cast<float>(constants.initial_threat) : 0.0f;
            choose_rule.claim_switch_ratio = constants.soft_claim_switch_threshold;
            choose_rule.claim_end_health = constants.soft_claim_end_at_health;
        }
        choose_rule.health_fraction =
            npc->max_health > 0 ? static_cast<double>(npc->health) / static_cast<double>(npc->max_health) : 1.0;
        choose_rule.noticed = &noticed;
        // Said once per player noticed, with how and at what radius.
        const auto say_noticed = [&]() {
            for (const auto& key : noticed) {
                const auto who = std::find_if(world.begin(), world.end(),
                                              [&](const auto& one) { return one.key == key; });
                if (who == world.end()) continue;
                say_unseen_hate(*npc, key, clients_.find(aoc::world::hate_connection(key)), "a notice",
                                [&](const aoc::world::Contender& one) {
                                    return npc_sees_player(*npc, one, false, true, now);
                                });
                const double d = std::sqrt((who->x_cm - npc->x) * (who->x_cm - npc->x) +
                                           (who->y_cm - npc->y) * (who->y_cm - npc->y) +
                                           (who->z_cm - npc->z) * (who->z_cm - npc->z));
                if (retail_notice) {
                    const auto& radius = npc_notice_radius(*npc, intelligence);
                    // With the gather's admission (`notice.gather_perceives`):
                    // whether this is the first meeting, at its beat, or
                    // a player it knows from before, tested every scan.
                    const char* met = "";
                    if (ai.notice.detection_interval && ai.notice.gather_perceives)
                        met = npc_detection_.admitted_at_last_gather(actor, key) ? ", met at its gather"
                                                                                 : ", known";
                    // And where its radius came from: its spawn's own
                    // AggroRadius (`notice.spawn_override`) or its class's.
                    spdlog::info("[Combat] {} notices {} at {:.1f} m ({}{}{}, level {:.0f}{}, radius {:.0f} cm{})",
                                 npc->id, key, d / 100.0,
                                 aoc::world::describe_sense(
                                     aoc::world::perceives_unprovoked(intelligence, notice_radius(), pose(), *who)),
                                 notice_sight && npc_sight().has_data() ? ", in sight" : "", met, radius.level,
                                 radius.set_level ? " from its set" : "", radius.radius_cm,
                                 radius.asset   ? " from its population asset"
                                 : radius.spawn ? " from its spawn"
                                                : " from its class");
                } else {
                    spdlog::info("[Combat] {} notices {} at {:.1f} m (flat, radius {:.0f} cm{})", npc->id, key,
                                 d / 100.0, intelligence.aggro_radius_cm,
                                 npc_spawn_aggro_radius(*npc) ? " from its spawn" : "");
                }
            }
            noticed.clear();
        };
        // A swing already in flight runs to its end whatever happens to
        if (plan && plan->firebrand) {
            firebrand_encounter().tick(actor, now, fight.dragon);
            if (fight.dragon.return_to_takeoff_owed && !fight.swinging) {
                firebrand_encounter().land_at_takeoff(actor, fight.dragon);
            }
            npc = npc_combat().mutable_find(actor);
            if (!npc || !npc->alive() || !npc_aggro_.find(actor)) continue;
        }
        if (tumok_mushrooms_ && tumok_mushrooms_->tick_active_grab(actor, now)) {
            continue;
        }
        // the hate map: the client is playing the animation either way.
        if (fight.swinging) {
            // A swing pauses the no-contact clock; the unreachable clock
            // runs on as its move request left it (world/npc_evade.h) --
            // retail's ANPCCharacter tick pauses for no task
            // (protocol notes).
            npc_evade_.hold(actor, now, ai.evade_rule());
            // The hate map is still revisited on a scanning pass, so a
            // target who died or left is off it before the blow falls
            // (below). One that may not harm a stranger -- a guard --
            // puts nobody on its map for walking up, and the player who
            // hit it stays on it until it is out of `within_hate_reach`.
            if (scanning) {
                npc_aggro_.choose(actor, intelligence, npc->x, npc->y, npc->z, contenders, now,
                                  starts_any, &perceives, aoc::world::NpcAggro::kHateEntryPruneCm,
                                  choose_rule);
                say_noticed();
            }
            // Which of the creature's swings this is: the plan option it
            // was thrown for (`NpcFight::current_option`), or the one the
            // legacy throw counted, plain or a timer's own
            // (abilities/npc_swing_cycle.h). The montage runs at rate one
            // (that is what the confirmation sends), so its own seconds
            // are wall seconds and nothing stretches them.
            const aoc::world::NpcPlanOption* option_in_flight = nullptr;
            const aoc::abilities::NpcSwing* swing_ptr = nullptr;
            if (fight.current_option) {
                const auto index = *fight.current_option;
                if (planned && index < planned->swings.size() && planned->swings[index]) {
                    swing_ptr = &*planned->swings[index];
                    option_in_flight = &plan->options[index];
                }
            } else if (fight.alert_ability) {
                // Its look's own ability (#1829): a rear-up, a pound.
                if (const auto* entry = npc_class_plan(*npc->monster_definition))
                    if (const auto it = entry->alert_swings.find(*fight.alert_ability); it != entry->alert_swings.end())
                        swing_ptr = &it->second;
            } else if (rotation) {
                swing_ptr = &aoc::abilities::swing_in_flight(fight, *rotation);
            }
            if (!swing_ptr) {
                // Nothing this creature can still name was thrown (its
                // class changed under it): nothing lands, and the swing
                // runs out on its own clock.
                npc_aggro_.drop_swing(actor);
                if (npc_aggro_.swing_over(actor, now)) fight.current_option.reset();
                continue;
            }
            const auto& swing = *swing_ptr;
            // A lock that forbids acting, landing mid-swing, cuts it short
            // (#834): retail ends the creature's use in the very packet the
            // lock arrives, and a blow not yet fallen never falls (a Fighter's
            // Wallop trip on a Bandit_Raider_Strike, a Tank's stun on a
            // Minotaur's AxeStrike; docs/creature-ai.md). The end goes out
            // below, as any swing's (`end_npc_attack`), and the swing ends
            // as its option says an interrupted one does (`finish_swing`,
            // #1233).
            const bool immune = aoc::world::ignores_crowd_control(npc->monster_definition);
            bool interrupted = !immune &&
                aoc::world::locks_abilities(npc->status, now, effect_records(), crowd_control_records());
            // Per-ability CC filters (Silence disabling ability.special/ability.archetype such as Soultheft, Disarm
            // disabling weapon swings) have animation_request == "None" so locks_abilities stays false (#1327).
            if (!interrupted && !immune) {
                if (const auto* ability = ability_catalog().find(swing.ability_id)) {
                    const auto disabled = aoc::combat::NpcSilencePolicy::disabling_effect_for_npc(
                        *ability, npc->status.effects, effect_records(), crowd_control_records(),
                        now, swing.cast_duration);
                    interrupted = disabled.effect != nullptr && !disabled.unresolved;
                }
            }
            if (interrupted) npc_aggro_.cut_swing(actor, now);
            // What stops the blow: whoever it was aimed at is off the
            // hate map -- out of `within_hate_reach`, dead, or logged
            // out -- or is out of what it is landed by when it falls: its
            // volume, its gate's distance, or its lock-on record's own
            // validity (`lands_on_aimed`, `attacks.lock_on_validity`).
            // Neither stops the animation, and the update that closes
            // the use still goes out.
            if (!fight.struck.empty() && !fight.hate.count(fight.struck))
                npc_aggro_.drop_swing(actor);
            const auto struck = fight.struck;
            // `AoCAnimNotify_TargetSnapshot` freezes target location for target-directed
            // lunges (`Toad_GreatLeap`, `Dunir_Fighter_AnvilSlam`, `Hawk_Raid`, `Raven_Raid`)
            // and `OFFSET_AoE` volumes (`ChainsOfSilence`, `ChainsofSuffocation`,
            // `BloodCultist_RottenEruption`) at the authored notify time (client protocol-ref).
            if (fight.snapshot_owed && now >= fight.snapshot_at) {
                fight.snapshot_owed = false;
                fight.snapshot_taken = true;
                if (!struck.empty()) {
                    const auto snap_target = std::find_if(contenders.begin(), contenders.end(),
                                                          [&](const auto& one) { return one.key == struck; });
                    if (snap_target != contenders.end() && snap_target->alive) {
                        fight.snapshot_x = snap_target->x_cm;
                        fight.snapshot_y = snap_target->y_cm;
                        fight.snapshot_z = snap_target->z_cm;
                    }
                }
            }
            // This swing's own lunge window, if it has reached one and
            // still has somewhere to go: aimed afresh at the struck
            // target's own live position every tick, the same way a
            // chase is (`lunge`, npc_movement.inl). Dropped the same
            // moment its landings are, above, since there is nobody left
            // to lunge toward -- and a lunge already under way stops
            // where it is, rather than sliding on toward the place the
            // target stood until its time runs out (a logout, or a scan
            // that pruned a corpse, 0.2 s into `Wolf_Pounce`, left it
            // going another 0.27 s at 2500 cm/s: about six metres).
            if (struck.empty()) {
                stop_chase(*npc);
            } else if (const auto window = npc_aggro_.lunge_now(actor, now)) {
                const auto lunge_target = std::find_if(contenders.begin(), contenders.end(),
                                                       [&](const auto& one) { return one.key == struck; });
                if (lunge_target != contenders.end() && lunge_target->alive) {
                    // A lunge that homes on its target does not follow one
                    // already past its gate and the lock-on grace when it
                    // opens (`attacks.lunge_within_reach`, #1655): the swing
                    // is cut there, nothing of it lands, and its end goes out
                    // below. Raven_Raid's constant-time dive otherwise
                    // reached a rider anywhere within its 0.4 s window.
                    const auto lunge_cap = [&]() -> std::optional<double> {
                        if (!ai.attacks.lunge_within_reach || window->fixed || !option_in_flight)
                            return std::nullopt;
                        const double radii = npc_body_radius(*npc) + aoc::world::kPlayerCapsuleRadiusCm;
                        const double gate = aoc::abilities::landing_edge_cm(*option_in_flight, swing, radii)
                            * config_.combat.melee_reach_scale;
                        return aoc::abilities::lock_on_max_distance_cm(option_in_flight, gate, radii,
                                                                       ai.attacks.lock_on_max_grace_cm, false, 0.0);
                    }();
                    const double lunge_distance = std::hypot(lunge_target->x_cm - npc->x,
                                                             lunge_target->y_cm - npc->y,
                                                             lunge_target->z_cm - npc->z);
                    if (lunge_cap && !(lunge_distance <= *lunge_cap)) {
                        spdlog::info("[Combat] {}'s {} is cut: {} is {:.0f} cm off when its lunge opens, past its"
                                     " {:.0f} cm", npc->id, swing.ability, struck, lunge_distance, *lunge_cap);
                        npc_aggro_.cut_swing(actor, now);
                        stop_chase(*npc);
                    } else if (window->fixed) {
                        // A charge goes where its target stood when it began
                        // (`begin_npc_swing`), not after them.
                        auto toward = *lunge_target;
                        toward.x_cm = window->toward_x;
                        toward.y_cm = window->toward_y;
                        toward.z_cm = window->toward_z;
                        toward.floor_grounded = false;
                        lunge(*npc, toward, *window);
                    } else if (fight.snapshot_taken) {
                        // `AoCAnimNotify_TargetSnapshot` froze the lunge destination
                        // on the client (protocol-ref): match that landing point.
                        auto toward = *lunge_target;
                        toward.x_cm = fight.snapshot_x;
                        toward.y_cm = fight.snapshot_y;
                        toward.z_cm = fight.snapshot_z;
                        toward.floor_grounded = false;
                        lunge(*npc, toward, *window);
                    } else {
                        lunge(*npc, *lunge_target, *window);
                    }
                } else {
                    stop_chase(*npc);   // nobody left to lunge toward
                }
            } else if (option_in_flight && plan &&
                       !aoc::abilities::stops_for_swing(*option_in_flight, ai.attacks.stop_per_ability)) {
                // A swing that walks on -- its tree's UseAbility does not
                // stop movement: the goblin's Left/RightSwing, the bear's
                // bites and swings, the skeleton's axe swings (stage 3
                // M3) -- keeps its chase aimed at whom it swings at,
                // every tick, the way the chase itself is (`chase`,
                // `grounded_chase`): a UseAbility that does not stop
                // movement leaves its move toward the goal actor going
                // (INFERRED). The walker used to keep the goal of the
                // last tick before the swing, run short of where a moving
                // target had since gone, and stop and park in the middle
                // of the swing (review of hotfix 2, finding 3). Only a
                // chase walker already running is aimed -- a creature
                // that swung standing does not start walking -- and
                // never a lunge's.
                const auto walking = npc_walkers_.find(actor);
                const bool already_chasing = walking != npc_walkers_.end() && walking->second.chase;
                // A stop_movement=false follow-up (e.g. GoblinFlayer_SeveringSpin after stop_movement=true
                // ManicSneer, #1970) walks smoothly into its hit volume instead of standing still or teleporting.
                const bool follow_up_chasing = !already_chasing && walking == npc_walkers_.end() &&
                                               option_in_flight->via == aoc::world::NpcPlanOption::Via::FollowUp;
                if (already_chasing || follow_up_chasing) {
                    const auto chased = std::find_if(contenders.begin(), contenders.end(),
                                                     [&](const auto& one) { return one.key == struck; });
                    if (chased != contenders.end() && chased->alive) {
                        auto stop = plan_chase_stop(*npc, *plan, aoc::world::is_npc_key(chased->key));
                        if (follow_up_chasing && swing.reach_from_record && swing.reach_cm > 0.0) {
                            const double edge_stop = std::max(0.0, swing.reach_cm - npc->body_radius_cm);
                            stop.reach_cm = std::min(stop.reach_cm, swing.reach_cm);
                            if (stop.arrival_edge_cm) *stop.arrival_edge_cm = std::min(*stop.arrival_edge_cm, edge_stop);
                        }
                        chase(*npc, *chased, stop);
                    }
                }
            }
            // Its turn runs beside its swing (`chase.turn_rate_deg_s`; aggro
            // calibration C4): the AoC Rotate To of the option's state is a
            // task of that state, as its UseAbility is, so a creature
            // standing in its swing goes on turning toward whom it swings
            // at, at that option's own speed (`swing_turn_rate`) -- the
            // goblin's basic swing barely, at one degree a second, the
            // wolf's Bite at 360 -- and its blow is dealt where it faces
            // then. Only for as long as that Rotate To turns it
            // (`NpcPlanOption::turn_for_s`, counted from when the task was
            // entered, `NpcFight::turn_began`: the swing's start, or the
            // start of the swing before it for a follow-up whose edge
            // `keeps_turn`): the minotaur's Earth Split follows for its
            // first 0.5 s and then holds its facing, so its cone falls where
            // it faced then and a player who has stepped aside is out of it
            // (docs/creature-ai.md, "Turning: for how long"). A walk under
            // way (a lunge, a swing that walks on) faces its own way. Not
            // under a lock that forbids acting.
            if (ai.chase.turn_rate_deg_s > 0 && !struck.empty()) {
                const auto turning_to = std::find_if(contenders.begin(), contenders.end(),
                                                     [&](const auto& one) { return one.key == struck; });
                const double turned_s = std::chrono::duration<double>(now - fight.turn_began).count();
                if (turning_to != contenders.end() && turning_to->alive && !interrupted)
                    face_target(*npc, *turning_to, now, swing_turn_rate(option_in_flight, turned_s));
            }
            // A held montage's jump out of its loop, once this clock reaches
            // its resume point -- not for a swing a lock already cut short
            // (`release_npc_attack`; #1031).
            if (fight.release_owed && now >= fight.release_at && now < fight.ends_at) {
                fight.release_owed = false;
                fight.released = release_npc_attack(*npc, swing, fight);
            }
            // Post-AoCAnimEnd conditional branch counter effect (e.g. FlameElemental_FlameRush_Counter
            // at 2.4156 s) and montage branch jump (e.g. Erupt at 2.4667 s) (#1872).
            if (fight.tail_effect_owed && now >= fight.tail_effect_at) {
                fight.tail_effect_owed = false;
                if (const auto* rec = effect_records().find_by_id(fight.tail_effect_id)) {
                    const auto [held, seconds] = hold_npc_montage_effect(npc_combat_, actor, *rec);
                    if ((!rec->hidden() || rec->has_fx()) && !clients_.empty()) {
                        for (const auto& shown : held.added) show_npc_effect(actor, shown, seconds);
                    }
                }
            }
            // Self-applied montage effect notifies (`UAoCAnimNotify_Effect` /
            // `UAoCAnimNotifyState_Effect`, e.g. `BanditCaptain_Taunt` shield defense boost,
            // `Dunir_Tank_Scorch` / `ClayDunzenkell_Tank_Scorch` dispellable fire aura).
            if (!interrupted) {
                while (fight.montage_effects_applied < swing.montage_effects.size()) {
                    const auto& me = swing.montage_effects[fight.montage_effects_applied];
                    const auto due_at = fight.swing_started_at +
                        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                            std::chrono::duration<double>(me.at));
                    if (now < due_at) break;
                    ++fight.montage_effects_applied;
                    if (fight.tail_effect_id != 0 && me.effect_id == fight.tail_effect_id) continue;
                    if (const auto* rec = effect_records().find_by_id(me.effect_id)) {
                        const auto [held, seconds] = hold_npc_montage_effect(npc_combat_, actor, *rec, me.duration);
                        if ((!rec->hidden() || rec->has_fx()) && !clients_.empty()) {
                            for (const auto& shown : held.added) show_npc_effect(actor, shown, seconds);
                        }
                    }
                }
            }
            if (fight.branch_jump_owed && now >= fight.branch_jump_at && now < fight.ends_at) {
                fight.branch_jump_owed = false;
                if (jump_npc_attack(*npc, swing, fight, fight.branch_jump_pos,
                                    (fight.released ? 1 : 0) + fight.branch_jumps)) {
                    fight.branch_jumped = true;
                    ++fight.branch_jumps;
                }
            }
            while (!fight.extra_branch_jumps.empty() && now >= fight.extra_branch_jumps.front().at &&
                   now < fight.ends_at) {
                const auto jump = fight.extra_branch_jumps.front();
                fight.extra_branch_jumps.erase(fight.extra_branch_jumps.begin());
                if (jump.reset_hit_id) npc_aggro_.clear_use_hits(actor, jump.reset_hit_id);
                if (jump_npc_attack(*npc, swing, fight, jump.pos,
                                    (fight.released ? 1 : 0) + fight.branch_jumps)) {
                    fight.branch_jumped = true;
                    ++fight.branch_jumps;
                }
            }
            // A shot thrown at a spot aims as it leaves the hand: at where its target stands now
            // (`attacks.arcing_at_spot`, #1788).
            if (fight.aim_owed && now >= fight.aim_at && now < fight.ends_at) {
                fight.aim_owed = false;
                const auto aiming_at = std::find_if(contenders.begin(), contenders.end(),
                                                    [&](const auto& one) { return one.key == struck; });
                if (aiming_at != contenders.end() && aiming_at->alive) aim_npc_shot(*npc, swing, fight, *aiming_at);
            }
            // Every landing due this tick falls, in order -- two due in
            // one tick both do, rather than the second waiting for the
            // tick after (h03).
            // Reach in three dimensions, with `reach_3d` on: a blow does not
            // land on a player standing on a ledge over the creature
            // (`NpcAggro::within_reach_3d`; docs/creature-ai.md).
            const auto npc_floor = npc_reach_floor(*npc);
            const double reach_slack = npc_reach_slack_cm(*npc);
            const double reach_slack_up = npc_reach_slack_up_cm(*npc);
            // A plan's swing lands within its own gate's distance, edge to
            // edge (`landing_edge_cm`: the option's within_cm, or its
            // swing's reach less both radii) -- not one centre reach, which
            // a goblin's 300 cm gate is about 355 cm of centre to centre.
            const double body = npc_body_radius(*npc);
            const double scale = config_.combat.melee_reach_scale;
            const double volume_scale = aoc::abilities::NpcVolumeScalePolicy::effective_volume_scale(
                scale, npc->monster_definition ? npc->monster_definition->scale : 1.0);
            const double landing_edge = option_in_flight
                ? aoc::abilities::landing_edge_cm(*option_in_flight, swing, body + aoc::world::kPlayerCapsuleRadiusCm) * scale
                : 0.0;
            // Where a blow lands (round 2, stage 2.3): in its hit's own
            // volume, at the creature's facing now, where it has one
            // (`attacks.hit_volumes`; abilities/npc_hit_volume.h) -- a box,
            // a sphere, a capsule or a cone ahead of it -- unless its gate
            // lets it start farther out than that volume reaches: root
            // motion this server does not play carries it there, and it
            // lands by distance as before (`dealt_by_volume`). How far out
            // it may start is its gate, capped at the ability record's own
            // reach (`volume_start_edge_cm`): the captain's Bash gate of
            // 900 cm is not a 900 cm swing, its 250 cm box is. A charge
            // travels (`begin_npc_swing`) and is dealt by its volume.
            const double start_edge = option_in_flight
                ? aoc::abilities::NpcLandingRangePolicy::effective_volume_start_edge_cm(
                      *option_in_flight, swing, body + aoc::world::kPlayerCapsuleRadiusCm) * scale
                : std::max(0.0, reach(swing) - body - aoc::world::kPlayerCapsuleRadiusCm);
            // One whose gate an earlier state of its sequence reaches -- a
            // blink this server does not play -- falls where the creature
            // stands (`attacks.dealt_in_place`; #1357).
            const auto& listed_in_place = ai.attacks.dealt_in_place;
            const bool in_place = std::find(listed_in_place.begin(), listed_in_place.end(), swing.ability)
                != listed_in_place.end();
            // A multi-wave concentric AoE (e.g. Elderdragon_Fire_FuryFlame 1060/1560/2060 cm or
            // Ancients_Leader_CorruptionRings 1000/1260/1560 cm, #1805) starts up to its outer wave's
            // reach without root-motion travel: if the swing's widest landing volume already reaches
            // `start_edge`, every non-empty positive-reach wave is dealt by its own volume instead of
            // dropping inner waves to single-target fallback (which skipped `bystanders()`).
            double swing_max_volume_reach = 0.0;
            for (const auto& candidate_landing : swing.landings) {
                if (!candidate_landing.volumes.empty()) {
                    swing_max_volume_reach = std::max(
                        swing_max_volume_reach,
                        aoc::abilities::volumes_forward_reach_cm(candidate_landing.volumes, volume_scale));
                }
            }
            const bool swing_reaches_by_volume =
                aoc::abilities::dealt_by_volume(swing_max_volume_reach, start_edge, body, ai.attacks.volume_slack_cm);
            const auto by_volume = [&](const aoc::abilities::NpcSwingLanding& landing) {
                const bool has_travel = !swing.lunges.empty()
                    || (ai.attacks.charge_travel && closes_gap_travel(option_in_flight, swing, 0.0));
                const bool aoe_origin = aoc::abilities::NpcHitVolumePolicy::has_aoe_origin(landing.volumes);
                return aoc::abilities::NpcHitVolumePolicy::should_evaluate_by_volume(
                    ai.attacks.hit_volumes, landing.volumes, in_place, has_travel,
                    swing_reaches_by_volume, start_edge, body, ai.attacks.volume_slack_cm,
                    volume_scale, aoe_origin);
            };
            const double yaw = npc_facing(*npc);
            const auto in_volume = [&](const aoc::abilities::NpcSwingLanding& landing,
                                       const aoc::world::Contender& who, double norm_t = 1.0) {
                const double sweep_offset = aoc::abilities::sweeping_breath_yaw_offset_deg(swing.ability_id, norm_t);
                const bool sweeping_breath = sweep_offset != 0.0 ||
                    swing.ability_id == 0x5429e6339ba60002ULL || swing.ability_id == 0x5429e69159500000ULL;
                const double eval_yaw = yaw + sweep_offset;
                const bool animated = std::any_of(landing.volumes.begin(), landing.volumes.end(),
                                                  [](const aoc::abilities::AbilityReach& v) { return v.has_animation_keys(); });
                std::vector<aoc::abilities::AbilityReach> eval_vols;
                if (animated || sweeping_breath) {
                    eval_vols.reserve(landing.volumes.size());
                    for (const auto& v : landing.volumes) {
                        auto shaped = animated ? v.volume_at(norm_t) : v;
                        if (sweeping_breath && shaped.shape == 4 && shaped.angle < 35.0f) {
                            shaped.angle = 35.0f;
                        }
                        eval_vols.push_back(std::move(shaped));
                    }
                }
                const auto& active_vols = (animated || sweeping_breath) ? eval_vols : landing.volumes;
                if (aoc::abilities::NpcHitVolumePolicy::has_aoe_origin(active_vols)) {
                    const double snap_floor = fight.snapshot_z - aoc::world::kPlayerStandingHeightCm;
                    const double dz = aoc::world::NpcAggro::reach_dz_cm(snap_floor, who, reach_slack, reach_slack_up);
                    return aoc::abilities::in_volumes(active_vols, who.x_cm - fight.snapshot_x,
                                                      who.y_cm - fight.snapshot_y, dz, eval_yaw,
                                                      aoc::world::kPlayerCapsuleRadiusCm, volume_scale);
                }
                // Single, unrotated cones (both static and animated `active_vols` such as Tumok's
                // `RootShearVineSpike` and Firebrand's `AirConeBreath`) use the same native UE Weapon-overlap
                // capsule/OBB query (`cone_overlaps`) with the caster's true standing height, enforcing axial
                // `MinHeight` rather than admitting targets beside the apex.
                if (!sweeping_breath && active_vols.size() == 1 && active_vols.front().shape == 4
                        && std::isfinite(active_vols.front().angle)
                        && active_vols.front().angle > 0 && active_vols.front().angle <= 180
                        && std::isfinite(active_vols.front().min_reach)
                        && std::isfinite(active_vols.front().max_reach)
                        && active_vols.front().min_reach >= 0
                        && active_vols.front().max_reach > 0
                        && active_vols.front().max_reach > active_vols.front().min_reach
                        && active_vols.front().rotation_pitch == 0
                        && active_vols.front().rotation_yaw == 0
                        && active_vols.front().rotation_roll == 0) {
                    const auto* client = clients_.find(who.key);
                    if (client && client->position_current)
                        if (const auto inside = target_shapes_contain_player(active_vols,
                                {npc->x, npc->y, npc->z}, eval_yaw, *client->position_current,
                                volume_scale, client->facing_deg,
                                aoc::world::standing_height_of(npc->monster_definition)))
                            return *inside;
                }
                const double dz = aoc::world::NpcAggro::reach_dz_cm(npc_floor, who, reach_slack, reach_slack_up);
                return aoc::abilities::in_volumes(active_vols, who.x_cm - npc->x, who.y_cm - npc->y, dz,
                                                  eval_yaw, aoc::world::kPlayerCapsuleRadiusCm, volume_scale);
            };
            // By distance, as before: a plan's swing within its own gate's
            // distance edge to edge (`landing_edge_cm`: the option's
            // within_cm, or its swing's reach less both radii) -- not one
            // centre reach, which a goblin's 300 cm gate is about 355 cm
            // of centre to centre; a legacy swing within its reach.
            const auto in_reach = [&](const aoc::world::Contender& who) {
                if (option_in_flight)
                    return aoc::world::NpcAggro::edge_distance_3d(npc->x, npc->y, npc_floor, body, who,
                                                                  aoc::world::kPlayerCapsuleRadiusCm, reach_slack,
                                                                  reach_slack_up) <= landing_edge;
                return aoc::world::NpcAggro::within_reach_3d(npc->x, npc->y, npc_floor, reach(swing), who,
                                                             reach_slack, reach_slack_up);
            };
            // A blow with no volume is a lock-on on whom it was aimed at (General_SingleTarget: Wolf_Bite,
            // Raven_Peck), and lands as its targeting record's bCheckValidity says (`attacks.lock_on_validity`,
            // #1056), as a player's lock-on does (`land_on_self`): a record that checks, within its ValidDistance
            // centre to centre and not under its ValidMinDistance; one that does not, wherever its target went
            // while the swing wound up. The record, where it is such a blow; else it lands by distance (`in_reach`).
            const auto lock_on = [&](const aoc::abilities::NpcSwingLanding& landing)
                -> const aoc::abilities::AbilityTargeting* {
                if (!ai.attacks.lock_on_validity || !landing.volumes.empty() || landing.targeting_record.empty())
                    return nullptr;
                return targeting_catalog().record_named(landing.targeting_record);
            };
            // A shot's projectile flies no farther than its record's Range, or Speed x Lifetime where that comes
            // first (`ProjectilePath::reach`; FProjectileRecordBase::Range +0x148, Lifetime +0x14C): a target
            // farther from the creature than that when it lands is past where the projectile stopped, whatever its
            // targeting record checks (#1253: the Cinderclay Appliant's homing axe, Range 10000 cm). That reach,
            // where the landing is a shot's and its target is beyond it; nothing otherwise.
            const auto shot_path = [&](const aoc::abilities::NpcSwingLanding& landing)
                -> const aoc::abilities::ProjectilePath* {
                if (!npc_shot_speeds_.count(swing.ability_id)) return nullptr;
                const auto projectile = ability_hits().projectile_of(swing.ability_id, landing.hit_key);
                return projectile ? projectile_paths().record(projectile) : nullptr;
            };
            const auto shot_reach = [&](const aoc::abilities::NpcSwingLanding& landing) -> double {
                const auto* path = shot_path(landing);
                return path ? path->reach() : 0.0;
            };
            const auto beyond_flight = [&](const aoc::abilities::NpcSwingLanding& landing,
                                           const aoc::world::Contender& who) -> std::optional<double> {
                const double flies = shot_reach(landing);
                if (!(flies > 0)) return std::nullopt;
                const double distance = std::hypot(who.x_cm - npc->x, who.y_cm - npc->y, who.z_cm - npc->z);
                if (!std::isfinite(distance) || distance <= flies) return std::nullopt;
                return flies;
            };
            const auto lock_on_cap_cm = [&](const aoc::abilities::AbilityTargeting& record) {
                return aoc::abilities::NpcLandingRangePolicy::bounded_lock_on_cap_cm(
                    option_in_flight, landing_edge, body + aoc::world::kPlayerCapsuleRadiusCm,
                    ai.attacks.lock_on_max_grace_cm, record.check_validity,
                    record.reaches() ? record.distance : 0.0, reach(swing));
            };
            const auto lands_on_aimed = [&](const aoc::abilities::NpcSwingLanding& landing,
                                            const aoc::world::Contender& who) {
                // Projectile shots are bounded by their projectile's Range / Speed*Lifetime (beyond_flight above) and LOS
                // (unseen in deliver); melee-sized targeting ValidDistance (e.g. BanditAerialist_LongbowShot_Targeting 280 cm)
                // must not reject arrows fired at range (#1261). Non-homing projectiles must actually intersect the
                // target along their launch line/impact point rather than acting as lock-on hits (#1389).
                if (const double flies = shot_reach(landing); flies > 0) {
                    if (const auto* path = shot_path(landing);
                        path && aoc::abilities::flies_on_its_own(*path, ai.attacks.arcing_at_spot) && fight.has_shot_line)
                        return aoc::abilities::non_homing_hits(*path, fight.shot_origin_x, fight.shot_origin_y,
                                                               fight.shot_aim_x, fight.shot_aim_y,
                                                               who.x_cm, who.y_cm, aoc::world::kPlayerCapsuleRadiusCm);
                    const double distance = std::hypot(who.x_cm - npc->x, who.y_cm - npc->y, who.z_cm - npc->z);
                    return std::isfinite(distance) && distance <= flies;
                }
                const auto* record = lock_on(landing);
                if (!record) return in_reach(who);
                const auto max_distance = lock_on_cap_cm(*record);
                if (!record->check_validity && !max_distance) return true;
                const double distance = std::hypot(who.x_cm - npc->x, who.y_cm - npc->y, who.z_cm - npc->z);
                if (!std::isfinite(distance)) return false;
                if (max_distance && distance > *max_distance) return false;
                return !record->check_validity || distance >= record->min_distance;
            };
            const auto aimed_at = std::find_if(contenders.begin(), contenders.end(),
                                               [&](const auto& one) { return one.key == struck; });
            const aoc::world::Contender* aimed =
                struck.empty() || aimed_at == contenders.end() || !aimed_at->alive ? nullptr : &*aimed_at;
            // Who else a blow with a volume strikes (`attacks.multi_target`;
            // round 2, stage 2.4): every living player near enough to be
            // in it who is watching the creature -- a confirmation names
            // it -- besides the one it was aimed at. Asked once a tick.
            std::vector<const aoc::world::Contender*> others;
            bool others_read = false;
            const double bystander_reach =
                std::max(kBystanderReachCm, swing_max_volume_reach + body + aoc::world::kPlayerCapsuleRadiusCm + 200.0);
            const auto bystanders = [&]() -> const std::vector<const aoc::world::Contender*>& {
                if (others_read) return others;
                others_read = true;
                for (const auto& one : contenders) {
                    // Players only, and only one it may swing at: a
                    // guard's blow on a goblin strikes nobody standing by.
                    if (!one.alive || one.key == struck || !may_swing_on(one.key)) continue;
                    const double dx = one.x_cm - npc->x, dy = one.y_cm - npc->y;
                    const bool near_npc = dx * dx + dy * dy <= bystander_reach * bystander_reach;
                    bool near_snap = false;
                    if (!near_npc && fight.snapshot_taken) {
                        const double sdx = one.x_cm - fight.snapshot_x, sdy = one.y_cm - fight.snapshot_y;
                        near_snap = sdx * sdx + sdy * sdy <= bystander_reach * bystander_reach;
                    }
                    if (!near_npc && !near_snap) continue;
                    // A player's mount too, watched through its owner's connection (docs/mounts.md, "Health");
                    // the Summoner's pet stays out, as it always has.
                    const bool mount = aoc::world::mount_hate_owner(one.key).has_value();
                    if (mount && !mount_stats_catalog().switches().area_hits) continue;
                    const auto* client = mount ? hate_client(one.key) : clients_.find(one.key);
                    if (!client || !watching(*client, *npc)) continue;
                    others.push_back(&one);
                }
                return others;
            };
            // A landing's hit caps, with `attacks.multi_target`: how many
            // one firing strikes (MaxTargetsPerHit), how often one target
            // is struck in a use (MaxHitsPerTarget) and how often anyone
            // is (MaxHitsGlobally).
            const auto caps_allow = [&](const aoc::abilities::NpcSwingLanding& landing, const std::string& key,
                                        size_t this_firing) {
                if (!ai.attacks.multi_target) return true;
                if (landing.max_targets > 0 && this_firing >= static_cast<size_t>(landing.max_targets)) return false;
                if (landing.max_per_target > 0 &&
                    npc_aggro_.use_hits(actor, landing.hit_id, key) >= landing.max_per_target)
                    return false;
                if (landing.max_global > 0 && npc_aggro_.use_hits(actor, landing.hit_id) >= landing.max_global)
                    return false;
                return true;
            };
            // Whether a landing whose targeting record asks it falls on a
            // player who cannot see the creature (`sight.on_hit`, round 2:
            // the struck player's eye to the creature's capsule, cached;
            // client protocol-ref). A landing that asks nothing -- the
            // goblins' swings, the wolf's bite -- never.
            const bool hit_sight = ai.sight.asks(ai.sight.on_hit);
            const auto unseen = [&](const aoc::abilities::NpcSwingLanding& landing,
                                    const aoc::world::Contender& who) {
                if (!hit_sight || !landing.line_of_sight) return false;
                // A creature struck: its own eye to the swinger.
                if (const auto other = aoc::world::npc_of(who.key)) {
                    const auto* victim = npc_combat().find(*other);
                    return victim && !npc_sees_npc(*victim, *npc, now);
                }
                return !player_sees_npc(who, *npc, now);
            };
            // One landing on one player: out of sight, a miss; then its
            // hit's own requirement, with `attacks.multi_target`
            // (`creature_hit_admits`); the elite rank that keeps one of a
            // swing's landings, with it or without (`NpcAttackCatalog::landing_rank_gate`, #1762).
            const auto deliver = [&](size_t index, const aoc::world::Contender& who, size_t& this_firing) {
                const auto& landing = swing.landings[index];
                if (unseen(landing, who)) {
                    spdlog::info("[Combat] {}'s {} misses {}: no line of sight when landing {} of {} fell",
                                 npc->id, swing.ability, who.key, index + 1, swing.landings.size());
                    return;
                }
                const bool ask = ai.attacks.multi_target;
                if (ask && !creature_hit_admits(*npc, swing, landing, who.key)) return;
                if (!ask) {
                    const auto gate = aoc::abilities::NpcAttackCatalog::landing_rank_gate(
                        effect_records(), npc->elite_rank, swing, landing);
                    if (gate && !*gate) return;
                }
                npc_aggro_.count_use_hit(actor, landing.hit_id, who.key);
                ++this_firing;
                if (who.key == struck) npc_evade_.landed(actor, struck);
                land_npc_attack(*npc, swing, landing, index, who.key, ask);
            };
            // Every point landing due this tick falls, in order -- two due
            // in one tick both do, rather than the second waiting for the
            // tick after (h03).
            while (const auto fallen = npc_aggro_.landing_falls(actor, now)) {
                const size_t index = *fallen;
                if (index >= swing.landings.size()) continue;
                const auto& landing = swing.landings[index];
                if (landing.kind == aoc::abilities::NpcLandingKind::Self) {
                    land_npc_on_self(*npc, swing, landing, index);
                    npc = npc_combat().mutable_find(actor);
                    if (!npc || !npc->alive()) {
                        npc_aggro_.forget(actor);
                        break;
                    }
                    continue;
                }
                size_t this_firing = 0;
                if (by_volume(landing)) {
                    std::vector<std::string> reached;
                    const bool inside = aimed && in_volume(landing, *aimed);
                    if (inside) reached.push_back(aimed->key);
                    if (ai.attacks.multi_target)
                        for (const auto* other : bystanders())
                            if (in_volume(landing, *other)) reached.push_back(other->key);
                    // A landing that deals no damage puts nothing on the mount, so
                    // it pairs no one and the rider's confirmation is not held.
                    if (!landing.deals_damage()) reached.clear();
                    arm_area_pair(reached);
                    if (inside && caps_allow(landing, aimed->key, this_firing)) deliver(index, *aimed, this_firing);
                    if (ai.attacks.multi_target)
                        for (const auto* other : bystanders())
                            if (in_volume(landing, *other) && caps_allow(landing, other->key, this_firing))
                                deliver(index, *other, this_firing);
                    flush_area_pair(*npc);
                    if (aimed && !inside)
                        spdlog::info("[Combat] {}'s {} misses {}: not in its {} volume when landing {} of {}"
                                     " fell", npc->id, swing.ability, struck, landing.targeting_record,
                                     index + 1, swing.landings.size());
                    continue;
                }
                if (!aimed) continue;   // gone or dead: struck by nothing, missed by nothing
                if (const auto flies = beyond_flight(landing, *aimed)) {
                    spdlog::info("[Combat] {}'s {} misses {}: past its projectile's {:.0f} cm flight when landing"
                                 " {} of {} fell", npc->id, swing.ability, struck, *flies, index + 1,
                                 swing.landings.size());
                    continue;
                }
                if (lands_on_aimed(landing, *aimed)) {
                    if (caps_allow(landing, aimed->key, this_firing)) deliver(index, *aimed, this_firing);
                } else if (const auto* path = shot_path(landing);
                           path && aoc::abilities::flies_on_its_own(*path, ai.attacks.arcing_at_spot)) {
                    spdlog::info("[Combat] {}'s {} misses {}: sidestepped non-homing projectile (radius {:.0f} cm)"
                                 " when landing {} of {} fell", npc->id, swing.ability, struck, path->radius,
                                 index + 1, swing.landings.size());
                    // A bomb thrown at a spot comes down there all the same, and its ground with it (#1788).
                    if (path->lands_at_spot() && fight.has_shot_line)
                        leave_creature_zones(*npc, swing, landing, index,
                                             {fight.shot_aim_x, fight.shot_aim_y, fight.shot_aim_z}, struck);
                } else if (const auto* record = lock_on(landing)) {
                    const auto cap = lock_on_cap_cm(*record);
                    spdlog::info("[Combat] {}'s {} misses {}: outside its {}'s {:.0f}-{:.0f} cm when landing {} of {}"
                                 " fell", npc->id, swing.ability, struck, landing.targeting_record,
                                 record->check_validity ? record->min_distance : 0.0,
                                 cap ? *cap : record->distance, index + 1, swing.landings.size());
                } else if (option_in_flight) {
                    spdlog::info("[Combat] {}'s {} misses {}: past its {:.0f} cm edge to edge when landing"
                                 " {} of {} fell", npc->id, swing.ability, struck, landing_edge, index + 1,
                                 swing.landings.size());
                } else {
                    spdlog::info("[Combat] {}'s {} misses {}: out of its {:.0f} cm reach when landing"
                                 " {} of {} fell", npc->id, swing.ability, struck, reach(swing), index + 1,
                                 swing.landings.size());
                }
            }
            // And every hit window open now (round 2, stages 2.2-2.3): it
            // strikes whoever stands in its volume and is not in its
            // HitHistory since its last reset, on the first tick they are
            // inside (`NpcAggro::windows_open`, `window_strikes`). A window
            // with no volume of its own, or one its gate lets start
            // farther out than it reaches, strikes the one it was aimed at
            // within its gate's distance, once.
            if (!npc || !npc->alive()) continue;
            for (const size_t open_index : npc_aggro_.windows_open(actor, now)) {
                const auto* open = npc_aggro_.window(actor, open_index);
                if (!open || open->landing >= swing.landings.size()) continue;
                const size_t index = open->landing;
                const auto& landing = swing.landings[index];
                if (landing.kind == aoc::abilities::NpcLandingKind::Self) {
                    if (npc_aggro_.window_strikes(actor, open_index, npc->id)) {
                        land_npc_on_self(*npc, swing, landing, index);
                        npc = npc_combat().mutable_find(actor);
                        if (!npc || !npc->alive()) {
                            npc_aggro_.forget(actor);
                            break;
                        }
                    }
                    continue;
                }
                size_t this_firing = 0;
                const auto strike = [&](const aoc::world::Contender& who) {
                    if (!caps_allow(landing, who.key, this_firing)) return;
                    // Out of sight it is not struck this tick, nor put in
                    // the window's HitHistory: a later tick in sight may.
                    if (unseen(landing, who)) {
                        spdlog::debug("[Combat] {}'s {} window passes {}: no line of sight", npc->id,
                                      swing.ability, who.key);
                        return;
                    }
                    if (!npc_aggro_.window_strikes(actor, open_index, who.key)) return;
                    spdlog::debug("[Combat] {}'s {} window {:.2f}-{:.2f} s strikes {}", npc->id, swing.ability,
                                  landing.at, landing.until, who.key);
                    deliver(index, who, this_firing);
                };
                if (by_volume(landing)) {
                    const double span_s = std::chrono::duration<double>(open->closes - open->opens).count();
                    const double norm_t = span_s > 1e-6
                        ? std::clamp(std::chrono::duration<double>(now - open->opens).count() / span_s, 0.0, 1.0)
                        : 1.0;
                    std::vector<std::string> reached;
                    if (aimed && in_volume(landing, *aimed, norm_t)) reached.push_back(aimed->key);
                    if (ai.attacks.multi_target)
                        for (const auto* other : bystanders())
                            if (in_volume(landing, *other, norm_t)) reached.push_back(other->key);
                    // A landing that deals no damage puts nothing on the mount, so
                    // it pairs no one and the rider's confirmation is not held.
                    if (!landing.deals_damage()) reached.clear();
                    arm_area_pair(reached);
                    if (aimed && in_volume(landing, *aimed, norm_t)) strike(*aimed);
                    if (ai.attacks.multi_target)
                        for (const auto* other : bystanders())
                            if (in_volume(landing, *other, norm_t)) strike(*other);
                    flush_area_pair(*npc);
                } else if (aimed && lands_on_aimed(landing, *aimed)) {
                    strike(*aimed);
                }
            }
            // A Self hit window (e.g. death detonation) can kill this creature and erase its fight entry.
            npc = npc_combat().mutable_find(actor);
            if (!npc || !npc->alive() || !npc_aggro_.find(actor)) continue;
            // A swing whose target left it (`drop_swing`) did not complete
            // Succeeded: it arms nothing and rolls no follow-up
            // (protocol-ref, SEEN).
            const bool dropped = fight.struck.empty();
            const bool swing_over = npc_aggro_.swing_over(actor, now);
            // W41 (#1654): direct StateTree post-ability AoCSTT_ApplyEffect ->
            // AoCSTT_NpcDeath transition (e.g. ST_Cultist Use Corrupt Sacrifice
            // -> OnTick BloodCultist_CorruptSacrifice_Success -> Summon Zombie
            // Scholar -> Dead). Apply the summon while the instigator is still
            // alive and holds its hate map so CreatureAdds copies threat, then
            // end the caster without double kill credit.
            if (option_in_flight && option_in_flight->post_effect &&
                aoc::abilities::post_effect_ready(*option_in_flight, &npc->status.effects, now, swing_over, dropped,
                                                  interrupted)) {
                const auto post = *option_in_flight->post_effect;
                const bool was_released = fight.released;
                const int branch_idx = fight.branch_jumps;
                const size_t opt_idx = *fight.current_option;
                end_npc_attack(*npc, swing, was_released, branch_idx, false);
                if (post.apply_effect_id && creature_adds_)
                    creature_adds_->apply_direct_effect(actor, actor, post.apply_effect_id, now);
                npc = npc_combat().mutable_find(actor);
                if (npc && npc->alive() && post.npc_death) {
                    spdlog::info("[Combat] {} completes {} -> post-effect {} ({:#x}) and enters AoCSTT_NpcDeath",
                                 npc->id, swing.ability, post.apply_effect, post.apply_effect_id);
                    stop_chase(*npc);
                    ground_launched_creature_at_rest(actor);
                    channel_death_service_.on_target_died(actor);
                    if (npc_combat_.kill(actor)) {
                        for (auto& [key, viewer] : clients_) {
                            if (viewer.phase >= ClientState::CONNECTED &&
                                (population_actors_.count(actor) ? npc_observed(viewer, actor)
                                                                 : watching(viewer, *npc) != 0))
                                replicate_npc_health(viewer, viewer.addr, key, actor);
                        }
                        queue_world_death(*npc);
                        effects().owner_dies(aoc::world::npc_owner_key(actor), actor, actor);
                    }
                    damage_ledger_.erase(actor);
                    npc_aggro_.forget(actor);
                    continue;
                }
                if (!swing_over) {
                    npc_aggro_.cut_swing(actor, now);
                    npc_aggro_.swing_over(actor, now);
                }
                if (npc_aggro_.find(actor)) {
                    auto& still = npc_aggro_.fight(actor);
                    aoc::abilities::finish_swing(still, *plan, opt_idx, now, dropped,
                                                 ai.attacks.cooldown_after_swing, npc_rolls_,
                                                 ai.attacks.rolled_cooldowns, false);
                    still.current_option.reset();
                }
                continue;
            }
            // Plant Tumok's Totem Tree as soon as `CyclopsShaman_TreePlacement` finishes its cast (1.4598 s),
            // rather than waiting another ~1 s for `anim_end` (2.4882 s), so `ST_CyclopsShamanTotemTree` immediately
            // applies `CyclopsShaman_TreeActivation_VFX` and deploys `CyclopsShamanTree_RootFissures` (#2033).
            const auto plant_tumok_tree = [&] {
                if (attached_characters_.is_planted(actor)) return;
                if (const uint64_t tree = attached_characters_.plant(
                        actor, npc->x, npc->y, npc->z, npc_facing(*npc))) {
                    apply_npc_spawn_effects(tree);
                    creature_add_copy_threat(actor, tree, false);
                    if (!fight.target.empty()) npc_aggro_.fight(tree).target = fight.target;
                    const auto* planted_tree = npc_combat_.find(tree);
                    const double tx = planted_tree ? planted_tree->x : npc->x;
                    const double ty = planted_tree ? planted_tree->y : npc->y;
                    const double tz = planted_tree ? planted_tree->z : npc->z;
                    spdlog::info("[Combat] {} plants its Totem Tree {:#x} at ({:.0f}, {:.0f}, {:.0f})",
                                 npc->id, tree, tx, ty, tz);
                }
            };
            if (!dropped && !interrupted && swing.ability == "CyclopsShaman_TreePlacement" &&
                swing.cast_duration > 0.0 &&
                now >= fight.swing_started_at +
                           std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                               std::chrono::duration<double>(swing.cast_duration))) {
                plant_tumok_tree();
            }
            if (swing_over) {
                end_npc_attack(*npc, swing, fight.released, fight.branch_jumps, interrupted);
                if (plan && plan->firebrand && fight.current_option) {
                    firebrand_encounter().on_ability_ended(
                        actor, static_cast<aoc::world_bosses::FirebrandRole>(*fight.current_option), fight.dragon);
                }
                // Tumok planted Totem Tree lifecycle (`CyclopsShaman_TreePlacement` / `CyclopsShaman_TreePickup`):
                // plant moves the carried tree onto the ground, enables targetability, applies its spawn effects,
                // and copies hate so `ST_CyclopsShamanTotemTree` runs during `TreePhase`; pickup reattaches it.
                if (!dropped && !interrupted) {
                    if (swing.ability == "CyclopsShaman_TreePlacement") {
                        plant_tumok_tree();
                    } else if (swing.ability == "CyclopsShaman_TreePickup") {
                        const auto tree = attached_characters_.attached_of(actor);
                        if (attached_characters_.pickup(actor) && tree) {
                            npc_aggro_.forget(*tree);
                            if (tumok_mushrooms_) tumok_mushrooms_->on_tree_phase_ended(actor);
                            spdlog::info("[Combat] {} picks up its Totem Tree {:#x}", npc->id, *tree);
                        }
                    }
                }
                if (option_in_flight) {
                    const size_t phase_before = fight.phase;
                    aoc::abilities::finish_swing(fight, *plan, *fight.current_option, now, dropped,
                                                 ai.attacks.cooldown_after_swing, npc_rolls_,
                                                 ai.attacks.rolled_cooldowns, interrupted);
                    // W39: its state's completion led into another phase of its tree.
                    if (fight.phase != phase_before && fight.phase < plan->phases.size())
                        spdlog::info("[Combat] {} goes from its {} into its {} at {:.0f}% health ({} ends)", npc->id,
                                     plan->phases[phase_before].name, plan->phases[fight.phase].name,
                                     npc->max_health > 0 ? 100.0 * static_cast<double>(npc->health) /
                                                               static_cast<double>(npc->max_health)
                                                         : 100.0,
                                     plan->options[*fight.current_option].ability);
                    // A commander kit's link done, and its state with its last (abilities/commander_kit.h): after
                    // `finish_swing`, whose clearing of a hold a Post Ult Wait follows. A swing whose target left
                    // ends its link all the same, as a failed UseAbility completes its state.
                    if (plan->kit) {
                        const int phase_before = fight.kit.phase;
                        aoc::abilities::kit_finished(fight, *plan, *fight.current_option, now);
                        if (fight.kit.phase != phase_before) say_kit(*npc, plan->kit->commander, fight.kit, now);
                    }
                }
                fight.current_option.reset();
            }
            continue;
        }
        // Not mid-swing: who it is aimed at, and whether the leash takes
        // it home instead, asked every tick (`aoc::world::read_fight`,
        // world/npc_fight_course.h; docs/creature-leash.md). Retail's own
        // `PrimaryTarget` is a valid object or it is not, and the target
        // picked on a scanning pass stops being one between two of them
        // when it dies to another creature's blow, goes stealthed, or
        // leaves (`perceives`, asked again of the held target, so a new
        // swing does not start in the gap -- review of this fix; a swing
        // already begun is not touched by this, docs/open-defects.md,
        // "Creatures kept swinging at a stealthed player"). Then
        // `read_fight` picks again from the hate map at once, as retail's
        // `AoCSTE_UpdateMostHated` does on every update, and the leash's
        // "no valid target" trigger is armed only by a pick that found
        // nobody -- not by the seven ticks between scans in which a fresh
        // hit's first entry had not been picked yet, nor by a second
        // player still on the map after the first went.
        //
        // Hotfix 2 (docs/creature-leash.md): the leash waits its own tree's
        // delay (`leash.tree_delay`), goes to the placement for a tree
        // whose leash says SpawnLocation (`leash.tree_location`), and takes
        // its fourth gate, NavAbuse, from the unreachable clock -- five
        // seconds with no way to its target leashes the whole creature
        // (`leash.nav_abuse_leashes`), rather than dropping that one target.
        aoc::world::FightReadOptions read_options;
        read_options.choose = choose_rule;
        read_options.nav_abuse = ai.leash.nav_abuse_leashes && ai.evade.enabled &&
                                 npc_evade_.unreachable_seconds(actor) + 1e-9 >= ai.evade.unreachable_seconds;
        if (plan && plan->leash && plan->leash->spawn_location && ai.leash.tree_location)
            if (const auto home = home_of(*npc))
                read_options.leash_point = aoc::world::NpcLeashPoint{home->x_cm, home->y_cm, home->z_cm};
        const auto leash = aoc::world::leash_rule(intelligence.leash_distance_cm, plan && plan->leash
                                                      ? &*plan->leash : nullptr, ai.leash.tree_delay);
        const auto read = aoc::world::read_fight(npc_aggro_, npc_leash_, actor, intelligence,
                                                 npc->x, npc->y, npc->z, contenders, now, scanning,
                                                 starts_any, perceives, leash.delay_seconds, read_options);
        say_noticed();
        if (read.course != aoc::world::FightCourse::Fight) fight.follow_up.clear();
        // A lock -- a stun, a knockdown, or now a standing effect whose
        // own crowd-control record says so
        // (`world::locks_abilities`/`locks_movement`; a sleep like
        // `Ranger_SleepTrap_Sleep` carries no tag at all, only that
        // record) -- forbids a swing, a chase or a leash walk, or both,
        // asked apart: `AppliedStatus`'s `DisableAbilities` refuses the
        // swing below, `DisableMovement` the chase and the leash walk
        // (world/crowd_control.h). A snare does neither: it slows the
        // chase the movement tick steps (`world::movement_scale`,
        // `tick_npc_movement`).
        // General_Stun's own 7 sets both, so the two agree there, but
        // the split is not only theoretical: `General_Root`,
        // `Tank_Grapple_Root` and `Status_Frozen_Root` set
        // `DisableMovement` alone, so a rooted, grappled or frozen
        // creature stops chasing here (below) and is not refused here:
        // `ability_locked` alone gates the swing, so one already in
        // reach still begins under a movement-only lock (fixed
        // 2026-09-25, docs/open-defects.md, world/crowd_control.h
        // `locks_movement`).
        // Bard_Marionette, the Cleric's Chains of Restraint and Condemn,
        // Tank_Vengeance_3 and Summoner_SoulFlare_Damage put a
        // `Debuff.Stunned` record on whatever they strike, and
        // Rogue_Kick, Fighter_Wallop_Trip, Tank_GroundPound_Trip_Hit and
        // Mage_Quake_Hit put Status_Tripped on. A creature under either
        // stood there and swung anyway. It keeps its grudge and its
        // target -- the hate map was still read (`read_fight`) -- and swings
        // and chases again the tick the lock runs out.
        //
        // A sleep held nothing here until its own record was read too
        // (round 6, 2026-09-25: a goblin under `Ranger_SleepTrap_Sleep`
        // went on swinging and chasing, because that effect carries no
        // tag `world::locked` reads, only `General_Stun`'s own record).
        // `Status_Incapacitated` -- what `Rogue_SleepDart`,
        // `Fighter_KnockOut`, `Cleric_Condemn_Hit`,
        // `Bard_Dance_Mesmerizing_Hit` and `Mage_Slumber_Aoe` put on --
        // and the Summoner hunter pet's two incaps share that same
        // record too, but carry `Debuff.Incapacitated`, which
        // `locks_abilities`/`locks_movement` hold out of the record
        // test the same way `world::locks` already holds it out of the
        // tag test: nothing here reads what would wake one of them
        // early (a fragile-effect record this server does not export),
        // so locking them unbroken would hand out the free hits this
        // fix does not mean to add. Only `Ranger_SleepTrap_Sleep`,
        // which carries no tag at all, is newly a lock, and it holds a
        // creature for its own whole duration -- the same as a stun
        // with no exported break either (world/crowd_control.h).
        // (Merge of develop into playtest, 2026-09-27: the playtest
        // branch held a slept creature for the sleep's whole duration,
        // under its `CrowdControlConstraint.Hard` rule, and its user
        // verified crowd control on creatures that way; the merge decided
        // to drop the `Debuff.Incapacitated` carve-out in
        // world/crowd_control.h to match. Whatever that file answers is
        // what both gates below ask -- nothing here second-guesses it.)
        //
        // A swing not yet begun is refused here. One already in flight is
        // cut short in the branch above (`NpcAggro::cut_swing`), as retail
        // ends a locked creature's use (#834).
        //
        // A boss is locked by none of it (`world::ignores_crowd_control`,
        // world/monster_definition.h): retail's server-side rebuild of
        // the state a lock is read from skips an actor tagged `Boss`.
        const bool immune = aoc::world::ignores_crowd_control(npc->monster_definition);
        const bool ability_locked = !immune && aoc::world::locks_abilities(
            npc->status, now, effect_records(), crowd_control_records());
        const bool movement_locked = !immune && aoc::world::locks_movement(
            npc->status, now, effect_records(), crowd_control_records());
        // An entry that never held anybody -- an idle wanderer whose scan found a player it could not see (`choose` refused) --
        // is no fight: dropped, and its stroll goes on where it is (`FightRead::never_held`). Only a creature the ambient walk
        // has registered takes this path; every other one keeps the walk home below, as before the walk existed.
        if (read.never_held && ambient_walk_.state(actor)) {
            npc_aggro_.forget(actor);
            continue;
        }
        // A creature in a fight is off its stroll before anything below reads its walker: a swing's facing and its step back
        // both stand down for any walk that is running (`AmbientWalkService::yield`).
        ambient_walk_.yield(npc->actor_guid);
        switch (read.course) {
        case aoc::world::FightCourse::Leash:
            // A commander fighting by its kit: Move to Leash Location's RemoveEffect of 20 Abundant Essence, as the
            // leash begins (taken off once; `clear_commander_essence`).
            if (plan && plan->kit) clear_commander_essence(*npc, *plan->kit, "it leashes (Move to Leash Location)");
            if (plan && plan->kit) retire_commander_wardens(*npc, *plan->kit, "their commander leashes");
            if (!movement_locked) walk_to_leash_point(*npc);
            continue;
        // A fight that has nothing to leash from -- a GM's `!calm` that
        // found it mid-swing, or a map nobody was ever on at a tick --
        // is forgotten outright and the creature goes home to its
        // placement. An emptied map is not this: a fight that had
        // somebody and lost them all leashes, through its own point.
        case aoc::world::FightCourse::WalkHome:
            npc_aggro_.forget(actor);
            if (plan && plan->kit) clear_commander_essence(*npc, *plan->kit, "its fight is forgotten, it walks home");
            if (plan && plan->kit) retire_commander_wardens(*npc, *plan->kit, "their commander's fight is forgotten");
            walk_home(*npc);
            continue;
        case aoc::world::FightCourse::Stand:
            stop_chase(*npc);
            continue;
        case aoc::world::FightCourse::Fight:
            break;
        }
        const auto* const who = read.who;
        const std::string& target = who->key;
        // Its look before the fight (#1829): the bear's rear-up and creep, the spider's circling.
        if (planned && !fight.alert_done && ai.alert.enabled &&
            npc_alert_tick(*npc, fight, *who, now, movement_locked, ability_locked))
            continue;
        // A creature its StateTree plan fights (abilities/npc_attack_plan.h).
        if (planned) {
            fight_with_plan(*npc, fight, *plan, *planned, *who, now, movement_locked, ability_locked);
            continue;
        }
        // The swing it throws next: a timer's own ability, ahead of the plain
        // cycle, once its cooldown has cleared on the fight's own clock,
        // and the plain cycle otherwise -- the one rule, in
        // abilities/npc_swing_cycle.h, that the tests hold as well. With
        // nothing throwable yet (every ability this class has is under a
        // timer and every one is still on cooldown) `next.swing` is the
        // first timer's own, and its reach still lets the creature chase
        // into range meanwhile, so it is not left standing short of one
        // the moment a cooldown clears.
        const auto next = aoc::abilities::next_swing(fight, *rotation, now);
        const auto& swing = *next.swing;
        // Out of reach, it goes after them (`chase`, npc_movement.inl) --
        // unless the chase itself is locked, which leaves it standing
        // where it is instead. In reach, a chase or a walk home stops
        // where it is before the swing starts -- below, once there is a
        // swing to start.
        // A creature held where it stands still turns to watch its target
        // (`face_target`, npc_movement.inl) -- a root is not a stun, and one
        // that may still act faces whom it would act on; a stunned or
        // slept one, which may not, keeps the way it faced.
        //
        // Reach is measured in three dimensions with `reach_3d` on: a
        // player on a ledge over a goblin's head is not in its reach, and
        // it does not stand under them as if they were
        // (`NpcAggro::within_reach_3d`; docs/creature-ai.md). A grounded
        // chase that has nowhere to go stands it where it is, facing them
        // (`ChaseOutcome::standing`).
        const bool within =
            aoc::world::NpcAggro::within_reach_3d(npc->x, npc->y, npc_reach_floor(*npc), reach(swing), *who,
                                                  npc_reach_slack_cm(*npc), npc_reach_slack_up_cm(*npc));
        // In reach, but its ability asks its target in sight at its use
        // and it cannot see them (`sight.at_use`, round 2;
        // design/ability-los.json): not in reach for anything below. It
        // closes on them, to their edge, until it sees them -- or, held
        // by the ground, its unreachable clock runs.
        const bool blind = within && next.throwable &&
                           !sight_lets_use(*npc, *who, swing.ability_id, swing.ability, now);
        const bool in_reach = within && !blind;
        ChaseOutcome outcome;
        if (!in_reach) {
            ChaseStop stop{reach(swing)};
            if (blind) {
                stop.arrival_edge_cm = 0.0;
                stop.radii_cm = npc_body_radius(*npc) + aoc::world::kPlayerCapsuleRadiusCm;
            }
            if (!movement_locked) outcome = chase(*npc, *who, stop);
            if ((movement_locked || outcome.standing) && !ability_locked) face_target(*npc, *who, now);
        }
        // The evade clocks (world/npc_evade.h): a target it has had no
        // way to for `unreachable_seconds` leashes the whole creature
        // through the leash's NavAbuse gate on the next tick
        // (`leash.nav_abuse_leashes`, `read_fight`), or -- that switch
        // off -- is given up on: dropped, ignored for a while, and the
        // fight goes on with whoever is left or the leash takes it home
        // (`evade`). One not in reach for `no_contact_seconds`
        // (`evade.no_contact_enabled`, off by default) is given up on the
        // same way. In reach it chases nothing, retail's AlreadyAtGoal: its
        // flag is then `bUseFallbackLocation`, their feet off the navmesh
        // (`nav_goal_off_mesh`; protocol notes section 1) --
        // under a player perched on a fence the clock runs (#1704). No tree
        // says bShouldStopMovement here, so its swing clears nothing. A
        // creature that cannot run never evades: it fights where it stands.
        if (creature_ai().evade.enabled && run_speed(*npc) > 0) {
            const bool no_way =
                in_reach ? !movement_locked && nav_goal_off_mesh(*npc, *who).value_or(false) : !outcome.reachable;
            const auto cause = npc_evade_.tick(actor, target, no_way, in_reach,
                                               movement_locked || outcome.held, now, creature_ai().evade_rule());
            if (evades(cause)) {
                evade(*npc, *who, cause, now);
                continue;
            }
        }
        if (!in_reach) continue;
        // In reach: the chase is not a lost one (`NpcAggro::give_up`).
        npc_aggro_.engage(actor, target, now);
        // In reach with nothing throwable yet: every ability is a
        // timer's and none has cleared its cooldown. It stands rather
        // than swinging the one used only for its reach above.
        if (!next.throwable) continue;
        // Only at somebody whose connection has the creature open
        // (`watching`). Everyone in the world is a contender, and a
        // player can stand in reach of a creature their connection has
        // not opened yet -- the population opens a few a tick -- or no
        // longer holds; a swing started at them could be shown to nobody
        // it is aimed at. It waits instead: it used to start, be dropped
        // and be warned about every half second for as long as they
        // stood there (review of !23).
        // A creature it swings at: anybody watching it (`swing_shown_to`).
        if (!swing_shown_to(*npc, target)) continue;
        // A walk stopped for somebody it cannot swing at would leave the
        // creature standing beside them; stopped here, a swing follows.
        stop_chase(*npc);
        // And one they have walked right into steps back to arm's length,
        // facing them, and swings all the same (`step_back`,
        // npc_movement.inl) -- unless it is held where it stands.
        if (!movement_locked) step_back(*npc, *who, reach(swing) * kChaseIntoReach);
        // Standing in reach -- rooted or not -- it faces whom it fights,
        // so a player circling it is turned to rather than struck from
        // behind its back (`face_target`; a step back just begun faces
        // them already).
        if (!ability_locked) face_target(*npc, *who, now);
        // Turning no longer at once (`chase.turn_rate_deg_s`; aggro
        // calibration C4), a legacy swing -- no plan, so no AngleCheck of
        // its own -- waits until they are within 45 degrees of its facing,
        // the gate nearly every melee option of the starter trees carries
        // (SERVER).
        if (creature_ai().chase.turn_rate_deg_s > 0 &&
            aoc::world::facing_off_deg(npc->x, npc->y, npc_facing(*npc), who->x_cm, who->y_cm) >=
                aoc::world::kLegacySwingAngleDeg)
            continue;
        // A lock whose duration did not evaluate, or came to nothing,
        // stands with no end and stops nothing (`standing_lock`), because
        // nothing would ever take it off. Coming to nothing can be the
        // game's own answer -- a target whose DisableReduction has
        // reached one is immune -- and not evaluating is a fault here;
        // the log cannot tell which, so it says both. It is said once
        // per record, which is where a fault would be -- the expression,
        // not the creature.
        for (const auto& on : npc->status.effects)
            if (aoc::world::lock_without_end(on) && endless_locks_.insert(on.name).second)
                spdlog::warn("[Combat] {} stands on {} with no end -- its duration did not evaluate,"
                             " or was not positive -- so it locks nothing", on.name, npc->id);
        // The swing itself, refused last: a creature already in reach
        // and watched still does not begin one under `ability_locked`,
        // computed above.
        if (ability_locked) continue;
        // The selected ability, not a blanket lock inferred from an
        // animation. Tank Ground Pound's launch CC has request None and
        // an authored true filter for its actual effect duration. Every
        // source counts, as in native IsAbilityDisabled: a Cleric's
        // Status_Silenced holds a creature's ability.special uses (#1011).
        if (!immune) {
            const auto* ability = ability_catalog().find(swing.ability_id);
            if (ability && aoc::combat::NpcSilencePolicy::disabling_effect_for_npc(
                    *ability, npc->status.effects, effect_records(), crowd_control_records(),
                    now, swing.cast_duration).effect) continue;
        }
        // A shot lands when its projectile gets there: the launch in the
        // montage, then the flight across the gap at the projectile's own
        // speed (`NpcAttackCatalog::rotation_with_shots`; the playtest brain's `monster_strikes`,
        // dc9f607c). Still one blow on the one clock -- the swing stays in
        // flight until it lands (`NpcAggro::begin_swing` holds the
        // creature to its last landing), so a long shot frees the
        // creature and closes the use then rather than at the montage's
        // `AoCAnimEnd`. A melee swing's flight is nothing.
        const auto shot = npc_shot_speeds_.find(swing.ability_id);
        const double gap = std::sqrt((who->x_cm - npc->x) * (who->x_cm - npc->x) +
                                     (who->y_cm - npc->y) * (who->y_cm - npc->y) +
                                     (who->z_cm - npc->z) * (who->z_cm - npc->z));
        const double flight = shot != npc_shot_speeds_.end() && shot->second > 0 ? gap / shot->second : 0.0;
        // Its landings, its hit windows and its lunge windows onto the
        // one wall clock (`begin_npc_swing`). A timer's own swing is
        // scheduled through this same call, `swing` above already its own
        // `NpcTimerRotation`'s entry when `ready` fired one.
        if (!begin_npc_swing(*npc, target, *who, swing, flight, now)) continue;
        if (!sight_refused_uses_.empty()) sight_swung(actor);
        if (shot != npc_shot_speeds_.end())
            spdlog::info("[Combat] {} looses {} at {} from {:.1f} m, landing in {:.2f} s", npc->id,
                         swing.ability, target, gap / 100.0,
                         swing.landings.empty() ? 0.0 : swing.landings.front().at + flight);
        // Which cycle this throw counted against, and its own bookkeeping
        // reset (abilities/npc_swing_cycle.h).
        aoc::abilities::count_throw(fight, next, now);
        fight.current_option.reset();
        // Seen or not by whoever it is aimed at, who is watching: what is
        // left to fail is this send, or the montage's export to that
        // connection, and then it goes out with no animation; the one
        // being swung at must not then be struck by it, for the same
        // reason a creature with no ability component does not swing.
        // Everyone else watching still sees it, so the animation plays
        // on. Said once per creature and target until a swing at them is
        // shown again, as the other refusals here are.
        // When the swing is over, which is its `AoCAnimEnd` -- or its last
        // landing, if a hit in the montage's tail falls later
        // (`NpcAggro::begin_swing`).
        const double over_seconds = std::chrono::duration<double>(fight.ends_at - now).count();
        if (announce_npc_attack(*npc, swing, *who, over_seconds)) {
            begin_npc_root_motion(*npc, swing, now, over_seconds);
            unshown_swings_.erase({npc->id, target});
        } else {
            npc_aggro_.drop_swing(actor);
            if (unshown_swings_.insert({npc->id, target}).second)
                spdlog::warn("[Combat] {}'s {} was not shown to {}, so it will not land on them;"
                             " said once until one is", npc->id, swing.ability, target);
        }
    }
    // Whoever went on a fighting creature's map this tick, spread to its
    // idle friends nearby (`tick_npc_social`).
    tick_npc_social(now);
    // bInCombat set on a creature with a player on its hate list, from the
    // aggro on as retail's (#385, `guards.combat_info_players`), and cleared
    // on one whose fight is over (`guards.combat_info`, npc_guards.inl).
    if (creature_ai().guards.combat_info_players)
        for (const auto& [actor, fight] : npc_aggro_.all())
            if (std::any_of(fight.hate.begin(), fight.hate.end(),
                            [](const auto& entry) { return !aoc::world::is_npc_key(entry.first); }))
                if (const auto* npc = npc_combat_.find(actor); npc && npc->alive())
                    mark_npc_in_combat(*npc, now, true);
    tick_npc_combat_info(now);
}


/// Whether an evade clock that ran out drops its one target
/// (`evade`): the no-contact clock always (`evade.no_contact_enabled`,
/// off by default), the unreachable clock only with
/// `leash.nav_abuse_leashes` off -- on, it is the leash's NavAbuse gate
/// instead, and the whole creature walks back (`read_fight`).
bool GameServer::evades(aoc::world::EvadeCause cause) const {
    if (cause == aoc::world::EvadeCause::NoContact) return true;
    if (cause == aoc::world::EvadeCause::Unreachable) return !creature_ai().leash.nav_abuse_leashes;
    return false;
}


/// A swing begun on the clock (`NpcAggro::begin_swing`): its point
/// landings at their moments -- a shot's after its flight -- in time
/// order, whichever of them is its anchor; its hit windows
/// (`NpcHitWindow`; round 2, stage 2.2); and its lunge windows
/// (`NpcAggro::begin_lunges`), which replace whatever the last swing left.
///
/// A charge -- `NpcSwing::charges`: its name or its window's record says
/// so and its montage has no lunge window of its own -- travels by root
/// motion this server does not play. With `attacks.charge_travel` it is
/// moved instead, as a lunge (`lunge`, npc_movement.inl): from the swing's
/// start until its last window closes (or its last blow falls), toward
/// where its target stood when it began, at what it takes to arrive by
/// then (bConstantTimeToLocation), stopping at the target's edge or a
/// structure. Retail's hippo closes from wand range and lands 2.892 s
/// after its use, inside its 0.8745-3.3507 s window (Lance Feb 7, c059);
/// the travel's span and its straight line are INFERRED (round 2, stage 2.7).
///
/// `keeps_turn`: a follow-up that goes on with the turn clock of the swing it
/// follows (`NpcAggro::begin_swing`); every other swing starts that clock.
bool GameServer::begin_npc_swing(aoc::world::NpcCombatant& npc, const std::string& target, const aoc::world::Contender& who,
                     const aoc::abilities::NpcSwing& swing, double flight, std::chrono::steady_clock::time_point now,
                     bool keeps_turn, bool closes_gap) {
    int hammerfist_next_max = 0;
    std::optional<aoc::abilities::HammerfistQuakeSchedule> hammerfist_schedule;
    if (swing.ability_id == aoc::abilities::kHammerfistQuakeAbilityId ||
        swing.ability == "CyclopsShaman_HammerfistQuake") {
        int current_max = 1;
        if (const auto* existing = npc_aggro_.find(npc.actor_guid)) {
            if (const auto it = existing->flags.find("HammerfistMax"); it != existing->flags.end()) {
                current_max = std::max(1, it->second);
            }
        }
        hammerfist_next_max = current_max + 1;
        hammerfist_schedule = aoc::abilities::build_hammerfist_quake_schedule(swing, hammerfist_next_max);
    }
    const auto tail_branch = hammerfist_schedule
        ? std::nullopt
        : aoc::abilities::find_npc_tail_branch(swing, timing_catalog(), cast_sections(), ability_hits());
    bool takes_tail = false;
    if (tail_branch) {
        const double roll = std::uniform_real_distribution<double>(0.0, 1.0)(npc_rolls_);
        takes_tail = aoc::abilities::evaluate_npc_tail_branch(tail_branch->trigger, npc.status.effects,
                                                              tail_branch->effect_id,
                                                              aoc::world::EffectClock::now(), roll);
    }
    std::vector<double> lands_at;
    std::vector<size_t> landing_of;
    std::vector<aoc::world::NpcHitWindow> windows;
    double swing_frees_at = swing.frees_at;
    if (hammerfist_schedule) {
        for (const auto& pt : hammerfist_schedule->point_hits) {
            lands_at.push_back(pt.at_s + flight);
            landing_of.push_back(pt.landing_index);
        }
        for (const auto& win : hammerfist_schedule->windows) {
            windows.push_back({win.opens_s, win.closes_s, win.interval_s, win.landing_index,
                               hammerfist_schedule->slam_damage_hit_id});
        }
        swing_frees_at = hammerfist_schedule->ends_at_s;
    } else {
        for (size_t index = 0; index < swing.landings.size(); ++index) {
            const auto& one = swing.landings[index];
            if (tail_branch && !takes_tail && one.at >= tail_branch->section_at) continue;
            if (one.window) {
                windows.push_back({one.at, one.until, one.interval, index});
            } else {
                lands_at.push_back(one.at + flight);
                landing_of.push_back(index);
            }
        }
    }
    const bool allow_empty = swing.motion_only || !swing.montage_effects.empty();
    if (!npc_aggro_.begin_swing(npc.actor_guid, target, lands_at, swing_frees_at, now, allow_empty,
                                landing_of, windows, keeps_turn))
        return false;
    std::vector<aoc::world::NpcLungeWindow> lunge_windows;
    lunge_windows.reserve(swing.lunges.size() + 1);
    constexpr int kVelRelative = 1, kVelRelativeClicked = 3;
    for (const auto& window : swing.lunges) {
        aoc::world::NpcLungeWindow item{window.at, window.end, window.speed, window.constant_time, window.force_look_at};
        item.stop_short_cm = window.stop_short_cm;   // `GameServer::lunge` ignores it for the point window below
        if (window.location_type == kVelRelativeClicked) {
            // Toward where its target stood as the swing began, its clicked location (`NpcAttackCatalog::resolve`), and
            // its offset from there; stopping at the target's edge, as a charge does (Firebrand's Bursting Pounce).
            // Replicate MOVE_Falling | 8 while leaping so client SetOverrideVelocity executes instead of returning early
            // in MOVE_NavWalking.
            item.fixed = true;
            item.falling_mode = true;
            item.toward_x = who.x_cm + window.location[0];
            item.toward_y = who.y_cm + window.location[1];
            item.toward_z = who.z_cm + window.location[2];
        } else if (window.location_type == kVelRelative) {
            const auto goal = aoc::world::relative_lunge_goal(npc.x, npc.y, npc.z, npc_facing(npc), window.location);
            item.fixed = true;
            item.stop_at_point = true;
            item.toward_x = goal[0];
            item.toward_y = goal[1];
            item.toward_z = goal[2];
        }
        lunge_windows.push_back(item);
    }
    if (creature_ai().attacks.charge_travel && (swing.charges || closes_gap) && lunge_windows.empty()) {
        const auto span = aoc::abilities::NpcSwingMotionPolicy::charge_travel_span(
            swing, tail_branch ? std::optional<double>(tail_branch->section_at) : std::nullopt);
        if (span.valid()) {
            aoc::world::NpcLungeWindow travel{span.start_at, span.until, 0.0, true, true};
            travel.fixed = true;
            travel.toward_x = who.x_cm;
            travel.toward_y = who.y_cm;
            travel.toward_z = who.z_cm;
            lunge_windows.push_back(travel);
            spdlog::info("[Movement] {}'s {} charges toward where {} stood, {:.1f} m off, {:.2f}..{:.2f} s",
                         npc.id, swing.ability, target,
                         std::hypot(who.x_cm - npc.x, who.y_cm - npc.y) / 100.0, span.start_at, span.until);
        }
    }
    npc_aggro_.begin_lunges(npc.actor_guid, lunge_windows, now);
    // A held one's jump out of its montage's loop, owed when this clock
    // reaches its resume point (`release_npc_attack`, `attacks.release_held`).
    // Firebrand's flying root-motion loops lead slightly ahead of the loop wrap
    // while keeping `montage_position = releases_at` on the wire, so client
    // montages jump `Loop -> Release` monotonically without a 1-RTT loop wrap
    // breaking `FindRootMotionRepMove` (protocol-ref).
    const auto* swing_plan = npc_plan(npc);
    const double release_lead_s = (swing_plan && swing_plan->firebrand && swing.root_motion_montage) ? 0.10 : 0.0;
    auto& fight = npc_aggro_.fight(npc.actor_guid);
    fight.released = false;
    fight.release_owed = creature_ai().attacks.release_held && swing.releases_at > 0;
    fight.release_at = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                 std::chrono::duration<double>(std::max(0.0, swing.releases_at - release_lead_s)));
    fight.release_x = who.x_cm;
    fight.release_y = who.y_cm;
    fight.release_z = who.z_cm;
    fight.tail_effect_owed = tail_branch && tail_branch->effect_id != 0;
    fight.tail_effect_id = tail_branch ? tail_branch->effect_id : 0;
    fight.tail_effect_at = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                     std::chrono::duration<double>(tail_branch ? tail_branch->effect_at : 0.0));
    fight.branch_jumped = false;
    fight.branch_jumps = 0;
    fight.extra_branch_jumps.clear();
    fight.branch_jump_owed = tail_branch && takes_tail && creature_ai().attacks.release_held;
    fight.branch_jump_pos = tail_branch ? tail_branch->section_at : 0.0;
    fight.branch_jump_at = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                     std::chrono::duration<double>(swing.frees_at));
    if (hammerfist_schedule) {
        fight.flags["HammerfistMax"] = hammerfist_next_max;
        if (creature_ai().attacks.release_held) {
            for (const auto& jump : hammerfist_schedule->jumps) {
                fight.extra_branch_jumps.push_back({
                    now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>(jump.jump_at_s)),
                    jump.montage_pos_s,
                    hammerfist_schedule->slam_damage_hit_id,
                });
            }
        }
    }
    fight.swing_started_at = now;
    fight.montage_effects_applied = 0;
    fight.snapshot_x = who.x_cm;
    fight.snapshot_y = who.y_cm;
    fight.snapshot_z = who.z_cm;
    if (swing.target_snapshot_at) {
        if (*swing.target_snapshot_at <= 0.001) {
            fight.snapshot_owed = false;
            fight.snapshot_taken = true;
        } else {
            fight.snapshot_owed = true;
            fight.snapshot_taken = false;
            fight.snapshot_at = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                          std::chrono::duration<double>(*swing.target_snapshot_at));
        }
    } else {
        fight.snapshot_owed = false;
        fight.snapshot_taken = false;
    }
    fight.has_shot_line = npc_shot_speeds_.count(swing.ability_id) > 0;
    fight.shot_origin_x = npc.x;
    fight.shot_origin_y = npc.y;
    fight.shot_origin_z = npc.z;
    fight.shot_aim_x = who.x_cm;
    fight.shot_aim_y = who.y_cm;
    fight.shot_aim_z = who.z_cm;
    fight.aim_owed = false;
    if (fight.has_shot_line && creature_ai().attacks.arcing_at_spot)
        for (const auto& landing : swing.landings) {
            const auto projectile = ability_hits().projectile_of(swing.ability_id, landing.hit_key);
            const auto* path = projectile ? projectile_paths().record(projectile) : nullptr;
            if (!path || !path->lands_at_spot()) continue;
            fight.aim_owed = true;
            fight.aim_at = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                     std::chrono::duration<double>(landing.at));
            break;
        }
    // Drawn straight-to-target non-homing shots (e.g. Bandit_Aerialist_KillShot) visually track
    // their target throughout the cast/draw and fire along the line at release (`landing.at`).
    if (fight.has_shot_line && !fight.aim_owed)
        for (const auto& landing : swing.landings) {
            const auto projectile = ability_hits().projectile_of(swing.ability_id, landing.hit_key);
            const auto* path = projectile ? projectile_paths().record(projectile) : nullptr;
            if (!path || !aoc::abilities::NpcProjectileAimPolicy::refreshes_straight_shot_at_release(*path)) continue;
            fight.aim_owed = true;
            fight.aim_at = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                     std::chrono::duration<double>(landing.at));
            break;
        }
    return true;
}


/// One not-swinging tick of a creature its StateTree plan fights
/// (abilities/npc_attack_plan.h; docs/creature-ai.md, "Attacks" and
/// "Chase"), aimed at `who`:
///
///  1. Standing -- no walk under way, one a lock holds, or a chase parked
///     at its arrival -- it turns to
///     face them first (`face_target`), so one that stopped turned away
///     turns and its angle gates pass (`attacks.facing_gate`). Not with
///     `chase.turn_rate_deg_s` (aggro calibration C4): it turns in place
///     only in an option's state, entered within that option's
///     AngleCheck, at its Rotate To speed (5.), and otherwise as its chase
///     turns it (3.) -- retail's tree, whose Rotate To sits beside the
///     UseAbility and whose MoveTo faces its movement.
///  2. A follow-up the last swing rolled is tried on its own gates;
///     otherwise the plan's options in tree order (`choose_option`): edge
///     to edge in 3D, the half-angle off its facing, the cooldowns, the
///     fight's own clock, its health, a roll.
///  3. None: it chases, to its tree's own ArrivalDistance edge to edge at
///     its tree's speed (`chase.tree_arrival`, `chase.tree_speed`).
///  4. The unreachable clock counts while its chase has no way to them and
///     they are past where it stops (`aoc::world::plan_in_reach`), and goes
///     on so through an option that does not stop it; one that does, a
///     lock, or arriving decays it (protocol notes).
///  5. One chosen, watched, unlocked: it stops -- only for an option whose
///     tree says bShouldStopMovement (`attacks.stop_per_ability`); its
///     chase walks on through any other -- steps back from a player
///     inside it, faces them and swings; the option's cooldowns are armed
///     when the swing ends (`finish_swing`, in the swinging branch).
void GameServer::fight_with_plan(aoc::world::NpcCombatant& npc, aoc::world::NpcFight& fight,
                     const aoc::world::NpcCombatPlan& plan, const aoc::abilities::NpcPlannedRotation& planned,
                     const aoc::world::Contender& who, std::chrono::steady_clock::time_point now,
                     bool movement_locked, bool ability_locked) {
    const auto actor = npc.actor_guid;
    const auto& ai = creature_ai();
    const std::string& target = who.key;
    const double body = npc_body_radius(npc);
    // 1.
    const auto walking = npc_walkers_.find(actor);
    const bool standing =
        walking == npc_walkers_.end() || walking->second.held || walking->second.walk.parked;
    if (standing && !ability_locked && !(ai.chase.turn_rate_deg_s > 0)) face_target(npc, who, now);
    // 2.
    aoc::abilities::PlanContext context;
    context.now = now;
    context.edge_cm = aoc::world::NpcAggro::edge_distance_3d(npc.x, npc.y, npc_reach_floor(npc), body, who,
                                                             aoc::world::kPlayerCapsuleRadiusCm, npc_reach_slack_cm(npc),
                                                             npc_reach_slack_up_cm(npc));
    context.facing_off_deg = aoc::world::facing_off_deg(npc.x, npc.y, npc_facing(npc), who.x_cm, who.y_cm);
    const auto seconds_since = [&](std::chrono::steady_clock::time_point since) {
        return since.time_since_epoch().count() ? std::chrono::duration<double>(now - since).count() : 0.0;
    };
    context.combat_s = seconds_since(fight.began);
    const auto stood = npc_stood_up_at_.find(actor);
    context.tree_s = seconds_since(stood != npc_stood_up_at_.end() ? stood->second : npc_tree_epoch_);
    // A plan with phases (W39): its phase's own clock, from the fight's start until a swing first moves it on.
    context.phase_s = fight.phase_began.time_since_epoch().count() ? seconds_since(fight.phase_began) : context.combat_s;
    context.health_fraction =
        npc.max_health > 0 ? static_cast<double>(npc.health) / static_cast<double>(npc.max_health) : 1.0;
    context.elite_rank = npc.elite_rank;
    // The target's own health and effects only for a plan that asks them
    // (a snapshot is a copy of the whole character).
    const bool asks_target_health = std::any_of(plan.options.begin(), plan.options.end(), [](const auto& option) {
        return (option.health && option.health->of_target) ||
               (option.missing_health_chance && option.missing_health_chance->of_target);
    });
    const bool asks_target_effects = std::any_of(plan.options.begin(), plan.options.end(), [](const auto& option) {
        return std::any_of(option.effects.begin(), option.effects.end(),
                           [](const auto& gate) { return gate.of_target; });
    });
    decltype(character_states_.snapshot(target)) target_state;
    if (const auto other = aoc::world::npc_of(target)) {
        // A creature it fights (docs/creature-ai.md, "Guards"): its own
        // health and what stands on it.
        if (const auto* victim = npc_combat().find(*other)) {
            if (asks_target_health && victim->max_health > 0)
                context.target_health_fraction =
                    static_cast<double>(victim->health) / static_cast<double>(victim->max_health);
            if (asks_target_effects) context.target_effects = &victim->status.effects;
        }
    } else if (asks_target_health || asks_target_effects) {
        target_state = character_states_.snapshot(target);
    }
    if (target_state && asks_target_health && target_state->health.maximum > 0)
        context.target_health_fraction = target_state->health.current / target_state->health.maximum;
    if (target_state && asks_target_effects) context.target_effects = &aoc::world::standing_effects(*target_state);
    // STC_HasEffect_C on itself: what stands on it now.
    context.own_effects = &npc.status.effects;
    // The fight's initial cooldowns, rolled on its first tick (`roll_fight`), and IsSeason: the world season the
    // fight began in, read once (docs/seasons.md).
    aoc::abilities::roll_fight(fight, plan, npc_rolls_, world_season_now().season);
    context.season = fight.season;
    context.facing_gate = ai.attacks.facing_gate;
    // Line of sight (round 2; npc_sight.inl): an option's own
    // STC_HasLineOfSight_C gate through the cache (`sight.options`), and
    // last, the record's own check at the use, traced afresh
    // (`sight.at_use`): an option refused there passes to the next.
    const auto sees_fn = [&](bool world_static_only) {
        return npc_sees_contender(npc, who, world_static_only, true, now);
    };
    std::optional<std::function<bool(bool)>> sees;
    if (ai.sight.asks(ai.sight.options)) {
        sees.emplace(std::ref(sees_fn));
        context.sees = &*sees;
    }
    const auto cc_disabled_fn = [&](const aoc::world::NpcPlanOption& option) {
        if (aoc::world::ignores_crowd_control(npc.monster_definition)) return false;
        const auto* ability = ability_catalog().find(option.ability_id);
        double cast_duration = 0.0;
        const size_t idx = static_cast<size_t>(&option - plan.options.data());
        if (idx < planned.swings.size() && planned.swings[idx]) {
            cast_duration = planned.swings[idx]->cast_duration;
        }
        return ability && aoc::combat::NpcSilencePolicy::disabling_effect_for_npc(
            *ability, npc.status.effects, effect_records(), crowd_control_records(),
            now, cast_duration).effect != nullptr;
    };
    const std::function<bool(const aoc::world::NpcPlanOption&)> cc_disabled(std::ref(cc_disabled_fn));
    context.cc_disabled = &cc_disabled;
    const bool chase_los_arrival = ai.sight.asks(ai.sight.chase_arrival) && plan.chase && plan.chase->check_los_at_arrival;
    const auto usable_fn = [&](const aoc::world::NpcPlanOption& option) {
        if (option.action) return true;   // no ability to use (W37/W42)
        if (option.ability == "CyclopsShaman_TreePickup" && !attached_characters_.is_planted(actor)) return false;
        if (cc_disabled_fn(option)) return false;
        if (!ai.sight.asks(ai.sight.at_use)) return true;
        if (targeting_catalog().los().at_use(option.ability_id)) {
            return sight_lets_use(npc, who, option.ability_id, option.ability, now);
        }
        const size_t idx = static_cast<size_t>(&option - plan.options.data());
        if (idx < planned.swings.size() && planned.swings[idx] &&
            aoc::abilities::NpcSightPolicy::requires_los_to_cast(false, chase_los_arrival, *planned.swings[idx])) {
            npc_sight();
            if (npc_sees_contender(npc, who, false, false, now)) return true;
            if (sight_refused_uses_.insert({npc.actor_guid, option.ability_id}).second)
                spdlog::info("[Combat] {} does not use {} at {}: it cannot see them (hit LOS)",
                             npc.id, option.ability, who.key);
            return false;
        }
        return true;
    };
    const std::function<bool(const aoc::world::NpcPlanOption&)> usable(std::ref(usable_fn));
    context.usable = &usable;
    // Planted Totem Tree reads its owner's enrage state (`parent:IsEnraged` in ST_CyclopsShamanTotemTree).
    if (const auto tree_owner = attached_characters_.owner_of_attached(actor)) {
        const auto* owner_npc = npc_combat_.find(*tree_owner);
        const auto* owner_fight = npc_aggro_.find(*tree_owner);
        const bool owner_enraged = (owner_fight && owner_fight->phase == 2) ||
            (owner_npc && effects().standing_effect(*tree_owner, 0x63344d835684ULL).has_value());
        fight.flags["parent:IsEnraged"] = owner_enraged ? 1 : 0;
    }
    // STC_TargetsInRangeCheck_C (`NpcPlanHatedNear`): hated players within `within_cm` centre-to-centre in 3D.
    const auto hated_within_fn = [&](double within_cm) {
        int found = 0;
        for (const auto& [key, entry] : fight.hate) {
            const auto* cs = clients_.find(key);
            if (!cs || !cs->position_current) continue;
            const auto& at = *cs->position_current;
            const double dx = static_cast<double>(at[0]) - npc.x, dy = static_cast<double>(at[1]) - npc.y,
                         dz = static_cast<double>(at[2]) - npc.z;
            if (std::sqrt(dx * dx + dy * dy + dz * dz) <= within_cm) ++found;
        }
        return found;
    };
    const std::function<int(double)> hated_within(std::ref(hated_within_fn));
    context.hated_within = &hated_within;
    // GetArraySize(GetSpawnedNpcsFromInstigator()) (`NpcPlanOption::adds_at_most`): its chain's live adds.
    const auto adds_alive_fn = [&] { return creature_adds_ ? static_cast<int>(creature_adds_->live_of(actor)) : 0; };
    const std::function<int()> adds_alive(std::ref(adds_alive_fn));
    context.adds_alive = &adds_alive;
    // An option's utility target selector (`NpcPlanOption::aim`, W37/W42: Skla'Risha ParasiteSpray / PoisonTail,
    // Tumok TotemCharge / SporeSpray / Fixate).
    const auto aim_pick = [&](const aoc::world::NpcPlanOption& option) -> std::optional<aoc::world::Contender> {
        if (!option.aim) return std::nullopt;
        const auto& aim = *option.aim;
        const auto check_candidate = [&](const std::string& key, double& out_centre) -> std::optional<aoc::world::Contender> {
            const auto* cs = clients_.find(key);
            if (!cs || !cs->position_current) return std::nullopt;
            auto one = contender_of(*cs, key, now);
            if (!one.alive) return std::nullopt;
            const double dx = one.x_cm - npc.x, dy = one.y_cm - npc.y, dz = one.z_cm - npc.z;
            const double centre = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (aim.within_cm && !(centre < *aim.within_cm)) return std::nullopt;
            const double edge = aoc::world::NpcAggro::edge_distance_3d(npc.x, npc.y, npc_reach_floor(npc), body, one,
                                                                       aoc::world::kPlayerCapsuleRadiusCm,
                                                                       npc_reach_slack_cm(npc), npc_reach_slack_up_cm(npc));
            if (option.within_cm && !(edge <= *option.within_cm)) return std::nullopt;
            if (option.beyond_cm && !(edge > *option.beyond_cm)) return std::nullopt;
            if (aim.without_effect) {
                const auto state = character_states_.snapshot(key);
                if (!state) return std::nullopt;
                const auto& standing = aoc::world::standing_effects(*state);
                if (std::any_of(standing.begin(), standing.end(), [&](const auto& on) {
                        return !on.removed && on.record == aim.without_effect;
                    }))
                    return std::nullopt;
            }
            out_centre = centre;
            return one;
        };
        if (aim.fixate && !fight.fixate_target.empty() && fight.hate.count(fight.fixate_target)) {
            double centre = 0.0;
            if (auto held = check_candidate(fight.fixate_target, centre)) return held;
        }
        std::optional<aoc::world::Contender> best;
        double best_score = -1.0;
        for (const auto& [key, entry] : fight.hate) {
            double centre = 0.0;
            auto one = check_candidate(key, centre);
            if (!one) continue;
            double score = aim.distance_scale_cm ? centre / *aim.distance_scale_cm : 1.0;
            if (aim.prefer_beyond_cm && centre >= *aim.prefer_beyond_cm) score += 1.0;
            if (aim.prefer_within_cm && centre <= *aim.prefer_within_cm) score += 1.0;
            if (aim.random_score) score += std::uniform_real_distribution<double>(0.0, 1.0)(npc_rolls_);
            if (key == who.key) score *= aim.most_hated_score;
            if (score > best_score) {
                best_score = score;
                best = std::move(one);
            }
        }
        return best;
    };
    const auto aim_found_fn = [&](const aoc::world::NpcPlanOption& option) { return aim_pick(option).has_value(); };
    const std::function<bool(const aoc::world::NpcPlanOption&)> aim_found(std::ref(aim_found_fn));
    context.aim_found = &aim_found;
    std::optional<size_t> chosen;
    bool follow_up = false;
    // A follow-up whose transition leaves the Rotate To it turns by running
    // goes on with the turn clock of the swing it follows
    // (`NpcPlanFollowUp::keeps_turn`): the Dunir tank's second and third
    // hammer turn only in the first second of its first.
    bool keeps_turn = false;
    if (plan.firebrand) {
        // Complete any scripted ground return walk (#146 Move to Location) before choosing the next cast or chase.
        if (const auto w = npc_walkers_.find(actor); w != npc_walkers_.end() && w->second.move_to) {
            return;
        }
        // Firebrand's StateTree kit (`features/world_bosses/data/firebrand_kit.h`) + encounter runtime.
        aoc::world_bosses::FirebrandSense sense;
        sense.target = target;
        const double facing = npc_facing(npc);
        for (const auto& [key, entry] : fight.hate) {
            const auto* cs = clients_.find(key);
            if (!cs || !cs->position_current) continue;
            const auto& p = *cs->position_current;
            aoc::world_bosses::HatedSpot spot;
            spot.key = key;
            spot.centre_cm = std::sqrt((p[0] - npc.x) * (p[0] - npc.x) + (p[1] - npc.y) * (p[1] - npc.y) +
                                       (p[2] - npc.z) * (p[2] - npc.z));
            spot.edge_cm = std::max(0.0, spot.centre_cm - body - aoc::world::kPlayerCapsuleRadiusCm);
            spot.off_deg = aoc::world::facing_off_deg(npc.x, npc.y, facing, p[0], p[1]);
            sense.hated.push_back(std::move(spot));
        }
        const auto zones_fn = [&](double range_cm, bool patches_only) {
            return firebrand_zones_within(npc, range_cm, patches_only);
        };
        const std::function<int(double, bool)> zones(std::ref(zones_fn));
        sense.owned_zones = &zones;
        const int phase_before = fight.dragon.phase;
        chosen = aoc::world_bosses::firebrand_choose(plan, planned, fight, context, sense, npc_rolls_);
        if (fight.dragon.phase != phase_before)
            spdlog::info("[Combat] {} (Firebrand) steps into its phase {} at {:.0f}% health: {}", npc.id, fight.dragon.phase,
                         100.0 * context.health_fraction, aoc::world_bosses::describe_firebrand(fight.dragon, now));
        if (fight.dragon.return_to_takeoff_owed) {
            firebrand_encounter().land_at_takeoff(actor, fight.dragon);
            if (!chosen) {
                if (const auto w = npc_walkers_.find(actor); w != npc_walkers_.end() && w->second.move_to) {
                    return;
                }
            }
        }
        if (fight.dragon.in_flight) movement_locked = true;
    } else if (plan.kit) {
        // A Harbinger commander's own kit (abilities/commander_kit.h, `harbinger_commander_kits`): its tree's phases,
        // sequence and chains, not the options in order. Haunting Warp's ring is anybody on its map, a player
        // whose position is known, 20-40 m away on the ground.
        const auto ring_fn = [&](double low_cm, double high_cm) {
            for (const auto& [key, entry] : fight.hate) {
                const auto* cs = clients_.find(key);
                if (!cs || !cs->position_current) continue;
                const auto& at = *cs->position_current;
                const double gap = std::hypot(static_cast<double>(at[0]) - npc.x, static_cast<double>(at[1]) - npc.y);
                if (gap >= low_cm && gap <= high_cm) return true;
            }
            return false;
        };
        const std::function<bool(double, double)> ring(std::ref(ring_fn));
        context.someone_between = &ring;
        // Harbinger H5b2 (`harbinger_wardens`): a Summon a swing's end owed is served first, then whether a Warden of its
        // stands or is on its way, from its run's spawn book (STC_Ancient_One_HasWarden).
        if (plan.kit->wardens) {
            if (fight.kit.summon_owed > 0) serve_commander_summon(npc, fight, *plan.kit);
            fight.kit.warden_stands = dynamic_events_ && dynamic_events_->summoned(npc.id) > 0;
        }
        const int phase_before = fight.kit.phase;
        const auto doing_before = fight.kit.doing;
        chosen = aoc::abilities::kit_choose(plan, planned, fight, context);
        context.someone_between = nullptr;
        // The Summon its step completed in this choice (the Teleport passed, or nothing to throw).
        if (fight.kit.summon_owed > 0) serve_commander_summon(npc, fight, *plan.kit);
        // The Warden phase's #53 Stationary: nothing chosen, it stands where it is, facing its target.
        if (!chosen && fight.kit.stationary) movement_locked = true;
        // Combat Initialization's RemoveEffect, before its Teleport is thrown below.
        if (fight.kit.clear_essence) {
            fight.kit.clear_essence = false;
            clear_commander_essence(npc, *plan.kit, "its fight begins (Combat Initialization)");
        }
        using Doing = aoc::world::NpcKitState::Doing;
        if (fight.kit.doing == Doing::Step && doing_before != Doing::Step)
            spdlog::info("[Combat] {} ({}) takes its health step at {:.0f}% health: it stops, teleports, and its "
                         "phase steps on", npc.id, plan.kit->commander, 100.0 * context.health_fraction);
        if (fight.kit.phase != phase_before) say_kit(npc, plan.kit->commander, fight.kit, now);
    } else {
        if (!fight.follow_up.empty()) {
            chosen = aoc::abilities::choose_follow_up(plan, planned, fight.follow_up, fight, context, npc_rolls_);
            follow_up = chosen.has_value();
            keeps_turn = follow_up && aoc::abilities::follow_up_keeps_turn(plan, fight, *chosen);
            fight.follow_up.clear();
        }
        if (!chosen) chosen = aoc::abilities::choose_option(plan, planned, fight, context, npc_rolls_);
    }
    // Tumok `TreePhase` mushroom grab: below `EnragedRoar` / `TreePickup`, above normal fixate/melee.
    if (!ability_locked && fight.phase < plan.phases.size() && plan.phases[fight.phase].name == "TreePhase") {
        const bool high_priority = chosen && (plan.options[*chosen].ability == "CyclopsShaman_EnragedRoar" ||
                                              plan.options[*chosen].ability == "CyclopsShaman_TreePickup");
        if (!high_priority && tumok_mushrooms_ && tumok_mushrooms_->tracked_mushroom_count(actor) > 0) {
            const auto tree_actor = attached_characters_.attached_of(actor);
            const auto* tree_npc = tree_actor ? npc_combat_.find(*tree_actor) : nullptr;
            if (tree_actor && attached_characters_.is_planted_tree(*tree_actor) && tree_npc && tree_npc->alive() &&
                tumok_mushrooms_->step_tree_phase(actor, now, movement_locked)) {
                return;
            }
        }
    }
    // A wait under a state that stops it (the tank's Combo3 -> its finish
    // wait, `NpcPlanOption::hold_stands`): it stands where it is, facing.
    if (!chosen && aoc::abilities::holds_still(fight, now)) movement_locked = true;
    // A plan with a stand waits out any swing's hold where it is (`waits_out_hold`).
    if (!chosen && !plan.kit && aoc::abilities::waits_out_hold(plan, fight, now)) movement_locked = true;
    // A state that only turns and waits (W35 `stands`): ST_AshenHauntMage's
    // NoRangeAttackAvailable, every ranged attack cooling down 3.6-26 m off
    // in sight. It stands where it is, faces its target at the state's own
    // Rotate To speed, and picks again.
    const aoc::world::NpcPlanStand* stand =
        !plan.kit && !follow_up ? aoc::abilities::stands_at(plan, chosen, fight, context) : nullptr;
    if (stand) {
        chosen.reset();
        movement_locked = true;
    }
    // 3.
    ChaseStop stop = plan_chase_stop(npc, plan, aoc::world::is_npc_key(who.key));
    if (!chosen && stop.arrival_edge_cm) {
        if (const auto narrowed = aoc::abilities::NpcChaseGoalResolver::narrowed_arrival_edge_cm(
                plan, planned, *stop.arrival_edge_cm, cc_disabled_fn)) {
            stop.arrival_edge_cm = *narrowed;
        }
    }
    // At its arrival out of sight, it closes on (`sight.chase_arrival`,
    // npc_sight.inl): an archer whose target stepped behind a rock walks
    // until it sees them.
    if (!chosen) sight_chase_stop(npc, plan, who, context.edge_cm, stop, now);
    ChaseOutcome outcome;
    if (!chosen) {
        if (!movement_locked) outcome = chase(npc, who, stop);
        if ((movement_locked || outcome.standing) && !ability_locked)
            face_target(npc, who, now,
                        stand ? std::optional<double>(swing_turn_rate(&stand->gates, 0.0)) : std::nullopt);
    }
    // 4. Retail's path flags (protocol notes): chasing, it
    // has no way to them when its chase says so and it is not inside where
    // its chase stops (`aoc::world::plan_in_reach`, AlreadyAtGoal) -- not
    // the farthest of its options, which a bear's RearUp put at 2400 cm
    // (#156). Closing on a target it cannot see (`sight_chase_stop`), it is
    // not at its goal whatever the distance. Choosing an option asks no
    // chase: one that stops it clears its move (StopMovement), any other
    // leaves its move standing -- and retail refreshes a standing move every
    // tick (UpdateMoveRequest protocol-ref): at its goal that is AlreadyAtGoal,
    // elsewhere the path to where they are now, which the navmesh answers
    // here (`nav_way_to`). Keeping the flag its chase last had was not that:
    // a Rockling the navmesh gave no way at 7.7 m kept it through 5 s of
    // swings at 68 cm and leashed home whole (#1078).
    const double stop_edge = stop.arrival_edge_cm ? *stop.arrival_edge_cm : chase_stop_cm(stop) - stop.radii_cm;
    const bool at_goal = aoc::world::plan_in_reach(context.edge_cm, stop_edge, sight_closing_.count(actor) > 0);
    // At its goal, `bUseFallbackLocation`: whether their feet are off the navmesh -- one floor query, no path.
    const bool goal_off_mesh = at_goal && !movement_locked && nav_goal_off_mesh(npc, who).value_or(false);
    std::optional<bool> no_way = aoc::world::plan_no_way(
        chosen.has_value(),
        chosen && aoc::abilities::stops_for_swing(plan.options[*chosen], ai.attacks.stop_per_ability),
        outcome.reachable, at_goal, goal_off_mesh);
    // Asked only while its clock runs: a flag that stands false costs no path.
    if (!no_way && !movement_locked && npc_evade_.unreachable_seconds(actor) > 0)
        if (const auto way = nav_way_to(npc, who)) no_way = !*way;
    // In reach for the no-contact clock: acting on them, or at its goal.
    const bool in_reach = chosen.has_value() || at_goal;
    if (ai.evade.enabled && run_speed(npc) > 0) {
        const auto cause = npc_evade_.tick(actor, target, no_way, in_reach,
                                           movement_locked || outcome.held, now, ai.evade_rule());
        if (evades(cause)) {
            evade(npc, who, cause, now);
            return;
        }
    }
    if (!chosen) return;
    // 5.
    const auto& option = plan.options[*chosen];
    // Its chase stops for the swing only where its tree's UseAbility
    // says bShouldStopMovement (`attacks.stop_per_ability`, stage 3 M3):
    // a goblin's swing walks on to its arrival and parks there; a wolf's
    // Bite stops it where it stands.
    if (aoc::abilities::stops_for_swing(option, ai.attacks.stop_per_ability)) stop_chase(npc);
    if (option.action) {
        // A state that uses no ability (W37/W42): self effects, blackboard flag sets, cooldowns, optional fixate
        // selection (Tumok TreePhase), and its wait (Skla'Risha SubmergedWait 1 s).
        for (const auto& self : option.self_effects) hold_npc_self_effect(npc.actor_guid, self, "its " + option.state);
        aoc::abilities::apply_sets(fight, option);
        aoc::abilities::arm_cooldowns(fight, option, now, ai.attacks.rolled_cooldowns ? &npc_rolls_ : nullptr);
        if (option.aim && option.aim->fixate) {
            if (const auto picked = aim_pick(option)) fight.fixate_target = picked->key;
        }
        if (option.wait_s && *option.wait_s > 0) {
            fight.hold_until = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                         std::chrono::duration<double>(*option.wait_s));
            fight.hold_stands = true;
        }
        spdlog::debug("[Combat] {} runs {}", npc.id, option.state);
        return;
    }
    // Whom it is thrown at: Firebrand's kit selector (`fight.dragon.aim`) or the option's utility selector (`aim_pick`),
    // else the primary target `who`.
    std::optional<aoc::world::Contender> aimed;
    if (plan.firebrand && !fight.dragon.aim.empty()) {
        if (const auto* cs = clients_.find(fight.dragon.aim); cs && cs->position_current) {
            aimed.emplace();
            aimed->key = fight.dragon.aim;
            aimed->x_cm = (*cs->position_current)[0];
            aimed->y_cm = (*cs->position_current)[1];
            aimed->z_cm = (*cs->position_current)[2];
        }
    } else if (option.aim) {
        aimed = aim_pick(option);
    }
    const aoc::world::Contender& at = aimed ? *aimed : who;
    if (aimed && aimed->key != who.key)
        spdlog::info("[Combat] {}'s {} picks {} by its selector, not {}", npc.id, option.ability, aimed->key, who.key);
    npc_aggro_.engage(actor, at.key, now);
    // At a creature: anybody watching it (`swing_shown_to`).
    if (!swing_shown_to(npc, at.key)) return;
    if (!movement_locked) step_back(npc, at, chase_stop_cm(stop));
    // At the option's own Rotate To speed from here (`chase.tree_turn_rate`):
    // its state is entered -- this is second 0 of its turn, or as far into
    // it as the swing it follows got (`keeps_turn`) -- and its turn runs
    // beside the swing.
    const double turned_s = keeps_turn ? std::chrono::duration<double>(now - fight.turn_began).count() : 0.0;
    if (!ability_locked) face_target(npc, at, now, swing_turn_rate(&option, turned_s));
    for (const auto& on : npc.status.effects)
        if (aoc::world::lock_without_end(on) && endless_locks_.insert(on.name).second)
            spdlog::warn("[Combat] {} stands on {} with no end -- its duration did not evaluate,"
                         " or was not positive -- so it locks nothing", on.name, npc.id);
    if (ability_locked) return;
    const auto& swing = *planned.swings[*chosen];
    if (!aoc::world::ignores_crowd_control(npc.monster_definition)) {
        const auto* ability = ability_catalog().find(swing.ability_id);
        if (ability && aoc::combat::NpcSilencePolicy::disabling_effect_for_npc(
                *ability, npc.status.effects, effect_records(), crowd_control_records(),
                now, swing.cast_duration).effect) return;
    }
    if (swing.instant_self) {
        // Montage-less instant self ability (e.g. `CyclopsShamanTree_RootFissures`): executes immediately
        // without `begin_npc_swing`/`announce_npc_attack`, mirroring `option.action`.
        for (const auto& self : option.self_effects) hold_npc_self_effect(npc.actor_guid, self, "its " + option.state);
        aoc::abilities::apply_sets(fight, option);
        aoc::abilities::arm_cooldowns(fight, option, now, ai.attacks.rolled_cooldowns ? &npc_rolls_ : nullptr);
        if (option.aim && option.aim->fixate) fight.fixate_target = at.key;
        if (option.wait_s && *option.wait_s > 0) {
            fight.hold_until = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                         std::chrono::duration<double>(*option.wait_s));
            fight.hold_stands = true;
        }
        for (size_t idx = 0; idx < swing.landings.size(); ++idx) {
            land_npc_on_self(npc, swing, swing.landings[idx], idx);
            const auto* still = npc_combat_.find(actor);
            if (!still || !still->alive()) break;
        }
        spdlog::info("[Combat] {} casts instant self {} ({})", npc.id, swing.ability, option.state);
        return;
    }
    const auto shot = npc_shot_speeds_.find(swing.ability_id);
    const double gap = std::sqrt((at.x_cm - npc.x) * (at.x_cm - npc.x) + (at.y_cm - npc.y) * (at.y_cm - npc.y) +
                                 (at.z_cm - npc.z) * (at.z_cm - npc.z));
    const double flight = shot != npc_shot_speeds_.end() && shot->second > 0 ? gap / shot->second : 0.0;
    const bool closes_gap = closes_gap_travel(&option, swing, flight);
    // A swing that only plays (`NpcSwing::motion_only`, the bear's
    // RearUp) has nothing to land and runs to its AoCAnimEnd all the
    // same, its follow-up rolled at the end (`begin_npc_swing`).
    if (!begin_npc_swing(npc, at.key, at, swing, flight, now, keeps_turn, closes_gap)) return;
    fight.current_option = *chosen;
    // What its state puts on itself beside the ability and the flags it writes (W37/W42: Skla'Risha's split tail,
    // submerge flags, Tumok fixate target).
    for (const auto& self : option.self_effects) hold_npc_self_effect(npc.actor_guid, self, "its " + option.state);
    aoc::abilities::apply_sets(fight, option);
    if (option.aim && option.aim->fixate) fight.fixate_target = at.key;
    if (!sight_refused_uses_.empty()) sight_swung(npc.actor_guid);
    if (shot != npc_shot_speeds_.end())
        spdlog::info("[Combat] {} looses {} at {} from {:.1f} m, landing in {:.2f} s", npc.id, swing.ability,
                     at.key, gap / 100.0, swing.landings.empty() ? 0.0 : swing.landings.front().at + flight);
    // Armed at the throw only with `attacks.cooldown_after_swing` off;
    // on, at the swing's end (`finish_swing`).
    if (!ai.attacks.cooldown_after_swing)
        aoc::abilities::arm_cooldowns(fight, option, now, ai.attacks.rolled_cooldowns ? &npc_rolls_ : nullptr);
    spdlog::info("[Combat] {} uses {} ({}{}): {:.0f} cm edge, {:.0f} deg off; {} from the swing's {}", npc.id,
                 swing.ability, option.state, follow_up ? ", a follow-up" : "", context.edge_cm,
                 context.facing_off_deg, aoc::abilities::describe_arms(option),
                 ai.attacks.cooldown_after_swing ? "end" : "start");
    const double over_seconds = std::chrono::duration<double>(fight.ends_at - now).count();
    if (announce_npc_attack(npc, swing, at, over_seconds, closes_gap)) {
        begin_npc_root_motion(npc, swing, now, over_seconds);
        unshown_swings_.erase({npc.id, at.key});
        if (plan.firebrand) {
            firebrand_encounter().on_ability_started(
                actor, static_cast<aoc::world_bosses::FirebrandRole>(*chosen), now, fight.dragon, at.key);
        }
    } else {
        npc_aggro_.drop_swing(actor);
        if (unshown_swings_.insert({npc.id, at.key}).second)
            spdlog::warn("[Combat] {}'s {} was not shown to {}, so it will not land on them;"
                         " said once until one is", npc.id, swing.ability, at.key);
    }
}


bool GameServer::npc_alert_tick(aoc::world::NpcCombatant& npc, aoc::world::NpcFight& fight,
                                const aoc::world::Contender& who, std::chrono::steady_clock::time_point now,
                                bool movement_locked, bool ability_locked) {
    using aoc::world::NpcAlertExit;
    using Move = aoc::world::NpcAlertOrders::Move;
    const auto* entry = npc.monster_definition ? npc_class_plan(*npc.monster_definition) : nullptr;
    if (!entry || !entry->alert || !entry->plan.alert) {
        fight.alert_done = true;
        return false;
    }
    const auto& program = *entry->plan.alert;
    if (!fight.alert) {
        // Only a fight a notice began: one a blow began -- a row with damage on it -- is fought at once (retail's
        // look begins in Aggroed, and its first question is the creature's own health).
        if (std::any_of(fight.hate.begin(), fight.hate.end(), [](const auto& row) { return row.second.damage > 0; })) {
            fight.alert_done = true;
            return false;
        }
        fight.alert = std::make_shared<aoc::world::NpcAlertRun>();
    }
    auto& run = *fight.alert;
    const double dx = who.x_cm - npc.x, dy = who.y_cm - npc.y, dz = who.z_cm - npc.z;
    aoc::world::NpcAlertView view;
    view.now_s = steady_seconds(now);
    view.health_fraction = npc.max_health > 0 ? static_cast<double>(npc.health) / npc.max_health : 1.0;
    view.target_valid = who.alive;
    view.target_dead = !who.alive;
    view.centre_cm = std::sqrt(dx * dx + dy * dy + dz * dz);
    view.edge_cm = std::max(0.0, view.centre_cm - npc_body_radius(npc) - aoc::world::kPlayerCapsuleRadiusCm);
    view.angle_off_deg = aoc::world::facing_off_deg(npc.x, npc.y, npc_facing(npc), who.x_cm, who.y_cm);
    view.hearing_cm = npc.monster_definition->intelligence.hearing_radius_cm;
    view.sight_cm = npc.monster_definition->intelligence.sight_radius_cm;
    view.cooling = [&](const std::string& id) {
        const auto it = fight.cooldown_ready.find(id);
        return it != fight.cooldown_ready.end() && now < it->second;
    };
    view.roll = [this] { return std::uniform_real_distribution<double>(0.0, 1.0)(npc_rolls_); };
    if (fight.alert_ability && !fight.swinging) {
        fight.alert_ability.reset();
        view.ability = aoc::world::NpcAlertView::Ability::Succeeded;
    }
    const auto orders = run.tick(program, view);
    for (const auto& [id, seconds] : orders.arm)
        fight.cooldown_ready[id] = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                             std::chrono::duration<double>(seconds));
    if (!orders.entered.empty()) {
        std::string states;
        for (const auto& one : orders.entered) states += (states.empty() ? "" : " > ") + one;
        spdlog::info("[Alert] {} looks at {} ({:.1f} m): {}", npc.id, who.key, view.centre_cm / 100.0, states);
    }
    if (orders.exit != NpcAlertExit::None) {
        fight.alert.reset();
        fight.alert_done = true;
        fight.alert_ability.reset();
        static constexpr const char* kExits[] = {"", "it fights", "it goes back to idle", "it leashes", "it is dead"};
        spdlog::info("[Alert] {} stops looking at {}: {}", npc.id, who.key, kExits[static_cast<int>(orders.exit)]);
        switch (orders.exit) {
        case NpcAlertExit::Combat: return false;
        case NpcAlertExit::Idle:
            // ResetToIdle: its threat table cleared, its stroll goes on where it is.
            stop_chase(npc);
            npc_aggro_.forget(npc.actor_guid);
            return true;
        case NpcAlertExit::Leash: walk_to_leash_point(npc); return true;
        default: return true;
        }
    }
    // It watches them: the fight is not a lost one while it looks (`NpcAggro::give_up`).
    npc_aggro_.engage(npc.actor_guid, who.key, now);
    if (orders.face_deg_s && !ability_locked) face_target(npc, who, now, *orders.face_deg_s);
    if (orders.throw_ability) {
        const auto it = entry->alert_swings.find(orders.throw_ability->ability_id);
        bool thrown = false;
        if (!ability_locked && it != entry->alert_swings.end() && swing_shown_to(npc, who.key)) {
            if (orders.throw_ability->stop_movement) stop_chase(npc);
            if (begin_npc_swing(npc, who.key, who, it->second, 0.0, now)) {
                const double over_seconds = std::chrono::duration<double>(fight.ends_at - now).count();
                thrown = announce_npc_attack(npc, it->second, who, over_seconds, false);
                if (thrown) begin_npc_root_motion(npc, it->second, now, over_seconds);
                else npc_aggro_.drop_swing(npc.actor_guid);
            }
        }
        if (thrown) {
            fight.alert_ability = orders.throw_ability->ability_id;
            spdlog::info("[Alert] {} uses {} at {}", npc.id, orders.throw_ability->ability, who.key);
        } else {
            run.throw_failed = true;
        }
    }
    if (movement_locked) return true;
    const auto* task = orders.moving;
    switch (orders.move) {
    case Move::None: break;
    case Move::Stop: stop_chase(npc); break;
    case Move::ToTarget: {
        ChaseStop stop;
        stop.arrival_edge_cm = task->cm;
        stop.radii_cm = npc_body_radius(npc) + aoc::world::kPlayerCapsuleRadiusCm;
        stop.speed_multiplier = task->speed;
        chase(npc, who, stop);
        break;
    }
    case Move::Backpedal:
    case Move::Orbit: {
        // A step of the circle or the backing off at a time, set going again twice a second (INFERRED: STT_Orbit
        // steers every tick; AoCSTT_Backpedal is native and unread). Facing them all the while.
        if (run.walk_at_s >= 0 && view.now_s - run.walk_at_s < 0.5) break;
        run.walk_at_s = view.now_s;
        const double flat = std::max(1.0, std::hypot(dx, dy));
        const double away_x = -dx / flat, away_y = -dy / flat;   // from them to it
        double goal_x = npc.x, goal_y = npc.y;
        const double step = run_speed(npc) * task->speed * 0.5;
        if (orders.move == Move::Backpedal) {
            goal_x += away_x * step;
            goal_y += away_y * step;
        } else {
            // Along the circle of `cm` round them, turned in by `adjust_deg` outside the tolerance.
            const double side = orders.clockwise ? -1.0 : 1.0;
            double angle = std::atan2(away_y, away_x) + side * step / std::max(task->cm, 1.0);
            double radius = flat;
            if (flat > task->cm + task->tolerance_cm) radius = std::max(task->cm, flat - step);
            else if (flat < task->cm - task->tolerance_cm) radius = std::min(task->cm, flat + step);
            goal_x = who.x_cm + std::cos(angle) * radius;
            goal_y = who.y_cm + std::sin(angle) * radius;
        }
        const double yaw = std::atan2(who.y_cm - goal_y, who.x_cm - goal_x) * 180.0 / 3.14159265358979323846;
        walk_to_place(npc, goal_x, goal_y, npc.z, run_speed(npc) * task->speed, 0, &NpcWalker::back,
                      orders.move == Move::Orbit ? "circles" : "backs off", yaw);
        break;
    }
    }
    return true;
}


/// Every creature regains health at its own HealthRegeneration, once a
/// second, in and out of combat and while it leashes (`heal.regeneration`;
/// world/npc_regen.h; docs/creature-ai.md, "Health"), and every watcher is
/// told. A corpse, a training dummy and a creature at full health regain
/// nothing.
void GameServer::tick_npc_regeneration() {
    if (!creature_ai().heal.regeneration) return;
    const auto now = std::chrono::steady_clock::now();
    if (!npc_regen_last_.time_since_epoch().count()) {
        npc_regen_last_ = now;
        return;
    }
    const double elapsed = std::chrono::duration<double>(now - npc_regen_last_).count();
    if (elapsed < aoc::world::NpcRegeneration::kPeriodSeconds) return;
    npc_regen_last_ = now;
    ensure_stat_design();
    if (!stat_design_) return;
    // Only the creatures a blow has hurt (`NpcCombatWorld::hurt`): the rest of the world is whole. Until
    // 2026-10-17 this walked all ~41,000 every second, 4-5 ms each time under `client_mu_`.
    std::vector<std::pair<uint64_t, int32_t>> due;
    std::vector<uint64_t> whole_again;
    for (const auto actor : npc_combat().hurt()) {
        const auto* npc = npc_combat().find(actor);
        if (!npc || npc->health >= npc->max_health) whole_again.push_back(actor);
        if (!npc || !aoc::world::regenerates(*npc)) {
            if (npc_regen_.carry(actor) > 0) npc_regen_.forget(actor);
            continue;
        }
        const int32_t whole = npc_regen_.accrue(actor, npc_health_regen(*npc), elapsed);
        if (whole > 0) due.emplace_back(actor, whole);
    }
    for (const auto actor : whole_again) npc_combat_.whole(actor);
    for (const auto& [actor, whole] : due) {
        if (!(npc_combat().restore(actor, static_cast<float>(whole)) > 0)) continue;
        const auto* npc = npc_combat().find(actor);
        if (!npc) continue;
        if (npc->health >= npc->max_health) npc_regen_.forget(actor);
        for (auto& [client_key, cs] : clients_)
            if (watching(cs, *npc)) replicate_npc_health(cs, cs.addr, client_key, actor);
    }
}



/// A creature's HealthRegeneration a second (`NpcStatCatalog::
/// health_regen_per_second`), by class, level and rank, worked out once.
float GameServer::npc_health_regen(const aoc::world::NpcCombatant& npc) {
    const auto& definition = npc.monster_definition;
    auto key = std::make_tuple(definition ? definition->class_path : npc.archetype, npc.level, npc.elite_rank);
    if (const auto it = npc_regen_rates_.find(key); it != npc_regen_rates_.end()) return it->second;
    const float rate = stat_design_
        ? npc_stats().health_regen_per_second(*stat_design_, npc.archetype, static_cast<uint32_t>(std::max(1, npc.level)),
                                              npc.elite_rank, definition ? &definition->weights : nullptr,
                                              aoc::world::stat_scaling_for(definition))
        : 0.0f;
    return npc_regen_rates_.emplace(std::move(key), rate).first->second;
}


/// Linked pulls (`social.enabled`; docs/creature-ai.md, "Social"): a
/// player new to a fighting creature's hate map -- noticed or a hit -- is
/// spread to every idle creature within its AggroProximityLinkRadius (600
/// cm on NPCPawn) that is friendly to it, at once and then at most every
/// AggroProximityLinkInterval (3 s). Retail queues the entry on AddHate
/// with SpreadHate (protocol-ref), gathers the friendly
/// creatures in that radius that are not in combat (protocol-ref) and adds
/// it to each that does not hate the target yet, with SpreadHate false
/// (protocol-ref), so a pull never chains (SEEN). Friendly is
/// the design data's own relationship between the two classes
/// (`IsFriendly`, protocol-ref: world/relationships.h; NPC_PlayerEnemy is
/// Friendly to itself), or with no relationship data a shared alignment
/// (INFERRED). And with `sight.social` (round 2) only a friend that sees
/// the creature whose fight it would join -- not the player -- joins
/// (protocol-ref, cached); one that does not is said.
void GameServer::tick_npc_social(std::chrono::steady_clock::time_point now) {
    const bool enabled = creature_ai().social.enabled;
    const aoc::world::SocialSourceOf source_of = [&](uint64_t actor) -> std::optional<aoc::world::SocialSource> {
        const auto* npc = npc_combat().find(actor);
        if (!npc || !npc->monster_definition) return std::nullopt;
        const auto& temper = npc->monster_definition->intelligence;
        aoc::world::SocialSource source;
        source.x_cm = npc->x;
        source.y_cm = npc->y;
        source.z_cm = npc->z;
        source.link_radius_cm = temper.read ? temper.link_radius_cm : 0.0;
        source.link_interval_s = std::max(0.0, temper.link_interval_s);
        source.may_spread = enabled && npc->alive() && !npc->dummy && !npc_leash_.leashing(actor);
        return source;
    };
    const aoc::world::SocialPeersNear peers_near = [&](uint64_t from, double radius_cm) {
        std::vector<aoc::world::SocialPeer> peers;
        const auto* a = npc_combat().find(from);
        if (!a) return peers;
        // The square around it, by its corner.
        for (const auto& [actor, b] : npc_combat().nearby(a->x, a->y, radius_cm * 1.4142135623730951, 0.0)) {
            if (actor == from || !b.alive() || b.dummy) continue;
            if (std::abs(b.x - a->x) > radius_cm || std::abs(b.y - a->y) > radius_cm) continue;
            aoc::world::SocialPeer peer;
            peer.actor = actor;
            peer.x_cm = b.x;
            peer.y_cm = b.y;
            peer.z_cm = b.z;
            // Or a creature (docs/creature-ai.md, "Guards"): whom it may
            // join against is `allowed`'s, below.
            peer.can_fight = npc_could_fight(b) || (guards_on() && npc_armed(b));
            peer.leashing = npc_leash_.leashing(actor);
            peers.push_back(peer);
        }
        return peers;
    };
    const aoc::world::SocialAllowed allowed = [&](uint64_t from, uint64_t to, const std::string& key) {
        const auto* a = npc_combat().find(from);
        const auto* b = npc_combat().find(to);
        if (!a || !b || !a->monster_definition || !b->monster_definition) return false;
        // A quest creature one character owns is joined by that character's own creatures alone, and joins no one else's fight.
        if (!quest_spawn_actors_.same_owner(from, to)) return false;
        // A creature on the map -- a guard's goblin, a goblin's guard --
        // is joined against by a friend that may harm it; a player by
        // one that could fight a player at all.
        if (const auto other = aoc::world::npc_of(key)) {
            const auto* victim = npc_combat().find(*other);
            if (!victim || *other == to || !npc_may_harm_npc(*b, *victim)) return false;
            // A quest creature one character owns is joined for or against by that character's own creatures alone.
            if (!quest_spawn_actors_.same_owner(to, *other)) return false;
        } else {
            if (!npc_could_fight(*b, key)) return false;
            // A player key: the connection (a pet's key reaches its owner's) may meet an owned creature only if it is theirs.
            const auto* client = clients_.find(aoc::world::hate_connection(key));
            if (client && !quest_spawn_actors_.visible_to(client->char_id, to)) return false;
        }
        // A GM spawn on the queue path only ever fights the connection that opened it (one in the population, anyone).
        if (!population_actors_.count(to) && gm_spawn(*b)) {
            const auto* client = clients_.find(key);
            if (!client || !opened_here(*client, *b)) return false;
        }
        return npc_friends(*a, *b);
    };
    const auto& sight_rules = creature_ai().sight;
    const aoc::world::SocialSees sees = [&](uint64_t from, uint64_t to) {
        const auto* a = npc_combat().find(from);
        const auto* b = npc_combat().find(to);
        if (!a || !b) return false;
        if (npc_sees_npc(*b, *a, now)) return true;
        spdlog::info("[Combat] {} does not join {}'s fight: it cannot see it ({:.0f} cm)", b->id, a->id,
                     std::sqrt((a->x - b->x) * (a->x - b->x) + (a->y - b->y) * (a->y - b->y) +
                               (a->z - b->z) * (a->z - b->z)));
        return false;
    };
    for (const auto& link : aoc::world::spread_links(npc_aggro_, source_of, peers_near, allowed, now,
                                                     sight_rules.asks(sight_rules.social) ? &sees : nullptr)) {
        const auto* a = npc_combat().find(link.from);
        const auto* b = npc_combat().find(link.to);
        spdlog::info("[Combat] {} joins {}'s fight against {} (link, {:.0f} cm)", b ? b->id : std::to_string(link.to),
                     a ? a->id : std::to_string(link.from), link.key, link.distance_cm);
        if (b && a)
            say_unseen_hate(*b, link.key, clients_.find(aoc::world::hate_connection(link.key)),
                            fmt::format("a link from {}", a->id), [&](const aoc::world::Contender& who) {
                                return npc_sees_player(*b, who, false, true, now);
                            });
    }
}


/// Whether a creature could fight a player at all: what the tick asks
/// before it lets one swing (a read temper, a relationship that lets it
/// harm one, its alignment or relationship, something to
/// swing and somewhere to show it), and not a GM's passive spawn. With
/// `key`, that player as they stand now: a guard could fight a Corrupted
/// one (`flagged_relationship`).
bool GameServer::npc_could_fight(const aoc::world::NpcCombatant& npc, const std::string& key) {
    const auto& definition = npc.monster_definition;
    if (!definition || !definition->intelligence.read || !npc.ability_guid) return false;
    if (npc.behaviour == aoc::world::MobBehaviour::Passive) return false;
    const auto flagged_one = key.empty() ? std::nullopt : flagged_relationship(npc, *definition, key);
    const auto relationship = flagged_one ? *flagged_one : player_relationship_of(npc, *definition);
    if (!aoc::world::may_swing_at_player(fight_back_gate(*definition, relationship))) return false;
    return npc_rotation(*definition) != nullptr || npc_plan(npc) != nullptr;
}


/// Whether `b` is friendly to `a`, by class and the alignments each one's spawn adds (`spawn_side`), worked out once a
/// pair.
bool GameServer::npc_friends(const aoc::world::NpcCombatant& a, const aoc::world::NpcCombatant& b) {
    const auto& da = *a.monster_definition;
    const auto& db = *b.monster_definition;
    const bool plain_pair = a.spawn_alignments.empty() && b.spawn_alignments.empty();
    if (plain_pair) {
        if (const auto* cached = npc_class_friends_.find(da, db)) return *cached;
    }
    auto key = std::make_pair(aoc::world::spawn_side_key(da, a.spawn_alignments),
                              aoc::world::spawn_side_key(db, b.spawn_alignments));
    if (const auto it = npc_friends_.find(key); it != npc_friends_.end()) {
        if (plain_pair) npc_class_friends_.put(da, db, it->second);
        return it->second;
    }
    bool friendly = false;
    const auto& relationships = relationship_catalog();
    if (!relationships.empty()) {
        const auto answer = relationships.resolve(aoc::world::spawn_side(da, a.spawn_alignments),
                                                  aoc::world::spawn_side(db, b.spawn_alignments));
        friendly = answer.defined() &&
                   aoc::world::combat_relationship(answer.permits(false)) == aoc::world::CombatRelationship::Friendly;
    } else {
        // The records' own alignments, the spawn's then the class's -- not `Instigator`, which every creature holds.
        auto held_a = a.spawn_alignments;
        held_a.insert(held_a.end(), da.alignments.begin(), da.alignments.end());
        auto held_b = b.spawn_alignments;
        held_b.insert(held_b.end(), db.alignments.begin(), db.alignments.end());
        friendly = aoc::world::shares_alignment(held_a, held_b);
    }
    if (plain_pair) npc_class_friends_.put(da, db, friendly);
    return npc_friends_.emplace(std::move(key), friendly).first->second;
}


/// A creature gives up on one player (world/npc_evade.h;
/// docs/creature-ai.md, "Evade"): retail's NavAbuse partial-path timer
/// ran out -- it has had no way to them for `unreachable_seconds` -- or
/// this server's own no-contact limit did. That player comes off its hate
/// map (`NpcAggro::drop_target`) and is not noticed again for
/// `ignore_after_seconds` (`ignore_noticing`); a blow from them puts them
/// back on it at once, as retail re-aggroes on a hit. The fight goes on
/// with whoever else is on the map, unhealed. With nobody left the
/// leash's own no-target trigger commits after its delay, and the
/// creature walks back to where the fight began and is whole again on
/// arrival (`arrive_at_leash_point`) -- the leash trigger retail's
/// NavAbuseCheck is, taken only once nobody else is left to fight.
void GameServer::evade(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who, aoc::world::EvadeCause cause,
           std::chrono::steady_clock::time_point now) {
    const auto& rule = creature_ai().evade;
    if (cause == aoc::world::EvadeCause::Unreachable)
        spdlog::info("[Fight] {} evades {}: unreachable for {:.1f} s ({}); ignored {:.0f} s", npc.id, who.key,
                     npc_evade_.unreachable_seconds(npc.actor_guid), last_chase_reason(npc, who),
                     rule.ignore_after_seconds);
    else
        spdlog::info("[Fight] {} evades {}: never in its reach for {:.1f} s (no blow landed); ignored {:.0f} s",
                     npc.id, who.key, npc_evade_.no_contact_seconds(npc.actor_guid), rule.ignore_after_seconds);
    npc_aggro_.drop_target(npc.actor_guid, who.key);
    npc_aggro_.ignore_noticing(npc.actor_guid, who.key,
                               now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                         std::chrono::duration<double>(rule.ignore_after_seconds)));
    npc_evade_.forget(npc.actor_guid);
    npc_chase_cursors_.erase(npc.actor_guid);
    stop_chase(npc);
}


/// Phase Out drops aggro: a house rule (Keith, 2026-10-14, "phase out needs
/// to make any mob aggroed reset to next aggro") beyond retail's own data --
/// the design carries no threat-wipe or feign-death ability
/// (world/threat_rules.h, `NpcAggro::reduce_threat`'s own comment) and a
/// Phase Out'd player stays on a creature's hate map in retail
/// (fix-patterns.md P440). Called from `show_character_effect` the moment
/// `Summoner_PhaseOut` lands on the caster, because that is every path that
/// puts an effect on a character, an ability's own hit included.
///
/// The rule itself is `NpcAggro::drop_aggro`; this only finds every creature
/// holding `caster_key` (`NpcAggro::holding`) and logs what each one did.
/// How many dropped it. `caster_key` may be a pet's hate key
/// (`phase_out_returns_pet`).
size_t GameServer::phase_out_drops_aggro(const std::string& caster_key, std::chrono::steady_clock::time_point until) {
    if (caster_key.empty()) return 0;
    const auto now = std::chrono::steady_clock::now();
    const bool threat_only = creature_ai().targeting.soft_claim;
    size_t dropped = 0;
    for (const auto actor : npc_aggro_.holding(caster_key)) {
        const auto next = npc_aggro_.drop_aggro(actor, caster_key, now, until, threat_only);
        const auto* npc = npc_combat().find(actor);
        spdlog::info("[Threat] {} drops {} (Phase Out) -> {}", npc ? npc->id : std::to_string(actor), caster_key,
                     next.empty() ? "resets" : next);
        ++dropped;
    }
    return dropped;
}


/// The creature's use, announced where a player's own is: one item of
/// `ReplicatedActiveAbilities`, on the creature's ability component.
///
/// Retail's shape for a monster's use (the rogue and tank captures, 69 creatures, 480 items;
/// `design generator --all`): every use a new item, id = its ServerInstanceId + 1, the previous item
/// deleted in the same delta, the instance id rising over the creature's life and AnimationCounter 2i at the
/// start, 2i+1 at the end. The client finds the item by its instance id and skips the montage when the counter
/// is the one it holds (ApplyReplicatedAbilityAnimationState protocol-ref, the gate at protocol-ref).
///
/// Everyone watching gets it, because everyone sees the animation. The
/// item carries the point the blow will land on as its one
/// `TargetTransform` and no `Targets` at all, which is what retail sends
/// for a creature's attack and the other way round from a player's
/// targeted cast.
///
/// Whether the one it is aimed at was sent it with its montage named.
/// `over_seconds` is how long the swing holds the creature, for the log.
/// The canonical combat actor ID a hate-map key names (NPC, pet, mount, or player pawn block base); 0 when none.
uint64_t GameServer::hate_actor(const std::string& key) {
    if (key.empty()) return 0;
    if (const auto npc = aoc::world::npc_of(key)) return *npc;
    if (const auto owner = aoc::world::pet_hate_owner(key))
        if (const auto* client = clients_.find(*owner); client && client->active_pet)
            return client->active_pet->actor.ObjectId;
    if (const auto owner = aoc::world::mount_hate_owner(key))
        if (const auto* client = clients_.find(*owner); client && client->active_mount)
            return client->active_mount->actor.ObjectId;
    return clients_.find(key) ? character_actor(key) : 0;
}


bool GameServer::announce_npc_attack(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                         const aoc::world::Contender& at, double over_seconds, bool closes_gap) {
    namespace emit = aoc::protocol::emit;
    const uint32_t key = ++npc.ability_array_key;
    const uint32_t use = npc.ability_uses++;
    const uint32_t replaced = npc.ability_item;
    npc.ability_item = use + 1;
    emit::ActiveAbility ability;
    ability.ability_id = swing.ability_id;
    ability.server_instance_id = use;
    ability.instigator = {npc.actor_guid, npc.server_id, npc.randomizer};
    ability.has_placement = true;
    ability.place_x = at.x_cm;
    ability.place_y = at.y_cm;
    ability.place_z = at.z_cm;
    ability.cast_duration = static_cast<float>(swing.cast_duration);
    const auto victim_actor = aoc::world::npc_of(at.key);
    const uint64_t target_actor = hate_actor(at.key);
    const auto* shot_path = [&]() -> const aoc::abilities::ProjectilePath* {
        if (!npc_shot_speeds_.count(swing.ability_id)) return nullptr;
        for (const auto& landing : swing.landings) {
            const auto projectile = ability_hits().projectile_of(swing.ability_id, landing.hit_key);
            if (const auto* path = projectile ? projectile_paths().record(projectile) : nullptr)
                return path;
        }
        return nullptr;
    }();
    const bool non_homing_shot =
        shot_path && aoc::abilities::flies_on_its_own(*shot_path, creature_ai().attacks.arcing_at_spot);
    const bool homing_shot =
        shot_path ? shot_path->homing() && !non_homing_shot : (npc_shot_speeds_.count(swing.ability_id) > 0);
    // UAbilityInst::Targets is TArray<UPrimitiveComponent*> (SDK classes:681).
    // - NPC victim: guard on goblin (Lance Feb 7 pkts 284, 349, 1085).
    // - Shots: only homing projectiles aim at Targets[0]; non-homing projectiles (Straight, StraightToTarget,
    //   Arcing) keep TargetTransform as the launch aim point with empty Targets so the client does not lock on (#1389).
    // - VelocityToLocation lunges (docs/creature-lunges.md:50-63): client protocol-ref reads Targets[0]->GetOwner();
    //   an empty Targets leaves the creature lunging in place and snapping when the montage ends (#1284).
    // - Gap-closing charges and casted beams (e.g. CrystalGolem_Disintegrate, #1288): need target capsule & ActiveTargets.
    // Resolved per-watcher in `send_npc_ability` so every viewer receives a primitive and actor reference it knows.
    const bool want_target_primitive = victim_actor.has_value()
        || homing_shot
        || !swing.lunges.empty()
        || swing.charges || closes_gap
        || (!non_homing_shot && swing.cast_duration > 0.0);
    ability.animation_counter = static_cast<int32_t>(2 * use);
    const bool seen = send_npc_ability(npc, key, replaced, ability, &swing.montage,
                                       fmt::format("{} swinging {}", npc.id, swing.ability),
                                       (victim_actor || at.key.empty()) ? std::string(kAnyWatcher)
                                                                        : aoc::world::hate_connection(at.key),
                                       target_actor, want_target_primitive, at.key);
    if (swing.landings.empty())
        spdlog::info("[Combat] {} plays {} at {}: lands nothing, free in {:.4f}s (counter {})", npc.id,
                     swing.ability, at.key, over_seconds, ability.animation_counter);
    else
        spdlog::info("[Combat] {} swings {} at {}: lands in {:.4f}s, free in {:.4f}s (counter {})",
                     npc.id, swing.ability, at.key, swing.landings.front().at, over_seconds,
                     ability.animation_counter);
    note_event(npc.actor_guid, "cast", {}, swing.ability);
    return seen;
}


/// A held swing's jump out of its montage's loop (`NpcSwing::releases_at`,
/// `attacks.release_held`; #1031): the use's item again -- its instance,
/// instigator, Targets and TargetTransform -- naming its montage from
/// `releases_at` with `bMayJumpToPosition` and the counter one past the start's.
/// That is the shape of the server's own jump of a held use (`aoc::net::branch_jump_item`:
/// Tank_Charge's item again at its LoopEnd 1.7319, pcaps/captures.zip,
/// aoc_tank_ability_rotation_20260203_165606 f3727); no protocol observations holds a
/// creature's held use. Without it the client loops Raptor_ChargeBite's `Loop`
/// until the use ends and never plays the Release its bite falls in. The
/// item is written whole (`ActiveAbilityCodec::write_item`), so its Targets are
/// the swing's, per watcher (`NpcFight::struck`, kept by
/// `NpcSwingMotionPolicy::wants_target_primitive_on_jump`): the jump went out
/// with none until #1876, which took the target from the client's copy of the
/// use just where the Release began; retail's jump keeps it (Tank_Charge's item
/// 76: Targets 1 at its start and at its jump,
/// docs/re/client-end-ability/retail-ability-component-blocks-tank-165606.txt).
/// Whether it was sent, which is what the use's end counts on.
bool GameServer::release_npc_attack(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                        const aoc::world::NpcFight& fight) {
    return jump_npc_attack(npc, swing, fight, swing.releases_at, 0);
}


bool GameServer::jump_npc_attack(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                     const aoc::world::NpcFight& fight, double montage_position, int prior_jumps) {
    namespace emit = aoc::protocol::emit;
    if (!npc.ability_guid || !npc.ability_item) return false;
    const uint32_t key = ++npc.ability_array_key;
    const uint32_t use = npc.ability_item - 1;
    emit::ActiveAbility ability;
    ability.ability_id = swing.ability_id;
    ability.server_instance_id = use;
    ability.instigator = {npc.actor_guid, npc.server_id, npc.randomizer};
    ability.has_placement = true;
    ability.place_x = fight.release_x;
    ability.place_y = fight.release_y;
    ability.place_z = fight.release_z;
    ability.montage_position = static_cast<float>(montage_position);
    ability.may_jump = true;
    ability.branch_predicted = false;   // a server-only jump (protocol/emit/active_ability_codec.h)
    ability.animation_counter = static_cast<int32_t>(2 * use + 1 + prior_jumps);
    const uint64_t target_actor = fight.struck.empty() ? 0 : hate_actor(fight.struck);
    const bool want_target_primitive =
        aoc::abilities::NpcSwingMotionPolicy::wants_target_primitive_on_jump(target_actor, swing);
    send_npc_ability(npc, key, 0, ability, &swing.montage, fmt::format("{} jumping {}", npc.id, swing.ability),
                     {}, target_actor, want_target_primitive, fight.struck);
    spdlog::info("[Combat] {} jumps {} to {:.4f}s (counter {})", npc.id, swing.ability, montage_position,
                 ability.animation_counter);
    return true;
}


/// A shot thrown at a spot (`attacks.arcing_at_spot`, #1788), as it leaves the hand: its line is
/// taken again from where the creature and its target stand now, and the use's item goes out again
/// with that spot as its `TargetTransform` -- the montage named, the counter the start's, so the
/// client does not play it twice (ApplyReplicatedAbilityAnimationState's counter gate, protocol-ref).
/// INFERRED: whether the client's projectile, spawned at its own launch notify, flies to the new
/// transform or to the start's is the in-game probe (docs/creature-ai.md, "A bomb thrown at a spot").
void GameServer::aim_npc_shot(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                  aoc::world::NpcFight& fight, const aoc::world::Contender& at) {
    namespace emit = aoc::protocol::emit;
    fight.shot_origin_x = npc.x;
    fight.shot_origin_y = npc.y;
    fight.shot_origin_z = npc.z;
    fight.shot_aim_x = at.x_cm;
    fight.shot_aim_y = at.y_cm;
    fight.shot_aim_z = at.z_cm;
    if (!npc.ability_guid || !npc.ability_item) return;
    const uint32_t use = npc.ability_item - 1;
    emit::ActiveAbility ability;
    ability.ability_id = swing.ability_id;
    ability.server_instance_id = use;
    ability.instigator = {npc.actor_guid, npc.server_id, npc.randomizer};
    ability.has_placement = true;
    ability.place_x = at.x_cm;
    ability.place_y = at.y_cm;
    ability.place_z = at.z_cm;
    ability.cast_duration = static_cast<float>(swing.cast_duration);
    ability.animation_counter = static_cast<int32_t>(2 * use);
    send_npc_ability(npc, ++npc.ability_array_key, 0, ability, &swing.montage,
                     fmt::format("{} aiming {}", npc.id, swing.ability));
    spdlog::info("[Combat] {} throws {} at the spot {} stands on ({:.0f}, {:.0f}, {:.0f})", npc.id, swing.ability,
                 at.key, at.x_cm, at.y_cm, at.z_cm);
}


/// A swing whose montage's travel is root motion (`NpcSwing::root_motion()`) starts the feed that puts its movement updates'
/// RepRootMotion on the wire (`NpcRootMotionFeed::begin`; docs/creature-lunges.md, "Root motion on the wire"), when
/// `attacks.root_motion_wire` is on and the montage can be exported. Called right after `announce_npc_attack` returned true:
/// `npc.ability_item - 1` is the use it just gave the swing, `now` the clock `begin_npc_swing` timed the swing on, and
/// `over_seconds` the time the announce was handed; the feed ends with `end_npc_attack` or by itself `over_seconds` after `now`,
/// and never at `NpcAggro::drop_swing` or `forget`.
void GameServer::begin_npc_root_motion(const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                                       std::chrono::steady_clock::time_point now, double over_seconds) {
    if (!creature_ai().attacks.root_motion_wire || !swing.root_motion() || !swing.montage.exportable()) return;
    npc_root_motion_.begin(npc.actor_guid, npc.ability_item - 1, swing.montage, now, over_seconds);
}


/// The same item again with a null `Montage` and the counter one higher,
/// which is how retail ends a creature's use -- both normal completion and
/// interruption (Silence/CC): not a deletion. `OnPreReplicatedAbilityRemove`
/// (`protocol-ref`) calls a stripped no-op (`protocol-ref`), so deleting the
/// FastArray item leaves `UAbilityInst` alive on the client, whereas updating
/// the same item with `Montage = nullptr` and an incremented `AnimationCounter`
/// hits `ApplyReplicatedAbilityAnimationState` (`protocol-ref`) ->
/// `GetAbilityInstByMontageGroup` -> `EndAbility_Internal` (`protocol-ref`),
/// immediately clearing the cast bar and calling `StopAnimMontage` (17/17
/// interrupted NPC casts in `docs/creature-ai.md`). Packet 409 of the guard
/// capture against packet 286's start. One higher than the release jump's when
/// one went out (`released`, `release_npc_attack`), plus any conditional tail
/// branch jump (`extra_jumps`, `jump_npc_attack`).
void GameServer::end_npc_attack(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing, bool released,
                    int extra_jumps, bool interrupted) {
    namespace emit = aoc::protocol::emit;
    npc_root_motion_.end(npc.actor_guid);
    if (!npc.ability_guid || !npc.ability_item) return;
    const uint32_t key = ++npc.ability_array_key;
    const uint32_t use = npc.ability_item - 1;
    emit::ActiveAbility ability;
    ability.ability_id = swing.ability_id;
    ability.server_instance_id = use;
    ability.instigator = {npc.actor_guid, npc.server_id, npc.randomizer};
    ability.animation_counter = static_cast<int32_t>(2 * use + 1);
    if (released) ++ability.animation_counter;
    ability.animation_counter += extra_jumps;
    // No montage on the update that ends a use, which is retail's own
    // rule for both normal and interrupted ends and the one thing that
    // tells the two updates apart besides the counter. Keeping
    // `npc.ability_item` intact lets the next swing atomically replace it.
    send_npc_ability(npc, key, 0, ability, nullptr,
                     fmt::format("{} {} {}", npc.id, interrupted ? "interrupting" : "finishing", swing.ability));
}


/// One active-ability delta on a creature's own component, to everyone
/// watching it; `animates` is the montage it names, or null for none.
/// Whether `seen_by` -- a connection key, or nobody when empty -- was
/// sent it, and with the montage named when there was one to name.
///
/// `replaced`, when not 0, is the item this one takes the place of, deleted in the same delta.
///
/// The array key counts up per creature rather than per connection,
/// which is what the effect deltas on a mob already do: a client that
/// starts watching mid-fight is handed a delta whose base it never saw
/// and is entitled to drop it. The next swing begins a fresh pair of
/// updates, so nothing stays wrong for longer than one animation.
/// `ahead`, when it holds blocks, goes first in the same bunch.
bool GameServer::send_npc_ability(aoc::world::NpcCombatant& npc, uint32_t key, uint32_t replaced,
                      const aoc::protocol::emit::ActiveAbility& ability,
                      const aoc::abilities::CastSectionCatalog::Montage* animates,
                      const std::string& what, const std::string& seen_by,
                      uint64_t target_actor, bool want_target_primitive,
                      const std::string& target_key) {
    namespace emit = aoc::protocol::emit;
    bool seen = false;
    const emit::AbilityComponentCodec::DesignRecord ability_record{
        ability.ability_id, emit::AbilityComponentCodec::kAbilityTypeId};
    const bool needs_record_load = animates && !ability.may_jump && npc.ability_guid
        && std::find(npc.open_ability_records.begin(), npc.open_ability_records.end(), ability_record)
               == npc.open_ability_records.end();
    if (needs_record_load) npc.open_ability_records.push_back(ability_record);
    const std::string target_conn = target_key.empty() ? std::string{} : aoc::world::hate_connection(target_key);
    // Built per watcher because the montage export, the target's CollisionCylinder primitive, and ActiveTargets
    // actor references are all per-connection (`cast_target_capsules_`, `hit_target_primitive`, `combat_actor_reference`).
    for (auto& [client_key, client] : clients_) {
        const auto channel = watching(client, npc);
        if (!channel) continue;
        auto one = ability;
        if (want_target_primitive && target_actor) {
            if (target_actor == character_actor(client_key)) {
                if (const auto capsule = cast_target_capsules_.own_capsule(client_key, pawn_reference(client_key)))
                    one.targets = {*capsule};
                else if (!target_key.empty())
                    one.targets = {hate_reference(target_key)};
            } else if (const auto primitive = hit_target_primitive(client_key, target_actor)) {
                one.targets = {{primitive->ObjectId, primitive->ServerId, primitive->Randomizer}};
            }
        }
        if (animates) one.montage = montage_reference(client, client.addr, client_key, *animates);
        try {
            const auto use = emit::ActiveAbilityCodec::monster_ability(
                {npc.ability_guid, npc.server_id, npc.randomizer}, key, replaced, npc.ability_item, one);
            emit::BunchWriter block;
            if (needs_record_load) {
                const auto load = emit::AbilityComponentCodec::design_records_to_load_block_at(
                    {npc.ability_guid, npc.server_id, npc.randomizer}, npc.open_ability_records);
                block.write_bit_range(load.data(), 0, load.bit_pos());
            }
            if (animates && !one.may_jump && npc.combat_guid && target_actor) {
                std::optional<emit::FIntrepidNetworkGUID> ref = combat_actor_reference(client_key, target_actor);
                if (!ref && client_key == target_conn && !target_key.empty()) {
                    const auto fallback = hate_reference(target_key);
                    if (!fallback.empty()) ref = emit::FIntrepidNetworkGUID{fallback.object_id, fallback.server_id, fallback.randomizer};
                }
                if (ref && ref->is_valid()) {
                    const auto names_target = emit::MountLinkCodec::active_targets(
                        {npc.combat_guid, npc.server_id, npc.randomizer},
                        {ref->ObjectId, ref->ServerId, ref->Randomizer}, {});
                    block.write_bit_range(names_target.data(), 0, names_target.bit_pos());
                }
            }
            block.write_bit_range(use.data(), 0, use.bit_pos());
            if (!send_reliable_blocks(client, client.addr, client_key, channel, block))
                spdlog::warn("[Combat] {} could not be sent to {}", what, client_key);
            else if (client_key == seen_by || seen_by == kAnyWatcher)
                seen = seen || !animates || !one.montage.empty();
        } catch (const std::exception& ex) {
            // This watcher's update only: whatever it could not name --
            // a montage export not through on this connection yet -- is
            // this connection's, and the next watcher's may build.
            spdlog::warn("[Combat] {} was not built for {}: {}", what, client_key, ex.what());
            continue;
        }
    }
    return seen;
}


/// The channel `cs` sees this creature on, or 0 when it does not watch
/// it: connected, the creature open on the connection (`npc_observed`),
/// and a channel to address it on. What a creature's use is sent to
/// (`send_npc_ability`), what its other blocks are sent to
/// (`for_each_watcher`, game_server_combat.inl), and what a swing asks
/// of the one it is aimed at before it starts -- one question, so none
/// of them can disagree about who is watching. Only a GM spawn on the
/// queue path (a bot's body, or any spawn on a server with no world
/// population: `spawn_for_gm`) is answered by `opened_here`; a GM's
/// creature-class spawn, `!spawn` template and dummy stand in the
/// population and are everyone's, as any population creature is. A queued one is open only on the connection that
/// spawned it, and `npc.channel` is that connection's, so anyone else
/// would be sent its uses, moves and other blocks on a channel of
/// theirs that holds something else, or nothing. A roster NPC that is
/// neither in the population nor a GM spawn is not asked -- it stays
/// everyone's, the same as a population creature, and the same as its
/// other blocks already treated it before this and `watching` were made
/// to share the one rule (review of !23,
/// and again in the shared-block audit: this function used to refuse
/// `opened_here` for anything outside the population regardless of
/// whether it was a GM spawn, so a roster creature in neither group was
/// watched by nobody here while it kept being sent its other blocks).
uint32_t GameServer::watching(const ClientState& cs, const aoc::world::NpcCombatant& npc) {
    if (cs.phase < ClientState::CONNECTED || !npc_observed(cs, npc.actor_guid)) return 0;
    const bool gm_spawned = !population_actors_.count(npc.actor_guid) && gm_spawn(npc);
    if (gm_spawned && !opened_here(cs, npc)) return 0;
    return channel_for(cs, npc.actor_guid, npc.channel);
}


/// The blow itself: the player's health, and the confirmation that draws
/// the number over them. Called once for every landing of a swing that
/// falls -- once, for the single-hit swings this server has always had,
/// and again for each of a multi-hit montage's, `CyclopsShaman_StompFrenzy`'s
/// six among them (h03); `landing` is the one that just fell and
/// `landing_index` which of the swing's it is, for the log.
///
/// The arithmetic is retail's DamageMod for a creature striking a player
/// (`npc_damage`, abilities/npc_damage.h; docs/creatures-fight-back.md,
/// "The damage formula"): the magnitude's coefficient, the creature's
/// power in the hit's own school times PowerMult and its other
/// multipliers -- from the same stat sheet its health comes from --
/// `NPCLvPenaltyDmg`, the twin of the penalty a player's hit on a mob
/// already carries (it tests the *instigator* for being an NPC, so it
/// multiplies what a creature deals and is one for every player attack;
/// docs/abilities.md, "The level pair"), and what the player's mitigation
/// lets through. Before it lands it is rolled: a miss, a crit, the
/// player's own passive block.
///
/// A miss is the confirmation flagged Miss and nothing more: no stat mod,
/// no damage, no OwnerIsHit, no harvest interrupted -- every one of
/// retail's 86 creature misses carries no stat mod. What lands is dealt
/// as computed, fractions and all (`damage.fractional`).
///
/// A player holding Guard blocks it (abilities/guard_block.h): what
/// lands is the blow times their own block mitigation, and they pay
/// Stamina for what it would have been. The cost is taken, not spent --
/// a player too short of Stamina to pay it whole is left at zero, not let
/// off (`Character::take`) -- and goes out with the rest of the pools in
/// the `replicate_character_state` below, one Stamina delta right behind
/// the confirmation, as retail's frame 502 carries one in the same packet.
/// The ground a creature's landing leaves behind: every zone its hit -- and,
/// on the swing's first landing, the hits of the projectiles it throws --
/// spawns, itself or through the hits it fires in turn, stood at `at`.
/// `GoblinShaman_OozingBomb`'s bomb lands `GoblinShaman_OozingBombProjectile_Hit`,
/// whose recursive `..._ImpactGroundTrace_Hit` spawns
/// `GoblinShaman_OozingBomb_LingeringEffect` (6 s, origin HitLocation;
/// design/lingering-zones.json). The client draws only what the server opens:
/// it runs the projectile's hit on the shaman's proxy (AOC.log,
/// `HandleHit_Internal` GoblinShaman_OozingBombProjectile_Hit) and no ooze
/// followed (Keith, 2026-10-10 23:32). Its ticks are the creature's
/// (`ZoneStand::creature`, `land_creature_zone_tick`).
void GameServer::leave_creature_zones(const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                          const aoc::abilities::NpcSwingLanding& landing, size_t landing_index,
                          const std::array<double, 3>& at, const std::string& target,
                          double anchor_standing_height_cm) {
    // A hit whose requirement refuses the struck `target` spawns nothing, nor do the hits it would fire:
    // Bandit_Arsonist_FlameThrow_SpawnFlameRing_Hit's ScorchingField is an elite rank 3's alone
    // (design/effect-records.json, #1762). Not asked without a target (a pet, a creature), as before.
    const auto admits = [&](const aoc::abilities::EffectHit& hit) {
        if (target.empty() || hit.requirement.empty()) return true;
        aoc::abilities::NpcSwingLanding asked;
        asked.hit_id = hit.id;
        return creature_hit_admits(npc, swing, asked, target);
    };
    const auto recursion_of = [&](const std::string& name) {
        std::vector<std::string> next;
        if (const auto* hit = effect_records().hit(name))
            for (const auto& link : hit->recursive)
                if (const auto* linked = effect_records().hit(link.hit); !linked || admits(*linked))
                    next.push_back(link.hit);
        return next;
    };
    std::vector<std::string> hits;
    if (const auto* hit = effect_records().hit_by_id(landing.hit_id)) hits.push_back(hit->name);
    if (landing_index == 0)
        if (const auto* keys = ability_hits().find(swing.ability_id))
            for (const auto& [key, projectile] : keys->projectiles)
                if (const auto* landed = ability_hits().projectile_hits(projectile))
                    for (const auto id : *landed)
                        if (const auto* hit = effect_records().hit_by_id(id); hit && admits(*hit))
                            hits.push_back(hit->name);
    std::vector<const aoc::abilities::LingeringZone*> zones;
    for (const auto& name : hits)
        for (const auto* zone : lingering_catalog().spawned_through(name, recursion_of))
            if (std::find(zones.begin(), zones.end(), zone) == zones.end()) zones.push_back(zone);
    std::vector<std::string> removed_effects;
    for (const auto& name : hits)
        if (const auto* hit = effect_records().hit(name))
            removed_effects.insert(removed_effects.end(), hit->removes.begin(), hit->removes.end());
    const auto now = std::chrono::steady_clock::now();
    for (const auto* zone : zones) {
        std::vector<uint64_t> superseded;
        for (const auto& standing : lingering_zones_.all()) {
            if (!standing.creature() || standing.owner() != npc.id) continue;
            if (aoc::combat::CreatureZoneLifecyclePolicy::should_replace_on_place(
                    standing.record(), *zone, removed_effects)) {
                superseded.push_back(standing.instance());
            }
        }
        for (const auto instance : superseded) lingering_zones_.consume(instance);
        const double facing_yaw = npc_facing(npc);
        const double zone_yaw = zone->uses_placement_yaw() ? facing_yaw : 0.0;
        const auto placed = aoc::world::LingeringZonePlacement::resolve_creature_spot(
            &world_ground(), at, anchor_standing_height_cm, *zone, facing_yaw);
        if (!lingering_zones_.place(swing.ability_id, npc.id, *zone, placed[0], placed[1], placed[2], zone_yaw, now,
                                    aoc::world::ZoneStand{.creature = true})) {
            spdlog::info("[Combat] {}'s {} leaves no {}: lifetime {:.1f}s", npc.id, swing.ability, zone->name,
                         zone->lifetime);
            continue;
        }
        spdlog::info("[Combat] {}'s {} leaves {} at ({:.0f}, {:.0f}, {:.0f}) for {:.1f}s", npc.id, swing.ability,
                     zone->name, placed[0], placed[1], placed[2], zone->lifetime);
    }
}


void GameServer::land_npc_attack(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                     const aoc::abilities::NpcSwingLanding& landing, size_t landing_index,
                     const std::string& target, bool requirement_asked) {
    if (const auto owner = aoc::world::pet_hate_owner(target)) {
        land_npc_attack_on_pet(npc, swing, landing, landing_index, *owner);
        return;
    }
    // A player's mount (docs/mounts.md, "Health"): an area blow it stood in.
    if (const auto owner = aoc::world::mount_hate_owner(target)) {
        land_npc_attack_on_mount(npc, swing, landing, landing_index, *owner);
        return;
    }
    // A creature struck by a creature (docs/creature-ai.md, "Guards"):
    // its own path, npc_guards.inl.
    if (const auto victim = aoc::world::npc_of(target)) {
        land_npc_on_npc(npc, swing, landing, landing_index, *victim);
        return;
    }
    auto* const client = clients_.find(target);
    if (!client) return;
    auto& cs = *client;
    const auto before = character_states_.snapshot(target);
    if (!before || before->dead || cs.player_death.shown_dead()) return;
    // Known NPC projectile -> actual player: Wall is checked before fields,
    // effects, rolls or damage. Melee/unknown/ambiguous records keep their route.
    if (const auto speed = npc_shot_speeds_.find(swing.ability_id);
            speed != npc_shot_speeds_.end() && speed->second > 0) {
        if (const auto* keys = ability_hits().find(swing.ability_id)) {
            int projectile_key = 0;
            uint64_t projectile_record = 0;
            bool ambiguous = false;
            for (const auto& [key, record] : keys->projectiles) {
                const auto* hits = ability_hits().projectile_hits(record);
                if (key <= 0 || !hits || std::find(hits->begin(),hits->end(),landing.hit_id) == hits->end()) continue;
                if (projectile_record && projectile_record != record) { ambiguous = true; break; }
                projectile_key = key; projectile_record = record;
            }
            if (projectile_key && !ambiguous) {
                ClientState::PendingHit flight;
                flight.ability_id = swing.ability_id; flight.projectile = projectile_key;
                flight.hit_key = landing.hit_key; flight.extra_hit = landing.hit_id;
                flight.target = character_actor(target);
                flight.source_actor = npc.actor_guid;
                if (!direct_hit_in_sight(cs, aoc::world::npc_owner_key(npc.actor_guid), flight, flight.target)) return;
            }
        }
    }
    if (cs.position_current) {
        const auto& here = *cs.position_current;
        leave_creature_zones(npc, swing, landing, landing_index, {here[0], here[1], here[2]}, target);
    }
    // A landing that deals nothing -- it only applies its hit's effects
    // (`NpcLandingKind::Effects`; round 2, stage 2.6) -- is confirmed bare
    // and lands those effects; no roll, no damage.
    if (!landing.deals_damage()) {
        land_npc_effects(npc, swing, landing, landing_index, target, *before, requirement_asked);
        return;
    }
    // Guard's held block is its own; the passive roll is only for a
    // player not holding it -- or holding it with the creature outside its
    // frontal arc (`guard_in_arc`): that blow is not blocked by Guard, costs
    // no Stamina, and may still roll the passive block. Where the player's
    // position is not known the creature is taken to be in front. The Source
    // is the creature: its position and body radius. A creature's projectile
    // is its own Source in native (radius 0, its location); the landing
    // carries no projectile position, so the creature's stands in
    // (docs/guard-arc-native.md, "Not proven"). Native tests the hit's
    // ApplicableTargets for Enemy first, where the record is at hand.
    bool guard_held = aoc::abilities::guard_blocks(cs.drains);
    if (guard_held) {
        const auto* guard_hit = effect_records().hit_by_id(landing.hit_id);
        if (guard_hit && !(guard_hit->targets & aoc::world::affected_target::kEnemy)) guard_held = false;
    }
    if (guard_held && cs.position_current) {
        if (!aoc::abilities::guard_in_arc(cs.facing_deg, *cs.position_current,
                                          {npc.x, npc.y, npc.z}, npc_body_radius(npc))) {
            guard_held = false;
            spdlog::info("[Combat] {}'s {} comes from outside {}'s Guard arc of {:.0f} degrees",
                         npc.id, swing.ability, target, aoc::abilities::kGuardArcDeg);
        }
    }
    // How far off the player's own facing the creature stands, for a
    // magnitude that asks `GetAngleBetween(GetTarget(), GetSource())` --
    // the AshenHaunt knights' and the pirate skeletons' backstab, x1.5
    // past 90 degrees: the client's own reading (protocol-ref), the
    // bearing from the player to the creature less the player's yaw,
    // folded into 0..180. In front of them where their position is not
    // known.
    double off_facing = 0;
    if (landing.asks_angle && cs.position_current) {
        const double bearing = std::atan2(npc.y - (*cs.position_current)[1], npc.x - (*cs.position_current)[0]) *
                               180.0 / 3.14159265358979323846;
        double off = std::fmod(bearing - cs.facing_deg, 360.0);
        if (off < 0) off += 360.0;
        off_facing = off > 180.0 ? 360.0 - off : off;
    }
    const auto blow = npc_damage(npc, landing, *before, !guard_held, off_facing, true, false,
        character_actor(target));
    if (!blow.roll.miss && !(blow.amount > 0)) {
        if (blow.unread)
            spdlog::warn("[Combat] {}'s {} came to nothing: {} does not read at elite rank {}",
                         npc.id, swing.ability, landing.damage.name, npc.elite_rank);
        else
            spdlog::warn("[Combat] {}'s {} came to nothing: it has no {} power to swing with",
                         npc.id, swing.ability, aoc::abilities::school_name(blow.school.power));
        return;
    }
    // `!god on`: swung, and dropped before it lands, Guard's cost with it.
    if (cs.invulnerable) {
        spdlog::info("[Combat] {}'s {} on {} dropped under !god: {:.3f} damage{}", npc.id, swing.ability,
                     before->identity.name, blow.amount, blow.roll.miss ? " (a miss)" : "");
        return;
    }
    if (blow.roll.miss) {
        spdlog::info("[Combat] {} misses {} with {} ({:.1f}% to miss: {} evasion {:.4f} against accuracy"
                     " {:.4f})", npc.id, before->identity.name, swing.ability, blow.chances.miss * 100.0,
                     aoc::abilities::school_name(blow.school.defence), blow.inputs.target.evasion,
                     blow.inputs.attacker.accuracy);
        confirm_npc_hit(cs, cs.addr, target, npc, swing, landing, blow.roll, false, 0.0, 0.0, false);
        aoc::world::ReactionEvent miss;
        miss.hit_record = landing.damage_hit();
        miss.source_record = miss.landing_ability = swing.ability_id;
        miss.source_type = aoc::abilities::kAbilityRecordType;
        miss.hit_flags = aoc::protocol::emit::kHitMiss;
        if (const auto* record = effect_records().hit_by_id(miss.hit_record)) {
            miss.hit_name = record->name;
            miss.tags = record->tags;
        }
        const auto source = aoc::world::npc_owner_key(npc.actor_guid);
        effects().owner_hits(source, npc.actor_guid, miss, {character_actor(target)});
        effects().applying_hit_reactions(source, npc.actor_guid, miss, {character_actor(target)});
        // A dodge's Evasion ends on the miss it bought (General_Stamina_Dodge_Evasion_Fragility).
        effects().owner_evaded(character_actor(target));
        return;
    }
    // The block, the mitigation it used, what is dealt and the Stamina it
    // costs, all from `guard_blow` (test_guard_block).
    const auto guarded_result = guarded_player_blow(cs, *before, blow.amount, blow.magical,
        landing.damage_hit(), creature_ai().damage.fractional, guard_held);
    if (!guarded_result) return;
    const auto& landed = *guarded_result;
    const bool guarded = landed.guarded;
    const double amount = landed.amount;
    // The blow as the struck player's reactions read it, but for its stat
    // mod and flags (filled in below): a redirect's Tank reacts to its own
    // share with it (`process_damage_redirects`).
    aoc::world::ReactionEvent event;
    // The hit the damage came on: a bounce's, where the blow's own hit
    // fired it (`damage_hit`).
    event.hit_record = landing.damage_hit();
    event.source_record = event.landing_ability = swing.ability_id;
    event.source_type = aoc::abilities::kAbilityRecordType;
    // The hit's name too, for a trigger that asks
    // `RecordNameIs(GetHitRecord(GetHitEvent()), ...)`: without it that
    // question is refused (`EffectContext`, `hit_name`).
    if (const auto* record = effect_records().hit_by_id(landing.damage_hit())) {
        event.tags = record->tags;
        event.hit_name = record->name;
    }
    const auto redirected = process_damage_redirects(target, *before, amount, event, npc.actor_guid);
    float guard_paid = 0;
    // Native redirect scales every final original stat mod, including Guard Stamina.
    if (guarded) {
        const auto cost = landed.stamina_cost;
        const auto paid = pay_guard_stamina(cs, target, *before, cost, redirected.retained_ratio);
        guard_paid = paid;
        spdlog::info("[Combat] {} blocks {}'s {} with Guard: {:.3f} down to {:.3f} ({} block mitigation"
                     " {:.4f}), {:.3f} Stamina ({:.2f} left)", before->identity.name, npc.id,
                     swing.ability, blow.amount, amount, blow.magical ? "magical" : "physical",
                     landed.mitigation, paid, std::max(0.0f, before->stamina.current - paid));
        // `kGuardStaminaPerHealthFraction` is fitted to two shielded
        // characters with 110 Stamina each; these are what a capture of
        // anyone else would be checked against, so the line prints the
        // constant as it stands rather than the 75 it was first fitted to.
        if (before->identity.class_name == "Tank")
            spdlog::debug("[Combat]   Native Guard requested {:.4f} Stamina from {:.4f} unblocked"
                          " ({:.4f} current, {:.0f} MaxHealth)", cost, blow.amount,
                          before->stamina.current, before->health.maximum);
        else
            spdlog::debug("[Combat]   Guard's cost: {:g} x {:.4f} unblocked / {:.0f} MaxHealth = {:.4f}"
                          " (MaxStamina {:.0f})", aoc::abilities::kGuardStaminaPerHealthFraction,
                          blow.amount, before->health.maximum, cost, before->stamina.maximum);
    }
    const double net_amount = redirected.amount;
    // Reactions may have changed the recipient while the redirect was resolved.
    // Read the returned live Health before judging the original hit's lethal flag.
    const auto health_before = redirected.health;
    const auto shield_before = character_states_.temporary_health(before->identity.id);
    character_states_.record_health_hit(before->identity.id, -static_cast<float>(net_amount));
    character_states_.damage(before->identity.id, static_cast<float>(net_amount), health_floor(target));
    const auto after = character_states_.snapshot(target);
    const auto shield_after = character_states_.temporary_health(before->identity.id);
    const auto absorbed = std::max(0.0f, shield_before - shield_after);
    const auto taken = after ? health_before - after->health.current : 0.0f;
    const bool lethal = after && after->dead;
    // Whether the blow would have killed -- what got past the shield was all
    // the health there was -- whatever an unkillable effect then made of it
    // (`health_floor`): the Lethal that Defiant Light's reactions wait for
    // (bug #15).
    const bool would_kill =
        aoc::abilities::blow_would_kill(static_cast<float>(net_amount), absorbed, health_before);
    const char* rolled = blow.roll.crit && blow.roll.block ? " (crit, blocked)"
                       : blow.roll.crit                    ? " (crit)"
                       : blow.roll.block                   ? " (blocked)"
                                                           : "";
    // A hit whose damage rides one it fires in turn (`recursive_hit_id`:
    // ChainShock's bounce) says which, and that two confirmations go.
    std::string through;
    if (landing.recursive_hit_id) {
        const auto* carried = effect_records().hit_by_id(landing.recursive_hit_id);
        through = fmt::format(", its damage on {} (two confirmations)",
                              carried ? carried->name : fmt::format("{:#x}", landing.recursive_hit_id));
    }
    spdlog::info("[Combat] {} hits {} with {} for {:.3f}{} (lands {} of {}, {:.0f} absorbed, {:.3f} off"
                 " health, {:.1f} left){}", npc.id, before->identity.name, swing.ability, net_amount, rolled,
                 landing_index + 1, swing.landings.size(), absorbed, taken,
                 after ? after->health.current : 0.0f, through);
    if (would_kill && after && !after->dead)
        spdlog::info("[Combat] {} is held at {:.0f} by an unkillable effect: {}'s {} would have killed",
                     before->identity.name, after->health.current, npc.id, swing.ability);
    log_npc_blow(npc, swing, blow);
    note_blow(before->identity.name, absorbed, taken, event_name_of(npc.id), swing.ability);
    confirm_npc_hit(cs, cs.addr, target, npc, swing, landing, blow.roll, lethal, net_amount, taken, guarded);
    // Its effects: on a hit or a block, never a miss (returned above)
    // (`creature_effects.on_hit`; round 2, stage 2.6).
    const bool apply_creature_effects = aoc::abilities::npc_blow_applies_effects(blow.roll);
    // A blow that lands ends a harvest in progress (OnTakeDamage;
    // docs/gathering-wire.md "Interrupt: 175") -- live 2026-10-01 a
    // Rabid_Snap landed 2 s into a herb harvest that then never ended.
    // A hunting catch goes on (#1622, world::harvest_ended_by_blow).
    interrupt_gathering_on_blow(cs, cs.addr, target, "was hit");
    // Whatever hit the player is the pet's problem now, unless it is
    // Passive (`pet_defends`, the Summoner's pet; playtest e009b89b,
    // 0d8f31f0). Beside the owner's own reactions below, and before them,
    // as the playtest brain's `monster_hits` asked it before anything.
    pet_defends(target, npc.actor_guid);
    // And the guards protecting them (bProtectFriendlyPlayers;
    // npc_guards.inl): an enemy hit puts the creature on their maps.
    protect_struck_player(target, npc, landing.hit_id, std::chrono::steady_clock::now());
    // The struck player's own reactions to being hit (docs/abilities.md,
    // "Reactions"): OwnerIsHit stands on the player, not the creature, so
    // this is the one place a creature's swing must fire it --
    // `Tank_Passive_Courageous`'s OwnerIsHit half never ran before this
    // (docs/open-defects.md). The event's Health stat mod is `-amount`,
    // the same number `confirm_npc_hit` sent above as StatMod.Value, not
    // `-taken` (EffectiveValue): which field the client's own
    // `GetStatModValue` reads is not protocol analysis, and the two differ
    // only when a shield absorbs the blow. A reaction's own magnitude
    // reads this stat mod too, not only its trigger
    // (`EffectEngine::Chain::event`). A killing blow still notifies, as
    // `land_hit` does: Hex's KillReset targets the instigator. A reaction
    // that would land on the corpse is refused by `apply_hit` (the owner
    // is not alive), so Courage is not spent on one.
    if (after) {
        event.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(net_amount)}};
        event.effective_stat_mods = {{aoc::world::kHealthStat, -taken}};
        if (guarded) {
            event.stat_mods.emplace_back(aoc::world::kStaminaStat,
                -static_cast<float>(landed.stamina_cost) * redirected.retained_ratio);
            event.effective_stat_mods.emplace_back(aoc::world::kStaminaStat, -guard_paid);
        }
        // Its `EHitFlag`, for `GetHitFlags`: the bits `npc_hit_target` sends
        // (the roll's Crit and Block), Guard's Block|ActiveBlock
        // (`block_with_guard`), and Lethal by `would_kill` -- a player an
        // unkillable effect held up is standing here, and its reactions are
        // what heal it and take the effect off (bug #15).
        event.hit_flags = aoc::abilities::player_blow_flags(blow.roll, guarded, would_kill);
        const auto actor = character_actor(target);
        auto receipt = std::make_shared<aoc::combat::NativeHitEvent>();
        receipt->instigator_actor = npc.actor_guid;
        // The landing does not retain an actual projectile Source actor.
        receipt->targets.push_back({actor, true, *event.hit_flags, event.stat_mods,
            event.effective_stat_mods, effect_world_.view(actor)});
        event.native_hit = std::move(receipt);
        // And the typed header a player's blow carries
        // (`game_server_weapon_hit_transaction.cpp`): the hit under the
        // creature's ability. The native Reflect reader asks for both raw
        // rows and header (`EffectEngine::react`, `deal_health`); without
        // the header `Tank_Reflect_Trigger` still tripped the creature
        // (Oppressive) but its `Tank_Deflect_Reflect_Hit` dealt nothing
        // (#1453).
        const auto* hit_record = effect_records().hit_by_id(event.hit_record);
        const auto* ability = ability_catalog().find(swing.ability_id);
        event.native_header = aoc::world::NativeHitExpressionHeader{
            aoc::stats::RecordRef{aoc::world::EffectContext::kHitRecordType, event.hit_record},
            hit_record ? std::optional(hit_record->name) : std::nullopt,
            hit_record ? std::optional(hit_record->tags) : std::nullopt,
            aoc::stats::RecordRef{event.source_type, event.source_record},
            ability ? ability->name : swing.ability,
            ability ? std::optional(ability->tags) : std::nullopt};
        const auto branch = reflect_hit_branch(cs, cs.addr, target, event, npc.actor_guid);
        effects().owner_is_hit(target, character_actor(target), event, npc.actor_guid);
        if (branch) end_held_effect_windows(cs, target, branch);
        event.target_views = {effect_world_.view(actor)};
        const auto source = aoc::world::npc_owner_key(npc.actor_guid);
        effects().owner_hits(source, npc.actor_guid, event, {actor});
        effects().applying_hit_reactions(source, npc.actor_guid, event, {actor});
        effects().settled_body_and_spirit_reactions(source, npc.actor_guid, actor, event);
    }
    // Native ApplyHitInst 1461101A1..1461101DD broadcasts the incoming
    // single-target result after stats and before effect applications
    // at146110294. New CC must not cancel Reflect before that hook.
    if (apply_creature_effects)
        apply_creature_hit(npc, swing, landing, target, requirement_asked);
    replicate_character_state(cs, cs.addr, target);
    replicate_shields(cs, cs.addr, target);
    flush_broken_stealth(cs, cs.addr, target);
    // The blow that kills is only the blow: the character is dead from
    // this instant, and the client is told a combat tick later by
    // `settle_player_death`, which is where every road to zero meets.
    if (after && after->dead) {
        spdlog::info("[Combat] {} is brought down by {}", before->identity.name, npc.id);
        if (telemetry_.on(aoc::telemetry::Family::Combat)) telemetry_death_by(target, npc.actor_guid);
        effects().owner_dies(target, character_actor(target), npc.actor_guid);
    }
}


/// The connection a hate-map key reaches (world/pet_hate.h): the key's own,
/// or for the Summoner's pet its owner's -- the one connection that has the
/// pet open, and the one a swing at the pet has to be shown to.
ClientState* GameServer::hate_client(const std::string& key) {
    return clients_.find(aoc::world::hate_connection(key));
}


/// Whom a creature's shot homes on: the player's pawn, the pet's actor, or the mount's.
aoc::protocol::emit::ObjectReference GameServer::hate_reference(const std::string& key) {
    if (const auto owner = aoc::world::pet_hate_owner(key))
        if (const auto* client = clients_.find(*owner); client && client->active_pet) {
            const auto& actor = client->active_pet->actor;
            return {actor.ObjectId, actor.ServerId, actor.Randomizer};
        }
    if (const auto owner = aoc::world::mount_hate_owner(key))
        if (const auto* client = clients_.find(*owner); client && client->active_mount) {
            const auto& actor = client->active_mount->actor;
            return {actor.ObjectId, actor.ServerId, actor.Randomizer};
        }
    return pawn_reference(key);
}

void GameServer::land_npc_attack_on_pet(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                            const aoc::abilities::NpcSwingLanding& landing, size_t landing_index,
                            const std::string& owner_key) {
    auto* const client = clients_.find(owner_key);
    if (!client || !client->active_pet) return;
    auto& cs = *client;
    auto& pet = *cs.active_pet;
    if (!(pet.pools.health > 0)) return;
    const auto owner = character_states_.snapshot(owner_key);
    if (!owner) return;
    leave_creature_zones(npc, swing, landing, landing_index, {pet.where[0], pet.where[1], pet.where[2]});
    // A landing that deals no damage (`land_npc_effects` on a player): its effects only.
    if (!landing.deals_damage()) {
        apply_creature_hit(npc, swing, landing, aoc::world::pet_hate_key(owner_key), false);
        return;
    }
    // Summoner_Passive_DefensiveScalingSwap on the owner swaps the pet's
    // defences: `SummonerPet_Base` (design/stat-initializers.json) gives the
    // pet its owner's PhysicalMitigationRating, Constitution and the other
    // physical defences while it is off and the owner's magical ones while it
    // stands, and the reverse. A pet passive: nothing on the owner's sheet
    // moves but its 0.01 marker (Keith, Summoner pass round 50).
    const bool swapped = effects().standing_effect(character_actor(owner_key), kDefensiveScalingSwapEffect).has_value();
    const auto blow = npc_damage(npc, landing, *owner, false, 0, false, swapped, pet.actor.ObjectId, true);
    // The evasion its own standing effects give it (Summoner_PhaseOut's
    // Evasion 100, design/effect-records.json:197078): the owner's sheet,
    // which the blow was reckoned on, knows nothing of it. A miss lands
    // nothing, and no confirmation is sent for it (`confirm_pet_blow` returns on
    // an amount of nothing).
    if (creature_ai().damage.rolls && !blow.unread && !blow.roll.miss) {
        const auto evasion = aoc::abilities::standing_evasion(
            aoc::abilities::standing_kit_effects(pet.kit_effects, pet.kit_effect_until,
                                                 aoc::world::EffectClock::now()),
            effect_records(),
            (swapped ? !blow.magical : blow.magical) ? aoc::abilities::NpcSchool::Magical
                                                     : aoc::abilities::NpcSchool::Physical);
        if (evasion > 0) {
            aoc::abilities::NpcTargetStats target;
            target.evasion = evasion;
            const auto chances = aoc::abilities::npc_hit_chances(blow.inputs.attacker, target);
            if (aoc::abilities::roll_npc_hit(chances, false, npc_rolls_).miss) {
                spdlog::info("[Pet] {} misses {} with {} ({:.1f}% to miss: evasion {:.2f} from its effects against"
                             " accuracy {:.4f})", npc.id, pet.name, swing.ability, chances.miss * 100.0, evasion,
                             blow.inputs.attacker.accuracy);
                pet_fights_back(pet, npc.actor_guid);
                return;
            }
        }
    }
    // The shared landing reads the incoming school's held mitigation once, after the borrowed owner's defense.
    const auto landed = land_blow_on_pet(cs, owner_key, npc, blow.amount,
                     {aoc::protocol::emit::AbilityComponentCodec::kAbilityTypeId, swing.ability_id, landing.hit_id,
                      landing.damage_id, false},
                     swing.ability, fmt::format("lands {} of {}", landing_index + 1, swing.landings.size()),
                     swapped ? fmt::format(", DefensiveScalingSwap: a {} blow met its owner's {} mitigation",
                                           blow.magical ? "magical" : "physical", blow.magical ? "physical" : "magical")
                             : std::string());
    // Then the hit's own effects on the pet (`creature_effects.on_hit`), as on a player after its blow
    // (`apply_creature_hit`): a hit or a block lands them (a blocked Bear_Bite still bleeds), a miss none.
    // The pet is its own effect actor, so a creature's poison or bleed ticks on its pools
    // (`land_creature_tick` -> `land_creature_damage`, pet branch).
    if (landed && aoc::abilities::npc_blow_applies_effects(blow.roll))
        apply_creature_hit(npc, swing, landing, aoc::world::pet_hate_key(owner_key), false);
}


/// What a creature's blow of `dealt` does to the Summoner's pet, whatever
/// struck it: a swing's landing (`land_npc_attack_on_pet`) or the tick of the
/// creature's zone it stands in (`land_creature_zone_tick`). The Guard keeps
/// its share off, its pools drop and go to the owner, the owner sees the
/// number (`confirm_pet_blow`), it fights back, and at nothing it is put away.
std::optional<aoc::net::CompanionDamageResult> GameServer::land_blow_on_pet(ClientState& cs, const std::string& owner_key, const aoc::world::NpcCombatant& npc,
                      double dealt, const HitRecords& records, const std::string& with, const std::string& how,
                      const std::string& note, bool native_damage) {
    if (!cs.active_pet || !(dealt > 0)) return std::nullopt;
    auto& pet = *cs.active_pet;
    if (!(pet.pools.health > 0)) return std::nullopt;
    const auto actor = pet.actor.ObjectId;
    const auto generation = pet_effects_.generation(actor);
    double mitigation = 0;
    if (!native_damage) for (const auto& [effect, item] : pet.kit_effects)
        if (const auto* record = effect_records().find_by_id(effect))
            for (const auto& name : record->stat_mods)
                if (const auto* magnitude = effect_records().magnitude(name); magnitude && magnitude->stat == "Mitigation")
                    try { mitigation += std::stod(magnitude->value); } catch (const std::exception&) {}
    const auto amount = static_cast<int32_t>(std::lround(pet_incoming_damage(
        cs, npc, aoc::world::guarded_blow(dealt, mitigation), records, native_damage)));
    // A Bond share (`Summoner_Bond_Pet`) that brought the owner down put the
    // pet away with them (`settle_player_death`): nothing is left to land on.
    if (!cs.active_pet || cs.active_pet->actor.ObjectId != actor
        || pet_effects_.generation(actor) != generation) return std::nullopt;
    // Actually held shields absorb here. With none,
    // absorb returns amount unchanged and the legacy pet damage is identical.
    aoc::world::ReactionEvent event;
    event.source_type = records.source_type;
    event.source_record = records.source;
    event.hit_record = records.hit;
    event.hit_flags = records.heal_flags;
    if (const auto* hit = effect_records().hit_by_id(records.hit)) {
        event.hit_name = hit->name;
        event.tags = hit->tags;
    }
    const auto receipt = strike_pet_pools(cs, static_cast<float>(amount), npc.actor_guid, event);
    event.stat_mods = {{aoc::world::kHealthStat, -receipt.requested_damage}};
    event.effective_stat_mods = {{aoc::world::kHealthStat, -receipt.health_damage}};
    event.hit_flags = static_cast<uint8_t>(event.hit_flags.value_or(0)
        | aoc::abilities::creature_blow_flags(receipt.would_kill));
    event.target_views = {effect_world_.view(actor)};
    const auto source = aoc::world::npc_owner_key(npc.actor_guid);
    effects().owner_hits(source, npc.actor_guid, event, {actor});
    effects().applying_hit_reactions(source, npc.actor_guid, event, {actor});
    effects().settled_body_and_spirit_reactions(source, npc.actor_guid, actor, event);
    if (!cs.active_pet || cs.active_pet->actor.ObjectId != actor
        || pet_effects_.generation(actor) != generation) return receipt;
    auto& living = *cs.active_pet;
    spdlog::info("[Pet] {} hits {} with {} for {} ({}{}{}, {:.0f} of {:.0f} left)", npc.id, living.name, with, amount,
                 how, mitigation > 0 ? fmt::format(", {:.0f}% guarded off", mitigation * 100.0) : std::string(),
                 note, living.pools.health, living.pools.max_health);
    send_pet_pools(cs, owner_key);
    if (native_damage) {
        const std::array<double, 3> at{static_cast<double>(living.where[0]),
            static_cast<double>(living.where[1]), static_cast<double>(living.where[2])};
        send_hit_confirmation(cs, cs.addr, owner_key, records, pet_part(living.actor, kPetCapsule), at,
            -receipt.requested_damage, -receipt.health_damage, living.name, amount, nullptr,
            aoc::abilities::creature_blow_flags(receipt.would_kill));
    } else {
        confirm_pet_blow(cs, owner_key, living, npc, records, amount);
    }
    pet_fights_back(living, npc.actor_guid);
    const auto striker = npc.actor_guid;
    // Brace's reflect (#1610, features/combat/data/brace_redirect.h): half the
    // blow asked of the braced pet goes back to the creature that struck it,
    // capped at the pet's own `Brace_Redirect` blow on that creature. TempHealth
    // took the blow above as before; a pet the blow brought down answers nothing.
    const auto standing = aoc::abilities::standing_kit_effects(living.kit_effects, living.kit_effect_until,
        aoc::world::EffectClock::now());
    const bool braced = std::find(standing.begin(), standing.end(), aoc::world::kGuardianBraceEffect) != standing.end();
    const auto* mob = npc_combat().find(striker);
    const auto* redirect = effect_records().hit_by_id(aoc::combat::kBraceRedirectHit);
    if (living.pools.health > 0 && redirect && mob && mob->alive() && player_may_harm(cs, *mob)
        && aoc::combat::brace_redirects(braced, receipt.requested_damage, records.source_type)) {
        const aoc::abilities::EffectMagnitude* health = nullptr;
        for (const auto* magnitude : effect_records().moved_by(redirect->name))
            if (magnitude->stat == "Health" && magnitude->damages()) health = magnitude;
        const double max = health ? aoc::world::leading_number(health->amount()).value_or(0.0) : 0.0;
        const auto priced = pet_blow_on_npc(living, max, redirect->id, *mob, aoc::combat::kBraceAbility);
        const auto shown = [&](bool missed) {
            return pet_hit_records(aoc::combat::kBraceAbility, redirect->id, health ? health->id : 0, missed);
        };
        if (priced && !priced->unread && priced->roll.miss) {
            confirm_hit(cs, cs.addr, owner_key, striker, shown(true), 0, aoc::protocol::emit::kHitMiss);
        } else if (priced && !priced->unread) {
            if (const double reflected = aoc::combat::brace_redirect_damage(receipt.requested_damage, priced->amount);
                reflected > 0) {
                const auto dealt = aoc::world::pet_priced_damage(reflected);
                const auto strike = npc_combat().strike(striker, dealt);
                if (strike.hit) {
                    blame(striker, aoc::world::pet_hate_key(owner_key), strike.damage, redirect->id);
                    spdlog::info("[Pet] {}'s Brace sends {} of {}'s {} back at it ({} left; half the blow, at most {:.0f})",
                                 living.name, strike.damage, npc.id, amount, strike.remaining, priced->amount);
                    replicate_npc_health(cs, cs.addr, owner_key, striker);
                    wagon_struck(striker);
                    confirm_hit(cs, cs.addr, owner_key, striker, shown(false), strike.damage,
                        aoc::abilities::npc_hit_flags(priced->roll, strike.killed));
                    if (strike.killed) {
                        pet_kills(cs, owner_key, striker, strike);
                        aoc::world::pet_target_lost(living.orders, striker);
                    }
                }
            }
        }
    }
    put_away_spent_pet(cs, owner_key, npc.id);
    return receipt;
}


/// What `amount` takes off the pet's pools: the held shields first
/// (`apply_pet_effect_defenses`), else the legacy absorb, then its health.
aoc::net::CompanionDamageResult GameServer::strike_pet_pools(ClientState& cs, float amount, uint64_t attacker, aoc::world::ReactionEvent event) {
    aoc::net::CompanionDamageResult receipt;
    if (!cs.active_pet || !(cs.active_pet->pools.health > 0) || !(amount > 0)) return receipt;
    auto& pet = *cs.active_pet;
    const auto actor = pet.actor.ObjectId;
    const auto generation = pet_effects_.generation(actor);
    const auto health_before = pet.pools.health;
    const auto defended = aoc::net::apply_pet_effect_defenses(pet_effects_, effects(), pet.pools, pet.actor.ObjectId,
        amount, attacker, event, aoc::world::EffectClock::now());
    if (defended) receipt = *defended;
    receipt.requested_damage = amount;
    if (!cs.active_pet || cs.active_pet->actor.ObjectId != actor
        || pet_effects_.generation(actor) != generation) return receipt;
    auto& living = *cs.active_pet;
    if (!defended) {
        const auto health_damage = pet_effects_.absorb(actor, amount);
        living.pools.health = std::max(0.0f, living.pools.health - health_damage);
        receipt.absorbed = amount - health_damage;
        receipt.health_damage = health_before - living.pools.health;
        receipt.would_kill = health_damage >= health_before;
    }
    event.stat_mods = {{aoc::world::kHealthStat, -amount}};
    event.effective_stat_mods = {{aoc::world::kHealthStat, -receipt.health_damage}};
    event.hit_flags = static_cast<uint8_t>(event.hit_flags.value_or(0)
        | aoc::abilities::creature_blow_flags(receipt.would_kill));
    if (!receipt.incoming_notified) {
        effects().owner_is_hit(aoc::world::npc_owner_key(actor), actor, event, attacker);
        receipt.incoming_notified = true;
    }
    if (cs.active_pet && cs.active_pet->actor.ObjectId == actor
        && pet_effects_.generation(actor) == generation && !(cs.active_pet->pools.health > 0))
        effects().owner_dies(aoc::world::npc_owner_key(actor), actor, attacker);
    return receipt;
}


/// Hit, it fights back through the same Follow suppression as the owner's
/// `pet_defends` (`pet_defend`).
void GameServer::pet_fights_back(ClientState::ActivePet& pet, uint64_t actor) {
    const auto* fight = npc_aggro_.find(actor);
    aoc::world::pet_defend(pet.orders, actor, fight ? fight->began : std::chrono::steady_clock::time_point{});
}


/// A pet brought to nothing loses its Pet.Summon effect, which puts it away.
void GameServer::put_away_spent_pet(ClientState& cs, const std::string& owner_key, const std::string& by_name) {
    auto& pet = *cs.active_pet;
    if (pet.pools.health > 0) return;
    pet_effects_.unbind(pet.actor.ObjectId);
    spdlog::info("[Pet] {} is brought down by {}{}", pet.name, by_name,
                 take_pet_summon_off(owner_key, pet.effect_id) ? ": its summon effect comes off"
                                                               : ": no summon effect stood to take off");
    // #754: retail applies 60 s Summoner_SummoningSickness (0x5429e8d420660856, up to 3 stacks) on vessel death,
    // whose 1 s tick transfers Summoner_SummoningSickness_Pet (-20% PowerAddMult/stack) onto resummoned vessels.
    if (const auto* sickness = effect_records().find("Summoner_SummoningSickness"))
        effects().grant(owner_key, character_actor(owner_key), sickness->id);
}


/// A creature's blow on a player's mount, which only an area blow it stood in
/// reaches (`bystanders`; docs/mounts.md, "Health") -- or, with
/// `target_standing_mounts`, a swing at a mount standing on its own. Reckoned
/// against the mount's own sheet (`mount_target`: its level and the
/// mitigations its class's lists give it, no block), and landed by
/// `land_blow_on_mount`. Its zones are left as any landing's are, but for a
/// ridden mount, whose rider the same landing struck on the same spot and
/// already left them (two would burn twice); its hit's effects are not, since
/// nothing in the effect engine carries a mount.
void GameServer::land_npc_attack_on_mount(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                              const aoc::abilities::NpcSwingLanding& landing, size_t landing_index,
                              const std::string& owner_key) {
    auto* const client = clients_.find(owner_key);
    if (!client || !client->active_mount || !mount_strikable(*client->active_mount)) return;
    // Asked here too, for a landing `creature_hit_admits` was not asked of (`attacks.multi_target` off, a swing at a
    // standing mount): a hit for players, creatures or vehicles alone does not strike a mount.
    if (!mount_takes_hit(npc, swing, landing.hit_id, owner_key)) return;
    auto& cs = *client;
    const auto& where = cs.active_mount->where;
    if (!cs.active_mount->ridden)
        leave_creature_zones(npc, swing, landing, landing_index, {where[0], where[1], where[2]}, owner_key);
    if (!landing.deals_damage()) return;
    const auto blow = npc_damage(npc, landing, mount_target(*cs.active_mount), false, 0, true, false,
        cs.active_mount->actor.ObjectId);
    if (blow.roll.miss) {
        spdlog::info("[Mount] {} misses {}'s {} with {}", npc.id, owner_key, cs.active_mount->name, swing.ability);
        return;
    }
    const auto mount_actor = cs.active_mount->actor;
    const auto mount_where = where;
    const auto receipt =
        land_blow_on_mount(cs, owner_key, npc, blow.amount, swing.ability,
                       fmt::format("lands {} of {}{}", landing_index + 1, swing.landings.size(),
                                   blow.roll.crit ? ", crit" : ""),
                       {aoc::protocol::emit::AbilityComponentCodec::kAbilityTypeId,
                        swing.ability_id, landing.hit_id, landing.damage_id}, blow.magical);
    // A volume landing that also struck this rider holds the mount's half
    // and sends one confirmation for both (flush_area_pair). A mount struck
    // alone does not emit a separate one-target confirmation.
    if (receipt && receipt->requested_damage > 0 && area_pairs_.armed(owner_key)) {
        aoc::protocol::emit::HitTarget struck;
        struck.component = aoc::net::MountLayout::at(mount_actor, aoc::net::MountLayout::kCapsule);
        struck.x_cm = mount_where[0];
        struck.y_cm = mount_where[1];
        struck.z_cm = mount_where[2];
        aoc::abilities::npc_hit_target(struck, blow.roll, receipt->would_kill, landing.damage_id,
                                       receipt->requested_damage, receipt->health_damage);
        area_pairs_.hold_mount(owner_key, std::move(struck));
    }
}


/// A landing that deals no damage on a player (`NpcLandingKind::Effects`;
/// round 2, stage 2.6): Mycellette_Launch_Knock_Hit's half-second stun,
/// a gaze's incapacitation. Confirmed bare -- the hit and no stat mod,
/// as retail's knock comes 0.267 s behind the launch's damage (c070
/// packet 402) -- with no roll: a miss is a roll on damage. Under `!god
/// on`, dropped like a blow.
void GameServer::land_npc_effects(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                      const aoc::abilities::NpcSwingLanding& landing, size_t landing_index,
                      const std::string& target, const aoc::world::CharacterSnapshot& before,
                      bool requirement_asked) {
    auto* const client = clients_.find(target);
    if (!client) return;
    auto& cs = *client;
    const auto* hit = effect_records().hit_by_id(landing.hit_id);
    const auto hit_name = hit ? hit->name : fmt::format("{:#x}", landing.hit_id);
    if (cs.invulnerable) {
        spdlog::info("[Combat] {}'s {} on {} dropped under !god: {}", npc.id, swing.ability,
                     before.identity.name, hit_name);
        return;
    }
    // A shot whose damage is its ground (`NpcSwingLanding::zone`,
    // `attacks.zone_shots`) says which: the zone stood above deals it.
    spdlog::info("[Combat] {} lands {} on {} with {}: no damage, its effects (lands {} of {}){}", npc.id, hit_name,
                 before.identity.name, swing.ability, landing_index + 1, swing.landings.size(),
                 landing.zone.empty() ? std::string() : fmt::format("; its ground {} deals the damage", landing.zone));
    confirm_npc_hit(cs, cs.addr, target, npc, swing, landing, aoc::abilities::NpcHitRoll{}, false, 0.0, 0.0,
                    false);
    apply_creature_hit(npc, swing, landing, target, requirement_asked);
    interrupt_gathering_on_blow(cs, cs.addr, target, "was hit");
    protect_struck_player(target, npc, landing.hit_id, std::chrono::steady_clock::now());
    replicate_character_state(cs, cs.addr, target);
}


/// A landing for the creature alone (`NpcLandingKind::Self`; round 2,
/// stage 2.6): Minotaur_Berserker_BloodFury_Hit, the rally's buff. It
/// lands on the creature (`creature_effects.self`): what its hit applies
/// goes on the creature's own bar, as a player's hit puts it on a mob.
/// The ground its hit spawns stands where the creature stands
/// (`leave_creature_zones`): CrystalGolem_AntiMagicShield_Hit's field, which puts
/// CrystalGolem_AntiMagicShield_Absorb_Effect on everyone in it (#1873), and the other Self hits that spawn a
/// zone (docs/creature-ai.md, "Fields a creature stands on itself").
void GameServer::land_npc_on_self(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                      const aoc::abilities::NpcSwingLanding& landing, size_t landing_index) {
    // Skla'Risha's Dual Impale miss fallback (`Sklarisha_VenomousImpalementDouble_Miss_Hit`) only fires when
    // `Sklarisha_DualImpale_HitConfirmed` was NOT put on her by `Sklarisha_DualImpale_HitConfirm_Reaction`.
    constexpr uint64_t kDualImpaleMissHit = 0x5429e8d658fc0d97ULL;
    constexpr uint64_t kDualImpaleConfirmed = 0x5429e8d6586f0d96ULL;
    if (landing.hit_id == kDualImpaleMissHit &&
        effects().standing_effect(npc.actor_guid, kDualImpaleConfirmed).has_value()) {
        return;
    }
    const auto* hit = effect_records().hit_by_id(landing.hit_id);
    spdlog::info("[Combat] {}'s {} lands {} on itself (lands {} of {})", npc.id, swing.ability,
                 hit ? hit->name : fmt::format("{:#x}", landing.hit_id), landing_index + 1, swing.landings.size());
    apply_creature_hit_on_self(npc, swing, landing);
    leave_creature_zones(npc, swing, landing, landing_index, {npc.x, npc.y, npc.z}, {},
                         aoc::world::standing_height_of(npc.monster_definition));
    // Self-effect trigger hits (e.g. Sklarisha_VibratingClawsChasm_Hit, GyreApply_Hit, EnergyBulwark_Hit) carry
    // non-empty `self_effects`; real self-kill hits (Ooze SelfDestruct, Mushroom ExplodeSelf) carry none.
    if (!landing.damage_id || (hit && !hit->self_effects.empty()) || !npc.attackable() || npc.dummy) return;
    namespace ab = aoc::abilities;
    const auto coefficient = ab::NpcAttackCatalog::coefficient_at(
        landing, npc.elite_rank,
        landing.rolls ? std::uniform_real_distribution<double>(0.0, 1.0)(npc_rolls_)
                      : ab::NpcAttackCatalog::kMiddleRoll,
        0.0, {&npc.status.effects, &npc.status.effects, aoc::world::EffectClock::now()});
    if (!coefficient || !(*coefficient > 0.0)) return;
    aoc::net::EffectDamage self_hit;
    self_hit.hit = hit ? hit->name : swing.ability;
    self_hit.hit_id = landing.damage_hit();
    self_hit.damage_id = landing.damage_id;
    self_hit.coefficient = *coefficient;
    HitRecords records{ab::kAbilityRecordType, swing.ability_id, self_hit.hit_id, landing.damage_id};
    land_creature_damage(npc.actor_guid, npc.actor_guid, self_hit, records);
}


/// A creature as the one who puts an effect on (round 2, stage 2.5;
/// `IEffectSink::use_for`): owner key "npc:<actor>" (world/npc_effect_owner.h),
/// its own full stat sheet with current held modifiers folded once
/// (`npc_effect_stats`) -- for `GetStat(GetInstigator(), ...)` and a
/// knockdown's DisableDuration, its level and elite rank, the effects on
/// it now, where it stands and faces. What the use reads is copied and
/// owned by it (`EffectUse::keep_alive`), so an effect ticking later
/// never reads a creature that has since moved on. Nothing without the
/// stat design or a sheet for the creature.
std::optional<aoc::world::EffectUse> GameServer::creature_use(const aoc::world::NpcCombatant& npc) {
    ensure_stat_design();
    if (!stat_design_) return std::nullopt;
    const auto now = aoc::world::EffectClock::now();
    auto sheet = aoc::combat::npc_effect_stats(*stat_design_, npc_stats(), npc, now);
    if (!sheet) return std::nullopt;
    struct Held {
        std::shared_ptr<aoc::stats::StatSheet> sheet;
        std::vector<aoc::world::StatusEffect> effects;
        std::map<uint64_t, float> moved;
        std::map<uint64_t, float> held_moved;
        float health = 0, max_health = 0;
    };
    auto held = std::make_shared<Held>();
    held->sheet = std::make_shared<aoc::stats::StatSheet>(std::move(*sheet));
    held->effects = npc.status.effects;
    held->health = static_cast<float>(npc.health);
    held->max_health = static_cast<float>(npc.max_health);
    for (const auto& [name, value] : npc.effect_stats)
        if (const auto* stat = stat_design_->definition_named(name)) held->moved.emplace(stat->id, value);
    for (const auto& effect : held->effects) {
        if (effect.removed || (effect.expires.time_since_epoch().count() && effect.expires <= now)) continue;
        for (const auto& [name, value] : effect.moved)
            if (const auto* stat = stat_design_->definition_named(name); stat && !stat->multiplies_mods())
                held->held_moved[stat->id] += value;
    }
    aoc::world::EffectUse use;
    use.caster_stat = [held](uint64_t stat) -> std::optional<float> {
        if (stat == aoc::world::kHealthStat) return held->health;
        if (stat == aoc::world::kMaxHealthStat) return held->max_health;
        const auto moved = held->moved.find(stat);
        const auto folded = held->held_moved.find(stat);
        // Held modifiers are already folded; only independent counters remain additive here.
        return held->sheet->value(stat) + (moved == held->moved.end() ? 0.0f : moved->second)
            - (folded == held->held_moved.end() ? 0.0f : folded->second);
    };
    use.caster_base_stat = [held](uint64_t stat) -> std::optional<float> {
        const auto folded = held->held_moved.find(stat);
        return held->sheet->value(stat) - (folded == held->held_moved.end() ? 0.0f : folded->second);
    };
    use.skill_purchased = [](uint64_t, uint64_t) { return false; };
    use.caster_level = npc.level;
    use.creature_caster = true;
    use.caster_elite_rank = npc.elite_rank;
    use.caster_at = std::array<double, 3>{npc.x, npc.y, npc.z};
    use.caster_facing_deg = npc_facing(npc);
    use.caster_effects = &held->effects;
    use.owner_key = aoc::world::npc_owner_key(npc.actor_guid);
    if (const auto tree = attached_characters_.attached_of(npc.actor_guid)) {
        use.blackboard_guids["TreeActor"] = *tree;
    }
    use.blackboard_bools["TreePlaced"] = attached_characters_.is_planted(npc.actor_guid);
    use.blackboard_ints["HammerfistMax"] = 1;
    if (const auto* fight = npc_aggro_.find(npc.actor_guid)) {
        for (const auto& [flag_name, flag_val] : fight->flags) {
            use.blackboard_ints[flag_name] = flag_val;
        }
    }
    use.actor_view_by_guid = [this](uint64_t guid) -> std::optional<aoc::world::EffectTargetView> {
        return effect_world_.view(guid);
    };
    use.keep_alive = held;
    return use;
}

/// The whole stat sheet of a creature, built once per class, level and
/// rank and kept (`npc_attacker_sheet` keeps only its powers). Creature
/// uses fold current held modifiers separately instead of caching them.
std::shared_ptr<aoc::stats::StatSheet> GameServer::npc_effect_sheet(const aoc::world::NpcCombatant& npc) {
    auto key = std::make_tuple(npc.archetype, static_cast<const void*>(npc.monster_definition.get()),
                               npc.level, npc.elite_rank);
    if (const auto it = npc_effect_sheets_.find(key); it != npc_effect_sheets_.end()) return it->second;
    const auto* weights = npc.monster_definition ? &npc.monster_definition->weights : nullptr;
    auto sheet = npc_stats().sheet(*stat_design_, npc.archetype, static_cast<uint32_t>(npc.level),
                                   npc.elite_rank, weights, aoc::world::stat_scaling_for(npc.monster_definition));
    std::shared_ptr<aoc::stats::StatSheet> made =
        sheet ? std::make_shared<aoc::stats::StatSheet>(std::move(*sheet)) : nullptr;
    npc_effect_sheets_.emplace(std::move(key), made);
    return made;
}


/// Whether a creature's hit can strike a player's mount at all (docs/mounts.md, "Health"): not when its
/// ApplicableTypes names only players, creatures or vehicles, which a mount is none of (retail's hit gather filters
/// a target by it, protocol-ref; world/mount_vitals.h `hit_applies_to_mount`; the masks are config/mount-stats.json
/// `typed_hits`). Said once per hit. Behind the switch `applicable_types`.
bool GameServer::mount_takes_hit(const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing, uint64_t hit_id,
                     const std::string& owner_key) {
    const auto& catalog = mount_stats_catalog();
    if (!catalog.switches().applicable_types) return true;
    const auto types = catalog.applicable_types(hit_id);
    if (aoc::world::hit_applies_to_mount(types)) return true;
    if (mount_typed_hits_said_.insert(hit_id).second) {
        const auto* hit = effect_records().hit_by_id(hit_id);
        const auto* client = clients_.find(owner_key);
        spdlog::info("[Mount] {}'s {} does not reach {}'s {}: {} is for ApplicableTypes {} ({}), and a mount is none "
                     "of them", npc.id, swing.ability, owner_key,
                     client && client->active_mount ? client->active_mount->name : std::string("mount"),
                     hit ? hit->name : fmt::format("{:#x}", hit_id), static_cast<unsigned>(types),
                     aoc::world::applicable_type_names(types));
    }
    return false;
}

/// Whether a creature's hit lands on `target` at all (`attacks.multi_target`;
/// round 2, stage 2.4): its ApplicationRequirements, asked of the struck
/// player with the creature as instigator -- `GetAngleBetween(GetInstigator(),
/// GetTarget()) < 90` (the creature faces them: eight plan hits), a
/// gaze's `GetAngleBetween(GetTarget(), GetInstigator()) < 90` (they face
/// it), ClayDunzenkell_Tank_HammerThrowSelfDamage_Hit's `false`. One this
/// server cannot evaluate lets the hit land, as it always did, and is
/// said once.
bool GameServer::creature_hit_admits(const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                         const aoc::abilities::NpcSwingLanding& landing, const std::string& target) {
    // A mount is struck only by a hit for any kind of character (`mount_takes_hit`). Asked first, before the hit's
    // requirement and before the landing is counted against its MaxTargetsPerHit (`deliver`), as retail's gather
    // filters a target before it adds one.
    if (const auto rider = aoc::world::mount_hate_owner(target); rider && !mount_takes_hit(npc, swing, landing.hit_id, *rider))
        return false;
    const auto* hit = effect_records().hit_by_id(landing.hit_id);
    if (!hit || hit->requirement.empty()) return true;
    // The elite-rank gate of a swing with several landings (`NpcAttackCatalog::landing_rank_gate`, which `deliver` asks
    // even when this function is not).
    if (const auto holds = aoc::abilities::NpcAttackCatalog::landing_rank_gate(
            effect_records(), npc.elite_rank, swing, landing))
        return *holds;
    // On a creature its requirement is not asked (INFERRED: the effect
    // context it reads is a player's here).
    if (aoc::world::is_npc_key(target)) return true;
    auto use = creature_use(npc);
    if (!use) return true;
    // A player's mount, which the effect engine does not carry (docs/mounts.md, "Health"): asked of its owner, at
    // the mount's own place and facing -- what GetTarget()'s position and rotation read -- so a hit that never lands
    // (ClayDunzenkell_Tank_HammerThrowSelfDamage_Hit's `false`) or one that needs the creature to face its target
    // is refused on the mount as on the rider standing in the same spot.
    std::string asked_of = target;
    if (const auto owner = aoc::world::mount_hate_owner(target)) {
        const auto* client = clients_.find(*owner);
        if (!client || !client->active_mount) return true;
        const auto& mount = *client->active_mount;
        use->target_at = std::array<double, 3>{mount.where[0], mount.where[1], mount.where[2]};
        use->target_facing_deg = mount.facing;
        asked_of = *owner;
    } else if (const auto* client = clients_.find(target); client && client->position_current) {
        const auto& at = *client->position_current;
        use->target_at = std::array<double, 3>{at[0], at[1], at[2]};
        use->target_facing_deg = client->facing_deg;
    }
    const auto holds = effects().asks(hit->requirement, character_actor(asked_of), std::chrono::steady_clock::now(),
                                      hit->name, &*use);
    if (!holds) {
        if (unasked_creature_hits_.insert(hit->id).second)
            spdlog::info("[Combat] {}'s requirement cannot be asked here, so it lands as it always did: {}",
                         hit->name, hit->requirement);
        return true;
    }
    if (!*holds)
        spdlog::info("[Combat] {}'s {} does not land on {}: {} asks {}", npc.id, swing.ability, target, hit->name,
                     hit->requirement);
    return *holds;
}


/// The effects of a creature's hit on the player it struck
/// (`creature_effects.on_hit`; round 2, stage 2.6): on a blow that hits
/// or is blocked -- a blocked Bear_Bite still bleeds (round 2, angle 2,
/// packet 4828, Flags 68) -- never on a miss, which has none (a missed
/// Rabid_Fury_Last_Hit, kill-many packet 437). Through the effect engine
/// (`EffectEngine::land_from_creature`): its effects with their own
/// durations and stacks, what it modifies and removes, its recursive
/// hits on the same player, and its EffectsAppliedToSelf on the creature
/// (`creature_effects.self`). Crowd control goes on a player only with
/// `creature_effects.cc_on_players`. `asked`: the hit's requirement was
/// asked already (`creature_hit_admits`).
///
/// Retail sends the effect item in the same packet as the confirmation
/// (Bear_Bite packet 4565, KnockBack_Heavy with Ram_Charge packet 861);
/// here it follows it, on the pawn's own channel. A projectile's landing
/// names the creature as Source too, where retail names the projectile
/// (c039's StoneTouch): this server has no projectile actor.
void GameServer::apply_creature_hit(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                        const aoc::abilities::NpcSwingLanding& landing, const std::string& target, bool asked) {
    const auto& rule = creature_ai().creature_effects;
    if (!rule.on_hit || !landing.hit_id) return;
    auto use = creature_use(npc);
    if (!use) return;
    uint64_t actor = 0;
    const auto pet_owner = aoc::world::pet_hate_owner(target);
    if (pet_owner) {
        // The Summoner's pet (`land_npc_attack_on_pet`): its own effect actor, at its own place.
        const auto* client = clients_.find(*pet_owner);
        if (!client || !client->active_pet || !(client->active_pet->pools.health > 0)) return;
        const auto& pet = *client->active_pet;
        use->target_at = std::array<double, 3>{pet.where[0], pet.where[1], pet.where[2]};
        use->target_facing_deg = pet.facing;
        actor = pet.actor.ObjectId;
    } else {
        if (const auto* client = clients_.find(target); client && client->position_current) {
            const auto& at = *client->position_current;
            use->target_at = std::array<double, 3>{at[0], at[1], at[2]};
            use->target_facing_deg = client->facing_deg;
        }
        actor = character_actor(target);
    }
    aoc::net::EffectEngine::CreatureLanding in;
    in.owner_key = use->owner_key.value_or(aoc::world::npc_owner_key(npc.actor_guid));
    in.use = &*use;
    in.actor = actor;
    in.creature = npc.actor_guid;
    in.ability = swing.ability_id;
    in.hit = landing.hit_id;
    in.requirement_passed = asked;
    in.self_effects = rule.self;
    if (!rule.cc_on_players)
        in.admits = [](const aoc::abilities::EffectRecord& record) { return record.crowd_control_id == 0; };
    effects().land_from_creature(in);
    // The hit's own knockback (bAppliesImpulse: an Elephant's tusk, the Elder
    // Dragon's tail swipe; #742), and its linked recursive hit's. A player's;
    // the pet's movement has no impulse to carry it.
    if (!pet_owner) {
        apply_creature_impulse(npc, landing.hit_id, target);
        if (landing.recursive_hit_id && landing.recursive_hit_id != landing.hit_id)
            apply_creature_impulse(npc, landing.recursive_hit_id, target);
    }
    if (const auto* hit = effect_records().hit_by_id(landing.hit_id)) {
        double radius = 0.0;
        for (const auto& vol : landing.volumes)
            if (vol.radius > radius) radius = vol.radius;
        share_creature_hit_threats(npc, *hit, radius);
    }
}


/// A self landing's hit on the creature itself (`creature_effects.self`):
/// what it applies goes on the creature's own bar, its requirement asked
/// of the creature.
void GameServer::apply_creature_hit_on_self(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                                const aoc::abilities::NpcSwingLanding& landing) {
    if (!creature_ai().creature_effects.self || !landing.hit_id) return;
    auto use = creature_use(npc);
    if (!use) return;
    uint64_t recipient = npc.actor_guid;
    std::array<double, 3> recipient_at{npc.x, npc.y, npc.z};
    const auto* hit = effect_records().hit_by_id(landing.hit_id);
    if (hit && npc.monster_definition &&
        aoc::abilities::NpcHealLandingPolicy::is_friendly_heal_hit(*hit, effect_records()) &&
        aoc::abilities::NpcHealLandingPolicy::heals_allies(*hit)) {
        constexpr double kAllyHealSearchRadiusCm = 1500.0;
        const auto source_side = creature_alignments_.side(
            npc.actor_guid, aoc::world::spawn_side(*npc.monster_definition, npc.spawn_alignments));
        double lowest_ratio = npc.max_health > 0
            ? static_cast<double>(npc.health) / static_cast<double>(npc.max_health) : 1.0;
        for (const auto& [other_actor, other] : npc_combat().nearby(npc.x, npc.y, kAllyHealSearchRadiusCm)) {
            if (other_actor == npc.actor_guid || !other.alive() || other.dummy || !other.monster_definition) continue;
            if (other.max_health <= 0 || other.health >= other.max_health) continue;
            if (!quest_spawn_actors_.same_owner(npc.actor_guid, other_actor)) continue;
            const auto other_side = creature_alignments_.side(
                other_actor, aoc::world::spawn_side(*other.monster_definition, other.spawn_alignments));
            if (!(relationship_catalog().resolve(source_side, other_side).permits(false) &
                  aoc::world::combat_action::kHelp))
                continue;
            const double ratio = static_cast<double>(other.health) / static_cast<double>(other.max_health);
            if (ratio < lowest_ratio) {
                lowest_ratio = ratio;
                recipient = other_actor;
                recipient_at = {other.x, other.y, other.z};
            }
        }
    }
    use->target_at = recipient_at;
    use->target_facing_deg = use->caster_facing_deg;
    use->target_is_source = (recipient == npc.actor_guid);
    aoc::net::EffectEngine::CreatureLanding in;
    in.owner_key = use->owner_key.value_or(aoc::world::npc_owner_key(npc.actor_guid));
    in.use = &*use;
    in.actor = recipient;
    in.creature = npc.actor_guid;
    in.ability = swing.ability_id;
    in.hit = landing.hit_id;
    in.self_effects = true;
    in.recursive = false;
    effects().land_from_creature(in);
    if (hit) {
        double radius = 0.0;
        for (const auto& vol : landing.volumes)
            if (vol.radius > radius) radius = vol.radius;
        share_creature_hit_threats(npc, *hit, radius);
    }
}


void GameServer::share_creature_threat(const aoc::world::NpcCombatant& npc, const aoc::abilities::EffectHit& hit,
                                       double radius_cm) {
    if (!hit.shares_threat()) return;
    const auto* fight = npc_aggro_.find(npc.actor_guid);
    if (!fight || fight->hate.empty()) return;
    const double link_r = npc.monster_definition && npc.monster_definition->intelligence.read
        ? npc.monster_definition->intelligence.link_radius_cm : 0.0;
    const double reach = radius_cm > 0.0 ? radius_cm : link_r;
    if (!(reach > 0.0)) return;
    const bool copy_values = hit.share_threat_values || hit.copy_hate;
    const double reach_sq = reach * reach;
    for (const auto& [ally_actor, ally] : npc_combat().nearby(npc.x, npc.y, reach, 0.0)) {
        if (ally_actor == npc.actor_guid || !ally.alive() || ally.untouchable || ally.dummy) continue;
        if (npc_leash_.leashing(ally_actor) || npc_may_harm_npc(npc, ally)) continue;
        const double dx = ally.x - npc.x, dy = ally.y - npc.y;
        if (dx * dx + dy * dy > reach_sq) continue;
        creature_add_copy_threat(npc.actor_guid, ally_actor, copy_values);
    }
}


void GameServer::share_creature_hit_threats(const aoc::world::NpcCombatant& npc, const aoc::abilities::EffectHit& hit,
                                            double landing_radius_cm) {
    if (hit.shares_threat()) share_creature_threat(npc, hit, landing_radius_cm);
    for (const auto& link : hit.recursive) {
        const auto* next = link.hit_id ? effect_records().hit_by_id(link.hit_id) : nullptr;
        if (!next && !link.hit.empty()) next = effect_records().hit(link.hit);
        if (!next || !next->shares_threat()) continue;
        double radius = landing_radius_cm;
        if (!link.targeting.empty()) {
            if (const auto* volumes = targeting_catalog().volumes_named(link.targeting, link.targeting_id)) {
                double best = 0.0;
                for (const auto& vol : *volumes)
                    if (vol.radius > best) best = vol.radius;
                if (best > 0.0) radius = best;
            }
        }
        share_creature_threat(npc, *next, radius);
    }
}


void GameServer::creature_effect_threat_share(uint64_t actor, const aoc::abilities::EffectRecord& record) {
    if (record.apply.empty()) return;
    const auto* npc = npc_combat().find(actor);
    if (!npc || !npc->alive()) return;
    for (const auto& hit_name : record.apply) {
        if (const auto* hit = effect_records().hit(hit_name))
            share_creature_hit_threats(*npc, *hit, 0.0);
    }
}


/// Settles an admitted creature field/effect hit on its actual non-player recipient.
bool GameServer::land_creature_damage(uint64_t creature, uint64_t actor, const aoc::net::EffectDamage& one,
                          HitRecords records) {
    const auto* npc = npc_combat().find(creature);
    if (!npc || !(one.coefficient > 0) || !std::isfinite(one.coefficient)) return true;
    const auto* hit = effect_records().hit_by_id(one.hit_id);
    if (!hit) return true;
    records.actor_instigator = creature;
    records.heal_flags |= one.heal_flags;
    // Native EffectDamage already includes source power and the actual recipient's defenses.
    NpcBlow native;
    native.amount = one.coefficient;
    // Only the tagged defense is read; native damage already consumed source power.
    native.school = aoc::abilities::npc_hit_school(hit->tags, 0, 0);
    native.magical = native.school.defence == aoc::abilities::NpcSchool::Magical;
    aoc::world::ReactionEvent event;
    event.hit_record = hit->id; event.hit_name = hit->name; event.tags = hit->tags;
    event.source_record = records.source; event.source_type = records.source_type;
    event.landing_ability = records.source_type == aoc::abilities::kAbilityRecordType ? records.source : 0;
    event.hit_flags = records.heal_flags;
    event.pvp_force = one.pvp_force;
    const auto source_hits = [&](double requested, float taken, bool lethal) {
        event.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(requested)}};
        event.effective_stat_mods = {{aoc::world::kHealthStat, -taken}};
        event.hit_flags = static_cast<uint8_t>(event.hit_flags.value_or(0)
            | aoc::abilities::creature_blow_flags(lethal));
        event.target_views = {effect_world_.view(actor)};
        const auto owner = aoc::world::npc_owner_key(creature);
        effects().owner_hits(owner, creature, event, {actor});
        effects().applying_hit_reactions(owner, creature, event, {actor});
        effects().settled_body_and_spirit_reactions(owner, creature, actor, event);
    };
    if (const auto owner = pet_owner_of(actor)) {
        auto* cs = clients_.find(*owner);
        const auto state = character_states_.snapshot(*owner);
        if (!cs || !cs->active_pet || !state || !pet_effects_.alive(actor)) return true;
        const bool swapped = effects().standing_effect(character_actor(*owner), kDefensiveScalingSwapEffect).has_value();
        if (one.native_damage)
            native.amount *= aoc::live_rates::factor(aoc::live_rates::Rate::DamageCreature) *
                             aoc::live_rates::world_boss_factor(aoc::live_rates::Rate::WorldBossDamage, npc->world_boss_tuned) *
                             aoc::balance::combat_factor(aoc::balance::CombatRate::CreatureDamage);
        const auto blow = one.native_damage ? native
            : npc_blow(*npc, one.coefficient, one.hit_id, *state, false, false, swapped, actor);
        land_blow_on_pet(*cs, *owner, *npc, blow.amount, records, one.hit, "its effect or field", {}, one.native_damage);
        return true;
    }
    if (const auto owner = mount_owner_of(actor)) {
        auto* cs = clients_.find(*owner);
        if (!cs || !cs->active_mount || !mount_strikable(*cs->active_mount)) return true;
        if (one.native_damage)
            native.amount *= aoc::live_rates::factor(aoc::live_rates::Rate::DamageCreature) *
                             aoc::live_rates::world_boss_factor(aoc::live_rates::Rate::WorldBossDamage, npc->world_boss_tuned) *
                             aoc::balance::combat_factor(aoc::balance::CombatRate::CreatureDamage);
        const auto blow = one.native_damage ? native
            : npc_blow(*npc, one.coefficient, one.hit_id, mount_target(*cs->active_mount),
                       false, false, false, actor);
        land_blow_on_mount(*cs, *owner, *npc, blow.amount, one.hit, "its effect or field", records, blow.magical, one.native_damage);
        return true;
    }
    auto* victim = npc_combat().mutable_find(actor);
    if (!victim) return false;
    if (!victim->attackable() || victim->dummy) return true;
    NpcAttackerSheet live_sheet;
    const auto* sheet = one.native_damage ? nullptr : npc_live_attacker_sheet(*npc, live_sheet);
    if (!one.native_damage && !sheet) return true;
    const auto blow = one.native_damage ? native
        : sheet_blow_on_npc(*sheet, npc->level, one.coefficient, one.hit_id, *victim, false);
    if (!(blow.amount > 0)) return true;
    const auto now = aoc::world::EffectClock::now();
    const bool floor = actor != creature && npc_may_harm_npc(*npc, *victim)
        && creature_ai().guards.lethal && npc_can_fight_npcs(*npc) && !npc_can_fight_npcs(*victim);
    const auto defended = aoc::net::apply_npc_effect_defenses(npc_combat(), effects(), actor, blow.amount,
                                                   floor, creature, event, now);
    const auto legacy = aoc::world::lethal_floor(blow.amount, victim->health, floor);
    const double requested = defended ? defended->computed : legacy.first;
    const auto strike = defended ? defended->strike : npc_combat().strike(actor, aoc::world::npc_blow_points(requested));
    if (!strike.hit) return true;
    const bool lethal = defended ? defended->would_kill : strike.killed;
    event.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(requested)}};
    event.effective_stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(strike.damage)}};
    event.hit_flags = static_cast<uint8_t>(event.hit_flags.value_or(0) | aoc::abilities::creature_blow_flags(lethal));
    if (!defended || !defended->incoming_notified)
        effects().owner_is_hit(aoc::world::npc_owner_key(actor), actor, event, creature);
    source_hits(requested, static_cast<float>(strike.damage), lethal);
    victim = npc_combat().mutable_find(actor);
    npc = npc_combat().find(creature);
    if (!victim || !npc) return true;
    records.heal_flags = event.hit_flags.value_or(0);
    records.requested_health = -static_cast<float>(requested);
    for (auto& [key, viewer] : clients_) {
        if (watching(viewer, *victim)) replicate_npc_health(viewer, viewer.addr, key, actor);
        if (viewer.phase < ClientState::CONNECTED || !combat_actor_reference(key, creature)) continue;
        const auto primitive = hit_target_primitive(key, actor);
        if (primitive) send_hit_confirmation(viewer, viewer.addr, key, records, *primitive,
            {victim->x, victim->y, victim->z}, -static_cast<float>(requested), -static_cast<float>(strike.damage),
            one.hit, strike.damage);
    }
    if (strike.killed) {
        effects().owner_dies(aoc::world::npc_owner_key(actor), actor, creature);
        aoc::abilities::NpcSwing origin;
        origin.ability = one.hit; origin.ability_id = event.landing_ability;
        npc_killed_by_npc(*victim, *npc, strike, origin);
    } else if (actor != creature && npc_may_harm_npc(*victim, *npc)) {
        mark_npc_in_combat(*victim, now);
        npc_fights_back(*victim, *npc, strike.damage, now);
    }
    return true;
}


/// What an effect a creature put on a player deals as it ticks
/// Native EffectDamage is already priced; only coefficient receipts use npc_damage below.
/// (`creature_effects.dots`; round 2, stage 2.7): each tick hit's
/// coefficient (`EffectEngine::fire`, read at the creature's rank) times
/// the creature's own power in the tick hit's school, PowerMult and its
/// multipliers, NPCLvPenaltyDmg and the player's mitigation in that
/// school (`npc_damage`, the blow's own arithmetic) -- with no miss, crit
/// or block roll: every retail tick carries Flags 0. A shield takes it
/// first. Confirmed under the effect (`confirm_creature_tick`). Retail's
/// pins (round 2, synth/eff_runs.txt): the Kaelan bear's bleed 0.30 of
/// the bite's own power -- 31.198 beside a 161.191 bite of 1.55 -- at +3
/// and +6 s and never +9; Generic_Bleed 0.15, 10.648 beside a 56.79
/// Rabid_Fury_LastHit of 0.8. A creature that is gone deals nothing.
void GameServer::land_creature_tick(uint64_t creature, uint64_t actor, const std::vector<aoc::net::EffectDamage>& dealt,
                        uint64_t source, uint64_t effect_record) {
    if (!creature_ai().creature_effects.dots || dealt.empty()) return;
    const auto* npc = npc_combat().find(creature);
    if (!npc) return;
    if (pet_owner_of(actor) || mount_owner_of(actor) || npc_combat().find(actor)) {
        for (const auto& one : dealt) {
            HitRecords records{effect_record ? aoc::stats::kEffectType : aoc::abilities::kAbilityRecordType,
                               effect_record ? effect_record : source, one.hit_id, one.damage_id};
            if (one.confirmation_source) {
                records.source_type = one.confirmation_source->type;
                records.source = one.confirmation_source->record;
                records.predicted = one.confirmation_source->predicted_autonomous;
                records.predicted_simulated = one.confirmation_source->predicted_simulated;
            }
            land_creature_damage(creature, actor, one, records);
        }
        return;
    }
    const auto character = character_effects_.character_of(actor);
    if (!npc || !character) {
        spdlog::debug("[Combat] A tick from creature {:#x} on actor {:#x} lands nowhere: {}", creature, actor,
                      npc ? "not a character" : "the creature is gone");
        return;
    }
    const auto key = caster_of(*character);
    auto* const client = key ? clients_.find(*key) : nullptr;
    if (!client) return;
    auto& cs = *client;
    for (const auto& one : dealt) {
        const auto before = character_states_.snapshot(*key);
        if (!before || before->dead || cs.player_death.shown_dead()) break;
        if (cs.invulnerable) {
            spdlog::info("[Combat] {}'s {} on {} dropped under !god", npc->id, one.hit, before->identity.name);
            continue;
        }
        aoc::abilities::NpcSwingLanding tick;
        tick.hit_id = one.hit_id;
        tick.damage_id = one.damage_id;
        tick.coefficient = one.coefficient;
        NpcBlow native;
        native.amount = one.coefficient * aoc::live_rates::factor(aoc::live_rates::Rate::DamageCreature) *
                        aoc::live_rates::world_boss_factor(aoc::live_rates::Rate::WorldBossDamage, npc->world_boss_tuned) *
                        aoc::balance::combat_factor(aoc::balance::CombatRate::CreatureDamage);
        if (const auto* hit = effect_records().hit_by_id(one.hit_id))
            native.school = aoc::abilities::npc_hit_school(hit->tags, 0, 0);
        const auto blow = one.native_damage ? native
            : npc_damage(*npc, tick, *before, false, 0, false, false, actor);
        if (!(blow.amount > 0) || !std::isfinite(blow.amount)) {
            spdlog::debug("[Combat] {}'s {} on {} comes to nothing", npc->id, one.hit, before->identity.name);
            continue;
        }
        const double amount = creature_ai().damage.fractional
                                  ? blow.amount
                                  : std::max(1.0, static_cast<double>(std::lround(blow.amount)));
        // The tick as the struck player's reactions read it, but for its
        // stat mod and flags (filled in below): a redirect's Tank reacts to
        // its own share with it (`process_damage_redirects`).
        aoc::world::ReactionEvent event;
        event.hit_record = one.hit_id;
        event.source_record = effect_record ? effect_record : source;
        event.source_type = effect_record ? aoc::stats::kEffectType : aoc::abilities::kAbilityRecordType;
        if (one.confirmation_source) {
            event.source_record = one.confirmation_source->record;
            event.source_type = one.confirmation_source->type;
        }
        event.hit_flags = one.heal_flags;
        event.pvp_force = one.pvp_force;
        if (const auto* record = effect_records().hit_by_id(one.hit_id)) {
            event.tags = record->tags;
            event.hit_name = record->name;
        }
        const auto redirected = process_damage_redirects(*key, *before, amount, event, creature);
        const double net_amount = redirected.amount;
        // Read current Health after redirect reactions, as for a direct swing.
        const auto health_before = redirected.health;
        const auto shield_before = character_states_.temporary_health(before->identity.id);
        character_states_.record_health_hit(before->identity.id, -static_cast<float>(net_amount));
        character_states_.damage(before->identity.id, static_cast<float>(net_amount), health_floor(*key));
        const auto after = character_states_.snapshot(*key);
        const auto absorbed = std::max(0.0f, shield_before - character_states_.temporary_health(before->identity.id));
        const auto taken = after ? health_before - after->health.current : 0.0f;
        const bool lethal = after && after->dead;
        // As a blow's (`land_npc_attack`): Lethal for what would have
        // killed, held up by an unkillable effect or not (bug #15).
        const bool would_kill =
            aoc::abilities::blow_would_kill(static_cast<float>(net_amount), absorbed, health_before);
        if (would_kill && after && !after->dead)
            spdlog::info("[Combat] {} is held at {:.0f} by an unkillable effect: {}'s {} would have killed",
                         before->identity.name, after->health.current, npc->id, one.hit);
        spdlog::info("[Combat] {}'s {} ticks on {} for {:.3f} ({:.2f} of its {} power, {:.0f} absorbed, {:.3f} off"
                     " health, {:.1f} left)", npc->id, one.hit, before->identity.name, net_amount, one.coefficient,
                     aoc::abilities::school_name(blow.school.power), absorbed, taken,
                     after ? after->health.current : 0.0f);
        note_blow(before->identity.name, absorbed, taken, event_name_of(npc->id), one.hit);
        confirm_creature_tick(cs, *key, *npc, effect_record ? effect_record : source, effect_record != 0, one,
                              net_amount, taken, lethal);
        interrupt_gathering_on_blow(cs, cs.addr, *key, "was hit");
        if (after) {
            event.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(net_amount)}};
            event.effective_stat_mods = {{aoc::world::kHealthStat, -taken}};
            // Legacy ticks roll nothing; native receipts retain their authored critical result.
            event.hit_flags = static_cast<uint8_t>(one.heal_flags
                | aoc::abilities::player_blow_flags({}, false, would_kill));
            const auto branch = reflect_hit_branch(cs, cs.addr, *key, event, creature);
            effects().owner_is_hit(*key, actor, event, creature);
            if (branch) end_held_effect_windows(cs, *key, branch);
            const auto owner = aoc::world::npc_owner_key(creature);
            effects().owner_hits(owner, creature, event, {actor});
            effects().applying_hit_reactions(owner, creature, event, {actor});
        }
        replicate_character_state(cs, cs.addr, *key);
        replicate_shields(cs, cs.addr, *key);
        if (lethal) {
            spdlog::info("[Combat] {} is brought down by {}'s {}", before->identity.name, npc->id, one.hit);
            if (telemetry_.on(aoc::telemetry::Family::Combat)) telemetry_death_by(*key, creature);
            effects().owner_dies(*key, actor, creature);
        }
    }
}


/// A creature's tick confirmed to the player it struck, as retail
/// confirms Bear_Bite's bleed (round 2, angle 2, packet 4753):
/// SourceRecordType the effect type (3377240744094973029) and the
/// effect's own record, the tick hit and its damage magnitude,
/// Instigator the creature, Source and the struck component the player's
/// own pawn, no roll flag. An effect's `apply` hit that deals at once
/// names the ability instead (`by_effect` false).
void GameServer::confirm_creature_tick(ClientState& cs, const std::string& client_key, const aoc::world::NpcCombatant& npc,
                           uint64_t source_record, bool by_effect, const aoc::net::EffectDamage& one,
                           double computed, double taken, bool lethal) {
    namespace emit = aoc::protocol::emit;
    emit::HitInstance instance;
    instance.instance =
        emit::HitConfirmationCodec::instance_id(static_cast<uint32_t>(++hit_instance_counter_));
    instance.source_type = by_effect ? aoc::stats::kEffectType : emit::AbilityComponentCodec::kAbilityTypeId;
    instance.source_record = source_record;
    if (one.confirmation_source) {
        instance.source_type = one.confirmation_source->type;
        instance.source_record = one.confirmation_source->record;
        instance.unnamed_first = one.confirmation_source->predicted_autonomous;
        instance.unnamed_second = one.confirmation_source->predicted_simulated;
    }
    if (one.pvp_force.has_value()) instance.pvp_force = *one.pvp_force;
    instance.target.flags = one.heal_flags;
    instance.hit_record = one.hit_id;
    instance.instigator = {npc.actor_guid, npc.server_id, npc.randomizer};
    const auto pawn = player_guid(allocate_player_block(client_key).pawn);
    instance.source = pawn;
    instance.target.component = pawn;
    if (cs.position_current) {
        const auto& at = *cs.position_current;
        instance.target.x_cm = at[0];
        instance.target.y_cm = at[1];
        instance.target.z_cm = at[2];
    }
    aoc::abilities::npc_hit_target(instance.target, aoc::abilities::NpcHitRoll{}, lethal, one.damage_id, computed,
                                   taken);
    try {
        const auto payload = emit::HitConfirmationCodec::batch(std::vector<emit::HitInstance>{instance});
        if (!send_controller_rpc(cs, cs.addr, client_key, emit::HitConfirmationCodec::kFieldIndex, payload))
            spdlog::warn("[Combat] The tick confirmation of {}'s {} could not be sent", npc.id, one.hit);
    } catch (const std::exception& ex) {
        spdlog::warn("[Combat] A creature's tick confirmation was not built: {}", ex.what());
    }
}



/// What one landing of a creature's swing takes off: retail's DamageMod
/// (abilities/npc_damage.h) over the creature's own stat sheet -- the
/// same chain and weights its health is computed from (world/npc_stats.h)
/// -- and the struck player's.
///
/// The hit's own record picks the school (`damage.school_by_element`):
/// its Element tag for both sides, a scaling override for the power's.
/// PowerMult and the other multipliers are `damage.power_mult`; the miss,
/// crit and passive block rolls `damage.rolls`, the block only when
/// `may_block` (not under Guard). Zero when the creature has no power in
/// that school, which is not the same as a hit for nothing -- the caller
/// says so and lands nothing.
///
/// The coefficient is the one this creature swings it at: the magnitude
/// asked at its own elite rank, and with a roll of this blow's own for
/// one that rolls (`NpcAttackCatalog::coefficient_at`) -- a rank-two
/// bandit captain's basic sword swing is 1.0 of its power where a rank
/// one's is 1.3, and every cyclops shaman's tree slam lands somewhere
/// between 3.9 and 4.2. A landing's own number, the one its log line and
/// its tests quote, is rank zero's and the middle of the roll.
GameServer::NpcBlow GameServer::npc_damage(const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwingLanding& landing,
                   const aoc::world::CharacterSnapshot& target, bool may_block, double target_angle_deg,
                   bool rolls, bool swap_defences, uint64_t target_actor,
                   bool target_stands_in) {
    namespace ab = aoc::abilities;
    // `target_stands_in`: `target` is not the one struck but its stand-in --
    // a pet's owner, whose sheet the pet's blow is reckoned on -- so what
    // stands on it is not the struck one's, and `GetEffectCount(GetTarget())`
    // counts nothing (#1242 review).
    const auto coefficient = ab::NpcAttackCatalog::coefficient_at(
        landing, npc.elite_rank,
        landing.rolls ? std::uniform_real_distribution<double>(0.0, 1.0)(npc_rolls_)
                      : ab::NpcAttackCatalog::kMiddleRoll,
        target_angle_deg,
        {&npc.status.effects, target_stands_in ? nullptr : &aoc::world::standing_effects(target),
         aoc::world::EffectClock::now()});
    if (!coefficient) {
        NpcBlow blow;
        blow.unread = true;
        return blow;
    }
    // The hit the damage is on: a bounce's own tags, where the blow's hit
    // fired it (`damage_hit`).
    return npc_blow(npc, *coefficient, landing.damage_hit(), target, may_block, rolls, swap_defences, target_actor);
}


/// The same blow at a coefficient already read: a creature's zone ticking
/// on a player or on the Summoner's pet (game_server_combat.cpp), and
/// `npc_damage` above. `damage_hit` names the hit whose Element tags pick
/// the school. `swap_defences`: the pet's DefensiveScalingSwap passive,
/// under which a blow meets the other school's mitigation.
GameServer::NpcBlow GameServer::npc_blow(const aoc::world::NpcCombatant& npc, double coefficient, uint64_t damage_hit,
                 const aoc::world::CharacterSnapshot& target, bool may_block, bool rolls,
                 bool swap_defences, uint64_t target_actor) {
    namespace ab = aoc::abilities;
    NpcBlow blow;
    ensure_stat_design();
    if (!stat_design_) return blow;
    const auto source = creature_use(npc);
    NpcAttackerSheet live_sheet;
    const auto* sheet = npc_live_attacker_sheet(npc, live_sheet, source ? &*source : nullptr);
    if (!sheet) return blow;
    const auto& rule = creature_ai().damage;
    if (rule.school_by_element) {
        const auto* hit = effect_records().hit_by_id(damage_hit);
        static const std::vector<std::string> kNoTags;
        blow.school = ab::npc_hit_school(hit ? hit->tags : kNoTags, sheet->physical.power,
                                         sheet->magical.power);
        if (!blow.school.tagged && untagged_npc_hits_.insert(damage_hit).second)
            spdlog::info("[Combat] {}'s hit {} ({:#x}) carries neither Element.Physical nor Element.Magical:"
                         " it takes the larger of the creature's powers, as this server always has (retail"
                         " deals nothing for it)", npc.id, hit ? hit->name : std::string("?"), damage_hit);
    } else {
        // The server's old rule: the larger power, and its mitigation.
        const auto larger = sheet->magical.power >= sheet->physical.power ? ab::NpcSchool::Magical
                                                                          : ab::NpcSchool::Physical;
        blow.school.power = blow.school.defence = larger;
    }
    if (swap_defences)
        blow.school.defence = blow.school.defence == ab::NpcSchool::Magical ? ab::NpcSchool::Physical
                                                                             : ab::NpcSchool::Magical;
    auto& in = blow.inputs;
    in.coefficient = coefficient;
    in.attacker = blow.school.power == ab::NpcSchool::Magical ? sheet->magical : sheet->physical;
    in.target = ab::npc_target_stats(
        [&](std::string_view name) -> std::optional<double> {
            const auto id = stat_id_named(name);
            const auto it = std::find_if(target.sheet_stats.begin(), target.sheet_stats.end(),
                                         [&](const auto& value) { return value.stat_id == id; });
            if (!id || it == target.sheet_stats.end()) return std::nullopt;
            return static_cast<double>(it->value);
        },
        blow.school.defence);
    if (in.attacker.penetration < 1.0)
        in.target.mitigation = ab::DamageMath::contested_mitigation(
            stat_design_.get(), in.target.mitigation, std::clamp(in.attacker.penetration, 0.001, 1.0));
    in.level_penalty = npc_damage_factor(npc, target);
    in.multipliers = rule.power_mult;
    const auto taunt = source ? instigator_hit_mod_multiplier(*source, npc.actor_guid, target_actor, &target)
                             : std::nullopt;
    if (!taunt) { blow.unread = true; return blow; }
    if (in.multipliers) in.attacker.damage_mult *= *taunt;
    else in.coefficient *= *taunt;
    blow.magical = blow.school.defence == ab::NpcSchool::Magical;
    if (!(in.attacker.power > 0)) return blow;
    // A tick rolls nothing: every retail tick on a player carries Flags 0
    // (round 2, stage 2.7).
    if (rule.rolls && rolls) {
        blow.chances = ab::npc_hit_chances(in.attacker, in.target);
        blow.roll = ab::roll_npc_hit(blow.chances, may_block, npc_rolls_);
    }
    in.miss = blow.roll.miss;
    in.crit = blow.roll.crit;
    in.block = blow.roll.block;
    // The operator's live damage_creature factor (features/live_rates): every creature blow on a player (swing, tick, zone) is priced here.
    blow.amount = ab::npc_blow(in) * aoc::live_rates::factor(aoc::live_rates::Rate::DamageCreature);
    blow.amount *= aoc::live_rates::world_boss_factor(aoc::live_rates::Rate::WorldBossDamage, npc.world_boss_tuned);
    blow.amount *= aoc::balance::combat_factor(aoc::balance::CombatRate::CreatureDamage);
    return blow;
}


const GameServer::NpcAttackerSheet* GameServer::npc_attacker_sheet(const aoc::world::NpcCombatant& npc) {
    auto key = std::make_tuple(npc.archetype, static_cast<const void*>(npc.monster_definition.get()),
                               npc.level, npc.elite_rank);
    if (const auto it = npc_attacker_sheets_.find(key); it != npc_attacker_sheets_.end()) return &it->second;
    const auto* weights = npc.monster_definition ? &npc.monster_definition->weights : nullptr;
    auto sheet = npc_stats().sheet(*stat_design_, npc.archetype, static_cast<uint32_t>(npc.level),
                                   npc.elite_rank, weights, aoc::world::stat_scaling_for(npc.monster_definition));
    if (!sheet) return nullptr;
    const aoc::abilities::NpcStatRead read = [&](std::string_view name) -> std::optional<double> {
        const auto id = stat_id_named(name);
        if (!id) return std::nullopt;
        return static_cast<double>(sheet->value(id));
    };
    NpcAttackerSheet built{aoc::abilities::npc_attacker_stats(read, aoc::abilities::NpcSchool::Physical),
                           aoc::abilities::npc_attacker_stats(read, aoc::abilities::NpcSchool::Magical),
                           aoc::abilities::npc_target_stats(read, aoc::abilities::NpcSchool::Physical),
                           aoc::abilities::npc_target_stats(read, aoc::abilities::NpcSchool::Magical)};
    return &npc_attacker_sheets_.emplace(std::move(key), built).first->second;
}


const GameServer::NpcAttackerSheet* GameServer::npc_live_attacker_sheet(const aoc::world::NpcCombatant& npc,
                                                                        NpcAttackerSheet& scratch,
                                                                        const aoc::world::EffectUse* use) {
    const auto* base = npc_attacker_sheet(npc);
    if (!base) return nullptr;
    if (npc.status.effects.empty() && npc.effect_stats.empty()) return base;
    std::optional<aoc::world::EffectUse> owned;
    const auto* source = use;
    if (!source) {
        owned = creature_use(npc);
        if (owned) source = &*owned;
    }
    if (!source || !source->caster_stat) return base;
    const aoc::abilities::NpcStatRead read = [&](std::string_view name) -> std::optional<double> {
        const auto id = stat_id_named(name);
        if (!id) return std::nullopt;
        const auto value = source->caster_stat(id);
        return value ? std::optional<double>(static_cast<double>(*value)) : std::nullopt;
    };
    scratch = *base;
    scratch.physical = aoc::abilities::npc_attacker_stats(read, aoc::abilities::NpcSchool::Physical);
    scratch.magical = aoc::abilities::npc_attacker_stats(read, aoc::abilities::NpcSchool::Magical);
    return &scratch;
}


GameServer::PlayerCrit GameServer::roll_player_crit(const aoc::world::CharacterSnapshot& state,
                            const aoc::abilities::NpcTargetStats& physical_target,
                            const aoc::abilities::NpcTargetStats& magical_target,
                            aoc::abilities::DamageMath::School hit_school,
                            const aoc::abilities::EffectHit* hit, uint64_t struck_actor,
                            std::optional<std::array<double, 3>> caster_at,
                            std::optional<std::array<double, 3>> target_at,
                            uint64_t source_ability, uint64_t source_type) {
    auto use = effects().use_of(state, 1.0f, false);
    use.caster_at = caster_at;
    use.target_at = target_at;
    const auto now = aoc::world::EffectClock::now();
    const double added = hit
        ? effects().hit_mod_critical_damage(*hit, struck_actor, use, now, source_ability, source_type) : 0.0;
    const PlayerCrit plain{false, std::max(0.0, 1.0 + added)};
    // The native gate every landing passes, a field's or a tick's too (protocol-ref, docs/cleric-fixes.md): ForceRoll,
    // or an Element tag and no ForceCant.
    if (hit && hit->critical
        && !aoc::combat::healing_critical_eligible(hit->critical->force_roll, hit->critical->force_cant,
               aoc::abilities::has_tag(hit->tags, "Element.Physical")
                   || aoc::abilities::has_tag(hit->tags, "Element.Magical"))) return plain;
    const aoc::abilities::NpcStatRead read = [&](std::string_view name) -> std::optional<double> {
        const auto id = stat_id_named(name);
        if (!id) return std::nullopt;
        const auto it = std::find_if(state.sheet_stats.begin(), state.sheet_stats.end(),
                                     [&](const aoc::world::StatValue& value) { return value.stat_id == id; });
        if (it == state.sheet_stats.end() || !std::isfinite(it->value)) return std::nullopt;
        return static_cast<double>(it->value);
    };
    const bool magical = aoc::abilities::DamageMath::uses_magical(read("MagicalPower").value_or(0.0),
                                                                  read("PhysicalPower").value_or(0.0), hit_school);
    const auto school = magical ? aoc::abilities::NpcSchool::Magical : aoc::abilities::NpcSchool::Physical;
    auto attacker = aoc::abilities::npc_attacker_stats(read, school);
    if (hit) attacker.crit_chance += effects().hit_mod_critical_chance(*hit, struck_actor, use, now, source_ability, source_type)
        + effects().hit_input_critical_chance(*hit, struck_actor, use, now);
    const auto& struck = magical ? magical_target : physical_target;
    double chance = aoc::abilities::npc_hit_chances(attacker, struck).crit;
    if (hit) {
        if (const auto overwritten = effects().hit_input_critical_chance_override(*hit, struck_actor, use, now))
            chance = std::clamp(*overwritten, 0.0, 1.0);
    }
    if (!(chance > 0)) return plain;
    std::uniform_real_distribution<double> draw(0.0, 1.0);
    if (draw(player_crit_dice_) >= chance) return plain;
    return {true, std::max(0.0, attacker.crit_power + added) * struck.crit_mitigation};
}

/// The hit's own CriticalChance `InputTerms` add to the chance too (`EffectEngine::hit_input_critical_chance`):
/// Heartseeking's `GetDistanceBetween(GetInstigator(), GetTarget()) > 2000` reads `caster_at` and where the struck
/// stands, so a caller that knows the caster's position passes it.
GameServer::PlayerCrit GameServer::roll_player_crit(const aoc::world::CharacterSnapshot& state, const aoc::world::NpcCombatant& target,
                            aoc::abilities::DamageMath::School hit_school,
                            const aoc::abilities::EffectHit* hit, uint64_t struck_actor,
                            std::optional<std::array<double, 3>> caster_at,
                            uint64_t source_ability, uint64_t source_type) {
    const auto* sheet = npc_attacker_sheet(target);
    if (!sheet) return {};
    return roll_player_crit(state, sheet->physical_target, sheet->magical_target, hit_school, hit, struck_actor,
                            caster_at, std::array<double, 3>{target.x, target.y, target.z},
                            source_ability, source_type);
}

/// A player's crit on another player: the same natives (UniversalCriticalChance reads `GetStat(Target, ...)` of
/// whoever is struck, design/stat-formulas.json; CalculateDamageCritical/Mitigation protocol-ref/protocol-ref), with
/// the struck player's own CriticalAvoidance and CriticalMitigation off its sheet.
GameServer::PlayerCrit GameServer::roll_player_crit(const aoc::world::CharacterSnapshot& state, const aoc::world::CharacterSnapshot& struck,
                            aoc::abilities::DamageMath::School hit_school,
                            const aoc::abilities::EffectHit* hit, uint64_t struck_actor,
                            std::optional<std::array<double, 3>> caster_at,
                            std::optional<std::array<double, 3>> target_at,
                            uint64_t source_ability, uint64_t source_type) {
    const aoc::abilities::NpcStatRead read = [&](std::string_view name) -> std::optional<double> {
        const auto id = stat_id_named(name);
        const auto it = std::find_if(struck.sheet_stats.begin(), struck.sheet_stats.end(),
                                     [&](const aoc::world::StatValue& value) { return value.stat_id == id; });
        if (!id || it == struck.sheet_stats.end() || !std::isfinite(it->value)) return std::nullopt;
        return static_cast<double>(it->value);
    };
    return roll_player_crit(state, aoc::abilities::npc_target_stats(read, aoc::abilities::NpcSchool::Physical),
                            aoc::abilities::npc_target_stats(read, aoc::abilities::NpcSchool::Magical), hit_school,
                            hit, struck_actor, caster_at, target_at, source_ability, source_type);
}


/// A stat's id by its design name (`PhysicalCriticalChance`), resolved
/// once; zero for a name the design data does not have.
uint64_t GameServer::stat_id_named(std::string_view name) {
    if (const auto it = stat_ids_by_name_.find(name); it != stat_ids_by_name_.end()) return it->second;
    if (!stat_design_) return 0;
    const auto* definition = stat_design_->definition_named(name);
    const uint64_t id = definition ? definition->id : 0;
    if (!id) spdlog::warn("[Combat] The design data has no stat named {}; a creature's blow reads it as its base",
                          name);
    stat_ids_by_name_.emplace(std::string(name), id);
    return id;
}


/// Every term of a blow that landed, for checking against a capture:
/// retail's Value is this product to the third decimal
/// (docs/creatures-fight-back.md, "The damage formula").
void GameServer::log_npc_blow(const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                  const NpcBlow& blow) {
    const auto& in = blow.inputs;
    const auto& a = in.attacker;
    const auto school = aoc::abilities::school_name(blow.school.power);
    std::string terms = fmt::format("{:.3f} x {}Power {:.3f}", in.coefficient,
                                    blow.school.power == aoc::abilities::NpcSchool::Magical ? "Magical"
                                                                                             : "Physical",
                                    a.power);
    if (in.multipliers) {
        terms += fmt::format(" x PowerMult {:.4f}", a.power_mult);
        if (a.damage_mult != 1.0) terms += fmt::format(" x DamageMult {:.4f}", a.damage_mult);
        if (a.school_power_mult != 1.0) terms += fmt::format(" x {}PowerMult {:.4f}", school, a.school_power_mult);
        const double add = a.damage_add_mult + a.power_add_mult + a.school_power_add_mult;
        if (add != 0.0) terms += fmt::format(" x (1 + {:.4f})", add);
    }
    terms += fmt::format(" x NPCLvPenaltyDmg {:.3f} x {} mitigation {:.5f}", in.level_penalty,
                         aoc::abilities::school_name(blow.school.defence), in.target.mitigation);
    if (in.crit)
        terms += fmt::format(" x CriticalPower {:.4f} x CriticalMitigation {:.4f}", a.crit_power,
                             in.target.crit_mitigation);
    if (in.block) terms += fmt::format(" x BlockMitigation {:.4f}", in.target.block_mitigation);
    spdlog::debug("[Combat]   {}'s {}: {} = {:.3f}{}{}; miss {:.1f}%, crit {:.1f}%, block {:.1f}%", npc.id,
                  swing.ability, terms, blow.amount,
                  blow.school.swapped ? " (SwapStatScaling: the larger power)" : "",
                  blow.school.tagged ? "" : " (no Element tag: the larger power)", blow.chances.miss * 100.0,
                  blow.chances.crit * 100.0, blow.chances.block * 100.0);
}



/// `NPCLvPenaltyDmg`: `evalCurve(curve, max(instigatorLevel - targetLevel, 0))`
/// when the instigator is an NPC, and one otherwise. The curve runs 1.0,
/// 1.1, 1.2, 1.3, 1.375, 1.45 -- so a creature five levels above a player
/// deals 1.45 times what the arithmetic says, and one at or below their
/// level clamps to zero difference and changes nothing.
double GameServer::npc_damage_factor(const aoc::world::NpcCombatant& npc,
                         const aoc::world::CharacterSnapshot& target) {
    const auto* curve = stat_design_ ? stat_design_->curve(kNpcLevelPenaltyDmgCurve) : nullptr;
    if (!curve) return 1.0;
    const auto difference = std::max(0, npc.level - static_cast<int32_t>(target.identity.level));
    const auto value = curve->evaluate(static_cast<float>(difference));
    return value > 0 ? value : 1.0;
}


/// `ClientHitConfirmationsReliable` for a blow the player took.
///
/// Everything about it is the protocol observations's
/// (pcaps/Lance Bulk Pcap Feb 5, combat_npc_trigger, packet 328): the
/// instigator and the source are the creature's actor, the struck
/// component is the *player's own actor* rather than a capsule of
/// theirs, `Value` is what the arithmetic came to and `EffectiveValue`
/// what they actually lost, and the source record type is the ability's.
///
/// A shield's share is not sent on its own. It is the gap between the
/// two -- retail's tank capture, frame 5092, is -84.698 against 0.0 for a
/// blow a TempHealth shield took whole -- and `FStatModInst`'s
/// `ShieldAbsorbValue` is not on the wire at all: the bits once written
/// as one are the hit's interrupt count (hit_confirmation_codec.h).
///
/// A blow Guard blocked carries Block|ActiveBlock and `bLock` owned by
/// the player, and Guard's `General_Guard_Block_Reaction_SelfHit` rides
/// in the same parameter behind it -- two confirmations, one RPC, which
/// is frame 502 of "aoc character active BLOCK action mode damage taken"
/// to the byte (abilities/guard_block.h, test_hit_confirmation_codec).
///
/// The rolls ride in the target's flags (`abilities::npc_hit_target`):
/// Crit 1, Block 4 for a passive block, Lethal 2 on the blow that kills
/// (Crit|Lethal is Lance Bulk Pcap Feb 5 pkt 328's own flags), and a miss
/// is Miss 8 with no stat mod at all.
void GameServer::confirm_npc_hit(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                     const aoc::abilities::NpcSwingLanding& landing, const aoc::abilities::NpcHitRoll& roll,
                     bool lethal, double computed, double taken, bool guarded) {
    namespace emit = aoc::protocol::emit;
    emit::HitInstance instance;
    instance.instance = emit::HitConfirmationCodec::instance_id(
        static_cast<uint32_t>(++hit_instance_counter_));
    instance.source_type = emit::AbilityComponentCodec::kAbilityTypeId;
    instance.source_record = swing.ability_id;
    instance.hit_record = landing.hit_id;
    instance.instigator = {npc.actor_guid, npc.server_id, npc.randomizer};
    instance.source = instance.instigator;
    instance.target.component = player_guid(allocate_player_block(client_key).pawn);
    if (cs.position_current) {
        const auto& at = *cs.position_current;
        instance.target.x_cm = at[0];
        instance.target.y_cm = at[1];
        instance.target.z_cm = at[2];
    }
    aoc::abilities::npc_hit_target(instance.target, roll, lethal, landing.damage_id, computed, taken);
    // A landing that deals nothing is its hit alone, no stat mod (round
    // 2, stage 2.6; retail's Mycellette knock, c070 packet 402).
    if (!landing.deals_damage()) instance.target.stat_mods.clear();
    // A blow whose damage rides a hit its own fired in turn (ChainShock's
    // bounce): its own hit first, bare, and the bounce with the damage
    // right behind (`abilities::npc_recursive_hit`; round 2, stage 1.3).
    std::optional<emit::HitInstance> carried;
    if (landing.recursive_hit_id)
        carried = aoc::abilities::npc_recursive_hit(
            instance, landing.recursive_hit_id,
            emit::HitConfirmationCodec::instance_id(static_cast<uint32_t>(++hit_instance_counter_)));
    std::optional<emit::HitInstance> reaction;
    if (guarded) {
        const auto& records = guard_records();
        aoc::abilities::block_with_guard(instance, records);
        if (carried && records.hit_mod) carried->target.hit_mods.push_back({records.hit_mod,
                                                                           carried->target.component});
        reaction = aoc::abilities::guard_block_reaction(
            instance, records,
            emit::HitConfirmationCodec::instance_id(static_cast<uint32_t>(++hit_instance_counter_)));
    }
    std::vector<emit::HitInstance> hits{instance};
    if (carried) hits.push_back(*carried);
    if (reaction) hits.push_back(*reaction);
    // A volume landing that also reaches this rider's mount holds the
    // confirmation and sends one two-target blob after the mount lands
    // (flush_area_pair). A rider whose pair does not form, or who is
    // missed, gets the same bytes as on foot, at the flush: after this
    // landing's own effects and health sends, not before them.
    if (area_pairs_.hold_rider(client_key, hits)) return;
    // The send, the bot/warn split and the watcher rename live in one
    // function. A later fix to the creature confirmation must not have to
    // be made twice, once for a rider on foot and once for a mounted one.
    send_npc_confirmations(cs, addr, client_key, npc, std::move(hits));
}

void GameServer::arm_area_pair(const std::vector<std::string>& keys) {
    area_pairs_.arm(keys, [this](const std::string& owner) {
        const auto* rider = clients_.find(owner);
        return rider && rider->active_mount && rider->active_mount->ridden;
    });
}

void GameServer::send_npc_confirmations(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                        const aoc::world::NpcCombatant& npc,
                                        std::vector<aoc::protocol::emit::HitInstance> hits) {
    namespace emit = aoc::protocol::emit;
    if (hits.empty()) return;
    try {
        const auto payload = emit::HitConfirmationCodec::batch(hits);
        if (!send_controller_rpc(cs, addr, client_key, emit::HitConfirmationCodec::kFieldIndex, payload)) {
            // A bot whose controller RPC cannot be sent is debug on foot
            // (confirm_npc_hit). The held path is the one a mounted bot
            // takes, so it must not promote that to warn.
            if (cs.bot)
                spdlog::debug("[Combat] The hit confirmation for {}'s swing could not be sent", npc.id);
            else
                spdlog::warn("[Combat] The hit confirmation for {}'s swing could not be sent", npc.id);
        } else {
            // Same fields as the unmounted send. A zero record looks like a
            // codec fault from the client's end, and this is the path whose
            // number the mount defect is about.
            const auto* reported = &hits.front();
            for (const auto& one : hits)
                if (!one.target.stat_mods.empty()) { reported = &one; break; }
            const auto& mods = reported->target.stat_mods;
            const double computed = mods.empty() ? 0.0 : static_cast<double>(mods.front().value);
            const double taken = mods.empty() ? 0.0 : static_cast<double>(mods.front().effective);
            const bool blocked = (reported->target.flags & emit::kHitBlock) != 0;
            // A reaction is a hit that is neither the ability's own nor the
            // one carrying the damage. That is Guard's self-hit, and it is
            // what the unmounted log used to name.
            const bool reaction = std::any_of(hits.begin(), hits.end(), [&](const auto& one) {
                return &one != reported && &one != &hits.front() && one.target.stat_mods.empty();
            });
            spdlog::debug("[Combat] Hit confirmation from {} sent: {:.3f} computed, {:.3f} taken"
                          " on record {:#x} (stat {:#x}), flags {:#04x}, {} target(s){}{}",
                          npc.id, computed, taken, reported->hit_record,
                          mods.empty() ? 0 : mods.front().record, reported->target.flags,
                          1 + hits.front().additional_targets.size(),
                          reported == &hits.front()
                              ? std::string()
                              : fmt::format(", behind its own hit {:#x}", hits.front().hit_record),
                          blocked ? (reaction ? ", blocked, with Guard's reaction" : ", blocked") : "");
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Combat] A creature's hit confirmation was not built: {}", ex.what());
        return;
    }
    // Watchers were shown the rider's body, not the mount. A viewer with the
    // body open and no mount view (ensure_mount_view returns None when no
    // channel is free) must not be handed the mount capsule. They get the
    // rider target only, as today's one-target confirmation does.
    if (const auto* body = remote_players_.body_of(cs.char_id)) {
        const auto rider = player_guid(allocate_player_block(client_key).pawn);
        const auto is_rider = [&](const emit::FIntrepidNetworkGUID& guid) {
            return guid.ObjectId == rider.ObjectId && guid.ServerId == rider.ServerId &&
                   guid.Randomizer == rider.Randomizer;
        };
        auto shown = hits;
        shown.erase(std::remove_if(shown.begin(), shown.end(), [&](emit::HitInstance& hit) {
            std::optional<emit::HitTarget> rider_target;
            if (is_rider(hit.target.component))
                rider_target = hit.target;
            else {
                for (const auto& extra : hit.additional_targets)
                    if (is_rider(extra.component)) {
                        rider_target = extra;
                        break;
                    }
            }
            if (!rider_target) return true;
            rider_target->component = *body;
            for (auto& mod : rider_target->hit_mods)
                if (is_rider(mod.owner)) mod.owner = *body;
            hit.target = std::move(*rider_target);
            hit.additional_targets.clear();
            return false;
        }), shown.end());
        if (!shown.empty()) tell_hit_watchers(client_key, npc, shown, npc.id, body->ObjectId);
    }
}

void GameServer::flush_area_pair(const aoc::world::NpcCombatant& npc) {
    // What is held, with the mount attached where it belongs, is MountAreaPairs's; the send is ours.
    for (auto& pair : area_pairs_.take(npc.x, npc.y, npc.z)) {
        auto* client = clients_.find(pair.rider);
        if (!client) continue;
        if (pair.with_mount)
            spdlog::info("[NPC] {} confirms an area hit on {} and their mount", npc.id, pair.rider);
        send_npc_confirmations(*client, client->addr, pair.rider, npc, std::move(pair.hits));
    }
}

/// The records a blow Guard blocked names, resolved by name once
/// (`abilities::guard_block_records`). One the catalog does not have is
/// said once and left out: without `bLock` the blow still goes as
/// Block|ActiveBlock, the form tank frames 4864 and 4899 take, and
/// without the reaction no self-hit follows it.
const aoc::abilities::GuardBlockRecords& GameServer::guard_records() {
    if (guard_records_) return *guard_records_;
    const auto* effect = effect_records().find("General_Guard");
    guard_records_ = effect ? aoc::abilities::guard_block_records(reactions(), effect->id)
                            : aoc::abilities::GuardBlockRecords{};
    if (!guard_records_->complete())
        spdlog::warn("[Combat] Guard's block records are not all in the design data (bLock {:#x},"
                     " reaction {:#x}, self-hit {:#x}); a blocked blow goes without what is missing",
                     guard_records_->hit_mod, guard_records_->reaction, guard_records_->self_hit);
    return *guard_records_;
}

