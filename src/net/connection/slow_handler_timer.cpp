#include "net/connection/slow_handler_timer.h"

#include <utility>

namespace aoc::net {

namespace {

std::string line(std::string_view who, std::string_view handler, std::chrono::milliseconds took, std::chrono::milliseconds threshold) {
    std::string out = "[Slow] 78 interact for ";
    out += who;
    out += " handler=";
    out += handler;
    out += " took_ms=" + std::to_string(took.count());
    out += " threshold_ms=" + std::to_string(threshold.count());
    return out;
}

}  // namespace

SlowHandlerTimer::SlowHandlerTimer(std::string_view who, std::string_view handler, std::chrono::milliseconds threshold, Say say, Now now)
    : who_(who), handler_(handler), threshold_(threshold), say_(std::move(say)), now_(std::move(now)), started_(read_clock()) {}

SlowHandlerTimer::~SlowHandlerTimer() {
    // A destructor runs while an exception may be unwinding the scope: whatever the clock or the log does, nothing leaves it.
    try {
        const auto took = read_clock() - started_;
        if (took < threshold_) return;
        say_(line(who_, handler_, std::chrono::duration_cast<std::chrono::milliseconds>(took), threshold_));
    } catch (...) {
    }
}

}  // namespace aoc::net
