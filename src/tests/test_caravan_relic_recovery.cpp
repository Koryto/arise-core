// The recover-only road of ICaravanSink::deliver_relic_cargo (features/caravans/net/caravan_relic_recovery.h; GameServer::deliver_caravan_relics binds it): the owner's stored vehicles are read FIRST and
// ALWAYS, and the Reliquaries are refreshed after them in a try of their own. The row is what a wreck's crates are laid from (CaravanService::crates_down) and it needs no Reliquary, so the Reliquaries
// must never hold it: a server whose Reliquaries did not start, or whose refresh throws, answered `unresolved` before, CaravanService asked again every kSaveRetrySeconds, the read never ran, the owner's crate
// gate stayed shut and the wreck never closed.
//
//   (a) no Reliquaries: the vehicles are read, the answer is `healed` with the store and the list, `unresolved` is false and nothing is marked unread;
//   (b) a Reliquary refresh that throws: the same answer, `why` empty (a non-empty `why` is a refused delivery), nothing marked unread, one warning that names the character and the error;
//   (c) a vehicle read that fails, by false or by a throw: `unresolved` with `why`, the vehicles marked unread, no store or list, and the Reliquaries not touched;
//   (d) both good: the refresh runs after the read, the store lookup and the list;
//   (e) a good read that finds no row for the wagon answers no store, and is healed all the same;
//   (f) GameServer's side, pinned at its call site by reading the source: the recover-only road calls the function, binds the refresh only when the Reliquaries are there, and no longer answers
//       `unresolved` for a server without them before the read.
//
// The service's own half -- a wreck whose gate is shut gets its crates laid once the recovery answers with a store and `unresolved` false -- is test_caravan_death's
// (expect_the_crates_after_the_read, test_a_wreck_whose_relic_delivery_is_unresolved_lays_no_crate_until_its_store_is_read).
//
// The suite builds with -DNDEBUG, so <cassert> compiles to nothing: CHECK aborts in every build.
#include "source_pins.h"

#include "features/caravans/data/crate_store.h"
#include "features/caravans/data/stabled_vehicle.h"
#include "features/caravans/net/caravan_relic_recovery.h"

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif

#define CHECK(condition, message)                                                                    \
    do {                                                                                             \
        if (!(condition)) {                                                                          \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, std::string(message).c_str());   \
            std::abort();                                                                            \
        }                                                                                            \
    } while (0)

namespace {

using aoc::net::CaravanRelicDelivery;
using aoc::net::CaravanRelicRecoverySteps;
using aoc::net::CrateStore;
using aoc::net::StabledVehicle;
using aoc::net::recover_relic_delivery;

const std::filesystem::path kRoot = AOC_REPO_ROOT;
constexpr const char* kCharacter = "0123456789abcdef0123456789abcdef";

// The log, kept: the warning of a Reliquary that could not be refreshed is the only trace it leaves.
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

size_t count_of(const std::string& text, const std::string& needle) { return source_pins::occurrences(text, needle); }

// The database and the Reliquaries, as the steps see them; `calls` is what ran, in order.
struct World {
    bool readable = true;               // reread_vehicles answers true
    bool read_throws = false;           // ... or throws
    std::optional<CrateStore> row;      // the wagon's store in what was read; none: the owner has no such row
    std::vector<StabledVehicle> list;   // every vehicle of the owner in what was read
    bool reliquaries = true;            // the server has them
    bool refresh_throws = false;
    std::vector<std::string> calls;

