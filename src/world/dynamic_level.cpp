#include "world/dynamic_level.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <stdexcept>

namespace aoc::world {

DynamicLevelTable DynamicLevelTable::load(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("dynamic level curves not found: " + path.string());
    const auto doc = nlohmann::json::parse(in);
    DynamicLevelTable out;
    for (const auto& [name, values] : doc.at("curves").items()) {
        if (!values.is_array() || values.size() != 7)
            throw std::runtime_error("dynamic level curve " + name + " is not 7 keys");
        DynamicLevelCurve curve;
        for (size_t i = 0; i < 7; ++i) curve.offset[i] = values[i].get<int>();
        out.curves_.emplace(name, std::move(curve));
    }
    for (const auto& [guid, name] : doc.at("by_population_guid").items()) {
        if (!out.curves_.count(name.get<std::string>()))
            throw std::runtime_error("dynamic level guid " + guid + " names an unknown curve");
        out.by_guid_.emplace(std::stoull(guid, nullptr, 0), name.get<std::string>());
    }
    return out;
}

const DynamicLevelCurve* DynamicLevelTable::find(const std::string& name) const {
    const auto it = curves_.find(name);
    return it == curves_.end() ? nullptr : &it->second;
}

const DynamicLevelCurve* DynamicLevelTable::curve_for(uint64_t population_guid) const {
    const auto it = by_guid_.find(population_guid);
    if (it == by_guid_.end()) return nullptr;
    return find(it->second);
}

void apply_dynamic_level(NpcPlacement& placement, const DynamicLevelTable& table, int node_level) {
    if (placement.dynamic_node == 0) return;
    const DynamicLevelCurve* curve = table.curve_for(placement.spawn_record);
    if (!curve) return;
    if (placement.level_base <= 0) placement.level_base = placement.level;
    const int amount = curve->offset_at(node_level);
    placement.dynamic_level_amount = amount;
    placement.level = placement.level_base + amount;
}

}  // namespace aoc::world
