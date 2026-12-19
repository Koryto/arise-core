// ============================================================================
//  net/connection/driver_wake_schedule.h
//
//  Next-due wakeup index for ticked `ConnectionDrivers`.
//
//  In ticked mode (`ConnectionDrivers::tick_all`), the combat thread calls
//  `tick_all(now)` on every inbound datagram drain pass (thousands of times
//  per second on a busy server), whereas each steady-state `Maintain`
//  connection only needs a heartbeat tick every 200 ms.
//
//  `DriverWakeSchedule` maintains each driver's next due timestamp and caches
//  the earliest due timestamp in a lock-free atomic (`earliest_due_ns_`).
//  `any_due(now)` resolves most calls with a single relaxed atomic load and
//  no mutex acquisition; when work is due, `collect_due(now, out)` yields
//  only the keys whose deadline has arrived.
//
//  LAYER: net / connect-orchestration
// ============================================================================
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace aoc { namespace net {

/// Tracks per-connection next wake times with a lock-free earliest-due guard.
class DriverWakeSchedule {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    /// Lock-free fast check: true if at least one scheduled driver is due at
    /// or before `now`. Safe to call without holding the owner's mutex.
    bool any_due(TimePoint now) const noexcept;

    /// Schedules or updates `key` to wake at `due`. Caller holds owner mutex.
    void schedule(const std::string& key, TimePoint due);

    /// Marks `key` immediately due (if currently tracked). Caller holds owner mutex.
    void wake_now(const std::string& key);

    /// Removes `key` from the schedule. Caller holds owner mutex.
    void remove(const std::string& key);

    /// Clears all entries and resets the earliest-due cache to never.
    void clear() noexcept;

    /// Appends every key whose scheduled due time is `<= now` into `out`.
    void collect_due(TimePoint now, std::vector<std::string>& out) const;

    /// Number of tracked drivers.
    size_t size() const noexcept { return due_ns_.size(); }

private:
    static constexpr int64_t kNever = std::numeric_limits<int64_t>::max();
    static constexpr int64_t kImmediate = std::numeric_limits<int64_t>::min();

    static int64_t to_ns(TimePoint tp) noexcept;
    void recompute_earliest() noexcept;

    std::unordered_map<std::string, int64_t> due_ns_;
    std::atomic<int64_t> earliest_due_ns_{kNever};
};

}}  // namespace aoc::net
