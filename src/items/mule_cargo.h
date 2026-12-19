#pragma once
// What a crate mule carries (docs/trading.md 4.6, M3): a crate in each of its
// two saddle bags, the instance that left the player's back -- its GUID,
// CrateGuid, node, quality and creation -- so the crate that comes out is the
// one that went in.
//
// The cargo is stored with the mule item, not with the mule standing in the
// world (migration 41, storage/postgres/mule_cargo_store.h), so a relog finds
// it there. A mule that despawns -- dismissed, replaced, failed to spawn, its
// owner dead or gone -- lays its crates on the ground where it stood and its
// bags are stored empty (world/mule_cargo_drop.h, the user's rule of
// 2026-10-03); with config/trade.json's `mule_despawn_drops_crates` off, a
// dismissed mule takes its bags along and brings them back at the next
// summon. Retail's rule for a dismissed mule is not captured
// (docs/trading.md section 6). A character's mules are told apart by their
// item record, so two copies of one mule item share their bags.
#include "items/inventory.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>

namespace aoc::items {

struct MuleCargo {
    static constexpr size_t kBags = 2;
    std::array<std::optional<ItemInstance>, kBags> bags;

    /// How many bags hold a crate: EMuleStorageState's Empty, Half, Full.
    size_t loaded() const {
        size_t count = 0;
        for (const auto& bag : bags) count += bag.has_value();
        return count;
    }
    bool empty() const { return loaded() == 0; }
    std::array<bool, kBags> loaded_bags() const { return {bags[0].has_value(), bags[1].has_value()}; }
    bool operator==(const MuleCargo&) const = default;
};

/// A character's mules, by the mule's item record (world::MountClass::item_id).
using MuleCargoHold = std::map<uint64_t, MuleCargo>;

}  // namespace aoc::items
