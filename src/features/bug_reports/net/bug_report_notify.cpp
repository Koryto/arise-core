#include "features/bug_reports/net/bug_report_notify.h"
#include "net/webhook/webhook.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <exception>
#include <string_view>
#include <utility>

namespace aoc::bug_reports {
namespace {

// Discord's bounds: a title 256, a description 4096, a field value 1024, and 6000 over the whole embed.
constexpr size_t kTitleChars = 200, kDescriptionChars = 2000, kFieldChars = 700;

// No control character and no DEL in what somebody's chat client renders; a line break stays, the texts are
// multi-line boxes. Cut at `max_bytes` on a UTF-8 character boundary (a cut inside a sequence is no longer valid
// UTF-8, and nlohmann's dump throws on that) and marked, so one report cannot fill the channel.
std::string clean(std::string_view text, size_t max_bytes) {
    std::string out;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (out.size() >= max_bytes && (byte & 0xC0) != 0x80) break;  // stop before the next character starts
        out.push_back(c == '\n' || !(byte < 0x20 || byte == 0x7F) ? c : ' ');
    }
    if (out.size() < text.size()) out += "\xe2\x80\xa6";
    return out;
}

}  // namespace

std::string screenshot_filename(const BugReport& report) {
    const auto& bytes = report.screenshot;
    if (bytes.empty()) return {};
    if (bytes.size() >= 4 && bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G') return "screenshot.png";
    if (bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xD8) return "screenshot.jpg";
    return "screenshot.bin";
}

std::string bug_report_notice_json(const std::string& who, const BugReport& report) {
    nlohmann::json embed;
    embed["title"] = clean((report.is_exploit ? "Exploit report from " : "Bug report from ") + who, kTitleChars);
    embed["description"] = clean(report.description, kDescriptionChars);
    embed["color"] = report.is_exploit ? 0xE74C3C : 0x3498DB;
    nlohmann::json fields = nlohmann::json::array();
    const auto field = [&](const char* name, const std::string& value) {
        if (value.empty()) return;
        fields.push_back({{"name", name}, {"value", clean(value, kFieldChars)}, {"inline", true}});
    };
    field("Category", report.sub_category.empty() ? report.category : report.category + " / " + report.sub_category);
    field("Severity", report.severity);
    field("Where", report.where);
    embed["fields"] = std::move(fields);
    const auto filename = screenshot_filename(report);
    if (filename != "" && filename != "screenshot.bin") embed["image"] = {{"url", "attachment://" + filename}};
    nlohmann::json body;
    body["embeds"] = nlohmann::json::array({std::move(embed)});
    body["allowed_mentions"] = {{"parse", nlohmann::json::array()}};  // a report cannot ping @everyone
    return body.dump();
}

BugReportNotifier webhook_notifier(std::string url) {
    return [url = std::move(url)](const std::string& who, const BugReport& report) {
        if (url.empty()) return false;
        try {
            const auto target = net::parse_webhook_url(url);
            if (!target) {
                spdlog::warn("[BugReport] the webhook URL names no host; no notice is sent");
                return false;
            }
            std::vector<net::WebhookPart> parts{{"payload_json", bug_report_notice_json(who, report), "", "application/json"}};
            if (const auto filename = screenshot_filename(report); !filename.empty())
                parts.push_back({"files[0]", std::string(report.screenshot.begin(), report.screenshot.end()), filename,
                                 filename == "screenshot.png" ? "image/png" : filename == "screenshot.jpg" ? "image/jpeg" : "application/octet-stream"});
            int status = net::post_webhook(*target, parts);
            // Discord takes 8 MB (10 on some servers) per file; a 4K screenshot can be more. The report is stored whole
            // either way, so the notice goes again without the picture rather than not at all.
            if (status == 413 && parts.size() > 1) {
                spdlog::warn("[BugReport] the webhook refused {}'s screenshot ({} bytes, 413); the notice goes without it",
                             who, report.screenshot.size());
                auto without = report;
                without.screenshot.clear();
                without.where += (without.where.empty() ? "" : "\n") +
                                 spdlog::fmt_lib::format("(screenshot of {} KB too large for Discord; it is in the database)",
                                                         report.screenshot.size() / 1024);
                parts = {{"payload_json", bug_report_notice_json(who, without), "", "application/json"}};
                status = net::post_webhook(*target, parts);
            }
            if (status == 0) return false;
            if (status < 200 || status >= 300) {
                spdlog::warn("[BugReport] the webhook answered {}", status);
                return false;
            }
            spdlog::info("[BugReport] notice of {}'s report delivered", who);
            return true;
        } catch (const std::exception& e) {
            spdlog::error("[BugReport] the notice of {}'s report failed: {}", who, e.what());
            return false;
        }
    };
}

}  // namespace aoc::bug_reports
