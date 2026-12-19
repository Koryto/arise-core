// Holds the bodies moved out of move_speed_mult.h.
// The header's own file comment explains the thing.
#include "world/move_speed_mult.h"

#include <algorithm>
#include <cmath>

namespace aoc::world {

float move_speed_mult_scale(float base, float effect_stats_delta,
                            std::optional<float> low,
                            std::optional<float> high) {
    float share = std::isfinite(base) ? base : 1.0f;
    if (std::isfinite(effect_stats_delta)) share += effect_stats_delta;
    if (low) share = std::max(*low, share);
    if (high) share = std::min(*high, share);
    return share;
}

float move_speed_mult_delta(const std::vector<StatusEffect>& effects,
                            std::chrono::steady_clock::time_point now) {
    float delta = 0.0f;
    for (const auto& effect : effects) {
        if (!effect.expires.time_since_epoch().count() || effect.expires <= now) continue;
        for (const auto& [stat, amount] : effect.moved)
            if (stat == "MoveSpeedMult") delta += amount;
    }
    return delta;
}

bool move_speed_mult_without_end(const StatusEffect& on) {
    if (on.expires.time_since_epoch().count()) return false;
    return std::any_of(on.moved.begin(), on.moved.end(),
                       [](const auto& mod) { return mod.first == "MoveSpeedMult"; });
}

}  // namespace aoc::world
