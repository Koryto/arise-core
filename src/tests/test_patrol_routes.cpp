// world/patrol_route.h: the waypoint a patrol heads for next, by its route's
// strategy (t_21760887; the retail counts are in docs/patrol-counts-table.md).
#include "world/patrol_route.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>

using aoc::world::next_waypoint;
using aoc::world::PatrolStrategy;
using aoc::world::WaypointStep;

namespace {

/// `steps` steps of next_waypoint from `start` (going out), the waypoints it stands on, in order.
std::vector<uint32_t> walk(PatrolStrategy strategy, uint32_t count, uint32_t start, int steps) {
  std::vector<uint32_t> seen;
  WaypointStep at{start, false};
  for (int i = 0; i < steps; ++i) {
    at = next_waypoint(strategy, count, at.index, at.reversing);
    seen.push_back(at.index);
  }
  return seen;
}

}  // namespace

int main() {
  {
    assert(next_waypoint(PatrolStrategy::kReverse, 0, 5, false).index == 0);
  }

  // kLoop wraps from the last waypoint to the first.
  assert((walk(PatrolStrategy::kLoop, 3, 0, 4) == std::vector<uint32_t>{1, 2, 0, 1}));

  // kReverse turns at both ends without standing on an end twice.
  assert((walk(PatrolStrategy::kReverse, 3, 0, 6) == std::vector<uint32_t>{1, 2, 1, 0, 1, 2}));

  // Two waypoints: back and forth.
  assert((walk(PatrolStrategy::kReverse, 2, 0, 4) == std::vector<uint32_t>{1, 0, 1, 0}));

  // kStop stays where it arrived.
  assert((walk(PatrolStrategy::kStop, 3, 1, 2) == std::vector<uint32_t>{1, 1}));

  // One waypoint, or none, stays at 0 whatever the strategy.
  for (auto strategy : {PatrolStrategy::kLoop, PatrolStrategy::kReverse, PatrolStrategy::kStop}) {
    for (uint32_t count : {0u, 1u}) assert((walk(strategy, count, 0, 2) == std::vector<uint32_t>{0, 0}));
  }

  std::puts("test_patrol_routes: ok");
  return 0;
}
