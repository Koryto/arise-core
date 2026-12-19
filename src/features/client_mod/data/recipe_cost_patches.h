#pragma once
// Server-owned substitutions for retail crafting recipes whose exported GeneralResourceCost slot carries a null item
// (config/recipe-cost-patches.json, schema recipe-cost-patches/1; #2046(b)).
//
// Retail CacheDB t73 (and design/crafting-recipes.json) leaves a null-item 2x general cost slot on
// Scribe_T2_Scroll_LeatherworkingXP (0x5429e6dbafdc00cd, general slot 1) and Scribe_T3_Scroll_LeatherworkingXP
// (0x5429e6dbafdc00cf, general slot 2). Keeping the substitutions in config/recipe-cost-patches.json lets strict
// retail be restored cleanly by omitting the file or setting "patches": [], without hand-editing design/.
//
// The Arise client mod fetches the exact patches the server actually applied to CraftingRecipeCatalog over the mod
// channel (features/client_mod/wire/mod_channel.h, docs/mod-protocol.md), one patch per page:
//   up    rcosts:<page>                                                        <page>: 1 to 5 decimal digits, 0-based
//   down  rcosts:<page> <pages> <0xrecipe_id> <general_slot> <0xitem_id> <qty> one patched general cost slot
//   down  rcosts:0 0                                                           no patches active (missing file, empty, or refused)
//   down  rcosts:error usage | page | busy
// Every id is spelled "0x" and 1 to 16 lowercase hex digits with no leading zero. `usage` answers a request that is
// not "rcosts:" and one word (empty or containing a space); `page` answers a word that is not 1 to 5 ASCII digits or
// is past the last page (page 0 of an empty set is "rcosts:0 0", not an error); `busy` is the channel's rate limit
// (RequestGate), answered in answer_mod_request, never here.
//
// Validation at load is all-or-nothing (throws std::runtime_error prefixed with kFile): invalid JSON, wrong schema,
// missing/non-array "patches", more than kMaxPages entries, non-object entry, empty/missing "name", malformed or zero
// "recipe_id" / "item_id", "general_slot" outside 0..kMaxGeneralSlot, "quantity" < 1 or out of uint32_t range,
// duplicate (recipe_id, general_slot), or an item_id rejected by `has_item`. An empty `has_item` vouches for nothing
// and refuses every patch. A missing file is not an error: load() returns an empty set silently (strict retail).
// Unknown keys are ignored for forward compatibility.
//
// Immutable after load: answer() is const, takes no lock, keeps no callbacks, and may be called from any thread.
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::client_mod {

/// One server-owned substitute item for a retail null-item GeneralResourceCost slot.
struct RecipeCostPatch {
    std::string name;           // recipe name for logs and load errors; never sent to the mod
    uint64_t recipe_id = 0;     // FCraftingRecipeDefRecordBase guid
    uint32_t general_slot = 0;  // 0-based index among the recipe's GeneralResourceCost entries
    uint64_t item_id = 0;       // substitute FItemRecordBase guid
    uint32_t quantity = 0;      // expected retail quantity at general_slot
};

class RecipeCostPatches {
public:
    /// The configuration file name resolved under config/.
    static constexpr const char* kFile = "recipe-cost-patches.json";
    static constexpr const char* kSchema = "recipe-cost-patches/1";
    /// Maximum patches (pages) served over `rcosts:`; keeps client startup polling bounded.
    static constexpr size_t kMaxPages = 32;
    /// Maximum valid 0-based general_slot index (exclusive bound 64).
    static constexpr uint32_t kMaxGeneralSlot = 63;

    /// Whether the server defines the substitute item `item_id` (design/item-definitions.json).
    using HasItem = std::function<bool(uint64_t item_id)>;

    /// Loads patches from `path`; returns an empty set silently (answers "rcosts:0 0") when the file does not exist.
    /// Throws std::runtime_error if the file exists and cannot be read, or if from_json() refuses its contents.
    static RecipeCostPatches load(const std::filesystem::path& path, const HasItem& has_item);

    /// Parses and validates `text` against `has_item`. Throws std::runtime_error naming kFile on any violation.
    static RecipeCostPatches from_json(const std::string& text, const HasItem& has_item);

    /// Answers a mod-channel `rcosts:...` request (without the channel's "arise:" prefix). Never throws.
    std::string answer(std::string_view request) const;

    /// Validated patches in file order, one per page.
    const std::vector<RecipeCostPatch>& patches() const { return patches_; }
    bool empty() const { return patches_.empty(); }

private:
    std::string page_text(size_t page) const;

    std::vector<RecipeCostPatch> patches_;
};

}  // namespace aoc::client_mod
