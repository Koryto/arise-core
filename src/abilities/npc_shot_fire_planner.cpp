#include "abilities/npc_shot_fire_planner.h"

#include <algorithm>

namespace aoc::abilities {

std::vector<NpcShotFirePlanner::Launch> NpcShotFirePlanner::launches(const AbilityTiming& step) {
    std::vector<Launch> out;
    if (step.speeds.empty()) return out;

    if (step.fires.empty()) {
        out.push_back(Launch{step.speeds.begin()->first, 0.0f});
        return out;
    }

    const auto thrown = step.launches();
    const size_t count = std::min(step.fires.size(), thrown.size());
    std::vector<Launch> raw;
    raw.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        raw.push_back(Launch{thrown[i], step.fires[i].at});
    }
    std::stable_sort(raw.begin(), raw.end(), [](const Launch& a, const Launch& b) {
        return a.at < b.at;
    });

    out.reserve(raw.size());
    for (const auto& launch : raw) {
        if (!out.empty() && (launch.at - out.back().at) <= kSimultaneousSalvoWindowS) {
            continue;
        }
        out.push_back(launch);
    }
    return out;
}

}  // namespace aoc::abilities
