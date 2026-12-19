// Holds the bodies of world/corruption_respawns.h.
// The header's own file comment explains the thing.
#include "world/corruption_respawns.h"

#include "world/embersprings.h"  // kWorldBoundCm

#include <cmath>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace aoc::world {

namespace {

// Written as hex strings by the importer, "0x5429e82cb1c50008": a 64-bit id
// does not survive a JSON reader that turns numbers into doubles. Only "0x"
// and 1..16 hex digits count; stoull alone would take a sign, a space or text
// after the number.
uint64_t hex_id(const std::string& text) {
    if (text.size() < 3 || text.size() > 18 || text[0] != '0' || (text[1] != 'x' && text[1] != 'X'))
        throw std::runtime_error("id is not 0x and hex digits: " + text);
    uint64_t value = 0;
    for (size_t i = 2; i < text.size(); ++i) {
        const char c = text[i];
        uint64_t digit = 0;
        if (c >= '0' && c <= '9') digit = static_cast<uint64_t>(c - '0');
        else if (c >= 'a' && c <= 'f') digit = static_cast<uint64_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') digit = static_cast<uint64_t>(c - 'A' + 10);
        else throw std::runtime_error("id is not 0x and hex digits: " + text);
        value = (value << 4) | digit;
    }
    return value;
}

// The bound EmberspringSet holds a coordinate to (kWorldBoundCm), checked here
// so a bad file stops the server at load rather than at a player's first death.
double axis(const nlohmann::json& raw) {
    if (!raw.is_number()) throw std::runtime_error("point must be numeric");
    const double value = raw.get<double>();
    if (!std::isfinite(value) || std::abs(value) > kWorldBoundCm)
        throw std::runtime_error("point outside the world");
    return value;
}

} // namespace

CorruptionRespawnSet CorruptionRespawnSet::from_json(const nlohmann::json& doc) {
    if (!doc.is_object()) throw std::runtime_error("corruption respawns file is not an object");
    if (doc.at("schema_version").get<int>() != 1)
        throw std::runtime_error("unsupported corruption respawns schema");
    CorruptionRespawnSet out;
    out.name_ = doc.at("name").get<std::string>();
    if (out.name_.empty()) throw std::runtime_error("corruption respawn set name is empty");
    if (doc.at("class_path").get<std::string>() != kClassPath)
        throw std::runtime_error("corruption respawns class_path is not " + std::string(kClassPath));
    const auto& entries = doc.at("corruption_respawns");
    if (!entries.is_array() || entries.empty() || entries.size() > kLimit)
        throw std::runtime_error("corruption_respawns must hold 1.." + std::to_string(kLimit) + " entries");
    for (const auto& entry : entries) {
        CorruptionRespawnPoint place;
        place.name = entry.at("name").get<std::string>();
        try {
            if (place.name.empty()) throw std::runtime_error("empty name");
            place.respawn_record = hex_id(entry.at("respawn_record").get<std::string>());
            if (!place.respawn_record) throw std::runtime_error("respawn_record is 0");
            const auto zone = entry.find("zoi_record");
            if (zone != entry.end()) place.zoi_record = hex_id(zone->get<std::string>());
            const auto& point = entry.at("point");
            if (!point.is_array() || point.size() != 3) throw std::runtime_error("point must be three numbers");
            for (size_t i = 0; i < 3; ++i) place.point[i] = axis(point[i]);
        } catch (const std::exception& error) {
            throw std::runtime_error(place.name + ": " + error.what());
        }
        if (!place.zoi_record) {
            ++out.without_zone_;
            continue;
        }
        out.by_zoi_[place.zoi_record].push_back(out.points_.size());
        out.points_.push_back(std::move(place));
    }
    return out;
}

CorruptionRespawnSet CorruptionRespawnSet::load(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot read corruption respawns " + path.string());
    return from_json(nlohmann::json::parse(input));
}

std::vector<const CorruptionRespawnPoint*> CorruptionRespawnSet::points_in(uint64_t zoi) const {
    std::vector<const CorruptionRespawnPoint*> out;
    const auto found = by_zoi_.find(zoi);
    if (!zoi || found == by_zoi_.end()) return out;
    out.reserve(found->second.size());
    for (const size_t index : found->second) out.push_back(&points_[index]);
    return out;
}

std::optional<CorruptionRespawnPoint> CorruptionRespawnSet::pick(uint64_t zoi, uint32_t roll) const {
    const auto found = by_zoi_.find(zoi);
    if (!zoi || found == by_zoi_.end() || found->second.empty()) return std::nullopt;
    return points_[found->second[roll % found->second.size()]];
}

} // namespace aoc::world
