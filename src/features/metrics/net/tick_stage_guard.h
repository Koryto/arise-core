// One part of the combat loop's pass (`TickPart`, features/metrics/data/tick_profile.h) run on its own: a part that
// throws is caught, counted (`arise_tick_stage_failures_total{part}`, `ServerMetrics::tick_stage_failures`) and logged
// as "[Combat] <part> failed: <what>", at most once every `kLogEvery` per part, and the rest of the pass still runs
// (#1225). Before, one `try` held the whole pass: an early part that threw on every pass skipped every later one
// (the creatures' swings and walks, regeneration, the respawns, every connection's per-pass work) and wrote one
// unlimited error line per pass.
//
// `GameServer` keeps one and runs each of `combat_loop`'s parts through `run`. The combat thread is the only user, so
// nothing here is atomic except the counter it adds to. Tests: test_tick_stage_guard; the real loop:
// test_combat_delivery_combat_stage_guard (src/tests/combat_stage_guard_witness.inc).
#pragma once

#include "features/metrics/data/tick_profile.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <exception>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace aoc::metrics {

class TickStageGuard {
public:
    using Clock = std::chrono::steady_clock;
    /// How often one part's failure may be logged: the same five seconds the combat loop logs falling behind at
    /// (`kCombatOverrunLogEvery`, game_server.cpp), LiveWorld's heartbeat interval. The failures in between are counted
    /// into the next line.
    static constexpr std::chrono::seconds kLogEvery{5};
    /// What the log line says of an exception that is not a `std::exception`.
    static constexpr std::string_view kNotStdException = "an exception that is not a std::exception";

    /// Runs `part`, and says whether it ran through. A throw of any kind is caught and handed to `failed`.
    template <class Part>
    bool run(TickPart part, Part&& body) {
        try {
            if (const auto& fault = faults_[static_cast<size_t>(part)]) fault();
            std::forward<Part>(body)();
            return true;
        } catch (const std::exception& ex) {
            failed(part, ex.what());
        } catch (...) {
            failed(part, kNotStdException);
        }
        return false;
    }

    /// `part` failed with `what`: counted, and logged unless this part was logged less than `kLogEvery` ago.
    void failed(TickPart part, std::string_view what);
    /// The same at a given time, for a test that drives the clock.
    void failed(TickPart part, std::string_view what, Clock::time_point now);

    /// Tests only: `fault` runs at the start of every `run` of `part` from now on, ahead of the part's own work (an
    /// empty function takes it away). Nothing sets one in the server.
    void inject_fault(TickPart part, std::function<void()> fault);

    /// What the last line for `part` said ("" before any): for the tests.
    const std::string& last_line(TickPart part) const { return last_line_[static_cast<size_t>(part)]; }

private:
    std::array<std::function<void()>, kTickParts> faults_{};
    std::array<Clock::time_point, kTickParts> logged_at_{};   // the part's last line; the epoch before any
    std::array<uint64_t, kTickParts> unlogged_{};             // failures since that line, not logged
    std::array<std::string, kTickParts> last_line_{};
};

}  // namespace aoc::metrics
