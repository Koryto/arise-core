#include "features/nodes/net/relic_pedestal_exchange.h"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace aoc::net {

items::EquipmentService::CraftResult exchange_relic_pedestal_items(
    const items::EquipmentService& equipment, items::IInventoryRepository& repository,
    const std::string& owner, const std::string& class_name, uint32_t backpack_capacity,
    const std::vector<world::DialogueAction::Remove>& removes,
    const std::vector<items::EquipmentService::CraftOutput>& outputs,
    const std::function<std::string()>& new_id, uint64_t creation_time) {
    auto inventory = repository.load(owner);
    if (!inventory) throw std::invalid_argument("The bags could not be read");
    std::vector<items::InventorySession::Take> takes;
    std::vector<std::string> given_up;
    for (const auto& remove : removes) {
        uint64_t left = remove.all ? std::numeric_limits<uint64_t>::max() : remove.quantity;
        uint64_t taken = 0;
        if (const auto back = inventory->equipment.find(items::EquipSlot::CargoHold);
            back != inventory->equipment.end() && back->second.variant.item_id == remove.item && left) {
            const uint32_t quantity = std::max(1u, back->second.quantity);
            given_up.push_back(back->second.id);
            left -= std::min<uint64_t>(left, quantity);
            taken += quantity;
            inventory->equipment.erase(back);
        }
        std::vector<items::InventorySession::Take> carried;
        inventory->for_each_carried([&](const items::ItemInstance& stack) {
            if (!left || stack.variant.item_id != remove.item || !stack.quantity) return;
            const auto quantity = static_cast<uint32_t>(std::min<uint64_t>(stack.quantity, left));
            carried.push_back({stack.id, quantity});
            left -= quantity;
            taken += quantity;
        });
        if (taken < remove.quantity) throw std::invalid_argument("Not enough items for this exchange");
        for (const auto& take : carried) {
            inventory->take_carried(take.id, take.quantity);
            takes.push_back(take);
        }
    }
    return equipment.craft_items(owner, class_name, backpack_capacity, takes, outputs, new_id, creation_time,
                                 given_up);
}

}  // namespace aoc::net
