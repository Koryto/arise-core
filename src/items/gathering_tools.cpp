#include "items/gathering_tools.h"

namespace aoc::items {

bool gathering_tool_worn(const InventorySnapshot& inventory) {
    for (const auto slot : kGatheringToolSlots)
        if (inventory.equipment.find(slot) != inventory.equipment.end()) return true;
    return false;
}

}  // namespace aoc::items
