#include "features/combat/data/effect_shields.h"

#include <algorithm>

namespace aoc::combat {

float spend_effect_shields(std::vector<world::StatusEffect>& effects, float& remaining,
                          std::chrono::steady_clock::time_point now) {
    float absorbed = 0;
    for (auto& effect : effects) {
        if (effect.removed ||
            (effect.expires.time_since_epoch().count() && effect.expires <= now)) continue;
        bool held_one = false;
        for (auto& [stat, held] : effect.moved) {
            // Character::spend_status_shields has the same per-entry
            // accounting. Keeping the spent amount on expiry creates debt.
            if (stat != "TempHealth" || !(held > 0) || !(remaining > 0)) continue;
            const auto part = std::min(held, remaining);
            held -= part;
            remaining -= part;
            absorbed += part;
            held_one = true;
        }
        const bool spent = held_one && !effect.granted &&
            std::all_of(effect.moved.begin(), effect.moved.end(), [](const auto& held) {
                return held.first == "TempHealth" && !(held.second > 0);
            });
        if (spent) { effect.expires = now; effect.removed = true; }
        if (!(remaining > 0)) break;
    }
    return absorbed;
}

}  // namespace aoc::combat
