#pragma once
// A commodity crate recipe as packing sees it (world/crate_craft.h): the crate a station makes, the one certificate it takes, and the tag costs (12 ore,
// 12 plants, 5 animals of a biome) the materials fill. A harbour's recipe (world/harbour_catalog.h) and a node's (features/commodity_crates/data/
// commodity_crate_catalog.h) are this and what is theirs.
#include "world/trade_catalog.h"

#include <cstdint>
#include <string>
#include <vector>

namespace aoc::world {

struct CrateRecipe {
    uint64_t recipe = 0;
    std::string recipe_name;
    uint64_t certificate = 0;
    std::string certificate_name;
    uint64_t crate = 0;
    std::string crate_name;
    std::string crate_tag;       // Item.Crate.Commodity.Harbor, .Smugglers, .Market ...
    std::vector<TradeCommodityCategory> tag_costs;
};

}  // namespace aoc::world
