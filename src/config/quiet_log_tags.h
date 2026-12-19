#pragma once
// The console's quiet tags (AOC_LOG_QUIET_TAGS, docs/dev-settings.md): info and debug lines whose message starts with one of
// these bracketed tags ("[Combat] ...") are not written to stdout or the log file. Live, stdout is the journal, and the
// per-hit and per-tick lines of a full server were ~66 000 a minute: the journal held 45 minutes, the log shipper lost its
// place, and every line cost the thread that logged it a format and a write. A warning or an error always passes, and the
// GM tool's log feed and the log counter (their own sinks) still see every line.
#include <spdlog/details/log_msg.h>
#include <spdlog/details/null_mutex.h>
#include <spdlog/formatter.h>
#include <spdlog/sinks/base_sink.h>

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::config {

/// "Combat, [Event],Timing" -> {"Combat", "Event", "Timing"}: comma-separated, spaces and brackets around a name ignored,
/// empty names dropped. An empty text is no quiet tag at all.
inline std::vector<std::string> parse_quiet_tags(std::string_view text) {
    std::vector<std::string> out;
    while (!text.empty()) {
        const auto comma = text.find(',');
        auto name = text.substr(0, comma);
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
        while (!name.empty() && (name.front() == ' ' || name.front() == '[')) name.remove_prefix(1);
        while (!name.empty() && (name.back() == ' ' || name.back() == ']')) name.remove_suffix(1);
        if (!name.empty()) out.emplace_back(name);
    }
    return out;
}

/// Whether a line at `level` saying `payload` stays off the console: below warning, and its first bracketed word is a quiet tag.
inline bool quiet_line(spdlog::level::level_enum level, std::string_view payload, const std::vector<std::string>& tags) {
    if (level >= spdlog::level::warn || payload.empty() || payload.front() != '[') return false;
    const auto close = payload.find(']');
    if (close == std::string_view::npos) return false;
    const auto tag = payload.substr(1, close - 1);
    return std::find(tags.begin(), tags.end(), tag) != tags.end();
}

/// Wraps the console (or file) sink: a quiet line never reaches it, so it is neither formatted nor written. The pattern and
/// formatter set on the logger are the inner sink's, so the line format is unchanged.
class QuietTagsSink final : public spdlog::sinks::base_sink<spdlog::details::null_mutex> {
public:
    QuietTagsSink(spdlog::sink_ptr inner, std::vector<std::string> tags) : inner_(std::move(inner)), tags_(std::move(tags)) {}

protected:
    void sink_it_(const spdlog::details::log_msg& msg) override {
        if (!quiet_line(msg.level, std::string_view(msg.payload.data(), msg.payload.size()), tags_)) inner_->log(msg);
    }
    void flush_() override { inner_->flush(); }
    void set_pattern_(const std::string& pattern) override { inner_->set_pattern(pattern); }
    void set_formatter_(std::unique_ptr<spdlog::formatter> formatter) override { inner_->set_formatter(std::move(formatter)); }

private:
    spdlog::sink_ptr inner_;
    const std::vector<std::string> tags_;
};

}  // namespace aoc::config
