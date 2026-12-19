#include "features/nodes/data/buy_order_warehouse.h"

#include <set>
#include <stdexcept>
#include <tuple>

namespace aoc::world {

namespace {

using ContainerKey = std::pair<uint64_t, uint64_t>;  // (store_node, container_record)

struct WarehouseSlotRef {
    uint64_t store_node = 0;
    uint64_t container = 0;
    uint32_t slot = 0;
};

void index_holding(uint64_t store_node, const aoc::storage::pg::WarehouseHolding& holding,
                   std::map<std::string, WarehouseSlotRef>& by_instance,
                   std::map<ContainerKey, const std::map<uint32_t, aoc::items::ItemInstance>*>& originals) {
    for (const auto& [container, slots] : holding.containers) {
        const ContainerKey key{store_node, container};
        originals[key] = &slots;
        for (const auto& [slot, item] : slots) {
            if (!item.id.empty() && item.quantity > 0)
                by_instance.emplace(item.id, WarehouseSlotRef{store_node, container, slot});
        }
    }
}

}  // namespace

void collect_warehouse_buy_order_stacks(const aoc::storage::pg::WarehouseHolding& holding,
                                        std::map<std::string, std::pair<uint64_t, uint32_t>>& out) {
    for (const auto& [container, slots] : holding.containers) {
        (void)container;
        for (const auto& [slot, stack] : slots) {
            (void)slot;
            if (!stack.id.empty() && stack.quantity > 0) out[stack.id] = {stack.variant.item_id, stack.quantity};
        }
    }
}

BuyOrderWarehousePlan plan_buy_order_takes(const aoc::items::InventorySnapshot& inventory, uint64_t node,
                                           const aoc::storage::pg::WarehouseHolding& node_holding,
                                           const aoc::storage::pg::WarehouseHolding& global_holding,
                                           const std::vector<BuyOrderTakeRequest>& takes) {
    std::set<std::string> bag_instances;
    for (const auto& [slot, stack] : inventory.backpack) {
        (void)slot;
        if (!stack.id.empty()) bag_instances.insert(stack.id);
    }
    for (const auto& [bag, cells] : inventory.resource_bags) {
        (void)bag;
        for (const auto& [cell, stack] : cells) {
            (void)cell;
            if (!stack.id.empty()) bag_instances.insert(stack.id);
        }
    }

    std::map<std::string, WarehouseSlotRef> warehouse_index;
    std::map<ContainerKey, const std::map<uint32_t, aoc::items::ItemInstance>*> originals;
    index_holding(node, node_holding, warehouse_index, originals);
    index_holding(aoc::storage::pg::WarehouseStore::kGlobalItems, global_holding, warehouse_index, originals);

    BuyOrderWarehousePlan plan;
    std::map<ContainerKey, std::map<uint32_t, aoc::items::ItemInstance>> working;
    std::set<std::string> seen_warehouse_instances;

    for (const auto& take : takes) {
        if (take.instance.empty() || take.quantity == 0)
            throw std::runtime_error("a buy-order take must name a non-empty stack and positive quantity");
        if (bag_instances.count(take.instance)) {
            plan.bag_takes.push_back(take);
            continue;
        }
        if (!seen_warehouse_instances.insert(take.instance).second)
            throw std::runtime_error("duplicate warehouse stack " + take.instance + " in buy-order take");
        const auto found = warehouse_index.find(take.instance);
        if (found == warehouse_index.end())
            throw std::runtime_error("stack " + take.instance + " is not in the bags or settlement storage");
        const ContainerKey key{found->second.store_node, found->second.container};
        auto [it, inserted] = working.emplace(key, *originals.at(key));
        auto slot_it = it->second.find(found->second.slot);
        if (slot_it == it->second.end() || slot_it->second.quantity < take.quantity)
            throw std::runtime_error("warehouse stack " + take.instance + " holds fewer than taken");
        if (slot_it->second.quantity == take.quantity)
            it->second.erase(slot_it);
        else
            slot_it->second.quantity -= take.quantity;
    }

    for (auto& [key, after] : working)
        plan.warehouse_changes.push_back({key.first, key.second, *originals.at(key), std::move(after)});
    return plan;
}

}  // namespace aoc::world
