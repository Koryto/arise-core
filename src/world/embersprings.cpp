// Holds the bodies moved out of embersprings.h.
// The header's own file comment explains the thing.
#include "world/embersprings.h"

#include <cctype>
#include <cmath>
#include <fstream>
#include <set>
#include <stdexcept>
#include <utility>

namespace aoc::world {

EmberspringSet EmberspringSet::from_json(const nlohmann::json& doc) {
        if (doc.at("schema_version").get<int>() != 1)
            throw std::runtime_error("unsupported Emberspring schema");
        EmberspringSet out;
        out.name = doc.at("name").get<std::string>();
        if (out.name.empty()) throw std::runtime_error("Emberspring set name is empty");
        if (doc.at("class_path").get<std::string>() != kClassPath)
            throw std::runtime_error("Emberspring class_path is not " + std::string(kClassPath));
        if (const auto bounds_it = doc.find("shrine_bounds"); bounds_it != doc.end() && !bounds_it->is_null()) {
            const auto& b = *bounds_it;
            if (!b.is_object()) throw std::runtime_error("shrine_bounds must be an object");
            const auto read_vec3 = [](const nlohmann::json& obj, const char* field) {
                const auto& arr = obj.at(field);
                if (!arr.is_array() || arr.size() != 3) throw std::runtime_error(std::string(field) + " must be three numbers");
                std::array<double, 3> v{};
                for (size_t i = 0; i < 3; ++i) {
                    if (!arr[i].is_number() || !std::isfinite(arr[i].get<double>()))
                        throw std::runtime_error(std::string(field) + " must be finite numbers");
                    v[i] = arr[i].get<double>();
                }
                return v;
            };
            ShrineBounds sb;
            sb.min_cm = read_vec3(b, "min_cm");
            sb.max_cm = read_vec3(b, "max_cm");
            for (size_t i = 0; i < 3; ++i)
                if (sb.min_cm[i] > sb.max_cm[i]) throw std::runtime_error("shrine_bounds min_cm exceeds max_cm");
            const auto& rz = b.at("relative_z_cm");
            if (!rz.is_number() || !std::isfinite(rz.get<double>()))
                throw std::runtime_error("shrine_bounds relative_z_cm must be finite");
            sb.relative_z_cm = rz.get<double>();
            const double hx = std::max(std::abs(sb.min_cm[0]), std::abs(sb.max_cm[0]));
            const double hy = std::max(std::abs(sb.min_cm[1]), std::abs(sb.max_cm[1]));
            sb.footprint_radius_cm = std::hypot(hx, hy);
            out.shrine_bounds = sb;
        }
        const auto& entries = doc.at("embersprings");
        if (!entries.is_array() || entries.empty() || entries.size() > kLimit)
            throw std::runtime_error("embersprings must hold 1.." + std::to_string(kLimit) + " entries");
        // The same bound the emitter holds a transform to, checked here so a
        // bad file stops the server at load rather than at someone's first
        // step towards the shrine.
        const auto coordinate = [](const nlohmann::json& object, const char* field) {
            const auto& raw = object.at(field);
            if (!raw.is_number()) throw std::runtime_error(std::string(field) + " must be numeric");
            const double value = raw.get<double>();
            if (!std::isfinite(value) || std::abs(value) > kWorldBoundCm)
                throw std::runtime_error(std::string(field) + " outside the world");
            return value;
        };
        std::set<std::string> names;
        std::set<uint64_t> records;
        std::set<int32_t> indices;
        // Written as hex strings by the importer: a 64-bit id does not
        // survive a JSON reader that turns numbers into doubles. Attune and
        // respawn records are different tables, and no id is in both.
        const auto id = [&records](const nlohmann::json& object, const char* field) {
            const auto text = object.at(field).get<std::string>();
            size_t used = 0;
            const uint64_t value = std::stoull(text, &used, 16);
            if (used != text.size() || !value || !records.insert(value).second)
                throw std::runtime_error(std::string("invalid or duplicate ") + field);
            return value;
        };
        for (const auto& entry : entries) {
            Emberspring shrine;
            shrine.name = entry.at("name").get<std::string>();
            try {
                if (shrine.name.empty() || !names.insert(shrine.name).second)
                    throw std::runtime_error("empty or duplicate name");
                shrine.display_name = entry.value("display_name", shrine.name);
                shrine.attune_record = id(entry, "attune_record");
                shrine.respawn_record = id(entry, "respawn_record");
                // A number the client could not find in any block is no
                // attunement at all; 65 entries run from 1 to 67 today.
                const auto& index = entry.at("attune_index");
                if (!index.is_number_integer() || index.get<int64_t>() <= 0 ||
                    index.get<int64_t>() > 0xffff * 256 || !indices.insert(index.get<int32_t>()).second)
                    throw std::runtime_error("invalid or duplicate attune_index");
                shrine.attune_index = index.get<int32_t>();
                const auto& point = entry.at("attune_point");
                if (!point.is_array() || point.size() != 3)
                    throw std::runtime_error("attune_point must be three numbers");
                const auto axis = [](const nlohmann::json& raw) {
                    if (!raw.is_number() || !std::isfinite(raw.get<double>()) ||
                        std::abs(raw.get<double>()) > kWorldBoundCm)
                        throw std::runtime_error("attune_point outside the world");
                    return raw.get<double>();
                };
                shrine.attune_x_cm = axis(point[0]);
                shrine.attune_y_cm = axis(point[1]);
                shrine.attune_z_cm = axis(point[2]);
                const auto& radius = entry.at("radius_cm");
                if (!radius.is_number() || !(radius.get<double>() > 0) || radius.get<double>() > 100000.0)
                    throw std::runtime_error("radius_cm must be above 0 and at most a kilometre");
                shrine.discovery_radius_cm = radius.get<double>();
                shrine.x_cm = coordinate(entry, "x");
                shrine.y_cm = coordinate(entry, "y");
                shrine.z_cm = coordinate(entry, "z");
                shrine.yaw_deg = coordinate(entry, "yaw");
                shrine.source = entry.at("source").get<std::string>();
                // "population": the shrine's own population group places it (tools/import_embersprings.py, #1265).
                if (shrine.source != "sentinel_midpoint" && shrine.source != "table19" && shrine.source != "population")
                    throw std::runtime_error("unknown placement source " + shrine.source);
                shrine.yaw_ambiguous = entry.value("yaw_ambiguous", false);
            } catch (const std::exception& error) {
                throw std::runtime_error(shrine.name + ": " + error.what());
            }
            out.shrines.push_back(std::move(shrine));
        }
        return out;
}

bool EmberspringSet::within_footprint(double x, double y) const {
    if (!shrine_bounds || !(shrine_bounds->footprint_radius_cm > 0.0) || !std::isfinite(x) || !std::isfinite(y))
        return false;
    const double r2 = shrine_bounds->footprint_radius_cm * shrine_bounds->footprint_radius_cm;
    for (const auto& shrine : shrines) {
        const double dx = x - shrine.x_cm, dy = y - shrine.y_cm;
        if (dx * dx + dy * dy <= r2) return true;
    }
    return false;
}

EmberspringSet EmberspringSet::load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) throw std::runtime_error("cannot read Embersprings " + path.string());
        return from_json(nlohmann::json::parse(input));
}

