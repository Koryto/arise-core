#pragma once

// Sleeping until a deadline to within about a millisecond, for a loop on a short fixed cadence (combat_loop's
// 16 ms tick, util/tick_schedule.h).
//
// `std::this_thread::sleep_until` cannot do that on Windows: MSVC's sleeps end on the system timer's interrupt,
// 15.625 ms apart unless the process raised its resolution, so a wait of 10 ms takes 15.6 or 31.2. On a 16 ms
// cadence that turned about one deadline in three into a skipped tick on an empty server (2026-10-31: ~100 skips
// every 5 s while the passes themselves averaged 1.2 ms; a loop with no work skipped 97-115 of 312 deadlines).
// On Windows this waits on a high-resolution waitable timer instead (Windows 10 1803 and later),
// which ends the wait within a fraction of a millisecond without raising the timer resolution of the whole
// process. Where that timer cannot be made, and on every other platform, it is `std::this_thread::sleep_until`.
//
// Never returns before the deadline. One per thread: the timer is not shared.

#include <chrono>

namespace aoc::util {

class PreciseSleep {
public:
    using Clock = std::chrono::steady_clock;

    PreciseSleep();
    ~PreciseSleep();
    PreciseSleep(const PreciseSleep&) = delete;
    PreciseSleep& operator=(const PreciseSleep&) = delete;

    // Returns once `deadline` has passed; at once when it already has.
    void until(Clock::time_point deadline);

    // Whether `until` waits on the high-resolution timer, for a line in the log; false off Windows.
    bool high_resolution() const { return timer_ != nullptr; }

private:
    void* timer_ = nullptr;   // the waitable timer's HANDLE on Windows; null otherwise
};

}  // namespace aoc::util
