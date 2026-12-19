#include "features/combat/data/direct_hit_caps.h"

#include <cmath>
#include <limits>

namespace aoc::abilities {

bool count_direct_hit(const HitCaps& caps, uint64_t actor, int firing, HitTally& tally,
                      const HitCapEvaluator& evaluate) {
    // CL439850 EvaluateExpressionAsInt (protocol-ref) uses cvttsd2si:
    // truncate toward zero. CreateHit compares accumulated counts with the
    // enabled cap before constructing a new target (protocol-ref).
    // See docs/tank-fixes.md for the native evidence.
    const auto limit = [&](const std::string& expression, int count) {
        if (expression.empty()) return true;
        const auto value = evaluate(expression);
        return value && std::isfinite(*value) && *value <= std::numeric_limits<int>::max()
            && *value >= std::numeric_limits<int>::min() && count < static_cast<int>(*value);
    };
    const auto per_actor = tally.per_actor.find(actor);
    const auto per_firing = tally.per_firing.find(firing);
    if (!limit(caps.max_targets, per_firing == tally.per_firing.end() ? 0 : per_firing->second)
        || !limit(caps.max_per_target, per_actor == tally.per_actor.end() ? 0 : per_actor->second)
        || !limit(caps.max_global, tally.total))
        return false;
    ++tally.per_actor[actor];
    ++tally.per_firing[firing];
    ++tally.total;
    return true;
}

} // namespace aoc::abilities
