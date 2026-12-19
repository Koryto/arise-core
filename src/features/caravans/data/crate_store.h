#pragma once
// ============================================================================
//  features/caravans/data/crate_store.h
//
//  What a trade wagon holds in its crate store (docs/caravans.md M7.3): the crates in their slots, each the instance that left the
//  player's back -- its guid, CrateGuid, node, quality and creation -- so that the crate that comes out is the one that went in, the way
//  items::MuleCargo holds the two a mule carries. The store belongs to the vehicle (`StabledVehicle::crates`): a wagon stands with it, and its rows
//  are item.stabled_vehicle_crates (docs/caravans.md M7.4 slice 5 part 2). A plain struct on purpose -- the rules are CaravanCargo's
//  (features/caravans/net/caravan_cargo.h) and CratePacking's -- so that the storage layer reads and writes this and nothing else.
// ============================================================================
#include "items/inventory.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

struct CrateStore {
    /// The grid, Caravan_CapacityWidth x Caravan_CapacityHeight (BasicCaravan::kCrateStoreWidth, kCrateStoreHeight): the container's
    /// Dimension on the wire. Slot s is `slots[s]`; a row of three is the only shape any capture shows.
    uint16_t width = 0, height = 0;
    std::vector<std::optional<items::ItemInstance>> slots;

    /// A store of `width` x `height` empty slots.
    static CrateStore of_size(uint16_t width, uint16_t height) {
        CrateStore out;
        out.width = width;
        out.height = height;
        out.slots.resize(static_cast<size_t>(width) * height);
        return out;
    }

    size_t capacity() const { return slots.size(); }

    /// How many slots hold a crate.
    size_t held() const {
        size_t count = 0;
        for (const auto& slot : slots) count += slot.has_value();
        return count;
    }

    /// The slot that holds the instance `id`, nothing when none does.
    std::optional<size_t> find(const std::string& id) const {
        for (size_t slot = 0; slot < slots.size(); ++slot)
            if (slots[slot] && slots[slot]->id == id) return slot;
        return std::nullopt;
    }

    /// The first empty slot, nothing when the store is full.
    std::optional<size_t> first_free() const {
        for (size_t slot = 0; slot < slots.size(); ++slot)
            if (!slots[slot]) return slot;
        return std::nullopt;
    }

    bool operator==(const CrateStore&) const = default;
};

}  // namespace aoc::net
