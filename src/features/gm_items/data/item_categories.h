#pragma once
// The GM item directory's categories (docs/mod-protocol.md "gm:"): "<Filter>.<Subgroup>". The filter is the game's own item grouping,
// EInventoryFilterType (ItemDefinition::inventory_filter, design/item-inventory-filters.json), with All shown as "Other". The subgroup is
// one level of the item's first "Item.*" tag (ItemDefinition::item_type_tags): the first level that is not a generic prefix (Gear,
// Resource, Crate, Consumable) or the filter's own name -- Item.Gear.Weapon.Shield under Weapon is "Shield", Item.Resource.Raw.Reagent under Material
// is "Raw", Item.Fuel is "Fuel" -- "Other" when no level is left or the item has no tag. Case-blind on "Item." and on the levels, because
// the six Glint certificates carry "item.resource.cert"; the first letter of the level is capitalised.
#include "items/item_definition_catalog.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace aoc::gm_items {

/// The name a window shows: the client's display name, the record name when none is exported (84 records).
inline const std::string& shown_name(const aoc::items::ItemDefinition& def) {
    return def.display_name.empty() ? def.name : def.display_name;
}

/// The filter as a category shows it: its enum name, "Other" for All.
inline std::string filter_label(aoc::items::InventoryFilter filter) {
    return filter == aoc::items::InventoryFilter::All ? "Other" : std::string(aoc::items::kInventoryFilterNames[static_cast<size_t>(filter)]);
}

inline std::string subgroup_of(const aoc::items::ItemDefinition& def) {
    const auto lower_eq = [](std::string_view a, std::string_view b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); });
    };
    const std::string_view filter = aoc::items::kInventoryFilterNames[static_cast<size_t>(def.inventory_filter)];
    for (const auto& tag : def.item_type_tags) {
        if (tag.size() < 6 || !lower_eq(std::string_view(tag).substr(0, 5), "item.")) continue;
        for (size_t at = 5; at < tag.size();) {
            auto end = tag.find('.', at);
            if (end == std::string::npos) end = tag.size();
            const std::string_view level(tag.data() + at, end - at);
            at = end + 1;
            if (level.empty() || lower_eq(level, "Gear") || lower_eq(level, "Resource") || lower_eq(level, "Crate") || lower_eq(level, "Consumable") || lower_eq(level, filter)) continue;
            std::string out(level);
            out[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
            return out;
        }
        break;  // the first Item.* tag decides, even when it has no level left
    }
    return "Other";
}

inline std::string category_of(const aoc::items::ItemDefinition& def) {
    return filter_label(def.inventory_filter) + "." + subgroup_of(def);
}

/// Every category with the number of records in it: by filter in the enum's order, then by subgroup name.
inline std::vector<std::pair<std::string, size_t>> categories(const aoc::items::ItemDefinitionCatalog& catalog) {
    std::map<std::pair<uint8_t, std::string>, size_t> counts;
    for (const auto& [id, def] : catalog.all()) ++counts[{static_cast<uint8_t>(def.inventory_filter), subgroup_of(def)}];
    std::vector<std::pair<std::string, size_t>> out;
    for (const auto& [key, count] : counts) out.emplace_back(filter_label(static_cast<aoc::items::InventoryFilter>(key.first)) + "." + key.second, count);
    return out;
}

/// The records of one category, by shown name, then id.
inline std::vector<uint64_t> items_in(const aoc::items::ItemDefinitionCatalog& catalog, const std::string& category) {
    std::vector<uint64_t> ids;
    for (const auto& [id, def] : catalog.all()) if (category_of(def) == category) ids.push_back(id);
    std::sort(ids.begin(), ids.end(), [&](uint64_t a, uint64_t b) {
        const auto& x = shown_name(catalog.at(a));
        const auto& y = shown_name(catalog.at(b));
        return x != y ? x < y : a < b;
    });
    return ids;
}

}  // namespace aoc::gm_items
