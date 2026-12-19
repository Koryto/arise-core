#pragma once
// What is left of an NPC after it has been shot at (docs/abilities.md).
//
// The roster says where an NPC stands and how much it can take; this is the
// part that changes while players are in the world. Combatants are global to
// the server process. Bootstrap/GM still bind on ActorOpen; the world population
// registers before players connect and opens its shared state to each observer.
// Nothing about this combat state outlives the process yet.
#include "world/effect_clock_index.h"
#include "world/npc.h"
#include "world/relationships.h"
#include "world/standing_height.h"
#include "world/status_effects.h"
#include "util/random_hex.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <random>
#include <utility>
#include <cstdint>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <vector>

namespace aoc::world {

struct NpcCombatant {
    std::string id;
    std::string archetype;
    uint64_t actor_guid = 0;   // the GUID the emitter minted, what the client targets with
    uint64_t stats_guid = 0;   // its AoCStatsComponent, where the health bar reads from
    uint64_t combat_guid = 0;  // its NPCCombatInfo, where bIsDead lives
    uint64_t ability_guid = 0; // its AoCAbilityComponent, where its attack is announced
    uint64_t floating_text_guid = 0; // its FloatingText, where a damage number pops up
    uint64_t capsule_guid = 0;       // its CollisionCylinder, what a hit confirmation names
    uint32_t server_id = 0, randomizer = 0; // the rest of that component's network GUID
    uint32_t channel = 0;      // the channel its ActorOpen went out on
    uint32_t stat_array_key = 0; // the FastArray key the client holds for its stats
    uint32_t effect_array_key = 0; // the same, for CurrentEffects
    double x = 0, y = 0, z = 0;  // where it stands, from the roster
    int32_t max_health = 0;
    int32_t health = 0;
    int32_t level = 1;         // what the kill experience curve is read at
    double base_physical_mitigation_rating = 0.0;
    double base_magical_mitigation_rating = 0.0;
    int32_t elite_rank = 0;    // its star rating, what every stat is read at
    int64_t experience = 0;    // a roster override; zero means the curve decides
    int32_t respawn_seconds = 0;                 // from the roster; zero never stands up again
    double body_radius_cm = 0;                   // its capsule, what a swing must reach
    std::chrono::steady_clock::time_point died_at{}; // when the last blow landed
    // Its death swings have been cast for this death (the server's `land_npc_death_burst`; their landings fall on the
    // montage's clock after, `land_due_death_bursts`): a death is told more than once, a burst is cast once.
    // `NpcCombatWorld::respawn` clears it with the rest of the dead body's state, and a creature rerolled onto the
    // actor is a new combatant without it.
    bool death_burst_fell = false;
    // From the definition's own NPCCombatInfo (bInvulnerable/bNotTargetable):
    // a huntable creature that a hostile action must never pick, hit or anger.
    bool untouchable = false;
    // Dynamic encounter invulnerability and untargetability (Firebrand flight, Skla'Risha submerge, carried Tumok
    // totem tree). Separate from `untouchable` (permanent critters/huntables): toggled live with CombatInfoCodec.
    bool invulnerable = false;
    bool not_targetable = false;
    bool dummy = false;        // a training dummy (`NpcPlacement::dummy`)
    // A population gate holds it out of the world (monster_population.inl apply_population_gates): not alive to
    // the AI, the opens or the respawns until the gate opens again. Its health is untouched.
    bool gated = false;
    uint32_t ability_array_key = 0; // the FastArray key the client holds for its active abilities
    // Its uses, counted over the creature's life, never per fight: use i is item i+1 of ReplicatedActiveAbilities,
    // ServerInstanceId i, AnimationCounter 2i at its start and 2i+1 at its end (announce_npc_attack). A client
    // skips a montage whose item still holds the same counter, so counting again from the start each fight left a
    // re-pulled creature's swings unanimated (live 2026-10-13: goblins).
    uint32_t ability_uses = 0;
    uint32_t ability_item = 0;      // the item its last use went out as, 0 before the first
    // Typed design records already written into this creature's open on guids.components[4] (`NpcPlacement::ability_records`).
    std::vector<protocol::emit::AbilityComponentCodec::DesignRecord> open_ability_records;
    // Whether it is walking right now -- a chase, a walk home, a step back
    // -- as the movement code last told its watchers (npc_movement.inl), for
    // `IsMoving(GetTarget())`: Caltrops bite only what moves through them.
    bool moving = false;
    // The stats an effect moves, by the design data's own name -- a goblin
    // standing in lava carries `Status_Burning` and `Status_BurningDur` and
    // nothing else. Only what has been touched is here; a stat nobody has
    // moved is zero, which is what the expressions expect.
    std::map<std::string, float> effect_stats;
    EffectHolder status;                         // what is on it right now
    std::shared_ptr<const MonsterDefinition> monster_definition;
    // The alignments its spawn adds ahead of its class's (NpcPlacement::spawn_alignments): what `side_of` reads.
    std::vector<uint64_t> spawn_alignments;
    // Whether its spawn records tag it a rare spawn (NpcPlacement::rare_spawn): what its kill's experience, its node's and
    // its glint ask for beside its class's own tags (`with_rare_spawn_tag`; docs/monster-population.md, "The rare-spawn tag").
    bool rare_spawn = false;
    int32_t respawn_seconds_min = 0, respawn_seconds_max = 0;
    MobBehaviour behaviour = MobBehaviour::Data;   // NpcPlacement::behaviour
    // The grid cell `NpcCombatWorld` filed it under (`nearby`): NpcCombatWorld's own, written by nothing else.
    uint64_t grid_cell = 0;
    // Where `add` stood it (its placement), what `NpcCombatWorld::drifted` measures from. NpcCombatWorld's own.
    double placed_x = 0, placed_y = 0, placed_z = 0;
    // A world boss or a creature of one (`NpcPlacement::world_boss_tuned`): world_boss_damage prices its blows.
    bool world_boss_tuned = false;
    // Incoming strike damage multiplier (e.g. Caravan_ActiveMitigation 0.5x). Applied pre-subtraction in `strike()`,
    // bypassed by `kill()` so lethal blows and GM `!slay` never leave Zeno-immortal 1-HP bodies or corrupt `dead_`.
    double damage_taken_mult = 1.0;

