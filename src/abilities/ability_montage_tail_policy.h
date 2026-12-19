#pragma once
// Computes the remaining montage follow-through tail past `AoCAnimEnd` so
// `GameServer::expire_active_ability()` does not cut off animations whose
// play-rate lock windows extend beyond their action-release gate.
//
// Example: `Tank_Aegis` marks `AoCAnimEnd` at 0.6000 s (releasing the Tank to
// act again), while its second play-rate lock runs from 0.6064 s to 1.1884 s
// and its `length` is unset. Ending the active ability at `0.6000 + 0.250 =
// 0.850 s` sent `ClientEndAbility` mid-animation. Keeping `animation_free_at`
// unchanged while deferring cleanup to cover the post-gate lock tail preserves
// full animation playback without adding any GCD latency.

#include "abilities/timing_catalog.h"

#include <chrono>
#include <cstdint>

namespace aoc::abilities {

/// Policy calculating extra wall-clock cleanup time past `AoCAnimEnd` for
/// montages without an explicit `length` whose lock windows extend past the
/// action-release gate.
class AbilityMontageTailPolicy {
public:
    /// Returns the extra wall-clock duration past `step.gate()` needed for the
    /// montage's follow-through lock windows to complete. Returns 0 ms when the
    /// step already ends at an explicit `length`, has no positive gate, or has
    /// no lock window extending past `step.gate()`.
    static std::chrono::milliseconds extra_tail_after_gate(const AbilityTiming& record,
                                                           int32_t animation,
                                                           double play_rate);
};

}  // namespace aoc::abilities
