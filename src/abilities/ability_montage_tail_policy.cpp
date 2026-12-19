#include "abilities/ability_montage_tail_policy.h"

#include <algorithm>
#include <cmath>

namespace aoc::abilities {

std::chrono::milliseconds AbilityMontageTailPolicy::extra_tail_after_gate(
    const AbilityTiming& record, int32_t animation, double play_rate) {
    if (record.ends_at_length(animation)) return std::chrono::milliseconds::zero();
    const auto step = record.for_step(animation);
    const double gate = static_cast<double>(step.gate());
    if (!(gate > 0.0) || !std::isfinite(gate)) return std::chrono::milliseconds::zero();

    double max_lock_end = 0.0;
    for (const auto& lock : step.locks) {
        if (std::isfinite(lock.end)) max_lock_end = std::max(max_lock_end, static_cast<double>(lock.end));
    }
    if (!(max_lock_end > gate)) return std::chrono::milliseconds::zero();

    const double extra_s = step.wall_from(gate, max_lock_end, play_rate);
    if (!std::isfinite(extra_s) || !(extra_s > 0.0)) return std::chrono::milliseconds::zero();
    return std::chrono::milliseconds(static_cast<int64_t>(std::lround(extra_s * 1000.0)));
}

}  // namespace aoc::abilities
