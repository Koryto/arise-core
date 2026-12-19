#include "features/bug_reports/net/sentry_envelope.h"

#include <nlohmann/json.hpp>

namespace aoc::bug_reports {
namespace {

std::string text(const nlohmann::json& j, const char* key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

// One item's payload: `length` bytes, or the rest of the line without one.
std::string_view take_item(std::string_view body, size_t& pos, const nlohmann::json& header) {
    size_t length;
    if (const auto it = header.find("length"); it != header.end() && it->is_number_unsigned()) {
        length = it->get<size_t>();
        if (length > body.size() - pos) length = body.size() - pos;
    } else {
        const auto nl = body.find('\n', pos);
        length = (nl == std::string_view::npos ? body.size() : nl) - pos;
    }
    const auto item = body.substr(pos, length);
    pos += length;
    if (pos < body.size() && body[pos] == '\n') ++pos;
    return item;
}

void read_event(const nlohmann::json& event, SentryBugReport& out) {
    const auto tags = event.find("tags");
    if (tags == event.end() || !tags->is_object() || !tags->contains("UserFeedbackType")) {
        out.other_event = true;  // a captured message or error, not the window's report
        return;
    }
    BugReport report;
    if (const auto m = event.find("message"); m != event.end()) {
        if (m->is_object()) report.description = text(*m, "formatted");
        else if (m->is_string()) report.description = m->get<std::string>();
    }
    report.category = text(*tags, "Category");
    report.sub_category = text(*tags, "SubCategory");
    report.severity = text(*tags, "Severity");
    report.is_exploit = text(*tags, "Exploit") == "true";
    const auto node = text(*tags, "NodeName"), where = text(*tags, "Location"), map = text(*tags, "MapName");
    if (!node.empty() || !where.empty()) report.where = node + (node.empty() || where.empty() ? "" : "\n") + where;
    else report.where = map;
    if (const auto user = event.find("user"); user != event.end() && user->is_object()) {
        out.who = text(*user, "username");
        out.account_id = text(*user, "id");
    }
    out.report = std::move(report);
}

}  // namespace

std::optional<SentryBugReport> parse_sentry_envelope(std::string_view body) {
    const auto header_end = body.find('\n');
    if (header_end == std::string_view::npos) return std::nullopt;
    nlohmann::json header = nlohmann::json::parse(body.substr(0, header_end), nullptr, false);
    if (!header.is_object()) return std::nullopt;
    SentryBugReport out;
    out.event_id = text(header, "event_id");
    size_t pos = header_end + 1;
    while (pos < body.size()) {
        const auto nl = body.find('\n', pos);
        if (nl == std::string_view::npos) break;
        nlohmann::json item_header = nlohmann::json::parse(body.substr(pos, nl - pos), nullptr, false);
        if (!item_header.is_object()) return std::nullopt;
        pos = nl + 1;
        const auto item = take_item(body, pos, item_header);
        const auto type = text(item_header, "type");
        if (type == "event") {
            const auto event = nlohmann::json::parse(item, nullptr, false);
            if (event.is_object()) read_event(event, out);
        } else if (type == "user_report") {
            const auto user_report = nlohmann::json::parse(item, nullptr, false);
            if (user_report.is_object()) {
                auto comments = text(user_report, "comments");
                // "MapName: ...\nLocation: ...\nReport:\n<the text>" -- the map and the position are the event's tags already.
                if (const auto at = comments.find("Report:\n"); at != std::string::npos) comments.erase(0, at + 8);
                out.comments = std::move(comments);
            }
        } else if (type == "attachment" && text(item_header, "filename") == "crash_screenshot.png") {
            if (out.report) out.report->screenshot.assign(item.begin(), item.end());
        }
    }
    return out;
}

}  // namespace aoc::bug_reports
