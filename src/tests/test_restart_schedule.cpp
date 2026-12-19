// RestartSchedule (features/operations/net/restart_schedule.h): which warning is due when, cancel, the shutdown at zero,
// and the warning text. Pure: the clock is a time_point the test moves.
#include "features/operations/net/restart_schedule.h"
#undef NDEBUG
#include <cassert>
#include <chrono>
#include <iostream>
#include <string>
#include <vector>

using aoc::operations::RestartSchedule;
using Clock = RestartSchedule::Clock;
using namespace std::chrono_literals;

namespace {

// Polls every second from the scheduling to one second past the restart and returns what was due, as "<seconds left>"
// for a warning and "stop" for the shutdown.
std::vector<std::string> run(int minutes) {
    RestartSchedule schedule;
    const Clock::time_point start{};
    assert(schedule.schedule(start, minutes));
    std::vector<std::string> due;
    for (int second = 0; second <= minutes * 60 + 1; ++second) {
        const auto event = schedule.poll(start + std::chrono::seconds(second));
        if (!event) continue;
        due.push_back(event->kind == RestartSchedule::Due::Kind::Shutdown ? "stop" : std::to_string(event->remaining.count()));
    }
    assert(!schedule.scheduled());   // the shutdown leaves the schedule empty
    return due;
}

}  // namespace

int main() {
    using V = std::vector<std::string>;
    // The marks below the requested time, then the shutdown at zero -- the scheduling message itself is the caller's.
    assert(run(60) == (V{"600", "300", "120", "60", "30", "10", "stop"}));
    assert(run(10) == (V{"300", "120", "60", "30", "10", "stop"}));
    assert(run(5) == (V{"120", "60", "30", "10", "stop"}));
    assert(run(3) == (V{"120", "60", "30", "10", "stop"}));   // odd minutes: 3m (at scheduling), 2m, 1m, 30s, 10s
    assert(run(2) == (V{"60", "30", "10", "stop"}));
    assert(run(1) == (V{"30", "10", "stop"}));

    // Range: 1..60 only; a refused schedule leaves nothing scheduled.
    RestartSchedule schedule;
    const Clock::time_point t0{};
    assert(!schedule.schedule(t0, 0));
    assert(!schedule.schedule(t0, 61));
    assert(!schedule.scheduled());
    assert(!schedule.poll(t0 + 1h));
    assert(!schedule.remaining(t0));

    // remaining() rounds up and bottoms at 0.
    assert(schedule.schedule(t0, 3));
    assert(*schedule.remaining(t0) == 180s);
    assert(*schedule.remaining(t0 + 500ms) == 180s);
    assert(*schedule.remaining(t0 + 1500ms) == 179s);
    assert(*schedule.remaining(t0 + 1h) == 0s);

    // A stalled tick that crossed several marks yields the latest once, and the earlier ones are not announced late.
    assert(schedule.schedule(t0, 10));
    auto stalled = schedule.poll(t0 + 9min + 55s);   // 5 s left: 300, 120, 60, 30 and 10 were all crossed
    assert(stalled && stalled->kind == RestartSchedule::Due::Kind::Warn && stalled->remaining == 10s);
    assert(!schedule.poll(t0 + 9min + 56s));
    auto stop = schedule.poll(t0 + 10min);
    assert(stop && stop->kind == RestartSchedule::Due::Kind::Shutdown);
    assert(!schedule.poll(t0 + 10min + 1s));   // once

    // Cancel: nothing is due afterwards, and cancelling twice says so.
    assert(schedule.schedule(t0, 5));
    assert(schedule.cancel());
    assert(!schedule.scheduled());
    assert(!schedule.poll(t0 + 5min));
    assert(!schedule.cancel());

    // Rescheduling starts over: the marks of the new time, not the old one's.
    assert(schedule.schedule(t0, 60));
    assert(schedule.poll(t0 + 55min)->remaining == 300s);
    assert(schedule.schedule(t0 + 55min, 2));
    assert(schedule.poll(t0 + 56min)->remaining == 60s);

    // The text.
    assert(RestartSchedule::warning_text(600s) == "Server restart in 10 minutes");
    assert(RestartSchedule::warning_text(60s) == "Server restart in 1 minute");
    assert(RestartSchedule::warning_text(180s) == "Server restart in 3 minutes");
    assert(RestartSchedule::warning_text(30s) == "Server restart in 30 seconds");
    assert(RestartSchedule::warning_text(10s) == "Server restart in 10 seconds");
    assert(RestartSchedule::warning_text(1s) == "Server restart in 1 second");
    assert(aoc::operations::kRestartExitCode == 75);

    std::cout << "test_restart_schedule: ok\n";
    return 0;
}
