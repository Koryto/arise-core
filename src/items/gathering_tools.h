#pragma once
// The five gathering tools a character wears, and when one has been put on:
// what the crafting tutorials' "Equip a Tool" objective waits for (story
// quests 1440-1443, EventNotification ToolEquipped; GameServer's
// `story_tool_put_on`, story_quests.inl). A tool goes on two ways and both
// ask this: dragged into its slot (ServerRequestStorageEvent,
// EquipmentService::apply_move) or right-clicked in the backpack
// (ServerActivateItem, EquipmentService::activate_item).
#include "items/inventory.h"

#include <array>

namespace aoc::items {

/// The equipment slots of the pickaxe, axe, sickle, fishing rod and hunting
/// bow (inventory.h's EquipSlot; the same numbering Gathering::start_
/// interaction looks a harvest's tool up by).
inline constexpr std::array<EquipSlot, 5> kGatheringToolSlots{EquipSlot::Pickaxe, EquipSlot::Axe, EquipSlot::Sickle,
                                                              EquipSlot::FishingRod, EquipSlot::HuntingBow};

/// Whether `after` wears a gathering tool `before` did not: one in a tool
/// slot that was empty, or in place of another tool (the instance ids
/// differ). Taking a tool off, or a change to any other slot, is not.
inline bool gathering_tool_put_on(const InventorySnapshot& before, const InventorySnapshot& after) {
    for (const auto slot : kGatheringToolSlots) {
        const auto now = after.equipment.find(slot);
        if (now == after.equipment.end()) continue;
        const auto was = before.equipment.find(slot);
        if (was == before.equipment.end() || was->second.id != now->second.id) return true;
    }
    return false;
}

/// Whether `inventory` wears any gathering tool now: what a ToolEquipped objective that starts (or wakes)
/// with the tool already on is owed (GameServer::reconcile_story_worn_tool).
bool gathering_tool_worn(const InventorySnapshot& inventory);

}  // namespace aoc::items
