#include "features/combat/data/charge_displacement.h"
#include <algorithm>
#include <cstddef>
#include <cmath>
#include <numbers>

namespace aoc::combat {
std::optional<std::array<double, 3>> impulse_displacement_endpoint(
    const std::array<double, 3>& at, double yaw_rad, double speed, double angle_deg,
    double local_x, double local_y, bool player) {
    for (std::size_t i = 0; i < 3; ++i)
        if (!std::isfinite(at[i])) return std::nullopt;
    if (!std::isfinite(yaw_rad) || !std::isfinite(speed) || !std::isfinite(angle_deg) || !(speed > 0)) return std::nullopt;
    const double length = std::hypot(local_x, local_y);
    if (!(length > 0) || !std::isfinite(length)) return std::nullopt;
    // Shipped world gravity 980 (docs/fall-damage.md); PlayerPawn GravityScale
    // 2.5, inherited NPC 1. Overrides, braking and pre-hit momentum are not
    // reconstructed by this endpoint approximation.
    const double gravity = 980.0 * (player ? 2.5 : 1.0);
    const double angle = angle_deg * std::numbers::pi / 180.0;
    const double scale = speed * std::cos(angle) / length;
    const double vx = (local_x * std::cos(yaw_rad) - local_y * std::sin(yaw_rad)) * scale;
    const double vy = (local_x * std::sin(yaw_rad) + local_y * std::cos(yaw_rad)) * scale;
    // Lands on the plane it left; straight up (90) lands where it stood.
    const double flight = std::max(0.0, 2.0 * speed * std::sin(angle) / gravity);
    return std::array<double, 3>{at[0] + vx * flight, at[1] + vy * flight, at[2]};
}

std::optional<std::array<double, 3>> charge_displacement_endpoint(
    const std::array<double, 3>& origin, const std::array<double, 3>& target, bool player) {
    for (std::size_t i = 0; i < 3; ++i)
        if (!std::isfinite(origin[i]) || !std::isfinite(target[i])) return std::nullopt;
    if (origin[0] == target[0] && origin[1] == target[1]) return std::nullopt;
    // Exact Charge key3: velocity-change 300, local (.2, 1), angle 45,
    // TargetToOrigin orientation. Native 146098E20; docs/tank-fixes.md.
    const double yaw = std::atan2(origin[1] - target[1], origin[0] - target[0]);
    return impulse_displacement_endpoint(target, yaw, 300.0, 45.0, .2, 1.0, player);
}
}
