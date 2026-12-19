#include "features/creature_adds/data/spawn_npc_catalog.h"

#include <nlohmann/json.hpp>

#include <charconv>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <system_error>

namespace aoc::creature_adds {

namespace {
using Json = nlohmann::json;

// "0x5429e8d46aad0015", the way the design records write an id.
uint64_t record_id(const std::string& text) {
    std::string_view digits = text;
    if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X')) digits.remove_prefix(2);
    uint64_t found = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), found, 16);
    if (error != std::errc{} || end != digits.data() + digits.size() || found == 0)
        throw std::runtime_error("spawn-npcs.json: \"" + text + "\" is not a record id");
    return found;
}

LocationType location_type_of(const std::string& name) {
    if (name == "RelativeOffset") return LocationType::RelativeOffset;
    if (name == "LocalOffset") return LocationType::LocalOffset;
    if (name == "Absolute") return LocationType::Absolute;
    throw std::runtime_error("spawn-npcs.json: unknown location_type \"" + name + "\"");
}

}  // namespace

SpawnNpcCatalog SpawnNpcCatalog::load(const std::filesystem::path& file) {
    std::ifstream in(file);
    if (!in) throw std::runtime_error("spawn-npcs.json: cannot open " + file.string());
    const Json root = Json::parse(in);
    SpawnNpcCatalog catalog;
    std::unordered_map<std::string, size_t> index;   // record name -> records_
    const Json& spawns = root.at("spawns");
    catalog.records_.reserve(spawns.size());
    for (const auto& [name, row] : spawns.items()) {
        SpawnRecord record;
        record.name = name;
        record.actor = row.at("actor").get<std::string>();
        record.location_type = location_type_of(row.at("location_type").get<std::string>());
        for (size_t i = 0; i < 3; ++i) record.location[i] = row.at("location").at(i).get<double>();
        record.yaw_deg = row.at("yaw").get<double>();
        record.location_expression = row.at("location_expression").get<std::string>();
        record.radius_cm = row.at("radius").get<double>();
        record.level_offset = row.at("level_offset").get<int>();
        record.absolute_level = row.at("absolute_level").get<bool>();
        record.add_threats = row.at("add_threats").get<bool>();
        record.copy_threats = row.at("copy_threats").get<bool>();
        record.persists_after_instigator = row.at("persists_after_instigator").get<bool>();
        record.faces_instigator = row.at("faces_instigator").get<bool>();
        index.emplace(name, catalog.records_.size());
        catalog.records_.push_back(std::move(record));
    }
    for (const auto& [name, row] : root.at("effects").items()) {
        auto& stood = catalog.by_effect_[record_id(row.at("id").get<std::string>())];
        for (const auto& spawn : row.at("spawns")) {
            const auto found = index.find(spawn.get<std::string>());
            if (found == index.end())
                throw std::runtime_error("spawn-npcs.json: effect " + name + " lists unknown record " + spawn.get<std::string>());
            stood.push_back(&catalog.records_[found->second]);
        }
    }
    return catalog;
}

const std::vector<const SpawnRecord*>& SpawnNpcCatalog::for_effect(uint64_t effect_id) const {
    static const std::vector<const SpawnRecord*> none;
    const auto found = by_effect_.find(effect_id);
    return found == by_effect_.end() ? none : found->second;
}

}  // namespace aoc::creature_adds
