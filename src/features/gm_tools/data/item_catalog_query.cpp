#include "features/gm_tools/data/item_catalog_query.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <map>
#include <vector>

namespace aoc::gm_tools {

namespace {

std::string to_lower_ascii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (unsigned char c : text) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool istarts_with(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && iequals(text.substr(0, prefix.size()), prefix);
}

std::string tail_after_last_dot(std::string_view tag) {
    const auto dot = tag.rfind('.');
    return dot == std::string_view::npos ? std::string(tag) : std::string(tag.substr(dot + 1));
}

int match_rank(std::string_view haystack_lower, std::string_view needle_lower) {
    const auto pos = haystack_lower.find(needle_lower);
    if (pos == std::string_view::npos) return -1;
    if (haystack_lower.size() == needle_lower.size()) return 0;
    if (pos == 0) return 1;
    if (haystack_lower[pos - 1] == ' ' || haystack_lower[pos - 1] == '_') return 2;
    return 3;
}

}  // namespace

ItemCatalogQuery::ItemCatalogQuery(const items::ItemDefinitionCatalog& catalog)
    : catalog_(catalog) {}

std::string_view ItemCatalogQuery::equip_slot_name(uint8_t slot) {
    static constexpr std::array<std::string_view, 83> kSlotNames = {
        "Head", "Helmet", "Chest", "Wrists", "Hands", "Legs", "Feet", "Shoulders",
        "Back", "Belt", "Ring R", "Ring L", "Necklace", "Ear R", "Ear L",
        "Primary", "Secondary", "Ranged", "Ranged OH", "Shirt", "Undergarment",
        "Tool Belt", "Face", "Resource Bag 0", "Resource Bag 1", "Resource Bag 2",
        "Pickaxe", "Pan", "Drill", "Axe", "Saw", "Tap", "Scythe", "Sickle",
        "Shears", "Fishing Rod", "Harpoon", "Net", "Bow", "Bait", "Trap", "Crowbar",
        "Chassis", "Carriage", "Wheels", "Beast of Burden", "Harness", "Vehicle Armor",
        "Utility 1", "Utility 2", "Utility 3", "Utility 4", "Utility 5",
        "Cargo Hold", "Ballista", "Hull", "Helm", "Radar", "Rudder", "Sail", "Mast",
        "Figurehead", "Auxiliary 1", "Auxiliary 2", "Auxiliary 3", "Auxiliary 4",
        "Auxiliary 5", "Auxiliary 6", "Auxiliary 7", "Auxiliary 8",
        "Ground Mount Skin", "Costume", "Flying Mount Skin", "Aquatic Mount Skin",
        "Fishing Lure", "Primary Skin", "Secondary Skin", "Ranged Skin",
        "Ranged OH Skin", "Cloak Skin", "Caravan Skin", "Boat Skin", "None",
    };
    if (slot < kSlotNames.size()) return kSlotNames[slot];
    return "Unknown";
}

std::string_view ItemCatalogQuery::inventory_filter_name(items::InventoryFilter filter) {
    const auto idx = static_cast<size_t>(filter);
    if (idx < items::kInventoryFilterNames.size()) return items::kInventoryFilterNames[idx];
    return "All";
}

std::string ItemCatalogQuery::readable_label(const items::ItemDefinition& def) {
    return !def.display_name.empty() ? def.display_name : def.name;
}

bool ItemCatalogQuery::is_dev_record(std::string_view record_name) {
    static constexpr std::array<std::string_view, 6> kPrefixes = {
        "GM_", "TEST_", "DEBUG_", "NOTUSED_", "RETIRED_", "DEV_",
    };
    return std::any_of(kPrefixes.begin(), kPrefixes.end(),
                       [&](std::string_view p) { return istarts_with(record_name, p); });
}

bool ItemCatalogQuery::is_carried_on_back(const items::ItemDefinition& def) {
    return std::find(def.equip_slots.begin(), def.equip_slots.end(), kCargoHoldSlot) !=
           def.equip_slots.end();
}

std::pair<std::string, std::string> ItemCatalogQuery::classify(const items::ItemDefinition& def) {
    std::string gathering;
    std::string crafting;
    for (const auto& tag : def.item_type_tags) {
        if (gathering.empty() && tag.rfind("Artisanship.Gathering.", 0) == 0)
            gathering = tail_after_last_dot(tag);
        if (crafting.empty() && tag.rfind("Artisanship.Crafting.", 0) == 0)
            crafting = tail_after_last_dot(tag);
    }
    for (const auto& tag : def.item_type_tags) {
        if (tag.rfind("Item.Gear.Weapon.", 0) == 0) return {"Weapon", tail_after_last_dot(tag)};
        if (tag.rfind("Item.Gear.Armor.", 0) == 0) return {"Armor", tail_after_last_dot(tag)};
        if (tag.rfind("Item.Gear.Accessory.", 0) == 0) return {"Accessory", tail_after_last_dot(tag)};
        if (tag.rfind("Item.Gear.Artisan.", 0) == 0) return {"Artisan gear", tail_after_last_dot(tag)};
        if (tag == "Item.Consumable.Recipe") return {"Recipe", crafting.empty() ? "Other" : crafting};
        if (tag.rfind("Item.Consumable.", 0) == 0) return {"Consumable", tail_after_last_dot(tag)};
        if (tag == "Item.Consumable") return {"Consumable", "Potion/Other"};
        if (tag.rfind("Item.Resource.", 0) == 0) {
            const auto second_dot = tag.find('.', 5);
            const auto third_dot = second_dot == std::string::npos ? std::string::npos : tag.find('.', second_dot + 1);
            return {"Resource", third_dot == std::string::npos ? "Raw" : tag.substr(second_dot + 1)};
        }
        if (tag.rfind("Item.Mount.", 0) == 0) return {"Mount", tail_after_last_dot(tag)};
        if (tag.rfind("Item.Crate.", 0) == 0) return {"Crate", tail_after_last_dot(tag)};
        if (tag == "Item.Fuel") return {"Fuel", "Fuel"};
        if (tag == "Item.Bag") return {"Bag", gathering.empty() ? "Inventory" : gathering};
        if (tag == "Item.Gear.Weapon") return {"Weapon", "Other"};
    }

    if (!def.equip_slots.empty()) {
        const uint8_t slot = def.equip_slots.front();
        switch (slot) {
            case 70: return {"Cosmetic", "Ground mount"};
            case 71: return {"Cosmetic", "Costume"};
            case 72: return {"Cosmetic", "Flying mount"};
            case 73: return {"Cosmetic", "Aquatic mount"};
            case 74: return {"Consumable", "Fishing Lure"};
            case 75: case 76: case 77: case 78: return {"Cosmetic", "Weapon"};
            case 79: return {"Cosmetic", "Cloak"};
            case 80: return {"Cosmetic", "Caravan"};
            case 81: return {"Cosmetic", "Boat"};
            case kCargoHoldSlot: return {"Crate", "Cargo"};
            default: break;
        }
        if (slot >= 42 && slot <= 52) return {"Caravan", std::string(equip_slot_name(slot))};
        if (slot >= 54 && slot <= 69) return {"Ship", std::string(equip_slot_name(slot))};
        if (slot >= 15 && slot <= 18) return {"Weapon", "Untagged"};
        if (slot >= 10 && slot <= 14) return {"Accessory", "Untagged"};
        if (slot >= 23 && slot <= 41) return {"Artisan gear", std::string(equip_slot_name(slot))};
        return {"Armor", "Untagged"};
    }

    if (def.name.rfind("Cosmetic_", 0) == 0) {
        const auto second = def.name.find('_', 9);
        const auto sub = second == std::string::npos ? std::string("Other") : def.name.substr(9, second - 9);
        return {"Cosmetic", sub.empty() ? "Other" : sub};
    }

    if (def.inventory_filter != items::InventoryFilter::All) {
        const std::string sub = !crafting.empty() ? crafting : (!gathering.empty() ? gathering : "General");
        return {std::string(inventory_filter_name(def.inventory_filter)), sub};
    }
    return {"Other", !crafting.empty() ? crafting : (!gathering.empty() ? gathering : "Untagged")};
}

std::string ItemCatalogQuery::format_hex_id(uint64_t item_id) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(item_id));
    return std::string(buf);
}

