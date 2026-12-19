#pragma once
// What a deconstruction gives back (docs/item-deconstruction.md, "What comes back"). A Deconstruction Kit
// returns part of what the gear was made of: every material its recipe consumed, at the kit's rates and one
// rarity step under the gear's own, rounded by chance one entry at a time; and on top of that the temper dust
// and shards of the kit's bonus table, which asks what the gear is (its type, grade and rarity). These are the
// rules and nothing else: whether a request may go through, taking the kit and the gear and fitting the rewards
// into the bags belong to whatever runs the request (same document, "The request, step by step"). Every
// function is a pure function of the design data and of the dice it is handed.
#include "features/crafting/data/crafting_recipe_catalog.h"
#include "features/deconstruction/data/deconstruction_catalog.h"
#include "items/item_definition_catalog.h"
#include "items/loot_tables.h"
#include "stats/stat_expression.h"

#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

/// One material a deconstruction gives back, before it is rounded: the item, the rarity it comes back at and how
/// much of it, as the double the rounding works from.
struct ReturnedIngredient {
    uint64_t item = 0;
    uint8_t rarity = 0;
    double quantity = 0;
};

/// The materials `recipe` gives back to `kit` for a target of rarity `target_rarity`: the general costs first, then
/// the primary ones (a recipe's `Fixed` costs), each in the recipe's order, as the client lists them
/// (docs/item-deconstruction.md, "What comes back"). A cost counts when the crafting consumes it and it names an
/// item; a tag cost is never read. A general cost comes back one rarity step under the target's, Heroic at most,
/// within its item's own rarity bounds; a primary one at the rarity the cost names. Either at
/// `max(min(minimum, quantity), quantity x rate)`, with the kit's numbers for its kind, and is listed when that is
/// above 0. A general cost whose item `definitions` does not know is left out (the client's "the item is valid").
std::vector<ReturnedIngredient> returned_ingredients(const CraftingRecipe& recipe, const DeconstructionKit& kit,
                                                     uint8_t target_rarity,
                                                     const aoc::items::ItemDefinitionCatalog& definitions);

/// A returned quantity as a whole number, the way the client's core rounds each entry (same section, "Rounding"):
/// the whole part, and one more with the chance of the fraction. 1.6 is 1 four times in ten and 2 six times in
/// ten; 0.2 is nothing four times in five. A quantity without a fraction draws nothing, one with a fraction draws
/// once.
uint32_t round_returned(double returned, std::mt19937_64& dice);

/// The expressions of the kit's bonus table. They ask about the gear being taken apart -- its type tags, its grade
/// and its rarity -- besides the dice and arithmetic of any reward table: design/item-deconstruction.json calls
/// `RandIntRange` 90 times, `Getitemrarity` 90 (spelled so in the data), `GetItemGrade` 15 and
/// `ItemTypeTagsContains` 4. Names are compared exactly. Any other function throws
/// aoc::stats::ExpressionError, which the roll puts in its notes. `target` must outlive the context.
class DeconstructionLootContext final : public aoc::items::LootExpressionContext {
public:
    /// `grade` is the target record's EItemGrade (DeconstructableItem::grade) and `rarity` the target's own.
    DeconstructionLootContext(std::mt19937_64& random, const aoc::items::ItemDefinition& target, uint8_t grade,
                              uint8_t rarity);

    float call(std::string_view function, const std::vector<aoc::stats::Argument>& arguments) override;

private:
    const aoc::items::ItemDefinition& target_;
    uint8_t grade_ = 0;
    uint8_t rarity_ = 0;
};

/// What one deconstruction gives back, in the order the client lists it: the general ingredients, the primary
/// ones, then the bonus table's items (docs/item-deconstruction.md, "Where the rewards go"). `notes` is what the
/// bonus roll could not do (an expression it could not evaluate), for the log.
struct DeconstructionYield {
    std::vector<aoc::items::RolledItem> items;
    std::vector<std::string> notes;
};

/// The yield of taking `target_item`, of quality `target_quality`, apart with `kit`: `item` is its row of
/// `catalog` and `recipe` the recipe that row names. The ingredients are rounded in list order and an entry that
/// rounds to nothing is dropped; each comes with the quality its rarity starts at in the item's quality curve,
/// or the item's default quality when it has no curve. The bonus table is then rolled for the target's grade,
/// type and rarity (what `definitions` says its quality is). A kit without a bonus table rolls nothing. Throws
/// std::invalid_argument for a target `definitions` does not know, and for a primary cost's item it does not
/// know: this server's reading of the check's test 16 (an invalid entry of the room list is ItemDataError,
/// docs/item-deconstruction.md, "The check"), which refuses the whole request. No recipe of the data has one.
DeconstructionYield deconstruction_yield(const DeconstructionCatalog& catalog, const DeconstructionKit& kit,
                                         const DeconstructableItem& item, const CraftingRecipe& recipe,
                                         uint64_t target_item, uint32_t target_quality,
                                         const aoc::items::ItemDefinitionCatalog& definitions,
                                         std::mt19937_64& dice);

}  // namespace aoc::world
