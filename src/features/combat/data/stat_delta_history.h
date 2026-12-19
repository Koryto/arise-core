#pragma once
#include "world/effect_clock.h"

#include <chrono>
#include <deque>
#include <optional>

namespace aoc::world {

// Shake It Off sums signed Health stat mods in combat history over four
// seconds. Pool regeneration and administrative changes are not hit events.
class StatDeltaHistory {
public:
    using Clock = std::chrono::steady_clock;
    void record(float delta, Clock::time_point now = EffectClock::now());
    std::optional<float> delta_over(double seconds, Clock::time_point now) const;

private:
    // The sole GetStatDeltaOverTime expression in CL439850's CacheDB is
    // Tank_ShakeItOff_Heal's four-second window; docs/tank-fixes.md.
    static constexpr double kRetainedSeconds = 4.0;
    struct Change { Clock::time_point at; float delta; };
    std::deque<Change> changes_;
};

}  // namespace aoc::world
