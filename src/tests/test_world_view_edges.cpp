// The edges the first world_view test steps over: the header's own defaults
// (`party`, an effect's `stacks`, `god`) as the lines read them, the number
// `!where`/`!worldfeed` parse out of its words, the exactly -180 wrap
// `bearing_deg` turns into +180, and a feed rate that is not positive.
#include "net/world_view.h"

#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cmath>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

using aoc::net::WorldCharacter;
using aoc::net::WorldCreature;
using aoc::net::WorldState;
using aoc::net::WorldView;

/// A creature built field by field, so `party` (and every other member the
/// `[World]` line reads) keeps the default world_view.h gives it.
WorldCreature make_creature(uint64_t actor, const std::string& name, double x, double y) {
    WorldCreature c;
    c.actor = actor;
    c.name = name;
    c.cls = "Goblin";
    c.x = x;
    c.y = y;
    c.z = 100;
    c.hp = 800;
    c.state = "alive";
    c.hp_max = 800;
    return c;
}

struct Sink final : aoc::net::IWorldSink {
    std::optional<WorldCharacter> me = WorldCharacter{"Muffzz", 0, 0, 100, 90, -10.0, 0.4, 900, {}};
    std::vector<WorldCreature> around;
    std::vector<std::string> replies;
    std::vector<std::string> lines;
    std::vector<uint64_t> selections;
    std::optional<WorldState> now;
    std::optional<WorldCharacter> character(const std::string&) override { return me; }
    std::vector<WorldCreature> creatures(const std::string&) override { return around; }
    std::optional<WorldState> state(const std::string&) override { return now; }
    void select(const std::string&, uint64_t actor) override { selections.push_back(actor); }
    bool turn(const std::string&, double) override { return true; }
    void reply(const std::string&, const std::string& text) override { replies.push_back(text); }
    void log(const std::string& line) override { lines.push_back(line); }
};

}  // namespace

