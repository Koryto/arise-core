#include "world/patrol_route.h"

namespace aoc::world {

WaypointStep next_waypoint(PatrolStrategy strategy, uint32_t count, uint32_t index, bool reversing) {
  if (count <= 1) return {0, reversing};
  switch (strategy) {
    case PatrolStrategy::kLoop:
      return {(index + 1) % count, reversing};
    case PatrolStrategy::kReverse:
      if (!reversing && index + 1 >= count) reversing = true;
      else if (reversing && index == 0) reversing = false;
      return {reversing ? index - 1 : index + 1, reversing};
    case PatrolStrategy::kStop:
      break;
  }
  return {index, reversing};
}

}  // namespace aoc::world