    CaravanRelicRecoverySteps steps() {
        CaravanRelicRecoverySteps out;
        out.read_vehicles = [this] {
            calls.push_back("read");
            if (read_throws) throw std::runtime_error("the database went away");
            return readable;
        };
        out.vehicle_crates = [this]() -> const CrateStore* {
            calls.push_back("crates");
            return row ? &*row : nullptr;
        };
        out.vehicles = [this] {
            calls.push_back("vehicles");
            return list;
        };
        if (reliquaries) {
            out.refresh_reliquaries = [this] {
                calls.push_back("refresh");
                if (refresh_throws) throw std::runtime_error("the Reliquaries could not be read");
            };
        }
        out.mark_vehicles_unread = [this] { calls.push_back("mark_unread"); };
        return out;
    }
    bool ran(const std::string& call) const { return std::find(calls.begin(), calls.end(), call) != calls.end(); }
};

World a_world() {
    World world;
    CrateStore store = CrateStore::of_size(3, 1);
    store.slots[1].emplace();
    store.slots[1]->id = "crate-2";
    world.row = store;
    StabledVehicle vehicle;
    vehicle.guid = "c3facb1b000000000000000000000001";
    vehicle.crates = store;
    world.list.push_back(vehicle);
    return world;
}

using Calls = std::vector<std::string>;

void expect_a_healed_answer(const CaravanRelicDelivery& answer, const World& world, const std::string& rule) {
    CHECK(!answer.unresolved, rule + ": a good vehicle read is never unresolved");
    CHECK(answer.healed, rule + ": the read is healed");
    CHECK(answer.why.empty(), rule + ": `why` stays empty (a non-empty one is a refused delivery): " + answer.why);
    CHECK(answer.store && *answer.store == *world.row, rule + ": the wagon's store is the row's");
    CHECK(answer.recovered_vehicles && answer.recovered_vehicles->size() == 1 && answer.recovered_vehicles->front().guid == world.list.front().guid, rule + ": the list is the owner's vehicles");
    CHECK(!world.ran("mark_unread"), rule + ": the vehicles are not marked unread");
}

void test_a_server_without_reliquaries_still_reads_the_vehicles() {
    World world = a_world();
    world.reliquaries = false;
    const auto answer = recover_relic_delivery(kCharacter, world.steps());
    expect_a_healed_answer(answer, world, "no Reliquaries");
    CHECK((world.calls == Calls{"read", "crates", "vehicles"}), "the vehicles are read, the store and the list taken, nothing else ran");
    std::puts("  [ok] a server without Reliquaries still reads the vehicles and answers healed, never unresolved");
}

void test_a_reliquary_that_cannot_be_refreshed_does_not_hold_the_row() {
    World world = a_world();
    world.refresh_throws = true;
    LogCapture log;
    const auto answer = recover_relic_delivery(kCharacter, world.steps());
    expect_a_healed_answer(answer, world, "a refresh that throws");
    CHECK((world.calls == Calls{"read", "crates", "vehicles", "refresh"}), "the refresh ran after the read and its throw ended nothing else");
    CHECK(count_of(log.str(), "warning") == 1, "one warning: " + log.str());
    CHECK(source_pins::has(log.str(), kCharacter) && source_pins::has(log.str(), "the Reliquaries could not be read"), "it names the character and the error: " + log.str());
    std::puts("  [ok] a Reliquary refresh that throws is one warning, and the row it did not need is still read and answered");
}

void test_a_vehicle_read_that_fails_marks_the_vehicles_unread_and_leaves_the_reliquaries() {
    {   // the read answers false
        World world = a_world();
        world.readable = false;
        const auto answer = recover_relic_delivery(kCharacter, world.steps());
        CHECK(answer.unresolved && !answer.healed, "a read that fails is unresolved and not healed");
        CHECK(!answer.why.empty(), "and says why");
        CHECK(!answer.store && !answer.recovered_vehicles, "with no store and no list");
        CHECK((world.calls == Calls{"read", "mark_unread"}), "the vehicles are marked unread and the Reliquaries are not touched");
    }
    {   // the read throws
        World world = a_world();
        world.read_throws = true;
        const auto answer = recover_relic_delivery(kCharacter, world.steps());
        CHECK(answer.unresolved && !answer.healed && answer.why == "the database went away", "a read that throws is unresolved with the error as `why`: " + answer.why);
        CHECK(!answer.store && !answer.recovered_vehicles, "with no store and no list");
        CHECK(!world.ran("refresh") && world.ran("mark_unread"), "marked unread, the Reliquaries not touched");
    }
    {   // the same without Reliquaries
        World world = a_world();
        world.readable = false;
        world.reliquaries = false;
        const auto answer = recover_relic_delivery(kCharacter, world.steps());
        CHECK(answer.unresolved && !answer.why.empty() && world.ran("mark_unread"), "a server without Reliquaries answers a failed read as unresolved too");
    }
    std::puts("  [ok] a vehicle read that fails is unresolved, marks the vehicles unread and leaves the Reliquaries alone");
}

void test_the_reliquaries_are_refreshed_after_the_read() {
    World world = a_world();
    const auto answer = recover_relic_delivery(kCharacter, world.steps());
    expect_a_healed_answer(answer, world, "both good");
    CHECK((world.calls == Calls{"read", "crates", "vehicles", "refresh"}), "the refresh ran once, after the read, the store lookup and the list");
    std::puts("  [ok] with a good read and good Reliquaries the refresh runs after the read");
}

void test_a_good_read_that_finds_no_row_answers_no_store() {
    World world = a_world();
    world.row.reset();
    world.list.clear();
    const auto answer = recover_relic_delivery(kCharacter, world.steps());
    CHECK(!answer.unresolved && answer.healed && answer.why.empty(), "healed, not unresolved");
    CHECK(!answer.store, "no store for a wagon the read does not hold");
    CHECK(answer.recovered_vehicles && answer.recovered_vehicles->empty(), "and the list is the empty one the database holds");
    std::puts("  [ok] a good read that holds no row of the wagon answers healed with no store");
}

// ---- GameServer, pinned at its call site ------------------------------------------------------------------------------------------------------------

void test_game_server_calls_the_recovery_where_the_reliquaries_are_not_asked_first() {
    using namespace source_pins;
    const std::string server = read_source(kRoot / "src/net/game_server/game_server.cpp");
    const std::string delivery = squash(without_comments(between(server, "aoc::net::CaravanRelicDelivery GameServer::deliver_caravan_relics(",
                                                                 "std::optional<aoc::items::InventorySnapshot> GameServer::reconcile_relic_inventory(",
                                                                 "the recover-only road of deliver_caravan_relics")));
    pin(!has(delivery, "if (!node_relics_ || id.empty())"), "the recover-only road does not depend on the Reliquaries: the joined test of a missing Reliquary and a missing character is gone");
    const auto empty_id = delivery.find("if (id.empty()) { out.unresolved = recover_only; return out; }");
    const auto recover = delivery.find("if (recover_only) {");
    const auto call = delivery.find("return aoc::net::recover_relic_delivery(id, steps);");
    const auto no_reliquaries = delivery.find("if (!node_relics_) return out;");
    pin(empty_id != std::string::npos && recover != std::string::npos && call != std::string::npos && no_reliquaries != std::string::npos,
        "deliver_caravan_relics: an empty character is unresolved only for a recovery, the recover-only road returns recover_relic_delivery's answer, and the delivery road returns for a missing Reliquary");
    pin(empty_id < recover && recover < call && call < no_reliquaries,
        "deliver_caravan_relics: the recover-only road comes before the missing-Reliquaries return of the delivery road");
    const auto road = delivery.substr(recover, call - recover);
    pin(has(road, "steps.read_vehicles = ") && has(road, "stored_.reread_vehicles(id)") && has(road, "steps.vehicle_crates = ") && has(road, "steps.vehicles = ") &&
            has(road, "steps.mark_vehicles_unread = ") && has(road, "stored_.mark_vehicle_crates_unread(id)"),
        "the recovery is handed the persistence's vehicle read, the store, the list and the mark");
    pin(has(road, "if (node_relics_) steps.refresh_reliquaries = ") && has(road, "node_relics_->reload()") && has(road, "notify_node_relics_changed(node)") &&
            !has(road.substr(0, road.find("if (node_relics_) steps.refresh_reliquaries = ")), "node_relics_"),
        "the Reliquaries' refresh is bound only when they are there, and nothing of them is touched before it");
    std::puts("  [ok] deliver_caravan_relics hands the recover-only road to recover_relic_delivery and asks no Reliquary before the read");
}

}  // namespace

int main() {
    test_a_server_without_reliquaries_still_reads_the_vehicles();
    test_a_reliquary_that_cannot_be_refreshed_does_not_hold_the_row();
    test_a_vehicle_read_that_fails_marks_the_vehicles_unread_and_leaves_the_reliquaries();
    test_the_reliquaries_are_refreshed_after_the_read();
    test_a_good_read_that_finds_no_row_answers_no_store();
    test_game_server_calls_the_recovery_where_the_reliquaries_are_not_asked_first();
    std::puts("test_caravan_relic_recovery: all checks passed");
    return 0;
}