EmberspringSet::Plan EmberspringSet::plan(const std::map<size_t, bool>& views, const std::array<double, 3>& position,
                                         double open_radius_cm, double close_radius_cm) const {
        Plan out;
        for (size_t i = 0; i < shrines.size(); ++i) {
            const auto view = views.find(i);
            if (view != views.end() && view->second) {
                if (!within_radius(shrines[i], position, close_radius_cm)) out.close.push_back(i);
            } else if (view != views.end() || within_radius(shrines[i], position, open_radius_cm)) {
                out.open.push_back(i);
            }
        }
        return out;
}

EmberspringSet::Match EmberspringSet::matching(const std::string& typed) const {
    std::vector<const Emberspring*> all;
    all.reserve(shrines.size());
    for (const auto& shrine : shrines) all.push_back(&shrine);
    const auto match = match_name(all, typed, [](const Emberspring& shrine) {
        return std::array<std::string_view, 2>{shrine.name, shrine.display_name};
    });
    return {match.found, match.candidates};
}

const Emberspring* EmberspringSet::by_respawn_record(uint64_t respawn_record) const {
        if (!respawn_record) return nullptr;
        for (const auto& shrine : shrines)
            if (shrine.respawn_record == respawn_record) return &shrine;
        return nullptr;
}

const Emberspring* EmberspringSet::by_attune_record(uint64_t attune_record) const {
        if (!attune_record) return nullptr;
        for (const auto& shrine : shrines)
            if (shrine.attune_record == attune_record) return &shrine;
        return nullptr;
}

std::array<double, 3> EmberspringSet::arrival(const Emberspring& shrine) {
        constexpr double kRadiansPerDegree = 3.14159265358979323846 / 180.0;
        const double yaw = shrine.yaw_deg * kRadiansPerDegree;
        return {shrine.x_cm + kArrivalAheadCm * std::cos(yaw), shrine.y_cm + kArrivalAheadCm * std::sin(yaw),
                shrine.z_cm + kArrivalAboveCm};
}

}  // namespace aoc::world
