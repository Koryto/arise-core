// Holds the bodies moved out of combat_settings.h.
// The header's own file comment explains the thing.
#include "abilities/combat_settings.h"

namespace aoc::abilities {

CombatSettings CombatSettings::load(const std::filesystem::path& path) {
    CombatSettings settings;
    std::ifstream stream(path);
    if (!stream) return settings;
    nlohmann::json document;
    stream >> document;
    settings.melee_reach_scale = document.value("melee_reach_scale", settings.melee_reach_scale);
    settings.ranged_reach_scale = document.value("ranged_reach_scale", settings.ranged_reach_scale);
    settings.body_radius_scale =
        document.value("body_radius_scale", settings.body_radius_scale);
    settings.melee_requires_facing =
        document.value("melee_requires_facing", settings.melee_requires_facing);
    settings.idle_index = document.value("idle_index", settings.idle_index);
    settings.move_thin = document.value("move_thin", settings.move_thin);
    if (const auto cosmetic = document.find("cosmetic"); cosmetic != document.end() && cosmetic->is_object())
        settings.cosmetic_pet_hit_numbers = cosmetic->value("pet_hit_numbers", settings.cosmetic_pet_hit_numbers);
    settings.validate();
    return settings;
}

void CombatSettings::validate() const {
    if (!(melee_reach_scale > 0) || !(ranged_reach_scale > 0))
        throw std::invalid_argument("combat reach scales must be greater than zero");
    if (!(body_radius_scale >= 0))
        throw std::invalid_argument("combat body radius scale must not be negative");
}

namespace {
// The names `!ai` takes, in the order it says them.
struct CostSwitch {
    const char* name;
    bool CombatSettings::*field;
};
constexpr CostSwitch kCostSwitches[] = {{"index", &CombatSettings::idle_index},
                                        {"thin", &CombatSettings::move_thin}};
}  // namespace

bool CombatSettings::set_cost_switch(std::string_view name, std::optional<bool> on) {
    for (const auto& cost : kCostSwitches) {
        if (name != cost.name) continue;
        this->*cost.field = on.value_or(!(this->*cost.field));
        return true;
    }
    return false;
}

std::string CombatSettings::cost_switches() const {
    std::string line;
    for (const auto& cost : kCostSwitches) {
        if (!line.empty()) line += ", ";
        line += std::string(cost.name) + (this->*cost.field ? " on" : " off");
    }
    return line;
}

}  // namespace aoc::abilities
