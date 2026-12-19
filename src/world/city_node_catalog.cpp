#include "world/city_node_catalog.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

namespace aoc::world {

CityNodeCatalog CityNodeCatalog::load(const std::filesystem::path& path) {
        CityNodeCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        for (const auto& entry : document.value("records", nlohmann::json::array())) {
            const auto guid = entry.value("guid", std::string{});
            if (guid.empty()) continue;
            CityNodeRecord record;
            record.guid = static_cast<int64_t>(std::stoull(guid, nullptr, 0));
            record.map_name = entry.value("map_name", std::string{});
            record.name = entry.value("name", std::string{});
            record.node_name = entry.value("node_name", std::string{});
            const auto layout_id = entry.value("layout_id", nlohmann::json{});
            if (layout_id.is_object())
                record.layout = static_cast<int64_t>(std::stoull(layout_id.value("guid", std::string{"0x0"}), nullptr, 0));
            const auto location = entry.value("location", nlohmann::json::array());
            if (location.is_array() && location.size() == 3)
                for (size_t i = 0; i < 3; ++i) record.location[i] = location[i].get<double>();
            const auto rotation = entry.value("rotation", nlohmann::json::array());
            if (rotation.is_array() && rotation.size() == 3)
                for (size_t i = 0; i < 3; ++i) record.rotation[i] = rotation[i].get<double>();
            record.radius = entry.value("radius", 0.0);
            record.node_type = node_type_by_name(entry.value("node_type", std::string{}));
            const auto level_details = entry.value("level_details", nlohmann::json::array());
            if (level_details.is_array())
                for (size_t level = 0; level < level_details.size() && level < 7; ++level)
                    if (level_details[level].is_object()) record.level_details |= static_cast<uint8_t>(1u << level);
            catalog.records_.push_back(std::move(record));
        }
        return catalog;
}

std::vector<int64_t> CityNodeCatalog::keys_on_map(const std::string& map_name) const {
        std::vector<int64_t> keys;
        for (const auto& record : records_)
            if (record.map_name == map_name) keys.push_back(record.guid);
        return keys;
}

std::vector<int64_t> CityNodeCatalog::settlements_on_map(const std::string& map_name) const {
        std::vector<int64_t> keys;
        for (const auto& record : records_)
            if (record.map_name == map_name && record.settlement()) keys.push_back(record.guid);
        return keys;
}

NameMatch<CityNodeRecord> CityNodeCatalog::matching(const std::string& map_name, const std::string& typed) const {
        std::vector<const CityNodeRecord*> on_map;
        for (const auto& record : records_)
            if (record.map_name == map_name) on_map.push_back(&record);
        return match_name(on_map, typed, [](const CityNodeRecord& record) {
            return std::array<std::string_view, 2>{record.name, record.node_name};
        });
}

int64_t CityNodeCatalog::alias(int64_t guid) const {
        std::vector<int64_t> guids;
        guids.reserve(records_.size());
        for (const auto& record : records_) guids.push_back(record.guid);
        std::sort(guids.begin(), guids.end());
        const auto it = std::lower_bound(guids.begin(), guids.end(), guid);
        if (it == guids.end() || *it != guid) return -1;
        return static_cast<int64_t>(it - guids.begin());
}

int64_t CityNodeCatalog::layout(int64_t guid) const {
        const auto* found = record(guid);
        return found ? found->layout : 0;
}

int64_t CityNodeCatalog::containing(const std::string& map_name, double x, double y) const {
        const CityNodeRecord* best = nullptr;
        double best_distance = 0.0;
        for (const auto& record : records_) {
            if (record.map_name != map_name || record.radius <= 0.0) continue;
            const double distance = std::hypot(x - record.location[0], y - record.location[1]);
            if (distance > record.radius) continue;
            if (!best || record.radius < best->radius || (record.radius == best->radius && distance < best_distance))
                best = &record, best_distance = distance;
        }
        return best ? best->guid : 0;
}

int64_t CityNodeCatalog::nearest(const std::string& map_name, double x, double y, double within_cm) const {
        const CityNodeRecord* best = nullptr;
        double best_distance = within_cm;
        for (const auto& record : records_) {
            if (record.map_name != map_name) continue;
            const double distance = std::hypot(x - record.location[0], y - record.location[1]);
            if (distance <= best_distance) best = &record, best_distance = distance;
        }
        return best ? best->guid : 0;
}

const CityNodeRecord* CityNodeCatalog::record(int64_t guid) const {
        for (const auto& entry : records_)
            if (entry.guid == guid) return &entry;
        return nullptr;
}

std::optional<uint8_t> CityNodeCatalog::node_type_by_name(const std::string& name) {
        static constexpr std::pair<const char*, uint8_t> kNames[] = {
            {"Default", 0}, {"Scientific", 1}, {"Divine", 2}, {"Martial", 3}, {"Economic", 4},
        };
        for (const auto& [candidate, value] : kNames)
            if (name == candidate) return value;
        return std::nullopt;
}
}
