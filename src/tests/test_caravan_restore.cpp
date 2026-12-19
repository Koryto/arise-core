// CaravanRestore (src/features/caravans/net/caravan_restore.h, docs/caravans.md M7.4 slice 4 "as built"; the reviewer review CR4a of the caravans, finding 5) against a recording sink -- no GameServer, no database.
//
// A read of the world's vehicles that failed at start was logged and forgotten: the server went on without one caravan until the next restart, and a placed deployable never reached its birth. The restore
// stays pending until a read has answered once, is tried again by the tick every 5 s, logs each failure at error level, and never runs again once it has stood the world:
//
//   (a) a read that answers at the first try stands the wagons and the piles once, from that read, and nothing is read again;
//   (b) a read that fails twice and then answers: pending, an error line each time, a retry only when its 5 s are up, and the world stands from the third read -- once --, whatever the ticks that follow;
//   (c) a restore nobody began (the replay and relay modes) is never tried; a read that never answers is tried every 5 s for as long as it fails;
//   (d) GameServer's call sites, by reading the source (it needs a live database).
//
// The suite builds with -DNDEBUG, so <cassert> compiles to nothing; CHECK aborts in every build.
#include "features/caravans/net/caravan_restore.h"

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#define CHECK(condition, message)                                                               \
    do {                                                                                        \
        if (!(condition)) {                                                                     \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, std::string(message).c_str()); \
            std::abort();                                                                       \
        }                                                                                       \
    } while (0)

namespace {

using aoc::net::CaravanRestore;
using aoc::net::ICaravanRestoreSink;
using aoc::net::WorldVehicle;
using std::chrono::milliseconds;
using std::chrono::seconds;

// The log, kept: each failure is said at error level, and what a live round is read from is part of what is promised.
struct LogCapture {
    std::ostringstream text;
    std::shared_ptr<spdlog::logger> previous = spdlog::default_logger();
    LogCapture() {
        auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(text, true);
        auto logger = std::make_shared<spdlog::logger>("capture", sink);
        logger->set_level(spdlog::level::info);
        logger->set_pattern("%l %v");
        spdlog::set_default_logger(logger);
    }
    ~LogCapture() { spdlog::set_default_logger(previous); }
    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;
    std::string str() const { return text.str(); }
};

bool has_text(const std::string& log, const std::string& needle) { return log.find(needle) != std::string::npos; }

size_t count_text(const std::string& log, const std::string& needle) {
    size_t count = 0;
    for (size_t at = log.find(needle); at != std::string::npos; at = log.find(needle, at + needle.size())) ++count;
    return count;
}

// The database and the two components, as the restore sees them: a read that throws a number of times, then answers, and a record of what stood.
struct Sink final : ICaravanRestoreSink {
    int fail_reads = 0;   // the next this many reads throw
    int reads = 0;
    std::vector<WorldVehicle> world;
    std::vector<size_t> wagon_calls, pile_calls;   // the size of the world each call was handed

    std::vector<WorldVehicle> world_vehicles() override {
        ++reads;
        if (fail_reads > 0) {
            --fail_reads;
            throw std::runtime_error("connection refused");
        }
        return world;
    }
    size_t stand_wagons(const std::vector<WorldVehicle>& vehicles) override {
        wagon_calls.push_back(vehicles.size());
        return 2;
    }
    size_t stand_piles(const std::vector<WorldVehicle>& vehicles) override {
        pile_calls.push_back(vehicles.size());
        return 1;
    }
};

WorldVehicle row(const std::string& guid) {
    WorldVehicle out;
    out.character_id = "00000000000000000000000000000001";
    out.character_name = "Wojtek";
    out.vehicle.guid = guid;
    return out;
}

std::string read_source(const char* relative) {
    std::ifstream in(std::string(AOC_REPO_ROOT) + "/" + relative, std::ios::binary);
    CHECK(in, std::string("source missing: ") + relative);
    std::stringstream out;
    out << in.rdbuf();
    std::string text = out.str();
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());   // a checkout with CRLF line ends reads the same
    return text;
}

