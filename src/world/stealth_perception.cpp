// Holds the bodies moved out of stealth_perception.h.
// The header's own file comment explains the thing.
#include "world/stealth_perception.h"

#include <algorithm>
#include <cmath>

namespace aoc::world {

StealthRange stealth_range(const StealthGeometry& at) {
    const double dx = at.stealther_x - at.observer_x, dy = at.stealther_y - at.observer_y,
                 dz = at.stealther_z - at.observer_z;
    const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    const double yaw = at.observer_yaw_deg * 3.14159265358979323846 / 180.0;
    const bool facing = dist > 1e-6 && (dx * std::cos(yaw) + dy * std::sin(yaw)) / dist > 0.5;
    return {dist, facing};
}

bool stealth_detection(const StealthGeometry& at, double diff, bool in_camo) {
    if (in_camo) return true;
    const auto range = stealth_range(at);
    if (range.facing && range.dist < std::max(0.0, 1500.0 + diff * 100.0)) return true;
    return range.dist < diff * 100.0;  // no Max(0, ...) on the hearing term
}

bool stealth_reveal(const StealthGeometry& at, double diff) {
    const auto range = stealth_range(at);
    if (range.facing && range.dist < std::max(0.0, 750.0 + diff * 100.0)) return true;
    return range.dist < diff * 100.0 - 500.0;
}

}  // namespace aoc::world
