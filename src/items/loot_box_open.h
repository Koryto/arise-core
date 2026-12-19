#pragma once
// Whether a loot box has room to open (docs/crafting.md, "Consumables and
// reward chests"): TryOpenLootBox's own check, made before the table is
// rolled (CL439850 protocol-ref, design generator/
// try_open_lootbox.asm). A box that holds items needs a free 1x1 backpack
// cell; one that holds resources needs every one of its MaxRewardDimensions
// shapes -- 1x1 when it names none -- to fit some worn resource bag. Short of
// either, retail sends its inventory-full message (0x2a) and the box stays.
#include "items/equipment_service.h"
#include "items/item_activation_catalog.h"
#include "items/loot_tables.h"

#include <optional>
#include <string>
#include <vector>
#include <fmt/format.h>

namespace aoc::items {

inline std::optional<std::string> loot_box_room_refusal(const EquipmentService& service, const InventorySnapshot& inventory,
                                                        const LootBoxData& box) {
    if (box.contains_items) {
        bool free = false;
        for (uint32_t cell = 0; cell < inventory.backpack_capacity && !free; ++cell) free = !inventory.backpack.contains(cell);
        if (!free) return std::string("the backpack has no free cell");
    }
    if (box.contains_resources) {
        auto shapes = box.max_reward_dimensions;
        if (shapes.empty()) shapes.emplace_back(1, 1);
        const auto bags = service.resource_bags(inventory);
        for (const auto& [width, height] : shapes) {
            bool fits = false;
            for (const auto& bag : bags) {
                const auto layout = service.bag_layout(bag);
                for (uint32_t cell = 0; cell < bag.capacity() && !fits; ++cell)
                    fits = layout.fits(cell, ItemFootprint{width, height});
                if (fits) break;
            }
            if (!fits) return fmt::format("no worn resource bag has room for a {}x{} reward", width, height);
        }
    }
    return std::nullopt;
}

}  // namespace aoc::items
