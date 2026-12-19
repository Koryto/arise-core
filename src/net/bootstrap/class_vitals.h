#pragma once
#include "world/character_rules.h"
namespace aoc::net::bootstrap {
struct ClassVitals { float health, mana, stamina; };
// The emulator's own fallback for a class outside the eight rule sets
// CharacterRules::base_stats verifies -- an empty class_name from a create
// whose customization JSON could not be found (xclient_service.h:337-340).
// Shared so WorldState::login and WorldState::add_experience cannot drift
// onto two different fallbacks.
inline constexpr ClassVitals kUnknownClassFallback{100, 50, 100};
// Compatibility adapter for bootstrap callers; all class calculations live in
// CharacterRules so displayed attributes and derived vitals cannot drift.
inline std::optional<ClassVitals> initial_class_vitals(std::string_view name, uint32_t level) {
    const auto stats = world::CharacterRules::base_stats(name, level);
    if (!stats) return std::nullopt;
    return ClassVitals{stats->health, stats->mana, stats->stamina};
}
}
