#include "features/commodity_crates/data/pack_recipe_names.h"

#include "world/crafting_recipes.h"

#include <cstdint>
#include <ranges>
#include <string>

namespace aoc::commodity_crates {

std::vector<const PackRecipe*> pack_recipes_named(const CommodityCrateCatalog& catalog, std::string_view text) {
    // The rule is CraftingRecipes::named_among's (world/crafting_recipes.h), the one `CraftingRecipes::named` reads a profession station's recipe by: here over the pack
    // recipes in recipe-id order, named by their recipe_name, and an id goes to the catalog's own lookup.
    return aoc::world::CraftingRecipes::named_among(
        catalog.pack_recipes() | std::views::values, text, [](const PackRecipe& recipe) -> const std::string& { return recipe.recipe_name; },
        [&catalog](uint64_t id) { return catalog.pack_recipe(id); });
}

}  // namespace aoc::commodity_crates
