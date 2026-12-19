#include "features/nodes/data/node_relic_catalog.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <stdexcept>

namespace aoc::world {

namespace {

uint64_t hex_or_zero(const nlohmann::json& value) {
    if (!value.is_string()) return 0;
    const auto s = value.get<std::string>();
    if (s.empty()) return 0;
    return std::stoull(s, nullptr, 16);
}

uint8_t rank_from_name(const std::string& name) {
    static const char* const names[] = {"Peasant", "Commoner", "Liege", "Noble", "Aristocrat"};
    for (uint8_t i = 0; i < 5; ++i) {
        if (name == names[i]) return i;
    }
    return 0;
}

std::string lower_copy(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

NodeRelicMod parse_mod(const nlohmann::json& mod) {
    NodeRelicMod out;
    out.mod = hex_or_zero(mod.at("mod"));
    out.name = mod.value("name", "");
    out.display_name = mod.value("display_name", "");
    out.node_essence = mod.value("node_essence", 0);
    out.active_relic_slots = mod.value("active_relic_slots", 0);
    out.commission_slots = mod.value("commission_slots", 0);
    out.maintenance_cost_reduction = mod.value("maintenance_cost_reduction", 0.0f);
    if (mod.contains("crafting_recipe_sets")) {
        for (const auto& cs : mod.at("crafting_recipe_sets")) {
            if (const auto id = hex_or_zero(cs.at("id")); id != 0) {
                out.crafting_recipe_sets.push_back(id);
            }
        }
    }
    if (mod.contains("effects")) {
        for (const auto& effect : mod.at("effects")) {
            NodeBoonEffect e;
            e.effect = hex_or_zero(effect.at("effect"));
            e.effect_name = effect.value("effect_name", "");
            const auto& classes = effect.at("classifications");
            e.characters = std::find(classes.begin(), classes.end(), "Character") != classes.end();
            e.citizen_only = effect.value("citizen_only", false);
            e.min_rank = rank_from_name(effect.value("min_rank", "Peasant"));
            e.global = effect.value("global", false);
            e.global_min_rank = rank_from_name(effect.value("global_min_rank", "Peasant"));
            out.effects.push_back(std::move(e));
        }
    }
    return out;
}

}  // namespace

NodeRelicCatalog NodeRelicCatalog::load(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    const auto doc = nlohmann::json::parse(file);
    NodeRelicCatalog catalog;

    // Packed DefaultAoCRecordConstants.ini values are exported explicitly;
    // omitting them must not silently disable the native cooldown/slot cap.
    const auto& defaults = doc.at("node_defaults");
    if (!defaults.at("max_active_relic_slots").is_number_integer() ||
        !defaults.at("reactivation_cooldown_s").is_number_integer())
        throw std::runtime_error("relic slot cap and reactivation cooldown must be integers");
    const auto max_slots = defaults.at("max_active_relic_slots").get<int64_t>();
    const auto cooldown = defaults.at("reactivation_cooldown_s").get<int64_t>();
    if (max_slots <= 0 || max_slots >= 255 || cooldown < 0)
        throw std::runtime_error("invalid relic slot cap or reactivation cooldown");
    catalog.defaults_.max_active_relic_slots = static_cast<uint8_t>(max_slots);
    catalog.defaults_.reactivation_cooldown_s = cooldown;

    if (doc.contains("node_defaults")) {
        const auto& nd = doc.at("node_defaults");
        catalog.defaults_.min_node_level = nd.value("min_node_level", 3);
        catalog.defaults_.base_max_node_essence =
            static_cast<uint8_t>(std::clamp(nd.value("base_max_node_essence", 70), 0, 255));
        catalog.defaults_.base_active_relic_slots =
            static_cast<uint8_t>(std::clamp(nd.value("base_active_relic_slots", 3), 0, 255));
        if (nd.contains("construction_house_slot_expansion")) {
            catalog.defaults_.construction_house_slot_expansion =
                hex_or_zero(nd.at("construction_house_slot_expansion"));
        }
        catalog.defaults_.construction_house_bonus_slots =
            static_cast<uint8_t>(std::clamp(nd.value("construction_house_bonus_slots", 1), 0, 255));
    }

    for (const auto& [relic_id_str, relic] : doc.at("relics").items()) {
        NodeRelicDef def;
        def.relic_id = std::stoull(relic_id_str, nullptr, 16);
        def.name = relic.value("name", "");
        def.display_name = relic.value("display_name", def.name);
        def.rarity = relic.value("rarity", "Common");
        def.quantity_limit = relic.value("quantity_limit", 0);
        def.node_essence_cost =
            static_cast<uint8_t>(std::clamp(relic.value("node_essence_cost", 0), 0, 255));
        def.can_be_looted = relic.value("can_be_looted", true);
        def.shard_quantity = relic.value("shard_quantity", 0);
        if (relic.contains("item_id")) {
            def.item_id = hex_or_zero(relic.at("item_id"));
        }
        def.item_name = relic.value("item_name", "");
        if (relic.contains("active_mods")) {
            for (const auto& m : relic.at("active_mods")) {
                def.active_mods.push_back(parse_mod(m));
            }
        }
        if (relic.contains("passive_mods")) {
            for (const auto& m : relic.at("passive_mods")) {
                def.passive_mods.push_back(parse_mod(m));
            }
        }

        if (def.item_id != 0) {
            catalog.relic_by_item_[def.item_id] = def.relic_id;
        }
        catalog.relic_by_name_[relic_id_str] = def.relic_id;
        catalog.relic_by_name_[lower_copy(relic_id_str)] = def.relic_id;
        catalog.relic_by_name_[std::to_string(def.relic_id)] = def.relic_id;
        if (!def.name.empty()) {
            catalog.relic_by_name_[def.name] = def.relic_id;
            catalog.relic_by_name_[lower_copy(def.name)] = def.relic_id;
        }
        if (!def.item_name.empty()) {
            catalog.relic_by_name_[def.item_name] = def.relic_id;
            catalog.relic_by_name_[lower_copy(def.item_name)] = def.relic_id;
        }
        if (!def.display_name.empty()) {
            catalog.relic_by_name_[lower_copy(def.display_name)] = def.relic_id;
        }
        catalog.relics_.emplace(def.relic_id, std::move(def));
    }

    return catalog;
}

const NodeRelicDef* NodeRelicCatalog::by_relic_id(uint64_t relic_id) const {
    const auto it = relics_.find(relic_id);
    return it == relics_.end() ? nullptr : &it->second;
}

const NodeRelicDef* NodeRelicCatalog::by_item_id(uint64_t item_id) const {
    const auto it = relic_by_item_.find(item_id);
    if (it == relic_by_item_.end()) return nullptr;
    return by_relic_id(it->second);
}

const NodeRelicDef* NodeRelicCatalog::by_name(const std::string& name) const {
    if (const auto it = relic_by_name_.find(name); it != relic_by_name_.end()) {
        return by_relic_id(it->second);
    }
    const auto lowered = lower_copy(name);
    if (const auto it = relic_by_name_.find(lowered); it != relic_by_name_.end()) {
        return by_relic_id(it->second);
    }
    return nullptr;
}

}  // namespace aoc::world

