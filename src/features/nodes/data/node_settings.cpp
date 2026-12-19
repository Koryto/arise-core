#include "features/nodes/data/node_settings.h"

#include <cmath>
#include <fstream>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace aoc::world {

NodeSettings NodeSettings::load(const std::filesystem::path& path) {
    NodeSettings settings;
    std::error_code exists_error;
    if (!std::filesystem::exists(path, exists_error)) {
        spdlog::info("[Nodes] {} not found: no minimum level", path.string());
        return settings;
    }
    try {
        std::ifstream stream(path);
        if (!stream) throw std::runtime_error("cannot open");
        nlohmann::json document;
        stream >> document;
        if (const auto it = document.find("minimum_level"); it != document.end()) {
            if (!it->is_number_integer() || it->get<int64_t>() < 0 || it->get<int64_t>() > 6)
                throw std::runtime_error("minimum_level must be a whole number from 0 to 6, not " + it->dump());
            settings.minimum_level = static_cast<uint8_t>(it->get<int64_t>());
        }
        if (const auto it = document.find("minimum_level_harbours"); it != document.end()) {
            if (!it->is_boolean()) throw std::runtime_error("minimum_level_harbours must be true or false, not " + it->dump());
            settings.harbours = it->get<bool>();
        }
        if (const auto it = document.find("building_resource_seconds"); it != document.end()) {
            if (!it->is_number_integer() || it->get<int64_t>() < 0 || it->get<int64_t>() > 31536000)
                throw std::runtime_error("building_resource_seconds must be a whole number from 0 to 31536000, not " + it->dump());
            settings.building_resource_seconds = it->get<int64_t>();
        }
        const auto whole = [](const nlohmann::json& value, const char* key, int64_t lowest, int64_t highest) {
            if (!value.is_number_integer() || value.get<int64_t>() < lowest || value.get<int64_t>() > highest)
                throw std::runtime_error(std::string(key) + " must be a whole number from " + std::to_string(lowest) +
                                         " to " + std::to_string(highest) + ", not " + value.dump());
            return value.get<int64_t>();
        };
        const auto flag = [](const nlohmann::json& value, const char* key) {
            if (!value.is_boolean()) throw std::runtime_error(std::string(key) + " must be true or false, not " + value.dump());
            return value.get<bool>();
        };
        if (const auto it = document.find("building_resource_cap"); it != document.end())
            settings.building_resource_cap = static_cast<int32_t>(whole(*it, "building_resource_cap", 0, 2147483647));
        if (const auto it = document.find("building_resource_push"); it != document.end())
            settings.building_resource_push = flag(*it, "building_resource_push");
        if (const auto it = document.find("max_level_nodes"); it != document.end())
            settings.max_level_nodes = static_cast<int>(whole(*it, "max_level_nodes", 0, 255));
        if (const auto it = document.find("vassalship"); it != document.end()) {
            if (!it->is_object()) throw std::runtime_error("vassalship must be an object, not " + it->dump());
            auto& rules = settings.vassalship;
            rules.enabled = true;
            for (const auto& [key, value] : it->items()) {
                if (key == "enabled") rules.enabled = flag(value, "vassalship.enabled");
                else if (key == "minimum_level_to_acquire")
                    rules.minimum_level_to_acquire = static_cast<uint8_t>(whole(value, "vassalship.minimum_level_to_acquire", 1, 6));
                else if (key == "max_vassals") rules.max_vassals = static_cast<uint32_t>(whole(value, "vassalship.max_vassals", 0, 255));
                else if (key == "region_size_at_level") {
                    if (!value.is_array() || value.size() != rules.region_size_at_level.size())
                        throw std::runtime_error("vassalship.region_size_at_level must hold 7 sizes, one per level, not " + value.dump());
                    for (size_t level = 0; level < value.size(); ++level)
                        rules.region_size_at_level[level] =
                            static_cast<uint32_t>(whole(value[level], "vassalship.region_size_at_level[]", 1, 255));
                } else if (key == "acquire") {
                    if (value != "region" && value != "bordering")
                        throw std::runtime_error("vassalship.acquire must be \"region\" or \"bordering\", not " + value.dump());
                    rules.fill_region = value == "region";
                } else if (key == "region_required") rules.region_required = flag(value, "vassalship.region_required");
                else if (key == "settlements_only") rules.settlements_only = flag(value, "vassalship.settlements_only");
                else if (key != "_doc") throw std::runtime_error("vassalship." + key + " is not a setting");
            }
        }
        if (const auto it = document.find("experience"); it != document.end()) {
            if (!it->is_object()) throw std::runtime_error("experience must be an object, not " + it->dump());
            const auto amount = [&](const char* key, int32_t& into) {
                if (const auto found = it->find(key); found != it->end())
                    into = static_cast<int32_t>(whole(*found, (std::string("experience.") + key).c_str(), 0, 100000000));
            };
            const auto toggle = [&](const char* key, bool& into) {
                if (const auto found = it->find(key); found != it->end()) into = flag(*found, (std::string("experience.") + key).c_str());
            };
            amount("gather", settings.xp.gather);
            amount("kill", settings.xp.kill);
            amount("caravan", settings.xp.caravan);
            toggle("caravans", settings.xp.caravans);
            toggle("public_works", settings.xp.public_works);
            if (const auto mod = it->find("player_level_mod"); mod != it->end()) {
                if (!mod->is_array() || mod->size() != settings.xp.player_level_mod_percent.size())
                    throw std::runtime_error("experience.player_level_mod must list " +
                                             std::to_string(settings.xp.player_level_mod_percent.size()) +
                                             " numbers (player level 0 to 10 and above)");
                for (size_t i = 0; i < mod->size(); ++i) {
                    const auto& value = (*mod)[i];
                    if (!value.is_number() || value.get<double>() < 0.0 || value.get<double>() > 100.0)
                        throw std::runtime_error("experience.player_level_mod entries must be numbers from 0 to 100, not " +
                                                 value.dump());
                    settings.xp.player_level_mod_percent[i] = static_cast<int32_t>(std::llround(value.get<double>() * 100.0));
                }
            }
        }
        if (const auto it = document.find("maintenance"); it != document.end()) {
            if (!it->is_object()) throw std::runtime_error("maintenance must be an object, not " + it->dump());
            auto& rules = settings.maintenance;
            for (const auto& [key, value] : it->items()) {
                if (key == "anchor") rules.anchor = whole(value, "maintenance.anchor", 0, 4102444800);
                else if (key == "frequency_weeks")
                    rules.frequency_weeks = static_cast<int32_t>(whole(value, "maintenance.frequency_weeks", 1, 52));
                else if (key != "_doc") throw std::runtime_error("maintenance." + key + " is not a setting");
            }
        }
        if (const auto it = document.find("relic_spawns"); it != document.end()) {
            if (!it->is_object()) throw std::runtime_error("relic_spawns must be an object, not " + it->dump());
            auto& rules = settings.relic_spawns;
            for (const auto& [key, value] : it->items()) {
                if (key == "enabled") rules.enabled = flag(value, "relic_spawns.enabled");
                else if (key == "rally_seconds") rules.rally_seconds = whole(value, "relic_spawns.rally_seconds", 0, 86400);
                else if (key == "ground_lifetime_seconds")
                    rules.ground_lifetime_seconds = whole(value, "relic_spawns.ground_lifetime_seconds", 1, 86400);
                else if (key == "map_marker") rules.map_marker = flag(value, "relic_spawns.map_marker");
                else if (key == "map_marker_radius_cm")
                    rules.map_marker_radius_cm = static_cast<int32_t>(whole(value, "relic_spawns.map_marker_radius_cm", 100, 500000));
                else if (key != "_doc") throw std::runtime_error("relic_spawns." + key + " is not a setting");
            }
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Nodes] cannot read {}: {} -- every default", path.string(), ex.what());
        return NodeSettings{};
    }
    return settings;
}

}  // namespace aoc::world
