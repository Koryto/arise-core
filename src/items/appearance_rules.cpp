// Holds the bodies moved out of appearance_rules.h.
// The header's own file comment explains the thing.
#include "items/appearance_rules.h"

#include <algorithm>

namespace aoc::items {

std::vector<world::HeldItemEntry> held_item_appearance(const InventorySnapshot& inventory) {
    std::vector<world::HeldItemEntry> entries;
    for (const auto& [slot, item] : inventory.equipment) {
        const auto index = static_cast<uint8_t>(slot);
        if (!weapon_slot(index)) continue;
        const auto skin = inventory.equipment.find(cosmetic_of_weapon(slot));
        const auto& shown = skin == inventory.equipment.end() ? item : skin->second;
        const uint64_t combat_guid = skin == inventory.equipment.end() ? 0ULL : item.variant.item_id;
        world::HeldItemEntry entry{index, shown.variant.item_id,
                                   static_cast<uint8_t>((std::min)(item.enchantment, 255u)), combat_guid};
        entry.validate();
        entries.push_back(entry);
    }
    for (uint8_t index = 26; index <= 41; ++index) {
        if (!tool_slot(index)) continue;
        const auto worn = inventory.equipment.find(static_cast<EquipSlot>(index));
        world::HeldItemEntry entry{index, worn == inventory.equipment.end() ? 0 : worn->second.variant.item_id,
                                   worn == inventory.equipment.end() ? uint8_t{0}
                                       : static_cast<uint8_t>((std::min)(worn->second.enchantment, 255u))};
        entry.validate();
        entries.push_back(entry);
    }
    return entries;
}

std::vector<world::AppearanceEntry> equipment_appearance(const InventorySnapshot& inventory,
                                                         AppearanceVisibility visible) {
    std::vector<world::AppearanceEntry> entries;
    uint64_t head_costume_appearance_id = 0;
    if (const auto it = inventory.equipment.find(EquipSlot::Costume); it != inventory.equipment.end()) {
        head_costume_appearance_id = head_only_costume_appearance_id(it->second.variant.item_id);
    }
    if (head_costume_appearance_id != 0 && !visible.hides(EquipSlot::Helmet)) {
        world::AppearanceEntry entry{head_costume_appearance_id, kItemDesignTypeId, 0,
                                     static_cast<uint8_t>(EquipSlot::Helmet)};
        entry.validate();
        entries.push_back(entry);
    }
    for (const auto& [slot, item] : inventory.equipment) {
        if (head_costume_appearance_id != 0 && (slot == EquipSlot::Costume || slot == EquipSlot::Helmet)) continue;
        const auto index = static_cast<uint8_t>(slot);
        if (held_item_slot(index) || jewelry_slot(index) || mount_cosmetic_slot(index) || artisan_clothing_slot(index) ||
            visible.hides(slot)) continue;
        world::AppearanceEntry entry{item.variant.item_id, kItemDesignTypeId,
                                     static_cast<uint8_t>((std::min)(item.enchantment, 255u)), index};
        entry.validate();
        entries.push_back(entry);
    }
    return entries;
}

}  // namespace aoc::items
