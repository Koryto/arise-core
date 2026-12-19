#pragma once
// The ground the water rule asks under a point (world/water_volumes.h `WaterGroundAt`): where water a box covers is
// really water, because the ground lies under its surface. The swim boxes are rectangles laid along a shore by PCG and
// overhang the bank, the sea's are kilometres across under the coast's towns, so a box alone says "water" on dry
// land; the landscape's heights (terrain/verra-heights.bin, world/terrain_heights.h) say where its floor is.
//
// Two places where the landscape is not the floor, and the rule does not ask it:
//   - a node town's own landscape (world/creature_ground.h `NodePlatforms::cell`): the main landscape there is the
//     bowl the town's level replaces, 20-60 m under it (docs/navmesh.md "Node platforms"). Inside a footprint the
//     ground is the town's own at that point (`NodePlatforms::landscape`, terrain/node-platform-heights.bin), or the
//     main landscape where that stands higher (the level's rim, where it dips under the main landscape, which is the
//     floor there). So a town's streets stay dry, a street stands over the river box running under it, and the river
//     beside the street is water. Without that file the ground is the component's highest point
//     (config/world/node-platforms.json): a 63 m square holding any bank is land from edge to edge, and it can only
//     fail dry;
//   - a player under the landscape (a cave, a dungeon): its feet more than kWaterUnderLandscapeCm under it. There the
//     landscape is a ceiling, and the boxes alone answer.
#include "world/creature_ground.h"
#include "world/terrain_heights.h"
#include "world/water_volumes.h"

#include <algorithm>
#include <optional>

namespace aoc::world {

/// The ground the rule asks at (x, y): the file comment's. Nothing where neither landscape says.
inline std::optional<double> water_floor_at(const TerrainHeights& terrain, const NodePlatforms* platforms, double x,
                                            double y) {
    if (platforms) {
        if (const auto cell = platforms->cell(x, y)) {
            const auto town = platforms->landscape(x, y);
            if (!town) return cell->top;
            const auto main = terrain.ground(x, y);
            return main ? std::max(*town, *main) : *town;
        }
    }
    return terrain.ground(x, y);
}

/// Which of those answered at (x, y), for a refusal's log line: what `water_floor_at` took.
inline const char* water_floor_name(const TerrainHeights& terrain, const NodePlatforms* platforms, double x, double y) {
    if (!platforms || !platforms->cell(x, y)) return "the landscape";
    const auto town = platforms->landscape(x, y);
    if (!town) return "the town's component's highest point, no town heights are loaded";
    const auto main = terrain.ground(x, y);
    return main && *main > *town ? "the main landscape, at the town's rim" : "the town's own landscape";
}

/// How far under the landscape a player's feet must be before the landscape is its ceiling, not its floor. 300 cm,
/// world/standing_height.h kGmOnLandscapeBandCm's band: a slope, a crouch or a jump stays within it.
inline constexpr double kWaterUnderLandscapeCm = 300.0;

/// The ground function for an asker whose feet are at (x, y, feet_z), or none when the rule should not ask the
/// ground: no landscape loaded, or the asker under it (a cave). `terrain` and `platforms` must outlive the result.
inline std::optional<WaterGroundAt> water_ground_for(const TerrainHeights* terrain, const NodePlatforms* platforms,
                                                     double x, double y, double feet_z) {
    if (!terrain || terrain->empty()) return std::nullopt;
    const bool on_platform = platforms && platforms->within(x, y);   // not a cave: its main landscape is the bowl
    if (!on_platform) {
        if (const auto g = terrain->ground(x, y); g && *g - feet_z > kWaterUnderLandscapeCm) return std::nullopt;
    }
    return WaterGroundAt([terrain, platforms](double px, double py) -> std::optional<double> {
        return water_floor_at(*terrain, platforms, px, py);
    });
}

}  // namespace aoc::world
