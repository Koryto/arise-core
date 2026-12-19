// Item durability's rules (items/durability.h, docs/durability.md): bodies only, the comments and the retail
// evidence are on the declarations.
#include "items/durability.h"

#include "items/item_creation_rules.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace aoc::items {

std::optional<float> max_durability(const ItemDefinitionCatalog& definitions, const ItemInstance& item) {
    if (!item.creation) return std::nullopt;
    try {
        if (!definitions.at(item.variant.item_id).stats.contains(ItemCreationRules::kMaxDurability)) return std::nullopt;
        const auto value =
            definitions.stat_value(item.variant.item_id, ItemCreationRules::kMaxDurability, item.creation->quality);
        if (!value || !std::isfinite(*value) || *value <= 0.0f) return std::nullopt;
        return value;
    } catch (const std::invalid_argument&) {
        return std::nullopt;
    }
}

float created_durability(const ItemDefinitionCatalog& definitions, uint64_t item_id, uint32_t quality) {
    try {
        // The creation time changes nothing an item is made with; it only has
        // to be one, which `ItemCreationState::validate` asks of it.
        const auto made = ItemCreationRules(definitions).create(item_id, 1, quality);
        return made ? made->durability : 0.0f;
    } catch (const std::exception&) {
        return 0.0f;
    }
}

bool is_broken(const ItemDefinitionCatalog& definitions, const ItemInstance& item) {
    return item.creation && item.creation->durability <= 0.0f && max_durability(definitions, item).has_value();
}

bool death_wears_slot(EquipSlot slot) {
    const auto value = static_cast<uint8_t>(slot);
    return value >= 1 && value <= 21;
}

double universal_durability_loss(double max_durability, double rate) {
    const double loss = max_durability * rate;
    return loss < 1.0 ? 1.0 : loss;
}

float whole_points(double loss) {
    if (!std::isfinite(loss) || loss <= 0.0) return 0.0f;
    return static_cast<float>(std::floor(loss));
}

bool death_wear_due(bool dead, std::chrono::steady_clock::time_point died_at,
                    const std::optional<std::chrono::steady_clock::time_point>& settled_for) {
    return dead && (!settled_for || *settled_for != died_at);
}

std::vector<DurabilityChange> plan_death_wear(
        const ItemDefinitionCatalog& definitions, const InventorySnapshot& inventory,
        const std::function<double(const ItemInstance& item, float max_durability)>& loss) {
    std::vector<DurabilityChange> changes;
    for (const auto& [slot, item] : inventory.equipment) {
        if (!death_wears_slot(slot) || !item.creation) continue;
        const auto max = max_durability(definitions, item);
        if (!max) continue;
        const float before = item.creation->durability;
        if (before <= 0.0f) continue;  // broken already: nothing left to take
        const float points = whole_points(loss(item, *max));
        if (points <= 0.0f) continue;
        changes.push_back({slot, item.id, before, before > points ? before - points : 0.0f});
    }
    return changes;
}

std::vector<DurabilityChange> plan_repair(const ItemDefinitionCatalog& definitions,
                                          const InventorySnapshot& inventory,
                                          const std::vector<std::string>& ids,
                                          std::vector<std::string>* skipped) {
    std::vector<DurabilityChange> changes;
    const auto skip = [&](const std::string& id, const char* why) {
        if (skipped) skipped->push_back(id + ": " + why);
    };
    for (const auto& id : ids) {
        const ItemInstance* item = nullptr;
        EquipSlot worn_slot = EquipSlot::Helmet;
        bool in_backpack = false;
        uint32_t backpack_slot = 0;
        const auto worn = std::find_if(inventory.equipment.begin(), inventory.equipment.end(),
                                       [&](const auto& entry) { return entry.second.id == id; });
        if (worn != inventory.equipment.end()) {
            worn_slot = worn->first;
            item = &worn->second;
        } else {
            const auto carried = std::find_if(inventory.backpack.begin(), inventory.backpack.end(),
                                              [&](const auto& entry) { return entry.second.id == id; });
            if (carried == inventory.backpack.end()) { skip(id, "not carried"); continue; }
            in_backpack = true;
            backpack_slot = carried->first;
            item = &carried->second;
        }
        const auto max = max_durability(definitions, *item);
        if (!max) { skip(id, "has no durability"); continue; }
        const float before = item->creation->durability;
        if (before >= *max) { skip(id, "is not worn down"); continue; }
        if (std::any_of(changes.begin(), changes.end(), [&](const DurabilityChange& c) { return c.id == id; })) continue;
        changes.push_back({worn_slot, id, before, *max, in_backpack, backpack_slot});
    }
    return changes;
}

}  // namespace aoc::items
