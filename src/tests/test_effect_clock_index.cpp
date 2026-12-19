// Unit tests for aoc::world::EffectClockIndex.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "world/effect_clock_index.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <vector>

int main() {
    using namespace aoc::world;
    using namespace std::chrono;

    const auto t0 = steady_clock::now();

    // 1. Quiet ticks are O(1) no-ops; due pops return keys sorted ascending.
    {
        EffectClockIndex idx;
        assert(!idx.has_due_expiry(t0));
        assert(!idx.has_due_tick(t0));

        idx.schedule(300, {t0 + seconds(5), t0 + seconds(2)});
        idx.schedule(100, {t0 + seconds(3), t0 + seconds(2)});
        idx.schedule(200, {t0 + seconds(3), std::nullopt});
        assert(idx.tracked_count() == 3);

        assert(!idx.has_due_expiry(t0 + seconds(2)));
        assert(idx.has_due_tick(t0 + seconds(2)));
        const auto ticks = idx.pop_due_ticks(t0 + seconds(2));
        assert((ticks == std::vector<uint64_t>{100, 300}));
        assert(!idx.has_due_tick(t0 + seconds(2)));

        const auto expiries = idx.pop_due_expiries(t0 + seconds(3));
        assert((expiries == std::vector<uint64_t>{100, 200}));
        assert(idx.tracked_count() == 1);  // only 300 still has an expiry at t0 + 5s

        const auto last = idx.pop_due_expiries(t0 + seconds(5));
        assert((last == std::vector<uint64_t>{300}));
        assert(idx.tracked_count() == 0);
    }

    // 2. Rescheduling and removing lazily invalidates older heap entries.
    {
        EffectClockIndex idx;
        idx.schedule(42, {t0 + seconds(1), t0 + seconds(1)});
        // Push deadline out to t0 + 10s
        idx.schedule(42, {t0 + seconds(10), std::nullopt});
        assert(!idx.has_due_expiry(t0 + seconds(5)));
        assert(!idx.has_due_tick(t0 + seconds(5)));
        assert(idx.has_due_expiry(t0 + seconds(10)));

        // Remove cancels pending wake completely.
        idx.remove(42);
        assert(!idx.has_due_expiry(t0 + seconds(100)));
        assert(idx.tracked_count() == 0);
    }

    // 3. compute_wake handles living timed/periodic effects, permanent buffs, and corpse reaping.
    {
        StatusEffect permanent;
        permanent.record = 1;
        permanent.name = "PermanentPassive";
        permanent.persists_through_death = true;

        StatusEffect timed_dot;
        timed_dot.record = 2;
        timed_dot.name = "Burn";
        timed_dot.expires = t0 + seconds(8);
        timed_dot.tick_seconds = 2.0;
        timed_dot.next_tick = t0 + seconds(2);

        // Living permanent-only -> no wake at all.
        auto w = EffectClockIndex::compute_wake({permanent}, /*alive=*/true);
        assert(!w.next_expiry.has_value());
        assert(!w.next_tick.has_value());

        // Living with timed DoT -> earliest expiry and tick.
        w = EffectClockIndex::compute_wake({permanent, timed_dot}, /*alive=*/true);
        assert(w.next_expiry == t0 + seconds(8));
        assert(w.next_tick == t0 + seconds(2));

        // Dead with non-persisting effect -> immediate expiry wake, no tick wake.
        w = EffectClockIndex::compute_wake({permanent, timed_dot}, /*alive=*/false);
        assert(w.next_expiry == EffectClockIndex::TimePoint::min());
        assert(!w.next_tick.has_value());

        // Dead with only persisting permanent effect + no non-persisting active sheet effects -> quiet!
        w = EffectClockIndex::compute_wake({permanent}, /*alive=*/false, false);
        assert(!w.next_expiry.has_value());
        assert(!w.next_tick.has_value());

        // Dead with non-persisting active sheet effect -> immediate expiry wake.
        w = EffectClockIndex::compute_wake({permanent}, /*alive=*/false, true);
        assert(w.next_expiry == EffectClockIndex::TimePoint::min());
    }

    std::puts("test_effect_clock_index: ok");
    return 0;
}
