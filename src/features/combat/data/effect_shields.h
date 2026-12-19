#pragma once

#include "world/status_effects.h"

namespace aoc::combat {

// Spends live held TempHealth in entry order so expiry returns only its remainder.
// Also reduces remaining; returns absorbed.
float spend_effect_shields(std::vector<world::StatusEffect>& effects, float& remaining,
                          std::chrono::steady_clock::time_point now);

}  // namespace aoc::combat
