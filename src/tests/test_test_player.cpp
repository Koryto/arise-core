// A GM character with no client behind it (net/test_player.h): the identity
// `!bot login` builds, the spot it stands at and its precedence, the
// loadout file it runs after standing up, the refusals, and the upkeep
// clock -- against a recording sink, no server. `has_socket`
// (net/connection/client_state.h) is pinned here too: the one thing a bot's
// connection is recognised by at the socket boundary
// (game_server_receive.inl, `send_to_client_impl`).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/test_player.h"
#include "net/connection/client_state.h"
#include "source_pins.h"

#include <nlohmann/json.hpp>

#include <cassert>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <stdexcept>
#include <optional>
#include <string>
#include <vector>

namespace {

struct Recorder final : aoc::net::ITestPlayerSink {
    std::vector<std::pair<aoc::net::TestPlayerIdentity, aoc::net::TestPlayerSpot>> logins;
    std::vector<std::string> ran_lines;
    std::vector<std::string> ran_keys, logged_out, upkept;   // which bot's key each call carried
    int logouts = 0;
    int upkeeps = 0;
    bool refuse_login = false;  // the server's hold refused: the same name's transfer is still unresolved
    std::optional<aoc::net::TestPlayerSpot> arena_spot;
    std::map<std::string, aoc::net::TestPlayerSpot> positions;
    std::function<std::optional<double>(double, double)> ground_at;
    std::vector<std::string> replies, lines;

    void login(const aoc::net::TestPlayerIdentity& identity, const aoc::net::TestPlayerSpot& where) override {
        if (refuse_login) throw std::logic_error("inventory writes are blocked");
        logins.emplace_back(identity, where);
    }
    std::vector<std::pair<std::string, aoc::net::TestPlayerSpot>> stored_logins;
    std::string stored_refusal;   // non-empty: login_stored refuses with it
    std::optional<aoc::net::TestPlayerIdentity> login_stored(const std::string& name, const aoc::net::TestPlayerSpot& where,
                                                             std::string& refusal) override {
        stored_logins.emplace_back(name, where);
        if (!stored_refusal.empty()) { refusal = stored_refusal; return std::nullopt; }
        aoc::net::TestPlayerIdentity identity;
        identity.id = "00000000000000000000000000000001";
        identity.name = name;
        identity.class_name = "Fighter";
        identity.level = 12;
        return identity;
    }
    std::vector<std::string> run_line(const std::string& client_key, const std::string& line) override {
        ran_lines.push_back(line);
        ran_keys.push_back(client_key);
        return {"ran " + line};
    }
    void logout(const std::string& client_key) override { ++logouts; logged_out.push_back(client_key); }
    void upkeep(const std::string& client_key) override { ++upkeeps; upkept.push_back(client_key); }
    std::optional<aoc::net::TestPlayerSpot> arena() override { return arena_spot; }
    std::optional<aoc::net::TestPlayerSpot> position_of(const std::string& client_key) override {
        const auto it = positions.find(client_key);
        return it == positions.end() ? std::nullopt : std::optional<aoc::net::TestPlayerSpot>(it->second);
    }
    std::optional<double> ground(double x, double y) override {
        return ground_at ? ground_at(x, y) : std::nullopt;
    }
    std::optional<std::string> name_of(const std::string& client_key) override {
        const auto it = names.find(client_key);
        return it == names.end() ? std::nullopt : std::optional<std::string>(it->second);
    }
    void reply(const std::string&, const std::string& text) override { replies.push_back(text); }
    void log(const std::string& line) override { lines.push_back(line); }
    std::map<std::string, std::string> names;   // connection -> its character
};

/// What the bots ask beyond a login, recorded: every order as asked, a status row as set.
struct StubBotSink final : aoc::net::IBotSink {
    std::vector<nlohmann::json> orders;
    nlohmann::json next_order_result = {{"id", "o1"}, {"accepted", true}, {"summary", "ok"}};
    nlohmann::json next_status = nlohmann::json::object();
    std::vector<std::string> status_asked_for;

    std::vector<std::string> seen(const std::string&, size_t) override { return {}; }
    bool watch(const std::string&, bool) override { return true; }
    std::vector<std::string> streamed;   // the keys `stream` was asked for
    bool stream(const std::string& client_key) override { streamed.push_back(client_key); return true; }
    void check_invariants() override {}
    std::string invariants_summary() override { return {}; }
    std::optional<aoc::net::BotSense> sense(const std::string&, const std::string&) override { return std::nullopt; }
    bool step_toward(const std::string&, double, double, double) override { return false; }
    nlohmann::json order(const nlohmann::json& asked) override {
        orders.push_back(asked);
        return next_order_result;
    }
    nlohmann::json status(const std::string& name) override {
        status_asked_for.push_back(name);
        return next_status;
    }
};

bool is_hex32(const std::string& s) {
    if (s.size() != 32) return false;
    for (const char c : s)
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    return true;
}

void write_loadout(const std::filesystem::path& file, const std::string& body) {
    std::ofstream out(file, std::ios::trunc);
    out << body;
}

}  // namespace

