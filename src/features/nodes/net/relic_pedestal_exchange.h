#pragma once

#include "items/equipment_service.h"
#include "world/dialogue_catalog.h"

namespace aoc::net {

// A pedestal's required keys and granted relic are one inventory change. Plan
// every take before asking craft_items to place the outputs and save once.
items::EquipmentService::CraftResult exchange_relic_pedestal_items(
    const items::EquipmentService& equipment, items::IInventoryRepository& repository,
    const std::string& owner, const std::string& class_name, uint32_t backpack_capacity,
    const std::vector<world::DialogueAction::Remove>& removes,
    const std::vector<items::EquipmentService::CraftOutput>& outputs,
    const std::function<std::string()>& new_id, uint64_t creation_time);

}  // namespace aoc::net
