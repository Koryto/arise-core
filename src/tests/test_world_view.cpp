// What a game master's character sees around it (net/world_view.h): the
// bearing and in-front answers, the arc `!spawn front` stands creatures on,
// the fixed-shape `[World]` line, and `!where` / `!worldfeed` / `!face`
// against a recording sink, no server.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/world_view.h"
#include "tests/source_pins.h"

#include <nlohmann/json.hpp>

#include <cassert>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

bool near(double a, double b, double within = 0.01) { return std::abs(a - b) <= within; }

struct Recorder final : aoc::net::IWorldSink {
    std::optional<aoc::net::WorldCharacter> me = aoc::net::WorldCharacter{"Muffzz", 0, 0, 100, 90, -10.0, 0.4, 900, {}};
    std::vector<aoc::net::WorldCreature> around{
        {0x100, "gm-1", "Goblin", 0, 500, 100, 800, "alive"},     // straight ahead (yaw 90 looks along +Y)
        {0x200, "gm-2", "Goblin", 300, 0, 100, 800, "alive"},     // to the left
        {0x300, "gm-3", "Goblin", 0, -200, 100, 0, "dead"},       // behind, nearest
        {0x400, "far", "Wolf", 0, 15000, 100, 50, "alive"},       // 150 m out
    };
    std::vector<std::string> replies, lines;
    std::vector<uint64_t> selections;
    std::optional<aoc::net::WorldCharacter> character(const std::string&) override { return me; }
    std::vector<aoc::net::WorldCreature> creatures(const std::string&) override { return around; }
    void select(const std::string&, uint64_t actor) override { selections.push_back(actor); }
    std::vector<double> turns;
    bool pawn = true;
    bool turn(const std::string&, double yaw_deg) override {
        if (pawn) turns.push_back(yaw_deg);
        return pawn;
    }
    void reply(const std::string&, const std::string& text) override { replies.push_back(text); }
    void log(const std::string& line) override { lines.push_back(line); }
    std::optional<aoc::net::WorldState> now;
    std::optional<aoc::net::WorldState> state(const std::string&) override { return now; }
};

}  // namespace

