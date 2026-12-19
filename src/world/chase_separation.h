#pragma once

// Where a chase stops when other creatures already stand, or are headed,
// at that spot round the same target (#1492): its stop turned round the
// target at the same distance until it stands clear of each of them.
//
// Retail avoids the pile-up with UE's RVO avoidance: NPCPawn's
// CharacterMovement sets bUseRVOAvoidance true, AvoidanceWeight 0.3
// (config/monsters/blueprints/NPCPawn.json:83,87; the field at +0x79,
// client type layout). This server
// runs no per-tick steering; it only spreads where each chase ends, which is
// where the stacking showed (three Bonebinder Creepers dead within 7 cm of
// each other in the Hall of Judication). Pure geometry: whether the ground
// at the turned spot holds is the caller's question
// (`GameServer::separate_chase_stop`).

#include <algorithm>
#include <cmath>
#include <vector>

namespace aoc::world {

/// A creature's spot on the ground and its body radius, cm.
struct ChaseSpot {
    double x = 0, y = 0;
    double radius_cm = 0;
};

/// The most steps a stop is turned to either side. Chosen: two 50 cm bodies
/// at a 150 cm stop make a step of about 39 degrees, so the half circle runs
/// out first; the cap only bounds a wide ranged stop.
inline constexpr int kChaseSeparationStepsPerSide = 8;

/// `stop`, `distance` from the target, turned round (target_x, target_y) a
/// step at a time -- one way, then the other, then two steps each way -- to
/// the first spot that stands at least the two radii from every one of
/// `others`. A step is the angle whose chord at that distance is the chaser's
/// radius plus the widest other's: 2 asin((r1 + r2) / (2 d)). `stop` itself
/// when it is already clear, when nothing within half a turn either way is,
/// or when it stands on the target.
inline ChaseSpot separated_chase_stop(double target_x, double target_y, const ChaseSpot& stop,
                                      const std::vector<ChaseSpot>& others) {
    const auto clear = [&](double x, double y) {
        return std::all_of(others.begin(), others.end(), [&](const ChaseSpot& other) {
            return std::hypot(x - other.x, y - other.y) >= stop.radius_cm + other.radius_cm - 1e-6;
        });
    };
    if (clear(stop.x, stop.y)) return stop;
    const double distance = std::hypot(stop.x - target_x, stop.y - target_y);
    if (!(distance > 0)) return stop;
    double widest = 0;
    for (const auto& other : others) widest = std::max(widest, other.radius_cm);
    const double step = 2 * std::asin(std::min(1.0, (stop.radius_cm + widest) / (2 * distance)));
    if (!(step > 0)) return stop;
    const double pi = std::acos(-1.0);
    const double from = std::atan2(stop.y - target_y, stop.x - target_x);
    for (int k = 1; k <= kChaseSeparationStepsPerSide && k * step <= pi + 1e-9; ++k) {
        for (const int side : {1, -1}) {
            const double angle = from + side * k * step;
            const ChaseSpot spot{target_x + distance * std::cos(angle), target_y + distance * std::sin(angle),
                                 stop.radius_cm};
            if (clear(spot.x, spot.y)) return spot;
        }
    }
    return stop;
}

}  // namespace aoc::world
