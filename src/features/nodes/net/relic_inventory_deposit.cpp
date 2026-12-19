#include "features/nodes/net/relic_inventory_deposit.h"
#include <stdexcept>

namespace aoc::net {

items::InventorySnapshot take_relic_from_back(
    const items::StartingEquipmentCatalog& equipment, items::IInventoryRepository& repository,
    const std::string& owner, const std::string& class_name, uint32_t backpack_capacity,
    const items::ItemInstance& expected) {
    items::InventorySession session(equipment, repository, owner, class_name, backpack_capacity);
    const auto before = session.snapshot();
    const auto back = before.equipment.find(items::EquipSlot::CargoHold);
    if (before.owner_id != owner || expected.quantity != 1 || back == before.equipment.end() ||
        back->second != expected)
        throw std::invalid_argument("The relic on your back changed; try again");
    session.remove_item(expected.id);
    return session.snapshot();
}

}  // namespace aoc::net
