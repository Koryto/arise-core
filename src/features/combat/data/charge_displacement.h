#pragma once
#include <array>
#include <optional>

namespace aoc::combat {
// Where a velocity-change impulse of `speed` cm/s, `angle_deg` up from the
// ground plane, along the local direction (`local_x` forward, `local_y`
// right) turned by `yaw_rad`, sets down a body launched from `at`: a
// ballistic flight back to the height it left, under the world's gravity
// (x2.5 for a player). A functional endpoint, not a native trajectory. Nothing
// for a non-finite input, no speed or no direction.
std::optional<std::array<double, 3>> impulse_displacement_endpoint(
    const std::array<double, 3>& at, double yaw_rad, double speed, double angle_deg,
    double local_x, double local_y, bool player);

// Functional endpoint baseline only: native Charge impulse, zero initial
// momentum, default gravity; no claim of a complete native trajectory.
std::optional<std::array<double, 3>> charge_displacement_endpoint(
    const std::array<double, 3>& origin, const std::array<double, 3>& target, bool player);
}