    bool alive() const { return health > 0 && !gated; }
    // The height of the ground it stands on: z is its capsule's middle, a player's (no definition) is 98 above their floor.
    double floor_cm() const { return z - standing_height_of(monster_definition); }
    // Whether a hostile action may pick, hit or anger this actor: alive, not
    // permanently untouchable (critters/huntables), and not currently invulnerable
    // (Firebrand flight, Skla'Risha submerge, carried Tumok totem tree).
    // `alive()` alone still answers the health bar.
    bool attackable() const { return alive() && !untouchable && !invulnerable; }
    // Whether the actor may be targeted by players right now (`bNotTargetable`).
    bool targetable() const { return alive() && !not_targetable; }
    float stat(const std::string& name) const {
        const auto it = effect_stats.find(name);
        return it == effect_stats.end() ? 0.0f : it->second;
    }
};

/// A mob as an expression sees it: what the effect engine asks the world for
/// (`NpcCombatWorld::view`) and what `NpcEffectContext` is handed
/// (world/npc_effect_context.h). One function for both, because they were two
/// copies and the alignments had to be added to each by hand (review of
/// branch 28); a field the view gains now reaches both.
inline EffectTargetView view_of(const NpcCombatant& npc) {
    EffectTargetView view;
    view.health = static_cast<float>(npc.health);
    view.max_health = static_cast<float>(npc.max_health);
    view.level = npc.level;
    view.elite_rank = npc.elite_rank;
    view.effects = npc.status.effects;
    view.stat = [&npc](const std::string& name) { return npc.stat(name); };
    view.moving = npc.moving;
    view.creature = true;
    // Its alignments as the emitter replicates them, its spawn's, Blueprint's
    // then `Instigator` (`spawn_side`), for `HasAlignment(GetTarget(), ...)`
    // -- when it has a Blueprint at all.
    if (npc.monster_definition) {
        const auto side = spawn_side(*npc.monster_definition, npc.spawn_alignments);
        view.alignments = side.alignments;
        view.default_outgoing = side.default_outgoing;
        view.boss = ignores_crowd_control(npc.monster_definition);
    }
    return view;
}

// The result of one swing, so the caller can log it and pay out a kill.
struct NpcStrike {
    bool hit = false;
    bool killed = false;
    int32_t damage = 0;
    int32_t remaining = 0;
    // What the kill is worth: the roster's override, or zero when the game's
    // own curve decides, in which case `level` is what to read it at and
    // `archetype` is whose health the reward multiplier is measured against
    // (docs/abilities.md).
    int64_t experience = 0;
    int32_t level = 1;
    int32_t elite_rank = 0;
    std::string archetype;
    std::shared_ptr<const MonsterDefinition> monster_definition;
    // The dead creature's `NpcCombatant::rare_spawn`: the kill is paid with the rare-spawn tag its spawn gave it, which its
    // `monster_definition` does not carry.
    bool rare_spawn = false;
};

// How far from a point a body's centre may stand and still be taken in by shapes that reach `reach_cm` before the
// body is added (`AbilityReach::bound`): the body (`body_radius_cm` x `body_scale`) counts half as much again, as a
// box widens by it along each of its axes, so at a corner by up to sqrt(2) of it (`AbilityReach::contains`). Where
// the creatures' grid (`NpcCombatWorld::nearby`) and the server's hostile players (`GameServer::hostile_players_in`)
// stop looking.
inline double reach_with_body(double reach_cm, double body_radius_cm, double body_scale = 1.0) {
    return reach_cm + 1.5 * body_radius_cm * std::max(body_scale, 0.0);
}

// Whether a body standing (dx, dy) from an area's origin is past `reach_cm` (a `reach_with_body`) on the floor plane:
// the squared-distance test an area asks before its exact one, which costs a permission walk or a capsule overlap.
inline bool beyond_reach(double dx, double dy, double reach_cm) {
    return dx * dx + dy * dy > reach_cm * reach_cm;
}

class NpcCombatWorld : public IEffectWorld {
public:
    // Registers a spawned NPC. Registering the same actor twice leaves the
    // first one alone, so a re-bootstrap does not heal what a player hurt.
    void add(const NpcPlacement& placement, uint64_t actor_guid) {
        if (!actor_guid || combatants_.count(actor_guid)) return;
        auto& npc = combatants_[actor_guid];
        npc = NpcCombatant{placement.id, placement.archetype, actor_guid};
        npc.max_health = placement.health;
        npc.health = placement.health;
        npc.level = placement.level;
        npc.elite_rank = placement.elite_rank;
        npc.experience = placement.experience;
        npc.respawn_seconds = placement.respawn_seconds;
        npc.respawn_seconds_min = placement.respawn_seconds_min;
        npc.respawn_seconds_max = placement.respawn_seconds_max;
        npc.body_radius_cm = placement.body_radius_cm;
        npc.monster_definition = placement.monster_definition;
        npc.spawn_alignments = placement.spawn_alignments;
        npc.rare_spawn = placement.rare_spawn;
        npc.world_boss_tuned = placement.world_boss_tuned;
        npc.untouchable = placement.monster_definition && placement.monster_definition->untouchable;
        npc.not_targetable = placement.monster_definition && placement.monster_definition->not_targetable.value_or(false);
        npc.dummy = placement.dummy;
        npc.behaviour = placement.behaviour;
        npc.x = placement.x_cm; npc.y = placement.y_cm; npc.z = placement.z_cm;
        npc.placed_x = npc.x; npc.placed_y = npc.y; npc.placed_z = npc.z;
        max_body_radius_cm_ = std::max(max_body_radius_cm_, npc.body_radius_cm);
        npc.grid_cell = grid_cell(npc.x, npc.y);
        grid_[npc.grid_cell].emplace_back(actor_guid, &npc);
        by_id_[npc.id].insert(actor_guid);
        scan_dirty_.push_back(actor_guid);
    }

