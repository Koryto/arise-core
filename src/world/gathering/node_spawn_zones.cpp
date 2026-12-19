#include "world/gathering/node_spawn_zones.h"

#include <algorithm>
#include <exception>
#include <fstream>
#include <string>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace aoc::world {

namespace {

uint64_t parse_guid(const nlohmann::json& value) {
    if (!value.is_string()) return 0;
    try {
        return std::stoull(value.get<std::string>(), nullptr, 16);
    } catch (const std::exception&) {
        return 0;
    }
}

nlohmann::json read_json(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) return nlohmann::json::object();
    nlohmann::json document;
    input >> document;
    return document;
}

}  // namespace

std::vector<NodeSpawnZone> load_node_spawn_zones(const std::filesystem::path& spawn_tags_path,
                                                  const std::filesystem::path& zois_path,
                                                  const std::set<int64_t>& nodes) {
    std::vector<NodeSpawnZone> zones;
    try {
        std::map<uint64_t, int64_t> node_of_zoi;
        const auto zois_doc = read_json(zois_path);
        for (const auto& record : zois_doc.value("records", nlohmann::json::array())) {
            if (!record.is_object() || !record.value("city_node_id", nlohmann::json{}).is_object()) continue;
            const auto zoi = parse_guid(record.value("guid", nlohmann::json{}));
            const auto node = parse_guid(record.at("city_node_id").value("guid", nlohmann::json{}));
            if (zoi && node) node_of_zoi[zoi] = static_cast<int64_t>(node);
        }

        const auto tags_doc = read_json(spawn_tags_path);
        for (const auto& zoi : tags_doc.value("zois", nlohmann::json::array())) {
            if (!zoi.is_object()) continue;
            const auto node = node_of_zoi.find(parse_guid(zoi.value("guid", nlohmann::json{})));
            if (node == node_of_zoi.end() || !nodes.count(node->second)) continue;
            const auto extents = zoi.value("extents", nlohmann::json{});
            if (!extents.is_object()) continue;
            const auto mn = extents.value("min", nlohmann::json::array());
            const auto mx = extents.value("max", nlohmann::json::array());
            if (mn.size() < 2 || mx.size() < 2) continue;
            if (!mn[0].is_number() || !mn[1].is_number() || !mx[0].is_number() || !mx[1].is_number()) continue;
            NodeSpawnZone zone;
            zone.node = node->second;
            zone.min_x = mn[0].get<double>();
            zone.max_x = mx[0].get<double>();
            zone.min_y = mn[1].get<double>();
            zone.max_y = mx[1].get<double>();
            zones.push_back(zone);
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[GatherableSpawns] node zones unreadable ({} / {}): {} -- no node level reaches a spawner",
                     spawn_tags_path.string(), zois_path.string(), ex.what());
        zones.clear();
    }
    return zones;
}

std::vector<uint8_t> node_levels_by_instance(const std::vector<GatherableInstance>& instances,
                                              const std::vector<NodeSpawnZone>& zones,
                                              const std::map<int64_t, uint8_t>& levels) {
    std::vector<uint8_t> out(instances.size(), 0);
    // Only a zone whose node stands above Wilderness can raise anything.
    std::vector<std::pair<const NodeSpawnZone*, uint8_t>> raised;
    for (const auto& zone : zones) {
        const auto level = levels.find(zone.node);
        if (level == levels.end() || level->second == 0) continue;
        raised.emplace_back(&zone, std::min<uint8_t>(level->second, static_cast<uint8_t>(kNodeLevelCount - 1)));
    }
    if (raised.empty()) return out;
    for (size_t i = 0; i < instances.size(); ++i)
        for (const auto& [zone, level] : raised)
            if (level > out[i] && zone->contains(instances[i].x_cm, instances[i].y_cm)) out[i] = level;
    return out;
}

}  // namespace aoc::world
