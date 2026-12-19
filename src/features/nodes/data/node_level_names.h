#pragma once
// ENodeLevel's own names (client type layout:
// Wilderness=0, Crossroads=1, Encampment=2, Village=3, Town=4, City=5,
// Metropolis=6, cCount=7, ENodeLevel_MAX=8 -- 7/8 are the enum's own
// sentinels, never a level a node holds). Also the keys of a BuildingRecord's
// BuildingPopSpawnMapIds (design/plot-populations.json `buildings`).
#include <cstdint>
#include <string>

namespace aoc::world {

std::string node_level_name(uint8_t level);

}  // namespace aoc::world
