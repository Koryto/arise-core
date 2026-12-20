#pragma once
// The server's synchronized clock: Unix seconds, the one every absolute time on the server (cooldowns, gathering and
// spawn timers, plot phase ends, processing jobs, quests) is read on and every stored one persisted on (migration 232).
// The client reads these times on its own clock and casts them to float, so the codecs state them with to_client.
// docs/cooldown-clock.md "The server's clock (2026-09-30)", probe P1 (docs/crafting-wire.md "Probe P1").
#include <chrono>
#include <cmath>
#include <cstdint>

namespace aoc::world {

class GameClock {
public:
    /// What the client's clock reads when the process starts. The client casts absolute times to float, exact to the
    /// second only below 2^24 = 16777216, and starts its own instance clock at 9115200 (protocol-ref). Starting at 1e7
    /// keeps the client's clock exact for about 78 days of uptime. A restart moves it back; the login ClientSetTime is
    /// sent twice so the client's max(previous, current) guard does not hold the lower value off (send_client_time).
    static constexpr double kStartValue = 10'000'000.0;

    /// Seconds now: Unix time.
    static double seconds() {
        return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    }

    /// Unix seconds subtracted on the way to the client: whole seconds, fixed at first use for the life of the process.
    static int64_t epoch() {
        static const int64_t value = static_cast<int64_t>(std::floor(seconds())) - static_cast<int64_t>(kStartValue);
        return value;
    }

    /// A time as the client's clock states it. 0 and below ("never", "not yet") pass through as they are.
    static double to_client(double unix_seconds) {
        return unix_seconds > 0.0 ? unix_seconds - static_cast<double>(epoch()) : unix_seconds;
    }

    /// A time the client stated on its clock, as Unix seconds: to_client undone.
    static double from_client(double client_seconds) {
        return client_seconds > 0.0 ? client_seconds + static_cast<double>(epoch()) : client_seconds;
    }
};

}  // namespace aoc::world
