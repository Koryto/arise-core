#pragma once
// Where each node town's own landscape stands (world/creature_ground.h
// `NodePlatforms`), read off the city node catalog and
// config/world/node-platforms.json: what the server's movement
// (net/game_server/npc_movement.inl `node_platforms`) and collision_probe's
// --embersprings and --rescue both build. Header-only: a caller links the
// catalog (world/city_node_catalog.cpp) itself.
#include "world/city_node_catalog.h"
#include "world/creature_ground.h"

#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace aoc::world {

/// The typed nodes of Verra (`stands_on_own_landscape`), each at its
/// CityNodeRecord location, yaw (`rotation[1]`) and layout.
inline std::vector<PlatformNode> platform_nodes(const CityNodeCatalog& catalog) {
    std::vector<PlatformNode> out;
    for (const auto guid : catalog.keys_on_map("Verra_World_Master"))
        if (const auto* node = catalog.record(guid);
            node && stands_on_own_landscape(node->map_name, node->node_type, node->location))
            out.push_back({node->location[0], node->location[1], node->location[2], node->rotation[1], node->layout, guid});
    return out;
}

/// Those nodes' platforms from `platforms_file`; with the file missing or
/// not understood (`problem` says why), the fallback boxes about their
/// locations (`kNodePlatformBoxCm`), the rule before the footprints were read.
inline NodePlatforms load_node_platforms(const CityNodeCatalog& catalog, const std::filesystem::path& platforms_file,
                                         std::string& problem) {
    const auto nodes = platform_nodes(catalog);
    auto layouts = NodePlatforms::read_layouts(platforms_file, problem);
    if (!layouts.empty()) return NodePlatforms(nodes, std::move(layouts));
    std::vector<std::array<double, 2>> centres;
    for (const auto& node : nodes) centres.push_back({node.x, node.y});
    return NodePlatforms(std::move(centres));
}

}  // namespace aoc::world
