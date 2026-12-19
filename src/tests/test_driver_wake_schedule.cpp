// ============================================================================
//  tests/test_driver_wake_schedule.cpp
//
//  Unit tests for aoc::net::DriverWakeSchedule (Perf/OOP Wave 8).
// ============================================================================
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "net/connection/driver_wake_schedule.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <iostream>
#include <vector>

using aoc::net::DriverWakeSchedule;
using Clock = DriverWakeSchedule::Clock;
using TimePoint = DriverWakeSchedule::TimePoint;
using namespace std::chrono_literals;

int main() {
    DriverWakeSchedule sched;
    const TimePoint t0 = Clock::now();

    // Empty schedule is never due.
    assert(!sched.any_due(t0));
    assert(sched.size() == 0);

    // Scheduling future deadlines keeps any_due false until earliest arrives.
    sched.schedule("a", t0 + 200ms);
    sched.schedule("b", t0 + 500ms);
    sched.schedule("c", t0 + 100ms);
    assert(sched.size() == 3);
    assert(!sched.any_due(t0 + 99ms));
    assert(sched.any_due(t0 + 100ms));

    // collect_due returns only the due keys.
    std::vector<std::string> due;
    sched.collect_due(t0 + 150ms, due);
    assert(due.size() == 1 && due[0] == "c");

    // Rescheduling the earliest driver forward recomputes earliest_due_ns_.
    sched.schedule("c", t0 + 600ms);
    assert(!sched.any_due(t0 + 199ms));
    assert(sched.any_due(t0 + 200ms));

    due.clear();
    sched.collect_due(t0 + 500ms, due);
    std::sort(due.begin(), due.end());
    assert(due.size() == 2 && due[0] == "a" && due[1] == "b");

    // wake_now makes a tracked key immediately due regardless of clock.
    sched.wake_now("c");
    assert(sched.any_due(t0));
    due.clear();
    sched.collect_due(t0, due);
    assert(due.size() == 1 && due[0] == "c");

    // wake_now on an unknown key is a safe no-op.
    sched.schedule("c", t0 + 600ms);
    sched.wake_now("unknown");
    assert(!sched.any_due(t0 + 100ms));

    // Removing the earliest driver recomputes earliest_due_ns_ to next earliest.
    sched.remove("a");
    assert(sched.size() == 2);
    assert(!sched.any_due(t0 + 499ms));
    assert(sched.any_due(t0 + 500ms));

    // TimePoint::max() means never due; TimePoint::min() means immediately due.
    sched.schedule("b", TimePoint::max());
    sched.schedule("c", TimePoint::max());
    assert(!sched.any_due(t0 + 24h));

    sched.schedule("d", TimePoint::min());
    assert(sched.any_due(t0 - 1h));

    // Clear resets everything.
    sched.clear();
    assert(sched.size() == 0);
    assert(!sched.any_due(t0 + 24h));

    std::cout << "driver wake schedule: all checks passed\n";
    return 0;
}