    // Erases and re-adds: stands a different creature up on an actor already
    // registered, whether that is a reroll's own point drawing another class
    // (`GameServer::reroll_population_actor`) or a harvested actor coming
    // back. `add` alone is a no-op for an actor already registered -- right
    // for a re-bootstrap, which must not heal what a player hurt, and wrong
    // here: the corpse stayed the old class and stood back up as it
    // (docs/open-defects.md). Everything `add` sets is the new creature's --
    // class, level, rank, reward, respawn timing, body, definition, and its
    // own health, full -- and nothing of the old one is kept: not its
    // wounds, its effects or its wire bindings, which the caller binds
    // again.
    void replace(const NpcPlacement& placement, uint64_t actor_guid) {
        forget(actor_guid);
        add(placement, actor_guid);
    }

    // Takes a combatant off the board for good: a GM's `!despawn` or `!clear`, which the
    // game itself never asks for and which must not look like one it does --
    // no kill, no expiry, nothing an effect's own end-of-life list sees fire.
    // The whole entry goes at once, its status effects with it, so nothing
    // later reaps them through `expired()` and fires a removal-reason list
    // for them (world/status_effects.h, `RemovalReason`). False for an actor
    // never registered, so the caller knows there was nothing here to take
    // down.
    bool forget(uint64_t actor_guid) {
        affected_.erase(actor_guid);
        effect_clock_.remove(actor_guid);
        dead_.erase(actor_guid);
        hurt_.erase(actor_guid);
        drifted_.erase(actor_guid);
        const auto it = combatants_.find(actor_guid);
        if (it == combatants_.end()) return false;
        grid_erase(actor_guid, it->second.grid_cell);
        if (const auto ids = by_id_.find(it->second.id); ids != by_id_.end()) {
            ids->second.erase(actor_guid);
            if (ids->second.empty()) by_id_.erase(ids);
        }
        if (const auto capsule = by_capsule_.find(it->second.capsule_guid); capsule != by_capsule_.end() && capsule->second == actor_guid)
            by_capsule_.erase(capsule);
        combatants_.erase(it);
        return true;
    }

    // Where its health is replicated, learned when the actor was opened. A
    // respawn keeps the health it had: only the wire details are refreshed.
    // The ability component has no default: a call site that forgets it
    // should not compile into a creature with nothing to swing from.
    void bind(uint64_t actor_guid, uint64_t stats_guid, uint64_t combat_guid, uint64_t floating_text_guid,
              uint64_t capsule_guid, uint32_t server_id, uint32_t randomizer, uint32_t channel,
              uint64_t ability_guid) {
        const auto it = combatants_.find(actor_guid);
        if (it == combatants_.end()) return;
        it->second.stats_guid = stats_guid;
        it->second.combat_guid = combat_guid;
        it->second.ability_guid = ability_guid;
        if (ability_guid) scan_dirty_.push_back(actor_guid);
        it->second.floating_text_guid = floating_text_guid;
        if (it->second.capsule_guid != capsule_guid) {
            if (const auto old = by_capsule_.find(it->second.capsule_guid); old != by_capsule_.end() && old->second == actor_guid)
                by_capsule_.erase(old);
            if (capsule_guid) by_capsule_[capsule_guid] = actor_guid;
        }
        it->second.capsule_guid = capsule_guid;
        it->second.server_id = server_id;
        it->second.randomizer = randomizer;
        it->second.channel = channel;
    }
    NpcCombatant* mutable_find(uint64_t actor_guid) {
        const auto it = combatants_.find(actor_guid);
        return it == combatants_.end() ? nullptr : &it->second;
    }

