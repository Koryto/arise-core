#include "abilities/recursion_caps.h"

namespace aoc::abilities {

int land_capped(const std::vector<uint64_t>& candidates, const RecursionCaps& caps, HitTally& tally,
                const std::function<bool(size_t)>& allows,
                const std::function<std::optional<std::function<void()>>(size_t)>& prepare) {
    int landings = 0;
    for (size_t i = 0; i < candidates.size(); ++i) {
        const uint64_t actor = candidates[i];
        if (!allows(i)) continue;
        if (caps.max_targets && landings >= *caps.max_targets) break;
        if (caps.max_global && tally.total >= *caps.max_global) break;
        if (caps.enforce_per_target && tally.per_actor[actor] >= caps.max_per_target) continue;
        auto landing = prepare(i);
        if (!landing) continue;
        ++tally.per_actor[actor];
        ++tally.total;
        ++landings;
        (*landing)();
    }
    return landings;
}

}  // namespace aoc::abilities
