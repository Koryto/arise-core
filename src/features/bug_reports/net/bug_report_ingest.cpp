#include "features/bug_reports/net/bug_report_ingest.h"

#include <httplib.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <exception>
#include <vector>

#include "features/anticheat/data/suspect.h"
#include "features/bug_reports/net/sentry_envelope.h"

namespace aoc::bug_reports {
namespace {

// Both texts are the window's description boxes (the user, live 2026-10-07), so the second joins the first.
void join_comments(BugReport& report, const std::string& comments) {
    if (comments.empty()) return;
    report.description += (report.description.empty() ? "" : "\n\n") + comments;
}

void prune(std::deque<BugReportIngest::Clock::time_point>& times, BugReportIngest::Clock::time_point now) {
    while (!times.empty() && now - times.front() > std::chrono::hours(1)) times.pop_front();
}

}  // namespace

BugReportIngest::BugReportIngest(File file) : file_(std::move(file)), worker_([this] { work(); }) {}

BugReportIngest::~BugReportIngest() {
    if (server_) server_->stop();
    if (listener_.joinable()) listener_.join();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
}

bool BugReportIngest::allowed(const std::string& source, Clock::time_point now) {
    auto& mine = recent_[source];
    prune(mine, now);
    prune(recent_all_, now);
    if (mine.size() >= kReportsPerSourcePerHour || recent_all_.size() >= kReportsPerHour) return false;
    mine.push_back(now);
    recent_all_.push_back(now);
    // Sources that have gone quiet are forgotten, so the map cannot grow with every address that ever posted.
    for (auto it = recent_.begin(); it != recent_.end();)
        it = it->second.empty() ? recent_.erase(it) : std::next(it);
    return true;
}

bool BugReportIngest::receive(const std::string& source, const std::string& body) {
    if (body.size() > kMaxBodyBytes) {
        spdlog::warn("[BugReport] {} posted {} bytes, over the {} MB a report may have; dropped", source, body.size(),
                     kMaxBodyBytes >> 20);
        return false;
    }
    const auto envelope = parse_sentry_envelope(body);
    if (!envelope) {
        spdlog::warn("[BugReport] {} posted {} bytes that are not a Sentry envelope", source, body.size());
        return false;
    }
    const auto now = Clock::now();
    if (envelope->report) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!allowed(source, now)) {
            spdlog::warn("[BugReport] {} is over the report budget ({} per source, {} overall, per hour); {}'s report dropped",
                         source, kReportsPerSourcePerHour, kReportsPerHour, aoc::anticheat::escape_log_text(envelope->who, 64));
            return false;
        }
        Pending pending{envelope->who, envelope->account_id, *envelope->report, now + hold};
        if (const auto early = early_.find(envelope->event_id); early != early_.end()) {
            join_comments(pending.report, early->second.first);
            early_.erase(early);
            pending.due = now;  // complete: filed at once
        }
        spdlog::info("[BugReport] event {} from {} ({}): \"{}\" ({} screenshot bytes){}", aoc::anticheat::escape_log_text(envelope->event_id, 64),
                     aoc::anticheat::escape_log_text(envelope->who, 64), source, aoc::anticheat::escape_log_text(pending.report.description, 80), pending.report.screenshot.size(),
                     pending.due == now ? "" : spdlog::fmt_lib::format("; waiting {} ms for its user_report", hold.count()));
        pending_[envelope->event_id] = std::move(pending);
        lock.unlock();
        wake_.notify_one();
        return true;
    }
    if (envelope->comments) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (const auto it = pending_.find(envelope->event_id); it != pending_.end()) {
            join_comments(it->second.report, *envelope->comments);
            it->second.due = now;
            lock.unlock();
            wake_.notify_one();
            return true;
        }
        // Before its event (not seen live, but nothing orders the two POSTs): kept for the hold. Bounded like the
        // reports themselves, since a user_report alone is never filed.
        if (early_.size() < kReportsPerHour) early_[envelope->event_id] = {*envelope->comments, now + hold};
        spdlog::info("[BugReport] user_report for {} before its event; kept {} ms", aoc::anticheat::escape_log_text(envelope->event_id, 64), hold.count());
        lock.unlock();
        wake_.notify_one();
        return true;
    }
    if (envelope->other_event)
        spdlog::debug("[BugReport] event {} from {} is not a report (no UserFeedbackType tag); dropped", aoc::anticheat::escape_log_text(envelope->event_id, 64), source);
    return false;
}

void BugReportIngest::work() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stop_) {
        const auto now = Clock::now();
        std::vector<Pending> due;
        for (auto it = pending_.begin(); it != pending_.end();) {
            if (it->second.due <= now) {
                due.push_back(std::move(it->second));
                it = pending_.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = early_.begin(); it != early_.end();)
            it = it->second.second <= now ? early_.erase(it) : std::next(it);
        if (!due.empty()) {
            lock.unlock();
            for (const auto& pending : due) {
                try {
                    file_(pending.who, pending.account_id, pending.report);
                } catch (const std::exception& e) {
                    spdlog::error("[BugReport] filing {}'s report threw: {}", aoc::anticheat::escape_log_text(pending.who, 64), e.what());
                }
            }
            lock.lock();
            continue;
        }
        auto next = now + std::chrono::hours(1);
        for (const auto& [id, pending] : pending_) next = std::min(next, pending.due);
        for (const auto& [id, early] : early_) next = std::min(next, early.second);
        wake_.wait_until(lock, next);
    }
}

int BugReportIngest::start(const std::string& host, uint32_t port) {
    if (server_ || port > 65535) return -1;
    auto server = std::make_unique<httplib::Server>();
    server->new_task_queue = [] { return new httplib::ThreadPool(2); };
    server->set_socket_options([](socket_t sock) {
#ifdef _WIN32
        httplib::set_socket_opt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
#else
        httplib::set_socket_opt(sock, SOL_SOCKET, SO_REUSEADDR, 1);
#endif
    });
    server->set_payload_max_length(kMaxBodyBytes);
    server->set_read_timeout(60);
    server->set_write_timeout(5);
    // With or without a path prefix: the edge strips /bugs, a DSN pointed straight at this port has none, and a client
    // whose DSN carries one anyway (http://aoc@host:port/bugs/1 builds /bugs/api/1/envelope/) is taken too.
    server->Post(R"((/.*)?/api/\d+/envelope/?)", [this](const httplib::Request& req, httplib::Response& res) {
        // Behind the edge the peer is the edge; Cloudflare's CF-Connecting-IP (passed through by Caddy) is the player.
        const auto source = req.has_header("CF-Connecting-IP") ? req.get_header_value("CF-Connecting-IP") : req.remote_addr;
        receive(source, req.body);
        res.set_content("{}", "application/json");
    });
    // Crashpad's minidumps (/api/<n>/minidump/) and anything else: taken and dropped, so the client never retries.
    server->Post(R"(.*)", [](const httplib::Request&, httplib::Response& res) { res.set_content("{}", "application/json"); });
    const int bound = port == 0 ? server->bind_to_any_port(host) : (server->bind_to_port(host, static_cast<int>(port)) ? static_cast<int>(port) : -1);
    if (bound <= 0) return -1;
    server_ = std::move(server);
    listener_ = std::thread([this] { server_->listen_after_bind(); });
    server_->wait_until_ready();
    return bound;
}

}  // namespace aoc::bug_reports
