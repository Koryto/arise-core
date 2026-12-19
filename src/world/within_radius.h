#pragma once
// Whether something placed in the world is near a point: the test by which a
// connection is shown what stands around it. The population opens a creature
// inside its radius and closes it only beyond a wider one
// (net/game_server/monster_population.inl), and the Embersprings keep the
// same rule at the same radius (world/embersprings.h). One function for both,
// where each had its own copy, so the two cannot come to disagree about what
// is near (review of branch 28).
#include <array>

namespace aoc::world {

/// Whether a placement -- anything with `x_cm`, `y_cm` and `z_cm` -- is within
/// `radius` of `position`, in three dimensions: 150 m straight up is as far as
/// 150 m to the side (test_monster_population).
template <typename Placed>
bool within_radius(const Placed& placed, const std::array<double, 3>& position, double radius) {
    const double dx = placed.x_cm - position[0], dy = placed.y_cm - position[1], dz = placed.z_cm - position[2];
    return dx * dx + dy * dy + dz * dz <= radius * radius;
}

}  // namespace aoc::world
