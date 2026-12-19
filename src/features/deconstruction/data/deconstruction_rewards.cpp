#include "features/deconstruction/data/deconstruction_rewards.h"

#include "items/creature_loot.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>

namespace aoc::world {

namespace {

// General materials come back at "index = clamp(rarity(target) - 1, 0, 3)" before the item's own bounds: one step
// under the target's, Heroic (3) at most (protocol-ref of the CL439850 client image, which protocol notes holds no
// pseudocode of; docs/item-deconstruction.md, "What comes back"). The subtraction is signed, so a Common target
// (rarity 0) gives index 0 and not an unsigned wrap.
constexpr int kHighestGeneralIndex = 3;

int general_index(uint8_t target_rarity) {
    return std::clamp(static_cast<int>(target_rarity) - 1, 0, kHighestGeneralIndex);
}

// The rounding's draw, from the core of AAoCPlayerController::DeconstructItem (protocol-ref;
// docs/item-deconstruction.md, "What comes back", "Rounding"): `(rand() & 0x7fff) x 3.05185e-05 + 1e-07`. rand() is
// the client's C runtime's, 15 bits wide; the low 15 bits of the dice are as even.
constexpr uint64_t kDrawMask = 0x7fff;
constexpr double kDrawScale = 3.05185e-05;
constexpr double kDrawOffset = 1e-07;

// A cost the client reads: of this kind, consumed by the crafting and naming an item. A null item is a cost the data
// leaves unfinished (13 fixed and 3 general costs of design/crafting-recipes.json, none of a recipe a deconstruction
// names): there is nothing to give back, so it is skipped and never listed as item 0.
bool taken(const CraftingCost& cost, CraftingCost::Kind kind) {
    return cost.kind == kind && cost.consume && cost.item != 0;
}

// `max(min(minimum, quantity), quantity x rate)` as a double (docs/item-deconstruction.md, "What comes back"). The
// minimum never counts for more than was spent.
double returned_quantity(uint32_t quantity, double rate, int minimum) {
    const double spent = quantity;
    return std::max(std::min(static_cast<double>(minimum), spent), spent * rate);
}

// The quality a returned ingredient is created with: the lower bound of its rarity's band in the item's quality
// curve (protocol-ref; same section), ItemDefinitionCatalog::quality_at_rarity. An item with no curve has no bands:
// its default quality (no returned item of the data is one). `at` throws for an item the catalog does not know.
uint32_t returned_quality(const ReturnedIngredient& ingredient, const aoc::items::ItemDefinitionCatalog& definitions) {
    if (const auto quality = definitions.quality_at_rarity(ingredient.item, ingredient.rarity)) return *quality;
    return std::max<uint32_t>(1, definitions.at(ingredient.item).default_quality);
}

}  // namespace

std::vector<ReturnedIngredient> returned_ingredients(const CraftingRecipe& recipe, const DeconstructionKit& kit,
                                                     uint8_t target_rarity,
                                                     const aoc::items::ItemDefinitionCatalog& definitions) {
    std::vector<ReturnedIngredient> out;
    const int index = general_index(target_rarity);
    // General first: the client fills its three lists in that order and the rewards are listed the same way.
    for (const auto& cost : recipe.costs) {
        if (!taken(cost, CraftingCost::Kind::General)) continue;
        const auto known = definitions.all().find(cost.item);
        if (known == definitions.all().end()) continue;
        // min(max(index, RarityMin), RarityMax) (client type layout), not std::clamp: two
        // quest records carry a minimum above their maximum (ItemDefinitionCatalog::rarity) and clamp's bounds
        // would then be reversed. The cost's own MinRarity is not read here.
        const int rarity = std::min(std::max(index, int{known->second.rarity_min}), int{known->second.rarity_max});
        const double returned = returned_quantity(cost.quantity, kit.general_rate, kit.general_minimum);
        if (returned > 0) out.push_back({cost.item, static_cast<uint8_t>(rarity), returned});
    }
    // Then the primary ones, at the rarity each names (FCraftingPrimaryResourceCost::Rarity, +0x40).
    for (const auto& cost : recipe.costs) {
        if (!taken(cost, CraftingCost::Kind::Fixed)) continue;
        const double returned = returned_quantity(cost.quantity, kit.primary_rate, kit.primary_minimum);
        if (returned > 0) out.push_back({cost.item, cost.rarity, returned});
    }
    return out;
}

uint32_t round_returned(double returned, std::mt19937_64& dice) {
    // Nothing, and a count too big for the type: neither is in the data, and neither may reach the cast below.
    if (!(returned > 0)) return 0;
    if (returned >= static_cast<double>(UINT32_MAX)) return UINT32_MAX;
    const double whole = std::floor(returned);
    const double fraction = returned - whole;
    auto count = static_cast<uint32_t>(whole);
    if (fraction > 0) {
        const double draw = static_cast<double>(dice() & kDrawMask) * kDrawScale + kDrawOffset;
        if (draw < fraction) ++count;
    }
    return count;
}

DeconstructionLootContext::DeconstructionLootContext(std::mt19937_64& random, const aoc::items::ItemDefinition& target,
                                                     uint8_t grade, uint8_t rarity)
    : LootExpressionContext(random), target_(target), grade_(grade), rarity_(rarity) {}

float DeconstructionLootContext::call(std::string_view function, const std::vector<aoc::stats::Argument>& arguments) {
    // The tags the data asks are "Item.Gear.Weapon" and its three siblings, of an item whose tags are
    // "Item.Gear.Weapon.Mace": the match is a tag's own and its children's, whatever the case
    // (aoc::items::gameplay_tag_matches).
    if (function == "ItemTypeTagsContains") {
        if (arguments.empty() || !arguments[0].text) throw aoc::stats::ExpressionError("ItemTypeTagsContains wants a tag");
        for (const auto& tag : target_.item_type_tags)
            if (aoc::items::gameplay_tag_matches(tag, *arguments[0].text)) return 1;
        return 0;
    }
    if (function == "GetItemGrade") return static_cast<float>(grade_);
    if (function == "Getitemrarity") return static_cast<float>(rarity_);
    if (const auto value = dice_and_math(function, arguments)) return *value;
    throw aoc::stats::ExpressionError("a deconstruction's bonus table cannot ask " + std::string(function));
}

DeconstructionYield deconstruction_yield(const DeconstructionCatalog& catalog, const DeconstructionKit& kit,
                                         const DeconstructableItem& item, const CraftingRecipe& recipe,
                                         uint64_t target_item, uint32_t target_quality,
                                         const aoc::items::ItemDefinitionCatalog& definitions,
                                         std::mt19937_64& dice) {
    const auto rarity = definitions.rarity(target_item, target_quality);
    const auto& target = definitions.at(target_item);
    DeconstructionYield out;
    // The ingredients first, each rounded on its own in list order, and an entry that rounds to 0 is dropped
    // (docs/item-deconstruction.md, "The request, step by step", 7).
    for (const auto& ingredient : returned_ingredients(recipe, kit, rarity, definitions)) {
        const auto count = round_returned(ingredient.quantity, dice);
        if (count == 0) continue;
        out.items.push_back({ingredient.item, count, returned_quality(ingredient, definitions)});
    }
    // Then the bonus table, rolled for the target (same list, 8). A kit with none (bonus_table 0) rolls nothing.
    DeconstructionLootContext context(dice, target, item.grade, rarity);
    aoc::items::LootRoller roller(catalog.tables(), &definitions, context);
    auto bonus = roller.roll(kit.bonus_table);
    out.items.insert(out.items.end(), bonus.items.begin(), bonus.items.end());
    out.notes = std::move(bonus.notes);
    return out;
}

}  // namespace aoc::world
