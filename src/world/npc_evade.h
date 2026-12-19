#pragma once
// When a creature gives up on whom it is fighting because it cannot get to
// them, or never touches them (docs/creature-ai.md, "Evade").
//
// Retail has one of these: `AoCSTC_NavAbuseCheck` fires once the agent's
// `PartialPathTimer` has run `SecondsTryingToFindAPath` -- 5.0 s by the
// task's own default (docs/creature-leash.md, trigger 4). How that timer
// moves is read from the binary (protocol notes): it is the
// creature's, not one target's; every tick it runs while the creature's
// current move request has no full path to its goal
// (`bHasPartialPathToTarget` / `bHasNoPathToTarget`, protocol-ref) and
// otherwise decays at 0.25 per second (protocol-ref) -- inside its arrival
// distance, with no move under way, or with its movement locked. Nothing
// pauses it, and only the Idle state and a teleport zero it. This server has
// no navmesh; what stands in for "no full path" is the grounded chase's own
// answer (world/npc_ground_chase.h, `reachable()`): standing, walking to
// where their walked ground ends, or up to a floor it cannot climb.
//
// The second clock is this server's own: a creature never inside its reach
// of a player it could reach -- kited -- for `no_contact_seconds` gives up
// on them too. Retail has no such rule; the user asked for one (live,
// 2026-10-03: "once they cant hit me after a while either regen health").
//
// What giving up does is the server's (net/game_server/npc_attacks.inl,
// `evade`): that one player is dropped from the hate map and not noticed
// again for `ignore_seconds`, and the fight goes on with whoever else is on
// the map -- or, with nobody left, the leash's own no-target trigger walks
// the creature home and heals it on arrival.
//
// Header-only, no server: `test_npc_evade` ticks it with a synthetic clock.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

namespace aoc::world {

/// config/creature-ai.json, "evade".
struct EvadeRule {
    bool unreachable = true;
    double unreachable_seconds = 5.0;
    double decay_per_second = 0.25;
    bool no_contact = true;
    double no_contact_seconds = 15.0;
    double ignore_seconds = 15.0;
};

/// Whether a creature its StateTree plan fights stands at the goal of its
/// chase (net/game_server/npc_attacks.inl, `fight_with_plan`): `edge_cm`
/// away from its target, edge to edge, inside `stop_edge_cm`, where its
/// chase stops -- unless it is closing on them out of sight
/// (`closing_unseen`, retail's ArrivalDistanceIfNoLos). Retail's AlreadyAtGoal
/// (protocol notes, section 1): there its no-path flag is
/// `bUseFallbackLocation` alone (`plan_no_way`), whatever the ground says.
///
/// Not inside the farthest of its options' reach: that let any option with a
/// long gate hold the clock off between its uses. ST_Bear's RearUp is chosen
/// within 2400 cm and lands nothing (design/creature-ai-records.json); a
/// player shooting Alecog from below its rock at 10-22 m kept it stuck at the
/// ledge, rearing up every 21 s, for 13.5 minutes until it died, unleashed (#156).
inline bool plan_in_reach(double edge_cm, double stop_edge_cm, bool closing_unseen) {
    return edge_cm <= stop_edge_cm && !closing_unseen;
}

/// The `no_way` of one fight tick of a creature its plan fights: retail's path flags after UpdateMoveRequest
/// (protocol-ref, protocol notes section 1), which refreshes the standing move every tick. An option that
/// stops it (bShouldStopMovement) clears its move, and with it the flag (section 4: StopMovement protocol-ref, the move
/// type None); the unreachable clock then decays through the swing. At its goal the refresh is AlreadyAtGoal, whose
/// flag is `bUseFallbackLocation` -- `goal_off_mesh`, their feet off the navmesh (a fence, a pillar, a rock with no
/// navmesh on top, #1704), so standing under a perched player runs the clock. Chasing, it is what the chase says; any
/// other option leaves the flag its move last had (nullopt). Nothing here looks at hits: retail's timer never resets
/// on one (section 3).
inline std::optional<bool> plan_no_way(bool chose, bool stops_for_swing, bool reachable, bool at_goal,
                                       bool goal_off_mesh) {
    if (chose && stops_for_swing) return false;
    if (at_goal) return goal_off_mesh;
    if (!chose) return !reachable;
    return std::nullopt;
}

enum class EvadeCause {
    None,
    Unreachable,   // the partial-path timer ran out
    NoContact,     // never inside its reach for too long
};

class NpcEvade {
public:
    using Clock = std::chrono::steady_clock;

