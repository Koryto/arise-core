#include "features/metrics/net/tick_stage_guard.h"

#include "features/metrics/data/server_metrics.h"

#include <spdlog/spdlog.h>

namespace aoc::metrics {

void TickStageGuard::failed(TickPart part, std::string_view what) { failed(part, what, Clock::now()); }

void TickStageGuard::failed(TickPart part, std::string_view what, Clock::time_point now) {
    const auto i = static_cast<size_t>(part);
    g_metrics.tick_stage_failures[i].fetch_add(1, std::memory_order_relaxed);
    if (logged_at_[i] != Clock::time_point{} && now - logged_at_[i] < kLogEvery) {
        ++unlogged_[i];
        return;
    }
    last_line_[i] = fmt::format("{} failed: {}{}", tick_part_name(part), what,
                                unlogged_[i] ? fmt::format(" ({} more failures of this part since the last line)",
                                                           unlogged_[i])
                                             : std::string());
    spdlog::error("[Combat] {}", last_line_[i]);
    logged_at_[i] = now;
    unlogged_[i] = 0;
}

void TickStageGuard::inject_fault(TickPart part, std::function<void()> fault) {
    faults_[static_cast<size_t>(part)] = std::move(fault);
}

}  // namespace aoc::metrics