    // Every NPC still standing, for an ability that hits an area rather than
    // one actor.
    const std::map<uint64_t, NpcCombatant>& all() const { return combatants_; }

    // The creatures near (x, y): every one whose centre is within `reach_cm` plus its own body
    // (`body_radius_cm` x `body_scale`), and some more from the same grid cells -- a superset, which the caller
    // narrows with the same exact test it ran over `all()`. In actor order, the order `all()` walks them in, so a
    // caller moved from `all()` meets the same creatures in the same order.
    //
    // Why: `all()` is ~41,000 creatures in a std::map of 344-byte nodes, 3.8-5.2 ms a walk with a cold cache
    // (docs/monster-ai-cost-results.md, "Area hits"), and a swing, a projectile and every standing zone each walked
    // it under `client_mu_`. A 50 m grid answers the same question from the few cells around the point.
    //
    // Kept exact by `moved`, which everything that writes a creature's x or y calls afterwards; `reindex` is the
    // backstop for a writer that forgets.
    // (Not `near`: windows.h defines that away.)
    // Zero-allocation spatial visit over every creature in the grid cells covering `reach_cm`
    // (plus `body_radius_cm` x `body_scale`). Unordered; callers that sort/dedup downstream
    // (e.g. `npc_scan_candidates`) avoid both vector allocations and actor-order sorting.
    template <typename Fn>
    void for_each_nearby(double x, double y, double reach_cm, double body_scale, Fn&& fn) const {
        const double within = reach_with_body(reach_cm, max_body_radius_cm_, body_scale);
        if (!(within >= 0 && within < kGridCellCm * kGridMaxSpan) || !std::isfinite(x) || !std::isfinite(y)) {
            for (const auto& [actor, npc] : combatants_) fn(actor, npc);
            return;
        }
        const auto span = static_cast<int64_t>(std::ceil(within / kGridCellCm));
        const auto cx = static_cast<int64_t>(std::floor(x / kGridCellCm));
        const auto cy = static_cast<int64_t>(std::floor(y / kGridCellCm));
        for (int64_t dx = -span; dx <= span; ++dx)
            for (int64_t dy = -span; dy <= span; ++dy)
                if (const auto cell = grid_.find(cell_key(cx + dx, cy + dy)); cell != grid_.end())
                    for (const auto& [actor, ptr] : cell->second) fn(actor, *ptr);
    }

    std::vector<std::pair<uint64_t, const NpcCombatant&>> nearby(double x, double y, double reach_cm,
                                                                 double body_scale = 1.0) const {
        std::vector<std::pair<uint64_t, const NpcCombatant&>> out;
        // The widest body any creature has, counted the way a box's corner takes it in (`reach_with_body`).
        const double within = reach_with_body(reach_cm, max_body_radius_cm_, body_scale);
        // A reach the grid cannot answer cheaply (or no number at all): the whole world, as before.
        if (!(within >= 0 && within < kGridCellCm * kGridMaxSpan) || !std::isfinite(x) || !std::isfinite(y)) {
            out.reserve(combatants_.size());
            for (const auto& [actor, npc] : combatants_) out.emplace_back(actor, npc);
            return out;
        }
        const auto span = static_cast<int64_t>(std::ceil(within / kGridCellCm));
        const auto cx = static_cast<int64_t>(std::floor(x / kGridCellCm));
        const auto cy = static_cast<int64_t>(std::floor(y / kGridCellCm));
        std::vector<std::pair<uint64_t, const NpcCombatant*>> actors;
        for (int64_t dx = -span; dx <= span; ++dx)
            for (int64_t dy = -span; dy <= span; ++dy)
                if (const auto cell = grid_.find(cell_key(cx + dx, cy + dy)); cell != grid_.end())
                    actors.insert(actors.end(), cell->second.begin(), cell->second.end());
        std::sort(actors.begin(), actors.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });
        out.reserve(actors.size());
        for (const auto& [actor, ptr] : actors) out.emplace_back(actor, *ptr);
        return out;
    }

    // Files `actor_guid` under the cell its x and y now say: called by whatever has just written them.
    void moved(uint64_t actor_guid) {
        const auto it = combatants_.find(actor_guid);
        if (it == combatants_.end()) return;
        refile(it->second);
        note_drift(it->second);
    }

    // How far a creature may stand from where `add` placed it -- in x, y and z together -- before it counts as
    // `drifted`. Wide enough for the usual ground snap (`collision.spawn_search_cm`, 10 m) plus a wander
    // (`AmbientPlan::radius_max_cm`, 6 m by default), so a creature at rest or wandering stays out of the list.
    static constexpr double kDriftCm = 2000.0;
    // The creatures farther than `kDriftCm` from where `add` placed them: a chase, a walk home, a patrol, a teleport.
    // Every other one is known to stand within `kDriftCm` of its placement without looking it up -- what lets the
    // population's relevancy pass test placements and only these by where they stand (monster_population.cpp,
    // `population_open_candidates`). Kept by `moved` and `reindex`, as the grid is.
    bool drifted(uint64_t actor_guid) const { return drifted_.count(actor_guid) > 0; }
    const std::unordered_set<uint64_t>& drifted() const { return drifted_; }

