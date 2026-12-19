// Holds the bodies moved out of loot_pile.h.
// The header's own file comment explains the thing.
#include "world/loot_pile.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace aoc::world {

uint8_t LootPile::top_rarity(const items::ItemDefinitionCatalog& catalog) const {
    // CL439850 ULootComponent::UpdateCosmeticData (protocol-ref): when equipment is
    // present, TopRarity reflects only the best equipment rarity (ribbon colour);
    // otherwise the best remaining item rarity (spark colour).
    uint8_t highest = 0;
    uint8_t highest_gear = 0;
    bool has_gear = false;
    for (const auto& [slot, item] : items_) {
        const uint8_t r = catalog.rarity(item.variant.item_id, item.quality);
        highest = std::max(highest, r);
        if (catalog.is_gear(item.variant.item_id)) {
            highest_gear = has_gear ? std::max(highest_gear, r) : r;
            has_gear = true;
        }
    }
    return has_gear ? highest_gear : highest;
}

bool LootPile::has_equipment(const items::ItemDefinitionCatalog& catalog) const {
    for (const auto& [slot, item] : items_)
        if (catalog.is_gear(item.variant.item_id)) return true;
    return false;
}

LootPileItem LootPile::take(uint32_t slot, const std::string& instance_id, const std::string& taker_character_id,
                            uint32_t quantity) {
    // Only an ordinary pile is its owner's alone; anyone may loot a player's (docs/player-death-ashes.md, R2).
    if (taker_character_id.empty() || (kind_ != LootPileKind::Player && taker_character_id != owner_character_id_))
        throw std::invalid_argument("LootPile: not this pile's owner");
    const auto it = items_.find(slot);
    if (it == items_.end() || it->second.instance_id != instance_id)
        throw std::invalid_argument("LootPile: no such slot or instance");
    if (quantity == 0 || quantity > it->second.quantity)
        throw std::invalid_argument("LootPile: bad take quantity");
    if (quantity == it->second.quantity) {
        auto taken = std::move(it->second);
        items_.erase(it);
        return taken;
    }
    it->second.quantity -= quantity;
    if (it->second.instance) it->second.instance->quantity = it->second.quantity;
    auto taken = it->second;
    taken.quantity = quantity;
    if (taken.instance) taken.instance->quantity = quantity;
    return taken;
}

}  // namespace aoc::world
