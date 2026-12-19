// Holds the bodies moved out of GameServer (features/combat/net/game_server_combat.cpp).
// The header's own file comment explains the thing.
#include "abilities/repeated_landings.h"

#include <algorithm>
#include <cstddef>
#include <vector>

#include <spdlog/spdlog.h>

namespace aoc::abilities {

void repeat_held_loop(const AbilityDefinition* definition, const AbilityTiming* timing, double play,
                      std::vector<AbilityEvent>& impacts) {
    if (!definition || !definition->held || !timing || definition->max_hold_seconds <= 0 || play <= 0)
        return;
    const auto& sections = timing->sections;
    for (size_t i = 0; i + 1 < sections.size(); ++i) {
        const double from = sections[i], to = sections[i + 1];
        if (from <= 0 || to <= from) continue;
        std::vector<aoc::abilities::AbilityEvent> inside;
        for (auto& impact : impacts) {
            if (impact.montage < from || impact.montage >= to) continue;
            impact.released = static_cast<float>(timing->at_wall(impact.montage, play, 0.0));
            inside.push_back(impact);
        }
        if (inside.empty()) continue;
        const double period = (to - from) / play;
        const double first_pass_ends = to / play;
        const int passes = std::max(0, static_cast<int>((definition->max_hold_seconds - first_pass_ends) / period));
        for (int pass = 1; pass <= passes; ++pass)
            for (auto impact : inside) {
                impact.at += static_cast<float>(pass * period);
                impact.released += static_cast<float>(pass * period);
                impacts.push_back(impact);
            }
        spdlog::info("[Combat] {} loops {:.2f}-{:.2f}s while held: {} landings a pass, up to {} more "
                     "pass(es) in its {:.1f}s hold", definition->name, from, to, inside.size(), passes,
                     definition->max_hold_seconds);
        return;
    }
}

void repeat_volley(const AbilityDefinition* definition, int volley_shots, std::vector<AbilityEvent>& impacts) {
    if (definition && definition->spends_every_charge && volley_shots > 1 && !impacts.empty()) {
        static constexpr float kVolleySpacing = 0.1f;
        const auto one = impacts;
        for (int shot = 1; shot < volley_shots; ++shot)
            for (auto again : one) {
                again.at += kVolleySpacing * static_cast<float>(shot);
                impacts.push_back(again);
            }
    }
}

}  // namespace aoc::abilities
