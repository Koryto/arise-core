// Holds the bodies moved out of storage_event_replies.h.
// The header's own file comment explains the thing.
#include "protocol/emit/storage_event_replies.h"

#include <map>
#include <optional>
#include <stdexcept>
#include <string>

namespace aoc::protocol::emit {

namespace {

// Where a stack of a snapshot lies: a stack is in one cell of one container.
struct HeldStack {
        items::Container where;
        uint32_t cell;
        const items::ItemInstance* stack;
};

// The cell of `cells` that holds the stack `id`, if one does.
std::optional<HeldStack> find_in_cells(items::Container where, const std::map<uint32_t, items::ItemInstance>& cells, const std::string& id) {
        for (const auto& entry : cells)
            if (entry.second.id == id) return HeldStack{where, entry.first, &entry.second};
        return std::nullopt;
}

// Where the stack `id` of `before` lies: the backpack, then the worn resource bags in items::kResourceBagSlots order, then the quest storage.
// Equipment is not looked in, a craft takes from none of it (CharacterInventory::take_quantity).
std::optional<HeldStack> find_held_stack(const items::InventorySnapshot& before, const std::string& id) {
        if (const auto held = find_in_cells(items::Container::backpack(), before.backpack, id)) return held;
        for (const auto bag : items::kResourceBagSlots)
            if (const auto held = find_in_cells(items::Container::resource_bag(bag), before.resource_bag(bag), id)) return held;
        return find_in_cells(items::Container::quest(), before.quest, id);
}

}  // namespace

std::vector<ItemStorageEventWire> StorageEventReplies::events(const items::InventorySnapshot& before,
                                                             const items::InventorySnapshot& after,
                                                             const std::string& instigating_client,
                                                             bool whole_stack_on_partial_remove) const {
        using Type = ItemStorageEventCodec::EventType;
        std::vector<ItemStorageEventWire> out;
        const bool whole = whole_stack_on_partial_remove;
        std::vector<ItemStorageEventWire> backpack, equipment;
        diff(backpack, bindings_.backpack, before.backpack, after.backpack, instigating_client, whole);
        diff(equipment, bindings_.equipment, as_slots(before.equipment), as_slots(after.equipment), instigating_client, whole);
        // A worn item that went to the backpack: its equipment Remove follows the backpack Add of the same instance,
        // as retail sends it (docs/inventory-domain.md "Two hands (2026-10-28)": a two-hander over a main hand
        // and an off hand is Remove bp, Add bp, Remove eq, Add bp, Remove eq, Add eq). With one item off this is
        // the order it always had; the equipment events that pair with no Add (the rest) follow.
        const auto instance_of = [](const ItemStorageEventWire& event) -> const std::string& {
            static const std::string none;
            return event.targets.empty() || event.targets[0].slots.empty() ? none : event.targets[0].slots[0].instance_id;
        };
        std::vector<bool> paired(equipment.size());
        for (auto& event : backpack) {
            const bool added = event.event_type == static_cast<uint8_t>(Type::Add);
            const std::string id = added ? instance_of(event) : std::string();
            out.push_back(std::move(event));
            if (id.empty()) continue;
            for (size_t i = 0; i < equipment.size(); ++i) {
                if (paired[i] || equipment[i].event_type != static_cast<uint8_t>(Type::Remove) || instance_of(equipment[i]) != id) continue;
                out.push_back(std::move(equipment[i]));
                paired[i] = true;
                break;
            }
        }
        for (size_t i = 0; i < equipment.size(); ++i)
            if (!paired[i]) out.push_back(std::move(equipment[i]));
        for (const auto bag : items::kResourceBagSlots)
            diff(out, bindings_.resource_bags[items::resource_bag_index(bag)], before.resource_bag(bag),
                 after.resource_bag(bag), instigating_client, whole);
        // The quest storage's (docs/inventory-domain.md "Quest items"). A
        // change there with no quest storage bound is not told as if it were
        // some other container's: the caller re-delivers instead.
        if (before.quest != after.quest) {
            if (!bindings_.quest.ObjectId) throw std::invalid_argument("The quest storage changed and none is bound");
            diff(out, bindings_.quest, before.quest, after.quest, instigating_client, whole);
        }
        return out;
}

std::vector<ItemStorageEventWire> StorageEventReplies::removals(const items::InventorySnapshot& before, const std::vector<Take>& takes,
                                                               const std::string& instigating_client) const {
        using Type = ItemStorageEventCodec::EventType;
        std::vector<ItemStorageEventWire> out;
        std::map<std::string, uint32_t> left;   // what is left of a stack once the takes before this one are made
        for (const auto& take : takes) {
            const auto held = find_held_stack(before, take.id);
            if (!held) throw std::invalid_argument("The stack " + take.id + " to take from is not held");
            if (!take.quantity) throw std::invalid_argument("A take of nothing from the stack " + take.id);
            if (held->where.kind == items::ContainerKind::Quest && !bindings_.quest.ObjectId)
                throw std::invalid_argument("A quest item is taken and no quest storage is bound");
            auto remaining = left.try_emplace(take.id, held->stack->quantity).first;
            if (take.quantity > remaining->second)
                throw std::invalid_argument("The stack " + take.id + " has " + std::to_string(remaining->second) + " left and " +
                                            std::to_string(take.quantity) + " are taken");
            remaining->second -= take.quantity;
            auto remove = event(Type::Remove, binding(held->where), held->cell, *held->stack, take.quantity, instigating_client);
            remove.item->quantity = held->stack->quantity;   // the stack as it was, the count taken in the slot reference
            out.push_back(std::move(remove));
        }
        return out;
}

std::map<uint32_t, items::ItemInstance> StorageEventReplies::as_slots(const std::map<items::EquipSlot, items::ItemInstance>& equipment) {
        std::map<uint32_t, items::ItemInstance> slots;
        for (const auto& [slot, item] : equipment) slots.emplace(static_cast<uint32_t>(slot), item);
        return slots;
}

ItemStorageEventWire StorageEventReplies::event(ItemStorageEventCodec::EventType type, const FIntrepidNetworkGUID& storage,
                                                uint32_t slot, const items::ItemInstance& item, uint32_t quantity,
                                                const std::string& instigating_client) {
        ItemStorageEventWire out;
        out.event_type = static_cast<uint8_t>(type);
        out.source.storage = {};
        out.source.status = ItemStorageEventCodec::kStatusUnset;
        auto wire = ItemInstanceCodec::from_owned(item);
        wire.quantity = quantity;
        out.item = wire;
        out.instigating_client = instigating_client;
        StorageEventContainerWire target;
        target.storage = storage;
        target.slots.push_back({slot, quantity, item.id});
        target.status = ItemStorageEventCodec::kStatusUnset;
        out.targets.push_back(std::move(target));
        return out;
}

void StorageEventReplies::diff(std::vector<ItemStorageEventWire>& out, const FIntrepidNetworkGUID& storage,
                               const std::map<uint32_t, items::ItemInstance>& before,
                               const std::map<uint32_t, items::ItemInstance>& after, const std::string& client,
                               bool whole_stack_on_partial_remove) {
        using Type = ItemStorageEventCodec::EventType;
        std::vector<ItemStorageEventWire> adds;
        for (const auto& [slot, item] : before) {
            const auto now = after.find(slot);
            if (now == after.end() || now->second.id != item.id)
                out.push_back(event(Type::Remove, storage, slot, item, item.quantity, client));
            else if (now->second.quantity < item.quantity) {
                auto remove = event(Type::Remove, storage, slot, item, item.quantity - now->second.quantity, client);
                if (whole_stack_on_partial_remove) remove.item->quantity = item.quantity;
                out.push_back(std::move(remove));
            }
        }
        for (const auto& [slot, item] : after) {
            const auto was = before.find(slot);
            if (was == before.end() || was->second.id != item.id)
                adds.push_back(event(Type::Add, storage, slot, item, item.quantity, client));
            else if (was->second.quantity < item.quantity) {
                // Quantity joining an existing stack: an Add with the stack as it
                // is afterwards and the added amount in the slot reference, as the
                // retail buy-order capture shows. The client's add routine
                // (protocol-ref) merges onto an equal stack and refuses the event
                // when the result exceeds its own stack limit, so the bag's
                // StorageMaxStackSizeModifiers have to be replicated for limits
                // above the item's base.
                auto add = event(Type::Add, storage, slot, item, item.quantity - was->second.quantity, client);
                add.item->quantity = item.quantity;
                adds.push_back(std::move(add));
            }
        }
        for (auto& add : adds) out.push_back(std::move(add));
}

}  // namespace aoc::protocol::emit