bool before_in(std::string_view text, std::string_view first, std::string_view second) {
    const auto a = text.find(first);
    const auto b = text.find(second);
    return a != std::string_view::npos && b != std::string_view::npos && a < b;
}

// ---- (a) a read that answers at the first try ---------------------------------------------------------------------------------------------------

void check_a_read_that_answers() {
    Sink sink;
    sink.world = {row("a"), row("b"), row("c")};
    CaravanRestore restore(sink);
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(!restore.pending() && restore.attempts() == 0, "(nothing is pending before it is begun)");
    LogCapture log;
    CHECK(restore.begin(t0), "the first try answers");
    CHECK(!restore.pending() && restore.attempts() == 1 && sink.reads == 1, "one read, and nothing is pending");
    CHECK(sink.wagon_calls == std::vector<size_t>{3} && sink.pile_calls == std::vector<size_t>{3}, "the wagons and the piles are stood once, each from the whole world that was read");
    CHECK(has_text(log.str(), "3 vehicle(s) stand in the world after the restart: 2 wagon(s) stand again and 1 construction pile(s)") && !has_text(log.str(), "error"), "and the log says what stood: " + log.str());
    restore.tick(t0 + seconds(1));
    restore.tick(t0 + seconds(600));
    CHECK(sink.reads == 1 && sink.wagon_calls.size() == 1, "later ticks read nothing and stand nothing");
    std::puts("  [ok] a read that answers at the first try stands the wagons and the piles once, and the ticks that follow do nothing");
}

// ---- (b) a read that fails twice and then answers ----------------------------------------------------------------------------------------------

void check_a_read_that_fails_twice() {
    Sink sink;
    sink.fail_reads = 2;
    sink.world = {row("a"), row("b")};
    CaravanRestore restore(sink);
    const auto t0 = std::chrono::steady_clock::now();
    LogCapture log;
    CHECK(!restore.begin(t0), "the first try fails");
    CHECK(restore.pending() && restore.attempts() == 1 && sink.reads == 1, "the restore stays pending");
    CHECK(sink.wagon_calls.empty() && sink.pile_calls.empty(), "nothing stands");
    CHECK(has_text(log.str(), "error [Caravan] The vehicles of the world could not be read (connection refused)") && has_text(log.str(), "tried again every 5 s") && has_text(log.str(), "(attempt 1)"),
          "the failure is an error line that says why and that it is tried again: " + log.str());

    restore.tick(t0 + milliseconds(100));
    restore.tick(t0 + milliseconds(4900));
    CHECK(sink.reads == 1, "no retry before the 5 s are up");
    restore.tick(t0 + seconds(5));
    CHECK(sink.reads == 2 && restore.pending() && restore.attempts() == 2, "the retry at 5 s fails again");
    CHECK(count_text(log.str(), "error [Caravan] The vehicles of the world could not be read") == 2 && has_text(log.str(), "(attempt 2)"), "each failure is logged at error level: " + log.str());
    restore.tick(t0 + seconds(9));
    CHECK(sink.reads == 2, "and the next try is 5 s after that one, not after the first");
    restore.tick(t0 + seconds(10));
    CHECK(sink.reads == 3 && !restore.pending() && restore.attempts() == 3, "the third read answers");
    CHECK(sink.wagon_calls == std::vector<size_t>{2} && sink.pile_calls == std::vector<size_t>{2}, "and the world stands from it, once");
    CHECK(has_text(log.str(), "2 vehicle(s) stand in the world after the restart") && has_text(log.str(), "(the read answered at attempt 3)"), "the log says it was the third attempt: " + log.str());
    restore.tick(t0 + seconds(11));
    restore.tick(t0 + seconds(3600));
    CHECK(sink.reads == 3 && sink.wagon_calls.size() == 1 && sink.pile_calls.size() == 1, "once it has answered it is never read or stood again");
    std::puts("  [ok] a read that fails twice stays pending, is logged at error level each time, is retried at 5 s and 10 s, and stands the world once when it answers");
}

// ---- (c) nobody began it; a read that never answers --------------------------------------------------------------------------------------------