    // Every creature filed again from where it stands, and `visit(actor, npc)`ed on the way (the one walk a
    // caller that needs one anyway shares). Returns how many were out of place -- a writer of x or y that did not
    // call `moved` -- and the first of them in `first` (0 when none).
    template <typename Visit>
    size_t reindex(uint64_t& first, Visit visit) {
        size_t stray = 0;
        first = 0;
        for (auto& [actor, npc] : combatants_) {
            if (refile(npc) && !stray++) first = actor;
            note_drift(npc);
            visit(actor, static_cast<const NpcCombatant&>(npc));
        }
        return stray;
    }

    // Actors added or bound since the last scan-grid pass, drained so `ensure_npc_scan_grid` can update
    // `max_reach_cm` and `fighter_candidates` incrementally without walking all ~79k combatants every 2 s.
    std::vector<uint64_t> take_scan_dirty() { return std::exchange(scan_dirty_, {}); }

    // Incremental slice of `reindex`: checks at most `budget` combatants starting at `cursor` (wrapping to 0 at end)
    // so the stray-writer backstop runs continuously without stalling the combat thread over all ~79k creatures at once.
    template <typename Visit>
    size_t reindex_slice(uint64_t& cursor, size_t budget, uint64_t& first, Visit visit) {
        size_t stray = 0;
        first = 0;
        if (combatants_.empty() || budget == 0) return 0;
        auto it = cursor ? combatants_.lower_bound(cursor) : combatants_.begin();
        size_t visited = 0;
        while (it != combatants_.end() && visited < budget) {
            auto& [actor, npc] = *it;
            if (refile(npc) && !stray++) first = actor;
            note_drift(npc);
            visit(actor, static_cast<const NpcCombatant&>(npc));
            ++it;
            ++visited;
        }
        cursor = (it == combatants_.end()) ? 0 : it->first;
        return stray;
    }

    // The creature registered under a placement id ("gm-3", a population id):
    // a creature's lingering zone names its owner by id. Through `by_id_`, not
    // a walk of all ~41 000 combatants: show_lingering_zones asks once per
    // connection and zone on every combat pass (3.8-5.2 ms a walk,
    // docs/monster-ai-cost-results.md). Of several actors under one id, the
    // lowest, as the walk of `combatants_` found first.
    const NpcCombatant* find_id(const std::string& id) const {
        const auto ids = by_id_.find(id);
        if (ids == by_id_.end() || ids->second.empty()) return nullptr;
        return &combatants_.at(*ids->second.begin());
    }
    /// Mutable O(1) lookup by placement id (`by_id_`), matching `find_id`.
    NpcCombatant* mutable_find_id(const std::string& id) {
        const auto ids = by_id_.find(id);
        if (ids == by_id_.end() || ids->second.empty()) return nullptr;
        return &combatants_.at(*ids->second.begin());
    }
    const NpcCombatant* find(uint64_t actor_guid) const {
        const auto it = combatants_.find(actor_guid);
        return it == combatants_.end() ? nullptr : &it->second;
    }
    /// The combatant whose actor or CollisionCylinder (`bind`'s capsule) has this object id: what a client's target names.
    const NpcCombatant* find_by_object(uint64_t object_id) const {
        if (const auto* npc = find(object_id)) return npc;
        const auto it = by_capsule_.find(object_id);
        return it == by_capsule_.end() ? nullptr : find(it->second);
    }
    size_t size() const { return combatants_.size(); }

    /// Scales incoming `strike()` damage on `actor_guid` (default 1.0). Bypassed by `kill()`.
    void set_damage_taken_mult(uint64_t actor_guid, double mult) {
        if (auto it = combatants_.find(actor_guid); it != combatants_.end())
            it->second.damage_taken_mult = (std::isfinite(mult) && mult >= 0.0) ? std::min(mult, 10.0) : 1.0;
    }

    /// Updates dynamic encounter invulnerability and untargetability (Firebrand flight, Skla'Risha submerge,
    /// carried/planted Tumok totem tree). Keeps `untouchable` separate for permanent critters/huntables.
    void set_targetability(uint64_t actor_guid, bool invulnerable, bool not_targetable) {
        if (auto it = combatants_.find(actor_guid); it != combatants_.end()) {
            it->second.invulnerable = invulnerable;
            it->second.not_targetable = not_targetable;
        }
    }

    // Applies damage. A swing at an unknown actor, at a corpse, or for a
    // nonpositive amount is not a hit and changes nothing.
    NpcStrike strike(uint64_t actor_guid, int32_t amount) {
        NpcStrike result;
        if (amount <= 0) return result;
        const auto it = combatants_.find(actor_guid);
        if (it == combatants_.end() || !it->second.attackable()) return result;
        auto& npc = it->second;
        if (npc.damage_taken_mult != 1.0) {
            if (!(npc.damage_taken_mult > 0.0)) return result;
            amount = std::max<int32_t>(1, static_cast<int32_t>(std::lround(static_cast<double>(amount) * npc.damage_taken_mult)));
        }
        result.hit = true;
        result.damage = std::min(amount, npc.health);
        npc.health -= result.damage;
        if (result.damage > 0) hurt_.insert(actor_guid);
        result.remaining = npc.health;
        result.killed = !npc.alive();
        if (result.killed) {
            result.experience = npc.experience;
            result.level = npc.level;
            result.elite_rank = npc.elite_rank;
            result.archetype = npc.archetype;
            result.monster_definition = npc.monster_definition;
            result.rare_spawn = npc.rare_spawn;
            mark_dead(npc);
        }
        return result;
    }

