// aoc::world::GameClock (world/game_clock.h): the server's clock is Unix time, and the client's clock the codecs state
// times on starts where a client accepts it and a float holds it to the second, whatever the date.
#include "world/game_clock.h"

#undef NDEBUG
#include <cassert>
#include <chrono>
#include <iostream>

using aoc::world::GameClock;

int main() {
    constexpr double kClientStart = 9'115'200.0;  // the instance clock a fresh client starts at (docs/cooldown-clock.md)
    constexpr double kFloatExact = 16'777'216.0;  // 2^24: above it a float steps by 2 s or more

    // The server's clock is the wall clock's Unix time.
    const double now = GameClock::seconds();
    const double wall = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    assert(now <= wall && wall - now < 1.0);

    // The client's clock starts at kStartValue in every process: above the client's floor, exact in a float for 78 days.
    const double client_now = GameClock::to_client(now);
    assert(client_now >= GameClock::kStartValue && client_now < GameClock::kStartValue + 60.0);
    static_assert(GameClock::kStartValue > kClientStart);
    static_assert(GameClock::kStartValue + 78.0 * 86'400.0 < kFloatExact);
    assert(static_cast<double>(static_cast<float>(client_now + 60.0)) - static_cast<double>(static_cast<float>(client_now)) <
           61.0);

    // A time stated to the client and read back is the same time; "never" (0) and "not yet" (-1) pass through.
    const double epoch = static_cast<double>(GameClock::epoch());
    assert(GameClock::to_client(epoch + 5'000.0) == 5'000.0);
    assert(GameClock::from_client(GameClock::to_client(now)) == now);
    for (const double sentinel : {0.0, -1.0})
        assert(GameClock::to_client(sentinel) == sentinel && GameClock::from_client(sentinel) == sentinel);
    std::cout << "test_game_clock: ok\n";
}
