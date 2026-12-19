#pragma once
// A Deconstruction Kit takes a piece of gear apart and gives back part of what it was made of
// (docs/item-deconstruction.md). This is what the server knows of it before anyone uses one: which
// items are kits and the four numbers of the definition each runs, which gear can be taken apart with
// the recipe, grade and certification flag of each, and the bonus reward tables a kit rolls on top.
// Read from design/item-deconstruction.json (design generator). Ids are
// the file's hex strings, read as numbers: some are shorter than 16 digits. Missing file: empty, no item
// is a kit and nothing can be taken apart. No network dependency.
#include "items/loot_tables.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>

#include <nlohmann/json_fwd.hpp>

namespace aoc::world {

/// An item whose activation archetype runs DeconstructItem, and the numbers of the definition it names
/// (docs/item-deconstruction.md, "The data in numbers").
struct DeconstructionKit {
    // The definition's four numbers, its four FAoCExpressions
    // (client type layout), which retail evaluates for the
    // character. Every definition of the data holds a plain number and that is all this reads: a text that
    // is not one fails the load. The rates are clamped to [0, 1], the minimums are whole and a negative
    // one counts as 0 (docs/item-deconstruction.md, "What comes back").
    double primary_rate = 0, general_rate = 0;
    int primary_minimum = 0, general_minimum = 0;
    uint64_t bonus_table = 0;  // AdditionalRewardsId (same file :35997): a table of DeconstructionCatalog::tables(), 0 for none
};

/// A piece of gear a kit can take apart: its item record has Deconstructable set
/// (client type layout). An id the catalog does not hold fails test 11
/// of the check and an item without a recipe test 12 (docs/item-deconstruction.md, "The check"), which is
/// why the items with none are kept here.
struct DeconstructableItem {
    uint64_t recipe = 0;                  // DeconstructionRecipeId (same file :34191), a recipe of design/crafting-recipes.json; 0 for none
    uint8_t grade = 0;                    // EItemGrade, 0 NG to 5 S (same file :7054-7064)
    bool requires_certification = false;  // DeconstructionRequiresCraftingCertification (same file :34192)
};

class DeconstructionCatalog {
public:
    static constexpr const char* kFile = "item-deconstruction.json";
    /// The document's kits, items and reward tables. Throws std::runtime_error, naming the kit or the item, for
    /// an id that is not "0x" and hex digits, a kit number that is not one plain number and a grade outside
    /// 0 to 5. The tables are RewardTableCatalog's to read.
    static DeconstructionCatalog from_json(const nlohmann::json& document);
    /// The file at `path` through from_json. A missing file is an empty catalog, as RecipeItemCatalog::load;
    /// one that does not parse throws.
    static DeconstructionCatalog load(const std::string& path);

    /// Null for an item that is not a kit.
    const DeconstructionKit* kit(uint64_t item) const;
    /// Null for an item that is not Deconstructable. One with no recipe is here, with recipe 0.
    const DeconstructableItem* item(uint64_t item) const;
    /// The bonus tables the kits name.
    const aoc::items::RewardTableCatalog& tables() const { return tables_; }
    size_t kit_count() const { return kits_.size(); }
    size_t item_count() const { return items_.size(); }

private:
    std::unordered_map<uint64_t, DeconstructionKit> kits_;
    std::unordered_map<uint64_t, DeconstructableItem> items_;
    aoc::items::RewardTableCatalog tables_;
};

}  // namespace aoc::world
