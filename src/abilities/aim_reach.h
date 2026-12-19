#pragma once
// How far a client's aimed point may be from the caster, for an ability that is aimed at the ground and moves the pawn
// toward the aim: Fighter_Leapstrike, Rogue_Rope (Grappling Hook) and the other clicked leaps.
//
// The client sends the aim in ServerTriggerAbility (has_location, x, y, z) and plays the move itself: the montage's
// `AoCAnimNotifyState_VelocityToLocation` window with location_type VEL_RelativeClicked (3) carries the pawn toward
// the click (design/ability-gates.json `lunges`, docs/creature-lunges.md). The server uses that point as sent and never
// substitutes the selected target or the facing; what it owns is whether the point is reachable, which this decides.
//
//   - A clicked lunge uses its ground decal's AreaTargetRange when present (Fighter_Leapstrike 3000 cm,
//     design/ability-aim.json). Its ValidDistance (2000 cm) describes the selected-target check, not that decal.
//   - Otherwise a record with a ValidDistance bounds the aim by it.
//   - A record with none (Rogue_Rope: ValidDistance 0, design/ability-aim.json range_cm 0) is bounded by what its own
//     lunge can cover: speed x window + ArrivedDist (Rogue_Rope 3000 cm/s x (1.4966 - 0.6373) s + 200 = 2778 cm). A point
//     farther than that is one the pawn cannot arrive at inside the montage.
//   - A window with bConstantTimeToLocation (Fishing_Fish_Execute, Gorilla_Leap, ...) reaches its point whatever the
//     distance, so it says nothing about range and bounds nothing.
//
// The caller adds the aim tolerance and refuses (never moves) a point past the result, as game_server.cpp's aim gate does
// for every ground-aimed ability.
#include "abilities/targeting_catalog.h"
#include "abilities/timing_catalog.h"

#include <algorithm>

namespace aoc::abilities {

/// The farthest a fixed-speed VEL_RelativeClicked window of this ability can carry the pawn, or 0 when it has none.
inline double clicked_lunge_reach(const AbilityTiming& timing) {
    double reach = 0;
    const auto take = [&reach](const std::vector<LungeWindow>& windows) {
        for (const auto& window : windows) {
            if (window.location_type != 3 || window.constant_time || window.speed <= 0 || window.end <= window.at) continue;
            reach = std::max(reach, static_cast<double>(window.speed) * (window.end - window.at) + window.arrived_dist.value_or(0.0f));
        }
    };
    take(timing.lunges);
    for (const auto& step : timing.steps) take(step.lunges);
    return reach;
}

/// The reach an aimed point is held to, in cm before the aim tolerance, or 0 for an ability the records leave unbounded.
inline double aim_reach_cm(const AbilityReach* targeting, const AbilityTiming* timing, double ranged_reach_scale,
                           double area_decal_range = 0.0) {
    const double lunge = timing ? clicked_lunge_reach(*timing) : 0.0;
    if (lunge > 0 && area_decal_range > 0) return area_decal_range * ranged_reach_scale;
    if (targeting && targeting->valid_distance > 0) return targeting->valid_distance * ranged_reach_scale;
    return lunge;
}

}  // namespace aoc::abilities
