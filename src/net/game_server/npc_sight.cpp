// Out-of-line GameServer members split from npc_sight.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows

// ---- Line of sight (world/line_of_sight.h; docs/creature-ai.md, "Round 2: line of sight") ----
//
// Retail's IsWithinLineOfSight, asked where retail asks it and nowhere
// else (round 2's line-of-sight report, SEEN in the client):
//
//   notice        a player noticed unprovoked is also in sight -- ANDed after
//                 heard-or-seen, so hearing too needs sight (protocol-ref);
//                 cached, Visibility (`noticer`, npc_attacks.inl)
//   social        a friend joins a fight only if it sees the creature
//                 fighting, not the player (protocol-ref); cached
//                 (`tick_npc_social`)
//   options       an STC_HasLineOfSight_C gate, its own Inverse and
//                 WorldStaticOnly; cached (`fight_with_plan`)
//   at use        an ability whose record sets bCheckTargetValidity and
//                 bPerformLoSCheck is refused, CasterLostLineOfSight 28,
//                 when its caster cannot see its target; uncached
//                 (protocol-ref, design/ability-los.json)
//   on hit        a hit whose targeting record asks it lands only on a
//                 player who sees the creature -- the struck player's eye
//                 to the creature's capsule (protocol-ref); cached
//   chase arrival a chase with bCheckLOSAtArrival arrives only in sight,
//                 and closes on to its MinDistanceIfNoLoS out of it
//                 (protocol-ref); cached
//
// Never: AddHate on damage, GetMostHated or the soft claim, the leash,
// NavAbuse. A creature keeps chasing a player it cannot see.
//
// Positions are each character's actor location, the middle of its
// capsule: a creature's z (its feet plus its standing height), a
// player's reported z. A creature's half height is its standing height
// less the 2 cm it stands clear of the ground; a player's 96 cm.

/// The test over the heights file and the structure collision, made once
/// with `sight.*` -- and the abilities that ask it at their use -- with
/// one line for the log: `[Combat] Line of sight: heights yes, structures
/// yes; notice ON, ...`. Neither file: everything is visible, as before.
const aoc::world::LineOfSight& GameServer::npc_sight() {
    if (npc_sight_) return *npc_sight_;
    const auto& ai = creature_ai();
    const auto& heights = terrain();
    const auto& holes = terrain_holes();
    const auto& solids = structures();
    npc_sight_.emplace(heights.empty() ? nullptr : &heights, solids.empty() ? nullptr : &solids, ai.sight.los(),
                       holes.empty() ? nullptr : &holes);
    spdlog::info("[Combat] Line of sight: heights {}, holes {}, structures {}; {}",
                 npc_sight_->has_terrain() ? "yes" : "no", npc_sight_->has_holes() ? "yes" : "no",
                 npc_sight_->has_structures() ? "yes" : "no", ai.describe_sight());
    if (ai.sight.enabled && !npc_sight_->has_data())
        spdlog::warn("[Combat] Line of sight: no heights or collision file; creatures see through everything "
                     "(as before)");
    const auto path = config_.design_directory / aoc::abilities::AbilityLosCatalog::kFile;
    const auto& ability_los = targeting_catalog().los();
    if (ability_los.empty())
        spdlog::warn("[Combat] No ability line-of-sight records read from {} ({}): no creature's use asks its "
                     "target in sight", path.string(), ability_los.problem());
    else
        spdlog::info("[Combat] Ability line of sight: {} of {} abilities ask their target in sight at their use "
                     "({})", ability_los.at_use_count(), ability_los.rows(), path.string());
    npc_sight_swept_ = std::chrono::steady_clock::now();
    return *npc_sight_;
}


/// A player's party id in the cache: its connection key, hashed (FNV-1a),
/// with the top bit set so it never meets a creature's actor id.
uint64_t GameServer::sight_player_id(const std::string& key) {
    uint64_t h = 1469598103934665603ull;
    for (const unsigned char c : key) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h | (1ull << 63);
}


/// A creature's capsule half height (its standing height less the 2 cm
/// it stands clear of the ground).
double GameServer::sight_half_height(const aoc::world::NpcCombatant& npc) {
    return std::max(0.0, aoc::world::standing_height_of(npc.monster_definition) - aoc::world::kGroundClearanceCm);
}


