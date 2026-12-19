// config/durability.json's loader (world/durability_settings.h, docs/durability.md "Switches"): bodies only, the
// key table and its sources are in the header's comment.
#include "world/durability_settings.h"

#include <cmath>
#include <fstream>
#include <utility>

#include <nlohmann/json.hpp>

namespace aoc::world {

namespace {

void warn(std::vector<std::string>* warnings, std::string text) {
    if (warnings) warnings->push_back(std::move(text));
}

}  // namespace

std::string DurabilitySettings::describe() const {
    const auto on = [](bool b) { return b ? "on" : "off"; };
    return std::string("tool wear ") + on(tool_wear) + ", broken tool refused " + on(broken_tool_refused) +
           ", death wear " + on(death_wear) + ", broken gear gives stats " + on(broken_gear_gives_stats) +
           ", vendor repair " + on(vendor_repair);
}

DurabilitySettings DurabilitySettings::parse(const nlohmann::json& document, std::vector<std::string>* warnings) {
    DurabilitySettings s;
    if (!document.is_object()) {
        warn(warnings, "the file is not a JSON object: every default applies");
        return s;
    }
    static const std::pair<const char*, bool DurabilitySettings::*> kKeys[] = {
        {"tool_wear", &DurabilitySettings::tool_wear},
        {"broken_tool_refused", &DurabilitySettings::broken_tool_refused},
        {"death_wear", &DurabilitySettings::death_wear},
        {"broken_gear_gives_stats", &DurabilitySettings::broken_gear_gives_stats},
        {"vendor_repair", &DurabilitySettings::vendor_repair},
    };
    for (const auto& [key, member] : kKeys) {
        if (!document.contains(key)) continue;
        if (document.at(key).is_boolean()) s.*member = document.at(key).get<bool>();
        else warn(warnings, std::string(key) + " is not true/false: kept " + (s.*member ? "true" : "false"));
    }
    if (document.contains("repair_cost_scale")) {
        const auto& v = document.at("repair_cost_scale");
        if (v.is_number() && std::isfinite(v.get<double>()) && v.get<double>() >= 0.0 && v.get<double>() <= 10.0)
            s.repair_cost_scale = v.get<double>();
        else
            warn(warnings, "repair_cost_scale is not a number in 0..10: kept 1.0");
    }
    for (const auto& [key, value] : document.items()) {
        (void)value;
        if (!key.empty() && key[0] == '_') continue;
        bool known = (key == "repair_cost_scale");
        for (const auto& [k, member] : kKeys) if (key == k) known = true;
        if (!known) warn(warnings, "unknown key \"" + key + "\" is ignored");
    }
    return s;
}

DurabilitySettings DurabilitySettings::load(const std::filesystem::path& path, std::vector<std::string>* warnings,
                                            bool* missing) {
    std::ifstream input(path);
    if (missing) *missing = !input;
    if (!input) return DurabilitySettings{};
    return parse(nlohmann::json::parse(input), warnings);
}

}  // namespace aoc::world
