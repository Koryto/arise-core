// Where the combat loop's time goes: each pass split into named parts (the creatures' attack pass, their movement
// pass, the population, gathering, ...), kept for the last `kWindow` passes, and read as p50 / p95 / max / mean per
// part. `ServerLoad` (features/metrics/net/server_load.h) holds one for the combat loop and writes it into the dev
// tools' status file (dev only: a profile nobody switched on records nothing and costs one branch per lap).
//
// The combat thread is the only writer and the only reader (the status file is written from that thread, under
// `client_mu_`), so nothing here is atomic. Pure: `test_tick_profile` drives it with a hand-made clock.
#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace aoc::metrics {

// The parts, in the order the combat loop runs them. `Lock` is the wait for `client_mu_`, `Network` the flush of every
// connection's batch at the end of the pass. The last two are the same thread's work between two passes
// (`GameServer::drain_inbound_until`): `Inbound` the clients' datagrams handled, `Upkeep` the keepalive sweep, the idle
// reaper and the connect sequencers' tick (each connection's 200 ms heartbeat, `connection_upkeep_locked`). They are
// counted (`ServerLoad::between`), never part of a pass's window.
enum class TickPart : uint8_t {
    Spawns, Lock, DevTools, Bots, Deaths, Population, Gathering, World, Abilities, Ai, Movement, Respawns, Players,
    Network, Inbound, Upkeep, Count
};
inline constexpr size_t kTickParts = static_cast<size_t>(TickPart::Count);
const char* tick_part_name(TickPart part);

class TickProfile {
public:
    using Clock = std::chrono::steady_clock;
    // About eight seconds at the 16 ms tick.
    static constexpr size_t kWindow = 512;

    struct Spread {
        double p50_ms = 0, p95_ms = 0, max_ms = 0, mean_ms = 0;
    };

    /// Switched on or off at any time: a pass already under way when it is switched on is not recorded (it was
    /// never begun), so the window holds only whole passes.
    void enable(bool on);
    bool enabled() const { return enabled_; }
    /// Whether the pass under way is being recorded: a lap of one that is not need not read the clock.
    bool begun() const { return begun_; }

    /// A pass starts at `now`.
    void begin(Clock::time_point now);
    /// The time since the last lap (or the pass's start) was spent in `part`.
    void lap(TickPart part, Clock::time_point now);
    /// The pass is over: kept in the window, the oldest dropped.
    void end(Clock::time_point now);

    /// Over the passes in the window. Nothing recorded: all zero.
    Spread total() const;
    Spread part(TickPart part) const;
    size_t passes() const { return filled_; }

private:
    static Spread spread(std::vector<uint64_t> ns);

    bool enabled_ = false;
    bool begun_ = false;   // this pass was begun while switched on
    Clock::time_point started_{}, last_{};
    std::array<uint64_t, kTickParts> current_{};
    // Ring of passes: the whole pass, and each part.
    std::array<uint64_t, kWindow> totals_{};
    std::array<std::array<uint64_t, kTickParts>, kWindow> parts_{};
    size_t next_ = 0, filled_ = 0;
};

}  // namespace aoc::metrics
