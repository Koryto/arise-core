#pragma once
// A node's own commodity stockpile and copper (world::NodeInventory,
// protocol notes "Buildings tab"): what a mayor's
// ServerPurchaseServiceBuilding (751) purchase debits
// (features/plots/net/node_plots.h) and ClientSendNodeInventoryData (256,
// features/nodes/wire/node_inventory_codec.h) reads back. Kept across a restart
// (features/plots/storage/node_plot_store.h, migration 15).
//
// Stored per ITEM, not per CommodityDef, even though the wire field
// (NodeInventoryEntry::commodity_def) and the purchase cost
// (NodeLayoutCatalog::ResourceCost::items) both name a CommodityDef/item
// guid -- retail's own two mirrored defs, Commodity_Materials_T1
// (0x5429e436cf3b0010) and Test_Nicolae_CommodityDef (0x5429e687c7e90000),
// both produce item 0x5429e4345e5500fe (design/commodity-defs.json) and
// always carry the exact same quantity in every capture (docs/re-mayor-and-
// buildings.md, "Retail stores this inventory per item, not per
// CommodityDef").
#include <cstdint>
#include <map>

namespace aoc::world {

/// The most copper ONE debit takes from a node's treasury: a single price, bounded as FResourceCostRecordBase::CopperCost
/// is (int32, structs.hpp:28270; features/nodes/data/node_layout_catalog.h) and as migration 15's `<= 2147483647` bounded
/// it (docs/persistence.md "Node writes"). The treasury itself is an int64 (migration 63); only a debit stays this small.
inline constexpr int64_t kNodeCopperDebitLimit = 2147483647;

struct NodeInventory {
    int64_t copper = 0;
    // item guid -> quantity held. An item that reaches 0 is erased, never
    // kept as a zero or negative entry (node_inventory_items' own
    // `quantity > 0` check, migration 15).
    std::map<int64_t, int32_t> items;
};

/// One item a generation gave a stockpile (NodePlotStore::add_stock): how much of it the stockpile took -- less than asked at the
/// cap, 0 when it already held that much -- and the quantity it holds after.
struct NodeStockAdded {
    int32_t taken = 0;
    int32_t held = 0;
    bool operator==(const NodeStockAdded&) const = default;
};

}  // namespace aoc::world
