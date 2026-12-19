// ============================================================================
//  features/world_props/data/world_prop_catalog.cpp
// ============================================================================
#include "features/world_props/data/world_prop_catalog.h"
#include "world/within_radius.h"

#include <cmath>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string_view>

namespace aoc::net {

namespace {

bool is_valid_blueprint_class_path(std::string_view path) {
    constexpr std::string_view kPrefix = "/Game/";
    if (path.size() <= kPrefix.size() + 3 || path.rfind(kPrefix, 0) != 0) return false;
    const size_t dot = path.rfind('.');
    if (dot == std::string_view::npos || dot <= kPrefix.size()) return false;
    const std::string_view package = path.substr(0, dot);
    const std::string_view cls = path.substr(dot + 1);
    if (package.back() == '/' || package.find('.') != std::string_view::npos) return false;
    if (cls.size() < 3 || cls.substr(cls.size() - 2) != "_C") return false;
    if (cls.find('/') != std::string_view::npos || cls.find('.') != std::string_view::npos) return false;
    for (const char ch : path) {
        if (static_cast<unsigned char>(ch) <= 0x20u || static_cast<unsigned char>(ch) >= 0x7fu) return false;
    }
    return true;
}

uint64_t parse_hex_id(const nlohmann::json& obj, const char* field) {
    if (!obj.contains(field) || !obj.at(field).is_string())
        throw std::runtime_error(std::string(field) + " must be a hex string");
    const auto text = obj.at(field).get<std::string>();
    if (text.size() < 3 || text[0] != '0' || (text[1] != 'x' && text[1] != 'X'))
        throw std::runtime_error(std::string(field) + " must start with 0x");
    size_t used = 0;
    const uint64_t value = std::stoull(text, &used, 16);
    if (used != text.size() || value == 0)
        throw std::runtime_error(std::string("invalid ") + field + ": " + text);
    return value;
}

std::string require_non_empty_string(const nlohmann::json& obj, const char* field) {
    if (!obj.contains(field) || !obj.at(field).is_string())
        throw std::runtime_error(std::string(field) + " must be a string");
    auto value = obj.at(field).get<std::string>();
    if (value.empty()) throw std::runtime_error(std::string(field) + " must not be empty");
    return value;
}

double require_finite_bound(const nlohmann::json& obj, const char* field, double bound) {
    if (!obj.contains(field) || !obj.at(field).is_number())
        throw std::runtime_error(std::string(field) + " must be numeric");
    const double value = obj.at(field).get<double>();
    if (!std::isfinite(value) || std::abs(value) > bound)
        throw std::runtime_error(std::string(field) + " is non-finite or outside bounds");
    return value;
}

}  // namespace

WorldPropCatalog WorldPropCatalog::from_json(const nlohmann::json& doc) {
    if (!doc.is_object()) throw std::runtime_error("world-props document must be a JSON object");
    if (doc.contains("schema_version")) {
        const auto& ver = doc.at("schema_version");
        if (!ver.is_number_integer() || ver.is_boolean() || ver.get<int64_t>() != 1)
            throw std::runtime_error("unsupported world-props schema_version");
    }
    if (!doc.contains("plain_actor_class_checksum"))
        throw std::runtime_error("world-props missing plain_actor_class_checksum");
    const auto& raw_checksum = doc.at("plain_actor_class_checksum");
    if (!raw_checksum.is_number_integer() || raw_checksum.is_boolean())
        throw std::runtime_error("plain_actor_class_checksum must be an integer");
    const int64_t checksum_i64 = raw_checksum.get<int64_t>();
    if (checksum_i64 <= 0 || checksum_i64 > static_cast<int64_t>((std::numeric_limits<uint32_t>::max)()))
        throw std::runtime_error("plain_actor_class_checksum must be a positive uint32");

    if (!doc.contains("props") || !doc.at("props").is_array())
        throw std::runtime_error("world-props missing props array");
    const auto& entries = doc.at("props");
    if (entries.size() > kLimit)
        throw std::runtime_error("world-props exceeds limit of " + std::to_string(kLimit));

    WorldPropCatalog catalog;
    catalog.plain_actor_class_checksum_ = static_cast<uint32_t>(checksum_i64);
    catalog.props_.reserve(entries.size());
    std::set<std::string> seen_keys;

    for (const auto& entry : entries) {
        if (!entry.is_object()) throw std::runtime_error("world-props entry must be a JSON object");
        WorldPropRecord prop;
        prop.key = require_non_empty_string(entry, "key");
        if (!seen_keys.insert(prop.key).second)
            throw std::runtime_error("duplicate world-prop key: " + prop.key);
        try {
            prop.instance = parse_hex_id(entry, "instance");
            prop.asset = parse_hex_id(entry, "asset");
            prop.record = require_non_empty_string(entry, "record");
            prop.group = require_non_empty_string(entry, "group");
            prop.set = require_non_empty_string(entry, "set");
            prop.class_path = require_non_empty_string(entry, "class_path");
            if (!is_valid_blueprint_class_path(prop.class_path))
                throw std::runtime_error("class_path must be a /Game/<package>.<Class>_C Blueprint: " +
                                         prop.class_path);
            prop.x_cm = require_finite_bound(entry, "x_cm", kWorldBoundCm);
            prop.y_cm = require_finite_bound(entry, "y_cm", kWorldBoundCm);
            prop.z_cm = require_finite_bound(entry, "z_cm", kWorldBoundCm);
            prop.pitch_deg = require_finite_bound(entry, "pitch_deg", kWorldBoundCm);
            prop.yaw_deg = require_finite_bound(entry, "yaw_deg", kWorldBoundCm);
            prop.roll_deg = require_finite_bound(entry, "roll_deg", kWorldBoundCm);
        } catch (const std::exception& error) {
            throw std::runtime_error(prop.key + ": " + error.what());
        }
        catalog.props_.push_back(std::move(prop));
    }
    return catalog;
}

WorldPropCatalog WorldPropCatalog::load(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot read world props " + path.string());
    return from_json(nlohmann::json::parse(input));
}

WorldPropCatalog::Plan WorldPropCatalog::plan(const std::map<size_t, bool>& views,
                                              const std::array<double, 3>& position,
                                              double open_radius_cm,
                                              double close_radius_cm) const {
    Plan out;
    for (size_t i = 0; i < props_.size(); ++i) {
        const auto view = views.find(i);
        if (view != views.end() && view->second) {
            if (!aoc::world::within_radius(props_[i], position, close_radius_cm)) out.close.push_back(i);
        } else if (view != views.end() || aoc::world::within_radius(props_[i], position, open_radius_cm)) {
            out.open.push_back(i);
        }
    }
    return out;
}

}  // namespace aoc::net
