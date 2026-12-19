#include "features/gm_tools/data/log_feed.h"

#include <spdlog/fmt/chrono.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace aoc::gm_tools {
namespace {

std::string lower(std::string_view value) {
    std::string out(value);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

int severity(std::string_view value) {
    if (value.empty()) return spdlog::level::trace;
    if (value == "warn") return spdlog::level::warn;  // spdlog calls the same level "warning"
    for (const auto level : {spdlog::level::trace, spdlog::level::debug, spdlog::level::info, spdlog::level::warn,
                             spdlog::level::err, spdlog::level::critical}) {
        const auto name = spdlog::level::to_string_view(level);
        if (value == std::string_view(name.data(), name.size())) return level;
    }
    throw std::invalid_argument("level is trace, debug, info, warn, error or critical");
}

std::string utf8_line(std::string_view text, size_t limit) {
    std::string out;
    for (size_t at = 0; at < text.size();) {
        const auto lead = static_cast<unsigned char>(text[at]);
        if (lead < 0x80) {
            if (out.size() == limit) break;
            out += lead < 0x20 || lead == 0x7f ? ' ' : static_cast<char>(lead);
            ++at;
            continue;
        }
        const size_t width = lead >= 0xc2 && lead <= 0xdf ? 2 : lead >= 0xe0 && lead <= 0xef ? 3 : lead >= 0xf0 && lead <= 0xf4 ? 4 : 0;
        bool valid = width && at + width <= text.size();
        for (size_t part = 1; valid && part < width; ++part)
            valid = (static_cast<unsigned char>(text[at + part]) & 0xc0) == 0x80;
        if (valid) {
            const auto second = static_cast<unsigned char>(text[at + 1]);
            valid = !(lead == 0xe0 && second < 0xa0) && !(lead == 0xed && second >= 0xa0) &&
                    !(lead == 0xf0 && second < 0x90) && !(lead == 0xf4 && second >= 0x90);
        }
        const size_t take = valid ? width : 3;
        if (out.size() + take > limit) break;
        if (valid) out.append(text.substr(at, width));
        else out += "\xef\xbf\xbd";
        at += valid ? width : 1;
    }
    return out;
}

bool operator_account_field(std::string_view text, size_t at) {
    // Operator::describe emits exactly this label after validating the role and account id. Other account text
    // stays private, even on a line that also contains a valid operator label.
    if (text.substr(at, 8) != "account ") return false;
    bool role = false;
    for (const std::string_view prefix : {"(viewer, ", "(gm, ", "(admin, "})
        if (at >= prefix.size() && text.substr(at - prefix.size(), prefix.size()) == prefix) role = true;
    if (!role) return false;
    const auto begin = at + 8;
    for (const size_t width : {size_t{32}, size_t{36}}) {
        if (begin + width >= text.size() || text[begin + width] != ')') continue;
        bool valid = true;
        for (size_t part = 0; part < width; ++part) {
            const char c = text[begin + part];
            if (width == 36 && (part == 8 || part == 13 || part == 18 || part == 23)) valid = valid && c == '-';
            else valid = valid && ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'));
        }
        if (valid) return true;
    }
    return false;
}

bool sensitive(std::string_view text) {
    const auto folded = lower(text);
    // Chat has its own account-scoped read permissions. Raw chat and typed request/search bodies must not
    // bypass those through investigate.logs, while the original process log still retains its normal audit.
    if (folded.find("[chat]") != std::string::npos || folded.find("chat.") != std::string::npos) return true;
    // These messages belong in the operator's original log, not in a game tool. The ring never retains them.
    for (const char* word : {"session", "token", "password", "secret", "authorization", "bearer", "cookie",
                            "postgres://", "postgresql://", "database_url", "server.logs"})
        if (folded.find(word) != std::string::npos) return true;
    // Scan each occurrence once without editing the message: a valid label cannot hide a later private field.
    for (size_t at = folded.find("account"); at != std::string::npos; at = folded.find("account", at + 7))
        if (!operator_account_field(text, at)) return true;
    return false;
}

size_t ipv4_at(std::string_view text, size_t at) {
    if (at && (std::isalnum(static_cast<unsigned char>(text[at - 1])) || text[at - 1] == '.')) return 0;
    const auto start = at;
    for (size_t part = 0; part < 4; ++part) {
        unsigned value = 0, digits = 0;
        while (at < text.size() && std::isdigit(static_cast<unsigned char>(text[at]))) {
            value = value * 10 + static_cast<unsigned>(text[at++] - '0');
            if (++digits > 3 || value > 255) return 0;
        }
        if (!digits) return 0;
        if (part < 3 && (at == text.size() || text[at++] != '.')) return 0;
    }
    if (at < text.size() && (std::isalnum(static_cast<unsigned char>(text[at])) || text[at] == '.')) return 0;
    // The port is part of an endpoint too.
    if (at < text.size() && text[at] == ':' && at + 1 < text.size() && std::isdigit(static_cast<unsigned char>(text[at + 1]))) {
        ++at;
        while (at < text.size() && std::isdigit(static_cast<unsigned char>(text[at]))) ++at;
    }
    return at - start;
}

bool token_char(unsigned char c) { return std::isalnum(c) || c == ':' || c == '.' || c == '%' || c == '_' || c == '-' || c == '@' || c == '+'; }

bool ipv6(std::string_view token) {
    size_t colons = 0;
    bool zone = false;
    for (const auto raw : token) {
        const auto c = static_cast<unsigned char>(raw);
        if (c == '%') { zone = true; continue; }
        if (zone) continue;
        if (c == ':') ++colons;
        else if (!std::isxdigit(c) && c != '.') return false;
    }
    return colons >= 2;
}

std::string private_text(std::string_view text) {
    std::string out;
    for (size_t at = 0; at < text.size();) {
        if (const auto length = ipv4_at(text, at)) { out += "[ip]"; at += length; continue; }
        if (!token_char(static_cast<unsigned char>(text[at]))) { out += text[at++]; continue; }
        auto end = at + 1;
        while (end < text.size() && token_char(static_cast<unsigned char>(text[end]))) ++end;
        const auto token = text.substr(at, end - at);
        if (token.find('@') != std::string_view::npos) out += "[email]";
        else if (ipv6(token)) out += "[ip]";
        else out.append(token);
        at = end;
    }
    return out;
}

std::string utc_time(spdlog::log_clock::time_point when) {
    const auto seconds = std::chrono::time_point_cast<std::chrono::seconds>(when);
    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(when - seconds).count();
    return fmt::format("{:%Y-%m-%dT%H:%M:%S}.{:03}Z", fmt::gmtime(spdlog::log_clock::to_time_t(when)), millis);
}

}  // namespace

LogFeed::LogFeed(size_t capacity, size_t line_bytes) : capacity_(capacity), line_bytes_(line_bytes) {
    if (!capacity || capacity > kLogFeedLines || line_bytes < 4 || line_bytes > kLogFeedLineBytes)
        throw std::invalid_argument("log feed bounds must fit its fixed memory limit");
}

void LogFeed::sink_it_(const spdlog::details::log_msg& message) {
    if (message.level >= spdlog::level::off) return;
    const std::string_view raw(message.payload.data(), message.payload.size());
    if (raw.empty() || sensitive(raw)) return;
    auto text = utf8_line(private_text(raw), line_bytes_);
    if (text.empty()) return;
    const auto name = spdlog::level::to_string_view(message.level);
    lines_.push_back({next_id_++, utc_time(message.time), message.level == spdlog::level::warn ? "warn" : std::string(name.data(), name.size()), std::move(text)});
    if (lines_.size() > capacity_) lines_.pop_front();
}

void LogFeed::flush_() {}

LogPage LogFeed::read(const LogQuery& query) {
    if (!query.limit || query.limit > kLogFeedPageLines || query.tag.size() > 64 || query.text.size() > 128)
        throw std::invalid_argument("limit is 1-100, tag at most 64 bytes, text at most 128 bytes");
    const auto minimum = severity(query.level);
    auto tag = lower(query.tag);
    if (!tag.empty() && tag.front() != '[') tag = '[' + tag + ']';
    const auto text = lower(query.text);
    std::lock_guard lock(mutex_);
    LogPage out;
    out.oldest = lines_.empty() ? next_id_ : lines_.front().id;
    out.lost = query.after != 0 && query.after < out.oldest - 1;
    out.next = std::min(std::max(query.after, out.oldest - 1), next_id_ - 1);
    for (const auto& line : lines_) {
        if (line.id <= out.next) continue;
        out.next = line.id;
        if (severity(line.level) < minimum) continue;
        const auto folded = lower(line.text);
        if ((!tag.empty() && folded.find(tag) == std::string::npos) || (!text.empty() && folded.find(text) == std::string::npos)) continue;
        out.lines.push_back(line);
        if (out.lines.size() == query.limit) break;
    }
    return out;
}

}  // namespace aoc::gm_tools
