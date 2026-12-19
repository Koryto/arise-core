// What a TURN-IN is in the database (docs/caravans.md M7.6, docs/caravans-turn-in.md C.2 and C.3, docs/persistence.md "Stabled vehicles"): StabledVehicleStore::turn_in and CharacterPersistence::turn_in_vehicle -- an Active caravan becomes
// Stabled at the node the player turned it in at, in ONE compare-and-set, with its crates and its parts exactly where they were.
//
//   (a) THE TRANSACTION is one statement on the row: state 3 -> 1, `stabled_node` := the node, the parked place and the mode cleared -- the crates and the parts untouched (they are rows of the vehicle: the client's "new container"
//       is a network object and not a place), so the item registry has every instance in the one place it had, before and after, and a relog reads the vehicle back as memory holds it; `load_world` no longer stands it;
//   (b) IT IS A COMPARE-AND-SET: another character's vehicle, a vehicle that is not Active (Stabled, WaitingDeploy, Destroyed), a ship, a vehicle another process changed behind memory's back and a guid that is none are refused with the
//       row, the registry and memory as they were -- and the reason says which; what the tables cannot hold, or no node, is refused before any statement is sent;
//   (c) THE NODE'S LIMIT is the purchase's rule, in the same statement: the character's caravans kept at the node that are not Destroyed, not counting the one being turned in -- so a vehicle launched from the node already holds its
//       slot there and may be turned in at it again -- and no other character's; at the limit the turn-in is refused;
//   (d) IT IS IDEMPOTENT: a turn-in that was stored by an earlier try -- the vehicle is Stabled at that node already -- counts as done, and is not done twice at another node;
//   (e) MEMORY FOLLOWS THE COMMIT: the list holds the vehicle Stabled at the node, with no parked place and its crates, only after the commit; a refusal changes nothing; an owner the server holds no list of (not connected) is turned in all the
//       same and reads the row at its next login;
//   (f) AN UNKNOWN OUTCOME is read again, once: a failure with no SQLSTATE leaves the outcome open -- the transaction that committed whose answer was lost, and the one that did not -- and the list adopts what the database holds;
//       a verdict of the server and the store's own refusals are not healed.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It works in a database of its own (aoc::test::OwnDatabase, pg_test_schema.h). Every check throws rather than assert()s, so a failed one still leaves through
// OwnDatabase's destructor, which drops the database.
#include "tests/pg_test_schema.h"
#include "features/caravans/data/stabled_vehicle.h"
#include "features/caravans/storage/stabled_vehicle_store.h"
#include "net/character/character_persistence.h"
#include "net/world_state/world_state.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/character_store.h"
#include "storage/postgres/schema.h"

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::storage::pg;
using aoc::items::CrateOrigin;
using aoc::items::ItemCreationState;
using aoc::items::ItemInstance;
using aoc::net::CrateStore;
using aoc::net::ParkedAt;
using aoc::net::StabledVehicle;
using aoc::net::VehicleMint;

