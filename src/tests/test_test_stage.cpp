// A clean stage between test items (net/test_stage.h): `!reset` says in one
// [Console] line what it changed, `!clear [radius]` takes out this
// character's spawns (bots with their bodies) and ends its zones, `!arena`
// goes to the spot `!arena set` kept and clears it. Against a recording
// sink, no server; GameServer's own sink is pinned in its source.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/test_stage.h"

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

std::string_view between(std::string_view source, std::string_view first, std::string_view last) {
    const auto begin = source.find(first);
    assert(begin != std::string_view::npos);
    const auto end = source.find(last, begin);
    assert(end != std::string_view::npos);
    return source.substr(begin, end - begin);
}

struct Recorder final : aoc::net::ITestStageSink {
    std::optional<aoc::net::ResetDone> done;
    std::vector<std::string> cooling;  // abilities on cooldown, handed over by cooldowns_back
    std::vector<std::string> on_end;   // what `reset` taking the effects off puts on cooldown
    std::vector<aoc::net::StageSpawn> spawns;
    std::vector<std::string> removed, replies, lines;
    std::optional<aoc::net::StagePoint> here;
    std::vector<aoc::net::StagePoint> teleports;
    size_t zones = 0;
    int zone_calls = 0;

    std::optional<aoc::net::ResetDone> reset(const std::string&) override {
        if (done) cooling.insert(cooling.end(), on_end.begin(), on_end.end());
        return done;
    }
    std::vector<std::string> cooldowns_back(const std::string&) override { return std::exchange(cooling, {}); }
    std::vector<aoc::net::StageSpawn> spawned(const std::string&) override { return spawns; }
    bool remove_spawn(const std::string&, const aoc::net::StageSpawn& spawn) override {
        removed.push_back(spawn.id);
        return true;
    }
    size_t end_zones(const std::string&) override {
        ++zone_calls;
        return zones;
    }
    std::optional<aoc::net::StagePoint> position(const std::string&) override { return here; }
    std::optional<std::string> teleport(const std::string&, const aoc::net::StagePoint& to) override {
        teleports.push_back(to);
        return std::nullopt;
    }
    void reply(const std::string&, const std::string& text) override { replies.push_back(text); }
    void log(const std::string& line) override { lines.push_back(line); }
};

}  // namespace

