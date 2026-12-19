#include "util/tick_schedule.h"

#include <algorithm>

namespace aoc::util {

TickSchedule::TickSchedule(Clock::duration period, Clock::duration rest, Clock::time_point start)
    : period_(period), rest_(rest), next_(start + period), rested_(start), last_report_(start) {}

TickSchedule::Clock::time_point TickSchedule::next() const {
    // The deadline, or the end of the rest when the last pass ran into it: that pass begins late, not a period later.
    return std::max(next_, rested_);
}

TickSchedule::Pass TickSchedule::begin(Clock::time_point now) {
    Pass pass;
    if (now > next_) {
        pass.late = now - next_;
        // Every deadline from next_ up to now is due; this pass is the last of them, the rest are skipped.
        pass.skipped = static_cast<uint64_t>(pass.late / period_);
    }
    next_ += period_ * static_cast<Clock::rep>(pass.skipped + 1);
    if (pass.skipped > 0) {
        pending_.skipped += pass.skipped;
        ++pending_.passes;
        if (pass.late > pending_.worst_late) pending_.worst_late = pass.late;
    }
    return pass;
}

void TickSchedule::end(Clock::time_point now) {
    rested_ = now + rest_;
}

bool TickSchedule::take_overrun(Clock::time_point now, Clock::duration every, Overrun& out) {
    if (pending_.skipped == 0 || now - last_report_ < every) return false;
    out = pending_;
    pending_ = Overrun{};
    last_report_ = now;
    return true;
}

}  // namespace aoc::util
