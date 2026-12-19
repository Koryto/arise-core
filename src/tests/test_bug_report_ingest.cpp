// The client's real bug report path (features/bug_reports/net/sentry_envelope.h, bug_report_ingest.h; docs/bug-reports.md
// "Where the client sends it"): an envelope shaped like the one captured live on 2026-10-07 -- the event with its message,
// tags and user, the PNG attachment with a length, the session -- parsed; the user_report that follows it; an event that is
// not a report; the ingest filing one report out of the two POSTs in either order, or the event alone once the hold is
// over; the budget per source; and the real POST against the listener, with and without a path prefix.
#include "features/bug_reports/net/bug_report_ingest.h"
#include "features/bug_reports/net/sentry_envelope.h"

#include <httplib.h>

#include <chrono>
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
const std::string kPng = std::string("\x89PNG\r\n\x1a\n", 8) + std::string("\x00\x00\x00\rIHDR\nraw\n", 14);
std::string event_envelope(const std::string& id = "8dc5608ef88146d2197217900b9cb0c9", bool feedback = true) {
    const std::string event =
        R"({"event_id":")" + id + R"(","platform":"native","level":"info",)"
        R"("message":{"formatted":"Door does not open"},"user":{"id":"08FF67070102B1FB","username":"TankRE","data":{"Race":"Dunir"}},)"
        R"("tags":{"MapName":"Verra_World_Master","NodeName":"Verra_ANV_KalTorhum","Location":"X=-1273636.953 Y=-454495.209 Z=5694.607",)"
        + std::string(feedback ? R"("UserFeedbackType":"Feedback",)" : "") +
        R"("Category":"Crafting","SubCategory":"Recipes","Exploit":"true","Severity":"Minor"},"extra":{}})";
    std::string body = R"({"dsn":"http://aoc@127.0.0.1:18087/1","event_id":")" + id + "\"}\n";
    body += R"({"type":"event","length":)" + std::to_string(event.size()) + "}\n" + event + "\n";
    body += R"({"type":"attachment","length":)" + std::to_string(kPng.size()) + R"(,"filename":"crash_screenshot.png"})" "\n" + kPng + "\n";
    body += R"({"type":"attachment","length":5,"filename":"AOC.log"})" "\nlog!!\n";
    body += R"({"type":"session"})" "\n" R"({"init":true,"status":"ok"})" "\n";
    return body;
}
std::string user_report_envelope(const std::string& id = "8dc5608ef88146d2197217900b9cb0c9") {
    const std::string report = R"({"event_id":")" + id + R"(","comments":"MapName: Verra_World_Master\nLocation: X=1\nReport:\nwalk up, press F"})";
    return R"({"event_id":")" + id + "\"}\n" R"({"type":"user_report","length":)" + std::to_string(report.size()) + "}\n" + report + "\n";
}
}  // namespace

