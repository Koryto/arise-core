#include "features/commodity_crates/data/water_crate.h"

#include <algorithm>
#include <cmath>

namespace aoc::commodity_crates {

bool WaterCratePolicy::is_in_water(const std::array<double, 3>& spawn, const aoc::world::WaterVolumes& water,
                                   std::optional<double> terrain_ground_z,
                                   const std::vector<double>& structure_floors) {
    if (water.empty()) return false;
    const aoc::world::WaterGroundAt ground_fn = [terrain_ground_z](double, double) { return terrain_ground_z; };
    const aoc::world::WaterWindow window{kWaterBelowSpawnCm, kWaterAboveSpawnCm};
    const auto hit = water.surface_at(spawn[0], spawn[1], spawn[2], window, &ground_fn);
    if (!hit) return false;
    for (const double floor_z : structure_floors) {
        if (floor_z >= hit->surface_z - kStructureAboveWaterMarginCm &&
            std::abs(floor_z - spawn[2]) <= kStructureFloorBandCm) {
            return false;
        }
    }
    return true;
}

std::optional<WaterCratePolicy::PendingState> WaterCratePolicy::next_settle_state(
    const aoc::world::CrateLanding& landing, bool in_water, uint8_t state_stage,
    std::chrono::steady_clock::duration since_open) {
    if (state_stage >= kStageComplete) return std::nullopt;
    if (!in_water) {
        return PendingState{landing.rest, landing.yaw_deg, kStageComplete};
    }
    if (state_stage == 0) {
        if (since_open < kSettleDelay) return std::nullopt;
        auto staged = landing.rest;
        staged[2] += kStage1ZOffsetCm;
        return PendingState{staged, landing.yaw_deg, 1};
    }
    if (since_open < kConfirmDelay) return std::nullopt;
    return PendingState{landing.rest, landing.yaw_deg, kStageComplete};
}

double WaterCratePolicy::pickup_distance_cm(const std::array<double, 3>& player,
                                            const std::array<double, 3>& crate_spawn, bool in_water,
                                            std::optional<double> seabed_z) {
    const double dx = player[0] - crate_spawn[0];
    const double dy = player[1] - crate_spawn[1];
    const double dz = player[2] - crate_spawn[2];
    if (!in_water || dz >= 0.0) {
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }
    const double min_z = seabed_z ? std::min(*seabed_z, crate_spawn[2]) : crate_spawn[2] - kFallbackMaxDepthCm;
    const double vertical_gap = player[2] < min_z ? (min_z - player[2]) : 0.0;
    return std::sqrt(dx * dx + dy * dy + vertical_gap * vertical_gap);
}

}  // namespace aoc::commodity_crates
