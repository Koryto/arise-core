#pragma once
// A bug report, filed: stored, logged, and the operator told on a thread of
// its own (bug_report_notify.h). What BugReportIngest hands a complete report to.
#include "features/bug_reports/data/bug_report.h"
#include "features/bug_reports/net/bug_report_notify.h"
#include "features/bug_reports/storage/bug_report_store.h"

#include <spdlog/spdlog.h>

#include <atomic>
#include <cstdlib>
#include <exception>
#include <memory>
#include <string>
#include <thread>
#include <utility>

namespace aoc::bug_reports {

class BugReportInbox {
public:
    // AOC_BUG_REPORT_WEBHOOK: the Discord webhook, an environment variable and never a dev-settings entry, like the
    // signup notice's (docs/accounts.md "Signup notice"). Unset: no notice, nothing else changes.
    explicit BugReportInbox(storage::pg::BugReportStore& store)
        : BugReportInbox(store, webhook_notifier(std::getenv("AOC_BUG_REPORT_WEBHOOK") ? std::getenv("AOC_BUG_REPORT_WEBHOOK") : "")) {}
    BugReportInbox(storage::pg::BugReportStore& store, BugReportNotifier notify)
        : store_(store), notify_(std::move(notify)), in_flight_(std::make_shared<std::atomic<int>>(0)) {}

    // False when the store refused it (logged); the notice then stays unsent, a report nobody can find is not one.
    bool file(const std::string& who, const std::string& account_id, BugReport report) {
        try {
            store_.save(account_id, who, report);
        } catch (const std::exception& e) {
            spdlog::error("[BugReport] {}'s report was not stored: {}", who, e.what());
            return false;
        }
        spdlog::info("[BugReport] {} filed a {}/{} report, severity {}{}: \"{}\" ({} screenshot bytes)", who,
                     report.category, report.sub_category, report.severity, report.is_exploit ? ", exploit" : "",
                     report.description.substr(0, 120), report.screenshot.size());
        notify(who, std::move(report));
        return true;
    }

private:
    // The webhook's seconds must not hold the caller. One detached thread per report, at most kMaxInFlight at once so
    // a client filing reports in a loop cannot pile threads up; the thread owns copies of everything it touches, so it
    // outlives the inbox safely, and nothing in it can throw out (the notifier catches).
    static constexpr int kMaxInFlight = 4;
    void notify(const std::string& who, BugReport report) {
        if (!notify_) return;
        if (in_flight_->fetch_add(1) >= kMaxInFlight) {
            in_flight_->fetch_sub(1);
            spdlog::warn("[BugReport] {} notices are still being sent; {}'s goes without one", kMaxInFlight, who);
            return;
        }
        std::thread([notify = notify_, in_flight = in_flight_, who, report = std::move(report)] {
            try { notify(who, report); } catch (...) { spdlog::error("[BugReport] the notice thread threw"); }
            in_flight->fetch_sub(1);
        }).detach();
    }

    storage::pg::BugReportStore& store_;
    BugReportNotifier notify_;
    std::shared_ptr<std::atomic<int>> in_flight_;
};

}  // namespace aoc::bug_reports
