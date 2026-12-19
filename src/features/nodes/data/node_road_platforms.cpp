#include "features/nodes/data/node_road_platforms.h"

namespace aoc::world {

std::optional<RoadPlatform> road_platform(const CityNodeRecord& node, const NodeLayoutCatalog& layouts,
                                          const RoadNetwork& roads, uint8_t level) {
    constexpr uint8_t kCulture = 0, kSeason = 0;  // NodeLayoutReplicators::kNodeCulture, kNodeSeason
    for (const auto& item : layouts.items(node, level, kCulture, kSeason)) {
        const auto chosen = layouts.chosen_definition(node, level, kCulture, kSeason, item.asset_set);
        if (!chosen) continue;
        if (const auto* name = roads.platform_level(chosen->second))
            return RoadPlatform{*name, chosen->second, item.transform};
    }
    return std::nullopt;
}

std::string place_node_roads(RoadNetwork& roads, const CityNodeRecord& node, const NodeLayoutCatalog& layouts,
                             uint8_t level) {
    const auto platform = road_platform(node, layouts, roads, level);
    if (!platform || !roads.place_platform(node.guid, platform->level, node.location, node.rotation[1], platform->prop)) {
        roads.remove_platform(node.guid);
        return {};
    }
    return platform->level;
}

}  // namespace aoc::world