int main() {
    // --- The defaults, as the lines read them straight through -----------------
    // world_view.h: a creature is `false` for "in the server's party" until the
    // server says so, an effect stacks once unless it says more, and a
    // character is not `god` until a command makes it so.
    WorldCreature plain;
    assert(plain.party == false);
    assert(plain.effects.empty());

    WorldState::Effect plain_effect;
    assert(plain_effect.stacks == 1);
    assert(!plain_effect.remaining_s.has_value());

    WorldState plain_state;
    assert(plain_state.god == false);
    assert(plain_state.dead == false);
    assert(!plain_state.casting.has_value());

    Sink sink;
    sink.around.push_back(make_creature(0x100, "gm-1", 0, 500));   // 5 m, straight ahead
    plain_state.name = "Muffzz";
    plain_state.hp = WorldState::Pool{900, 1450};
    plain_state.mana = WorldState::Pool{40, 1200};
    plain_state.stamina = WorldState::Pool{100, 100};
    plain_effect.name = "haste";
    plain_state.effects.push_back(plain_effect);

    const auto wl = nlohmann::json::parse(
        aoc::net::world_line(1000.0, *sink.me, sink.around, 3000.0, &plain_state).substr(8));
    assert(wl["near"][0]["party"] == false);
    assert(wl["near"][0]["effects"].empty());
    assert(wl["state"]["god"] == false);
    assert(wl["state"]["effects"].size() == 1);
    assert(wl["state"]["effects"][0]["stacks"] == 1);
    assert(wl["state"]["effects"][0]["remaining_s"].is_null());
    assert(wl["state"]["effects"][0]["name"] == "haste");

    const auto sl = nlohmann::json::parse(aoc::net::state_line(1000.0, plain_state).substr(8));
    assert(sl["god"] == false);
    assert(sl["dead"] == false);
    assert(sl["casting"].is_null());
    assert(sl["effects"][0]["stacks"] == 1);
    assert(sl["hp"] == 900.0 && sl["hp_max"] == 1450.0);
    assert(sl["mana"] == 40.0 && sl["stamina"] == 100.0);

    // --- The number `!where` reads out of its word ----------------------------
    Sink where_sink;
    where_sink.around.push_back(make_creature(0x100, "gm-1", 0, 500));    // 5 m
    where_sink.around.push_back(make_creature(0x400, "far", 0, 15000));   // 150 m
    WorldView where_view(where_sink);

    where_view.where("keith", {"12"});
    assert(where_sink.replies.size() == 1);
    assert(where_sink.replies[0].rfind("Usage", 0) != 0);   // 12 is a radius in metres
    assert(where_sink.lines.size() == 1);
    assert(where_sink.replies[0].rfind("You: yaw 90. 1 within 12 m", 0) == 0);
    const auto twelve = nlohmann::json::parse(where_sink.lines.back().substr(8));
    assert(twelve["radius"] == 12.0);      // tenths(12 m)
    assert(twelve["near"].size() == 1);    // the 150 m one is outside it
    assert(twelve["near"][0]["name"] == "gm-1");

    // kMostRadiusM = 200 caps what a bigger word asks for.
    where_view.where("keith", {"250"});
    const auto capped = nlohmann::json::parse(where_sink.lines.back().substr(8));
    assert(capped["radius"] == 200.0 && capped["near"].size() == 2);
    assert(where_sink.replies.back().rfind("You: yaw 90. 2 within 200 m", 0) == 0);

    // --- The number `!worldfeed` reads: 1/hz s between lines ------------------
    const auto t0 = WorldView::Clock::time_point{};
    Sink feed_sink;
    feed_sink.around.push_back(make_creature(0x100, "gm-1", 0, 500));
    WorldView feed_view(feed_sink);

    feed_view.feed("keith", {"on", "2"}, t0);
    assert(feed_sink.replies.size() == 1);
    assert(feed_sink.replies[0] == "World feed on: a [World] line 2 times a second");

    feed_sink.lines.clear();
    feed_view.tick(t0);                                  // the first is due at once
    assert(feed_sink.lines.size() == 1 && feed_sink.lines[0].rfind("[World] ", 0) == 0);
    feed_view.tick(t0 + std::chrono::milliseconds(499));  // 1/2 s = 500 ms, not yet
    assert(feed_sink.lines.size() == 1);
    feed_view.tick(t0 + std::chrono::milliseconds(500));
    assert(feed_sink.lines.size() == 2);

    // kMostHz = 4 caps the rate, so the next line is 250 ms on.
    feed_view.feed("keith", {"on", "9"}, t0);
    assert(feed_sink.replies.back() == "World feed on: a [World] line 4 times a second");
    feed_sink.lines.clear();
    feed_view.tick(t0 + std::chrono::milliseconds(500));   // due, next 250 ms later
    assert(feed_sink.lines.size() == 1);
    feed_view.tick(t0 + std::chrono::milliseconds(749));
    assert(feed_sink.lines.size() == 1);
    feed_view.tick(t0 + std::chrono::milliseconds(750));
    assert(feed_sink.lines.size() == 2);

    // A word that is not a number at all: said, and the line still runs.
    feed_view.feed("keith", {"on", "half"}, t0);
    assert(feed_sink.replies.back() == "Usage: !worldfeed on [hz] | off: half");   // the answer names the word it refused
    // `feeding()` was a test-only accessor and is gone: a feed runs when a tick far enough on writes a [World] line.
    feed_sink.lines.clear();
    feed_view.tick(t0 + std::chrono::seconds(10));
    assert(feed_sink.lines.size() == 1);
    feed_view.feed("keith", {"off"}, t0);
    assert(feed_sink.replies.back() == "World feed off");
    feed_sink.lines.clear();
    feed_view.tick(t0 + std::chrono::seconds(20));
    assert(feed_sink.lines.empty());

    // --- The exactly -180 wrap: behind is +180, never -180 -------------------
    // heading_deg(100, 0) is 0, and 0 - 180 is -180: the branch adds the 360
    // back, so a character facing 180 reads the creature at +X as +180 to its
    // right (bearings live in (-180, 180]).
    assert(aoc::net::bearing_deg(180, 100, 0) == 180.0);
    assert(aoc::net::in_front(180.0) == false);

    Sink behind;
    behind.me->yaw = 180.0;   // facing -X
    behind.around.push_back(make_creature(0x100, "gm-1", 1000, 0));
    const auto back_line = nlohmann::json::parse(
        aoc::net::world_line(1000.0, *behind.me, behind.around, 3000.0).substr(8));
    assert(back_line["near"][0]["bearing"] == 180.0);
    assert(back_line["near"][0]["in_front"] == false);
    assert(back_line["near"][0]["dist"] == 10.0);

    WorldView behind_view(behind);
    behind_view.face("keith", {"gm-1"}, t0);
    assert(behind.selections.back() == 0x100);
    assert(behind.lines.back() == "[Face] Muffzz -> gm-1 0x100 dist=10.0m bearing=180.0 in_front=false");
    assert(behind.replies.back() ==
           "gm-1 (Goblin) 10.0 m, 180 deg to your right: selected. Turn yourself (!face turn on lets the "
           "server try)");
    assert(behind_view.turning("keith") == false);

    // --- A rate that is not positive: said, and never started -----------------
    Sink rate_sink;
    WorldView rate_view(rate_sink);
    rate_view.feed("keith", {"on", "-1"}, t0);
    assert(rate_sink.replies.size() == 1);
    assert(rate_sink.replies[0] == "Usage: !worldfeed on [hz] | off: -1");
    rate_view.tick(t0 + std::chrono::seconds(10));       // never started: nothing is due, however far on
    assert(rate_sink.lines.empty());
    rate_view.feed("keith", {"on", "-0.5"}, t0);
    assert(rate_sink.replies[1] == "Usage: !worldfeed on [hz] | off: -0.5");
    rate_view.tick(t0 + std::chrono::seconds(20));
    assert(rate_sink.lines.empty());

    std::cout << "world view edges: header defaults, the radius and hz a word is parsed into, the -180 wrap, "
                 "a non-positive feed rate\n";
    return 0;
}