int main() {
    try {
        const auto parsed = parse_sentry_envelope(event_envelope());
        check(parsed && parsed->report, "the event envelope is a report");
        check(parsed->event_id == "8dc5608ef88146d2197217900b9cb0c9" && parsed->who == "TankRE" && parsed->account_id == "08FF67070102B1FB", "id, character, account");
        const auto& r = *parsed->report;
        check(r.description == "Door does not open" && r.category == "Crafting" && r.sub_category == "Recipes" && r.severity == "Minor" && r.is_exploit, "the texts and tags");
        check(r.where == "Verra_ANV_KalTorhum\nX=-1273636.953 Y=-454495.209 Z=5694.607", "node and position");
        check(std::string(r.screenshot.begin(), r.screenshot.end()) == kPng, "the PNG attachment, by its length, newline inside and all");
        check(!parsed->comments && !parsed->other_event, "no user_report in the event envelope, and it is a report");
        const auto other = parse_sentry_envelope(event_envelope("aa", false));
        check(other && !other->report && other->other_event, "an event without UserFeedbackType is not a report");
        const auto ur = parse_sentry_envelope(user_report_envelope());
        check(ur && !ur->report && ur->comments == "walk up, press F", "the user_report's text without the map and location prefix");
        check(!parse_sentry_envelope("not an envelope"), "nonsense is not an envelope");
        const auto session = parse_sentry_envelope("{}\n{\"type\":\"session\"}\n{}\n");
        check(session && !session->report && !session->comments && !session->other_event, "a session is an envelope with nothing in it");

        std::mutex mutex;
        std::vector<BugReport> filed;
        std::vector<std::string> whos, accounts;
        BugReportIngest ingest([&](const std::string& who, const std::string& account_id, const BugReport& report) {
            std::lock_guard<std::mutex> lock(mutex);
            filed.push_back(report);
            whos.push_back(who);
            accounts.push_back(account_id);
        });
        ingest.hold = std::chrono::milliseconds(300);
        const auto filed_count = [&] { std::lock_guard<std::mutex> lock(mutex); return filed.size(); };
        const auto wait_for = [&](size_t n) {
            for (int i = 0; i < 50 && filed_count() < n; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        };
        check(ingest.receive("1.1.1.1", event_envelope()), "the event is taken");
        check(ingest.receive("1.1.1.1", user_report_envelope()), "the user_report is taken");
        wait_for(1);
        {
            std::lock_guard<std::mutex> lock(mutex);
            check(filed.size() == 1 && whos[0] == "TankRE" && accounts[0] == "08FF67070102B1FB" &&
                  filed[0].description == "Door does not open\n\nwalk up, press F", "one report, the user_report's text joined to the description");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        check(filed_count() == 1, "the hold does not file it a second time");
        // The user_report first: kept for the hold, joined when its event comes.
        check(ingest.receive("1.1.1.1", user_report_envelope("b2")), "a user_report before its event is kept");
        check(ingest.receive("1.1.1.1", event_envelope("b2")), "its event");
        wait_for(2);
        { std::lock_guard<std::mutex> lock(mutex); check(filed.size() == 2 && filed[1].description == "Door does not open\n\nwalk up, press F", "filed at once, joined"); }
        // A user_report whose event never comes is forgotten after the hold; the next event stands alone.
        check(ingest.receive("1.1.1.1", user_report_envelope("c3")), "an orphan user_report is kept for the hold");
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        check(ingest.receive("1.1.1.1", event_envelope("c3")), "an event alone");
        wait_for(3);
        { std::lock_guard<std::mutex> lock(mutex); check(filed.size() == 3 && filed[2].description == "Door does not open", "filed on its own after the hold"); }
        check(!ingest.receive("1.1.1.1", event_envelope("d4", false)), "an event that is not a report is dropped");
        check(!ingest.receive("1.1.1.1", "{}\n{\"type\":\"session\"}\n{}\n"), "a session is dropped");
        // The budget: a source gets kReportsPerSourcePerHour; the next one is refused, another source is not.
        for (size_t i = 3; i < BugReportIngest::kReportsPerSourcePerHour; ++i)
            check(ingest.receive("1.1.1.1", event_envelope("e" + std::to_string(i))), "within the budget");
        check(!ingest.receive("1.1.1.1", event_envelope("over")), "one over the source's budget is refused");
        check(ingest.receive("2.2.2.2", event_envelope("other")), "another source is not");

        const int port = ingest.start("127.0.0.1", 0);
        check(port > 0, "the listener binds");
        httplib::Client client("127.0.0.1", port);
        const auto answer = client.Post("/api/1/envelope/", event_envelope("p1"), "application/x-sentry-envelope");
        check(answer && answer->status == 200, "the POST is answered 200");
        const auto dump = client.Post("/api/1/minidump/?sentry_key=aoc", "whatever", "application/octet-stream");
        check(dump && dump->status == 200, "a minidump is taken and dropped");
        const auto prefixed = client.Post("/bugs/api/1/envelope/", user_report_envelope("p1"), "application/x-sentry-envelope");
        check(prefixed && prefixed->status == 200, "a DSN path prefix is taken as well");
        wait_for(BugReportIngest::kReportsPerSourcePerHour + 2);  // the e* events and "other" come due around the same time
        {
            std::lock_guard<std::mutex> lock(mutex);
            size_t joined = 0;
            for (const auto& report : filed) joined += report.description == "Door does not open\n\nwalk up, press F";
            check(filed.size() == BugReportIngest::kReportsPerSourcePerHour + 2 && joined == 3,
                  "the posted report is filed with its user_report (the first, b2 and p1 carry the joined text)");
        }
        std::cout << "test_bug_report_ingest passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "test_bug_report_ingest failed: " << e.what() << "\n";
        return 1;
    }
}