std::optional<uint64_t> ItemCatalogQuery::parse_item_id(std::string_view text) {
    if (text.empty()) return std::nullopt;
    int base = 10;
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        text.remove_prefix(2);
        base = 16;
    }
    if (text.empty()) return std::nullopt;
    uint64_t value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value, base);
    if (ec != std::errc{} || ptr != text.data() + text.size()) return std::nullopt;
    return value;
}

std::string ItemCatalogQuery::icon_leaf(std::string_view display_icon) {
    if (display_icon.empty()) return {};
    const auto slash = display_icon.rfind('/');
    return slash == std::string_view::npos ? std::string(display_icon)
                                           : std::string(display_icon.substr(slash + 1));
}

nlohmann::json ItemCatalogQuery::serialize_item(uint64_t item_id, const items::ItemDefinition& def,
                                                bool include_details) const {
    const auto [group, sub] = classify(def);
    nlohmann::json slot_names = nlohmann::json::array();
    for (uint8_t s : def.equip_slots) slot_names.push_back(equip_slot_name(s));

    nlohmann::json out = {
        {"item_id", format_hex_id(item_id)},
        {"item_id_dec", std::to_string(item_id)},
        {"name", def.name},
        {"display_name", def.display_name},
        {"label", readable_label(def)},
        {"description", def.description},
        {"inventory_filter", inventory_filter_name(def.inventory_filter)},
        {"category", group},
        {"sub_category", sub},
        {"level", def.level},
        {"rarity_min", std::min(def.rarity_min, def.rarity_max)},
        {"rarity_max", std::max(def.rarity_min, def.rarity_max)},
        {"default_quality", def.default_quality},
        {"max_stack_size", def.max_stack_size},
        {"equip_slots", def.equip_slots},
        {"equip_slot_names", std::move(slot_names)},
        {"item_type_tags", def.item_type_tags},
        {"display_icon", def.display_icon},
        {"display_icon_leaf", icon_leaf(def.display_icon)},
        {"quest_item", def.quest_item},
        {"tradeable", !def.untradeable},
        {"vendorable", !def.unvendorable},
        {"carried_on_back", is_carried_on_back(def)},
        {"resource", def.is_resource()},
        {"dev_only", is_dev_record(def.name)},
        {"has_quality_curve", def.quality_thresholds.has_value()},
    };

    if (include_details) {
        nlohmann::json stats = nlohmann::json::array();
        for (const auto& [stat_id, curve] : def.stats) {
            stats.push_back({
                {"stat_id", format_hex_id(stat_id)},
                {"min", curve[0]},
                {"max", curve[13]},
            });
        }
        out["stats"] = std::move(stats);

        nlohmann::json effects = nlohmann::json::array();
        for (const auto& eff : def.equipped_effects) {
            effects.push_back(nlohmann::json{
                {"effect_id", format_hex_id(eff.effect_id)},
                {"minimum_rarity", eff.minimum_rarity},
                {"maximum_rarity", eff.maximum_rarity},
                {"stacks", eff.stacks},
            });
        }
        out["equipped_effects"] = std::move(effects);
        out["recipe_filter_tags"] = def.recipe_filter_tags;
    }

    return out;
}