/// One answer: through the cache (`cached`, every use but the use-time
/// check) or traced afresh, counted either way. With neither file it is
/// visible and nothing is traced.
bool GameServer::sight_answer(uint64_t observer, const double observer_centre[3], uint64_t other, const double other_centre[3],
                      double other_half_height_cm, bool world_static_only, bool cached,
                      std::chrono::steady_clock::time_point now) {
    const auto& sight = npc_sight();
    if (!sight.has_data()) return true;
    const auto trace = [&]() {
        return sight.visible(observer_centre, other_centre, other_half_height_cm, true, world_static_only);
    };
    if (cached)
        return npc_sight_cache_.ask({observer, other, world_static_only}, now, creature_ai().sight.cache_s, trace,
                                    &npc_sight_stats_);
    ++npc_sight_stats_.tests;
    const auto began = std::chrono::steady_clock::now();
    const bool visible = trace();
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - began).count();
    ++npc_sight_stats_.traced;
    npc_sight_stats_.trace_us += us;
    npc_sight_stats_.max_trace_us = std::max(npc_sight_stats_.max_trace_us, us);
    if (!visible) ++npc_sight_stats_.blocked;
    return visible;
}


/// Whether creature `npc` sees player `who`.
bool GameServer::npc_sees_player(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who, bool world_static_only,
                         bool cached, std::chrono::steady_clock::time_point now) {
    const double eye[3] = {npc.x, npc.y, npc.z};
    const double them[3] = {who.x_cm, who.y_cm, who.z_cm};
    return sight_answer(npc.actor_guid, eye, sight_player_id(who.key), them, aoc::world::kDefaultCapsuleHalfHeightCm,
                        world_static_only, cached, now);
}


/// Whether player `who` sees creature `npc` (a hit's test: the struck
/// player is the observer).
bool GameServer::player_sees_npc(const aoc::world::Contender& who, const aoc::world::NpcCombatant& npc,
                         std::chrono::steady_clock::time_point now) {
    const double eye[3] = {who.x_cm, who.y_cm, who.z_cm};
    const double them[3] = {npc.x, npc.y, npc.z};
    return sight_answer(sight_player_id(who.key), eye, npc.actor_guid, them, sight_half_height(npc), false, true, now);
}


/// Whether creature `a` sees creature `b`.
bool GameServer::npc_sees_npc(const aoc::world::NpcCombatant& a, const aoc::world::NpcCombatant& b,
                      std::chrono::steady_clock::time_point now, bool world_static_only, bool cached) {
    const double eye[3] = {a.x, a.y, a.z};
    const double them[3] = {b.x, b.y, b.z};
    return sight_answer(a.actor_guid, eye, b.actor_guid, them, sight_half_height(b), world_static_only, cached,
                        now);
}


/// Whether creature `npc` sees whom it fights: a player (`npc_sees_player`)
/// or, since the guards, a creature its hate map names by "npc:" key
/// (`npc_sees_npc`; docs/creature-ai.md, "Guards"). A creature that is
/// gone is seen: nothing can be in its way.
bool GameServer::npc_sees_contender(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who,
                            bool world_static_only, bool cached, std::chrono::steady_clock::time_point now) {
    if (const auto other = aoc::world::npc_of(who.key)) {
        const auto* target = npc_combat().find(*other);
        return !target || npc_sees_npc(npc, *target, now, world_static_only, cached);
    }
    return npc_sees_player(npc, who, world_static_only, cached, now);
}


/// Whether creature `npc` may use `ability_id` at `who` now: an ability
/// whose record asks its target in sight at its use (design/ability-los.json)
/// is refused out of sight, traced afresh (`sight.at_use`). Said once per
/// creature and ability until it next uses one.
bool GameServer::sight_lets_use(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who, uint64_t ability_id,
                        const std::string& ability, std::chrono::steady_clock::time_point now) {
    const auto& ai = creature_ai();
    if (!ai.sight.asks(ai.sight.at_use)) return true;
    npc_sight();
    if (!targeting_catalog().los().at_use(ability_id)) return true;
    if (npc_sees_contender(npc, who, false, false, now)) return true;
    if (sight_refused_uses_.insert({npc.actor_guid, ability_id}).second)
        spdlog::info("[Combat] {} does not use {} at {}: it cannot see them (CasterLostLineOfSight)", npc.id,
                     ability.empty() ? fmt::format("{:#x}", ability_id) : ability, who.key);
    return false;
}


