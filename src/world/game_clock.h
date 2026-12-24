#pragma once
// The server's synchronized clock: the one every absolute time stated to a client (ClientSetTime, cooldowns,
// gathering and spawn timers, plot phase ends, processing jobs) is read on, and every stored one persisted on.
// docs/cooldown-clock.md "The server's clock (2026-09-30)", probe P1 (docs/crafting-wire.md "Probe P1").
#include <chrono>
#include <cstdint>

namespace aoc::world {

class GameClock {
public:
    /// Unix seconds subtracted from the system clock, so the value sits in retail's range (ClientSetTime captured
    /// at 13900654.506 and 14231723.571, crafting captures; P1.md "Retail clock") and stays exact in a float, which the
    /// client's processing entry casts StartTime + Duration to (P1.md, protocol-ref). Above the 9115200 the client
    /// starts its instance clock at (compiled in, protocol-ref), and above a day of client uptime on top of it,
    /// because the client keeps max(previous, current) and holds off a ClientSetTime below it -- for one send:
    /// the guard is one send deep, so every send must carry this clock as it is then, never a stored value
    /// (docs/cooldown-clock.md "Where the instance clock comes from"). Originally 1781000000 (2026-06-09), which
    /// crossed 2^24 = 16777216 on 2026-12-20; re-epoched by +7200000 s (exact multiple of 3600 s so kEpoch mod 3600
    /// stays 800) to 1788200000 (2026-08-31T15:33:20Z) alongside migration 232, reading ~9.59e6 on 2026-12-20.
    /// The sky's game clock is separate: world/world_time.h, docs/time-of-day.md.
    // ponytail: the value reaches 2^24 = 16777216 around 2027-03-14; from then a float consumer loses sub-2 s
    // precision. Upgrade: re-epoch (a larger kEpoch) plus a migration of every stored time by the difference,
    // the way migrations 19 and 232 moved stored values.
    static constexpr int64_t kEpoch = 1'788'200'000;

    /// A stored time above this is still a Unix value (1e9 is 2001; the clock's own range tops out near 1.7e7),
    /// so the storage migration and the format-1 job loader leave anything below it alone.
    static constexpr double kUnixFloor = 1'000'000'000.0;

    /// Seconds now on the synchronized clock.
    static double seconds() {
        return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count() -
               static_cast<double>(kEpoch);
    }

    /// A stored Unix-epoch time on the synchronized clock; a value that is not a Unix time (already converted, or 0) is returned as is.
    /// Migration 19's SQL does the same for columns (schema.h).
    static double from_unix(double stored) { return stored > kUnixFloor ? stored - static_cast<double>(kEpoch) : stored; }
};

}  // namespace aoc::world