    // Puts a combatant down outright, sharing `strike`'s own death
    // bookkeeping. Unlike `strike`, this works on an untouchable actor --
    // the harvest takes a huntable creature's health without a swing ever
    // landing on it. Returns false for an unknown or already-dead actor.
    bool kill(uint64_t actor_guid) {
        const auto it = combatants_.find(actor_guid);
        if (it == combatants_.end() || !it->second.alive()) return false;
        it->second.health = 0;
        mark_dead(it->second);
        return true;
    }

    // Moves one of the stats an effect keeps, and hands back what it now is.
    //
    // Additive, because that is what the records are: the two magnitudes that
    // wind a burn down carry `-1` and `- burn / Max(burnd,1.0)`, which are
    // amounts to add and make no sense as values to set.
    //
    // The bounds are the stat definition's own `value_min` and `value_max`,
    // passed in because the world does not read design data. They are not
    // decoration: `Status_BurningDur` is capped at 24, which is the game's
    // own "Lasts 8 seconds or up to 24 seconds based on total applied burn",
    // and without the cap a field's burn timer climbed for ever. A bound left
    // empty is a stat the design data does not bound.
    float move_stat(uint64_t actor_guid, const std::string& stat, float by,
                    std::optional<float> low = std::nullopt,
                    std::optional<float> high = std::nullopt) override {
        const auto it = combatants_.find(actor_guid);
        if (it == combatants_.end() || stat.empty()) return 0.0f;
        auto& value = it->second.effect_stats[stat];
        value += by;
        // Zero is the floor when the definition gives none, which is what
        // every stat an effect moves happens to carry anyway: a stat nobody
        // has applied is zero, and removing more than was applied is not a
        // negative amount of it.
        value = std::max(low.value_or(0.0f), value);
        if (high) value = std::min(*high, value);
        return value;
    }

    static bool needs_effect_tick(const StatusEffect& effect) {
        return effect.expires.time_since_epoch().count() != 0 || effect.tick_seconds > 0.0 || effect.removed;
    }

    /// Puts an effect on by its stacking rule (`EffectHolder::hold`).
    /// Nothing if nothing went on: an unknown actor, a corpse, a nameless
    /// effect.
    /// Updates a creature's population-gate visibility and keeps its effect wake clock synchronized.
    void set_gated(uint64_t actor_guid, bool gated) {
        const auto it = combatants_.find(actor_guid);
        if (it == combatants_.end()) return;
        it->second.gated = gated;
        if (!it->second.alive() && !it->second.status.effects.empty())
            affected_.insert(actor_guid);
        sync_effect_clock(actor_guid, it->second);
    }

    HoldResult hold_effect(uint64_t actor_guid, StatusEffect effect, const StackOrder& order = {}) override {
        const auto it = combatants_.find(actor_guid);
        // Temporary encounter `invulnerable` (Firebrand flight, Skla'Risha submerge) still permits self-effects
        // and effect removals; hostile player effects are gated by `attackable()` in combat dispatch.
        if (it == combatants_.end() || !it->second.alive() || it->second.untouchable) return {};
        const bool active = needs_effect_tick(effect);
        auto held = it->second.status.hold(std::move(effect), order);
        if (active) affected_.insert(actor_guid);
        sync_effect_clock(actor_guid, it->second);
        return held;
    }

    // Every effect whose duration has run out, taken off and handed back so
    // the caller can fire what the record says happens when it expires. A
    // corpse's all come off (`EffectHolder::reap`).
    std::vector<std::pair<uint64_t, StatusEffect>> expired(std::chrono::steady_clock::time_point now) override {
        std::vector<std::pair<uint64_t, StatusEffect>> out;
        if (indexed_) {
            if (!effect_clock_.has_due_expiry(now)) return out;
            for (const uint64_t guid : effect_clock_.pop_due_expiries(now)) {
                const auto it = combatants_.find(guid);
                if (it == combatants_.end()) { affected_.erase(guid); continue; }
                auto& npc = it->second;
                for (auto& effect : npc.status.reap(now, npc.alive())) out.emplace_back(guid, std::move(effect));
                const bool keep = !npc.alive()
                    ? !npc.status.effects.empty()
                    : std::any_of(npc.status.effects.begin(), npc.status.effects.end(), needs_effect_tick);
                if (!keep) affected_.erase(guid);
                sync_effect_clock(guid, npc);
            }
            return out;
        }
        for (auto& [guid, npc] : combatants_) {
            auto reaped = npc.status.reap(now, npc.alive());
            if (!reaped.empty()) {
                sync_effect_clock(guid, npc);
                for (auto& effect : reaped) out.emplace_back(guid, std::move(effect));
            }
        }
        return out;
    }

