// util::PreciseSleep: never wakes before its deadline, returns at once for one already gone, and on a 16 ms
// cadence its high-resolution timer wakes close to the deadlines -- `sleep_until` on Windows woke on the 15.6 ms
// timer interrupt and skipped one deadline in three (combat_loop).
//
// The last check measures the machine's real clock, so its bound is loose and the test runs alone (RUN_SERIAL):
// the median wake within 3 ms of the deadline, where the timer exists; the fallback has nothing to prove. Measured
// on one Windows PC (2026-10-31, 5 s of passes of nothing, three runs): the standard sleep's median was 7 ms with
// 97-115 of 312 deadlines skipped; the high-resolution timer's 0.4 ms with none.
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <vector>

#include "util/precise_sleep.h"
#include "util/tick_schedule.h"

namespace {

using aoc::util::PreciseSleep;
using Clock = PreciseSleep::Clock;
using std::chrono::milliseconds;

// A deadline already behind it costs no wait.
void a_past_deadline_returns_at_once() {
    PreciseSleep sleep;
    const auto started = Clock::now();
    sleep.until(started - milliseconds(50));
    sleep.until(started);
    assert(Clock::now() - started < milliseconds(5));
}

// Every wake is at or after its deadline, short waits and long.
void it_never_wakes_early() {
    PreciseSleep sleep;
    for (const auto wait : {milliseconds(1), milliseconds(3), milliseconds(7), milliseconds(16), milliseconds(25)}) {
        const auto deadline = Clock::now() + wait;
        sleep.until(deadline);
        assert(Clock::now() >= deadline);
    }
}

// combat_loop's shape: sleep until the schedule's next deadline, a pass that costs nothing, its end. Most wakes
// land within a few milliseconds of their deadlines.
void a_16ms_cadence_wakes_on_its_deadlines() {
    constexpr auto kPeriod = milliseconds(16);
    PreciseSleep sleep;
    aoc::util::TickSchedule schedule(kPeriod, kPeriod / 2, Clock::now());
    std::vector<Clock::duration> late;
    uint64_t skipped = 0;
    for (int i = 0; i < 40; ++i) {
        const auto deadline = schedule.next();
        sleep.until(deadline);
        const auto woke = Clock::now();
        assert(woke >= deadline);
        late.push_back(woke - deadline);
        skipped += schedule.begin(woke).skipped;
        schedule.end(Clock::now());
    }
    std::nth_element(late.begin(), late.begin() + late.size() / 2, late.end());
    const auto median = late[late.size() / 2];
    std::cout << "  median wake "
              << std::chrono::duration_cast<std::chrono::microseconds>(median).count() << " us after the deadline, "
              << skipped << " of 40 deadlines skipped, high-resolution timer: "
              << (sleep.high_resolution() ? "yes" : "no") << "\n";
    if (sleep.high_resolution()) assert(median < milliseconds(3));
}

}  // namespace

int main() {
    a_past_deadline_returns_at_once();
    it_never_wakes_early();
    a_16ms_cadence_wakes_on_its_deadlines();
    std::cout << "test_precise_sleep: all checks passed\n";
    return 0;
}
