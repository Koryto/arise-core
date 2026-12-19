// The 302 ClientUpdateItemDurability and the 685 repair cart (net/durability_wire.h, docs/durability.md "The
// wire"): bodies only, the comments and the retail evidence are on the declarations.
#include "net/durability_wire.h"

#include "protocol/emit/character_guid_codec.h"

#include <algorithm>
#include <cstdio>

namespace aoc::net {

std::vector<protocol::emit::ItemDurability> worn_durability_entries(
        const std::vector<items::DurabilityChange>& changes, std::vector<std::string>* unshown) {
    std::vector<protocol::emit::ItemDurability> entries;
    for (const auto& change : changes) {
        const auto guid = protocol::emit::CharacterGuidCodec::parse(change.id);
        if (!guid) {
            if (unshown) unshown->push_back(change.id);
            continue;
        }
        protocol::emit::ItemDurability entry;
        entry.item_guid = *guid;
        entry.slot = change.in_backpack ? static_cast<int32_t>(change.backpack_slot)
                                        : static_cast<int32_t>(change.slot);
        entry.durability = change.after;
        entries.push_back(entry);
    }
    return entries;
}

std::vector<std::string> worn_ids_for_cart(const items::InventorySnapshot& inventory,
                                           const std::vector<std::array<uint32_t, 4>>& guids,
                                           std::vector<std::string>* skipped) {
    std::vector<std::string> ids;
    for (const auto& guid : guids) {
        const auto match = [&](const auto& entry) {
            return protocol::emit::CharacterGuidCodec::parse(entry.second.id) ==
                   std::optional<std::array<uint32_t, 4>>(guid);
        };
        if (const auto worn = std::find_if(inventory.equipment.begin(), inventory.equipment.end(), match);
            worn != inventory.equipment.end()) {
            ids.push_back(worn->second.id);
        } else if (const auto carried = std::find_if(inventory.backpack.begin(), inventory.backpack.end(), match);
                   carried != inventory.backpack.end()) {
            ids.push_back(carried->second.id);
        } else if (skipped) {
            char text[33];
            std::snprintf(text, sizeof text, "%08x%08x%08x%08x", guid[0], guid[1], guid[2], guid[3]);
            skipped->push_back(std::string(text) + ": not carried");
        }
    }
    return ids;
}

std::optional<protocol::emit::BunchWriter> worn_durability_parameters(
        const protocol::emit::ObjectReference& equipment, const std::vector<items::DurabilityChange>& changes,
        std::vector<std::string>* unshown) {
    const auto entries = worn_durability_entries(changes, unshown);
    if (entries.empty()) return std::nullopt;
    return protocol::emit::ItemDurabilityCodec::parameters(equipment, entries);
}

}  // namespace aoc::net
