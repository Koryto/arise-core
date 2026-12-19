#pragma once

#include "items/inventory_session.h"

namespace aoc::net {

// The inventory half of a paired Reliquary deposit. Validation and removal use
// one loaded revision; a changed slot, item or stack refuses the whole save.
items::InventorySnapshot take_relic_from_back(
    const items::StartingEquipmentCatalog& equipment, items::IInventoryRepository& repository,
    const std::string& owner, const std::string& class_name, uint32_t backpack_capacity,
    const items::ItemInstance& expected);

}  // namespace aoc::net
