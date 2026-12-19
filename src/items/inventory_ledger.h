#pragma once
// Every movement of an item instance, read out of two inventory snapshots.
//
// The ledger exists to prove where a thing came from. That proof is only
// worth something if no path can move an item without writing a line, so the
// movements are not reported by the mutators of InventorySession -- each of
// which a future one would join without anybody noticing -- but derived from
// the difference between the inventory that was stored and the one being
// stored (docs/item-ledger.md). Whatever changed the inventory, the
// difference is the same.
//
// A movement is one line of a double entry: where the stack was, where it
// went, and by how much the count changed. The three cases it distinguishes
// are the three that matter to an audit:
//
//   * `from` empty  -- the instance appeared out of nothing in this
//     inventory: crafted, looted, gathered, traded in, granted.
//   * `to` empty    -- it left: consumed, sold, traded away, destroyed.
//   * both set      -- it stayed with the owner. `quantity_delta` is 0 for a
//     plain move between slots and non-zero when the stack grew or shrank.
//
// What the difference cannot say is *why*, because the inventory does not
// know: gathering and a purchase both end as an instance that was not there
// before. The reason is what the caller knows, and it is recorded beside the
// movement (PostgresInventoryRepository::with_reason) rather than derived here.
#include "items/inventory.h"

#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace aoc::items {

struct LedgerMovement {
    std::string instance_id;
    ItemVariant variant;
    // Signed: positive gained, negative lost, zero for a stack that only
    // changed place. Not the stack size -- the stack size is a state, and a
    // ledger books changes.
    int64_t quantity_delta = 0;
    // Where the stack sat and where it sits now, as `container:slot`; empty
    // means outside this inventory, which is the counterparty's side of the
    // entry.
    std::string from;
    std::string to;
    bool operator==(const LedgerMovement&) const = default;
};

namespace detail {

struct PlacedItem {
    std::string where;
    const ItemInstance* item;
};

inline void place(std::map<std::string, PlacedItem>& into, std::string where, const ItemInstance& item) {
    // One instance in two slots is the duplication this whole ledger is built
    // to catch, so it is refused where it is first visible rather than
    // written down as two honest-looking lines.
    if (!into.emplace(item.id, PlacedItem{std::move(where), &item}).second)
        throw std::invalid_argument("Item instance " + item.id + " is in two places at once");
}

// Every stack of a snapshot by instance id, each with the slot it sits in.
// The pointers borrow from `state`, which outlives the call.
//
// Every container of InventorySnapshot is walked here, and each has a name
// of its own that item.inventory_place (schema.h, the ledger's migration)
// spells the same way. A container left out is invisible to the duplicate
// check and reads as items leaving and arriving out of nothing, and one
// without a name in the SQL has no place there, so its saves are refused.
// A new container is added to both, with its case in test_inventory_ledger
// and test_item_ledger_db, as the quest storage's are.
inline std::map<std::string, PlacedItem> placed_items(const InventorySnapshot& state) {
    std::map<std::string, PlacedItem> all;
    for (const auto& [slot, item] : state.backpack) place(all, "backpack:" + std::to_string(slot), item);
    for (const auto& [slot, item] : state.equipment)
        place(all, "equipment:" + std::to_string(static_cast<unsigned>(slot)), item);
    for (const auto& [bag, entries] : state.resource_bags)
        for (const auto& [slot, item] : entries)
            place(all, "bag" + std::to_string(static_cast<unsigned>(bag)) + ":" + std::to_string(slot), item);
    for (const auto& [slot, item] : state.quest) place(all, "quest:" + std::to_string(slot), item);
    return all;
}

}  // namespace detail

// Throws std::invalid_argument when one instance id sits in two slots of the
// snapshot. The repository calls it before it writes anything, so such an
// inventory is refused rather than stored.
inline void require_unique_instances(const InventorySnapshot& state) { (void)detail::placed_items(state); }

// What happened between two states of one inventory, ordered by instance id:
// first every instance that was there before (moved, changed or gone), then
// every one that is new. Nothing changed means no movements -- a save that
// stores the same items writes no lines. An instance whose item changed in
// place is one line in its new variant. Throws std::invalid_argument when
// either state holds one instance in two places.
inline std::vector<LedgerMovement> movements(const InventorySnapshot& before, const InventorySnapshot& after) {
    const auto was = detail::placed_items(before);
    const auto now = detail::placed_items(after);
    std::vector<LedgerMovement> found;
    for (const auto& [id, earlier] : was) {
        const auto later = now.find(id);
        if (later == now.end()) {
            found.push_back({id, earlier.item->variant, -static_cast<int64_t>(earlier.item->quantity), earlier.where, {}});
            continue;
        }
        const auto delta =
            static_cast<int64_t>(later->second.item->quantity) - static_cast<int64_t>(earlier.item->quantity);
        if (delta != 0 || later->second.where != earlier.where || later->second.item->variant != earlier.item->variant)
            found.push_back({id, later->second.item->variant, delta, earlier.where, later->second.where});
    }
    for (const auto& [id, later] : now)
        if (!was.contains(id))
            found.push_back({id, later.item->variant, static_cast<int64_t>(later.item->quantity), {}, later.where});
    return found;
}

}  // namespace aoc::items
