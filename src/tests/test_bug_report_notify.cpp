// The operator's notice of a bug report (features/bug_reports/net/bug_report_notify.h, docs/bug-reports.md "Discord
// notice"): the payload Discord reads, what a report's text cannot do to it (control characters, length, a UTF-8
// sequence at the cut), the screenshot's name by its bytes, the multipart POST against a listener on 127.0.0.1
// (test_signup_notify's pattern), and the second try without the picture when the endpoint refuses it with 413.
#include "features/bug_reports/net/bug_report_notify.h"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace aoc::bug_reports;

namespace {
void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}
BugReport basic() {
    BugReport r;
    r.description = "Door in Lionhold\ndoes not open";
    r.category = "World";
    r.sub_category = "Interaction";
    r.severity = "Medium";
    r.where = "Verra_ANV_KalTorhum\nX=1 Y=2 Z=3";
    r.screenshot = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 1, 2, 3};
    return r;
}
}  // namespace

int main() {
    try {
        const auto body = nlohmann::json::parse(bug_report_notice_json("Tarn", basic()));
        const auto& embed = body["embeds"][0];
        check(embed["title"].get<std::string>() == "Bug report from Tarn", "the title names the character");
        check(embed["description"].get<std::string>().find("Lionhold\ndoes") != std::string::npos, "line breaks stay");
        check(embed["fields"].size() == 3, "category, severity, where");
        check(embed["fields"][0]["value"] == "World / Interaction", "category and sub-category in one field");
        check(embed["fields"][2]["value"].get<std::string>().rfind("Verra_ANV", 0) == 0, "where the player stood");
        check(embed["image"]["url"] == "attachment://screenshot.png", "the PNG is the embed's image");
        check(body["allowed_mentions"]["parse"].empty(), "no mention can be triggered");

        auto hostile = basic();
        hostile.is_exploit = true;
        // 1999 bytes, then a two-byte character straddling the 2000-byte cut: the cut must step back, not split it.
        hostile.description = std::string("a\x01" "b\x7f" "c") + std::string(1994, 'x') + "\xc3\xbc" + std::string(100, 'y');
        hostile.screenshot = {1, 2, 3};
        hostile.sub_category.clear();
        const auto h = nlohmann::json::parse(bug_report_notice_json("Tarn", hostile))["embeds"][0];  // dump() throws on bad UTF-8
        check(h["title"].get<std::string>().rfind("Exploit report", 0) == 0, "an exploit says so");
        const auto description = h["description"].get<std::string>();
        check(description.rfind("a b c", 0) == 0, "control characters become spaces");
        check(description.size() < 2010 && description.find("\xe2\x80\xa6") != std::string::npos, "a long text is cut and marked");
        check(description.find("\xc3\xbc") == std::string::npos || description.find("\xc3\xbc") + 2 <= description.size(), "no half character");
        check(h["fields"][0]["value"] == "World", "no sub-category, no slash");
        check(!h.contains("image"), "unknown bytes are attached but not shown as the image");
        check(screenshot_filename(hostile) == "screenshot.bin" && screenshot_filename(BugReport{}).empty(), "names by magic");
        BugReport jpeg;
        jpeg.screenshot = {0xFF, 0xD8, 0xFF};
        check(screenshot_filename(jpeg) == "screenshot.jpg", "a JPEG by its magic");

        check(!webhook_notifier("")("Tarn", basic()), "an empty URL sends nothing");

        std::mutex mutex;
        std::vector<httplib::Request> seen;
        httplib::Server hook;
        hook.Post("/hook/1", [&](const httplib::Request& req, httplib::Response& res) {
            std::lock_guard<std::mutex> lock(mutex);
            seen.push_back(req);
            res.status = 204;
        });
        // Discord's answer to a file over its limit: the notice is sent again without it.
        hook.Post("/hook/small", [&](const httplib::Request& req, httplib::Response& res) {
            std::lock_guard<std::mutex> lock(mutex);
            seen.push_back(req);
            res.status = req.form.has_file("files[0]") ? 413 : 204;
        });
        const int port = hook.bind_to_any_port("127.0.0.1");
        check(port > 0, "the listener binds a port");
        std::thread server_thread([&hook] { hook.listen_after_bind(); });
        const auto url = "http://127.0.0.1:" + std::to_string(port);
        check(webhook_notifier(url + "/hook/1")("Tarn", basic()), "the notice is delivered");
        check(seen.size() == 1, "one request");
        check(seen[0].form.has_field("payload_json"), "payload_json arrived");
        check(nlohmann::json::parse(seen[0].form.get_field("payload_json"))["embeds"][0]["title"] == "Bug report from Tarn",
              "the embed survived the wire");
        const auto file = seen[0].form.get_file("files[0]");
        check(file.filename == "screenshot.png" && file.content_type == "image/png", "the screenshot is files[0]");
        check(file.content.size() == basic().screenshot.size() && static_cast<unsigned char>(file.content[0]) == 0x89,
              "the screenshot's bytes arrived whole");
        BugReport bare;
        bare.description = "no picture";
        check(webhook_notifier(url + "/hook/1")("Tarn", bare), "a report without a screenshot is delivered");
        check(seen.size() == 2 && !seen[1].form.has_file("files[0]"), "no file part without a screenshot");
        check(!webhook_notifier("http://127.0.0.1:1/hook/1")("Tarn", basic()), "an unreachable endpoint reports failure");
        check(webhook_notifier(url + "/hook/small")("Tarn", basic()), "a refused screenshot still delivers the notice");
        check(seen.size() == 4 && !seen[3].form.has_file("files[0]"), "the second try carries no file");
        check(nlohmann::json::parse(seen[3].form.get_field("payload_json"))["embeds"][0]["fields"][2]["value"].get<std::string>().find("too large") != std::string::npos,
              "and says why there is no picture");
        hook.stop();
        if (server_thread.joinable()) server_thread.join();
        std::cout << "test_bug_report_notify passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "test_bug_report_notify failed: " << e.what() << "\n";
        return 1;
    }
}
