#include "items/items_tuning.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

#include "stats/stat_sheet.h"   // ci_equals, header-only here

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace aoc::items {

ItemsTuning ItemsTuning::load(const std::filesystem::path& path) {
    ItemsTuning tuning;
    std::error_code exists_error;
    if (!std::filesystem::exists(path, exists_error)) return tuning;
    try {
        std::ifstream stream(path);
        if (!stream) return tuning;
        nlohmann::json document;
        stream >> document;
        if (document.contains("stack_by_rarity") && document.at("stack_by_rarity").is_object()) {
            tuning.stack_by_rarity.present = true;
            const auto& section = document.at("stack_by_rarity");
            tuning.stack_by_rarity.enabled = section.value("enabled", false);
            for (const auto& item : section.value("items", nlohmann::json::array()))
                tuning.stack_by_rarity.items.insert(std::stoull(item.at("item_id").get<std::string>(), nullptr, 16));
        }
        // A bad custom item is skipped alone: the rune rule above and the other entries keep loading.
        for (const auto& entry : document.value("custom_items", nlohmann::json::array())) {
            try {
                CustomItem custom;
                custom.label = entry.at("label").get<std::string>();
                if (custom.label.empty() || custom.label.find(';') != std::string::npos)
                    throw std::invalid_argument("the label is empty or holds ';'");
                custom.name = entry.value("name", custom.label);
                if (custom.name.empty()) throw std::invalid_argument("the name is empty");
                custom.base_item_id = std::stoull(entry.at("base_item_id").get<std::string>(), nullptr, 16);
                custom.xp_multiplier = entry.at("xp_multiplier").get<double>();
                if (!std::isfinite(custom.xp_multiplier) || custom.xp_multiplier <= 0)
                    throw std::invalid_argument("xp_multiplier is not above 0");
                tuning.custom_items.push_back(std::move(custom));
            } catch (const std::exception& ex) {
                spdlog::warn("[Items] tuning: custom item {} skipped: {}", entry.dump(), ex.what());
            }
        }
        for (const auto& entry : document.value("disabled_creature_loot_tables", nlohmann::json::array())) {
            try {
                tuning.disabled_creature_loot_tables.push_back({std::stoull(entry.at("table_id").get<std::string>(), nullptr, 16),
                                                                entry.value("name", std::string{}), entry.value("reason", std::string{})});
            } catch (const std::exception& ex) {
                spdlog::warn("[Items] tuning: disabled loot table {} skipped: {}", entry.dump(), ex.what());
            }
        }
        for (const auto& entry : document.value("linked_creature_loot_tables", nlohmann::json::array())) {
            try {
                const bool asset = entry.contains("population_asset");
                const bool instance = entry.contains("population_instance");
                const bool by_class = entry.contains("class_name");
                if (static_cast<int>(asset) + static_cast<int>(instance) + static_cast<int>(by_class) != 1)
                    throw std::invalid_argument("must name exactly one of population_asset, population_instance, or class_name");
                const auto id = [&](const char* key) { return std::stoull(entry.at(key).get<std::string>(), nullptr, 16); };
                std::map<uint64_t, uint64_t> variations;
                const auto listed = entry.value("item_variations", nlohmann::json::object());   // a named value: items() refers into it
                for (const auto& [item, variation] : listed.items())
                    variations[std::stoull(item, nullptr, 16)] = std::stoull(variation.get<std::string>(), nullptr, 16);
                std::string cls;
                if (by_class) {
                    cls = entry.at("class_name").get<std::string>();
                    if (cls.empty()) throw std::invalid_argument("class_name is empty");
                }
                const uint64_t pop = by_class ? 0 : id(asset ? "population_asset" : "population_instance");
                tuning.linked_creature_loot_tables.push_back({pop, instance, id("table_id"), std::move(variations),
                                                              entry.value("name", std::string{}),
                                                              entry.value("reason", std::string{}), std::move(cls)});
            } catch (const std::exception& ex) {
                spdlog::warn("[Items] tuning: linked loot table {} skipped: {}", entry.dump(), ex.what());
            }
        }
        for (const auto& entry : document.value("custom_creature_loot_tables", nlohmann::json::array())) {
            try {
                const uint64_t table_id = std::stoull(entry.at("table_id").get<std::string>(), nullptr, 16);
                if (!table_id) throw std::invalid_argument("table_id is 0");
                const auto& table = entry.at("table");
                if (!table.is_object()) throw std::invalid_argument("table is not a JSON object");
                tuning.custom_creature_loot_tables.push_back(
                    {table_id, entry.value("name", table.value("name", std::string{})),
                     entry.value("reason", std::string{}), table.dump()});
            } catch (const std::exception& ex) {
                spdlog::warn("[Items] tuning: custom loot table {} skipped: {}", entry.dump(), ex.what());
            }
        }
        for (const auto& entry : document.value("replaced_creature_loot_subtables", nlohmann::json::array())) {
            try {
                const auto id = [&](const char* key) {
                    const uint64_t out = std::stoull(entry.at(key).get<std::string>(), nullptr, 16);
                    if (!out) throw std::invalid_argument(std::string(key) + " is 0");
                    return out;
                };
                tuning.replaced_creature_loot_subtables.push_back(
                    {id("table_id"), id("from_subtable_id"), id("to_subtable_id"),
                     entry.value("name", std::string{}), entry.value("reason", std::string{})});
            } catch (const std::exception& ex) {
                spdlog::warn("[Items] tuning: replaced loot subtable {} skipped: {}", entry.dump(), ex.what());
            }
        }
        for (const auto& entry : document.value("appended_creature_loot_items", nlohmann::json::array())) {
            try {
                const auto id = [&](const char* key) {
                    const uint64_t out = std::stoull(entry.at(key).get<std::string>(), nullptr, 16);
                    if (!out) throw std::invalid_argument(std::string(key) + " is 0");
                    return out;
                };
                uint64_t variation = 0;
                if (entry.contains("variation") && !entry.at("variation").is_null())
                    variation = id("variation");
                AppendedLootItem appended;
                appended.table_id = id("table_id");
                appended.container_index = entry.value("container_index", size_t{0});
                appended.item_id = id("item_id");
                appended.name = entry.value("name", std::string{});
                appended.quantity = entry.value("quantity", std::string{"1"});
                if (appended.quantity.empty()) appended.quantity = "1";
                appended.weight = entry.value("weight", int64_t{1});
                if (appended.weight <= 0) throw std::invalid_argument("weight must be positive");
                appended.variation = variation;
                appended.reason = entry.value("reason", std::string{});
                tuning.appended_creature_loot_items.push_back(std::move(appended));
            } catch (const std::exception& ex) {
                spdlog::warn("[Items] tuning: appended loot item {} skipped: {}", entry.dump(), ex.what());
            }
        }
        for (const auto& entry : document.value("pruned_empty_reward_tables", nlohmann::json::array())) {
            try {
                const uint64_t table_id = std::stoull(entry.at("table_id").get<std::string>(), nullptr, 16);
                if (!table_id) throw std::invalid_argument("table_id is 0");
                tuning.pruned_empty_reward_tables.push_back(
                    {table_id, entry.value("name", std::string{}), entry.value("reason", std::string{})});
            } catch (const std::exception& ex) {
                spdlog::warn("[Items] tuning: pruned empty reward table {} skipped: {}", entry.dump(), ex.what());
            }
        }
        for (const auto& entry : document.value("item_stat_overrides", nlohmann::json::array())) {
            try {
                ItemStatOverride item;
                item.item_id = std::stoull(entry.at("item_id").get<std::string>(), nullptr, 16);
                if (!item.item_id) throw std::invalid_argument("item_id is 0");
                item.name = entry.value("name", std::string{});
                item.reason = entry.value("reason", std::string{});
                const auto& stats = entry.at("stats");
                if (!stats.is_array() || stats.empty()) throw std::invalid_argument("stats is empty or not an array");
                for (const auto& stat : stats) {
                    const uint64_t stat_id = std::stoull(stat.at("stat_id").get<std::string>(), nullptr, 16);
                    if (!stat_id) throw std::invalid_argument("stat_id is 0");
                    const bool has_flat = stat.contains("value"), has_curve = stat.contains("rarity_min_max");
                    if (has_flat == has_curve)
                        throw std::invalid_argument("stat must carry exactly one of value or rarity_min_max");
                    std::array<float, 14> ranges{};
                    if (has_flat) {
                        const double value = stat.at("value").get<double>();
                        if (!std::isfinite(value)) throw std::invalid_argument("stat value is not finite");
                        ranges.fill(static_cast<float>(value));
                    } else {
                        const auto& values = stat.at("rarity_min_max");
                        if (!values.is_array() || values.size() != 14)
                            throw std::invalid_argument("rarity_min_max must have 14 entries");
                        for (size_t i = 0; i < 14; ++i) {
                            const double value = values[i].get<double>();
                            if (!std::isfinite(value)) throw std::invalid_argument("rarity_min_max entry is not finite");
                            ranges[i] = static_cast<float>(value);
                        }
                    }
                    if (!item.stats.emplace(stat_id, ranges).second)
                        throw std::invalid_argument("duplicate stat_id in item_stat_overrides entry");
                }
                tuning.item_stat_overrides.push_back(std::move(item));
            } catch (const std::exception& ex) {
                spdlog::warn("[Items] tuning: item stat override {} skipped: {}", entry.dump(), ex.what());
            }
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Items] tuning: cannot read {}: {} -- retail behaviour", path.string(), ex.what());
        return ItemsTuning{};
    }
    return tuning;
}

void ItemsTuning::merge_from(const ItemsTuning& overlay) {
    if (overlay.stack_by_rarity.present || overlay.stack_by_rarity.enabled || !overlay.stack_by_rarity.items.empty()) {
        stack_by_rarity.present = true;
        stack_by_rarity.enabled = overlay.stack_by_rarity.enabled;
        stack_by_rarity.items.insert(overlay.stack_by_rarity.items.begin(), overlay.stack_by_rarity.items.end());
    }
    for (const auto& custom : overlay.custom_items) {
        auto it = std::find_if(custom_items.begin(), custom_items.end(),
                               [&](const CustomItem& c) { return aoc::stats::ci_equals(c.label, custom.label); });
        if (it != custom_items.end()) *it = custom;
        else custom_items.push_back(custom);
    }
    for (const auto& entry : overlay.disabled_creature_loot_tables) {
        if (std::none_of(disabled_creature_loot_tables.begin(), disabled_creature_loot_tables.end(),
                         [&](const DisabledLootTable& e) { return e.table_id == entry.table_id; }))
            disabled_creature_loot_tables.push_back(entry);
    }
    linked_creature_loot_tables.insert(linked_creature_loot_tables.end(),
                                       overlay.linked_creature_loot_tables.begin(),
                                       overlay.linked_creature_loot_tables.end());
    for (const auto& entry : overlay.custom_creature_loot_tables) {
        auto it = std::find_if(custom_creature_loot_tables.begin(), custom_creature_loot_tables.end(),
                               [&](const CustomLootTable& e) { return e.table_id == entry.table_id; });
        if (it != custom_creature_loot_tables.end()) *it = entry;
        else custom_creature_loot_tables.push_back(entry);
    }
    replaced_creature_loot_subtables.insert(replaced_creature_loot_subtables.end(),
                                            overlay.replaced_creature_loot_subtables.begin(),
                                            overlay.replaced_creature_loot_subtables.end());
    appended_creature_loot_items.insert(appended_creature_loot_items.end(),
                                        overlay.appended_creature_loot_items.begin(),
                                        overlay.appended_creature_loot_items.end());
    for (const auto& entry : overlay.pruned_empty_reward_tables) {
        if (std::none_of(pruned_empty_reward_tables.begin(), pruned_empty_reward_tables.end(),
                         [&](const PrunedEmptyRewardTable& e) { return e.table_id == entry.table_id; }))
            pruned_empty_reward_tables.push_back(entry);
    }
    for (const auto& entry : overlay.item_stat_overrides) {
        auto it = std::find_if(item_stat_overrides.begin(), item_stat_overrides.end(),
                               [&](const ItemStatOverride& e) { return e.item_id == entry.item_id; });
        if (it != item_stat_overrides.end()) *it = entry;
        else item_stat_overrides.push_back(entry);
    }
}

ItemsTuning ItemsTuning::load_layered(const std::vector<std::filesystem::path>& paths) {
    ItemsTuning combined;
    for (const auto& path : paths) combined.merge_from(ItemsTuning::load(path));
    return combined;
}

const CustomItem* custom_item_named(const std::vector<CustomItem>& list, const std::string& label) {
    for (const auto& custom : list)
        if (aoc::stats::ci_equals(custom.label, label)) return &custom;
    return nullptr;
}

const CustomItem* custom_item_of(const std::vector<CustomItem>& list, const ItemInstance& instance) {
    for (const auto& custom : list)
        if (custom.base_item_id == instance.variant.item_id &&
            std::find(instance.custom_data.begin(), instance.custom_data.end(),
                      std::pair<uint8_t, std::string>{kCustomItemMarker, custom.label}) != instance.custom_data.end())
            return &custom;
    return nullptr;
}

std::map<uint64_t, float> consumed_stats(const ItemDefinitionCatalog& definitions, const std::vector<CustomItem>& list,
                                         const ItemInstance& instance, uint32_t quality) {
    std::map<uint64_t, float> out;
    if (custom_item_of(list, instance)) return out;
    try {
        for (const auto& [stat, ranges] : definitions.at(instance.variant.item_id).stats)
            if (const auto value = definitions.stat_value(instance.variant.item_id, stat, quality)) out[stat] = *value;
    } catch (const std::exception&) {
    }
    return out;
}

size_t ItemsTuning::apply(ItemDefinitionCatalog& definitions) const {
    if (!stack_by_rarity.enabled) return 0;
    const auto known = definitions.stack_by_rarity(stack_by_rarity.items);
    spdlog::info("[Items] tuning: {} runes stack by rarity tier (deviates from retail)", known);
    return known;
}

size_t ItemsTuning::apply_stat_overrides(ItemDefinitionCatalog& definitions) const {
    if (item_stat_overrides.empty()) return 0;
    size_t known = 0;
    for (const auto& entry : item_stat_overrides) {
        if (definitions.set_item_stats(entry.item_id, entry.stats)) {
            ++known;
        } else {
            spdlog::warn("[Items] tuning: item_stat_overrides item {:#x} ({}) not found in catalog",
                         entry.item_id, entry.name);
        }
    }
    if (known > 0)
        spdlog::info("[Items] tuning: {} item(s) carry custom stat overrides (deviates from retail)", known);
    return known;
}

}  // namespace aoc::items
