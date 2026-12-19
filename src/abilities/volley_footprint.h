#pragma once

// Where a leaping volley's arrows come down, and when.
// Loaded from optional `volley_footprint` fields on ability entries in
// `design/ability-targeting.json` rather than hardcoding ability names or pitches.
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include <nlohmann/json.hpp>

namespace aoc::abilities {

struct VolleyFootprint {
    double height_cm = 0;               // the caster's root above the ground at the release
    std::array<double, 3> pitch_deg{};  // per launch, in fire order
    double release_stretch = 1;         // wall seconds = stretch * montage seconds / rate

    /// Where launch `i` lands along the caster's facing: ahead positive,
    /// behind negative.
    double ahead_cm(size_t i) const {
        const double pitch = pitch_deg[i] * std::numbers::pi / 180.0;
        return height_cm * std::cos(pitch) / -std::sin(pitch);
    }

    /// How far launch `i` flies to the ground.
    double flight_cm(size_t i) const {
        return height_cm / -std::sin(pitch_deg[i] * std::numbers::pi / 180.0);
    }

    /// A montage moment of this act on the wall clock, from the start of the use.
    double wall_s(double montage_s, double rate) const {
        return release_stretch * montage_s / (rate > 0 ? rate : 1.0);
    }
};

namespace volley_footprint_detail {

inline std::filesystem::path find_targeting_json() {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path rel("design/ability-targeting.json");
    fs::path cur = fs::current_path(ec);
    for (int depth = 0; depth < 8 && !cur.empty(); ++depth) {
        const fs::path candidate = cur / rel;
        if (fs::exists(candidate, ec)) return candidate;
        const fs::path parent = cur.parent_path();
        if (parent == cur) break;
        cur = parent;
    }
    return {};
}

inline std::unordered_map<std::string, VolleyFootprint> parse_footprints_file(const std::filesystem::path& path) {
    std::unordered_map<std::string, VolleyFootprint> loaded;
    if (path.empty()) return loaded;
    std::ifstream input(path);
    if (!input) return loaded;
    nlohmann::json doc;
    try {
        input >> doc;
    } catch (...) {
        return loaded;
    }
    for (const auto& entry : doc.value("abilities", nlohmann::json::array())) {
        const auto fp = entry.find("volley_footprint");
        if (fp == entry.end() || !fp->is_object()) continue;
        const auto name = entry.value("name", std::string{});
        if (name.empty()) continue;
        VolleyFootprint v;
        v.height_cm = fp->value("height_cm", 0.0);
        v.release_stretch = fp->value("release_stretch", 1.0);
        const auto pitches = fp->value("pitch_deg", nlohmann::json::array());
        for (size_t i = 0; i < v.pitch_deg.size() && i < pitches.size(); ++i)
            v.pitch_deg[i] = pitches[i].get<double>();
        loaded.emplace(name, v);
    }
    return loaded;
}

struct FootprintStore {
    std::mutex mutex;
    std::optional<std::unordered_map<std::string, VolleyFootprint>> table;
};

inline FootprintStore& footprint_store() {
    static FootprintStore store;
    return store;
}

inline const std::unordered_map<std::string, VolleyFootprint>& footprints() {
    auto& store = footprint_store();
    std::lock_guard lock(store.mutex);
    if (!store.table) store.table = parse_footprints_file(find_targeting_json());
    return *store.table;
}

}  // namespace volley_footprint_detail

/// Pre-load volley footprints from an explicit design/ability-targeting.json path.
inline void load_volley_footprints(const std::filesystem::path& path) {
    auto parsed = volley_footprint_detail::parse_footprints_file(path);
    auto& store = volley_footprint_detail::footprint_store();
    std::lock_guard lock(store.mutex);
    store.table = std::move(parsed);
}

/// The footprint of an ability that looses a fixed-pitch volley, or null.
inline const VolleyFootprint* volley_footprint(std::string_view ability) {
    const auto& table = volley_footprint_detail::footprints();
    const auto it = table.find(std::string(ability));
    return it == table.end() ? nullptr : &it->second;
}

}  // namespace aoc::abilities
