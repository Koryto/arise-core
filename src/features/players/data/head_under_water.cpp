#include "features/players/data/head_under_water.h"

#include <limits>
#include <optional>

#include "world/water_volumes.h"

namespace aoc::players {

namespace {

// surface_at's default window is the fishing cast's (800 cm under the feet, 150 over them). A swimmer's surface lies at
// or over his centre and as far over it as he has dived, so: nothing under the position (a sea far below him is not the
// water he swims in, and must not hide the lake above him) and no limit over it.
constexpr aoc::world::WaterWindow kSwimmerWindow{0.0, std::numeric_limits<double>::infinity()};

}  // namespace

bool swimming_movement_mode(uint8_t packed_movement_mode) {
    return packed_movement_mode < HeadUnderWaterConstants::kFirstCustomMode &&
           (packed_movement_mode & 7) == HeadUnderWaterConstants::kMoveSwimming;
}

bool head_under_water(uint8_t packed_movement_mode, const std::array<double, 3>& position,
                      const aoc::world::WaterVolumes& water) {
    if (!swimming_movement_mode(packed_movement_mode)) return false;
    // surface_at takes the position as the "feet" its window is measured from; here it is the capsule's centre.
    const std::optional<aoc::world::WaterHit> hit =
        water.surface_at(position[0], position[1], position[2], kSwimmerWindow);
    return hit && hit->surface_z > position[2] + HeadUnderWaterConstants::kHeadLineCm;
}

}  // namespace aoc::players
