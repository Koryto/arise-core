#include "features/dynamic_events/data/world_event_config.h"

#include "features/dynamic_events/data/event_types.h"

#include <fstream>
#include <stdexcept>

namespace aoc::dynamic_events {

std::string WorldEventConfig::mode(std::string_view event) const {
    for (const auto& [name, mode] : modes)
        if (same_name(name, event)) return mode;
    return "manual";
}

bool WorldEventConfig::enforces_stage_timeout(std::string_view event) const {
    for (const auto& [name, on] : stage_timeouts)
        if (same_name(name, event)) return on;
    return enforce_stage_timeout;
}

WorldEventConfig WorldEventConfig::load(const std::filesystem::path& config_dir) {
    const auto path = config_dir / kFile;
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    return from_json(nlohmann::json::parse(file));
}

WorldEventConfig WorldEventConfig::from_json(const nlohmann::json& document) {
    WorldEventConfig config;
    config.enabled = document.value("enabled", config.enabled);
    config.schedule = document.value("schedule", config.schedule);
    if (config.schedule != "off" && config.schedule != "manual" && config.schedule != "retail")
        throw std::runtime_error("world-events.json: schedule " + config.schedule + " is not off, manual or retail");
    config.stand_budget_per_tick = document.value("stand_budget_per_tick", config.stand_budget_per_tick);
    if (!config.stand_budget_per_tick) config.stand_budget_per_tick = 1;
    config.enforce_stage_timeout = document.value("enforce_stage_timeout", config.enforce_stage_timeout);
    config.zone_fallback_display1 = document.value("zone_fallback_display1", config.zone_fallback_display1);
    config.harbinger_lockout = document.value("harbinger_lockout", config.harbinger_lockout);
    config.corpse_s = document.value("corpse_s", config.corpse_s);
    config.exterior_always_on = document.value("exterior_always_on", config.exterior_always_on);
    config.harbinger_exterior = document.value("harbinger_exterior", config.harbinger_exterior);
    if (config.harbinger_exterior != "all" && config.harbinger_exterior != "half" && config.harbinger_exterior != "p0" &&
        config.harbinger_exterior != "off")
        throw std::runtime_error("world-events.json: harbinger_exterior " + config.harbinger_exterior +
                                 " is not all, half, p0 or off");
    config.harbinger_chests = document.value("harbinger_chests", config.harbinger_chests);
    if (config.harbinger_chests != "stand_in" && config.harbinger_chests != "own" && config.harbinger_chests != "off")
        throw std::runtime_error("world-events.json: harbinger_chests " + config.harbinger_chests +
                                 " is not stand_in, own or off");
    config.harbinger_chest_markers = document.value("harbinger_chest_markers", config.harbinger_chest_markers);
    config.harbinger_commander_kits = document.value("harbinger_commander_kits", config.harbinger_commander_kits);
    config.harbinger_wardens = document.value("harbinger_wardens", config.harbinger_wardens);
    config.reward_chests = document.value("reward_chests", config.reward_chests);
    config.outcome_title_rows = document.value("outcome_title_rows", config.outcome_title_rows);
    if (const auto it = document.find("reward_node_xp"); it != document.end()) {
        if (!it->is_object()) throw std::runtime_error("world-events.json: reward_node_xp is not an object");
        config.reward_node_xp.clear();
        for (const auto& [value, amount] : it->items()) {
            if (amount.is_null()) config.reward_node_xp[value] = std::nullopt;
            else if (amount.is_number_integer()) config.reward_node_xp[value] = amount.get<int32_t>();
            else throw std::runtime_error("world-events.json: reward_node_xp." + value + " is not a whole number or null");
        }
    }
    config.reward_unclaimed = document.value("reward_unclaimed", config.reward_unclaimed);
    if (config.reward_unclaimed != "drop" && config.reward_unclaimed != "backpack")
        throw std::runtime_error("world-events.json: reward_unclaimed " + config.reward_unclaimed +
                                 " is not drop or backpack");
    config.reward_chest_claimed = document.value("reward_chest_claimed", config.reward_chest_claimed);
    if (config.reward_chest_claimed != "hide" && config.reward_chest_claimed != "stay")
        throw std::runtime_error("world-events.json: reward_chest_claimed " + config.reward_chest_claimed +
                                 " is not hide or stay");
    // A named copy: a loop over value(...).items() walks a temporary already destroyed.
    const auto events = document.value("events", nlohmann::json::object());
    for (const auto& [name, row] : events.items()) {
        const auto mode = row.value("mode", std::string{"manual"});
        if (mode != "retail" && mode != "manual" && mode != "housekeeping" && mode != "off")
            throw std::runtime_error("world-events.json: event " + name + " mode " + mode + " is not known");
        config.modes[name] = mode;
        if (const auto own = row.find("enforce_stage_timeout"); own != row.end()) {
            if (!own->is_boolean())
                throw std::runtime_error("world-events.json: event " + name + " enforce_stage_timeout is not true or false");
            config.stage_timeouts[name] = own->get<bool>();
        }
    }
    return config;
}

}  // namespace aoc::dynamic_events
