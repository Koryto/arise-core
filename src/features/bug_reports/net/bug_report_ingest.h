#pragma once
// The endpoint the client's Sentry plugin posts its bug reports to, on a
// port of its own (AOC_BUG_REPORT_PORT, like the metrics endpoint): POST
// .../api/<project>/envelope/. The event and its user_report arrive as two
// POSTs a moment apart; the first is held for a short while so that one
// report is filed, with the user_report's text joined to the description.
// Everything else Sentry sends (sessions, other events, minidumps) is
// answered and dropped. The endpoint is public once the edge forwards to
// it and has no authentication, so a source is held to a few reports per
// hour and a report to a bounded size. One worker thread of the object's
// own does the holding, so nothing outlives it. httplib.h is included by
// bug_report_ingest.cpp alone. docs/bug-reports.md.
#include "features/bug_reports/data/bug_report.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace httplib {
class Server;
}

namespace aoc::bug_reports {

class BugReportIngest {
public:
    // What to do with a complete report: BugReportInbox::file in the server (store and notify).
    using File = std::function<void(const std::string& who, const std::string& account_id, const BugReport& report)>;
    using Clock = std::chrono::steady_clock;

    explicit BugReportIngest(File file);
    ~BugReportIngest();  // stops the listener and the worker, joins both; nothing of this object runs afterwards
    BugReportIngest(const BugReportIngest&) = delete;
    BugReportIngest& operator=(const BugReportIngest&) = delete;

    /// Binds `host:port` and serves on a thread of its own. The bound port, or -1 when the bind failed.
    int start(const std::string& host, uint32_t port);

    // One envelope body from `source` (the client's address, for the limit). True when it was a report or its
    // user_report and was taken; false for anything else, a refused source included.
    bool receive(const std::string& source, const std::string& body);

    // How long an event waits for its user_report (and an early user_report for its event) before it is filed alone.
    std::chrono::milliseconds hold{2000};
    // ponytail: a fixed budget per source and overall; a token bucket if real players ever hit it.
    static constexpr size_t kReportsPerSourcePerHour = 6, kReportsPerHour = 60;
    // A report is a 6 MB screenshot and a 3.5 MB log; a 4K screenshot can be more. Over this, the POST is refused.
    static constexpr size_t kMaxBodyBytes = 24 * 1024 * 1024;

private:
    struct Pending {
        std::string who, account_id;
        BugReport report;
        Clock::time_point due;
    };
    bool allowed(const std::string& source, Clock::time_point now);
    void work();

    File file_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_ = false;
    std::map<std::string, Pending> pending_;                                  // events waiting for their user_report
    std::map<std::string, std::pair<std::string, Clock::time_point>> early_;  // user_reports before their event
    std::map<std::string, std::deque<Clock::time_point>> recent_;             // per source, the last hour
    std::deque<Clock::time_point> recent_all_;
    std::thread worker_;
    std::unique_ptr<httplib::Server> server_;
    std::thread listener_;
};

}  // namespace aoc::bug_reports