int main() {
    const auto loadout = std::filesystem::temp_directory_path() / "aoc_test_test_player_loadout.json";
    std::filesystem::remove(loadout);

    // The identity: canonical class, the level asked, always a game master,
    // and a 32-hex id -- stable for the same name.
    {
        Recorder sink;
        aoc::net::TestPlayer player(sink, loadout);
        player.command("gm1", {"login", "mage", "30", "NightBot", "at", "100", "200", "300", "45"});
        assert(sink.logins.size() == 1);
        const auto& [identity, where] = sink.logins[0];
        assert(identity.class_name == "Mage");  // canonical spelling, not the lower-case typed
        assert(identity.level == 30);
        assert(identity.game_master);
        assert(identity.name == "NightBot");
        assert(is_hex32(identity.id));
        assert(where.x == 100 && where.y == 200 && where.z == 300 && where.yaw == 45);

        // A name is optional; the class names it when none is given.
        Recorder second;
        aoc::net::TestPlayer other(second, loadout);
        other.command("gm1", {"login", "Cleric", "10", "at", "1", "2", "3"});
        assert(second.logins.size() == 1 && second.logins[0].first.name == "ClericBot");
        assert(!second.logins[0].second.yaw);  // no fourth number given
    }

    // Spot precedence: the `at` words first, then beside the GM who typed it, then the arena (a server request,
    // or `at arena`); refused with none.
    {
        Recorder sink;
        aoc::net::TestPlayer player(sink, loadout);
        player.command("gm1", {"login", "Tank", "5"});
        assert(sink.logins.empty());
        assert(sink.replies.back().rfind("No spot", 0) == 0);

        sink.arena_spot = aoc::net::TestPlayerSpot{10, 20, 30, std::nullopt};
        sink.positions["gm1"] = aoc::net::TestPlayerSpot{1, 2, 3, 0};
        player.command("gm1", {"login", "Tank", "5"});
        assert(sink.logins.size() == 1);
        const auto& first = sink.logins[0].second;   // beside the GM (yaw 0 = +x), facing them, not at the arena
        assert(std::abs(first.x - (1 + aoc::net::TestPlayer::kInFrontCm)) < 1e-6 && std::abs(first.y - 2) < 1e-6);
        assert(first.z == 3 && first.yaw && std::abs(*first.yaw - 180) < 1e-6);

        player.command("gm1", {"logout"});
        player.command("gm1", {"login", "Tank", "5", "at", "arena"});   // asked for by name
        assert(sink.logins.size() == 2 && sink.logins[1].second.x == 10);

        player.command("gm1", {"logout"});
        player.command("", {"login", "Tank", "5"});   // a server request has no one to stand beside
        assert(sink.logins.size() == 3 && sink.logins[2].second.x == 10);

        player.command("gm1", {"logout"});
        sink.arena_spot.reset();
        player.command("gm1", {"login", "Tank", "5", "at", "arena"});
        assert(sink.logins.size() == 3 && sink.replies.back().rfind("No arena", 0) == 0);

        sink.positions.clear();
        player.command("gm1", {"login", "Tank", "5"});
        assert(sink.logins.size() == 3);  // still none: refused
        assert(sink.replies.back().rfind("No spot", 0) == 0);

        // Beside the GM it keeps the GM's height above the landscape: 3 m on, the ground rose 40 cm.
        sink.positions["gm1"] = aoc::net::TestPlayerSpot{0, 0, 1090, 0};
        sink.ground_at = [](double x, double) { return std::optional<double>(1000 + x * 40.0 / aoc::net::TestPlayer::kInFrontCm); };
        player.command("gm1", {"login", "Tank", "5"});
        assert(sink.logins.size() == 4 && std::abs(sink.logins[3].second.z - 1130) < 1e-6);
        player.command("gm1", {"logout"});
        sink.ground_at = nullptr;
        sink.logins.pop_back();

        // `at` wins over both when given.
        sink.arena_spot = aoc::net::TestPlayerSpot{10, 20, 30, std::nullopt};
        sink.positions["gm1"] = aoc::net::TestPlayerSpot{1, 2, 3, 9};
        player.command("gm1", {"login", "Tank", "5", "at", "7", "8", "9"});
        assert(sink.logins.size() == 4 && sink.logins[3].second.x == 7);

        // `at me` wins over the arena too: 3 m in front of the GM (yaw 90 = +y), turned to face them.
        player.command("gm1", {"logout"});
        sink.positions["gm1"] = aoc::net::TestPlayerSpot{1, 2, 3, 90};
        player.command("gm1", {"login", "Tank", "5", "at", "me"});
        assert(sink.logins.size() == 5);
        const auto& beside = sink.logins[4].second;
        assert(std::abs(beside.x - 1) < 1e-6 && std::abs(beside.y - (2 + aoc::net::TestPlayer::kInFrontCm)) < 1e-6 && beside.z == 3);
        assert(beside.yaw && std::abs(*beside.yaw - 270) < 1e-6);
        player.command("gm1", {"logout"});
        player.command("", {"login", "Tank", "5", "at", "me"});   // a server request has no me
        assert(sink.logins.size() == 5 && sink.replies.back().rfind("at me needs you", 0) == 0);
    }

    // The loadout file: its entry for the class runs, in order, as the
    // bot's own key (`bot:<name>`), exactly as `run_gm_line` runs it for the bot's own connection.
    {
        write_loadout(loadout, R"({"Mage": ["!skill set Pyromania 1", "!grant Fireball 1"]})");
        Recorder sink;
        sink.arena_spot = aoc::net::TestPlayerSpot{0, 0, 0, std::nullopt};
        aoc::net::TestPlayer player(sink, loadout);
        player.command("gm1", {"login", "Mage", "1"});
        assert((sink.ran_lines == std::vector<std::string>{"!skill set Pyromania 1", "!grant Fireball 1"}));
        assert(sink.ran_keys.size() == 2 && sink.ran_keys[0] == "bot:MageBot" && sink.ran_keys[1] == "bot:MageBot");
        assert(sink.replies.back().find("2 loadout line(s) run") != std::string::npos);
        assert(sink.replies.back().find("No weapon is equipped") != std::string::npos);   // no !equip line

        // A kit that equips a weapon is not told it has none (Ann wears her Rusty Mace).
        write_loadout(loadout, R"({"Cleric": ["!equip 0x5429e57c5b940008", "!grant Cleric_Judgment 1"]})");
        player.command("gm1", {"login", "Cleric", "30", "Ann"});
        assert(sink.replies.back().find("2 loadout line(s) run") != std::string::npos);
        assert(sink.replies.back().find("No weapon is equipped") == std::string::npos);
    }

    // A missing file, and a class the file has no entry for, both still log
    // the bot in -- with an empty bar -- and the reply says so.
    {
        std::filesystem::remove(loadout);
        Recorder sink;
        sink.arena_spot = aoc::net::TestPlayerSpot{0, 0, 0, std::nullopt};
        aoc::net::TestPlayer player(sink, loadout);
        player.command("gm1", {"login", "Rogue", "1"});
        assert(sink.logins.size() == 1 && sink.ran_lines.empty());
        assert(sink.replies.back().find("no data/test_player.json entry for Rogue") != std::string::npos);

        write_loadout(loadout, R"({"Mage": ["!grant Fireball 1"]})");
        Recorder second;
        second.arena_spot = aoc::net::TestPlayerSpot{0, 0, 0, std::nullopt};
        aoc::net::TestPlayer other(second, loadout);
        other.command("gm1", {"login", "Rogue", "1"});
        assert(second.logins.size() == 1 && second.ran_lines.empty());
        assert(second.replies.back().find("no data/test_player.json entry for Rogue") != std::string::npos);
    }

    // Refusals: an unknown class, a level out of 1..kMostLevel, and a
    // second login of a name already standing.
    {
        Recorder sink;
        sink.arena_spot = aoc::net::TestPlayerSpot{0, 0, 0, std::nullopt};
        aoc::net::TestPlayer player(sink, loadout);
        player.command("gm1", {"login", "Wizard", "1"});
        assert(sink.logins.empty() && sink.replies.back().rfind("No class", 0) == 0);

        for (const std::string& bad_level : {"0", "51", "abc", "nan", "inf"}) {
            player.command("gm1", {"login", "Mage", bad_level});
            assert(sink.logins.empty());
        }
        // A place that is not finite, or is outside the world
        // (`valid_character_position`'s own bound), is no place to stand.
        for (const std::string& bad_axis : {"nan", "inf", "-inf", "1e30", "1e18", "1000000000000000000"}) {
            player.command("gm1", {"login", "Mage", "10", "at", bad_axis, "0", "0"});
            assert(sink.logins.empty());
            assert(sink.replies.back().find(bad_axis) != std::string::npos);
        }
        player.command("gm1", {"login", "Mage", "10"});
        assert(sink.logins.size() == 1);
        player.command("gm1", {"login", "Mage", "20"});
        assert(sink.logins.size() == 1);  // refused: a bot called MageBot is standing
        assert(sink.replies.back().find("already called MageBot") != std::string::npos);
        player.command("gm1", {"login", "Cleric", "10"});
        assert(sink.logins.size() == 2);  // a different name is a second bot

        // The bot cannot log itself out (an inbox request by its
        // character_name, or a loadout line): whoever runs its line still
        // holds the record `logout` would erase. Nor can either bot log the other out.
        player.command(aoc::net::test_player_key("MageBot"), {"logout"});
        assert(sink.logouts == 0);
        assert(sink.replies.back().find("cannot log itself") != std::string::npos);
        player.command(aoc::net::test_player_key("ClericBot"), {"logout", "MageBot"});
        assert(sink.logouts == 0);
        player.command(aoc::net::test_player_key("MageBot"), {"login", "Rogue", "10"});
        assert(sink.logins.size() == 2);
        player.command("gm1", {"logout", "nobody"});
        assert(sink.logouts == 0 && sink.replies.back().find("No player bot called nobody") != std::string::npos);
        player.command("gm1", {"logout"});  // a GM still can: no name takes every bot out
        assert(sink.logouts == 2);
    }

    // Several bots: each its own name, key, spot, upkeep, loadout and logout.
    {
        write_loadout(loadout, R"({"Mage": ["!grant Fireball 1"], "Tank": ["!grant Guard 1"]})");
        Recorder sink;
        sink.arena_spot = aoc::net::TestPlayerSpot{1000, 2000, 30, std::nullopt};
        aoc::net::TestPlayer player(sink, loadout);
        player.command("gm1", {"login", "Mage", "10", "Alpha"});
        player.command("gm1", {"login", "Tank", "10", "Beta"});
        player.command("gm1", {"login", "mage", "10", "alpha"});   // names compare without case
        assert(sink.logins.size() == 2);
        assert(sink.replies.back().find("already called alpha") != std::string::npos ||
               sink.replies.back().find("already called Alpha") != std::string::npos);
        // The default spot is shared, so the second stands one metre along x from the first.
        assert(sink.logins[0].second.x == 1000 && sink.logins[1].second.x == 1000 + aoc::net::TestPlayer::kSpacingCm);
        assert(sink.logins[1].second.y == 2000);
        // `at` is taken as given, however many are standing.
        player.command("gm1", {"login", "Ranger", "10", "Gamma", "at", "5", "6", "7"});
        assert(sink.logins.size() == 3 && sink.logins[2].second.x == 5);
        assert((sink.ran_keys == std::vector<std::string>{"bot:Alpha", "bot:Beta"}));

        player.command("gm1", {"list"});
        assert(sink.replies.back().find("Alpha: Mage level 10") != std::string::npos);
        assert(sink.replies.back().find("Beta: Tank level 10") != std::string::npos);
        assert(sink.replies.back().find("Gamma: Ranger level 10") != std::string::npos);

        // Every bot gets its own upkeep on each 200 ms pass.
        const auto t0 = std::chrono::steady_clock::now();
        player.tick(t0);
        assert((sink.upkept == std::vector<std::string>{"bot:Alpha", "bot:Beta", "bot:Gamma"}));
        player.tick(t0 + std::chrono::milliseconds(100));
        assert(sink.upkept.size() == 3);

        // One by name, leaving the rest; then a second name after it; the cap is checked at login.
        player.command("gm1", {"logout", "beta"});
        assert((sink.logged_out == std::vector<std::string>{"bot:Beta"}));
        player.tick(t0 + std::chrono::milliseconds(300));
        assert((sink.upkept.size() == 5 && sink.upkept[4] == "bot:Gamma"));
        player.command("gm1", {"logout", "all"});
        assert((sink.logged_out == std::vector<std::string>{"bot:Beta", "bot:Alpha", "bot:Gamma"}));

        for (size_t i = 0; i < aoc::net::TestPlayer::kMostBots; ++i)
            player.command("gm1", {"login", "Mage", "5", "Bot" + std::to_string(i)});
        assert(sink.logins.size() == 3 + aoc::net::TestPlayer::kMostBots);
        player.command("gm1", {"login", "Mage", "5", "OneTooMany"});
        assert(sink.logins.size() == 3 + aoc::net::TestPlayer::kMostBots);
        assert(sink.replies.back().find("At most 8 player bots") != std::string::npos);
    }

    // A bot that logs out leaves its place in the row for the next one; nobody stands inside a neighbour.
    {
        Recorder sink;
        sink.arena_spot = aoc::net::TestPlayerSpot{1000, 2000, 30, std::nullopt};
        aoc::net::TestPlayer player(sink, loadout);
        player.command("gm1", {"login", "Mage", "10", "A"});
        player.command("gm1", {"login", "Mage", "10", "B"});
        player.command("gm1", {"logout", "A"});
        player.command("gm1", {"login", "Mage", "10", "C"});
        assert(sink.logins.size() == 3 && sink.logins[2].second.x == 1000);
        player.command("gm1", {"login", "Mage", "10", "D"});
        assert(sink.logins[3].second.x == 1000 + 2 * aoc::net::TestPlayer::kSpacingCm);
    }

    // A refused login (the server's hold throws before it opens a client)
    // leaves no bot behind: nothing to log out, no upkeep, and the same name
    // logs in once the refusal clears.
    {
        Recorder sink;
        aoc::net::TestPlayer player(sink, loadout);
        sink.refuse_login = true;
        bool threw = false;
        try { player.command("gm1", {"login", "Mage", "10", "at", "1", "2", "3"}); } catch (const std::logic_error&) { threw = true; }
        assert(threw && sink.logins.empty() && sink.ran_lines.empty());
        player.command("gm1", {"logout"});
        assert(sink.logouts == 0);
        sink.refuse_login = false;
        player.command("gm1", {"login", "Mage", "10", "at", "1", "2", "3"});
        assert(sink.logins.size() == 1);
        player.command("gm1", {"logout"});
        assert(sink.logouts == 1);
    }

    // Upkeep runs every 200 ms while logged in, and not after logout.
    {
        Recorder sink;
        sink.arena_spot = aoc::net::TestPlayerSpot{0, 0, 0, std::nullopt};
        aoc::net::TestPlayer player(sink, loadout);
        const auto t0 = std::chrono::steady_clock::now();
        player.tick(t0);  // not logged in yet: nothing
        assert(sink.upkeeps == 0);

        player.command("gm1", {"login", "Mage", "1"});
        player.tick(t0);
        assert(sink.upkeeps == 1);
        player.tick(t0 + std::chrono::milliseconds(100));
        assert(sink.upkeeps == 1);  // too soon
        player.tick(t0 + std::chrono::milliseconds(200));
        assert(sink.upkeeps == 2);

        player.command("gm1", {"logout"});
        assert(sink.logouts == 1);
        player.tick(t0 + std::chrono::milliseconds(400));
        assert(sink.upkeeps == 2);  // nothing more: logged out
    }

    // login stored (develop's `!bot login stored`, kept through the multi-bot relay): the name and the spot reach
    // the sink, no class or level words, no loadout, no transient login; the bot is listed, and logout reaches it.
    {
        Recorder sink;
        write_loadout(loadout, R"({"Fighter": ["!grant x"]})");
        aoc::net::TestPlayer player(sink, loadout);
        player.command("gm1", {"login", "stored", "Alice", "at", "10", "20", "30", "90"});
        assert(sink.logins.empty());
        assert(sink.stored_logins.size() == 1);
        assert(sink.stored_logins[0].first == "Alice");
        const auto& spot = sink.stored_logins[0].second;
        assert(spot.x == 10 && spot.y == 20 && spot.z == 30 && spot.yaw && *spot.yaw == 90);
        assert(sink.ran_lines.empty());
        assert(player.logged_in().size() == 1 && player.logged_in()[0].name == "Alice");
        // A second bot of the same name, of either kind, is refused before the sink is asked.
        player.command("gm1", {"login", "stored", "alice", "at", "1", "2", "3"});
        assert(sink.stored_logins.size() == 1);
        assert(sink.replies.back().find("already called alice") != std::string::npos);
        player.command("gm1", {"logout", "Alice"});
        assert(sink.logouts == 1 && sink.logged_out.back() == "bot:Alice");
        assert(player.logged_in().empty());
    }

    // login stored: refused with no name, and the sink's refusal (not found, ambiguous, online) is replied and seats nobody.
    {
        Recorder sink;
        aoc::net::TestPlayer player(sink, loadout);
        player.command("gm1", {"login", "stored"});
        assert(sink.stored_logins.empty());
        assert(sink.replies.back().find("Usage: !bot login stored") != std::string::npos);
        sink.stored_refusal = "Alice is already online (1.2.3.4:5)";
        player.command("gm1", {"login", "stored", "Alice", "at", "1", "2", "3"});
        assert(sink.stored_logins.size() == 1);
        assert(sink.replies.back() == "Alice is already online (1.2.3.4:5)");
        player.command("gm1", {"logout"});
        assert(sink.logouts == 0 && sink.replies.back() == "No player bot is logged in");
    }

    // Source pin: the relay's stored-logout branch. A stored bot keeps its bar and inventory (they belong to the database);
    // the transient one still clears and releases them. The stored login seats with the restore (nullptr identity) and no hold.
    {
        const auto server = source_pins::read_source(std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server/game_server.cpp");
        const auto logout = source_pins::between(server, "void GameServer::TestPlayerRelay::logout(", "\n}\n", "TestPlayerRelay::logout");
        const auto code = source_pins::squash(logout);
        source_pins::pin(source_pins::has(code, "if (!stored_bot) { server.granted_abilities_.erase(char_id); server.stored_.bar(char_id).clear(); server.inventory_repository().release(char_id); }"),
                         "pin: the stored bot's logout skips the bar clear and the inventory release");
        const auto stored = source_pins::between(server, "GameServer::TestPlayerRelay::login_stored(", "\n}\n", "TestPlayerRelay::login_stored");
        const auto stored_code = source_pins::squash(stored);
        source_pins::pin(source_pins::has(stored_code, "server.seat_character(client_key, id, nullptr);"),
                         "pin: the stored bot is seated with the restore, no transient identity");
        const auto find_at = stored_code.find("server.character_repository_.find(id)");
        const auto seat_at = stored_code.find("server.seat_character(client_key, id, nullptr);");
        source_pins::pin(find_at != std::string::npos && find_at < seat_at,
                         "pin: the stored login checks the character can be seated before the persistent attach");
        source_pins::pin(!source_pins::has(stored_code, "inventory_repository().hold("), "pin: the stored bot's inventory is not held in memory");
    }

    // has_socket: false for a bot's zeroed connection, true for a real one.
    {
        sockaddr_in zeroed{};
        assert(!aoc::net::has_socket(zeroed));
        sockaddr_in real{};
        real.sin_family = AF_INET;
        assert(aoc::net::has_socket(real));
    }

    std::filesystem::remove(loadout);
    // The order verbs: each builds `BotOrder`'s own JSON (net/bot_orders.h) and runs it through `IBotSink::order`, the
    // dispatch a bot_inbox file order takes, so an unknown name gets that dispatch's own refusal, not one coined here.
    {
        Recorder sink;
        sink.arena_spot = aoc::net::TestPlayerSpot{0, 0, 0, std::nullopt};
        sink.names["gm1"] = "Robin";
        aoc::net::TestPlayer player(sink, loadout);
        StubBotSink bot_sink;
        player.attach(bot_sink);
        player.command("gm1", {"login", "Mage", "10", "Alpha"});
        assert(player.is_player_bot("alpha") && !player.is_player_bot("Nobody"));
        const auto last = [&]() -> const nlohmann::json& { return bot_sink.orders.back(); };

        player.command("gm1", {"move", "Alpha", "me"});
        assert(last().at("who") == "Alpha" && last().at("verb") == "move" && last().at("target") == "me" &&
               !last().contains("to") && !last().contains("place"));
        assert(last().at("gm") == "Robin");   // whose "me" it is: the GM who typed it
        assert(sink.replies.back() == "ok");  // the dispatch's own summary, as it stands
        const std::vector<double> xyz1{1, 2, 3};
        player.command("gm1", {"move", "Alpha", "1", "2", "3"});
        assert(last().at("verb") == "move" && last().at("to") == xyz1);
        player.command("gm1", {"move", "Alpha", "Aven's", "End:vendor"});
        assert(last().at("place") == "Aven's End:vendor" && !last().contains("target"));
        player.command("gm1", {"move", "Alpha", "Lionhold:camps"});   // one word with a colon: a place, not a name
        assert(last().at("place") == "Lionhold:camps" && !last().contains("target"));
        const std::vector<double> xyz2{7, 8, 9};
        player.command("gm1", {"teleport", "Alpha", "7", "8", "9"});
        assert(last().at("verb") == "teleport" && last().at("to") == xyz2);

        player.command("gm1", {"follow", "Alpha", "Robin"});
        assert(last().at("verb") == "follow" && last().at("target") == "Robin");
        player.command("gm1", {"stop", "Alpha"});
        assert(last().at("verb") == "stop" && !last().contains("target"));
        player.command("gm1", {"face", "Alpha", "90"});
        assert(last().at("verb") == "face" && last().at("yaw") == 90.0 && !last().contains("target"));
        player.command("gm1", {"face", "Alpha", "Robin"});
        assert(last().at("verb") == "face" && last().at("target") == "Robin" && !last().contains("yaw"));

        player.command("gm1", {"cast", "Alpha", "Fireball", "Robin"});
        assert(last().at("verb") == "cast" && last().at("ability") == "Fireball" && last().at("target") == "Robin");
        player.command("gm1", {"cast", "Alpha"});   // no ability: the dispatch's own "cast needs an ability"
        assert(!last().contains("ability"));

        player.command("gm1", {"say", "Alpha", "hello", "there"});
        assert(last().at("verb") == "say" && last().at("text") == "hello there");
        player.command("gm1", {"join_party", "Alpha"});
        assert(last().at("verb") == "join_party" && !last().contains("target"));
        player.command("gm1", {"join_party", "Alpha", "Robin"});
        assert(last().at("target") == "Robin");
        player.command("gm1", {"leave_party", "Alpha"});
        assert(last().at("verb") == "leave_party");
        player.command("gm1", {"role", "Alpha", "tank"});
        assert(last().at("verb") == "set_role" && last().at("role") == "tank");

        player.command("gm1", {"stop", "Nobody"});
        assert(last().at("who") == "Nobody");
        bot_sink.next_order_result = {{"id", "o2"}, {"accepted", false}, {"reason", "not a bot: Nobody"}};
        player.command("gm1", {"stop", "Nobody"});
        assert(sink.replies.back() == "not a bot: Nobody");

        // A server request has no character, so no "gm": the dispatch falls back to the one player.
        player.command("", {"stop", "Alpha"});
        assert(!last().contains("gm"));

        // Every order verb is refused up front with no sink attached (a live build has none).
        Recorder bare;
        bare.arena_spot = aoc::net::TestPlayerSpot{0, 0, 0, std::nullopt};
        aoc::net::TestPlayer unattached(bare, loadout);
        unattached.command("gm1", {"login", "Mage", "10", "Beta"});
        for (const char* verb : {"move", "follow", "stop", "face", "teleport", "cast", "say", "join_party", "leave_party",
                                 "role", "status", "fight", "seen", "watch", "invariants"}) {
            unattached.command("gm1", {verb, "Beta"});
            assert(bare.replies.back().find("no bot sink attached") != std::string::npos);
        }
    }

    // `!bot status <name>`: one line from `IBotSink::status`'s row.
    {
        Recorder sink;
        sink.arena_spot = aoc::net::TestPlayerSpot{0, 0, 0, std::nullopt};
        aoc::net::TestPlayer player(sink, loadout);
        StubBotSink bot_sink;
        player.attach(bot_sink);
        player.command("gm1", {"login", "Mage", "10", "Alpha"});
        player.command("gm1", {"status", "Nobody"});
        assert(sink.replies.back() == "No player bot called Nobody");
        bot_sink.next_status = {{"name", "Alpha"}, {"mind", "Fight"}, {"verb", "move"}, {"engaged", "gm-1"}, {"hp", {40, 100}}};
        player.command("gm1", {"status", "Alpha"});
        assert(bot_sink.status_asked_for.back() == "Alpha");
        assert(sink.replies.back() == "Alpha: mind=Fight order=move target=gm-1 hp=40/100");
        bot_sink.next_status = nlohmann::json::object();
        player.command("gm1", {"status", "Alpha"});
        assert(sink.replies.back() == "Alpha has no mind on this server");
    }

    // `!bot help`, and any word it does not know: one usage line naming every verb, then the line that says
    // which bot quests and the item store need.
    {
        Recorder sink;
        aoc::net::TestPlayer player(sink, loadout);
        player.command("gm1", {"help"});
        assert(sink.replies.size() == 2);
        assert(sink.replies[0].find("role <name>") != std::string::npos);
        assert(sink.replies[1].find("login stored <name>") != std::string::npos);
        player.command("gm1", {"nonsense"});
        assert(sink.replies.size() == 4);
        assert(sink.replies[2] == sink.replies[0] && sink.replies[3] == sink.replies[1]);
    }

    // `!bot swarm`: a load test (docs/load-test.md). Up to the cap, which AOC_TEST_BOTS_MAX raises and never lowers below
    // eight; every bot streamed, patrolling four points round its own spot within the radius of the issuer, at the
    // issuer's height over the ground; `swarm stop` logs out the swarm alone; and their upkeep goes round a slice a pass.
    {
        Recorder sink;
        StubBotSink bots;
        aoc::net::TestPlayer player(sink, loadout);
        player.attach(bots);
        sink.positions["gm1"] = {1000, 2000, 150, 0.0};
        sink.ground_at = [](double, double) { return 50.0; };
        player.command("gm1", {"login", "Mage", "10", "Solo"});
        player.command("gm1", {"swarm", "20", "fighter", "12"});
        assert(sink.logins.size() == 1 && sink.replies.back().find("At most 8 player bots") != std::string::npos);
        player.set_most_bots(3);
        assert(player.most_bots() == 8);
        player.set_most_bots(100);
        player.command("gm1", {"swarm", "20", "fighter", "12", "radius", "30"});
        assert(sink.logins.size() == 21 && bots.streamed.size() == 20 && bots.orders.size() == 20);
        assert(sink.logins[1].first.name == "Swarm0001" && sink.logins[20].first.name == "Swarm0020");
        assert(sink.logins[1].first.class_name == "Fighter" && sink.logins[1].first.level == 12);
        for (size_t i = 1; i <= 20; ++i) {
            const auto& spot = sink.logins[i].second;
            assert(std::hypot(spot.x - 1000, spot.y - 2000) <= 3000 + 1e-6 && spot.z == 150);   // 50 ground + 100 over it
        }
        const auto& order = bots.orders.front();
        assert(order.at("verb") == "set_behaviour" && order.at("behaviour") == "patrol" && order.at("loop") == true);
        assert(order.at("route").size() == 4 && order.at("who") == "Swarm0001");
        const auto& first = sink.logins[1].second;
        for (const auto& point : order.at("route"))
            assert(std::hypot(point[0].get<double>() - first.x, point[1].get<double>() - first.y) <= 2000 + 1e-6);
        // A second swarm numbers on; one past the cap is refused whole.
        player.command("gm1", {"swarm", "5", "Cleric", "20"});
        assert(sink.logins.size() == 26 && sink.logins.back().first.name == "Swarm0025");
        player.command("gm1", {"swarm", "80", "Cleric", "20"});
        assert(sink.logins.size() == 26 && sink.replies.back().find("At most 100") != std::string::npos);
        // The upkeep: a slice a pass, each bot once a period -- never all 26 in one pass.
        const auto t0 = std::chrono::steady_clock::now();
        sink.upkeeps = 0;
        player.tick(t0);
        assert(sink.upkeeps == 26);   // the first pass knows no last slice: a whole period's worth
        sink.upkeeps = 0;
        player.tick(t0 + std::chrono::milliseconds(16));
        assert(sink.upkeeps >= 1 && sink.upkeeps <= 3);
        sink.upkeeps = 0;
        for (int pass = 2; pass <= 13; ++pass) player.tick(t0 + std::chrono::milliseconds(16 * pass));
        assert(sink.upkeeps >= 24 && sink.upkeeps <= 30);   // about one period's worth over 192 ms
        player.command("gm1", {"swarm", "stop"});
        assert(sink.replies.back() == "25 swarm bot(s) logged out" && sink.logouts == 25);
        player.command("gm1", {"list"});
        assert(sink.replies.back().find("Solo") != std::string::npos && sink.replies.back().find("Swarm") == std::string::npos);
        // A server request has nobody standing anywhere: `at x y z` gathers it there.
        player.command("", {"swarm", "3", "Ranger", "15", "at", "-1000", "500", "900", "radius", "10"});
        assert(sink.logins.size() == 29 && sink.logins.back().first.name == "Swarm0003");
        for (size_t i = 26; i < 29; ++i)
            assert(std::hypot(sink.logins[i].second.x + 1000, sink.logins[i].second.y - 500) <= 1000 + 1e-6);
        player.command("", {"swarm", "3", "Ranger", "15", "radius"});
        assert(sink.replies.back().find("Usage: !bot swarm") == 0);
        player.command("gm1", {"swarm", "stop"});
        // A bot itself cannot start one, and a server without a bot sink has none.
        player.command(aoc::net::test_player_key("Solo"), {"swarm", "2", "Mage", "5"});
        assert(sink.replies.back() == "The bot cannot start or stop a swarm");
        Recorder bare;
        aoc::net::TestPlayer alone(bare, loadout);
        alone.command("gm1", {"swarm", "2", "Mage", "5"});
        assert(bare.replies.back().find("no bot sink") != std::string::npos);
    }

    std::cout << "test_test_player: all passed\n";
    return 0;
}