    /// The longest one tick counts, so a server that stalled does not
    /// evade a creature for the stall.
    static constexpr double kLongestTickSeconds = 0.25;

    /// One fight tick of `actor` aimed at `target`.
    ///
    /// `no_way`: retail's path flags for this tick -- its chase has no way
    /// to them and it is not at its goal -- or nullopt where nothing asked
    /// its chase this tick and its move request stands with the flag it
    /// last had (an ability chosen that does not stop it: retail's move
    /// outlives the state that issued it). `held`: it may not move (a root,
    /// a stun), which clears the flag as retail's movement lock does, and
    /// pauses the no-contact clock. `in_reach`: they are inside its reach
    /// now, for the no-contact clock alone.
    ///
    /// The unreachable clock is the creature's, as retail's PartialPathTimer
    /// is: a new target does not reset it. The no-contact clock is per
    /// target.
    EvadeCause tick(uint64_t actor, const std::string& target, std::optional<bool> no_way, bool in_reach,
                    bool held, Clock::time_point now, const EvadeRule& rule) {
        auto& entry = entries_[actor];
        if (!entry.started) {
            entry.started = true;
            entry.target = target;
            entry.no_way = no_way.value_or(false) && !held;
            entry.last = now;
            return EvadeCause::None;
        }
        if (entry.target != target) {
            entry.target = target;
            entry.no_contact_s = 0;
        }
        if (held)
            entry.no_way = false;
        else if (no_way)
            entry.no_way = *no_way;
        const double dt = run_unreachable(entry, now, rule);
        if (!held) {
            if (in_reach)
                entry.no_contact_s = 0;
            else
                entry.no_contact_s += dt;
        }
        // A hair under the limit still counts as reaching it: sixteen
        // millisecond ticks summed in a double land a few ulps short of 5.0.
        constexpr double kEpsilon = 1e-9;
        if (rule.unreachable && entry.unreachable_s + kEpsilon >= rule.unreachable_seconds)
            return EvadeCause::Unreachable;
        if (rule.no_contact && entry.no_contact_s + kEpsilon >= rule.no_contact_seconds)
            return EvadeCause::NoContact;
        return EvadeCause::None;
    }

    /// A tick it is busy swinging: the unreachable clock runs on the flag
    /// its move request last had -- false after a swing that stopped it
    /// (`tick` with `no_way` false), as retail's StopMovement clears its
    /// move -- and the no-contact clock counts nothing. The next `tick`
    /// fires what this ran out.
    void hold(uint64_t actor, Clock::time_point now, const EvadeRule& rule) {
        if (const auto it = entries_.find(actor); it != entries_.end()) run_unreachable(it->second, now, rule);
    }

    /// One of its blows landed on `target`: that is contact.
    void landed(uint64_t actor, const std::string& target) {
        const auto it = entries_.find(actor);
        if (it == entries_.end() || it->second.target != target) return;
        it->second.no_contact_s = 0;
    }

    /// Its fight is over (an evade, a leash, a reset): both clocks go, as
    /// retail's Idle state zeroes the timer (ResetNavAbuseVariables).
    void forget(uint64_t actor) { entries_.erase(actor); }

    double unreachable_seconds(uint64_t actor) const {
        const auto it = entries_.find(actor);
        return it == entries_.end() ? 0.0 : it->second.unreachable_s;
    }
    double no_contact_seconds(uint64_t actor) const {
        const auto it = entries_.find(actor);
        return it == entries_.end() ? 0.0 : it->second.no_contact_s;
    }

private:
    struct Entry {
        std::string target;
        double unreachable_s = 0;
        double no_contact_s = 0;
        Clock::time_point last{};
        bool no_way = false;   // retail's bHasPartialPathToTarget || bHasNoPathToTarget
        bool started = false;
    };

    /// Retail's ANPCCharacter tick (protocol-ref): 1 a second with no way,
    /// else down by `decay_per_second`, never below zero. Returns the
    /// tick's seconds.
    static double run_unreachable(Entry& entry, Clock::time_point now, const EvadeRule& rule) {
        const double dt = std::clamp(std::chrono::duration<double>(now - entry.last).count(), 0.0,
                                     kLongestTickSeconds);
        entry.last = now;
        if (entry.no_way)
            entry.unreachable_s += dt;
        else
            entry.unreachable_s = std::max(0.0, entry.unreachable_s - rule.decay_per_second * dt);
        return dt;
    }
    std::map<uint64_t, Entry> entries_;
};

}  // namespace aoc::world
