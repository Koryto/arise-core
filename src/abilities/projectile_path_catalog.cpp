#include "abilities/projectile_path_catalog.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace aoc::abilities {

namespace {
/// The path is stepped at a millisecond. A projectile covers speed * 1 ms
/// (4 cm at the 4000 cm/s of `Mage_Frostbolt`) a step, far below its own radius,
/// and the landing time is then right to the millisecond: the same resolution
/// the pending-hit clock and the `[Timing]` log work at.
constexpr double kStepSeconds = 0.001;

/// The orbit cap runs the loop for at most this many times the straight flight
/// plus twice the full-steering turn. A projectile that does arrive does so
/// well inside it (a bolt that starts facing directly away needs a half turn
/// plus a slightly longer run); the margin only has to be larger than that.
constexpr double kOrbitCapStraightFactor = 4.0;
constexpr double kOrbitCapTurnFactor = 2.0;
/// One second of slack on top, so a very short straight flight still gets time
/// to turn round.
constexpr double kOrbitCapSlackSeconds = 1.0;

constexpr double kHalfTurnDeg = 180.0;
constexpr double kRadiansPerDegree = std::numbers::pi / 180.0;
}  // namespace

double homing_flight_seconds(double distance_cm, double offset_deg, double speed, double angular_speed) {
    if (!(speed > 0) || !(distance_cm > 0)) return 0.0;
    const double straight = distance_cm / speed;
    offset_deg = std::min(kHalfTurnDeg, std::abs(offset_deg));
    if (!(angular_speed > 0) || offset_deg <= 0) return straight;
    const double turn = angular_speed * kRadiansPerDegree * kStepSeconds;
    const double reach = speed * kStepSeconds;
    double heading = offset_deg * kRadiansPerDegree;
    double x = 0.0, y = 0.0, t = 0.0;
    const double cap = straight * kOrbitCapStraightFactor + kOrbitCapTurnFactor * (offset_deg / angular_speed) +
                       kOrbitCapSlackSeconds;
    while (t < cap) {
        const double to_x = distance_cm - x, to_y = -y;
        const double left = std::hypot(to_x, to_y);
        if (left <= reach) return t + left / speed;
        double diff = std::atan2(to_y, to_x) - heading;
        while (diff > std::numbers::pi) diff -= 2.0 * std::numbers::pi;
        while (diff < -std::numbers::pi) diff += 2.0 * std::numbers::pi;
        heading += std::clamp(diff, -turn, turn);
        x += std::cos(heading) * reach;
        y += std::sin(heading) * reach;
        t += kStepSeconds;
    }
    return straight + offset_deg / angular_speed;
}

int flight_ticks(double speed, double reach_cm, double interval) {
    if (!(speed > 0) || !(reach_cm > 0) || !(interval > 0)) return 0;
    return 1 + static_cast<int>(std::floor(reach_cm / (speed * interval)));
}

double segment_distance(double from_x, double from_y, double to_x, double to_y, double x, double y) {
    const double run_x = to_x - from_x, run_y = to_y - from_y;
    const double length_squared = run_x * run_x + run_y * run_y;
    // How far along the segment the nearest point lies, 0 at `from` and 1 at `to`.
    const double along = length_squared > 0
        ? std::clamp(((x - from_x) * run_x + (y - from_y) * run_y) / length_squared, 0.0, 1.0)
        : 0.0;
    return std::hypot(x - (from_x + run_x * along), y - (from_y + run_y * along));
}

}  // namespace aoc::abilities
