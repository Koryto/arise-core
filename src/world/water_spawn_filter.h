#pragma once
// Excludes non-aquatic Land population spawns that sit deeply submerged beneath a
// WaterPPV_C swim or sea surface (design/water-volumes.json, #1855).
//
// In retail's PCG wilderness scatter (notably Anvil's PCG_ANV_* / PCG_Bonfire_* /
// PCG_Anvils_* regions), some Land/SnapToGround spawn points land on riverbeds,
// lakebeds, or the seabed 3-28 m under water (e.g. DuunholdWest Hawk rows :2480/:2481
// at bed z=10183 beneath water surface z=10619). Retail's spawner validates
// SpawnLocationType=Land at spawn time; our server previously grounded every point
// straight onto the submerged bed, leaving ravens, hawks, and land mobs standing
// motionless underwater.
//
// Preserves:
//   - aquatic / semi-aquatic classes (alligator, crocodile, hippo, otter, crab, ooze,
//     tidebreaker, shark, fish, frog, turtle, drowned zombie) and any slot with an
//     aquatic alternative;
//   - non-SnapToGround/Land instances (ExactLocation, WaterSurface, Underwater);
//   - bosses, rare spawns, interactables, and node-town platform placements;
//   - cave spawns whose feet lie more than kWaterUnderLandscapeCm below the landscape;
//   - points inside an AntiWaterVolume or shallower than `max_submerged_cm` on the
//     capsule centre (so wading shoreline spawns stay).
#include "world/monster_population.h"
#include "world/population_snapping.h"
#include "world/standing_height.h"
#include "world/water_ground.h"
#include "world/water_volumes.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

/// True when a class path or archetype names an aquatic or semi-aquatic creature that
/// intentionally spawns in rivers, swamps, or water volumes.
inline bool is_aquatic_spawn_class(std::string_view text) {
    if (text.empty()) return false;
    std::string lower(text.size(), '\0');
    std::transform(text.begin(), text.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    static constexpr std::string_view kTokens[] = {
        "alligator", "crocodile", "croc", "hippo", "otter", "crab", "ooze",
        "tidebreaker", "shark", "fish", "frog", "turtle", "zombie_drowned",
    };
    for (const auto token : kTokens) {
        if (lower.find(token) != std::string::npos) return true;
    }
    return false;
}

struct SubmergedPopulationFilter {
    size_t kept = 0;
    size_t removed = 0;
    std::map<std::string, size_t> by_region;
};

/// Removes deeply submerged non-aquatic Land slots from `population` when
/// `max_submerged_cm > 0`. A slot is considered submerged when its capsule centre
/// `(x_cm, y_cm, z_cm)` lies inside a Swim or Sea WaterBox (outside AntiWaterVolume),
/// not in a cave below the landscape, and more than `max_submerged_cm` below that
/// box's water surface.
inline SubmergedPopulationFilter filter_submerged_population(MonsterPopulation& population,
                                                             const WaterVolumes& water,
                                                             const TerrainHeights* terrain,
                                                             const NodePlatforms* platforms,
                                                             const PopulationSnappingCatalog* snapping,
                                                             double max_submerged_cm) {
    SubmergedPopulationFilter out;
    if (!(max_submerged_cm > 0.0) || water.empty()) {
        out.kept = population.placements.size();
        return out;
    }
    const auto placement_class_path = [](const NpcPlacement& placement) -> std::string_view {
        return placement.monster_definition ? std::string_view{placement.monster_definition->class_path}
                                            : std::string_view{};
    };
    const auto slot_is_aquatic = [&](const NpcPlacement& placement) {
        if (is_aquatic_spawn_class(placement_class_path(placement)) || is_aquatic_spawn_class(placement.archetype))
            return true;
        if (!placement.spawn_slot.empty()) {
            if (const auto it = population.alternatives.find(placement.spawn_slot);
                it != population.alternatives.end()) {
                for (const auto& alt : it->second) {
                    if (is_aquatic_spawn_class(placement_class_path(alt.placement)) ||
                        is_aquatic_spawn_class(alt.placement.archetype))
                        return true;
                }
            }
        }
        return false;
    };

    std::vector<NpcPlacement> kept;
    kept.reserve(population.placements.size());
    constexpr double kInf = std::numeric_limits<double>::infinity();
    for (auto& placement : population.placements) {
        bool exclude = false;
        const bool protected_spawn =
            placement.interact_info.exact_location_spawn || placement.boss || placement.rare_spawn ||
            placement.interactable || placement.platform_ground ||
            (snapping && placement.spawn_record != 0 && !snapping->snaps_to_ground(placement.spawn_record)) ||
            slot_is_aquatic(placement);
        if (!protected_spawn) {
            const double standing = standing_height_of(placement.monster_definition);
            const double feet_z = placement.z_cm - standing;
            bool in_cave = false;
            if (terrain && !terrain->empty() && !(platforms && platforms->within(placement.x_cm, placement.y_cm))) {
                if (const auto g = terrain->ground(placement.x_cm, placement.y_cm);
                    g && *g - feet_z > kWaterUnderLandscapeCm) {
                    in_cave = true;
                }
            }
            if (!in_cave) {
                const auto ground = water_ground_for(terrain, platforms, placement.x_cm, placement.y_cm, feet_z);
                const auto hit = water.surface_at(placement.x_cm, placement.y_cm, placement.z_cm, {0.0, kInf},
                                                  ground ? &*ground : nullptr);
                if (hit && hit->box && hit->box->contains(placement.x_cm, placement.y_cm, placement.z_cm) &&
                    (hit->surface_z - placement.z_cm) > max_submerged_cm) {
                    exclude = true;
                }
            }
        }
        if (!exclude) {
            kept.push_back(std::move(placement));
            ++out.kept;
            continue;
        }
        ++out.removed;
        ++out.by_region[placement.region];
        population.active_hours.erase(placement.id);
        if (!placement.spawn_slot.empty()) {
            if (const auto it = population.alternatives.find(placement.spawn_slot);
                it != population.alternatives.end()) {
                for (const auto& alt : it->second) population.active_hours.erase(alt.placement.id);
                population.alternatives.erase(it);
            }
            population.rolls.erase(placement.spawn_slot);
        }
        if (const auto it = population.region_counts.find(placement.region);
            it != population.region_counts.end() && it->second && --it->second == 0) {
            population.region_counts.erase(it);
        }
    }
    population.placements = std::move(kept);
    return out;
}

}  // namespace aoc::world
