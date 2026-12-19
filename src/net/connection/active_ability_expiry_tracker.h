#pragma once
// Hot-path state machine for `GameServer::expire_active_ability`
// (`TickPart::Players`, 62.5 Hz per connected player).
//
// `take_use_end` intentionally keeps `ClientState::last_trigger_ability` and
// `animation_free_at` populated after a use finishes so anti-cheat and hit
// attribution can still identify the last trigger. Without tracking whether
// that slot has already been expired, `expire_active_ability` re-runs catalog
// lookups, timing math, `montage_speed`, and `end_ability` on every 16 ms tick
// for every idle player (~10,875 wasted calls/sec at 174 players).
//
// `ActiveAbilityExpiryTracker` provides two O(1) fast paths keyed by a compact
// `Fingerprint` of the trigger slot:
//   1. `SkipSettled`: the slot has already completed `end_ability` +
//      `take_use_end` and no active item or cleanup override remains.
//   2. `WaitCachedDeadline`: the slot's computed expiry deadline `over` has
//      not yet arrived and its fingerprint is unchanged.

#include <chrono>
#include <cstdint>

namespace aoc::net {

/// Tracks expiry deadlines and settled state for a connection's active ability slot.
class ActiveAbilityExpiryTracker final {
public:
    using Clock = std::chrono::steady_clock;

    struct Fingerprint {
        uint64_t ability_id = 0;
        int32_t instance = 0;
        int animation = 0;
        Clock::time_point ability_start{};
        Clock::time_point animation_free_at{};
        bool live = false;
        bool has_active_item = false;
        bool has_cleanup_override = false;
        Clock::time_point cleanup_at{};

        bool operator==(const Fingerprint&) const = default;
    };

    enum class Decision : uint8_t {
        ComputeDeadline,
        WaitCachedDeadline,
        SkipSettled,
    };

    /// Decides in O(1) whether `expire_active_ability` can skip work or must
    /// compute/enforce the expiry deadline.
    Decision evaluate(const Fingerprint& fp, Clock::time_point now) const noexcept;

    /// Caches a computed expiry deadline `over` for `fp` while `now < over`.
    void cache_deadline(const Fingerprint& fp, Clock::time_point over) noexcept;

    /// Marks the post-expiry fingerprint `fp` settled so subsequent 62.5 Hz
    /// ticks skip catalog lookups and `end_ability` until the slot changes.
    /// Only settles when no live use, active item, or cleanup override remains.
    void mark_settled(const Fingerprint& fp) noexcept;

    /// Clears all cached state (e.g., on connection reset).
    void reset() noexcept {
        settled_ = false;
        settled_fp_ = {};
        deadline_valid_ = false;
        deadline_fp_ = {};
        cached_deadline_ = {};
    }

private:
    bool settled_ = false;
    Fingerprint settled_fp_{};

    bool deadline_valid_ = false;
    Fingerprint deadline_fp_{};
    Clock::time_point cached_deadline_{};
};

}  // namespace aoc::net
