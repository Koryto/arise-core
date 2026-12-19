#pragma once
// What a node's Storage Clerk offers, from design/warehouses.json (design generator,
// docs/warehouse.md "Data"): the material tabs and item chunks a node's definitions list, in the order the
// client lists them (the 239 summary keeps that order, docs/warehouse.md section 2), what each costs, and
// whether a player at a given node level, citizen or not, may have it, and the kinds a tab can be specialized to
// (docs/warehouse.md "Specialization"). No network dependency.
#include "items/stack_size_rule.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

struct WarehouseCost {
    uint64_t currency = 0;  // a Currency record; kGold is the only one the Storage Clerk's own entries name
    int64_t value = 0;      // whole units of that currency
};

/// The availability blueprint of a tab or chunk, read into its four terms (make_warehouses.py).
struct WarehouseGate {
    bool never = false;
    uint8_t min_level = 0;  // ENodeLevel, 0..6
    uint8_t min_rank = 0;   // ENodeReputationRank: 0 none, 1 Commoner, 2 Liege, 3 Noble, 4 Aristocrat
    bool citizen = false;   // Node_IsPlayerCitizenOfNode
};

/// Who is asking: the node's level and the player's standing there.
struct WarehouseViewer {
    uint8_t node_level = 0;
    bool citizen = false;
    // The character's ENodeReputationRank at the node (features/nodes/data/node_reputation_ranks.h: 0 Peasant .. 4 Aristocrat),
    // from its stored reputation (WarehouseService::viewer_of). Only a citizen has a rank here: a non-citizen counts as none
    // whatever it has farmed, so the citizen entries (every rank-gated entry is one) stay closed to it -- retail's vendor
    // predicates fail a non-citizen even on "Peasant || ... || Aristocrat" ("Must be a citizen of this settlement", CacheDB t339).
    // A citizen counts at its OWN rank (round 10, Bug 1): a Peasant citizen (under 10000) opens no Level3_Citizen entry, whose gate
    // is Commoner || Liege || Noble || Aristocrat (t349/t351; t217's Commoner perks "Villager Commoner Item Storage Expansion",
    // "Citizen Material Storage II"); only the _Citizen tab ("Citizen Material Storage I") is a Peasant's. Level4_Citizen needs a
    // Liege, Level5 a Noble, Level6 an Aristocrat. `rank` is always the rank HELD, so a refusal's log names it.
    uint8_t rank = 0;
    // AOC_WAREHOUSE_CITIZEN_RANK=commoner (not retail, set by viewer_of): a citizen below Commoner is COUNTED as a Commoner (1), this
    // server's rule before round 10. Only the comparison reads it; `rank` keeps what the character holds.
    bool commoner_floor = false;
    uint8_t effective_rank() const { return citizen ? (commoner_floor && rank < 1 ? uint8_t{1} : rank) : uint8_t{0}; }
};

struct WarehouseTabRecord {
    uint64_t id = 0;
    std::string name;
    bool crates = false;  // storage_type Crates: a crate tab (6x8 in the Default crate def), else a material tab
    bool member = false;  // is_member_storage
    WarehouseGate gate;
    std::vector<WarehouseCost> costs;
};

/// A kind a tab can be specialized to: an FSpecializedWarehouseTabDetailsRecord of storage type General (the 941's record id). `override_item` is the item whose resource bag
/// and stats shape the tab; columns/rows/modifiers are filled by WarehouseCatalog::resolve_specialized_tabs, which drops a record whose override cannot be resolved.
struct WarehouseSpecializedTab {
    uint64_t id = 0;
    std::string name;
    uint64_t override_item = 0;
    uint32_t columns = 0;
    uint32_t rows = 0;
    std::vector<aoc::items::StackModifier> modifiers;  // StorageMaxStackSizeModifiers of the tab, empty for General
};

struct WarehouseChunkRecord {
    uint64_t id = 0;
    std::string name;
    uint32_t slots = 0;
    WarehouseGate gate;
    std::vector<WarehouseCost> costs;
};

struct WarehouseStorageDef {
    uint64_t id = 0;
    std::string name;
    uint32_t columns = 0;
    uint32_t rows = 0;
    std::vector<uint64_t> tabs;
    uint32_t slots_per_tab() const { return columns * rows; }
};

struct WarehouseNodeRecord {
    uint64_t id = 0;  // the city-node record FWarehouseId.AreaRecordGuid names
    std::string name;
    uint64_t resource_def = 0;     // WarehouseStorageDef; 0 none
    uint64_t crate_def = 0;
    uint64_t item_chunks_def = 0;  // 0 none
};

class WarehouseCatalog {
public:
    /// The Gold currency record (docs/warehouse.md: 5.0 -> Copper 50000, aoc_inventory_expand_storage_material f133).
    static constexpr uint64_t kGold = 0x5429e3da9aeb0000ULL;
    /// Copper per Gold (docs/player-wallet.md).
    static constexpr int64_t kCopperPerGold = 10000;
    /// What a freehold's own warehouse holds (INFERRED: no capture has a freehold window; the names are the data's, WarehouseService::site_of).
    /// WarehouseStorageDef_Freehold_Default, 8 x 16, one free ungated tab (WarehouseStorageMaterialTab_BaseStorage 0x5429e6a232260000): design/warehouses.json:490-498.
    static constexpr uint64_t kFreeholdStorageDef = 0x5429e7e3f6a10000ULL;

    static WarehouseCatalog load(const std::string& path);
    static WarehouseCatalog from_json(const std::string& text);

    const WarehouseNodeRecord* node(uint64_t id) const;
    const WarehouseTabRecord* tab(uint64_t id) const;
    const WarehouseChunkRecord* chunk(uint64_t id) const;
    const WarehouseStorageDef* storage_def(uint64_t id) const;
    /// A resolved specialized tab kind; null for an unknown record, or one resolve_specialized_tabs dropped (or not yet run for).
    const WarehouseSpecializedTab* specialized_tab(uint64_t id) const;
    /// Reads each specialized tab's grid from its override item's resource bag (width x height, a custom bag matrix is not a tab grid) and its modifiers from the item's stats at its
    /// default quality (stack_modifiers: the same rule as a worn bag, docs/resource-bag-wire.md); a record whose override is missing, has no bag or a custom one is dropped with a warning.
    void resolve_specialized_tabs(const aoc::items::ItemDefinitionCatalog& items);
    /// The chunk records an item_chunks_def lists, in its order; empty for an unknown def.
    std::vector<const WarehouseChunkRecord*> chunks_of(uint64_t item_chunks_def) const;

    /// May the viewer have this tab / chunk (the summary's bIsAvailable)?
    static bool available(const WarehouseGate& gate, const WarehouseViewer& viewer);
    size_t node_count() const { return nodes_.size(); }

private:
    std::map<uint64_t, WarehouseNodeRecord> nodes_;
    std::map<uint64_t, WarehouseTabRecord> tabs_;
    std::map<uint64_t, WarehouseChunkRecord> chunks_;
    std::map<uint64_t, WarehouseStorageDef> storage_defs_;
    std::map<uint64_t, WarehouseSpecializedTab> specialized_tabs_;
    std::map<uint64_t, std::vector<uint64_t>> chunk_defs_;
};

}  // namespace aoc::world
