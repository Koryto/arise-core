// The Rowboat out and the item it came from (docs/boats.md "Rowboat cleanup").
//
// BP_RowBoatBase's class default bDestroyIfCreatureOwnerInvalid (client
// record) ties the boat to its owner; here the owner is the player holding
// the item. When the item has gone (traded, destroyed, dropped, banked) the
// boat is put away. The check reads the stored inventory, so it runs at most
// once every kRowboatItemCheck rather than every tick.
#pragma once

#include "items/inventory.h"
#include "net/character/character_position.h"

#include <chrono>
#include <cmath>
#include <string>

namespace aoc::net {

/// How often a Rowboat out looks for its item (INFERRED: retail's own check is
/// server-side and not on the wire; 5 s keeps the stored inventory reads few).
inline constexpr std::chrono::seconds kRowboatItemCheck{5};

/// Whether the inventory still holds the Rowboat item `item_id`: in the
/// backpack, worn, or in a worn resource bag.
inline bool rowboat_item_held(const aoc::items::InventorySnapshot& inventory, const std::string& item_id) {
    for (const auto& [slot, item] : inventory.backpack)
        if (item.id == item_id) return true;
    for (const auto& [slot, item] : inventory.equipment)
        if (item.id == item_id) return true;
    for (const auto& [bag, items] : inventory.resource_bags)
        for (const auto& [slot, item] : items)
            if (item.id == item_id) return true;
    return false;
}

/// Whether a teleport took the Rowboat's owner away from it: put down more than `radius_cm` from the boat (3D), the
/// distance a Rowboat nobody rides is left behind at (kMountDesummonDistanceCm). A short pull -- a grapple's few
/// metres, a teleport that puts the owner back beside the boat -- keeps it out, as walking that far would.
/// `apart_cm`, when given, is set to that distance if the answer is true (a caller that logs it does not measure twice)
/// and left alone otherwise.
inline bool rowboat_owner_moved_away(const CharacterPosition& owner, const CharacterPosition& boat, double radius_cm,
                                     double* apart_cm = nullptr) {
    const double dx = owner[0] - boat[0], dy = owner[1] - boat[1], dz = owner[2] - boat[2];
    const double squared = dx * dx + dy * dy + dz * dz;
    if (squared <= radius_cm * radius_cm) return false;
    if (apart_cm) *apart_cm = std::sqrt(squared);
    return true;
}

}  // namespace aoc::net
