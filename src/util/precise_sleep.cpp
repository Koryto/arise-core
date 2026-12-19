#include "util/precise_sleep.h"

#include <thread>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

namespace aoc::util {

PreciseSleep::PreciseSleep() {
#ifdef _WIN32
    // Null before Windows 10 1803, which refuses the flag: `until` then falls back to the standard sleep.
    timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
#endif
}

PreciseSleep::~PreciseSleep() {
#ifdef _WIN32
    if (timer_) CloseHandle(static_cast<HANDLE>(timer_));
#endif
}

void PreciseSleep::until(Clock::time_point deadline) {
#ifdef _WIN32
    if (timer_) {
        // A loop, because the wait is measured on another clock than steady_clock: a wake a hair early waits
        // again for what is left, so the deadline is never returned before.
        for (auto now = Clock::now(); now < deadline; now = Clock::now()) {
            // Relative due time, in 100 ns units, negative; rounded up so it is never short.
            const auto left = std::chrono::ceil<std::chrono::duration<long long, std::ratio<1, 10'000'000>>>(deadline - now);
            LARGE_INTEGER due;
            due.QuadPart = -left.count();
            if (!SetWaitableTimerEx(static_cast<HANDLE>(timer_), &due, 0, nullptr, nullptr, nullptr, 0) ||
                WaitForSingleObject(static_cast<HANDLE>(timer_), INFINITE) != WAIT_OBJECT_0) {
                break;   // the standard sleep below finishes the wait
            }
        }
    }
#endif
    std::this_thread::sleep_until(deadline);
}

}  // namespace aoc::util
