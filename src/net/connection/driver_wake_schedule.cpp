// ============================================================================
//  net/connection/driver_wake_schedule.cpp
//
//  See driver_wake_schedule.h.
// ============================================================================
#include "net/connection/driver_wake_schedule.h"

#include <algorithm>

namespace aoc { namespace net {

int64_t DriverWakeSchedule::to_ns(TimePoint tp) noexcept {
    if (tp == TimePoint::max()) return kNever;
    if (tp == TimePoint::min()) return kImmediate;
    return std::chrono::duration_cast<std::chrono::nanoseconds>(tp.time_since_epoch()).count();
}

bool DriverWakeSchedule::any_due(TimePoint now) const noexcept {
    const int64_t earliest = earliest_due_ns_.load(std::memory_order_relaxed);
    if (earliest == kNever) return false;
    return earliest <= to_ns(now);
}

void DriverWakeSchedule::schedule(const std::string& key, TimePoint due) {
    const int64_t ns = to_ns(due);
    const auto it = due_ns_.find(key);
    const bool had_old = it != due_ns_.end();
    const int64_t old_ns = had_old ? it->second : kNever;
    if (had_old) {
        it->second = ns;
    } else {
        due_ns_.emplace(key, ns);
    }

    const int64_t cur = earliest_due_ns_.load(std::memory_order_relaxed);
    if (ns < cur) {
        earliest_due_ns_.store(ns, std::memory_order_relaxed);
    } else if (had_old && old_ns == cur && ns > cur) {
        recompute_earliest();
    }
}

void DriverWakeSchedule::wake_now(const std::string& key) {
    const auto it = due_ns_.find(key);
    if (it == due_ns_.end()) return;
    it->second = kImmediate;
    earliest_due_ns_.store(kImmediate, std::memory_order_relaxed);
}

void DriverWakeSchedule::remove(const std::string& key) {
    const auto it = due_ns_.find(key);
    if (it == due_ns_.end()) return;
    const int64_t removed_ns = it->second;
    due_ns_.erase(it);
    if (due_ns_.empty()) {
        earliest_due_ns_.store(kNever, std::memory_order_relaxed);
    } else if (removed_ns <= earliest_due_ns_.load(std::memory_order_relaxed)) {
        recompute_earliest();
    }
}

void DriverWakeSchedule::clear() noexcept {
    due_ns_.clear();
    earliest_due_ns_.store(kNever, std::memory_order_relaxed);
}

void DriverWakeSchedule::collect_due(TimePoint now, std::vector<std::string>& out) const {
    const int64_t now_ns = to_ns(now);
    for (const auto& [key, due] : due_ns_) {
        if (due <= now_ns) {
            out.push_back(key);
        }
    }
}

void DriverWakeSchedule::recompute_earliest() noexcept {
    int64_t earliest = kNever;
    for (const auto& [key, due] : due_ns_) {
        (void)key;
        if (due < earliest) earliest = due;
    }
    earliest_due_ns_.store(earliest, std::memory_order_relaxed);
}

}}  // namespace aoc::net
