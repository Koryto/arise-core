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
    /// (docs/cooldown-clock.md "Where the instance clock comes from"). The sky's game clock is separate:
    /// world/world_time.h, docs/time-of-day.md.
    ///
    /// Between those two bounds -- kClientStart plus a day, and kFloatExact -- the clock has about 87 days of room,
    /// so the epoch moves forward when it runs out (kPreviousEpoch, migration 232). 1788500000 is 2026-09-04 05:33:20
    /// UTC: on 2026-12-20 the clock reads about 9.28e6, and it reaches kFloatExact on 2027-03-17 09:53:36 UTC.
    // ponytail: each re-epoch buys about 87 days and needs a migration of every stored time; storing Unix time and
    // converting only at send would end that.
    static constexpr int64_t kEpoch = 1'788'500'000;

    /// The epoch before this one (2026-06-09 to 2026-12-20, migrations 19 and 46). A stored time written under it is
    /// kEpoch - kPreviousEpoch seconds too large on this clock: migration 232 moves the columns by that, and the
    /// processing-job loader the start_time inside a format-2 state (from_previous_epoch).
    static constexpr int64_t kPreviousEpoch = 1'781'000'000;

    /// The instance clock a fresh client starts at (compiled into the client, protocol-ref): a ClientSetTime below
    /// it, or below it plus the client's uptime, is held off.
    static constexpr double kClientStart = 9'115'200.0;
    /// 2^24: the largest value at which every whole second is exact in a float. Above it a float steps by 2 s or more.
    static constexpr double kFloatExact = 16'777'216.0;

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

    /// A time stored on the clock of kPreviousEpoch, moved onto this one: migration 232's rule for every column. 0 and
    /// below are the stores' "never" and "not yet" (0, -1) and stay as they are; a time so old that the move would take it
    /// to 0 or below is held at 1, which still reads as long past and never as "never".
    static double from_previous_epoch(double stored) {
        if (stored <= 0) return stored;
        const double moved = stored - static_cast<double>(kEpoch - kPreviousEpoch);
        return moved > 1.0 ? moved : 1.0;
    }
};

}  // namespace aoc::world
