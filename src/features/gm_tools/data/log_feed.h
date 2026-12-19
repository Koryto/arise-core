#pragma once
// The GM tool's recent server output, held in memory rather than read from a
// caller-supplied file. One spdlog sink owns its bounded ring and cursor.
#include <spdlog/sinks/base_sink.h>

#include <cstdint>
#include <cstddef>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace aoc::gm_tools {

inline constexpr size_t kLogFeedLines = 1000;
inline constexpr size_t kLogFeedLineBytes = 2048;
inline constexpr size_t kLogFeedPageLines = 100;

struct LogLine {
    uint64_t id = 0;
    std::string time, level, text;
};

struct LogQuery {
    uint64_t after = 0;
    size_t limit = kLogFeedPageLines;
    std::string level;  // minimum severity: trace, debug, info, warn, error, critical; empty means all
    std::string tag;    // exact bracketed tag, ignoring ASCII case; give Combat or [Combat]
    std::string text;   // substring, ignoring ASCII case
};

struct LogPage {
    std::vector<LogLine> lines;
    uint64_t next = 0, oldest = 0;
    bool lost = false;
};

class LogFeed final : public spdlog::sinks::base_sink<std::mutex> {
public:
    explicit LogFeed(size_t capacity = kLogFeedLines, size_t line_bytes = kLogFeedLineBytes);
    // Thread-safe, oldest first. `next` advances across filtered-out rows too;
    // `lost` reports eviction after a nonzero cursor. Invalid filters throw.
    LogPage read(const LogQuery& query);

private:
    void sink_it_(const spdlog::details::log_msg& message) override;
    void flush_() override;

    size_t capacity_, line_bytes_;
    uint64_t next_id_ = 1;
    std::deque<LogLine> lines_;
};

}  // namespace aoc::gm_tools
