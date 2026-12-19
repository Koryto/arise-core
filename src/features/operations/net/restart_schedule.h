#pragma once
// A scheduled server restart: when it is due, which warning is due before it, and when to shut down. Pure -- the clock
// is passed in, nothing is sent from here -- so the schedule is testable without a server (test_restart_schedule).
// The server tick calls `poll`; the glue that sends the callouts and starts the shutdown is operations/net/
// announce_restart.inl.
#include <array>
#include <chrono>
#include <cstddef>
#include <optional>
#include <string>

namespace aoc::operations {

/// The process exit code of a scheduled restart: EX_TEMPFAIL (sysexits.h). deploy/game/arise-game.service names it in
/// RestartForceExitStatus, so systemd starts the server again whatever Restart= says.
constexpr int kRestartExitCode = 75;

class RestartSchedule {
public:
    using Clock = std::chrono::steady_clock;

    /// What `poll` found due: a warning with the time left it names, or the moment to shut down.
    struct Due {
        enum class Kind { Warn, Shutdown } kind;
        std::chrono::seconds remaining;   // the mark that was crossed (600, 300, ... 10); 0 for Shutdown
    };

    /// The marks, in seconds before the restart, at which a warning goes out in addition to the one at scheduling.
    /// Chosen by the user's brief for the GM commands (10, 5, 2 and 1 minutes, 30 and 10 seconds); not a client value.
    static constexpr std::array<int, 6> kMarks{600, 300, 120, 60, 30, 10};
    static constexpr int kMinMinutes = 1, kMaxMinutes = 60;

    bool scheduled() const { return at_.has_value(); }

    /// Schedules the restart `minutes` from `now` (replacing a scheduled one). False when `minutes` is out of range.
    /// Only marks strictly below the requested time are announced later: the scheduling message is the mark at the
    /// requested time itself.
    bool schedule(Clock::time_point now, int minutes) {
        if (minutes < kMinMinutes || minutes > kMaxMinutes) return false;
        at_ = now + std::chrono::minutes(minutes);
        next_mark_ = 0;
        while (next_mark_ < kMarks.size() && std::chrono::seconds(kMarks[next_mark_]) >= std::chrono::minutes(minutes)) ++next_mark_;
        return true;
    }

    /// Cancels; false when nothing was scheduled.
    bool cancel() {
        const bool was = at_.has_value();
        at_.reset();
        return was;
    }

    /// Time left, or nullopt when nothing is scheduled. Rounded up to whole seconds, never below 0.
    std::optional<std::chrono::seconds> remaining(Clock::time_point now) const {
        if (!at_) return std::nullopt;
        if (now >= *at_) return std::chrono::seconds(0);
        return std::chrono::ceil<std::chrono::seconds>(*at_ - now);
    }

    /// The next thing due at `now`, or nullopt. A tick that stalled past several marks yields the latest one once
    /// (the earlier marks are skipped, not announced late). Shutdown is yielded once and leaves the schedule empty.
    std::optional<Due> poll(Clock::time_point now) {
        if (!at_) return std::nullopt;
        if (now >= *at_) {
            at_.reset();
            return Due{Due::Kind::Shutdown, std::chrono::seconds(0)};
        }
        const auto left = *remaining(now);
        std::optional<Due> due;
        while (next_mark_ < kMarks.size() && left <= std::chrono::seconds(kMarks[next_mark_]))
            due = Due{Due::Kind::Warn, std::chrono::seconds(kMarks[next_mark_++])};
        return due;
    }

    /// "Server restart in 5 minutes" / "... in 1 minute" / "... in 30 seconds".
    static std::string warning_text(std::chrono::seconds left) {
        const auto n = left.count();
        if (n >= 60 && n % 60 == 0) return "Server restart in " + std::to_string(n / 60) + (n == 60 ? " minute" : " minutes");
        return "Server restart in " + std::to_string(n) + (n == 1 ? " second" : " seconds");
    }

private:
    std::optional<Clock::time_point> at_;
    std::size_t next_mark_ = 0;   // index into kMarks of the next unannounced mark
};

}  // namespace aoc::operations