namespace {

constexpr uint64_t kMade = 639058533760000000ULL;
constexpr uint64_t kWinstead = 0x62d024b45678ULL, kDhurgrum = 0x5429e82cb8e3001fULL;
constexpr uint64_t kCrate = 0x5429e85c4d73002dULL;   // Crate_Construction_Gathering_Lumberjacking: the crate of the live rounds
constexpr uint32_t kLimit = 16;                      // AOC_STABLED_CARAVANS_PER_NODE's default

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

// The log, kept: the lines a live round is read from (the refusal's reason, the unknown outcome and what the database said when it was read again) are part of what is promised.
struct LogCapture {
    std::ostringstream stream;
    std::shared_ptr<spdlog::logger> previous = spdlog::default_logger();
    LogCapture() {
        auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(stream, true);
        auto logger = std::make_shared<spdlog::logger>("capture", sink);
        logger->set_level(spdlog::level::info);
        logger->set_pattern("%v");
        spdlog::set_default_logger(logger);
    }
    ~LogCapture() { spdlog::set_default_logger(previous); }
    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;
    std::string text() const { return stream.str(); }
    bool says(const std::string& needle) const { return text().find(needle) != std::string::npos; }
};

std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

// The n-th crate: an id, a CrateGuid, a node, a quality and a creation of its own, so that a store that mixed two up is seen.
ItemInstance crate_n(uint32_t n) {
    return ItemInstance{id_of(0xc0000 + n), {kCrate, 0}, ItemCreationState{n, 100.0f, kMade + n}, 1, CrateOrigin{id_of(0xe0000 + n), kWinstead + n}};
}

int64_t count_of(Database& database, const std::string& sql, const Parameters& parameters = {}) { return database.session().exec(sql, parameters).integer(0, 0); }

// The vehicle `CaravanService::spawn` mints for a GM, or one launched from `node` and born there: Active, parked, its parts n+1 .. n+6.
StabledVehicle wagon(uint64_t n, uint64_t node, const ParkedAt& parked) {
    uint64_t next = n;
    auto vehicle = VehicleMint::basic_caravan([&next] { return id_of(next++); }, kMade, node);
    check(vehicle.has_value(), "the vehicle is minted");
    vehicle->state = StabledVehicle::kActive;
    vehicle->parked = parked;
    return *vehicle;
}

// What a turn-in that fails must not move: the rows of the vehicles, the registry's entries and the list in memory.
struct Seen {
    std::string rows;
    int64_t registered = 0;
    std::vector<StabledVehicle> memory;
    bool operator==(const Seen&) const = default;
};

void make_character(CharacterStore& store, const std::string& id, const std::string& name) {
    CharacterRecord record;
    record.id = id;
    record.name = name;
    record.world_id = "na-east-live-01";
    record.class_name = "Fighter";
    record.race_name = "Kaelar";
    record.gender_name = "Male";
    record.archetype_id = 0x5429e69540ee0138ULL;
    record.level = 5;
    store.save(record);
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_vehicle_turn_in: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_vehicle_turn_in");
        Database database(owned.url());
        apply_schema(database);
        const std::string jana = id_of(0xa101), karl = id_of(0xa102), lena = id_of(0xa103);
        CharacterStore character_store(database);
        make_character(character_store, jana, "Jana");
        make_character(character_store, karl, "Karl");
        make_character(character_store, lena, "Lena");   // never logs in: an owner who is not connected
        StabledVehicleStore store(database);
        aoc::net::world_state::WorldState world(character_store);
        check(world.login("conn-j", jana) && world.login("conn-k", karl), "jana and karl log in");
        aoc::net::CharacterPersistence stored(database, world, character_store);
        const auto statements_of = [&](const std::function<void()>& action) {
            const auto start = database.statements();
            action();
            return database.statements() - start;
        };
        // A place in numbers a coordinate really has: more than six decimals, a yaw that is not a whole number.
        const ParkedAt parked{-613714.1570360106, 383657.67292763636, 12405.0923035625, 213.5, ParkedAt::kGround};

        const auto rows = [&] {
            const auto table = database.session().exec(
                "select vehicle_guid || ':' || state || ':' || vehicle_type || ':' || stabled_node || ':' || coalesce(parked_x::text, '-') || ':' || coalesce(vehicle_mode::text, '-') || ':' ||"
                "       (select count(*) from item.stabled_vehicle_parts p where p.vehicle_guid = v.vehicle_guid) || ':' || (select count(*) from item.stabled_vehicle_crates c where c.vehicle_guid = v.vehicle_guid)"
                "  from player.stabled_vehicles v order by vehicle_guid");
            std::string out;
            for (int row = 0; row < table.rows(); ++row) out += table.text(row, 0) + ",";
            return out;
        };
        const auto seen = [&]() -> Seen { return {rows(), count_of(database, "select count(*) from item.instances"), stored.vehicles(jana)}; };
        const auto row_of = [&](const std::string& guid) {
            return database.session().exec("select state, stabled_node, vehicle_type, parked_x, parked_y, parked_z, parked_yaw_deg, vehicle_mode, deploy_item_id, deploy_x, deploy_due_at from player.stabled_vehicles where vehicle_guid = $1", {guid});
        };
        // A vehicle of `character`, Stabled at `node` (a vehicle bought and kept in the stable): an Active row put into the stable by hand.
        const auto stabled_at = [&](const std::string& character, uint64_t first, uint64_t node, uint8_t state = StabledVehicle::kStabled) {
            const auto vehicle = wagon(first, 0, parked);
            store.add_active(character, vehicle);
            database.session().exec("update player.stabled_vehicles set state = $2::smallint, stabled_node = $3::numeric, parked_x = null, parked_y = null, parked_z = null, parked_yaw_deg = null, vehicle_mode = null"
                                    " where vehicle_guid = $1", {vehicle.guid, std::to_string(state), std::to_string(node)});
            return vehicle;
        };

        // ---- the vehicles of the scenes ----
        // Jana's GM wagon, Active, never stabled (node 0), with a crate in its store.
        const StabledVehicle gm = wagon(0x1000, 0, parked);
        store.add_active(jana, gm);
        CrateStore laden = CrateStore::of_size(3, 1);
        laden.slots[1] = crate_n(1);
        store.save_crates(jana, gm.guid, laden);
        // Her launched caravan: bought at Winstead, launched, placed and born there: Active, node Winstead, with two crates.
        const StabledVehicle launched = wagon(0x2000, kWinstead, ParkedAt{-640000.5, 380000.25, 12100.75, 90.0, ParkedAt::kRaft});
        store.add_active(jana, launched);
        CrateStore two = CrateStore::of_size(3, 1);
        two.slots[0] = crate_n(2);
        two.slots[2] = crate_n(3);
        store.save_crates(jana, launched.guid, two);
        // Karl's wagon, and Lena's (not connected).
        const StabledVehicle karls = wagon(0x3000, 0, parked);
        store.add_active(karl, karls);
        const StabledVehicle lenas = wagon(0x4000, 0, parked);
        store.add_active(lena, lenas);
        stored.restore(jana);
        stored.restore(karl);
        check(stored.vehicles(jana).size() == 2 && stored.vehicles(karl).size() == 1 && stored.vehicles(lena).empty(), "(the lists as the login reads them: jana's two, karl's one and none for lena, who is not here)");

        // ---- (a) the transaction: state, node and place, and nothing of the crates and the parts ----
        {
            const auto registered_before = count_of(database, "select count(*) from item.instances");
            const auto crate_places_before = count_of(database, "select count(*) from item.instances where location = 'item.stabled_vehicle_crates'");
            const auto parts_before = count_of(database, "select count(*) from item.instances where location = 'item.stabled_vehicle_parts'");
            check(crate_places_before == 3 && parts_before == 24, "(three crates in the vehicles' rows and four vehicles' parts, each in the registry once)");
            const auto world_before = store.load_world().size();
            const auto result = stored.turn_in_vehicle(jana, gm.guid, kWinstead, kLimit);
            check(result.done && !result.healed && result.why.empty(), "the turn-in is done");
            const auto row = row_of(gm.guid);
            check(row.rows() == 1 && row.integer(0, 0) == StabledVehicle::kStabled && row.unsigned_integer(0, 1) == kWinstead && row.integer(0, 2) == StabledVehicle::kCaravan,
                  "the row says Stabled (1) at Winstead, still a caravan");
            check(row.null(0, 3) && row.null(0, 4) && row.null(0, 5) && row.null(0, 6) && row.null(0, 7), "the parked place and the mode are cleared");
            check(row.null(0, 8) && row.null(0, 9) && row.null(0, 10), "no deploy item and no placement are left");
            check(count_of(database, "select count(*) from item.stabled_vehicle_parts where vehicle_guid = $1", {gm.guid}) == 6, "its six parts are where they were");
            check(count_of(database, "select count(*) from item.stabled_vehicle_crates where vehicle_guid = $1", {gm.guid}) == 1 &&
                      database.session().exec("select instance_id from item.stabled_vehicle_crates where vehicle_guid = $1 and slot = 1", {gm.guid}).text(0, 0) == crate_n(1).id,
                  "its crate is in the same slot of the same vehicle's rows: a turn-in moves no crate");
            check(count_of(database, "select count(*) from item.instances") == registered_before &&
                      count_of(database, "select count(*) from item.instances where location = 'item.stabled_vehicle_crates'") == crate_places_before &&
                      count_of(database, "select count(*) from item.instances where location = 'item.stabled_vehicle_parts'") == parts_before &&
                      count_of(database, "select count(*) from item.instances where instance_id = $1 and location = 'item.stabled_vehicle_crates'", {crate_n(1).id}) == 1,
                  "the registry holds every instance in the one place it held it, and the crate in the vehicle's rows alone");
            check(store.load_world().size() == world_before - 1, "load_world no longer stands it");

            const auto& held = stored.vehicles(jana)[0];
            check(held.guid == gm.guid && held.state == StabledVehicle::kStabled && held.stabled_node == kWinstead && !held.parked && !held.placed && held.deploy_item.empty(), "memory holds it Stabled at Winstead with no place");
            check(held.crates.held() == 1 && held.crates.slots[1] && held.crates.slots[1]->id == crate_n(1).id && held.parts.size() == 6, "with its crate and its six parts");
            // A relog reads the same vehicle back.
            const auto read = store.load(jana);
            check(read.size() == 2 && read[0].guid == gm.guid && read[0].state == held.state && read[0].stabled_node == held.stabled_node && !read[0].parked && read[0].crates.held() == 1 && read[0].parts.size() == 6,
                  "a login's read finds what memory holds");
            check(store.load_vehicle(jana, gm.guid).has_value() && store.load_vehicle(jana, gm.guid)->state == StabledVehicle::kStabled && !store.load_vehicle(jana, karls.guid).has_value(),
                  "load_vehicle reads one of the character's vehicles, and nothing of another's");
            std::cout << "  [ok] a turn-in is one compare-and-set: Stabled at Winstead, no place, its crate and parts where they were, the registry unchanged, and memory and a relog agree\n";
        }

        // ---- (b) a compare-and-set: every other vehicle is refused with everything as it was ----
        {
            LogCapture captured;
            const auto none_moved = [&](const std::string& what, const std::string& character, const std::string& guid, uint64_t node, const std::string& reason) {
                const auto before = seen();
                const auto result = stored.turn_in_vehicle(character, guid, node, kLimit);
                check(!result.done && !result.healed && result.why.find(reason) != std::string::npos, what + ": refused, saying \"" + reason + "\": " + result.why);
                check(seen() == before, what + ": the rows, the registry and the list are as they were");
                check(captured.says(reason), what + ": the log says why");
            };
            none_moved("another character's vehicle", jana, karls.guid, kWinstead, "is not one of");
            none_moved("a guid that is none", jana, id_of(0xdead), kWinstead, "is not one of");
            none_moved("a vehicle the row says is not Active (it is already Stabled at ANOTHER node)", jana, gm.guid, kDhurgrum, "is in state 1, not Active");
            // A vehicle that another process changed behind memory's back: the list still says Active, the row says WaitingDeploy.
            database.session().exec("update player.stabled_vehicles set state = 2 where vehicle_guid = $1", {launched.guid});
            none_moved("a vehicle another process changed to WaitingDeploy", jana, launched.guid, kWinstead, "is in state 2, not Active");
            database.session().exec("update player.stabled_vehicles set state = 5 where vehicle_guid = $1", {launched.guid});
            none_moved("a Destroyed vehicle", jana, launched.guid, kWinstead, "is in state 5, not Active");
            database.session().exec("update player.stabled_vehicles set state = 3, vehicle_type = 2 where vehicle_guid = $1", {launched.guid});
            none_moved("a ship (the boats lane's)", jana, launched.guid, kWinstead, "is not a caravan");
            database.session().exec("update player.stabled_vehicles set vehicle_type = 1 where vehicle_guid = $1", {launched.guid});

            // Before any statement: no character, a guid that is no FGuid, no node.
            const auto sent = statements_of([&] {
                for (const auto& attempt : std::vector<std::function<void()>>{[&] { store.turn_in("", launched.guid, kWinstead, kLimit); },
                                                                              [&] { store.turn_in(jana, "not a guid", kWinstead, kLimit); },
                                                                              [&] { store.turn_in(jana, launched.guid, 0, kLimit); }}) {
                    bool refused = false;
                    try {
                        attempt();
                    } catch (const std::invalid_argument&) {
                        refused = true;
                    }
                    check(refused, "a character with no id, a guid that is none and a turn-in at no node are refused");
                }
            });
            check(sent == 0, "... before any statement is sent");
            {
                const auto before = seen();
                const auto at_no_node = stored.turn_in_vehicle(jana, launched.guid, 0, kLimit);
                check(!at_no_node.done && !at_no_node.healed && !at_no_node.why.empty() && seen() == before, "the persistence refuses a turn-in at no node too, with a reason and without throwing");
            }
            std::cout << "  [ok] another character's vehicle, a guid that is none, one that is not Active, a Destroyed one, a ship and what the tables cannot hold are refused with the rows, the registry and the list as they were\n";
        }

        // ---- (c) the node's limit: the purchase's rule ----
        {
            LogCapture captured;
            // Karl keeps two caravans Stabled at Dhurgrum, one Destroyed there and one at Winstead; his Active wagon is the one to turn in. The limit is 3 here.
            const StabledVehicle k1 = stabled_at(karl, 0x5000, kDhurgrum), k2 = stabled_at(karl, 0x5100, kDhurgrum);
            (void)stabled_at(karl, 0x5200, kDhurgrum, StabledVehicle::kDestroyed);
            (void)stabled_at(karl, 0x5300, kWinstead);
            (void)stabled_at(jana, 0x5400, kDhurgrum);   // ANOTHER character's caravan at the node holds none of karl's places
            const auto turned = [&](uint32_t limit) { return stored.turn_in_vehicle(karl, karls.guid, kDhurgrum, limit); };
            check(!turned(2).done && captured.says("already keeps 2 or more caravans at the node"), "two Stabled at the node and a limit of two: refused, and the reason is the limit");
            check(row_of(karls.guid).integer(0, 0) == StabledVehicle::kActive && stored.vehicles(karl)[0].state == StabledVehicle::kActive, "... the vehicle is still Active in the row and in memory");
            check(turned(3).done, "with a limit of three the Destroyed one holds no place, another character's holds none of his, and the third is the vehicle's own");
            check(row_of(karls.guid).integer(0, 0) == StabledVehicle::kStabled && row_of(karls.guid).unsigned_integer(0, 1) == kDhurgrum, "the vehicle is Stabled at Dhurgrum");
            (void)k1;
            (void)k2;

            // A vehicle launched from the node already holds its slot there (the purchase counts every caravan kept at the node, whatever its state): the others fill the node to the limit less one.
            const StabledVehicle home = wagon(0x6000, kWinstead, parked);
            store.add_active(karl, home);
            stored.restore(karl);
            check(!stored.turn_in_vehicle(karl, home.guid, kWinstead, 1).done, "a limit of one, and the character's Stabled caravan at Winstead holds the place: refused, though this vehicle's own node is Winstead too");
            check(stored.turn_in_vehicle(karl, home.guid, kWinstead, 2).done, "a limit of two: the Stabled one and this vehicle -- which was launched from Winstead and holds its place there already, not twice -- are two");
            std::cout << "  [ok] the node's limit counts the character's caravans kept there that are not Destroyed, other than the one turned in: at the limit it is refused, below it -- the vehicle's own place at its launch node included -- it is done\n";
        }

        // ---- (d) idempotent ----
        {
            LogCapture captured;
            const auto before = seen();
            const auto again = stored.turn_in_vehicle(jana, gm.guid, kWinstead, kLimit);
            check(again.done && !again.healed, "a vehicle Stabled at that node already counts as turned in: an earlier try stored it");
            check(seen() == before, "... and nothing changes");
            check(!stored.turn_in_vehicle(jana, gm.guid, kDhurgrum, kLimit).done, "but not at another node");
            std::cout << "  [ok] a turn-in stored by an earlier try is done again without a change, and only at the node it was stored at\n";
        }

        // ---- (e) memory follows the commit; an owner who is not connected ----
        {
            const auto launched_before = stored.vehicles(jana)[1];
            check(launched_before.guid == launched.guid && launched_before.state == StabledVehicle::kActive && launched_before.parked, "(jana's launched wagon is Active in the list, standing)");
            const auto hold = [&] { return stored.vehicles(jana)[1]; };
            // A refusal changes nothing in memory: the limit of none refuses every turn-in.
            check(!stored.turn_in_vehicle(jana, launched.guid, kWinstead, 0).done && hold() == launched_before, "a refused turn-in leaves the list as it was");
            // The commit, and memory only after it: the list says Active while the statement runs, and Stabled once it has committed.
            std::optional<StabledVehicle> while_running;
            const auto done = stored.turn_in_vehicle(jana, launched.guid, kDhurgrum, kLimit, [&](Session&) { while_running = stored.vehicles(jana)[1]; });
            check(done.done && while_running && while_running->state == StabledVehicle::kActive && while_running->stabled_node == kWinstead && while_running->parked,
                  "memory still holds the vehicle Active, standing, while the transaction runs");
            check(hold().state == StabledVehicle::kStabled && hold().stabled_node == kDhurgrum && !hold().parked && hold().crates.held() == 2 && hold().crates == launched_before.crates,
                  "and Stabled at Dhurgrum with no place and both crates after the commit");

            // Lena is not connected: no list, the row is turned in all the same, and a login reads it.
            const auto offline = stored.turn_in_vehicle(lena, lenas.guid, kWinstead, kLimit);
            check(offline.done && stored.vehicles(lena).empty() && row_of(lenas.guid).integer(0, 0) == StabledVehicle::kStabled && row_of(lenas.guid).unsigned_integer(0, 1) == kWinstead,
                  "an owner the server holds no list of is turned in all the same: the row says Stabled at Winstead, and the list stays empty");
            stored.restore(lena);
            check(stored.vehicles(lena).size() == 1 && stored.vehicles(lena)[0].state == StabledVehicle::kStabled && stored.vehicles(lena)[0].stabled_node == kWinstead, "her next login reads it");
            std::cout << "  [ok] memory holds the vehicle Active until the commit and Stabled after it; a refusal changes nothing; an owner who is not connected is turned in from the row\n";
        }

        // ---- (f) an unknown outcome ----
        {
            LogCapture captured;
            const auto unknown = [] { return DatabaseError("server closed the connection unexpectedly"); };
            // The vehicle to turn in: Jana's new GM wagon, with a crate.
            const StabledVehicle fresh = wagon(0x7000, 0, parked);
            store.add_active(jana, fresh);
            CrateStore one = CrateStore::of_size(3, 1);
            one.slots[0] = crate_n(4);
            store.save_crates(jana, fresh.guid, one);
            stored.restore(jana);
            const auto mine = [&]() -> const StabledVehicle& {
                for (const auto& vehicle : stored.vehicles(jana))
                    if (vehicle.guid == fresh.guid) return vehicle;
                throw std::runtime_error("the vehicle is not in the list");
            };
            // (1) The transaction did NOT commit and the answer is a failure with no SQLSTATE: the row is read again, still Active, and the turn-in did not happen.
            {
                const auto before = seen();
                const auto result = stored.turn_in_vehicle(jana, fresh.guid, kWinstead, kLimit, [&](Session&) { throw unknown(); });
                check(result.healed && !result.done && !result.why.empty() && !result.unresolved, "an unknown outcome that the database says did not commit: healed, and the turn-in did not happen");
                check(captured.says("outcome unknown, re-read") && captured.says("the database says it is in state 3 at node 0x0, so the turn-in did not happen"), "the log says the outcome was unknown and what the database said: " + captured.text());
                check(row_of(fresh.guid).integer(0, 0) == StabledVehicle::kActive && mine().state == StabledVehicle::kActive && mine().parked && seen() == before, "the row, the registry and the list are as they were");
            }
            // (2) The transaction COMMITTED and its answer was lost: the hook commits the transaction itself and then fails, as a connection that died around the COMMIT does.
            {
                const auto result = stored.turn_in_vehicle(jana, fresh.guid, kWinstead, kLimit, [&](Session& session) {
                    session.exec("COMMIT");
                    throw unknown();
                });
                check(result.healed && result.done && result.why.empty() && !result.unresolved, "an unknown outcome that the database says committed: healed, and the turn-in happened");
                check(captured.says("the database says it is in state 1 at node 0x62d024b45678, so the turn-in happened"), "the log says so");
                check(row_of(fresh.guid).integer(0, 0) == StabledVehicle::kStabled && mine().state == StabledVehicle::kStabled && mine().stabled_node == kWinstead && !mine().parked && mine().crates.held() == 1,
                      "the list adopts what the database holds: Stabled at Winstead, with its crate");
            }
            // (3) A verdict of the server -- a SQLSTATE of its own -- is a rollback and is not healed, and neither are the store's own refusals.
            {
                const StabledVehicle again = wagon(0x8000, 0, parked);
                store.add_active(jana, again);
                stored.restore(jana);
                const auto before = seen();
                LogCapture quiet;
                const auto verdict = stored.turn_in_vehicle(jana, again.guid, kWinstead, kLimit, [&](Session&) { throw DatabaseError("deadlock detected", "40P01"); });
                check(!verdict.healed && !verdict.done && !verdict.unresolved && seen() == before && !quiet.says("outcome unknown"), "a SQLSTATE of the server's own is a definite refusal: not healed, not unresolved, nothing changed");
                const auto gone = stored.turn_in_vehicle(jana, id_of(0x9999), kWinstead, kLimit);
                check(!gone.healed && !gone.done && !gone.unresolved && !quiet.says("outcome unknown"), "the store's own refusal is not healed either");
                // The classes that say the connection or the server went away ARE unknown: a pooler or a dying backend can say them after the COMMIT.
                const auto lost = stored.turn_in_vehicle(jana, again.guid, kWinstead, kLimit, [&](Session&) { throw DatabaseError("terminating connection", "57P01"); });
                check(lost.healed && !lost.done && !lost.unresolved && quiet.says("outcome unknown, re-read"), "a 57 class is an unknown outcome, healed");
            }
            // (4) The vehicle is gone from the database behind the transaction's back: the list lets go of it.
            {
                const StabledVehicle doomed = wagon(0xa000, 0, parked);
                store.add_active(jana, doomed);
                stored.restore(jana);
                check(stored.vehicles(jana).size() > 0, "(the list holds it)");
                const auto result = stored.turn_in_vehicle(jana, doomed.guid, kWinstead, kLimit, [&](Session& session) {
                    session.exec("delete from player.stabled_vehicles where vehicle_guid = $1", {doomed.guid});
                    session.exec("COMMIT");
                    throw unknown();
                });
                check(result.healed && !result.done && !result.unresolved && result.why == "the vehicle is gone from the database", "an unknown outcome whose vehicle is gone: healed, refused, and the reason says so");
                for (const auto& vehicle : stored.vehicles(jana)) check(vehicle.guid != doomed.guid, "the list let go of the vehicle");
            }
            // (5) The database cannot be read again either (a crate row the tables hold and a vehicle's read refuses -- a creation state the domain rejects -- stands for it): the answer is UNRESOLVED (the reviewer review CR4b).
            // It is not a refusal -- `done()` and `healed` are false, as a refusal's are --, because the transaction MAY have committed: the hook below commits it itself, and the row says Stabled while memory holds nothing.
            {
                const auto poison = [&](const std::string& guid) {
                    database.session().exec("insert into item.stabled_vehicle_crates (vehicle_guid, slot, instance_id, item_id, variation_id, quality, durability, creation_time) values ($1, 2, $2, 1, 0, 1, 0, 0)",
                                            {guid, id_of(0xbad)});
                };
                const auto unpoison = [&] { database.session().exec("delete from item.stabled_vehicle_crates where instance_id = $1", {id_of(0xbad)}); };
                const StabledVehicle committed = wagon(0xb000, 0, parked), refused = wagon(0xc000, 0, parked);
                store.add_active(jana, committed);
                store.add_active(jana, refused);
                stored.restore(jana);
                // (a) the transaction committed (the hook commits it), the answer is lost and the database cannot be read: the row says Stabled, the answer says unresolved.
                {
                    LogCapture loud;
                    const auto result = stored.turn_in_vehicle(jana, committed.guid, kWinstead, kLimit, [&](Session& session) {
                        poison(committed.guid);
                        session.exec("COMMIT");
                        throw unknown();
                    });
                    check(result.unresolved && !result.healed && !result.done && !result.why.empty(), "a committed turn-in whose answer is lost and whose row cannot be read: unresolved, not done, not healed");
                    check(row_of(committed.guid).integer(0, 0) == StabledVehicle::kStabled && row_of(committed.guid).unsigned_integer(0, 1) == kWinstead, "and the transaction DID commit: the row says Stabled at Winstead");
                    check(!stored.vehicles_restored(jana) && stored.vehicles(jana).empty() && loud.says("outcome unknown and the database cannot be read again") && loud.says("held as not read until its next login"),
                          "memory holds nothing of the character's vehicles (the gate is closed), and the log says so");
                }
                // (b) the transaction did NOT commit (the hook only fails) and the database cannot be read: the SAME answer -- nothing here can tell the two apart; that is what `unresolved` is.
                {
                    // The read that settles a turn-in whose outcome could not be read is the persistence's own re-read of the vehicles (`reread_vehicles`, what CaravanService::settle_turn_in asks): refused while the database
                    // cannot be read -- false, nothing held --, and once it can, it reads them again and opens the gate.
                    check(!stored.reread_vehicles(jana) && !stored.vehicles_restored(jana) && stored.vehicles(jana).empty(), "(the poisoned row is refused by the re-read too: false, nothing held)");
                    unpoison();
                    check(stored.reread_vehicles(jana) && stored.vehicles_restored(jana) && stored.vehicles(jana).size() > 2, "(the poison is gone: the re-read works and the gate is open again)");
                    poison(refused.guid);
                    const auto result = stored.turn_in_vehicle(jana, refused.guid, kWinstead, kLimit, [&](Session&) { throw unknown(); });
                    check(result.unresolved && !result.healed && !result.done && row_of(refused.guid).integer(0, 0) == StabledVehicle::kActive, "an outcome that did not commit and cannot be read: the same unresolved answer, the row still Active");
                }
                unpoison();
                stored.restore(jana);
                check(stored.vehicles_restored(jana), "the next login's restore reads them again");
                bool found_committed = false, found_refused = false;
                for (const auto& vehicle : stored.vehicles(jana)) {
                    if (vehicle.guid == committed.guid) found_committed = vehicle.state == StabledVehicle::kStabled && vehicle.stabled_node == kWinstead;
                    if (vehicle.guid == refused.guid) found_refused = vehicle.state == StabledVehicle::kActive;
                }
                check(found_committed && found_refused, "and finds each vehicle as the database holds it: the committed one Stabled at Winstead, the other Active");
            }
            std::cout << "  [ok] an unknown outcome is read again once: the list adopts what the database holds -- committed or not --, a verdict of the server and the store's own refusals are not healed, and a vehicle that is gone leaves the list\n";
        }
        // Logout returns to the existing home, including node 0, without the node's delivery/reward path.
        {
            const StabledVehicle unhomed = wagon(0x110000, 0, parked);
            const StabledVehicle homed = wagon(0x120000, kWinstead, parked);
            store.add_active(jana, unhomed);
            store.add_active(jana, homed);
            CrateStore cargo = CrateStore::of_size(3, 1);
            cargo.slots[2] = crate_n(101);
            store.save_crates(jana, unhomed.guid, cargo);
            stored.restore(jana);
            const auto held = [&](const std::string& guid) -> const StabledVehicle& {
                for (const auto& vehicle : stored.vehicles(jana))
                    if (vehicle.guid == guid) return vehicle;
                throw std::runtime_error("the logout vehicle is not in the list");
            };
            const auto before = held(unhomed.guid);
            const auto registry_before = count_of(database, "select count(*) from item.instances");
            const auto world_before = store.load_world().size();
            const auto normal = stored.turn_in_vehicle(jana, unhomed.guid, 0, kLimit);
            check(!normal.done && !normal.healed && held(unhomed.guid) == before,
                  "ordinary turn-in still refuses node 0 without changing the vehicle");
            const auto returned = stored.restable_vehicle_after_logout(jana, unhomed.guid, 0);
            check(returned.done && !returned.healed && !returned.unresolved && returned.why.empty(),
                  "a GM caravan restables at its existing node 0 after logout");
            const auto row = row_of(unhomed.guid);
            check(row.integer(0, 0) == StabledVehicle::kStabled && row.unsigned_integer(0, 1) == 0 &&
                      row.null(0, 3) && row.null(0, 4) && row.null(0, 5) && row.null(0, 6) && row.null(0, 7) &&
                      row.null(0, 8) && row.null(0, 9) && row.null(0, 10),
                  "logout clears parked/deploy state without inventing a home node");
            const auto saved = store.load_vehicle(jana, unhomed.guid);
            check(saved && held(unhomed.guid).state == StabledVehicle::kStabled && !held(unhomed.guid).parked &&
                      held(unhomed.guid).crates == before.crates && held(unhomed.guid).parts == before.parts &&
                      saved->crates == before.crates && saved->parts == before.parts,
                  "logout preserves every cargo slot and part in memory and in the database");
            check(count_of(database, "select count(*) from item.instances") == registry_before && store.load_world().size() == world_before - 1,
                  "logout keeps the item registry unchanged and excludes the caravan from world restoration");
            const auto again = stored.restable_vehicle_after_logout(jana, unhomed.guid, 0);
            check(again.done && !again.healed && count_of(database, "select count(*) from item.instances") == registry_before,
                  "a logout restable whose answer was lost is idempotent");

            const auto homed_before = held(homed.guid);
            const auto wrong_owner = stored.restable_vehicle_after_logout(karl, homed.guid, kWinstead);
            const auto wrong_home = stored.restable_vehicle_after_logout(jana, homed.guid, kDhurgrum);
            check(!wrong_owner.done && !wrong_owner.healed && !wrong_home.done && !wrong_home.healed &&
                      held(homed.guid) == homed_before && row_of(homed.guid).integer(0, 0) == StabledVehicle::kActive &&
                      row_of(homed.guid).unsigned_integer(0, 1) == kWinstead,
                  "logout refuses another owner's caravan and a different home without changing either row or cache");
            check(stored.restable_vehicle_after_logout(jana, homed.guid, kWinstead).done &&
                      held(homed.guid).state == StabledVehicle::kStabled && held(homed.guid).stabled_node == kWinstead,
                  "a launched caravan returns to its existing home slot after logout");
            std::cout << "  [ok] logout restables at the existing home, including node 0, preserves cargo and parts, and is idempotent\n";
        }
        std::cout << "test_vehicle_turn_in: all checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "test_vehicle_turn_in: FAILED: " << error.what() << "\n";
        return 1;
    }
}
