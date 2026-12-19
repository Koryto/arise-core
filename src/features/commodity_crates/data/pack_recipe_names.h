#pragma once
// The node crate recipes a game master names (`!giverecipe`, net/game_server/crafting_stations.inl): the pack recipes of the commodity catalog
// (design/commodity-crates.json "packing"), found by id, by a whole name or by a part of a name by world/crafting_recipes.h's CraftingRecipes::named_among, the one
// rule that CraftingRecipes::named finds a profession station's recipe by too. The catalog holds its 104 recipes by id and finds none by name.
#include "features/commodity_crates/data/commodity_crate_catalog.h"

#include <string_view>
#include <vector>

namespace aoc::commodity_crates {

/// The pack recipes `text` names. "0x5429e877e5da005c" is the recipe with that id (nothing for an id that is malformed, 0 or no recipe's). Any other
/// text is matched on its letters and digits alone (CraftingRecipes::key): a recipe_name equal to it is the only answer, else every recipe whose name holds it,
/// in recipe-id order. Nothing for a text with no letter or digit in it. All of it is CraftingRecipes::named_among's rule; this function gives it the pack
/// recipes, their names and the catalog's lookup by id.
std::vector<const PackRecipe*> pack_recipes_named(const CommodityCrateCatalog& catalog, std::string_view text);

}  // namespace aoc::commodity_crates