    // Every effect whose own clock has come round, with that clock advanced
    // (`EffectHolder::due`).
    std::vector<std::pair<uint64_t, StatusEffect>> due_ticks(std::chrono::steady_clock::time_point now) override {
        std::vector<std::pair<uint64_t, StatusEffect>> due;
        if (indexed_) {
            if (!effect_clock_.has_due_tick(now)) return due;
            for (const uint64_t guid : effect_clock_.pop_due_ticks(now)) {
                const auto it = combatants_.find(guid);
                if (it == combatants_.end()) continue;
                auto& npc = it->second;
                if (!npc.alive()) { sync_effect_clock(guid, npc); continue; }
                for (auto& effect : npc.status.due(now)) due.emplace_back(guid, std::move(effect));
                sync_effect_clock(guid, npc);
            }
            return due;
        }
        for (auto& [guid, npc] : combatants_) {
            if (!npc.alive()) continue;
            auto ticked = npc.status.due(now);
            if (!ticked.empty()) {
                sync_effect_clock(guid, npc);
                for (auto& effect : ticked) due.emplace_back(guid, std::move(effect));
            }
        }
        return due;
    }

    /// The combatant as an effect's expression sees it (`IEffectWorld`).
    std::optional<EffectTargetView> view(uint64_t actor_guid) const override {
        const auto it = combatants_.find(actor_guid);
        if (it == combatants_.end()) return std::nullopt;
        return view_of(it->second);
    }
    bool has(uint64_t actor_guid) const override { return combatants_.contains(actor_guid); }

    /// Heals a living combatant by an amount, up to its maximum, and hands
    /// back what it restored -- zero for a corpse, an unknown actor or a
    /// nonpositive amount. What a bandit healer's Mending does to the
    /// bandit beside it.
    float restore(uint64_t actor_guid, float amount) override {
        const auto it = combatants_.find(actor_guid);
        if (it == combatants_.end() || !it->second.alive() || !(amount > 0)) return 0;
        auto& npc = it->second;
        const auto restored = std::min(static_cast<int32_t>(std::lround(amount)), npc.max_health - npc.health);
        npc.health += restored;
        return static_cast<float>(restored);
    }
    // Named `alive` for `IEffectWorld`: an untouchable actor is never a legal
    // effect host, whereas a temporarily invulnerable boss (flight/submerge)
    // still runs its own effect expirations and self-buffs.
    bool alive(uint64_t actor_guid) const override {
        const auto* npc = find(actor_guid);
        return npc && npc->alive() && !npc->untouchable;
    }

    // Every corpse whose time is up. A respawn_seconds of zero means the
    // roster wants that one to stay down, which is how a one-off encounter or
    // a quest target is expressed.
    std::vector<uint64_t> due_to_respawn(std::chrono::steady_clock::time_point now) const {
        std::vector<uint64_t> due;
        const auto ask = [&](uint64_t guid, const NpcCombatant& npc) {
            if (npc.alive() || npc.respawn_seconds <= 0 || npc.died_at.time_since_epoch().count() == 0) return;
            if (now - npc.died_at >= std::chrono::seconds(npc.respawn_seconds)) due.push_back(guid);
        };
        if (indexed_) {
            for (const auto guid : dead_)
                if (const auto it = combatants_.find(guid); it != combatants_.end()) ask(guid, it->second);
            return due;
        }
        for (const auto& [guid, npc] : combatants_) ask(guid, npc);
        return due;
    }

    // Puts one back on its feet at full health. Returns false if it was never
    // registered or never died, so the caller does not announce a respawn that
    // did not happen.
    bool respawn(uint64_t actor_guid) {
        const auto it = combatants_.find(actor_guid);
        if (it == combatants_.end() || it->second.alive()) return false;
        it->second.health = it->second.max_health;
        it->second.died_at = {};
        it->second.death_burst_fell = false;
        it->second.invulnerable = false;
        it->second.not_targetable =
            it->second.monster_definition && it->second.monster_definition->not_targetable.value_or(false);
        it->second.status.effects.clear();
        it->second.effect_stats.clear();
        affected_.erase(actor_guid);
        effect_clock_.remove(actor_guid);
        dead_.erase(actor_guid);
        return true;
    }

    // Every death since the last call, in the order they happened, and the
    // journal emptied: what `strike` and `kill` -- the only two ways a
    // combatant dies -- marked dead, whoever or whatever dealt it (a blow, a
    // field, an effect's tick, a pet, a harvest, a GM). The population's
    // slots read it every combat pass (round 2, stage 4: a respawn's clock
    // starts at the death, whatever route it came by), and the server drains
    // it every pass whether or not anything reads it, so it never grows.
    std::vector<uint64_t> take_deaths() { return std::exchange(deaths_, {}); }

    // Keeps a corpse from standing back up on its own actor: `due_to_respawn`
    // passes it by from now on. A population creature whose successor is a
    // new actor (round 2, stage 4) lies here only until its corpse goes.
    void never_respawn(uint64_t actor_guid) {
        const auto it = combatants_.find(actor_guid);
        if (it == combatants_.end()) return;
        it->second.respawn_seconds = 0;
        it->second.respawn_seconds_min = it->second.respawn_seconds_max = 0;
    }

    /// The idle index (config/combat.json `idle_index`, docs/monster-ai-cost-results.md): `expired`, `due_ticks` and
    /// `due_to_respawn` walk only the creatures holding an effect and the dead ones, kept as they change here, instead
    /// of every creature in the world every tick. The same answers in the same actor order either way: nothing puts an
    /// effect on but `hold_effect` (a take-off is a hold of an ended entry) and nothing kills but `strike` and `kill`.
    void set_indexed(bool on) { indexed_ = on; }

