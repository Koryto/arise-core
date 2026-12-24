// aoc::world::GameClock (world/game_clock.h): the synchronized clock reads in retail's range and exact in a
// float, and the Unix -> synchronized conversion migration 19 and the format-1 job loader apply is right
// (docs/cooldown-clock.md "The server's clock (2026-09-30)").
#include "world/game_clock.h"

#undef NDEBUG
#include <cassert>
#include <iostream>

using aoc::world::GameClock;

int main() {
    constexpr double kClientStart = 9115200.0;  // the instance clock a fresh client starts at (docs/cooldown-clock.md)
    constexpr double kFloatExact = 16777216.0;  // 2^24: above it a float steps by 2 s or more
    // ponytail: this fails on the day the clock reaches 2^24 (around 2027-03-14), which is the point: re-epoch then.
    const double now = GameClock::seconds();
    assert(now > kClientStart && now < kFloatExact);

    // A whole second in that range survives the client's float cast of StartTime + Duration (P1.md).
    assert(static_cast<double>(static_cast<float>(now + 60.0)) - static_cast<double>(static_cast<float>(now)) < 61.0);  // 1.79e9 steps 128 s
    assert(static_cast<double>(static_cast<float>(9'780'000.0)) == 9'780'000.0);

    // The migration's arithmetic: Unix values move by the epoch, zero and converted values stay.
    constexpr double kEpoch = static_cast<double>(GameClock::kEpoch);
    constexpr double kSampleUnix = 1'797'972'338.0;
    constexpr double kSampleSync = kSampleUnix - kEpoch;
    assert(GameClock::from_unix(kSampleUnix) == kSampleSync);
    assert(GameClock::from_unix(kSampleSync) == kSampleSync);
    assert(GameClock::from_unix(0.0) == 0.0);
    assert(GameClock::from_unix(GameClock::from_unix(kSampleUnix)) == kSampleSync);  // idempotent
    std::cout << "test_game_clock: ok\n";
}
