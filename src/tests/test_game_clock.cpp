// aoc::world::GameClock (world/game_clock.h): the synchronized clock reads in retail's range and exact in a
// float, the Unix -> synchronized conversion migration 19 and the format-1 job loader apply is right, and so is the
// move from the previous epoch's clock that migration 232 and the format-2 job loader apply
// (docs/cooldown-clock.md "The server's clock (2026-09-30)").
#include "world/game_clock.h"

#undef NDEBUG
#include <cassert>
#include <iostream>

using aoc::world::GameClock;

int main() {
    // The clock stands where a client accepts it (above its instance clock's start plus a day of uptime) and every
    // whole second of it is exact in a float. This fails on the day the clock reaches 2^24 (2027-03-17 09:53:36 UTC
    // under the epoch 1788500000), which is the point: re-epoch then (world/game_clock.h).
    const double now = GameClock::seconds();
    assert(now > GameClock::kClientStart + 86'400.0 && now < GameClock::kFloatExact);

    // A whole second in that range survives the client's float cast of StartTime + Duration (P1.md).
    assert(static_cast<double>(static_cast<float>(now + 60.0)) - static_cast<double>(static_cast<float>(now)) < 61.0);  // 1.79e9 steps 128 s
    assert(static_cast<double>(static_cast<float>(9'780'000.0)) == 9'780'000.0);
    // Past 2^24 a float no longer holds every second: what the previous epoch's clock read from 2026-12-20 on.
    assert(static_cast<double>(static_cast<float>(GameClock::kFloatExact + 1.0)) != GameClock::kFloatExact + 1.0);

    // The epoch moved forward, and by less than the room between the client's floor and 2^24: an instant that read
    // exact on the previous clock reads exact on this one too.
    constexpr double kShift = static_cast<double>(GameClock::kEpoch - GameClock::kPreviousEpoch);
    static_assert(GameClock::kEpoch > GameClock::kPreviousEpoch);
    assert(kShift == 7'500'000.0);
    assert(kShift < GameClock::kFloatExact - GameClock::kClientStart);

    // The Unix conversion: Unix values move by the current epoch, zero and converted values stay.
    assert(GameClock::from_unix(1'790'772'338.0) == 1'790'772'338.0 - 1'788'500'000.0);
    assert(GameClock::from_unix(2'272'338.0) == 2'272'338.0);
    assert(GameClock::from_unix(0.0) == 0.0);
    assert(GameClock::from_unix(GameClock::from_unix(1'790'772'338.0)) == 2'272'338.0);  // idempotent

    // The move from the previous epoch: one instant, the same on both clocks. 2026-12-20 12:00:00 UTC is 1797768000.
    constexpr double kInstantUnix = 1'797'768'000.0;
    const double on_previous = kInstantUnix - static_cast<double>(GameClock::kPreviousEpoch);
    const double on_current = kInstantUnix - static_cast<double>(GameClock::kEpoch);
    assert(on_previous == 16'768'000.0 && on_current == 9'268'000.0);
    assert(GameClock::from_previous_epoch(on_previous) == on_current);
    // The stores' "never" and "not yet" stay; a time the move would take to 0 or below is held at 1, still long past.
    assert(GameClock::from_previous_epoch(0.0) == 0.0);
    assert(GameClock::from_previous_epoch(-1.0) == -1.0);
    assert(GameClock::from_previous_epoch(5'000.0) == 1.0);
    assert(GameClock::from_previous_epoch(kShift) == 1.0);
    assert(GameClock::from_previous_epoch(kShift + 1.0) == 1.0);
    assert(GameClock::from_previous_epoch(kShift + 2.0) == 2.0);
    // Monotonic: two times keep their order, so every stored check that orders two times still holds.
    assert(GameClock::from_previous_epoch(9'000'000.0) <= GameClock::from_previous_epoch(9'000'000.5));
    assert(GameClock::from_previous_epoch(10.0) <= GameClock::from_previous_epoch(7'600'000.0));
    std::cout << "test_game_clock: ok\n";
}
