// Unit tests for aoc::net::ActiveAbilityExpiryTracker.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "net/connection/active_ability_expiry_tracker.h"

#include <cassert>
#include <chrono>
#include <cstdio>

int main() {
    using Tracker = aoc::net::ActiveAbilityExpiryTracker;
    using Decision = Tracker::Decision;
    using namespace std::chrono;

    const auto t0 = Tracker::Clock::now();

    // 1. Fresh cast -> ComputeDeadline -> cache_deadline -> WaitCachedDeadline until over.
    {
        Tracker tracker;
        Tracker::Fingerprint active{
            .ability_id = 0x1234,
            .instance = 7,
            .animation = 0,
            .ability_start = t0,
            .animation_free_at = t0 + milliseconds(800),
            .live = true,
            .has_active_item = true,
        };
        assert(tracker.evaluate(active, t0) == Decision::ComputeDeadline);

        tracker.cache_deadline(active, t0 + milliseconds(1050));
        assert(tracker.evaluate(active, t0 + milliseconds(500)) == Decision::WaitCachedDeadline);
        assert(tracker.evaluate(active, t0 + milliseconds(1049)) == Decision::WaitCachedDeadline);
        assert(tracker.evaluate(active, t0 + milliseconds(1050)) == Decision::ComputeDeadline);

        // Shrinking animation_free_at invalidates the cached deadline immediately.
        auto shrunk = active;
        shrunk.animation_free_at = t0 + milliseconds(400);
        assert(tracker.evaluate(shrunk, t0 + milliseconds(500)) == Decision::ComputeDeadline);

        // Receipt cleanup override (Tank_Charge / Ranger_ScatterShot) invalidates the cached deadline.
        auto with_cleanup = active;
        with_cleanup.has_cleanup_override = true;
        with_cleanup.cleanup_at = t0 + milliseconds(600);
        assert(tracker.evaluate(with_cleanup, t0 + milliseconds(500)) == Decision::ComputeDeadline);
    }

    // 2. Settling after end_ability + take_use_end skips idle ticks until a new cast or active item appears.
    {
        Tracker tracker;
        Tracker::Fingerprint settled_fp{
            .ability_id = 0x1234,
            .instance = 0,
            .animation = 0,
            .ability_start = t0,
            .animation_free_at = t0 + milliseconds(800),
            .live = false,
            .has_active_item = false,
            .has_cleanup_override = false,
        };
        tracker.mark_settled(settled_fp);
        assert(tracker.evaluate(settled_fp, t0 + seconds(60)) == Decision::SkipSettled);

        // Re-adding an active item for the same ability (e.g., server/bot cast) wakes the tracker.
        auto bot_cast = settled_fp;
        bot_cast.has_active_item = true;
        assert(tracker.evaluate(bot_cast, t0 + seconds(60)) == Decision::ComputeDeadline);

        // New trigger with updated ability_start wakes the tracker.
        auto next_cast = settled_fp;
        next_cast.ability_start = t0 + seconds(5);
        next_cast.animation_free_at = t0 + seconds(6);
        next_cast.live = true;
        assert(tracker.evaluate(next_cast, t0 + seconds(5)) == Decision::ComputeDeadline);

        // Calling mark_settled while still live or holding an active item refuses to settle.
        tracker.mark_settled(bot_cast);
        assert(tracker.evaluate(bot_cast, t0 + seconds(60)) == Decision::ComputeDeadline);

        tracker.mark_settled(settled_fp);
        tracker.reset();
        assert(tracker.evaluate(settled_fp, t0 + seconds(60)) == Decision::ComputeDeadline);
    }

    std::puts("test_active_ability_expiry_tracker: ok");
    return 0;
}
