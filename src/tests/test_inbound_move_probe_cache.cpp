// Unit tests for aoc::net::InboundMoveProbeCache.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "net/connection/inbound_move_probe_cache.h"

#include <cassert>
#include <chrono>
#include <cstdio>

int main() {
    using Cache = aoc::net::InboundMoveProbeCache;
    using namespace std::chrono;

    const auto t0 = Cache::Clock::now();

    // 1. Unlocked state caches across arbitrary time until revision changes.
    {
        Cache cache;
        assert(!cache.lock_cache_hit(1, t0));
        assert(!cache.packet_terms().has_value());

        cache.store_lock_probe(1, /*movement_locked=*/false, Cache::Clock::time_point::max(), "Aeloria");
        assert(cache.lock_cache_hit(1, t0));
        assert(cache.lock_cache_hit(1, t0 + hours(1)));
        assert(!cache.cached_movement_locked());
        assert(!cache.cached_rotation_locked());
        assert(cache.cached_name() == "Aeloria");

        // Any revision bump invalidates immediately.
        assert(!cache.lock_cache_hit(2, t0));
    }

    // 2. Locked state stays valid strictly before lock_valid_until and expires on the exact tick.
    {
        Cache cache;
        cache.store_lock_probe(5, /*movement_locked=*/true, t0 + milliseconds(1500), "Aeloria");
        assert(cache.lock_cache_hit(5, t0 + milliseconds(1499)));
        assert(cache.cached_movement_locked());
        assert(!cache.cached_rotation_locked());
        assert(!cache.lock_cache_hit(5, t0 + milliseconds(1500)));
        assert(!cache.lock_cache_hit(6, t0 + milliseconds(500)));
    }

    // 2b. Combined movement+rotation lock (e.g. Status_OffBalance) and
    // rotation-only lock both cache until lock_valid_until and expire on the exact tick.
    {
        Cache cache;
        cache.store_lock_probe(7, /*movement_locked=*/true, t0 + milliseconds(3000), "RogueTarget",
                               /*rotation_locked=*/true);
        assert(cache.lock_cache_hit(7, t0 + milliseconds(2999)));
        assert(cache.cached_movement_locked());
        assert(cache.cached_rotation_locked());
        assert(!cache.lock_cache_hit(7, t0 + milliseconds(3000)));
        assert(!cache.lock_cache_hit(8, t0 + milliseconds(1000)));

        cache.store_lock_probe(8, /*movement_locked=*/false, t0 + milliseconds(2000), "RogueTarget",
                               /*rotation_locked=*/true);
        assert(cache.lock_cache_hit(8, t0 + milliseconds(1999)));
        assert(!cache.cached_movement_locked());
        assert(cache.cached_rotation_locked());
        assert(!cache.lock_cache_hit(8, t0 + milliseconds(2000)));
        assert(!cache.lock_cache_hit(9, t0 + milliseconds(500)));
    }

    // 3. Per-packet move terms scope cleanly and reset clears all state.
    {
        Cache cache;
        cache.set_packet_terms({.gm_free = true, .move_speed_mult = 1.35f});
        assert(cache.packet_terms().has_value());
        assert(cache.packet_terms()->gm_free);
        assert(cache.packet_terms()->move_speed_mult == 1.35f);

        cache.clear_packet_terms();
        assert(!cache.packet_terms().has_value());

        cache.store_lock_probe(9, false, Cache::Clock::time_point::max(), "Bob", true);
        cache.set_packet_terms({.gm_free = false, .move_speed_mult = 1.0f});
        cache.reset();
        assert(!cache.lock_cache_hit(9, t0));
        assert(!cache.cached_movement_locked());
        assert(!cache.cached_rotation_locked());
        assert(!cache.packet_terms().has_value());
        assert(cache.cached_name().empty());
    }

    std::puts("test_inbound_move_probe_cache: ok");
    return 0;
}
