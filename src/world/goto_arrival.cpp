// The body of world/goto_arrival.h's rule (docs/code-conventions.md, "Shape of the code"); the
// header's comments explain it.
#include "world/goto_arrival.h"

#include <cmath>

namespace aoc::world {

std::optional<double> goto_reached(const std::vector<GoToArea>& areas, double x, double y) {
    for (const auto& area : areas) {
        const double distance = std::hypot(x - area.center[0], y - area.center[1]);
        if (distance <= area.radius + kGoToSlackCm) return distance;
    }
    return std::nullopt;
}

}  // namespace aoc::world
