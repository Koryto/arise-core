// WaitLedger: how long the game's own threads wait on Postgres (docs/net-lock-inventory.md "Stage 2: database I/O out of
// the lock"). A thread that must not wait on the database (the combat loop, the receive loop while it handles packets)
// names a ledger with watch_waits(); every round trip and every wait for a free pool connection on that thread is then
// timed by a WaitTimer and added to it. Other threads (the writers, the workers) name none and pay one thread-local
// load per statement.
//
// The ledger's two counters are relaxed atomics read by the /metrics scrape (arise_db_game_thread_*). Which statements
// the time went to is kept per thread, with no lock, and logged by that thread once a minute: the slowest few by total
// wait, so the next statement to move off the game thread is the one at the top of that line.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::storage::pg {

struct WaitLedger {
    std::atomic<uint64_t> ns{0};
    std::atomic<uint64_t> statements{0};
};

/// From now on the calling thread's database waits go to `ledger` and are logged as `thread_name`; nullptr stops it.
void watch_waits(WaitLedger* ledger, std::string thread_name = {});

/// One statement's share of a thread's waits over a log window.
struct WaitShare {
    std::string statement;  // the first line of its text, cut at kStatementShown characters
    uint64_t ns = 0;
    uint64_t count = 0;
    uint64_t worst_ns = 0;
};
inline constexpr size_t kStatementShown = 96;

/// The log line for one window's shares: the `top` largest by total wait, largest first. Pure.
std::string wait_summary(std::string_view thread_name, std::chrono::nanoseconds window, std::vector<WaitShare> shares,
                         size_t top = 5);

/// Times one wait on the calling thread from construction to destruction; does nothing on an unwatched thread.
/// `statement` must outlive the timer.
class WaitTimer {
public:
    explicit WaitTimer(std::string_view statement);
    ~WaitTimer();
    WaitTimer(const WaitTimer&) = delete;
    WaitTimer& operator=(const WaitTimer&) = delete;

private:
    std::string_view statement_;
    std::chrono::steady_clock::time_point started_{};
    bool watched_ = false;
};

}  // namespace aoc::storage::pg
