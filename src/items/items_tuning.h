#pragma once
// config/items-tuning.json: this server's own item deviations from retail -- NOT a design-data export (design/ is
// client-derived and never hand-edited), a server-owned config file like config/gathering-tuning.json.
//
// stack_by_rarity: the owner's rune rule (decided 2026-10-09, docs/inventory-domain.md "Runes stack per rarity
// tier"). Retail rolls every rune instance's own quality and never stacks two qualities, so a bag fills with ten
// stacks of Common runes; the five rarity tiers are all the client shows. The listed items stack per tier: their
// quality is the tier's floor (ItemDefinitionCatalog::canonical_quality). Stack limits stay the items' own.
//
//     { "stack_by_rarity": { "enabled": true, "items": [ { "item_id": "0x5429e6db89910016", "name": "..." }, ... ] } }
//
// custom_items: the owner's marked copies of a retail consumable (docs/inventory-domain.md "Custom items (owner's
// deviation)"). A copy is the base item carrying one custom_data entry {kCustomItemMarker, label}; while its buff
// stands every XP the player earns is multiplied by `xp_multiplier` (Character::custom_xp_multiplier), it carries none
// of the base item's stats (`consumed_stats`: the retail +0.25 would stack on top), is kept on use and toggles its buff
// (consumables.inl). Retail copies of the same base item keep retail behaviour.
//
//     { "custom_items": [ { "label": "Project Arise", "base_item_id": "0x5429e8877f8d045f", "name": "Scroll of Ascension",
//                           "xp_multiplier": 25 } ] }
//
// `name` is the item's one display name: the server's messages use it (item_givers). Absent, it is the label; present, it is a
// non-empty string, else the entry is skipped. The client mod's tooltip texts are not here: they live in the mod repo
// (arise-core-mod, content/custom-items.json), keyed by `label`, and the server works without them (docs/mod-protocol.md).
// (`name` once held the base item's retail name; that is `base_name`, for the reader.)
//
// Limits: the toggled buff lands under `EffectEngine::EndlessLanding`, which covers everything the custom item's hit
// reaches, so the base item's hit must put on a single effect (true for the Commission scroll, design/effect-records.json
// "Consumable_Scroll_AdventureXP_T1_Mini"). A bad entry is skipped alone, with one warning; the rest of the file loads.
// The owner's custom items are personal: the guild storage refuses to take one (IGuildStorageSink::is_personal).
//
// disabled_creature_loot_tables: creature reward tables this server does not roll (the owner's decision, issue #214:
// docs/mob-drops.md "Tables the server does not roll"). design/creature-loot.json stays the retail export; the table is
// skipped wherever a creature lists it (CreatureLootCatalog::disable_tables). `reason` says why, for the reader.
//
//     { "disabled_creature_loot_tables": [ { "table_id": "0x5429e8891a560000", "name": "...", "reason": "..." } ] }
//
// linked_creature_loot_tables: retail or custom reward tables that no record links, rolled here by the population
// asset, population instance, or creature Blueprint class they were made for (docs/mob-drops.md "Tables the server
// links"): a named rare spawn whose own table its population record never names, or an unplaced retail table wired to
// a fitting live spawn class. The table is appended to that record's or class's reward list
// (CreatureLootCatalog::link_tables), as retail's ApplyPopulationRecordData appends the ones it does name.
// design/creature-loot.json carries retail tables because design generator reads the ones listed
// here (excluding custom_creature_loot_tables IDs). Exactly one of `population_asset` (t229), `population_instance`
// (t230), and `class_name` (Blueprint class, e.g. `MagmaGolem_Bellowsmasher_C`). Optional `item_variations`
// ({item id: t174 variation id}) gives a reward of the linked table that names no variation of its own that variation,
// so the drop rolls its quality from it (Leonus' Metal Fragment as Rare, the rarity its recipe asks for and retail's
// own GM crafting bag hands out).
//
//     { "linked_creature_loot_tables": [ { "population_asset": "0x5429e6507bbf0001", "table_id": "0x5429e68bd5fd0000",
//                                          "item_variations": { "0x5429e68bcb2d0001": "0x5429e405c38a0002" },
//                                          "name": "...", "reason": "..." } ] }
//
// custom_creature_loot_tables + replaced_creature_loot_subtables + appended_creature_loot_items +
// pruned_empty_reward_tables: server-owned repairs for broken or incomplete retail t255 tables without hand-editing
// design/creature-loot.json (docs/mob-drops.md "Repaired subtable links"). Each custom table uses the same JSON
// schema as a table row in design/creature-loot.json and never overwrites an existing retail table ID; each
// replacement swaps `from_subtable_id` for `to_subtable_id` on `table_id` once `to_subtable_id` is present; each
// appended item inserts an omitted retail item into a table's container idempotently; each pruned table drops stray
// empty `{"items": []}` slots from `PerElementWeightedRandom` containers whose `weights.size() < rewards.size()`.
//
// item_stat_overrides: server-owned stat entries added to (or replacing stats on) an existing retail item definition
// without hand-editing design/item-definitions.json. Each stat entry names a `stat_id` and either a flat `value`
// (applied across all 14 rarity_min_max slots) or a 14-element `rarity_min_max` array. Applied in native mode only
// (ItemsTuning::apply_stat_overrides) so replay stays retail.
//
//     { "item_stat_overrides": [ { "item_id": "0x5429e75b14a60000", "name": "Gear_Armor_Light_SantaHat_Head",
//                                  "reason": "...",
//                                  "stats": [ { "stat_id": "0x6357c09a5679", "name": "MoveSpeedMult", "value": 0.05 } ] } ] }
//
// A missing file is retail, silently; a file that does not parse is retail too, with one warning.
#include "items/inventory.h"
#include "items/item_definition_catalog.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace aoc::items {

