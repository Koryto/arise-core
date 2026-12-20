// aoc::world::GameClock (world/game_clock.h): the synchronized clock starts where a client accepts it and a float holds
// it to the second, whatever the date, and the stores' conversion to and from Unix seconds (migration 232) round-trips
// and keeps "never", "not yet" and the order of an old record's times.
#include "world/game_clock.h"

#undef NDEBUG
#include <cassert>
#include <iostream>

using aoc::world::GameClock;

int main() {
    constexpr double kClientStart = 9'115'200.0;  // the instance clock a fresh client starts at (docs/cooldown-clock.md)
    constexpr double kFloatExact = 16'777'216.0;  // 2^24: above it a float steps by 2 s or more

    // The clock starts at kStartValue in every process: above the client's floor, and exact in a float for 78 days.
    const double now = GameClock::seconds();
    assert(now >= GameClock::kStartValue && now < GameClock::kStartValue + 60.0);
    static_assert(GameClock::kStartValue > kClientStart);
    static_assert(GameClock::kStartValue + 78.0 * 86'400.0 < kFloatExact);
    assert(static_cast<double>(static_cast<float>(now + 60.0)) - static_cast<double>(static_cast<float>(now)) < 61.0);

    // Store and load: a time round-trips through Unix seconds; "never" (0) and "not yet" (-1) are kept as they are.
    const double epoch = static_cast<double>(GameClock::epoch());
    assert(GameClock::to_unix(5'000.0) == epoch + 5'000.0);
    assert(GameClock::from_unix(GameClock::to_unix(1'234.5)) == 1'234.5);
    for (const double sentinel : {0.0, -1.0})
        assert(GameClock::to_unix(sentinel) == sentinel && GameClock::from_unix(sentinel) == sentinel);

    // A time from before the clock started is held at 1, long past, never mistaken for 0 or -1.
    assert(GameClock::from_unix(1'000'000'001.0) == 1.0);
    // A record's times moved with one offset keep their distances, the earliest landing at 1.
    const double old = epoch - 100'000.0;
    const double offset = GameClock::unix_offset(old);
    assert(GameClock::from_unix(old, offset) == 1.0 && GameClock::from_unix(old + 30.0, offset) == 31.0);
    assert(GameClock::unix_offset(epoch + 5'000.0) == epoch);  // a time on the clock uses the plain epoch
    std::cout << "test_game_clock: ok\n";
}