nlohmann::json ItemCatalogQuery::search(const Filter& filter) const {
    const uint32_t limit = std::clamp(filter.limit == 0 ? kDefaultLimit : filter.limit, 1u, kMaxLimit);
    const std::string needle = to_lower_ascii(filter.search);
    const auto parsed_id = needle.empty() ? std::nullopt : parse_item_id(filter.search);

    struct RankedHit {
        int rank = 0;
        std::string label_lower;
        uint64_t id = 0;
        const items::ItemDefinition* def = nullptr;
    };

    std::map<std::string, size_t> category_counts;
    std::vector<RankedHit> hits;

    for (const auto& [id, def] : catalog_.all()) {
        if (!filter.include_dev && is_dev_record(def.name)) continue;

        const auto [group, sub] = classify(def);
        ++category_counts[group];

        if (!filter.category.empty()) {
            const auto inv_name = inventory_filter_name(def.inventory_filter);
            if (!iequals(group, filter.category) && !iequals(inv_name, filter.category)) continue;
        }
        if (!filter.sub_category.empty() && !iequals(sub, filter.sub_category)) continue;
        if (filter.equip_slot.has_value()) {
            if (std::find(def.equip_slots.begin(), def.equip_slots.end(), *filter.equip_slot) ==
                def.equip_slots.end()) {
                continue;
            }
        }

        int rank = 0;
        if (!needle.empty()) {
            rank = 99;
            if (parsed_id && *parsed_id == id) {
                rank = 0;
            } else {
                const std::string disp_lower = to_lower_ascii(def.display_name);
                if (!disp_lower.empty()) {
                    const int r = match_rank(disp_lower, needle);
                    if (r >= 0) rank = std::min(rank, r);
                }
                const std::string rec_lower = to_lower_ascii(def.name);
                if (const int r = match_rank(rec_lower, needle); r >= 0)
                    rank = std::min(rank, r + 4);
                const std::string hex_id = format_hex_id(id);
                if (hex_id.find(needle) != std::string::npos)
                    rank = std::min(rank, 8);
                if (rank == 99 && !def.description.empty()) {
                    if (to_lower_ascii(def.description).find(needle) != std::string::npos)
                        rank = 9;
                }
            }
            if (rank == 99) continue;
        }

        hits.push_back({rank, to_lower_ascii(readable_label(def)), id, &def});
    }

    std::sort(hits.begin(), hits.end(), [](const RankedHit& a, const RankedHit& b) {
        if (a.rank != b.rank) return a.rank < b.rank;
        if (a.label_lower != b.label_lower) return a.label_lower < b.label_lower;
        return a.id < b.id;
    });

    nlohmann::json items_out = nlohmann::json::array();
    const size_t start = std::min<size_t>(filter.offset, hits.size());
    const size_t end = std::min<size_t>(start + limit, hits.size());
    for (size_t i = start; i < end; ++i) {
        items_out.push_back(serialize_item(hits[i].id, *hits[i].def, false));
    }

    nlohmann::json categories = nlohmann::json::object();
    for (const auto& [cat, count] : category_counts) categories[cat] = count;

    return {
        {"total", hits.size()},
        {"offset", start},
        {"limit", limit},
        {"categories", std::move(categories)},
        {"items", std::move(items_out)},
    };
}

