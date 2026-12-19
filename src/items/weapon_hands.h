#pragma once
// The two hands of a weapon set, and when an item holds both of them.
//
// A character has two weapon sets: melee (Primary 15 / Secondary 16) and
// ranged (Ranged 17 / RangedOffHand 18). Whether an item is two-handed is read
// from its EquipSlots and nothing else: the client's held-set refresh
// (protocol-ref) draws the main item in the off hand exactly when its EquipSlots
// names the off slot (docs/held-items-wire.md:244-246, the Spellbook's [17, 18]
// is the example); the tag plays no part in it. So an item that
// names both hands of a set is two-handed; the four Merrymaker staves ([15] +
// Slot.2Hand) are one-handed here, and a Focus ([16, 18]) is off-hand only.
// docs/inventory-domain.md "Two hands (2026-10-28)".
//
// Header-only and free of the item catalog on purpose: the caller reads the
// record's equip_slots, this only reads them (EquipmentService is the one
// includer).
#include "items/inventory.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::items {

struct WeaponSet { EquipSlot main, off; };

inline constexpr WeaponSet kMeleeHands{EquipSlot::Primary, EquipSlot::Secondary};
inline constexpr WeaponSet kRangedHands{EquipSlot::Ranged, EquipSlot::RangedOffHand};

/// The set `slot` is a hand of, none for any other slot.
inline std::optional<WeaponSet> weapon_set_of(EquipSlot slot) {
    if (slot == kMeleeHands.main || slot == kMeleeHands.off) return kMeleeHands;
    if (slot == kRangedHands.main || slot == kRangedHands.off) return kRangedHands;
    return std::nullopt;
}

/// Whether an item with these EquipSlots (ItemDefinition::equip_slots) names
/// both hands of `set`: it is held in the main hand and takes the off hand too.
inline bool two_handed(const std::vector<uint8_t>& equip_slots, WeaponSet set) {
    const auto names = [&](EquipSlot s) {
        return std::find(equip_slots.begin(), equip_slots.end(), static_cast<uint8_t>(s)) != equip_slots.end();
    };
    return names(set.main) && names(set.off);
}

}  // namespace aoc::items
