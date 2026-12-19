#pragma once
// Which Landscape_Platforms level each typed node stands its town on, for the roads on it (world/road_network.h,
// docs/mounts.md "Roads"). A node town's roads are actors of that level, spawned with the node
// (ARoadBase::InitializeFromNodeSpawning) and its node's: the level is the one NodeLayoutCatalog's own rule chooses
// for the layout's landscape prop -- the prop whose asset set's valid definition (`chosen_definition`, culture 0 and
// season 0 as NodeLayoutReplicators sends them) names a Landscape_Platforms level in design/road-presets.json
// "platform_levels" -- and it stands at the node's location and yaw composed with that prop's transform, as
// design generator and PlotPopulationCatalog place a platform.
#include "features/nodes/data/node_layout_catalog.h"
#include "world/city_node_catalog.h"
#include "world/road_network.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace aoc::world {

struct RoadPlatform {
    std::string level;
    int64_t definition = 0;
    std::array<double, 9> prop{};  // the prop's transform: rotation quaternion xyz, translation xyz, scale xyz
};

/// The platform `node` stands at `level`, or none (a node with no landscape prop: a Default node, the harbours).
std::optional<RoadPlatform> road_platform(const CityNodeRecord& node, const NodeLayoutCatalog& layouts,
                                          const RoadNetwork& roads, uint8_t level);

/// Places (or takes away) `node`'s platform roads at `level`; the level it stands now, or empty.
std::string place_node_roads(RoadNetwork& roads, const CityNodeRecord& node, const NodeLayoutCatalog& layouts,
                             uint8_t level);

}  // namespace aoc::world
