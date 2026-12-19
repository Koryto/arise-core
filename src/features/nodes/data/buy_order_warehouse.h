#pragma once
// Partitioning a buy-order turn-in's requested stacks between carried bags and settlement/global warehouse storage
// (#1978, docs/buy-orders.md "Turn-in"): pure data planning with no database or socket dependency.
//
// The client's Requisition Agent window shows eligible stacks from both carried containers (backpack, resource bags)
// and the character's settlement storage (node material/crate tabs and global item chunks). ServerFulfillActiveBuyOrder
// (521) names the stacks by instance id; this helper classifies each take and produces the exact before/after snapshots
// per touched warehouse container so GameServer::buy_order_settle can commit bags, warehouse CAS replacements
// (WarehouseStore::replace_container, AR004), wallet payout, reputation and BuyOrderStore::fulfil in one transaction.
#include "features/warehouse/storage/warehouse_store.h"
#include "items/inventory.h"

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace aoc::world {

/// One stack requested by a buy-order turn-in.
struct BuyOrderTakeRequest {
    std::string instance;
    uint32_t quantity = 0;
    bool operator==(const BuyOrderTakeRequest&) const = default;
};

/// One warehouse container mutated by a buy-order turn-in: `before` is the snapshot compared inside
/// item.warehouse_replace_container (AR004 CAS guard) and `after` is the replacement row set.
struct BuyOrderWarehouseChange {
    uint64_t store_node = 0;  ///< Node id for settlement tabs, or WarehouseStore::kGlobalItems (0) for global item chunks.
    uint64_t container = 0;   ///< Warehouse container_record id.
    std::map<uint32_t, aoc::items::ItemInstance> before;
    std::map<uint32_t, aoc::items::ItemInstance> after;
    bool operator==(const BuyOrderWarehouseChange&) const = default;
};

/// The split of a turn-in's takes across carried bags and warehouse containers.
struct BuyOrderWarehousePlan {
    std::vector<BuyOrderTakeRequest> bag_takes;
    std::vector<BuyOrderWarehouseChange> warehouse_changes;
};

/// Collects every stack held in `holding` into `out` as instance_id -> (item_id, quantity).
void collect_warehouse_buy_order_stacks(const aoc::storage::pg::WarehouseHolding& holding,
                                        std::map<std::string, std::pair<uint64_t, uint32_t>>& out);

/// Partitions `takes` into carried-bag takes (`bag_takes`) and deterministic per-container warehouse mutations
/// (`warehouse_changes`, ordered by store_node then container_record).
///
/// Carried bags (backpack and resource bags) are matched first; remaining instances are resolved against `node_holding`
/// (under `node`) and `global_holding` (under WarehouseStore::kGlobalItems). Throws std::runtime_error if any take has
/// zero quantity, names a duplicate/missing instance, or asks for more than the stack holds.
BuyOrderWarehousePlan plan_buy_order_takes(const aoc::items::InventorySnapshot& inventory, uint64_t node,
                                           const aoc::storage::pg::WarehouseHolding& node_holding,
                                           const aoc::storage::pg::WarehouseHolding& global_holding,
                                           const std::vector<BuyOrderTakeRequest>& takes);

}  // namespace aoc::world