    /// Every creature a blow has taken health from since it was last found whole (`whole`), in actor order: what
    /// the regeneration pass walks instead of every creature in the world. Nothing else takes health -- `kill` puts
    /// it at 0 and the creature is dead until `respawn` stands it up whole -- so a creature below its full health is
    /// never missing from it; one that is whole again stays until the pass finds it so.
    const std::set<uint64_t>& hurt() const { return hurt_; }
    void whole(uint64_t actor_guid) { hurt_.erase(actor_guid); }
    size_t affected_count() const { return affected_.size(); }
    size_t dead_count() const { return dead_.size(); }

private:
    // What a killing blow leaves behind, shared by `strike` and `kill`: the
    // death clock and a roll for how long it stays down, plus the effects a
    // corpse does not carry (left for `expired` to reap, not dropped here --
    // dropping them meant nobody ever told the client they were gone, and a
    // mob's icons outlived it and the body wore them again when it stood
    // back up).
    void mark_dead(NpcCombatant& npc) {
        dead_.insert(npc.actor_guid);
        if (!npc.status.effects.empty()) affected_.insert(npc.actor_guid);
        sync_effect_clock(npc.actor_guid, npc);
        npc.died_at = std::chrono::steady_clock::now();
        if (npc.respawn_seconds_max > 0)
            npc.respawn_seconds = std::max(1, std::uniform_int_distribution<int32_t>(
                npc.respawn_seconds_min, npc.respawn_seconds_max)(respawn_random_));
        npc.effect_stats.clear();
        deaths_.push_back(npc.actor_guid);
    }
    std::mt19937 respawn_random_{static_cast<uint32_t>(aoc::util::random_seed64())};
    // `nearby`'s grid: 50 m cells, and the widest reach it answers from them (64 cells, 3.2 km) before it hands back
    // the whole world instead.
    static constexpr double kGridCellCm = 5000.0;
    static constexpr int64_t kGridMaxSpan = 64;
    static uint64_t cell_key(int64_t cx, int64_t cy) {
        return (static_cast<uint64_t>(cx) << 32) ^ (static_cast<uint64_t>(cy) & 0xffffffffULL);
    }
    static uint64_t grid_cell(double x, double y) {
        if (!std::isfinite(x) || !std::isfinite(y)) return cell_key(0, 0);
        return cell_key(static_cast<int64_t>(std::floor(x / kGridCellCm)),
                        static_cast<int64_t>(std::floor(y / kGridCellCm)));
    }
    void grid_erase(uint64_t actor_guid, uint64_t cell) {
        const auto it = grid_.find(cell);
        if (it == grid_.end()) return;
        auto& list = it->second;
        const auto at = std::find_if(list.begin(), list.end(),
                                     [actor_guid](const auto& entry) { return entry.first == actor_guid; });
        if (at != list.end()) {
            *at = list.back();
            list.pop_back();
        }
    }
    // Moves `npc` to the cell its position says; true when it was filed anywhere else.
    bool refile(NpcCombatant& npc) {
        const auto cell = grid_cell(npc.x, npc.y);
        if (cell == npc.grid_cell) return false;
        grid_erase(npc.actor_guid, npc.grid_cell);
        npc.grid_cell = cell;
        grid_[cell].emplace_back(npc.actor_guid, &npc);
        return true;
    }

    void note_drift(const NpcCombatant& npc) {
        const double dx = npc.x - npc.placed_x, dy = npc.y - npc.placed_y, dz = npc.z - npc.placed_z;
        // A NaN position fails `<=` and counts as drifted: nothing reads it as at its placement.
        if (dx * dx + dy * dy + dz * dz <= kDriftCm * kDriftCm) drifted_.erase(npc.actor_guid);
        else drifted_.insert(npc.actor_guid);
    }

    std::map<uint64_t, NpcCombatant> combatants_;
    std::unordered_set<uint64_t> drifted_;   // `drifted`
    // Placement id -> the actors registered under it, kept by `add` and `forget` (`find_id`).
    std::map<std::string, std::set<uint64_t>> by_id_;
    std::unordered_map<uint64_t, uint64_t> by_capsule_;   // capsule object id -> actor, kept by `bind` and `forget` (`find_by_object`)
    // `nearby`: cell -> (actor, node-stable NpcCombatant* in combatants_)
    std::unordered_map<uint64_t, std::vector<std::pair<uint64_t, const NpcCombatant*>>> grid_;
    double max_body_radius_cm_ = 0;                             // the widest body ever added, `nearby`'s slack
    std::vector<uint64_t> deaths_;   // `take_deaths`
    std::vector<uint64_t> scan_dirty_;   // added/bound actors pending scan-grid inspection
    // The idle index (`set_indexed`): kept in both modes, read only when on. Each may hold an actor that no longer
    // needs it (pruned when walked), never miss one that does.
    void sync_effect_clock(uint64_t actor_guid, const NpcCombatant& npc) {
        effect_clock_.schedule(actor_guid, EffectClockIndex::compute_wake(npc.status.effects, npc.alive()));
    }

    std::set<uint64_t> affected_;   // put an effect on since it last held none
    EffectClockIndex effect_clock_; // min-heap next-wake index for O(1) quiet ticks
    std::set<uint64_t> dead_;       // died, not stood up yet
    std::set<uint64_t> hurt_;       // `hurt`
    bool indexed_ = false;
};
}
