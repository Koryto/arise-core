// ============================================================================
//  features/caravans/net/crate_rules.cpp -- see crate_rules.h.
// ============================================================================
#include "features/caravans/net/crate_rules.h"
#include "protocol/emit/item_storage_event_codec.h"

#include <fmt/format.h>

namespace aoc::net::crate_rules {

using Status = aoc::protocol::emit::ItemStorageEventCodec::Status;

std::optional<Refusal> slot_exists(const CrateStore& store, uint32_t slot) {
    if (slot < store.capacity()) return std::nullopt;
    return Refusal{Status::InvalidSlot, fmt::format("slot {} is outside the store's {} slots", slot, store.capacity())};
}

// The two functions below index the store: a slot outside it is refused as `slot_exists` refuses it, so that no caller can read past the grid.
std::optional<Refusal> slot_is_free(const CrateStore& store, uint32_t slot) {
    if (auto outside = slot_exists(store, slot)) return outside;
    if (!store.slots[slot]) return std::nullopt;
    if (store.first_free()) return Refusal{Status::InvalidSlot, fmt::format("slot {} holds a crate already", slot)};
    return Refusal{Status::SlotLimitReached, "the store is full"};
}

std::optional<Refusal> slot_holds(const CrateStore& store, uint32_t slot, const std::string& instance) {
    if (auto outside = slot_exists(store, slot)) return outside;
    if (!store.slots[slot]) return Refusal{Status::NoItemInSlot, fmt::format("slot {} of the store is empty", slot)};
    if (store.slots[slot]->id != instance) return Refusal{Status::InvalidItem, fmt::format("slot {} holds another crate than the one the request names", slot)};
    return std::nullopt;
}

std::optional<Refusal> back_holds(const std::optional<items::ItemInstance>& on_back, const std::string& instance) {
    if (!on_back) return Refusal{Status::NoItemInSlot, "no crate is on the back"};
    if (on_back->id != instance) return Refusal{Status::InvalidItem, "the crate on the back is not the one the request names"};
    if (!on_back->creation) return Refusal{Status::InvalidItem, "the crate on the back has no creation state to put on the wire"};
    return std::nullopt;
}

std::optional<Refusal> back_is_free(bool carries_a_crate) {
    if (!carries_a_crate) return std::nullopt;
    return Refusal{Status::InvalidSlot, "the back carries a crate already"};
}

std::optional<Refusal> crate_can_be_told(const items::ItemInstance& crate) {
    if (crate.creation) return std::nullopt;
    return Refusal{Status::InvalidItem, "the crate has no creation state to put on the wire"};
}

}  // namespace aoc::net::crate_rules
