#pragma once
// The server's synchronized clock: the one every absolute time stated to a client (ClientSetTime, cooldowns,
// gathering and spawn timers, plot phase ends, processing jobs) is read on. Stores keep Unix seconds and convert at
// their edge (to_unix on save, from_unix on load), so the clock's epoch can be chosen per process.
// docs/cooldown-clock.md "The server's clock (2026-09-30)", probe P1 (docs/crafting-wire.md "Probe P1").
#include <chrono>
#include <cmath>
#include <cstdint>

namespace aoc::world {

class GameClock {
public:
    /// What the clock reads when the process starts. The client casts absolute times to float, exact to the second
    /// only below 2^24 = 16777216, and starts its own instance clock at 9115200 (protocol-ref). Starting at 1e7 keeps
    /// the clock exact for about 78 days of uptime. A restart moves the clock back; the login ClientSetTime is sent
    /// twice so the client's max(previous, current) guard does not hold the lower value off (send_client_time).
    static constexpr double kStartValue = 10'000'000.0;

    /// The fixed epoch the clock used before migration 232 moved every stored time to Unix seconds. Only the
    /// processing-job state blobs of format 2 still hold a time on it (ProcessingJobStore::load).
    static constexpr int64_t kFixedEpoch = 1'781'000'000;

    /// A stored time above this is a Unix value (1e9 is 2001); 0 and -1 ("never", "not yet") pass through unconverted.
    static constexpr double kUnixFloor = 1'000'000'000.0;

    /// Unix seconds subtracted from the system clock: whole seconds, fixed at first use for the life of the process.
    static int64_t epoch() {
        static const int64_t value = static_cast<int64_t>(std::floor(unix_now())) - static_cast<int64_t>(kStartValue);
        return value;
    }

    /// Seconds now on the synchronized clock.
    static double seconds() { return unix_now() - static_cast<double>(epoch()); }

    /// A stored Unix time on this process's clock. A time from before the clock's start would read 0 or below, where
    /// the stores keep "never" and "not yet", so it is held at 1: long past, and never mistaken for either.
    static double from_unix(double stored) { return from_unix(stored, unix_offset(stored)); }

    /// The same with the offset of a record whose times game code compares with each other (a story quest's start,
    /// completion and pile expiry): unix_offset of the record's earliest time, applied to every one of them, so an old
    /// record lands at 1 as a whole and keeps the distances between its times.
    static double from_unix(double stored, double offset) { return stored > kUnixFloor ? stored - offset : stored; }

    /// epoch(), or for a time that would read below 1 on this clock, the offset that puts it at 1.
    static double unix_offset(double earliest) {
        const auto e = static_cast<double>(epoch());
        return earliest > kUnixFloor && earliest - e < 1.0 ? earliest - 1.0 : e;
    }

    /// A time on this process's clock as the Unix seconds a store keeps. 0 and below ("never", "not yet") stay as they
    /// are. A time held at 1 (or moved near it with its record) is written back as that long-past time: its date is
    /// not kept, only its order.
    static double to_unix(double clock) { return clock > 0.0 ? clock + static_cast<double>(epoch()) : clock; }

private:
    static double unix_now() {
        return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    }
};

}  // namespace aoc::world
