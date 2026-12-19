#pragma once
#include "items/inventory.h"
#include "items/inventory_session.h"
#include "protocol/emit/item_storage_event_codec.h"
#include <array>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {
// What the retail server answers after it applied a client's storage request
// (docs/storage-events-wire.md, capture inventory_management_slot_move):
// not the request echoed, but one ClientReceiveStorageEvent per change,
// StorageEvent_Remove (1) for what left a slot and StorageEvent_Add (0) for
// what arrived, each with the full FItemInstance, a null MoveSourceContainer
// and one target container holding the slot reference. The client applies
// those locally; an echoed Move (2) makes it declare an inventory mismatch
// and fetch the whole container instead.
class StorageEventReplies {
public:
    // `quest`: the pawn's QuestStorageComponent, where quest items live
    // (docs/inventory-domain.md "Quest items"). Last, so a binding written
    // without it still reads the same -- and names no quest storage, whose
    // change `events` then refuses to describe.
    struct Bindings {
        FIntrepidNetworkGUID backpack, equipment;
        std::array<FIntrepidNetworkGUID,3> resource_bags;
        FIntrepidNetworkGUID quest{};
    };
    explicit StorageEventReplies(Bindings bindings) : bindings_(bindings) {}

    // Events that turn `before` into `after`: per container the removals first, then the adds; the backpack's, then
    // the equipment's with each Remove of a worn item that went to the backpack moved up to follow the backpack Add
    // of that instance (retail's order for a two-hander over two worn items, docs/inventory-domain.md "Two hands (2026-10-28)"); then the
    // bags', then the quest storage's.
    // Items without creation state cannot be described and throw.
    //
    // `whole_stack_on_partial_remove`: a Remove of part of a stack carries
    // the stack as it was before in ItemData, and the count taken in the
    // slot reference -- a craft's consumption as retail sends it
    // (design generator:
    // Granite 20 in the item, 12 in the slot). Off, the item carries the
    // count taken too, as every reply to the client's own requests has.
    std::vector<ItemStorageEventWire> events(const items::InventorySnapshot& before,
                                             const items::InventorySnapshot& after,
                                             const std::string& instigating_client,
                                             bool whole_stack_on_partial_remove = false) const;

    // One stack's share of a craft's cost, named by the instance it comes off: the take the one store makes (InventorySession::Take, its `id` the instance), not a copy of it.
    using Take = items::InventorySession::Take;

    // The Removes of `takes`, ONE EVENT A TAKE and in the order given, each naming the stack as it is in `before` -- not the difference of two snapshots,
    // which tells one event a stack with the net count (`events`). A commodity crate's Glint fee is paid so: Kal Torhum's 87 takes T2 8, T1 5 and then one
    // more T2 off the same stack, and retail sends three Removes, both T2 ones with the T2 x10 stack in ItemData and 8, then 1 in the slot reference
    // (design generator:24-32; Miraleth's three,
    // crate_creation__aoc_tank_crates_20260205_204032.txt:34-42; Joeva's two, transport_crates__aoc_tank_crates_20260203_170313.txt:33-38). Each is the
    // Remove `events` gives a craft's partial take with `whole_stack_on_partial_remove` -- the stack as it was, the count taken in the slot reference, a null
    // source, no toast -- but of a take, not of a stack. Throws for a stack `before` does not hold, a take of nothing and takes of a stack that add up to
    // more than it held.
    std::vector<ItemStorageEventWire> removals(const items::InventorySnapshot& before, const std::vector<Take>& takes,
                                               const std::string& instigating_client) const;

    // A Glint condensed (TierUpItem, docs/crafting.md "Glint"): retail's two
    // events, which the snapshots' difference does not give. A Remove of the
    // used stack as it was, the count taken in the slot reference, no toast;
    // then an Add of the new instance, x1 in the item and in the slot
    // reference, into the cell it landed in -- also when it joined the stack
    // there, which the client's add routine (protocol-ref) tops up and which
    // keeps its own GUID. Rogue inventory_management pkt443/445, tank
    // ability_rotation pkt3664/3666 (design generator/
    // glint_condense_events.json). The caller puts the "Acquired" toast on
    // the Add.
    std::vector<ItemStorageEventWire> tier_up(items::Container from, uint32_t from_slot,
                                              const items::ItemInstance& taken, uint32_t taken_quantity,
                                              items::Container to, uint32_t to_slot, const items::ItemInstance& made,
                                              const std::string& instigating_client) const {
        using Type = ItemStorageEventCodec::EventType;
        std::vector<ItemStorageEventWire> out;
        out.push_back(event(Type::Remove, binding(from), from_slot, taken, taken_quantity, instigating_client));
        out.back().item->quantity = taken.quantity;
        out.push_back(event(Type::Add, binding(to), to_slot, made, made.quantity, instigating_client));
        return out;
    }

    // One event for one slot of one container: a null source, the whole item with `quantity`, the instigator, the container as the single
    // target with the slot reference, no toast -- the shape every reply here has. Public for the container no binding names: a trade
    // wagon's crate store, whose Add and Remove are this event with the wagon's container as the storage (CaravanCargoCodec).
    static ItemStorageEventWire event(ItemStorageEventCodec::EventType type, const FIntrepidNetworkGUID& storage,
                                      uint32_t slot, const items::ItemInstance& item, uint32_t quantity,
                                      const std::string& instigating_client);

    // The events that turn one container's slots `before` into `after`, for a container that is not one of the
    // snapshot's own (a warehouse tab or chunk, docs/warehouse.md): the same removals-then-adds diff `events` runs per
    // container, one place, no second differ.
    static std::vector<ItemStorageEventWire> container_events(const FIntrepidNetworkGUID& storage,
                                                              const std::map<uint32_t, items::ItemInstance>& before,
                                                              const std::map<uint32_t, items::ItemInstance>& after,
                                                              const std::string& instigating_client,
                                                              bool whole_stack_on_partial_remove = false) {
        std::vector<ItemStorageEventWire> out;
        diff(out, storage, before, after, instigating_client, whole_stack_on_partial_remove);
        return out;
    }

    // The storage a container of the snapshot is on the wire: the backpack, a worn resource bag or the quest storage.
    // Every event built outside `events` and `tier_up` names its target with this -- a loot take's Add
    // (mob_loot.inl loot_add_event) -- so each container kind maps to its storage in this one place.
    const FIntrepidNetworkGUID& storage_of(items::Container where) const { return binding(where); }
    const FIntrepidNetworkGUID& equipment_storage() const { return bindings_.equipment; }
private:
    const FIntrepidNetworkGUID& binding(items::Container where) const {
        if (where.kind == items::ContainerKind::Quest) return bindings_.quest;
        return where.kind == items::ContainerKind::Backpack ? bindings_.backpack
                                                            : bindings_.resource_bags[items::resource_bag_index(where.bag)];
    }
    static std::map<uint32_t, items::ItemInstance> as_slots(const std::map<items::EquipSlot, items::ItemInstance>& equipment);
    static void diff(std::vector<ItemStorageEventWire>& out, const FIntrepidNetworkGUID& storage,
                     const std::map<uint32_t, items::ItemInstance>& before,
                     const std::map<uint32_t, items::ItemInstance>& after, const std::string& client,
                     bool whole_stack_on_partial_remove);
    Bindings bindings_;
};
}
