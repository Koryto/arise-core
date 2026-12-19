// The header's own file comment explains the thing.
#include "storage/postgres/wait_ledger.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <unordered_map>
#include <utility>

namespace aoc::storage::pg {

namespace {

// How often a watched thread logs where its waits went. A minute lines up with a Grafana panel's step and keeps the
// line rare on a server that waits often.
constexpr auto kLogEvery = std::chrono::minutes(1);

struct ThreadWaits {
    WaitLedger* ledger = nullptr;
    std::string name;
    std::chrono::steady_clock::time_point window_started{};
    std::unordered_map<std::string, WaitShare> shares;  // by the shown statement text
};

thread_local ThreadWaits t_waits;

std::string shown(std::string_view statement) {
    const auto end = std::min({statement.find('\n'), statement.size(), kStatementShown});
    return std::string(statement.substr(0, end));
}

double ms(uint64_t ns) { return static_cast<double>(ns) / 1e6; }

}  // namespace

void watch_waits(WaitLedger* ledger, std::string thread_name) {
    t_waits.ledger = ledger;
    t_waits.name = std::move(thread_name);
    t_waits.window_started = std::chrono::steady_clock::now();
    t_waits.shares.clear();
}

std::string wait_summary(std::string_view thread_name, std::chrono::nanoseconds window, std::vector<WaitShare> shares,
                         size_t top) {
    uint64_t total = 0, count = 0;
    for (const auto& s : shares) {
        total += s.ns;
        count += s.count;
    }
    std::sort(shares.begin(), shares.end(), [](const WaitShare& a, const WaitShare& b) { return a.ns > b.ns; });
    std::string out = fmt::format("[DbWait] the {} thread waited {:.1f} ms on the database in {} s ({} round trips)",
                                  thread_name, ms(total),
                                  std::chrono::duration_cast<std::chrono::seconds>(window).count(), count);
    for (size_t i = 0; i < shares.size() && i < top; ++i)
        out += fmt::format("; {:.1f} ms x{} (worst {:.1f}) {}", ms(shares[i].ns), shares[i].count,
                           ms(shares[i].worst_ns), shares[i].statement);
    return out;
}

WaitTimer::WaitTimer(std::string_view statement) : statement_(statement), watched_(t_waits.ledger != nullptr) {
    if (watched_) started_ = std::chrono::steady_clock::now();
}

WaitTimer::~WaitTimer() {
    if (!watched_ || !t_waits.ledger) return;
    const auto now = std::chrono::steady_clock::now();
    const auto ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now - started_).count());
    t_waits.ledger->ns.fetch_add(ns, std::memory_order_relaxed);
    t_waits.ledger->statements.fetch_add(1, std::memory_order_relaxed);
    // Never throws out of a destructor: a failed allocation here only costs the log line.
    try {
        auto key = shown(statement_);
        auto& share = t_waits.shares[key];
        if (share.statement.empty()) share.statement = std::move(key);
        share.ns += ns;
        ++share.count;
        share.worst_ns = std::max(share.worst_ns, ns);
        if (now - t_waits.window_started < kLogEvery) return;
        std::vector<WaitShare> shares;
        shares.reserve(t_waits.shares.size());
        for (auto& [_, s] : t_waits.shares) shares.push_back(std::move(s));
        spdlog::info("{}", wait_summary(t_waits.name, now - t_waits.window_started, std::move(shares)));
        t_waits.shares.clear();
        t_waits.window_started = now;
    } catch (...) {
    }
}

}  // namespace aoc::storage::pg
