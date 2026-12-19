/// Patrol routes and the step along them for NPC walkers.
#pragma once
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::world {

/// Strategy for traversing a patrol route: which waypoint comes after the current one.
enum class PatrolStrategy : uint8_t {
  kLoop = 1,     // waypoint (i + 1) % count
  kReverse = 2,  // waypoint i + 1 if i < count - 1, else count - 2, then i - 1, etc.
  kStop = 3,     // stay at the current waypoint.
};

/// Where a patrol starts on its route.
enum class PatrolStartPoint : uint8_t {
  kFirst = 1,    // index 0.
  kClosest = 2,  // index nearest the creature's current position when the task begins, not its spawn (Patrol_108.c:166-191).
};

/// Waypoint on a route: world-space location (cm) and optional pause (s).
struct PatrolWaypoint {
  double x_cm = 0;
  double y_cm = 0;
  double pause_sec = 0;  // time to wait here before moving to the next waypoint.
  /// The z of the file's [x, y, z] (design/population-ambient.json). It is the FEET z: checked at one point only (wp11 of the
  /// Aelan route, z 21138.217 against the floor probe's 21138.20); INFERRED beyond it. Only for picking a nav floor; a body is
  /// never placed at it, walking stays on the floor. Empty when the file's point has no z.
  std::optional<double> z_cm;
};

/// A patrol route record from retail (t220): its waypoints. How a creature walks it (strategy, start point,
/// arrival, speed) is the row's and the class's, not the route's.
struct PatrolRoute {
  std::vector<PatrolWaypoint> waypoints;
};

/// Where a traversal stands after a step: the waypoint and, for kReverse, whether it is on the way back.
struct WaypointStep {
  uint32_t index = 0;
  bool reversing = false;
};

/// The step itself, pure: the waypoint after `index` on a route of `count`, by `strategy`. kLoop wraps to 0, kReverse turns
/// at either end without repeating it, kStop stays. A route of one waypoint or none is at 0. The patrol and the ambient walk
/// (world/ambient_walk.h, OutAndBack and Loop) share it.
WaypointStep next_waypoint(PatrolStrategy strategy, uint32_t count, uint32_t index, bool reversing);

}  // namespace aoc::world
