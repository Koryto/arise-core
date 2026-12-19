#pragma once
// The lists a client mod appends to in the client's memory, as the server sends them (#219; docs/freeholds.md, "The memory probe" and "The
// memory probe's round"). The data is design/client-list-additions.json, written by design generator
// (list_additions(), schema client-list-additions/1): for each of four arrays of the client's design data -- the RecipesIds of the Farming
// T1, T2 and T3 recipe lists and the Listings of the Farming_Vendor_T1 inventory (docs/freeholds.md:2146-2147) -- the record's guid, how many
// elements the retail file's array holds (`base`) and the ids to append after them, in the order the mod appends them.
//
// The mod asks for one record at a time over the mod channel (features/client_mod/wire/mod_channel.h, docs/mod-protocol.md). Every id is
// spelled "0x" and 1 to 16 lowercase hex digits with no leading zero, which is how the file spells them; a vendor id may have 12 digits
// (0x63484c5856ba).
//   up    lists:<page>                                              <page>: 1 to 5 decimal digits, counted from 0
//   down  lists:<page> <pages> <kind> <0xrecord> <base> <0xid>,...   <kind>: "recipes" or "listings"; <pages>: how many records the server sends
//   down  lists:0 0                                                  nothing to add: no file, or nothing in it the server stands behind
//   down  lists:error usage | page | busy
// `usage` answers a request that is not "lists:" and exactly one word (no word, or a space in it); `page` a word that is not 1 to 5 digits, or a
// page past the last (page 0 of an empty set is "lists:0 0", not an error). `busy` is the channel's rate limit (RequestGate), answered where the
// request is routed, never here.
//
// A record holds at most kMaxIdsPerRecord ids so that its page stays within the channel's kReplyBudget (mod_channel.h), the 900 bytes every reply
// keeps to: 40 ids of 18 bytes between 39 commas are 759 bytes, and the longest head the limits below allow (listings, a 2-digit page and page
// count, a 4-digit base) is 45, so 804 bytes at most.
//
// What the server stands behind, decided at load -- the two callables are handed in so that this class reads neither the recipe catalog nor the
// vendor catalog, and are not kept:
//   * A recipe the server does not serve (`serves_recipe` false; the server's catalog is CraftingRecipeCatalog::find, crafting_recipe_catalog.h:76)
//     is dropped ALONE: the rest of its record is sent, `base` unchanged, and the drop is reported in dropped(). A recipe's place in the client's
//     list matters to nothing on the server (a craft looks the recipe up in the catalog, station_craft.cpp:534), so a shorter list moves no other
//     row. A record left with no recipe has no page, and the pages after it close up.
//   * A listings record is all or nothing and positional: the server's listing `base + i` of the inventory has to be the file's ids[i]
//     (`listing_at`), or the load is refused. The rows the client draws then are the rows the server sells, in the order the generator and
//     vendors.json share (test_rooting_ball_data.cpp:248-279). The items are not recipes: `serves_recipe` is not asked about them.
//   * An empty function (a std::function that holds nothing) vouches for nothing: every recipe is dropped, every listing refused.
// A file that is malformed is REFUSED, the whole load (std::runtime_error; the reason starts with kFile and names the record at fault, when there
// is one): text that is not JSON; a schema other than kSchema; no "records" list or more than kMaxRecords; a record that is not an object, has no
// name, repeats a name or a record id, has a kind that is neither "recipes" nor "listings", a record id or id that is not the spelling above (a
// zero, an uppercase digit, a leading zero, a 17th digit), a repeated id, no ids or more than kMaxIdsPerRecord, or a `base` that is not a whole
// number from 1 to kMaxBase (an empty array has no element for the mod to build on). These limits are the mod's (docs/mod-protocol.md, `lists:`):
// past one it refuses the page and writes no list at all. A key nobody asks for is ignored: `source` and `cachedb_sha256` among them. A file that
// is MISSING is not a refusal: a server without it has nothing to send and answers "lists:0 0" (as VendorCatalog::load, vendor_catalog.h:299-300,
// takes an absent file); a file that exists and cannot be read is.
//
// Immutable after load: answer() is const, takes no lock and may be called from any thread. No network, no database, no clock, no log: whoever
// loads it logs dropped().
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::client_mod {

/// What a record's ids are: the RecipesIds of a recipe list, or the Listings of a vendor inventory.
enum class ListKind : uint8_t { Recipes, Listings };

/// One array of the client's design data and what is appended to it.
struct ListRecord {
    std::string name;              // "Farming_T1": for the log and the load's reasons; the mod is never sent it
    ListKind kind = ListKind::Recipes;
    uint64_t id = 0;               // the record's guid (FDesignDataRecordBase +8, docs/freeholds.md:2277)
    uint32_t base = 0;             // how many elements the retail array holds: what the client's array must hold before an append
    std::vector<uint64_t> ids;     // appended after them, in this order: a recipe's id, or the item of a vendor listing
};

/// A recipe of the file the server does not serve, left out of its record's page.
struct DroppedRecipe {
    std::string record;            // the record's name
    uint64_t recipe = 0;
};

class ListAdditions {
public:
    /// The file's name in the design directory.
    static constexpr const char* kFile = "client-list-additions.json";
    static constexpr const char* kSchema = "client-list-additions/1";
    /// The mod's limits (docs/mod-protocol.md, `lists:`): the ids of a record, the records (pages) of a file, the elements of a retail array.
    static constexpr size_t kMaxIdsPerRecord = 40;
    static constexpr size_t kMaxRecords = 16;
    static constexpr uint32_t kMaxBase = 4096;

    /// Whether the server serves the recipe `recipe` (CraftingRecipeCatalog::find, crafting_recipe_catalog.h:76).
    using ServesRecipe = std::function<bool(uint64_t recipe)>;
    /// The item the server lists at position `index` of the vendor inventory `inventory`, or nothing when it has no such inventory or listing.
    using ListingAt = std::function<std::optional<uint64_t>(uint64_t inventory, size_t index)>;

    /// The additions in `path`; an empty set (answers "lists:0 0") when no such file exists. Throws std::runtime_error when the file exists and
    /// cannot be read, or from_json() refuses it.
    static ListAdditions load(const std::filesystem::path& path, const ServesRecipe& serves_recipe, const ListingAt& listing_at);
    /// The additions in `text`, the contents of the file. Throws std::runtime_error with the reason when the text is refused (see above).
    static ListAdditions from_json(const std::string& text, const ServesRecipe& serves_recipe, const ListingAt& listing_at);

    /// The reply to `request`, the whole "lists:..." text of the mod's request, without the channel's "arise:" prefix. No request makes it throw.
    std::string answer(std::string_view request) const;

    /// What is sent, a record a page, in the file's order: the recipes without those dropped.
    const std::vector<ListRecord>& records() const { return records_; }
    /// The recipes left out, in the file's order.
    const std::vector<DroppedRecipe>& dropped() const { return dropped_; }

private:
    std::string page_text(size_t page) const;

    std::vector<ListRecord> records_;
    std::vector<DroppedRecipe> dropped_;
};

}  // namespace aoc::client_mod
