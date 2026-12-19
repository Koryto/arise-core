// The two retained-size constants at their exact edges: the default `kept`
// answers the newest 4000 of 4001 recorded events (t=2..4001) and the default
// `most` answers the newest 40 of 41 (t=2..41, header "40 event(s) ... (the
// newest only)"); one more either way and both counts move.
#include "net/event_log.h"

#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <iostream>
#include <string>
#include <vector>

namespace {

struct CountSink final : aoc::net::IEventSink {
    std::vector<std::string> replies;
    std::size_t logged = 0;
    void reply(const std::string&, const std::string& text) override { replies.push_back(text); }
    void log(const std::string&) override { ++logged; }
};

aoc::net::ActorEvent at(double t, const std::string& actor, const std::string& kind) {
    aoc::net::ActorEvent out;
    out.t = t;
    out.actor = actor;
    out.kind = kind;
    return out;
}

}  // namespace

int main() {
    // record() keeps while (events_.size() > kept_) pop_front(): with kept_ =
    // kKept = 4000, recording t=1..4001 drops t=1 alone, so the whole window
    // holds 4000 events, oldest t=2, newest t=4001.
    {
        CountSink sink;
        aoc::net::EventLog log(sink);
        for (int i = 1; i <= 4001; ++i) log.record(at(i, "Muffzz", "cast"));
        assert(sink.logged == 4001);
        const auto kept = log.recent("Muffzz", 10000.0, 5000.0, 5000);
        assert(kept.size() == 4000);
        assert(kept.front().t == 2.0);
        assert(kept.back().t == 4001.0);
    }

    // recent() stops at (out.size() < most) with most = kMostReplied = 40: of
    // t=1..41 the 41 newest-but-one are left out, oldest kept is t=2.
    {
        CountSink sink;
        aoc::net::EventLog log(sink);
        for (int i = 1; i <= 41; ++i) log.record(at(i, "Muffzz", "cast"));
        const auto newest = log.recent("Muffzz", 10000.0, 100.0);
        assert(newest.size() == 40);
        assert(newest.front().t == 2.0);
        assert(newest.back().t == 41.0);
    }

    // command() passes kMostReplied down as `most` and only writes "(the
    // newest only)" when found.size() == kMostReplied: a header counting 40
    // plus 40 bodies, 41 replies in all, over t=1..41 inside a 200 s window.
    {
        CountSink sink;
        aoc::net::EventLog log(sink);
        for (int i = 1; i <= 41; ++i) log.record(at(i, "Muffzz", "cast"));
        log.command("k", "Muffzz", std::vector<std::string>{"me", "200"}, 100.0);
        assert(sink.replies.size() == 41);
        assert(sink.replies[0] == "40 event(s) for Muffzz in the last 200 s (the newest only)");
        assert(sink.replies[1].find("\"t\":2.0") != std::string::npos);
        assert(sink.replies[40].find("\"t\":41.0") != std::string::npos);
    }

    std::cout << "test_event_log_edges: all passed\n";
    return 0;
}
