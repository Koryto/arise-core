#pragma once
// The items a vendor offer takes besides its coin (VendorListing::item_costs): retail's VendorOffer with a second
// cost, as the Barracks' NodeSiegeContract offer has it -- Money 10,000,000 and one Notarized Siege Contract, the
// NodeSiegeContract currency's ItemOverride (design generator). The takes come from
// the stacks held where a craft takes its reagents (the backpack, then the worn resource bags,
// station_craft.h detail::held_stacks), and GameServer::buy_from_vendor stores them in the step of the debit and the
// goods, so a purchase is either all of it or none of it.

#include "items/inventory.h"
#include "items/inventory_session.h"
#include "world/station_craft.h"
#include "world/vendor_catalog.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::world {

/// What a cart's item costs come to: `quantity` of `item`, summed over its lines.
struct VendorItemNeed {
    uint64_t item = 0;
    uint64_t quantity = 0;
};

/// Adds `units` of a listing's item costs to `needs` (one entry an item).
inline void add_vendor_item_costs(std::vector<VendorItemNeed>& needs, const VendorListing& listing, uint32_t units) {
    for (const auto& cost : listing.item_costs) {
        auto it = std::find_if(needs.begin(), needs.end(), [&](const VendorItemNeed& n) { return n.item == cost.item; });
        if (it == needs.end()) it = needs.insert(needs.end(), VendorItemNeed{cost.item, 0});
        it->quantity += static_cast<uint64_t>(cost.quantity) * units;
    }
}

/// How many of `item` the stacks hold, where the takes come from.
inline uint64_t vendor_item_held(const items::InventorySnapshot& inventory, uint64_t item) {
    uint64_t held = 0;
    for (const auto* stack : detail::held_stacks(inventory, item)) held += stack->quantity;
    return held;
}

/// The takes for `needs` off the stacks held, the first stack first (one `items::InventorySession::Take` a stack, the
/// shape a craft's takes have); nullopt when an item is held short (the first short item in `short_item`).
inline std::optional<std::vector<items::InventorySession::Take>> plan_vendor_item_takes(const items::InventorySnapshot& inventory,
                                                                                         const std::vector<VendorItemNeed>& needs,
                                                                                         uint64_t* short_item = nullptr) {
    std::vector<items::InventorySession::Take> out;
    for (const auto& need : needs) {
        uint64_t left = need.quantity;
        for (const auto* stack : detail::held_stacks(inventory, need.item)) {
            if (!left) break;
            const auto n = static_cast<uint32_t>(std::min<uint64_t>(left, stack->quantity));
            if (!n) continue;
            out.push_back({stack->id, n});
            left -= n;
        }
        if (left) {
            if (short_item) *short_item = need.item;
            return std::nullopt;
        }
    }
    return out;
}

}  // namespace aoc::world
