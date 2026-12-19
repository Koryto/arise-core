#pragma once
// Which custom item (items/items_tuning.h) a parked toggle may put on again: the one the config lists NOW for the parked base
// item, and only while the character still holds a marked copy in its backpack -- the same marker `custom_item_of` reads when the
// item is used. A scroll handed on, dropped or sold leaves the toggle with nobody; a factor lowered in the file is the new one.
#include <cstdint>

#include "items/inventory.h"
#include "items/items_tuning.h"

namespace aoc::effects_persist {

/// The listed custom item whose base item is `base_item_id` and of which `inventory`'s backpack holds a marked copy; null for none.
/// Its factor of 1 is no toggle (`custom_xp_multiplier` skips it), so null too.
inline const aoc::items::CustomItem* held_custom_item(const std::vector<aoc::items::CustomItem>& list,
                                                       const aoc::items::InventorySnapshot& inventory, uint64_t base_item_id) {
    for (const auto& [slot, instance] : inventory.backpack) {
        const auto* custom = aoc::items::custom_item_of(list, instance);
        if (custom && custom->base_item_id == base_item_id && custom->xp_multiplier != 1.0) return custom;
    }
    return nullptr;
}

}  // namespace aoc::effects_persist
