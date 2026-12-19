#include "features/combat/data/hit_sight.h"

#include <algorithm>
#include <cmath>

namespace aoc::combat {

std::optional<SightCheck> hit_sight_check(SightPhase phase, bool required,
                                           const SightBody& source,
                                           const std::optional<SightBody>& recipient) {
    if (!required || !recipient || source.cache_id == recipient->cache_id)
        return std::nullopt;
    if (phase == SightPhase::Use) return SightCheck{source, *recipient, false};
    return SightCheck{*recipient, source, true};
}

std::optional<int> notify_targeting_key(const aoc::abilities::AbilityTiming& timing,
                                          int animation, int hit_key, float montage, int projectile) {
    if (projectile) return std::nullopt;
    const auto step = timing.for_step(animation);
    for (const auto& hit : step.hits) {
        if (std::abs(hit.at - montage) > 0.0001f) continue;
        if (hit.key == hit_key || std::find(hit.also.begin(), hit.also.end(), hit_key) != hit.also.end())
            return hit.targeting;
    }
    for (const auto& window : step.windows) {
        if (window.key != hit_key) continue;
        const float interval = window.multiple_hits && window.interval > 0 ? window.interval : 0;
        for (int tick = 0; tick < aoc::abilities::kWindowTicksMax; ++tick) {
            if (std::abs(window.at + interval * tick - montage) <= 0.0001f) return window.targeting_key;
            if (interval <= 0 || interval * (tick + 1) >= window.duration) break;
        }
    }
    return std::nullopt;
}

}  // namespace aoc::combat
