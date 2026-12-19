// Counts log messages at warning and at error for arise_log_messages_total. It only touches atomics, so the
// null mutex is safe: no formatting, no state to protect.
#pragma once

#include <spdlog/details/null_mutex.h>
#include <spdlog/sinks/base_sink.h>

#include "features/metrics/data/server_metrics.h"

namespace aoc::metrics {

class LogCountSink final : public spdlog::sinks::base_sink<spdlog::details::null_mutex> {
public:
    /// Counts into `metrics` (the process-wide g_metrics by default; a test passes its own).
    explicit LogCountSink(ServerMetrics& metrics = g_metrics) : metrics_(metrics) {}

protected:
    void sink_it_(const spdlog::details::log_msg& msg) override {
        if (msg.level == spdlog::level::warn) metrics_.log_warnings.fetch_add(1, std::memory_order_relaxed);
        else if (msg.level == spdlog::level::err || msg.level == spdlog::level::critical)
            metrics_.log_errors.fetch_add(1, std::memory_order_relaxed);
    }
    void flush_() override {}

private:
    ServerMetrics& metrics_;
};

}  // namespace aoc::metrics
