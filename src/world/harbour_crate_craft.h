#pragma once
// What a 943 ServerStartCraft at a harbour's Commodity Station takes and makes (docs/harbours.md 8.2, INFERRED: no harbour pack was ever captured; the recipes
// are CacheDB's): the harbour's own half of the decision, the rest being world/crate_craft.h's, which a node's commodity stations share.
#include "world/crate_craft.h"
#include "world/harbour_catalog.h"

#include <string>

namespace aoc::world {

using HarbourCraftPlan = CrateCraftPlan;
using HarbourCraftOutcome = CrateCraftOutcome;

/// "Crate of Junskosh Manashackles" or "Smuggled Murmuring Husk or Crate of
/// Lawless Contrabands": what a harbour's station packs, for a callout.
inline std::string harbour_crates_text(const HarbourCatalog& catalog, const Harbour& at) {
    std::string out;
    const auto recipes = catalog.recipes_at(at.key);
    for (size_t i = 0; i < recipes.size(); ++i)
        out += (i ? (i + 1 == recipes.size() ? " or " : ", ") : "") + recipes[i]->crate_name;
    return out.empty() ? std::string("nothing") : out;
}

inline HarbourCraftOutcome plan_harbour_craft(const HarbourCatalog& catalog, const Harbour& at,
                                              const protocol::emit::StartCraft& craft,
                                              const items::InventorySnapshot& inventory, bool requires_materials,
                                              const RarityOf& rarity_of, const NameOf& name_of) {
    const auto* recipe = catalog.recipe(craft.recipe);
    if (!recipe)
        return StationCraftRefusal{"This recipe cannot be packed here yet.",
                                   detail::with_record("the 943 names a recipe no harbour station has: ",
                                                       craft.recipe)};
    if (recipe->harbour != at.key) {
        const auto* other = catalog.harbour(recipe->harbour);
        return StationCraftRefusal{"This station packs " + harbour_crates_text(catalog, at) + " only.",
                                   "the 943 names " + (other ? other->display_name : recipe->harbour) + "'s " +
                                       recipe->recipe_name + " at " + at.display_name + "'s station"};
    }
    // Packed here: the crate's origin is the harbour's node.
    return plan_crate_craft(*recipe, at.node, craft, inventory, requires_materials, rarity_of, name_of);
}

}  // namespace aoc::world
