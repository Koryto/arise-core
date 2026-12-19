#pragma once

// A loop's fixed cadence: its passes are due at start + k * period, whatever a pass costs (#34).
//
// `sleep_for(period)` after the work makes the period the work plus the sleep, so the loop drifts by every
// pass's cost. Waiting for `next()` instead keeps the deadlines where they were: a pass that took 5 ms of a
// 16 ms period sleeps 11. A pass that runs past one or more whole deadlines does not run them back to back to
// catch up -- that only feeds an overloaded loop more work -- it skips them, starts the next pass on the next
// deadline still ahead, and counts the skipped ones, so the caller can say the loop fell behind.
//
// And a pass is never followed at once by the next one. `sleep_for` had one good side: whatever a pass cost, the
// loop slept after it, so a lock the pass holds was free for everyone else once a cycle. A loop that only waits
// for deadlines loses that as soon as a pass runs over one: the deadline is already behind it, it does not sleep
// at all, and takes the lock straight back. So the caller says when a pass ended (`end`), and the next one
// begins no sooner than `rest` later. A pass that ends inside the rest before its deadline, or after it, begins
// when the rest is over: late, and on its deadline's account. Waiting for the next deadline instead gave a whole
// period away for every pass a little over `period - rest` -- live ran 57 passes a second with the thread 70 %
// busy, one pass in twenty over 16 ms (2026-11-22). Only a pass late by a whole period skips one.
//
// No clock of its own: the caller hands in `now`, so a test drives it with time points it made itself.

#include <chrono>
#include <cstdint>
#include <functional>
#include <string_view>

namespace aoc::util {

class TickSchedule {
public:
    using Clock = std::chrono::steady_clock;

    // The first pass is due one period after `start`. `period` must be positive, `rest` not negative: the
    // least time between the end of a pass and the start of the next.
    TickSchedule(Clock::duration period, Clock::duration rest, Clock::time_point start);

    // When the next pass is due: what the loop sleeps until. The next deadline, or the end of the rest after
    // the last pass when that is later.
    Clock::time_point next() const;

    // A pass begins at `now` (the loop is awake, at or after `next()`). Moves `next()` to the first deadline
    // after `now` and says how many deadlines between the two were passed over.
    struct Pass {
        uint64_t skipped = 0;           // deadlines that got no pass of their own
        Clock::duration late{};          // how far after its deadline this pass began
    };
    Pass begin(Clock::time_point now);

    // The pass ended at `now`, with whatever it held released: `next()` is at least the rest after it.
    void end(Clock::time_point now);

    // Falling behind, totalled for a log line: a report once at least `every` has gone by since the last one,
    // and only when something was skipped in between. Each report starts the totals over.
    struct Overrun {
        uint64_t skipped = 0;           // deadlines skipped since the last report
        uint64_t passes = 0;            // passes that skipped at least one
        Clock::duration worst_late{};   // the latest of those passes began after its deadline
    };
    bool take_overrun(Clock::time_point now, Clock::duration every, Overrun& out);

private:
    Clock::duration period_;
    Clock::duration rest_;
    Clock::time_point next_;
    Clock::time_point rested_;       // no pass begins before this: the last one's end plus the rest
    Overrun pending_{};
    Clock::time_point last_report_;
};

// One key's turn at work every key gets once a `period`, spread over the passes rather than all in one: each key keeps
// its own phase of the period, taken from its hash at its first turn (`due` still at its default, which is a turn at
// once). A swarm's bot minds use it (net/bot_orders.cpp `think`): all of them in the same pass every 200 ms was a pass of
// up to 18 ms at 600 bots that no real player costs (docs/load-test.md). True when the key's turn has come; its next is
// then one period on, or one period after `now` when the loop fell more than a period behind.
inline bool phased_due(std::chrono::steady_clock::time_point& due, std::string_view key,
                       std::chrono::steady_clock::time_point now, std::chrono::steady_clock::duration period) {
    if (due == std::chrono::steady_clock::time_point{}) {
        due = now + period * static_cast<int64_t>(std::hash<std::string_view>{}(key) % 1024 + 1) / 1025;
        return true;
    }
    if (now < due) return false;
    due += period;
    if (due <= now) due = now + period;
    return true;
}

// The next turn of work that recurs every `period`, at `phase` (0 <= phase < 1) of it on a grid laid from the clock's
// epoch: the first such instant after `now`. `now + period` put every pass of the population period on one combat pass
// once a slow pass had lined them up, which nothing undid -- at 800 swarm bots that pass was most of the ones over 14 ms
// (docs/load-test.md). On a grid from the epoch a late pass moves nobody's next turn, and each keeps its own phase below.
inline std::chrono::steady_clock::time_point next_on_phase(std::chrono::steady_clock::time_point now,
                                                           std::chrono::steady_clock::duration period, double phase) {
    if (period <= std::chrono::steady_clock::duration::zero()) return now;
    const auto offset = std::chrono::duration_cast<std::chrono::steady_clock::duration>(period * phase);
    const auto since = now.time_since_epoch() - offset;
    auto q = since / period;
    if (since < std::chrono::steady_clock::duration::zero() && since % period != std::chrono::steady_clock::duration::zero()) --q;
    return std::chrono::steady_clock::time_point{} + offset + (q + 1) * period;
}
// The population period's heavy passes, each on a phase of its own (`next_on_phase`).
inline constexpr double kMonsterPopulationPhase = 0.0;
inline constexpr double kRemotePlayersPhase = 1.0 / 5;
inline constexpr double kWorldObjectsPhase = 2.0 / 5;
inline constexpr double kFoliagePhase = 3.0 / 5;
inline constexpr double kGatherablesPhase = 4.0 / 5;

}  // namespace aoc::util
