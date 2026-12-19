#pragma once
// SlowHandlerTimer: says so, once, when the 78 branch of the receive loop took a measurable time (issue #666, "1-2 s lag opening
// crafting stations and the Marketplace"; docs/marketplace.md "Reading the lag lines"). It measures and words; it changes nothing the
// handler does. GameServer::dispatch_client_rpcs holds one for the length of its 78 branch (net/game_server/game_server.cpp), so a
// slow F on a station, a vendor or a Marketplace Manager leaves a line the next client round can be read from.
//
// A scoped object, so a branch that returns early or throws still says it. A throw from the branch is not marked: it is already caught
// and reported with its words (a failed handler, net/rpc/rpc_handler_failure.h), and the line only says how long the branch took. The clock and
// the log are handed in -- the timer reads no global and logs through nothing but `say` -- so a test drives both
// (test_slow_handler_timer).
#include <chrono>
#include <functional>
#include <string>
#include <string_view>

namespace aoc::net {

/// The 78 branch's line starts at this. A MEASURING threshold for issue #666, OUR CHOICE and not a retail value: no 78 has been timed
/// yet, which is what the line is for, so 50 ms is a first guess. It is far under the 1-2 s the report names, so that case is caught
/// with room, and it is meant to sit above what a 78 answered from memory takes, so an ordinary press is not meant to log. No database
/// figure fixes it: the ones there are (18-104 ms in the bot pass, 108-2704 ms in the live rounds, docs/marketplace.md "Live round
/// 2026-10-31") are whole write transactions on the market worker (marketplace_write.cpp, "the transaction only"), not one query on
/// the receive thread. A 78 that waits on a statement or two, such as the three selects of a processing station's first warehouse
/// listing, may land under 50 ms or over it; the line is how that gets known. Lower the value to see more, raise it if ordinary
/// presses log; the line says the threshold it was cut at.
inline constexpr std::chrono::milliseconds kSlowInteractThreshold{50};

class SlowHandlerTimer {
public:
    using Clock = std::chrono::steady_clock;
    /// The clock; empty = Clock::now. A test hands in its own.
    using Now = std::function<Clock::time_point()>;
    /// Receives the whole line, called at most once, from the destructor. It must hold a function (an empty one would throw when
    /// called, and the throw is swallowed like any other from the log).
    using Say = std::function<void(const std::string&)>;

    /// `who` and `handler` are views and must outlive the timer (the connection's key, a literal). `handler` names who takes the call
    /// unless handled_by() says another. Starts measuring now.
    SlowHandlerTimer(std::string_view who, std::string_view handler, std::chrono::milliseconds threshold, Say say, Now now = {});
    /// Measures, and says the line when the scope took `threshold` or longer (the threshold itself counts). Never throws. The line is
    /// parseable by key: `[Slow] 78 interact for 127.0.0.1:52000 handler=plot_station took_ms=143 threshold_ms=50`.
    ~SlowHandlerTimer();
    SlowHandlerTimer(const SlowHandlerTimer&) = delete;
    SlowHandlerTimer& operator=(const SlowHandlerTimer&) = delete;

    /// Names who took the call (a literal). Returns true, so it follows a claiming handler in a `&&` chain without changing what the
    /// chain decides: `if (!(station.interact(...) && timer.handled_by("plot_station")))`.
    bool handled_by(std::string_view handler) {
        handler_ = handler;
        return true;
    }

private:
    Clock::time_point read_clock() const { return now_ ? now_() : Clock::now(); }

    std::string_view who_;
    std::string_view handler_;
    std::chrono::milliseconds threshold_;
    Say say_;
    Now now_;
    Clock::time_point started_;
};

}  // namespace aoc::net
