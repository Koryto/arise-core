#include "features/players/data/breath.h"

#include <algorithm>

namespace aoc::players {

bool can_breathe(const BreathInput& input) {
    // protocol-ref: not swimming, or swimming on top, or a consumption rate of ~0 (and a mount with
    // bAllowsUnderwaterBreathing, which is not carried: breath.h). `!(rate > eps)` also answers a NaN rate with
    // "breathes" rather than draining the reserve into NaN.
    return !input.head_under_water || !(input.consumption_rate > BreathConstants::kConsumptionEpsilon);
}

bool BreathState::is_empty(const BreathSnapshot& snapshot) {
    return !snapshot.is_breathing && snapshot.current_seconds <= 0.0f;
}

BreathStep BreathState::report(const BreathSnapshot& before) const {
    BreathStep out;
    out.dirty = !(snap_ == before);
    out.breathing_changed = snap_.is_breathing != before.is_breathing;
    out.went_empty = is_empty(snap_) && !is_empty(before);
    return out;
}

BreathStep BreathState::step(float dt, const BreathInput& input) {
    const BreathSnapshot before = snap_;
    const float seconds = std::max(0.0f, dt);
    snap_.is_breathing = can_breathe(input);
    if (snap_.is_breathing) {
        // min() lands on EXACTLY kMaxSeconds: PopulateBar closes the bar only at |fraction - 1| <= 1e-8.
        snap_.current_seconds = std::min(BreathConstants::kMaxSeconds,
                                         snap_.current_seconds + seconds * BreathConstants::kRecoverySecondsPerSecond);
    } else {
        snap_.current_seconds = std::max(0.0f, snap_.current_seconds - seconds * input.consumption_rate);
    }
    return report(before);
}

BreathStep BreathState::clear() {
    const BreathSnapshot before = snap_;
    snap_ = BreathSnapshot{};
    return report(before);
}

}  // namespace aoc::players
