#pragma once
// The navmesh's way (world/nav_course.h) as the walks of a creature's fight
// take it (docs/navmesh.md, "Creatures"): a chase's plan in the shape the
// grounded chase walks its own (world/npc_ground_chase.h `ChasePlan`), and
// the way back to a place in the shape a leash walk or a walk home walks
// (`NpcWalker::path`). Where the navmesh has nothing to say (`NavWay::Off`),
// nothing: the walk it had before.
//
// Points handed in are feet (a body's z less its standing height); the
// route's points are a walker's own, its standing height back on.
//
// Pure apart from the NavMesh it is handed: `test_nav_course` walks one
// built in the test, with no server.
#include "world/nav_course.h"
#include "world/npc_ground_chase.h"
#include "world/npc_walk.h"

#include <optional>
#include <vector>

namespace aoc::world {

/// The feet a chase aims at on the navmesh: the floor under (x, y) nearest the target's own feet (`feet_cm`) when it
/// lies within `max_snap_cm`, else `feet_cm` itself, or `fallback` where no floor is near at all (off the navmesh).
/// Not the landscape's ground under them, which a floor up to 3 m over it is taken to stand on (`chase_goal_z_cm`'s
/// band): a Hoarder in DivineGate's hall aimed 2.6 m under the slab its target stood on, found no way and leashed home
/// at full health every 5 s while its bites landed (#1124). `feet_cm` a guess -- their z less a player's standing
/// height, mid-jump -- any floor found is theirs (the default); their grounded floor (`Contender::floor_grounded`)
/// passes `kNavRiseCm`, retail's climb height, so a player perched on a fence, pillar or rock with no navmesh on top
/// keeps the perch, not the ground under it (#1704).
inline double nav_goal_feet(const NavMesh& nav, double x, double y, double feet_cm, double fallback,
                            NavMesh::Agent agent = NavMesh::Agent::Default, double max_snap_cm = kNavSnapAnyCm) {
    if (const auto floor = nav.floor(x, y, feet_cm, agent))
        return std::abs(*floor - feet_cm) <= max_snap_cm ? *floor : feet_cm;
    return fallback;
}

/// Whether a chase's goal at `feet` lies off the navmesh, as `nav_goal_feet` judges it with the same `max_snap_cm`: no
/// floor under it, or none that near. Retail's `bUseFallbackLocation`, the path flag a creature already at its goal
/// still has (AlreadyAtGoal, protocol-ref; protocol notes section 1).
inline bool nav_goal_off_mesh(const NavMesh& nav, const NavMesh::Point& feet, NavMesh::Agent agent,
                              double max_snap_cm) {
    const auto floor = nav.floor(feet.x, feet.y, feet.z, agent);
    return !floor || std::abs(*floor - feet.z) > max_snap_cm;
}

/// Where a creature's walk by the navmesh starts from its `feet`: there, unless it stands in water deeper than a wade
/// with no walking floor within `NavMesh::near_mesh`'s 3 m -- then the nearest walking floor within `across_cm`, the bank
/// it wades out to. A goblin seer whose area slot lies in a river (#1828) found no way at all (`plan_nav_way` Off),
/// stood in the water under the bank its target shot from, and leashed home at full health every 5 s. Retail's
/// creatures walk, never swim (docs/navmesh.md, "Water"). `across_cm` 0 is off; an island (no water) stays as it is.
inline NavMesh::Point nav_wade_out(const NavMesh& nav, const NavMesh::Point& feet, double across_cm,
                                   NavMesh::Agent agent = NavMesh::Agent::Default) {
    constexpr double kInWaterCm = 50;   // a water floor this near under it: it stands in the water
    if (!(across_cm > 0) || nav.near_mesh(feet, agent) || nav.water_near(feet, kInWaterCm, kNavRiseCm, agent) != true)
        return feet;
    return nav.nearest_walk(feet, across_cm, agent).value_or(feet);
}

/// A chase from `from` to the target at `goal` (both feet) along `course`,
/// planned again when due (`NavCourse::steer`); a corner within `step_cm`
/// (what the walker may cover in one step) counts as passed, so a step that
/// carried it past one is not turned back to it. Walk: the corners still
/// ahead, the last of them the target's own point `target` (a walker's
/// height), stopping `stop_cm` short of it, reachable. NoWay: the corners
/// as near as it gets, stopping on the last, unreachable (`NoNavWay`); none
/// at all, it stands.
inline std::optional<ChasePlan> nav_chase_plan(NavCourse& course, const NavMesh& nav, const NavMesh::Point& from,
                                               const NavMesh::Point& goal, const WalkPoint& target,
                                               double standing_cm, double stop_cm, double now_s,
                                               double step_cm = 0, NavMesh::Agent agent = NavMesh::Agent::Default) {
    NavMesh::Point aim{};
    bool last = true;
    // A chase at a target: its goal is their floor, and the perch rule holds (`nav_goal_feet`).
    const auto way = course.steer(nav, from, goal, now_s, step_cm, agent, aim, last, kNavRiseCm);
    if (way == NavWay::Off) return std::nullopt;
    ChasePlan plan;
    plan.own_floor_cm = from.z;
    plan.target_floor_cm = goal.z;
    for (const auto& corner : course.ahead()) plan.route.push_back({corner.x, corner.y, corner.z + standing_cm});
    if (way == NavWay::Walk) {
        plan.way = ChaseWay::Navmesh;
        // The last corner is the navmesh's nearest to them: the walk ends at
        // the target itself, its stop short of them the chase's own.
        if (plan.route.empty()) plan.route.push_back(target);
        plan.route.back() = target;
        plan.stop_short_cm = stop_cm;
        plan.ends_at_target = true;
    } else {
        plan.way = plan.route.empty() ? ChaseWay::Stand : ChaseWay::Approach;
        plan.block = ChaseBlock::NoNavWay;
    }
    return plan;
}

/// The navmesh's way for an out-of-combat leg (`ambient_start_leg`): `plan_nav_way`'s plan with, for Walk, only the corners
/// between the two ends (the first, where it stands, and the last, the point itself, left out), feet as the navmesh has them.
/// None between: the straight leg is the way. NoWay and Off carry no corners: the caller tells them apart by `way`.
inline NavPlan nav_leg_way(const NavMesh& nav, const NavMesh::Point& from, const NavMesh::Point& to,
                           NavMesh::Agent agent = NavMesh::Agent::Default) {
    auto plan = plan_nav_way(nav, from, to, agent);
    if (plan.way != NavWay::Walk || plan.corners.size() < 3) {
        plan.corners.clear();
        return plan;
    }
    plan.corners.pop_back();
    plan.corners.erase(plan.corners.begin());
    return plan;
}

/// The way from `from` to a place `to` (both feet) where the navmesh walks
/// all of it: its corners between (`nav_leg_way`), a walker's height, the
/// first (where it stands) and the last (the place, which the walk adds
/// itself) left out. Nothing where it has no way or nothing to say.
inline std::optional<std::vector<WalkPoint>> nav_way_back(const NavMesh& nav, const NavMesh::Point& from,
                                                          const NavMesh::Point& to, double standing_cm,
                                                          NavMesh::Agent agent = NavMesh::Agent::Default) {
    const auto plan = nav_leg_way(nav, from, to, agent);
    if (plan.way != NavWay::Walk) return std::nullopt;
    std::vector<WalkPoint> way;
    for (const auto& corner : plan.corners) way.push_back({corner.x, corner.y, corner.z + standing_cm});
    return way;
}

}  // namespace aoc::world