/// A creature that swung uses again what it could not see before.
void GameServer::sight_swung(uint64_t actor) {
    for (auto it = sight_refused_uses_.lower_bound({actor, 0});
         it != sight_refused_uses_.end() && it->first == actor;)
        it = sight_refused_uses_.erase(it);
}


/// The chase stop of a plan whose chase checks its target in sight at its
/// arrival (bCheckLOSAtArrival; `sight.chase_arrival`): at or inside its
/// ArrivalDistance with its target out of sight, it closes on to its
/// MinDistanceIfNoLoS instead -- 0 unless the tree sets one -- as retail's
/// MoveToTarget keeps going (protocol-ref). Asked again every tick: in
/// sight once more, it stops where it is. Said once a time it begins.
void GameServer::sight_chase_stop(const aoc::world::NpcCombatant& npc, const aoc::world::NpcCombatPlan& plan,
                          const aoc::world::Contender& who, double edge_cm, ChaseStop& stop,
                          std::chrono::steady_clock::time_point now) {
    const auto& ai = creature_ai();
    bool closing = false;
    if (ai.sight.asks(ai.sight.chase_arrival) && plan.chase && plan.chase->check_los_at_arrival &&
        stop.arrival_edge_cm && *stop.arrival_edge_cm > plan.chase->min_distance_if_no_los_cm &&
        edge_cm <= *stop.arrival_edge_cm + ai.chase.resume_beyond_cm &&
        !npc_sees_contender(npc, who, false, true, now)) {
        closing = true;
        if (sight_closing_.insert(npc.actor_guid).second)
            spdlog::info("[Movement] {} cannot see {} from its {:.0f} cm arrival ({:.0f} cm edge to edge): it "
                         "closes on to {:.0f} cm", npc.id, who.key, *stop.arrival_edge_cm, edge_cm,
                         plan.chase->min_distance_if_no_los_cm);
        stop.arrival_edge_cm = plan.chase->min_distance_if_no_los_cm;
    }
    if (!closing && sight_closing_.erase(npc.actor_guid))
        spdlog::info("[Movement] {} sees {} again ({:.0f} cm edge to edge)", npc.id, who.key, edge_cm);
}


/// Every `sight.cleanup_s` (LineOfSightCleanupTime, 30 s): the cache's
/// stale rows dropped, and what the asking cost since said in one line,
/// `[Combat] Line of sight: N tests, H% cached, B% blocked`.
void GameServer::tick_npc_sight(std::chrono::steady_clock::time_point now) {
    if (!npc_sight_) return;
    const auto& ai = creature_ai();
    if (std::chrono::duration<double>(now - npc_sight_swept_).count() < std::max(1.0, ai.sight.cleanup_s)) return;
    npc_sight_swept_ = now;
    const size_t dropped = npc_sight_cache_.sweep(now, ai.sight.cache_s);
    const auto& s = npc_sight_stats_;
    if (s.tests > 0)
        spdlog::info("[Combat] Line of sight: {} tests, {:.1f}% cached, {:.1f}% blocked; {} traced at {:.1f} us "
                     "each (max {:.0f} us); {} rows kept, {} swept", s.tests, 100.0 * s.cached / s.tests,
                     100.0 * s.blocked / s.tests, s.traced, s.traced ? s.trace_us / s.traced : 0.0, s.max_trace_us,
                     npc_sight_cache_.size(), dropped);
    npc_sight_stats_.reset();
}


/// A creature gone: its rows, its refusals, its closing chase.
void GameServer::forget_creature_sight(uint64_t actor) {
    if (npc_sight_cache_.size()) npc_sight_cache_.forget(actor);
    if (!sight_refused_uses_.empty()) sight_swung(actor);
    sight_closing_.erase(actor);
}
