#pragma once
// Reviewed Unyielding Wings and Shake It Off: quote CanBreakEffects and
// matching live effect instances before admission, remove them only after
// every gate and payment succeeds. Other classes need their own audit.
#include "abilities/ability_catalog.h"
#include "world/status_effects.h"
#include <chrono>
#include <functional>
#include <optional>
#include <vector>

namespace aoc::world { struct CharacterSnapshot; }

namespace aoc::abilities {

struct EffectBreakPlan {
    std::vector<aoc::world::StatusEffect> effects;
    bool contains(const aoc::world::StatusEffect& effect) const;
};

EffectBreakPlan plan_effect_breaks(const AbilityDefinition& ability,
                                   const std::vector<aoc::world::StatusEffect>& standing,
                                   std::chrono::steady_clock::time_point now,
                                   const std::function<std::optional<double>(const std::string&)>& evaluate);
std::vector<aoc::world::StatusEffect> without_planned_breaks(
    const std::vector<aoc::world::StatusEffect>& standing, const EffectBreakPlan& plan);
std::optional<aoc::world::StatusEffect> remaining_use_lock(
    const aoc::world::CharacterSnapshot& state, const EffectBreakPlan& plan,
    bool continuing, std::chrono::steady_clock::time_point now);

}  // namespace aoc::abilities