void check_a_restore_nobody_began_and_one_that_never_answers() {
    {
        Sink sink;
        CaravanRestore restore(sink);
        const auto t0 = std::chrono::steady_clock::now();
        restore.tick(t0);
        restore.tick(t0 + seconds(60));
        CHECK(sink.reads == 0 && !restore.pending(), "a restore nobody began (the replay and relay modes) is never tried");
    }
    {
        Sink sink;
        sink.fail_reads = 1000;
        CaravanRestore restore(sink);
        const auto t0 = std::chrono::steady_clock::now();
        LogCapture log;
        restore.begin(t0);
        for (int second = 1; second <= 30; ++second) restore.tick(t0 + seconds(second));
        CHECK(restore.pending() && sink.reads == 7, "a read that never answers is tried at the start and then every 5 s, for as long as it fails (30 s: 7 reads, got " + std::to_string(sink.reads) + ")");
        CHECK(sink.wagon_calls.empty() && count_text(log.str(), "error ") == 7, "nothing stands and every failure is an error line");
    }
    std::puts("  [ok] a restore nobody began is never tried; a read that never answers is tried every 5 s");
}

// ---- (d) the call sites -------------------------------------------------------------------------------------------------------------------------

void check_the_call_sites() {
    const auto server = read_source("src/net/game_server/game_server.h") + read_source("src/net/game_server/game_server.cpp");
    CHECK(before_in(server, "restore_loot_piles();", "    restore_caravans();") && before_in(server, "    restore_caravans();", "initialize_gatherable_actors();"), "start() restores the caravans after the loot piles, as before");
    const auto inl = read_source("src/net/game_server/caravan_deploy.cpp");
    const auto restore_at = inl.find("void GameServer::restore_caravans() {");
    CHECK(restore_at != std::string::npos, "restore_caravans is still the one entry of the restart's restore");
    const auto restore_body = inl.substr(restore_at);
    CHECK(before_in(restore_body, "if (!config_.native_mode || is_relay_mode()) return;", "caravan_restore_.begin();") && restore_body.find("stored_.world_vehicles()") == std::string::npos,
          "it begins the component behind the native-mode gate and reads nothing itself: the swallowed read is gone");
    const auto caravans = read_source("src/net/game_server/caravans.cpp");
    const auto tick_at = caravans.find("void GameServer::tick_caravans() {");
    CHECK(tick_at != std::string::npos && before_in(std::string_view(caravans).substr(tick_at), "caravan_restore_.tick();", "caravan_deploy_.tick(clients_, world_object_radius_cm_, world_object_tick_ms_, world_object_opens_per_tick_)"),
          "the combat loop's tick tries a pending restore first, before the piles and the wagons");
    const auto relay_at = server.find("struct CaravanRestoreRelay final");
    CHECK(relay_at != std::string::npos, "GameServer has a relay for the restore's sink");
    const auto relay = std::string_view(server).substr(relay_at, server.find("aoc::net::CaravanRestore caravan_restore_{caravan_restore_relay_};") - relay_at);
    for (const char* forward : {"std::vector<aoc::net::WorldVehicle> world_vehicles() override { return server.stored_.world_vehicles(); }",
                                "size_t stand_wagons(const std::vector<aoc::net::WorldVehicle>& world) override { return server.caravans_.restore(world); }",
                                "size_t stand_piles(const std::vector<aoc::net::WorldVehicle>& world) override { return server.caravan_deploy_.restore(world); }"})
        CHECK(relay.find(forward) != std::string_view::npos, std::string("the relay forwards: ") + forward);
    CHECK(server.find("aoc::net::CaravanRestore caravan_restore_{caravan_restore_relay_};") != std::string::npos, "the component is a member beside the deploy item's");
    std::puts("  [ok] start() begins the restore behind the native gate, the tick retries it first, and the relay forwards the read and the two restores");
}

}  // namespace

int main() {
    check_a_read_that_answers();
    check_a_read_that_fails_twice();
    check_a_restore_nobody_began_and_one_that_never_answers();
    check_the_call_sites();
    std::puts("test_caravan_restore: ok");
    return 0;
}
