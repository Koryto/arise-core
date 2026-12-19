// The [Event] line and !events (net/event_log.h): one JSON object with every
// key present and in order, null for what is not known; the actor matched by
// name or alias, case-insensitively; only the asked window; the newest
// replies only; `me` is the asker. Against a recording sink, no server.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/event_log.h"

#include <cassert>
#include <iostream>
#include <string>
#include <vector>

namespace {

struct Recorder final : aoc::net::IEventSink {
    std::vector<std::string> replies, lines;
    void reply(const std::string&, const std::string& text) override { replies.push_back(text); }
    void log(const std::string& line) override { lines.push_back(line); }
};

aoc::net::ActorEvent event(double t, const std::string& actor, const std::string& kind) {
    aoc::net::ActorEvent out;
    out.t = t;
    out.actor = actor;
    out.kind = kind;
    return out;
}

}  // namespace

int main() {
    // The line: every key, in order, nulls for the unknown.
    {
        auto on = event(1790000000.25, "gm-3", "effect_on");
        on.from = "Muffzz";
        on.ability = "Bard_Music_Anthem";
        on.effect = "Bard_Music_Epic_Buff";
        on.stacks = 2;
        on.seconds = 12.04;
        assert(aoc::net::event_json(on)
               == R"({"t":1790000000.25,"actor":"gm-3","kind":"effect_on","from":"Muffzz",)"
                  R"("ability":"Bard_Music_Anthem","effect":"Bard_Music_Epic_Buff","value":null,"stacks":2,)"
                  R"("seconds":12.0,"use":null})");
        auto death = event(1790000001, "Muffzz", "death");
        assert(aoc::net::event_json(death)
               == R"({"t":1790000001.0,"actor":"Muffzz","kind":"death","from":null,"ability":null,)"
                  R"("effect":null,"value":null,"stacks":null,"seconds":null,"use":null})");
        auto cast = event(1790000002, "Muffzz", "cast");
        cast.ability = "Bard_Dance_Maddening";
        cast.use = 900001;
        cast.value = 0.04;
        const auto line = aoc::net::event_json(cast);
        assert(line.find(R"("value":0.0)") != std::string::npos);
        assert(line.find(R"("use":900001})") != std::string::npos);
    }

    // record: one [Event] line each; an event with no actor or kind is dropped.
    {
        Recorder sink;
        aoc::net::EventLog log(sink);
        log.record(event(100, "Buddy", "heal"));
        log.record(event(100, "", "heal"));
        log.record(event(100, "Buddy", ""));
        assert(sink.lines.size() == 1);
        assert(sink.lines[0].rfind("[Event] {\"t\":100.0,\"actor\":\"Buddy\",\"kind\":\"heal\"", 0) == 0);
        // A zero t is stamped with the wall clock.
        log.record(event(0, "Buddy", "cast"));
        assert(sink.lines.size() == 2 && sink.lines[1].find("\"t\":0.0") == std::string::npos);
    }

    // recent: by name or alias, any case, only the window, oldest first.
    {
        Recorder sink;
        aoc::net::EventLog log(sink);
        auto body = event(10, "Buddy", "damage");
        body.aliases = {"gm-4"};
        log.record(body);
        log.record(event(20, "gm-3", "damage"));
        body.t = 50;
        body.kind = "death";
        log.record(body);
        const auto all = log.recent("GM-4", 100, 60);
        assert(all.size() == 2 && all[0].kind == "damage" && all[1].kind == "death");
        const auto window = log.recent("buddy", 30, 60);
        assert(window.size() == 1 && window[0].kind == "death");
        assert(log.recent("gm-3", 100, 60).size() == 1);
        assert(log.recent("nobody", 100, 60).empty());
        // The newest `most` only.
        assert(log.recent("Buddy", 100, 60, 1).size() == 1 && log.recent("Buddy", 100, 60, 1)[0].kind == "death");
    }

    // Only the newest `kept` stay.
    {
        Recorder sink;
        aoc::net::EventLog log(sink, 3);
        for (int i = 0; i < 5; ++i) log.record(event(10 + i, "Muffzz", "cast"));
        const auto kept = log.recent("Muffzz", 100, 20);
        assert(kept.size() == 3 && kept[0].t == 12);
    }

    // !events: `me` is the asker, a header then one reply per event; bad seconds refused.
    {
        Recorder sink;
        aoc::net::EventLog log(sink);
        log.record(event(95, "Muffzz", "cast"));
        log.record(event(99, "Muffzz", "damage"));
        log.record(event(99, "gm-3", "death"));
        log.command("k", "Muffzz", {"me", "30"}, 100);
        assert(sink.replies.size() == 3);
        assert(sink.replies[0] == "2 event(s) for Muffzz in the last 30 s");
        assert(sink.replies[1].find("\"kind\":\"cast\"") != std::string::npos);
        assert(sink.replies[2].find("\"kind\":\"damage\"") != std::string::npos);

        sink.replies.clear();
        log.command("k", "Muffzz", {"gm-3", "0.5"}, 100);
        assert(sink.replies == std::vector<std::string>{"No events for gm-3 in the last 0.5 s"});

        sink.replies.clear();
        log.command("k", "Muffzz", {"gm-3", "soon"}, 100);
        assert(sink.replies == std::vector<std::string>{"'soon' is not a number of seconds"});
        for (const char* bad : {"nan", "inf", "-inf", "1e30", "1e18"}) {
            sink.replies.clear();
            log.command("k", "Muffzz", {"me", bad}, 100);
            assert(sink.replies == std::vector<std::string>{"'" + std::string(bad) + "' is not a number of seconds"});
        }

        sink.replies.clear();
        log.command("k", "Muffzz", {}, 100);
        assert(sink.replies.size() == 1 && sink.replies[0].rfind("Whose events?", 0) == 0);

        // The default window is a minute.
        sink.replies.clear();
        log.command("k", "Muffzz", {"gm-3"}, 100);
        assert(sink.replies.size() == 2 && sink.replies[0] == "1 event(s) for gm-3 in the last 60 s");
    }

    std::cout << "test_event_log: all passed\n";
    return 0;
}