int main() {
    using aoc::net::bearing_deg;
    using aoc::net::in_front;

    // Bearing: 0 ahead, + right, - left, (-180, 180]. Retail's yaw grows to
    // the right, so a character facing +X (yaw 0) has +Y on its right.
    assert(near(bearing_deg(0, 100, 0), 0));
    assert(near(bearing_deg(0, 0, 100), 90));
    assert(near(bearing_deg(0, 0, -100), -90));
    assert(near(bearing_deg(0, -100, 0), 180));
    assert(near(bearing_deg(90, 0, 100), 0));
    assert(near(bearing_deg(350, 100, 10), 15.71, 0.01));   // across north
    assert(near(bearing_deg(10, 100, -10), -15.71, 0.01));
    assert(near(bearing_deg(-90, 0, -100), 0));             // a negative yaw too
    assert(in_front(0) && in_front(45) && in_front(-45) && !in_front(45.1) && !in_front(-120));

    // The old `!spawn` put creatures at the character's +X whatever it
    // faced: facing +Y (yaw 90), that is 90 degrees to its left, out of
    // every forward hurt box. The arc is ahead of where it looks.
    const double old_x = 0 + 500.0, old_y = 0;
    assert(!in_front(bearing_deg(90, old_x, old_y)));
    const auto one = aoc::net::arc_ahead(0, 0, 90, 500, 1, 200);
    assert(one.size() == 1 && near(one[0].x, 0) && near(one[0].y, 500));
    assert(near(bearing_deg(90, one[0].x, one[0].y), 0));
    assert(near(one[0].yaw_deg, 270));   // facing back at the character
    const auto three = aoc::net::arc_ahead(1000, 2000, 30, 500, 3, 200);
    assert(three.size() == 3);
    for (const auto& spot : three) {
        const double dx = spot.x - 1000, dy = spot.y - 2000;
        assert(near(std::hypot(dx, dy), 500));                   // on the arc
        assert(in_front(bearing_deg(30, dx, dy)));               // ahead
        assert(near(bearing_deg(spot.yaw_deg, -dx, -dy), 0));    // facing the character
    }
    // 200 cm of arc apart: a chord of 2 x 500 x sin(0.2 rad) = 198.67 cm.
    assert(near(std::hypot(three[1].x - three[0].x, three[1].y - three[0].y), 198.67, 0.01));
    assert(bearing_deg(30, three[0].x - 1000, three[0].y - 2000) < 0);   // first on the left
    assert(aoc::net::arc_ahead(0, 0, 0, 500, 0, 200).empty());
    // `!spawn at`: the arc through a point, its middle place on the point.
    const auto at = aoc::net::arc_through(100, 100, 100, 1100, 3, 200);
    assert(at.size() == 3 && near(at[1].x, 100) && near(at[1].y, 1100) && near(at[1].yaw_deg, 270));
    const auto under = aoc::net::arc_through(5, 5, 5, 5, 2, 200);
    assert(under.size() == 2 && near(under[0].x, 5) && near(under[1].y, 5));

    // The line: fixed keys in a fixed order, nearest first, radius applied.
    Recorder sink;
    const auto line = aoc::net::world_line(1790000000.5, *sink.me, sink.around, 3000);
    assert(line.rfind("[World] {\"t\":1790000000.5,\"radius\":30.0,\"char\":{\"name\":\"Muffzz\",\"x\":0.0", 0) == 0);
    const auto parsed = nlohmann::json::parse(line.substr(8));
    assert(parsed["char"]["yaw"] == 90.0 && parsed["char"]["pitch"] == -10.0 && parsed["char"]["hp"] == 900);
    assert(parsed["char"]["target"].is_null());
    const auto& near_list = parsed["near"];
    assert(near_list.size() == 3);                               // "far" is outside 30 m
    assert(near_list[0]["name"] == "gm-3" && near_list[0]["dist"] == 2.0 && near_list[0]["bearing"] == 180.0);
    assert(near_list[0]["in_front"] == false && near_list[0]["state"] == "dead");
    assert(near_list[1]["name"] == "gm-2" && near_list[1]["bearing"] == -90.0);
    assert(near_list[2]["id"] == "0x100" && near_list[2]["class"] == "Goblin" && near_list[2]["dist"] == 5.0);
    assert(near_list[2]["bearing"] == 0.0 && near_list[2]["in_front"] == true && near_list[2]["hp"] == 800);
    for (const auto& one_seen : near_list) {
        int keys = 0;
        for (const char* key : {"id", "name", "class", "x", "y", "z", "dist", "bearing", "in_front", "hp", "state",
                                "hp_max", "side", "bot", "party", "effects"})
            keys += one_seen.contains(key);
        assert(keys == 16 && one_seen.size() == 16);
    }

    aoc::net::WorldView view(sink);
    // !where: one line in the log, the nearest three in chat.
    view.where("keith", {});
    assert(sink.lines.size() == 1 && sink.lines[0].rfind("[World] ", 0) == 0);
    assert(sink.replies.back().find("3 within 30 m") != std::string::npos);
    assert(sink.replies.back().find("gm-1 5.0 m, straight ahead") != std::string::npos);
    view.where("keith", {"1000"});
    assert(nlohmann::json::parse(sink.lines.back().substr(8))["near"].size() == 4);   // capped at 200 m, which "far" is inside
    assert(nlohmann::json::parse(sink.lines.back().substr(8))["radius"] == 200.0);
    view.where("keith", {"lots"});
    assert(sink.replies.back().rfind("Usage", 0) == 0);
    for (const char* bad : {"nan", "inf", "-inf", "1e30", "1e18"}) {
        const auto lines = sink.lines.size();
        view.where("keith", {bad});
        assert(sink.lines.size() == lines && sink.replies.back().find(bad) != std::string::npos);
    }

    // !worldfeed: a line every 1/hz s, at most 4 Hz, off on request and on logout.
    const auto t0 = aoc::net::WorldView::Clock::now();
    sink.lines.clear();
    view.feed("keith", {"on", "10"}, t0);
    assert(sink.replies.back().find("4 times a second") != std::string::npos);
    view.tick(t0);
    view.tick(t0 + std::chrono::milliseconds(100));   // not yet
    view.tick(t0 + std::chrono::milliseconds(250));
    assert(sink.lines.size() == 2);
    view.feed("keith", {"off"}, t0);
    view.tick(t0 + std::chrono::seconds(5));
    assert(sink.lines.size() == 2);
    for (const char* bad : {"nan", "inf", "-inf", "1e30", "1e18"}) {
        view.feed("keith", {"on", bad}, t0);
        assert(sink.replies.back().find(bad) != std::string::npos);
    }
    // A rate so small that 1/hz leaves the clock's range is the slowest rate, not a negative interval that fires on every tick.
    view.feed("keith", {"on", "0.000000000000000001"}, t0);
    assert(sink.replies.back().find("0.01 times a second") != std::string::npos);
    view.tick(t0);
    view.tick(t0 + std::chrono::seconds(1));
    assert(sink.lines.size() == 3);   // the first line, and no second one within a second
    view.feed("keith", {"off"}, t0);
    sink.lines.resize(2);   // the count the lines below go on from
    view.feed("keith", {"on"}, t0);
    view.forget("keith");
    view.tick(t0 + std::chrono::seconds(6));
    assert(sink.lines.size() == 2);
    view.feed("keith", {"sideways"}, t0);
    assert(sink.replies.back().rfind("Usage", 0) == 0);

    // !face: selects, logs the bearing, and, with the switch off, does not turn.
    sink.lines.clear();
    view.face("keith", {"nearest"}, t0);              // gm-3 is nearer but dead
    assert(sink.selections.back() == 0x200);
    assert(sink.lines.back().find("[Face] Muffzz -> gm-2 0x200 dist=3.0m bearing=-90.0 in_front=false") == 0);
    assert(sink.replies.back().find("90 deg to your left") != std::string::npos);
    assert(sink.replies.back().find("Turn yourself") != std::string::npos);
    assert(sink.turns.empty() && !view.turning("keith"));
    view.face("keith", {"0x100"}, t0);
    assert(sink.selections.back() == 0x100);
    view.face("keith", {"wolf"}, t0);
    assert(sink.selections.back() == 0x400);
    view.face("keith", {"dragon"}, t0);
    assert(sink.replies.back().find("Nothing called") == 0);
    // A miss is in the log too: Bard final check 2's `!face Buddy` (its bot
    // gone under a setup's `!bot removeall`) left no line to say why.
    assert(sink.lines.back() == "[Face] Muffzz -> nothing called \"dragon\" within 200 m");
    // A bot's body answers to the bot's own name as well as its placement id:
    // `!face Buddy` after `!bot spawn Bard 25 friend front 4 Buddy` selected
    // nothing, and Gambit's requirement then had no target to read (Bard pass
    // final check, 2026-09-27).
    view.face("keith", {"Buddy"}, t0);
    assert(sink.replies.back().find("Nothing called") == 0);
    sink.around[0].bot = "Buddy";
    const auto chosen = sink.selections.size();
    view.face("keith", {"buddy"}, t0);
    assert(sink.selections.size() == chosen + 1 && sink.selections.back() == 0x100);
    view.face("keith", {"gm-1"}, t0);
    assert(sink.selections.back() == 0x100);

    // !face turn on: the turn goes out at the target's yaw, and the next
    // move's yaw says whether it took.
    view.face("keith", {"turn", "sideways"}, t0);
    assert(sink.replies.back().rfind("Usage", 0) == 0 && !view.turning("keith"));
    view.face("keith", {"turn", "on"}, t0);
    assert(view.turning("keith"));
    sink.lines.clear();
    view.face("keith", {"gm-2"}, t0);                 // at (300, 0), facing yaw 90: 90 to the left, yaw 0
    assert(sink.turns.size() == 1 && near(sink.turns.back(), 0.0));
    assert(sink.lines.back() == "[Face] Muffzz turn sent: yaw=0.0 (was 90.0) SetPlayerAndCameraRotation");
    // No move since the send (the yaw is 0.4 s old at 0.1 s): nothing yet.
    view.tick(t0 + std::chrono::milliseconds(100));
    assert(sink.lines.size() == 2);
    // A move after it, turned: ok.
    sink.me->yaw = 358.0;
    sink.me->yaw_age_s = 0.05;
    view.tick(t0 + std::chrono::milliseconds(200));
    assert(sink.lines.back() == "[Face] Muffzz turned: yaw=358.0 wanted=0.0 off=2.0 ok=true");
    view.tick(t0 + std::chrono::seconds(5));
    assert(sink.lines.size() == 3);                   // said once
    // A turn the client never took: written down as not seen after the wait.
    sink.me->yaw = 90.0;
    sink.me->yaw_age_s = 10.0;
    view.face("keith", {"gm-1"}, t0);                 // straight ahead: yaw 90 again
    view.face("keith", {"gm-2"}, t0);                 // the newest turn replaces it
    view.tick(t0 + std::chrono::seconds(1));
    assert(sink.lines.back().find("turn sent: yaw=0.0") != std::string::npos);
    view.tick(t0 + aoc::net::WorldView::kTurnWait);
    assert(sink.lines.back() == "[Face] Muffzz turn not seen: yaw=90.0 wanted=0.0 after 3.0s ok=false");
    // No pawn: said, nothing waited for.
    sink.pawn = false;
    view.face("keith", {"gm-2"}, t0);
    assert(sink.lines.back().find("not sent") != std::string::npos);
    assert(sink.replies.back().find("could not be sent") != std::string::npos);
    sink.pawn = true;
    view.face("keith", {"turn", "off"}, t0);
    assert(!view.turning("keith"));
    view.face("keith", {"turn", "on"}, t0);
    view.forget("keith");
    assert(!view.turning("keith"));
    sink.me = aoc::net::WorldCharacter{"Muffzz", 0, 0, 100, 90, -10.0, 0.4, 900, {}};

    // [State]: what the next use is judged against, in a fixed order, and
    // the same object inside every [World] line.
    {
        aoc::net::WorldState state;
        state.name = "Muffzz";
        state.hp = {900, 1450};
        state.mana = {40, 1200};
        state.stamina = {100, 100};
        state.resources["Bard_Resonance"] = 3;
        state.cooldowns.push_back({"Bard_Saga", 71.24, 0, 1});
        state.effects.push_back({"Bard_Note_Tragedy", 2, 12.46, "Muffzz"});
        state.effects.push_back({"Bard_Pep", 1, std::nullopt, "Muffzz"});
        state.casting = aoc::net::WorldState::Casting{"Bard_Music_Epic", 900003, 1.25};
        state.god = true;
        const auto line = aoc::net::state_line(1790000000.5, state);
        assert(line.rfind("[State] {\"t\":1790000000.5,\"char\":\"Muffzz\",\"hp\":900.0,\"hp_max\":1450.0,"
                          "\"mana\":40.0,\"mana_max\":1200.0,\"stamina\":100.0,\"stamina_max\":100.0,"
                          "\"resources\":{\"Bard_Resonance\":3.0},\"cooldowns\":[{\"ability\":\"Bard_Saga\","
                          "\"remaining_s\":71.2,\"charges\":0,\"max_charges\":1}],", 0) == 0);
        const auto parsed = nlohmann::json::parse(line.substr(8));
        assert(parsed["effects"][0]["stacks"] == 2 && parsed["effects"][0]["remaining_s"] == 12.5);
        assert(parsed["effects"][1]["remaining_s"].is_null());
        assert(parsed["casting"]["use"] == 900003 && parsed["casting"]["elapsed_s"] == 1.3);
        assert(parsed["dead"] == false && parsed["god"] == true);
        state.casting.reset();
        assert(nlohmann::json::parse(aoc::net::state_line(1, state).substr(8))["casting"].is_null());
        // !state and the [World] line carry it; nothing when there is no character.
        sink.me = aoc::net::WorldCharacter{"Muffzz", 0, 0, 100, 90, -10.0, 0.4, 900, {}};
        sink.now = state;
        sink.lines.clear();
        view.state("keith");
        assert(sink.lines.back().rfind("[State] ", 0) == 0);
        assert(sink.replies.back().find("HP 900/1450, Mana 40/1200") == 0);
        view.where("keith", {});
        assert(nlohmann::json::parse(sink.lines.back().substr(8))["state"]["cooldowns"][0]["ability"] == "Bard_Saga");
        sink.now.reset();
        view.state("keith");
        assert(sink.replies.back().find("no character") != std::string::npos);
        view.where("keith", {});
        assert(nlohmann::json::parse(sink.lines.back().substr(8))["state"].is_null());
    }

    // [State]'s effects: a row per name, and an entry's own stacks count. The
    // bot pass of 2026-11-02 read General_Drowning_Stacks at 1 with 4 on it.
    {
        std::vector<aoc::net::WorldState::Effect> effects;
        aoc::net::add_effect(effects, {"General_Drowning_Stacks", 4, 5.0, "Bot"});
        assert(effects.size() == 1 && effects[0].stacks == 4);
        aoc::net::add_effect(effects, {"General_Drowning_Stacks", 2, 9.0, "Bot"});
        assert(effects.size() == 1 && effects[0].stacks == 6 && effects[0].remaining_s == 9.0);
        aoc::net::add_effect(effects, {"General_Drowning_Stacks", 1, 1.0, "Bot"});
        assert(effects[0].stacks == 7 && effects[0].remaining_s == 9.0);
        aoc::net::add_effect(effects, {"Bard_Pep", 1, std::nullopt, "Bot"});
        assert(effects.size() == 2 && !effects[1].remaining_s);
        aoc::net::add_effect(effects, {"Bard_Pep", 1, 3.0, "Bot"});
        assert(effects.size() == 2 && effects[1].stacks == 2 && effects[1].remaining_s == 3.0);

        // GameServer needs a database, so the one call it makes is pinned.
        const auto source = source_pins::read_source(std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server/game_server.cpp");
        const auto state = source_pins::between(source, "GameServer::WorldRelay::state(const std::string& client_key)", "\n}\n",
                                                "WorldRelay::state folds through add_effect");
        source_pins::pin(source_pins::has(state, "aoc::net::add_effect(out.effects, {effect.name, effect.stacks, left, effect.instigator})"),
                         "!state hands each entry's own stacks to add_effect");
    }

    // No character placed: said, and no line.
    sink.me.reset();
    sink.lines.clear();
    view.where("keith", {});
    view.feed("keith", {"on"}, t0);
    view.tick(t0);
    assert(sink.lines.empty());

    std::cout << "world view: bearing, in-front, the arc ahead, the [World] line, !where, !worldfeed and !face\n";
    return 0;
}
