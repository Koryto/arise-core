#pragma once
// The loader for config/world/respawn-spawn.json. Included only by the
// service and its test, so the catalog type itself does not pull nlohmann
// into every translation unit that talks to an Emberspring.

#include "respawn_protection.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

namespace aoc::world {

inline std::optional<RespawnProtectionCatalog> load_respawn_protection(const std::filesystem::path& path,
                                                                        std::string& error) {
    std::ifstream input(path);
    if (!input) {
        error = "cannot open " + path.string();
        return std::nullopt;
    }
    nlohmann::json body;
    try {
        input >> body;
    } catch (const nlohmann::json::exception& failure) {
        error = failure.what();
        return std::nullopt;
    }
    const auto spawns = body.find("spawns");
    if (spawns == body.end() || !spawns->is_array()) {
        error = "respawn-spawn.json has no spawns array";
        return std::nullopt;
    }
    RespawnProtectionCatalog catalog;
    catalog.spawns.reserve(spawns->size());
    for (const auto& row : *spawns) {
        RespawnSpawn spawn;
        spawn.record = row.value("record", uint64_t{0});
        spawn.unflag_combatants = row.value("unflag_combatants", false);
        if (const auto effects = row.find("effects"); effects != row.end() && effects->is_array()) {
            for (const auto& effect : *effects) {
                spawn.effects.push_back(
                    RespawnProtectionEffect{effect.value("id", uint64_t{0}), effect.value("name", std::string{})});
            }
        }
        if (spawn.record != 0) catalog.spawns.push_back(std::move(spawn));
    }
    if (catalog.spawns.empty()) {
        error = "respawn-spawn.json named no spawn";
        return std::nullopt;
    }
    return catalog;
}

}  // namespace aoc::world