std::optional<nlohmann::json> ItemCatalogQuery::get(std::string_view query) const {
    if (query.empty()) return std::nullopt;
    if (const auto parsed = parse_item_id(query)) {
        if (const auto it = catalog_.all().find(*parsed); it != catalog_.all().end())
            return serialize_item(it->first, it->second, true);
    }
    for (const auto& [id, def] : catalog_.all()) {
        if (iequals(def.name, query)) return serialize_item(id, def, true);
    }
    return std::nullopt;
}

void ItemCatalogQuery::enrich_item_rows(nlohmann::json& rows) const {
    if (!rows.is_array()) return;
    for (auto& row : rows) {
        if (!row.is_object() || !row.contains("item_id")) continue;
        std::optional<uint64_t> item_id;
        const auto& raw = row.at("item_id");
        if (raw.is_string()) {
            item_id = parse_item_id(raw.get<std::string>());
        } else if (raw.is_number_unsigned()) {
            item_id = raw.get<uint64_t>();
        } else if (raw.is_number_integer()) {
            const auto signed_val = raw.get<int64_t>();
            if (signed_val >= 0) item_id = static_cast<uint64_t>(signed_val);
        }
        if (!item_id) continue;
        row["item_id_hex"] = format_hex_id(*item_id);
        const auto it = catalog_.all().find(*item_id);
        if (it == catalog_.all().end()) continue;
        const auto& def = it->second;
        const auto [group, sub] = classify(def);
        row["item_name"] = readable_label(def);
        row["item_record"] = def.name;
        row["display_icon"] = def.display_icon;
        row["display_icon_leaf"] = icon_leaf(def.display_icon);
        row["inventory_filter"] = inventory_filter_name(def.inventory_filter);
        row["category"] = group;
        row["sub_category"] = sub;
        row["carried_on_back"] = is_carried_on_back(def);
    }
}

}  // namespace aoc::gm_tools