int main() {
    const auto arena_file = std::filesystem::temp_directory_path() / "aoc_test_test_stage_arena.json";
    std::filesystem::remove(arena_file);

    // !reset: one line with every change, and a short answer.
    {
        Recorder sink;
        aoc::net::TestStage stage(sink, arena_file);
        stage.reset("k", "Muffzz", {});
        assert(sink.lines.empty() && sink.replies == std::vector<std::string>{"The server has no character for you yet"});

        sink.replies.clear();
        aoc::net::ResetDone done;
        done.name = "Muffzz";
        done.revived = true;
        done.pools = {"Health 0->1119", "Mana 20->900"};
        sink.cooling = {"Bard_Dance_Maddening"};
        done.effects = {"Status_Shaken", "Bard_Music_Epic_Buff"};
        done.passives_kept = 3;
        sink.done = done;
        stage.reset("k", "Muffzz", {});
        assert(sink.lines.size() == 1);
        assert(sink.lines[0] ==
               "[Console] !reset Muffzz: revived; pools Health 0->1119, Mana 20->900; 1 cooldowns reset "
               "(Bard_Dance_Maddening); 2 effects removed (Status_Shaken, Bard_Music_Epic_Buff); 3 passives kept");
        assert(sink.replies.back() ==
               "Revived; full health, mana and stamina, 1 cooldowns back, 2 effects off, 3 passives kept");

        // Nothing to do still says so, and a word after it is refused.
        aoc::net::ResetDone idle;
        idle.name = "Muffzz";
        assert(aoc::net::reset_line(idle) ==
               "[Console] !reset Muffzz: pools already full; no cooldowns; no effects removed; 0 passives kept");
        stage.reset("k", "Muffzz", {"all"});
        assert(sink.lines.size() == 1 && sink.replies.back() == "Usage: !reset (no words after it)");
    }

    // An effect `reset` takes off can put a cooldown on: a Fighter Form's end
    // puts its ExpireCooldown on the Form's button (game_server_abilities.inl).
    // The cooldowns come back after the effects came off, so `!reset` leaves
    // no button cooling, a Form's included.
    {
        Recorder sink;
        aoc::net::ResetDone done;
        done.name = "Formbot";
        done.effects = {"Fighter_FormOfCelerity"};
        sink.done = done;
        sink.on_end = {"Fighter_FormOfCelerity"};
        aoc::net::TestStage stage(sink, arena_file);
        stage.reset("k", "Formbot", {});
        assert(sink.cooling.empty());
        assert(sink.lines.back() == "[Console] !reset Formbot: pools already full; 1 cooldowns reset "
                                    "(Fighter_FormOfCelerity); 1 effects removed (Fighter_FormOfCelerity); 0 passives kept");
        assert(sink.replies.back() == "Full health, mana and stamina, 1 cooldowns back, 1 effects off, 0 passives kept");

        // GameServer's sink keeps to it (game_server.cpp): its reset takes the
        // effects off and puts no cooldown back; only cooldowns_back does. The
        // server needs a database, so the source is read (AOC_REPO_ROOT, as
        // test_class_pass_pins does).
        const auto server = read_source(std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server/game_server.cpp");
        const auto relay_reset =
            between(server, "GameServer::TestStageRelay::reset(", "GameServer::TestStageRelay::cooldowns_back(");
        assert(relay_reset.find("take_off(") != std::string_view::npos);
        assert(relay_reset.find("reset_cooldown(") == std::string_view::npos);
        const auto relay_back =
            between(server, "GameServer::TestStageRelay::cooldowns_back(", "GameServer::TestStageRelay::spawned(");
        assert(relay_back.find("reset_cooldown(") != std::string_view::npos);
    }

    // !clear: every spawn, bots named apart, zones ended; with a radius only
    // what stands inside it.
    {
        Recorder sink;
        sink.spawns = {{"gm-1", "Goblin_LanguidGoblin", false, 500},
                       {"gm-2", "Buddy", true, 300},
                       {"gm-3", "dummy", false, 4000}};
        sink.zones = 2;
        aoc::net::TestStage stage(sink, arena_file);
        stage.clear("k", "Muffzz", {});
        assert((sink.removed == std::vector<std::string>{"gm-1", "gm-2", "gm-3"}));
        assert(sink.lines.back() == "[Console] !clear Muffzz: 2 creatures (gm-1 Goblin_LanguidGoblin, gm-3 dummy), "
                                    "1 bots (gm-2 Buddy), 2 zones ended");
        assert(sink.replies.back() == "Cleared 2 creatures, 1 bots and 2 zones");

        sink.removed.clear();
        stage.clear("k", "Muffzz", {"10"});
        assert((sink.removed == std::vector<std::string>{"gm-1", "gm-2"}));
        assert(sink.lines.back() == "[Console] !clear Muffzz within 10 m: 1 creatures (gm-1 Goblin_LanguidGoblin), "
                                    "1 bots (gm-2 Buddy), 2 zones ended; 1 spawns further out left");
        assert(sink.replies.back() == "Cleared 1 creatures, 1 bots and 2 zones; 1 further out than 10 m left");

        // A radius that is not one positive number clears nothing.
        sink.removed.clear();
        const auto calls = sink.zone_calls;
        for (const auto& bad : std::vector<std::vector<std::string>>{{"-5"}, {"ten"}, {"0"}, {"5", "6"}}) {
            stage.clear("k", "Muffzz", bad);
            assert(sink.removed.empty() && sink.zone_calls == calls);
            assert(sink.replies.back() == "Usage: !clear [radius in metres]");
        }
    }

    // !arena: none until set; set from where the character stands or from a
    // point; going there teleports, then clears.
    {
        Recorder sink;
        aoc::net::TestStage stage(sink, arena_file);
        stage.arena("k", "Muffzz", {});
        assert(sink.teleports.empty() && sink.lines.empty());
        assert(sink.replies.back() == "No arena yet: stand on a flat spot and say !arena set");

        stage.arena("k", "Muffzz", {"set"});
        assert(sink.replies.back() == "The server does not know where you are standing yet");
        sink.here = aoc::net::StagePoint{-1269199, -449550, 5980, 90};
        stage.arena("k", "Muffzz", {"set"});
        assert(sink.lines.back() == "[Console] !arena Muffzz: set to (-1269199, -449550, 5980) yaw 90");

        // Kept in the file: another TestStage (a restart) finds it.
        Recorder other;
        other.spawns = {{"gm-4", "Goblin_LanguidGoblin", false, 100}};
        aoc::net::TestStage restarted(other, arena_file);
        restarted.arena("k", "Muffzz", {});
        assert(other.teleports.size() == 1 && other.teleports[0].x == -1269199 && other.teleports[0].yaw == 90);
        assert(other.lines.size() == 2);
        assert(other.lines[0] == "[Console] !arena Muffzz: to (-1269199, -449550, 5980) yaw 90, then !clear");
        assert(other.lines[1].rfind("[Console] !clear Muffzz: 1 creatures (gm-4", 0) == 0);
        assert(other.removed == std::vector<std::string>{"gm-4"});

        stage.arena("k", "Muffzz", {"set", "1", "2", "3"});
        assert(stage.arena_point() && stage.arena_point()->z == 3 && stage.arena_point()->yaw == 0);
        stage.arena("k", "Muffzz", {"set", "1", "two", "3"});
        assert(sink.replies.back() == "Not a number: two" && stage.arena_point()->y == 2);
        for (const char* bad : {"nan", "inf", "-inf", "1e30", "1e18", "1000000000000000000"}) {
            stage.arena("k", "Muffzz", {"set", "1", "2", bad});
            assert(sink.replies.back().find(bad) != std::string::npos);
            assert(stage.arena_point() && stage.arena_point()->z == 3);
        }
        stage.arena("k", "Muffzz", {"set", "1", "2", "3", "nan"});
        assert(sink.replies.back() == "Not a number: nan" && stage.arena_point()->z == 3);
        stage.arena("k", "Muffzz", {"go"});
        assert(sink.replies.back() == "Usage: !arena | !arena set [x y z [yaw]]");
    }

    // A refused first set never creates a JSON null coordinate.
    std::filesystem::remove(arena_file);
    {
        Recorder sink;
        aoc::net::TestStage stage(sink, arena_file);
        stage.arena("k", "Muffzz", {"set", "1", "2", "nan"});
        assert(sink.replies.back() == "Not a number: nan");
        assert(!std::filesystem::exists(arena_file));
    }

    // A destination directory refuses the rename after the temporary was written.
    std::filesystem::create_directory(arena_file);
    {
        Recorder sink;
        aoc::net::TestStage stage(sink, arena_file);
        stage.arena("k", "Muffzz", {"set", "1", "2", "3"});
        assert(sink.replies.back() == "Could not write " + arena_file.string());
        assert(!std::filesystem::exists(arena_file.string() + ".tmp"));
    }
    std::filesystem::remove(arena_file);
    std::cout << "test_test_stage: all passed\n";
    return 0;
}
