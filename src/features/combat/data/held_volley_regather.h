#pragma once
// Pure decision rules for re-gathering held gathering-volley abilities (e.g. `Ranger_ScatterShot`)
// when the hold completes or is released (#1931).
//
// At button press, `strike_volume` gathers targets immediately so instant taps and press-time
// checks observe queued arrows. While the player holds and moves (for example running up a hill),
// their position, yaw, pitch, and line of sight change; re-gathering at release or non-branched
// completion replaces the stale unlaunched press-time volley with fresh release-time targets.
#include <cstdint>

namespace aoc::combat {

/// Stateless policy governing when a held gathering volley may replace its unlaunched press-time
/// hits with a fresh gather at release / branch time.
class HeldVolleyRegatherPolicy final {
public:
    /// Whether this held use should re-gather its cone targets now.
    /// Requires a held ability whose targeting gathers targets and fires projectiles, belonging
    /// to the active (non-stranded) trigger, whose arrows have neither already landed nor been
    /// locked by an earlier release, loop launch, or alternate branch (such as Concentrated
    /// Scattershot's full-charge straight shot).
    static bool should_regather(bool is_held, bool gathers_targets, bool has_fires,
                                bool stranded_use, bool already_struck,
                                bool already_locked) noexcept;

    /// Whether a queued hit from this use has already been released, looped, or branched,
    /// preventing a duplicate re-gather.
    static bool is_locked_hit(bool matches_use, bool hit_looped, bool hit_branched,
                              bool hit_from_release) noexcept;

    /// Whether a queued hit is an unlaunched press-time hit of this use that should be erased
    /// prior to re-gathering.
    static bool is_replaceable_hit(bool matches_use, bool hit_looped, bool hit_branched,
                                   bool hit_from_release) noexcept;
};

}  // namespace aoc::combat