struct StackByRarity {
    bool present = false;
    bool enabled = false;
    std::set<uint64_t> items;
};

struct CustomItem {
    std::string label;                  // the custom_data value; never empty, never holds ';' (custom_data_text)
    std::string name;                   // the display name ("Scroll of Ascension"); never empty, the label when the file gives none
    uint64_t base_item_id = 0;
    double xp_multiplier = 1.0;         // finite and above 0; ConsumedItem::xp_multiplier while its buff stands
};

struct DisabledLootTable {
    uint64_t table_id = 0;
    std::string name;                   // for the log and the reader; not matched
    std::string reason;
};

struct LinkedLootTable {
    uint64_t population = 0;            // the t229 asset or the t230 instance, as `instance` says; 0 when `class_name` is set
    bool instance = false;
    uint64_t table_id = 0;
    std::map<uint64_t, uint64_t> item_variations;   // item id -> t174 variation, for the table's rewards that name none
    std::string name;                   // for the log and the reader; not matched
    std::string reason;
    std::string class_name;             // optional Blueprint class name (e.g. MagmaGolem_Bellowsmasher_C) when population == 0
};

struct CustomLootTable {
    uint64_t table_id = 0;
    std::string name;                   // for the log and the reader; not matched
    std::string reason;
    std::string table_json;             // serialized RewardTable JSON (same schema as design/creature-loot.json tables[id])
};

struct ReplacedLootSubtable {
    uint64_t table_id = 0;              // parent reward table whose subtables list is patched
    uint64_t from_subtable_id = 0;      // miswired retail subtable id to replace
    uint64_t to_subtable_id = 0;        // replacement table id (existing or added via custom_creature_loot_tables)
    std::string name;                   // for the log and the reader; not matched
    std::string reason;
};

struct AppendedLootItem {
    uint64_t table_id = 0;              // reward table whose container receives the missing retail item
    size_t container_index = 0;         // container index inside `table_id` (default 0)
    uint64_t item_id = 0;               // item definition id to append if not already present
    std::string name;                   // item record name for logs and readability
    std::string quantity = "1";         // quantity expression (default "1")
    int64_t weight = 1;                 // weight for PerElementWeightedRandom containers (reuses trailing unused weight first)
    uint64_t variation = 0;             // optional t174 variation id (0 = none)
    std::string reason;
};

struct PrunedEmptyRewardTable {
    uint64_t table_id = 0;              // table with stray empty reward slot(s) causing weights.size() < rewards.size()
    std::string name;                   // for the log and the reader; not matched
    std::string reason;
};

struct ItemStatOverride {
    uint64_t item_id = 0;
    std::string name;                   // for the log and the reader; not matched
    std::string reason;
    std::map<uint64_t, std::array<float, 14>> stats;  // stat_id -> 14 rarity_min_max values
};

// EItemUniqueDataType::CraftedBy = 0, client type layout The custom_data
// type the marker rides on; CraftedBy on a non-craftable consumable is unproven in the retail client (open probe).
inline constexpr uint8_t kCustomItemMarker = 0;

/// The custom item `instance` is: its base item and a {kCustomItemMarker, label} entry both match. Null for a retail copy.
const CustomItem* custom_item_of(const std::vector<CustomItem>& list, const ItemInstance& instance);

/// The custom item whose label is `label`, in any case. Null when there is none.
const CustomItem* custom_item_named(const std::vector<CustomItem>& list, const std::string& label);

/// The stats `GetConsumedItemStat` reads of `instance` at `quality`: the base definition's own at that quality; none
/// for a custom item (its multiplier is `CustomItem::xp_multiplier`, and the retail stat would stack on it).
std::map<uint64_t, float> consumed_stats(const ItemDefinitionCatalog& definitions, const std::vector<CustomItem>& list,
                                         const ItemInstance& instance, uint32_t quality);

class ItemsTuning {
public:
    StackByRarity stack_by_rarity;
    std::vector<CustomItem> custom_items;
    std::vector<DisabledLootTable> disabled_creature_loot_tables;
    std::vector<LinkedLootTable> linked_creature_loot_tables;
    std::vector<CustomLootTable> custom_creature_loot_tables;
    std::vector<ReplacedLootSubtable> replaced_creature_loot_subtables;
    std::vector<AppendedLootItem> appended_creature_loot_items;
    std::vector<PrunedEmptyRewardTable> pruned_empty_reward_tables;
    std::vector<ItemStatOverride> item_stat_overrides;

    static ItemsTuning load(const std::filesystem::path& path);

    /// Merges `overlay` onto this tuning (higher-priority layer wins for stack_by_rarity,
    /// same-label custom_items, and same-item_id item_stat_overrides; loot repair lists append).
    void merge_from(const ItemsTuning& overlay);

    /// Loads and merges every existing tuning file in base-to-top order (e.g.
    /// `aoc::util::resolve_config_files("config/items-tuning.json")`), so `modules/content`
    /// and `modules/qol` can each ship their own `items-tuning.json` layer without colliding.
    static ItemsTuning load_layered(const std::vector<std::filesystem::path>& paths);

    /// Applies the switches to the catalog the server serves, once, and says in one line that it deviates from retail.
    /// Returns how many listed items the catalog knows.
    size_t apply(ItemDefinitionCatalog& definitions) const;

    /// Applies `item_stat_overrides` to the catalog the server serves, once, and logs the deviation when any apply.
    /// Returns how many overridden items the catalog knows.
    size_t apply_stat_overrides(ItemDefinitionCatalog& definitions) const;
};

}  // namespace aoc::items
