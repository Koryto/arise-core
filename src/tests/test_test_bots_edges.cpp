// A fresh Bot is level 1 drawn as a creature, and a ten-bot server refuses the eleventh `!bot spawn` by name, naming the cap, until `!bot removeall`.
#include "net/test_bots.h"

#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

// The smallest sink that answers: bodies are named in the order they were
// asked for ("gm-1", "gm-2", ...), replies and logs kept for reading.
struct Recorder final : aoc::net::ITestBotSink {
    std::vector<std::string> replies, lines, bodies, removed;

    std::optional<aoc::net::BotBody> body_state(const std::string&) override {
        aoc::net::BotBody state;
        state.hp = 1;
        state.hp_max = 1;
        return state;
    }
    std::optional<std::string> spawn_body(const std::string&, const aoc::net::Bot&, double) override {
        bodies.push_back("gm-" + std::to_string(bodies.size() + 1));
        return bodies.back();
    }
    bool remove_body(const std::string&, const std::string& body) override {
        removed.push_back(body);
        return true;
    }
    bool move_body(const std::string&, const std::string&, double) override { return true; }
    bool player_named(const std::string&) override { return false; }
    void reply(const std::string&, const std::string& text) override { replies.push_back(text); }
    void log(const std::string& line) override { lines.push_back(line); }
};

}  // namespace

int main() {
    // test_bots.h:49 -- `int level = 1;`. Spawn always writes the level asked
    // for, so the default is only ever read off a Bot nobody has set: a fresh
    // one is level 1, not 2.
    // test_bots.h:52 -- `bool as_player = false;`, drawn as a creature.
    {
        aoc::net::Bot fresh;
        assert(fresh.level == 1);
        assert(fresh.as_player == false);
        // The rest of the fresh state, the other half of the same aggregate.
        assert(fresh.side == aoc::net::BotSide::Friend);
        assert(fresh.name.empty() && fresh.body.empty() && fresh.cls.empty() && fresh.owner.empty());
    }

    // A bot asked for at level 1 reads level 1 back: the spawn reply, the log
    // line and the [Bots] line all take the level written, 1 to kMostLevel
    // (test_bots.h:90) with 1 the first it takes.
    {
        Recorder sink;
        aoc::net::TestBots bots(sink);
        bots.bot("keith", {"spawn", "Bard", "1", "friend", "B1"});
        assert(sink.replies.back().rfind("Bot B1 (gm-1): Bard level 1, friend", 0) == 0);
        assert(sink.lines.front() == "[Bot] B1 (gm-1) spawned: Bard 1 friend");
        const auto* bot = bots.by_body("gm-1");
        assert(bot != nullptr && bot->level == 1 && !bot->as_player);
        assert(bots.bots_line(0.0).find("\"name\":\"B1\",\"id\":\"gm-1\",\"class\":\"Bard\",\"level\":1,") !=
               std::string::npos);
    }

    // test_bots.h:89 -- `static constexpr int kMostBots = 10;`: the cap in
    // `bot()` is `bots_.size() >= kMostBots`, so ten stand and the eleventh is
    // refused, naming the cap, with nothing stood and no bot made.
    {
        Recorder sink;
        aoc::net::TestBots bots(sink);
        assert(aoc::net::TestBots::kMostBots == 10);
        for (int i = 1; i <= 10; ++i) {
            const auto name = "B" + std::to_string(i);
            bots.bot("keith", {"spawn", "Bard", "5", "friend", name});
            assert(sink.replies.back().rfind("Bot " + name + " (gm-" + std::to_string(i) + "): Bard level 5,", 0) == 0);
        }
        assert(bots.all().size() == 10 && sink.bodies.size() == 10);
        bots.bot("keith", {"spawn", "Bard", "5", "friend", "Eleventh"});
        assert(sink.replies.back() == "At most 10 bots; !bot removeall first");
        assert(bots.all().size() == 10 && sink.bodies.size() == 10);
        assert(bots.by_body("gm-11") == nullptr);
        assert(sink.removed.empty());  // nothing was taken out to make room

        // The cap counts bots standing now, not spawned ever: `spawned_` only
        // names bots, so after removeall the eleventh name stands again -- and
        // the first name too, since `removeall` empties the party and the set
        // of names with it.
        bots.bot("keith", {"removeall"});
        assert(bots.all().empty() && sink.bodies.size() == 10);
        bots.bot("keith", {"spawn", "Bard", "5", "friend", "B1"});
        assert(sink.replies.back().rfind("Bot B1 (gm-11): Bard level 5,", 0) == 0);
        assert(bots.all().size() == 1 && bots.all().front().body == "gm-11");
    }

    std::cout << "test bots edges: fresh Bot is level 1 drawn as a creature, the eleventh spawn on ten is refused\n";
    return 0;
}
