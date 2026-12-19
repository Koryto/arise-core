#pragma once
// Which settlement's zone a foliage instance stands in, for the node level's
// pull on T2/T3 spawns (docs/gathering-wire.md "Node level and T2/T3 spawns").
//
// A zone is an FZOIRecordBase with a world box and a city node: its box from
// design/gatherable-spawn-tags.json "zois" (`origin`/`extents`, the same boxes
// GatherableSpawnIndex reads for the biome tags) and its node from
// design/zois.json "city_node_id" (the link world/population_gates.h follows
// for a level gate). 54 of the 63 boxed zones name a node, and only the 26 of
// the world map's settlements count. The others belong to its harbours, start
// areas, artisan outposts and the Open Ocean, whose Verra_Lawless_Ocean box is
// drawn round the whole world, or to nodes off the map (test maps, dungeons).
// The settlements' boxes hold 94% of the spawn candidates. They overlap
// (docs/gathering-wire.md "Region boxes overlap"), so an instance in two of
// them follows the higher level.
#include "world/gathering/gatherable_spawn_index.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <vector>

namespace aoc::world {

// ENodeLevel, Wilderness (0) to Metropolis (6): world/population_gates.h reads the same range.
constexpr std::size_t kNodeLevelCount = 7;

struct NodeSpawnZone {
    int64_t node = 0;  // the city node's guid, as NodeLevels keys it
    double min_x = 0, max_x = 0, min_y = 0, max_y = 0;

    bool contains(double x_cm, double y_cm) const {
        return x_cm >= min_x && x_cm <= max_x && y_cm >= min_y && y_cm <= max_y;
    }
};

/// Every boxed zone whose node is one of `nodes`, the nodes whose level the rule follows (the map's settlements,
/// CityNodeCatalog::settlements_on_map). A missing or unreadable file gives none, with a warning for the
/// unreadable one: no zone means no node level reaches a spawner, which is retail.
std::vector<NodeSpawnZone> load_node_spawn_zones(const std::filesystem::path& spawn_tags_path,
                                                  const std::filesystem::path& zois_path,
                                                  const std::set<int64_t>& nodes);

/// Per instance, by instance id: the highest level among the nodes whose zone holds it, 0 outside every zone
/// and for a node `levels` does not carry. Levels past Metropolis are held to it.
std::vector<uint8_t> node_levels_by_instance(const std::vector<GatherableInstance>& instances,
                                              const std::vector<NodeSpawnZone>& zones,
                                              const std::map<int64_t, uint8_t>& levels);

}  // namespace aoc::world
