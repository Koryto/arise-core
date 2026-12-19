#include "world/covered_spawn_policy.h"

#include "world/standing_height.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace aoc::world {

double CoveredSpawnPolicy::trace_ceiling_threshold_cm(const NpcPlacement& placement, const Config& config) {
    const double standing_cm = standing_height_of(placement.monster_definition);
    return std::max(config.min_overhead_check_cm,
                    config.trace_half_height_multiplier * standing_cm + config.trace_margin_cm);
}

bool CoveredSpawnPolicy::is_under_low_cover(const NpcPlacement& placement, const WorldGround& ground,
                                            const Config& config) {
    if (placement.interact_info.exact_location_spawn || !ground.has_structures()) return false;
    if (!std::isfinite(placement.x_cm) || !std::isfinite(placement.y_cm) || !std::isfinite(placement.z_cm)) {
        return false;
    }

    const double feet_z = placement.z_cm - standing_height_of(placement.monster_definition);
    const auto floors = ground.floors(placement.x_cm, placement.y_cm);
    if (floors.empty()) return false;

    const GroundFloor* matched = nullptr;
    double best_dz = std::numeric_limits<double>::infinity();
    for (const auto& floor : floors) {
        if (ground.under_landscape(floor, placement.x_cm, placement.y_cm)) continue;
        const double dz = std::abs(floor.z - feet_z);
        if (dz <= config.floor_match_tolerance_cm && dz < best_dz) {
            best_dz = dz;
            matched = &floor;
        }
    }
    if (!matched) return false;
    if (!std::isfinite(matched->headroom_cm)) return false;

    const double threshold_cm = trace_ceiling_threshold_cm(placement, config);
    return matched->headroom_cm >= config.min_walkable_headroom_cm && matched->headroom_cm < threshold_cm;
}

CoveredSpawnPolicy::Result CoveredSpawnPolicy::apply(MonsterPopulation& population, const WorldGround& ground,
                                                     const Config& config) {
    Result out;
    if (!ground.has_structures()) return out;

    for (auto& placement : population.placements) {
        if (is_under_low_cover(placement, ground, config)) {
            placement.interact_info.exact_location_spawn = true;
            ++out.flagged_placements;
        }
    }
    for (auto& [slot, alternatives] : population.alternatives) {
        (void)slot;
        for (auto& alternative : alternatives) {
            if (is_under_low_cover(alternative.placement, ground, config)) {
                alternative.placement.interact_info.exact_location_spawn = true;
                ++out.flagged_alternatives;
            }
        }
    }
    return out;
}

}  // namespace aoc::world
