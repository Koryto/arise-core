#pragma once

// A walk whose route changes under it (a Tank Wall put in the way after the
// route was planned, combat/data/tank_wall_interception.h): the new route is
// taken up with the walk's own goal, its facing and its time kept in step.

#include "world/npc_walk.h"

#include <deque>
#include <vector>

namespace aoc::world {

/// Length in x/y of a walk from (x, y) through `route`, in cm.
double walk_route_length_cm(double x, double y, const std::vector<WalkPoint>& route);

/// Takes `detoured` -- the walk's goal followed by the points after it, as a
/// detour left them -- up as the walk's route: the first point is the goal
/// (`aim_walk`, which turns the walk to face it), the rest the path. The time
/// the walk may still walk grows by the added length at its speed, since it
/// was sized to the old route (`walk_to_place`). Nothing changes when the route is
/// the one it had.
/// `timed_move` is a walk whose clock and facing are not its route's: a lunge
/// ends on its window and is re-aimed every pass, a step back faces its
/// target. Such a walk takes the new goal and keeps its time and its yaw.
void take_detour(NpcWalk& walk, std::deque<WalkPoint>& path, const std::vector<WalkPoint>& detoured, bool timed_move);

}  // namespace aoc::world
