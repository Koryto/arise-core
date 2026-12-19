#pragma once
// Live, decoded item catalog query and record enrichment for GM tools / Dev API.
//
// Reads directly from the server's loaded `ItemDefinitionCatalog` (which merges
// `item-definitions.json`, `item-inventory-filters.json`, `quest-items.json`,
// `untradeable-items.json`, `unvendorable-items.json`, `item-resource-tags.json`,
// and `item-equipped-effects.json` via `DesignCatalogs::load`), so admin tools
// never rely on stale static JSON copies or raw numeric item IDs.
#include "items/item_definition_catalog.h"

#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace aoc::gm_tools {

class ItemCatalogQuery {
public:
    static constexpr uint32_t kDefaultLimit = 50;
    static constexpr uint32_t kMaxLimit = 200;
    static constexpr uint8_t kCargoHoldSlot = 53;

    struct Filter {
        std::string search;        // matches display_name, record name, hex/dec item_id, or description
        std::string category;      // exact match (case-insensitive) on group or inventory_filter
        std::string sub_category;  // optional sub-category filter (case-insensitive)
        std::optional<uint8_t> equip_slot;
        bool include_dev = true;   // include GM_/TEST_/DEBUG_/NOTUSED_/RETIRED_/DEV_ records
        uint32_t offset = 0;
        uint32_t limit = kDefaultLimit;
    };

    explicit ItemCatalogQuery(const items::ItemDefinitionCatalog& catalog);

    /// Complete `EEquipSlot` 0..82 label from `client type layout`.
    static std::string_view equip_slot_name(uint8_t slot);

    /// Human-readable `EInventoryFilterType` name.
    static std::string_view inventory_filter_name(items::InventoryFilter filter);

    /// Human label for UI / chat output: `display_name` when non-empty, otherwise internal record `name`.
    static std::string readable_label(const items::ItemDefinition& def);

    /// Heuristic for internal/dev/retired design records (`GM_`, `TEST_`, `DEBUG_`, `NOTUSED_`, `RETIRED_`, `DEV_`).
    static bool is_dev_record(std::string_view record_name);

    /// Whether the item equips into `EEquipSlot::CargoHold` (slot 53, carried-on-back crates requiring `!givecrate`).
    static bool is_carried_on_back(const items::ItemDefinition& def);

    /// Classifies an item into `{group, sub_category}` using `item_type_tags`, full `EEquipSlot` 0..81
    /// (including caravan/ship/cargo/cosmetic slots), and `inventory_filter`.
    static std::pair<std::string, std::string> classify(const items::ItemDefinition& def);

    /// Lowercase `"0x..."` hex representation of an item definition ID.
    static std::string format_hex_id(uint64_t item_id);

    /// Parses either `"0x..."` hex or base-10 unsigned item definition IDs.
    static std::optional<uint64_t> parse_item_id(std::string_view text);

    /// Extracts the icon asset leaf name after the final `'/'` of `display_icon`.
    static std::string icon_leaf(std::string_view display_icon);

    /// Serializes one item definition into a readable JSON object for Dev API / panel consumers.
    nlohmann::json serialize_item(uint64_t item_id, const items::ItemDefinition& def,
                                  bool include_details = false) const;

    /// Searches and paginates the item catalog, returning `{total, offset, limit, categories, items}`.
    nlohmann::json search(const Filter& filter) const;

    /// Looks up a single item by hex/decimal `item_id` or exact record `name`, returning full details.
    std::optional<nlohmann::json> get(std::string_view query) const;

    /// Enriches `gm.records.inventory` / `gm.records.ledger` JSON row arrays in place with decoded
    /// `item_id_hex`, `item_name`, `item_record`, `display_icon`, `inventory_filter`, `category`,
    /// and `carried_on_back` fields wherever a row carries an `item_id`.
    void enrich_item_rows(nlohmann::json& rows) const;

private:
    const items::ItemDefinitionCatalog& catalog_;
};

}  // namespace aoc::gm_tools
