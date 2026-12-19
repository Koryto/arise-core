// What DESTROYING a wagon is in the database (docs/caravans-kill.md, docs/persistence.md "Stabled vehicles"): StabledVehicleStore::destroy and CharacterPersistence::destroy_vehicle -- an Active caravan
// becomes Destroyed (state 5), its parked place cleared and its crates taken out of the database, in ONE transaction. In production `drop_wagon_cargo` calls it, after it has laid every crate on the ground.
//
//   (a) THE TRANSACTION: state 5 and the parked place cleared as a turn-in clears it, the crates' rows deleted and with each row the registry's entry of its instance (migration 31) -- all before the commit, and nothing of it seen by
//       another connection until then; the parts, the node and every other wagon's, character's and part's rows and registry entries exactly where they were; memory follows the commit (Destroyed, no place, an empty store) and a relog
//       reads the same vehicle; `load_world` does not stand it -- neither a row this transaction made nor a Destroyed row an older writer left with its place -- and a reset does not delete it;
//   (b) IT IS IDEMPOTENT: a wagon that is Destroyed already is the destroy having been stored by an earlier try and answers done, with nothing changed and the hook not run again;
//   (c) A COMPARE-AND-SET: a Stabled wagon (its crates kept), one that is WaitingDeploy, a ship, another character's, a guid that is none are refused with the rows, the registry and the list as they were, and the reason says which;
//       what the tables cannot hold is refused before any statement is sent;
//   (d) AN OWNER WHO IS NOT CONNECTED is destroyed all the same, keyed by the character id alone: no list, no login gate (a character whose vehicles are held as not read included);
//   (e) THE SLOT IS FREED: a Destroyed wagon holds no place at its node -- the character's list and a turn-in's limit count it for nothing -- so the next wagon takes the place;
//   (f) THE CRATES' INSTANCES ARE FREE: an instance that was in the destroyed wagon's store may sit in another wagon's store at once (the registry refuses a second place, 23505, so a row left behind would show);
//   (g) AN UNKNOWN OUTCOME is read again once, as a turn-in's is: did not commit, committed and the answer was lost, the row gone, the server's own verdict (not healed), and a database that cannot be read again (unresolved --
//       and a retry of the destroy is then safe, the row answering done).
//
// Needs the operator's database: set AOC_DATABASE_URL to run it (it exits 77, ctest's "skipped", without). It works in a database of its own (aoc::test::OwnDatabase, pg_test_schema.h). Every check throws rather than assert()s, so a
// failed one still leaves through OwnDatabase's destructor, which drops the database.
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

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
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
constexpr uint64_t kWinstead = 0x62d024b45678ULL;
constexpr uint64_t kCrate = 0x5429e85c4d73002dULL;   // Crate_Construction_Gathering_Lumberjacking: the crate of the live rounds

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

template <class Error, class F>
bool throws(F&& action) {
    try {
        action();
    } catch (const Error&) {
        return true;
    }
    return false;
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

// The crate store of the Basic caravan's grid (3 x 1) with the n-th crate in each named slot.
CrateStore crates_with(const std::vector<std::pair<size_t, uint32_t>>& at) {
    CrateStore store = CrateStore::of_size(3, 1);
    for (const auto& [slot, n] : at) store.slots[slot] = crate_n(n);
    return store;
}

// The rows of a vehicle's store as text, "slot:instance" in slot order: what the database holds.
std::string rows_of(Database& database, const std::string& vehicle) {
    const auto rows = database.session().exec("select slot, instance_id from item.stabled_vehicle_crates where vehicle_guid = $1 order by slot", {vehicle});
    std::string out;
    for (int row = 0; row < rows.rows(); ++row) out += (out.empty() ? "" : ",") + std::to_string(rows.integer(row, 0)) + ":" + rows.text(row, 1);
    return out;
}

// Where the registry says `instance` is.
std::string where_is(Database& database, const std::string& instance) {
    return database.session().exec("select coalesce(string_agg(location, ',' order by location), '') from item.instances where instance_id = $1", {instance}).text(0, 0);
}

// The vehicle `CaravanService::spawn` mints for a GM, or one launched from `node` and born there: Active, parked, its guid n and its parts n+1 .. n+6.
StabledVehicle wagon(uint64_t n, uint64_t node, const ParkedAt& parked) {
    uint64_t next = n;
    auto vehicle = VehicleMint::basic_caravan([&next] { return id_of(next++); }, kMade, node);
    check(vehicle.has_value(), "the vehicle is minted");
    vehicle->state = StabledVehicle::kActive;
    vehicle->parked = parked;
    return *vehicle;
}

// What a destroy that fails must not move: the rows of every vehicle (state, type, node, place, mode, parts, crates), the whole registry and the list in memory.
struct Seen {
    std::map<std::string, std::string> rows;
    std::string registry;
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
        std::cout << "test_caravan_destroy_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 77;   // ctest's SKIP_RETURN_CODE (CMakeLists.txt): a run without a database proves nothing and says so
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_caravan_destroy_store");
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
                "select vehicle_guid, state || ':' || vehicle_type || ':' || stabled_node || ':' || coalesce(parked_x::text, '-') || ':' || coalesce(vehicle_mode::text, '-') || ':' ||"
                "       (select count(*) from item.stabled_vehicle_parts p where p.vehicle_guid = v.vehicle_guid) || ':' ||"
                "       coalesce((select string_agg(c.instance_id, '+' order by c.slot) from item.stabled_vehicle_crates c where c.vehicle_guid = v.vehicle_guid), '-')"
                "  from player.stabled_vehicles v order by vehicle_guid");
            std::map<std::string, std::string> out;
            for (int row = 0; row < table.rows(); ++row) out[table.text(row, 0)] = table.text(row, 1);
            return out;
        };
        const auto registry = [&] { return database.session().exec("select coalesce(string_agg(instance_id || '@' || location, ',' order by instance_id), '') from item.instances").text(0, 0); };
        const auto seen = [&]() -> Seen { return {rows(), registry(), stored.vehicles(jana)}; };
        const auto row_of = [&](const std::string& guid) {
            return database.session().exec("select state, stabled_node, vehicle_type, parked_x, parked_y, parked_z, parked_yaw_deg, vehicle_mode, deploy_item_id from player.stabled_vehicles where vehicle_guid = $1", {guid});
        };
        const auto held = [&](const std::string& character, const std::string& guid) -> const StabledVehicle* {
            for (const auto& vehicle : stored.vehicles(character))
                if (vehicle.guid == guid) return &vehicle;
            return nullptr;
        };
        const auto world_guids = [&] {
            std::set<std::string> out;
            for (const auto& standing : store.load_world()) out.insert(standing.vehicle.guid);
            return out;
        };
        const auto registered_at = [&](const std::string& location) { return count_of(database, "select count(*) from item.instances where location = $1", {location}); };
        const std::string crate_place = "item.stabled_vehicle_crates", part_place = "item.stabled_vehicle_parts";
        const auto without = [](std::map<std::string, std::string> all, const std::vector<std::string>& guids) {
            for (const auto& guid : guids) all.erase(guid);
            return all;
        };
        const auto stabled_at_winstead = [&](const std::string& character, const StabledVehicle& vehicle) {
            database.session().exec("update player.stabled_vehicles set state = 1, stabled_node = $2::numeric, parked_x = null, parked_y = null, parked_z = null, parked_yaw_deg = null, vehicle_mode = null"
                                    " where vehicle_guid = $1 and character_id = $3", {vehicle.guid, std::to_string(kWinstead), character});
        };

        // ---- the vehicles of the scenes ----
        // Jana's launched caravan (Active, born at Winstead) with two crates: the one to destroy.
        const StabledVehicle target = wagon(0x1000, kWinstead, parked);
        store.add_active(jana, target);
        store.save_crates(jana, target.guid, crates_with({{0, 1}, {2, 2}}));
        // Her other Active wagon, with a crate: a destroy must not touch it.
        const StabledVehicle bystander = wagon(0x2000, 0, parked);
        store.add_active(jana, bystander);
        store.save_crates(jana, bystander.guid, crates_with({{1, 3}}));
        // Karl's wagon, and Lena's (not connected), each with crates.
        const StabledVehicle karls = wagon(0x3000, 0, parked);
        store.add_active(karl, karls);
        store.save_crates(karl, karls.guid, crates_with({{0, 4}}));
        const StabledVehicle lenas = wagon(0x4000, 0, parked);
        store.add_active(lena, lenas);
        store.save_crates(lena, lenas.guid, crates_with({{0, 5}, {1, 6}}));
        // Jana's caravan in the stable at Winstead, with a crate: a destroy refuses it and keeps everything.
        const StabledVehicle stabled = wagon(0x5000, 0, parked);
        store.add_active(jana, stabled);
        store.save_crates(jana, stabled.guid, crates_with({{0, 7}}));
        stabled_at_winstead(jana, stabled);
        // Her Destroyed row as an older writer left it: state 5 and the place still in the row, no crate. `load_world` must skip it by its STATE.
        const StabledVehicle legacy = wagon(0x6000, 0, parked);
        store.add_active(jana, legacy);
        database.session().exec("update player.stabled_vehicles set state = 5 where vehicle_guid = $1", {legacy.guid});
        stored.restore(jana);
        stored.restore(karl);
        check(stored.vehicles(jana).size() == 4 && stored.vehicles(karl).size() == 1 && stored.vehicles(lena).empty(), "(the lists as the login reads them: jana's four, karl's one and none for lena, who is not here)");
        check(world_guids() == std::set<std::string>{target.guid, bystander.guid, karls.guid, lenas.guid},
              "(the world: the four standing wagons; the Stabled caravan and the Destroyed row with a place left stand nowhere)");
        check(registered_at(crate_place) == 7 && registered_at(part_place) == 36, "(seven crates and six vehicles' parts, each in the registry once)");

        // ---- (a) the transaction ----
        {
            const auto rows_before = rows();
            const auto registry_before = count_of(database, "select count(*) from item.instances");
            check(rows_before.at(target.guid).size() > 0 && rows_of(database, target.guid) == "0:" + crate_n(1).id + ",2:" + crate_n(2).id, "(the target holds its two crates)");
            bool ran = false;
            int64_t in_state = -1, in_crates = -1, other_state = -1, other_crates = -1;
            std::optional<StabledVehicle> in_memory;
            const auto result = stored.destroy_vehicle(jana, target.guid, [&](Session& session) {
                ran = true;
                in_state = session.exec("select state from player.stabled_vehicles where vehicle_guid = $1", {target.guid}).integer(0, 0);
                in_crates = session.exec("select count(*) from item.stabled_vehicle_crates where vehicle_guid = $1", {target.guid}).integer(0, 0);
                other_state = row_of(target.guid).integer(0, 0);   // another connection's view: nothing is committed yet
                other_crates = count_of(database, "select count(*) from item.stabled_vehicle_crates where vehicle_guid = $1", {target.guid});
                in_memory = *held(jana, target.guid);
            });
            check(result.done && !result.healed && !result.unresolved && result.why.empty(), "the destroy is done");
            check(ran && in_state == StabledVehicle::kDestroyed && in_crates == 0, "the transaction has the state at 5 and the crates deleted when the hook runs, before its commit");
            check(other_state == StabledVehicle::kActive && other_crates == 2, "... and another connection still sees the wagon Active with both crates until the commit");
            check(in_memory && in_memory->state == StabledVehicle::kActive && in_memory->parked && in_memory->crates.held() == 2, "... and memory still holds it Active, standing, with both crates");

            const auto row = row_of(target.guid);
            check(row.rows() == 1 && row.integer(0, 0) == StabledVehicle::kDestroyed && row.integer(0, 0) == 5 && row.unsigned_integer(0, 1) == kWinstead && row.integer(0, 2) == StabledVehicle::kCaravan,
                  "the row says Destroyed (5), still a caravan, its node kept");
            check(row.null(0, 3) && row.null(0, 4) && row.null(0, 5) && row.null(0, 6) && row.null(0, 7) && row.null(0, 8), "the parked place and the mode are cleared, and there is no deploy item");
            check(count_of(database, "select count(*) from item.stabled_vehicle_parts where vehicle_guid = $1", {target.guid}) == 6, "its six parts are where they were");
            check(rows_of(database, target.guid).empty() && count_of(database, "select count(*) from item.stabled_vehicle_crates where vehicle_guid = $1", {target.guid}) == 0, "no crate row is left");
            check(where_is(database, crate_n(1).id).empty() && where_is(database, crate_n(2).id).empty(), "and neither crate's instance is in the registry: it is in no place of the database");
            check(count_of(database, "select count(*) from item.instances") == registry_before - 2 && registered_at(crate_place) == 5 && registered_at(part_place) == 36,
                  "the registry lost exactly the two crates: the five other crates and all thirty-six parts are registered as before");
            check(without(rows(), {target.guid}) == without(rows_before, {target.guid}), "no other vehicle's row, part or crate moved");
            check(rows_of(database, bystander.guid) == "1:" + crate_n(3).id && rows_of(database, karls.guid) == "0:" + crate_n(4).id && rows_of(database, stabled.guid) == "0:" + crate_n(7).id &&
                      rows_of(database, lenas.guid) == "0:" + crate_n(5).id + ",1:" + crate_n(6).id,
                  "the other wagons, the other characters' and the Stabled one's crates are the rows they were");
            for (const uint32_t n : {3u, 4u, 5u, 6u, 7u}) check(where_is(database, crate_n(n).id) == crate_place, "crate " + std::to_string(n) + " is in the registry once, in the crates' table");

            const auto* now = held(jana, target.guid);
            check(now && now->state == StabledVehicle::kDestroyed && !now->parked && !now->placed && now->deploy_item.empty() && now->stabled_node == kWinstead, "memory holds it Destroyed with no place");
            check(now->crates.held() == 0 && now->crates == aoc::net::empty_crate_store(now->template_id) && now->parts.size() == 6, "with an empty store of the template's grid and its six parts");
            check(!now->kept_at(kWinstead) && !now->awaits_placement() && aoc::net::launch_node_of(stored.vehicles(jana)) == 0, "it keeps no place at its node, awaits no placement and names no launch node");
            // A relog reads the same vehicle back.
            const auto read = store.load(jana);
            const auto found = std::find_if(read.begin(), read.end(), [&](const StabledVehicle& vehicle) { return vehicle.guid == target.guid; });
            check(found != read.end() && *found == *now, "a login's read finds exactly what memory holds");
            check(store.load_vehicle(jana, target.guid).has_value() && store.load_vehicle(jana, target.guid)->state == StabledVehicle::kDestroyed, "load_vehicle reads it Destroyed");

            // It stands nowhere: the row this transaction made, and the Destroyed row an older writer left with its place -- by the state alone.
            check(world_guids() == std::set<std::string>{bystander.guid, karls.guid, lenas.guid}, "load_world no longer stands it, and never stood the Destroyed row that kept its place");
            check(!row_of(legacy.guid).null(0, 3) && row_of(legacy.guid).integer(0, 0) == StabledVehicle::kDestroyed, "(the older row does keep its place: it is skipped for its state)");
            // A reset does not delete it: a Destroyed row stays (docs/caravans.md M7.4 slice 5 part 1).
            check(store.remove_in_the_world(jana, {target.guid, legacy.guid}).empty() && rows().count(target.guid) == 1 && rows().count(legacy.guid) == 1, "a reset does not delete a Destroyed row");
            std::cout << "  [ok] a destroy is one compare-and-set: Destroyed, no place, its crates and their registry entries gone in the same commit, every other row and instance where it was, and memory, a relog and load_world agree\n";
        }

        // ---- (b) idempotent ----
        {
            LogCapture captured;
            const auto before = seen();
            bool ran = false;
            const auto again = stored.destroy_vehicle(jana, target.guid, [&](Session&) { ran = true; });
            check(again.done && !again.healed && !again.unresolved && again.why.empty() && !ran, "a wagon Destroyed already counts as destroyed: an earlier try stored it, and the hook is not run again");
            check(seen() == before, "... and nothing changes");
            store.destroy(jana, target.guid);   // the store's own answer: it returns
            check(seen() == before, "the store answers the same, and changes nothing");
            std::cout << "  [ok] a destroy stored by an earlier try is done again without a change\n";
        }

        // ---- (c) a compare-and-set: every other vehicle is refused with everything as it was ----
        {
            LogCapture captured;
            const auto none_moved = [&](const std::string& what, const std::string& character, const std::string& guid, const std::string& reason) {
                const auto before = seen();
                const auto result = stored.destroy_vehicle(character, guid);
                check(!result.done && !result.healed && !result.unresolved && result.why.find(reason) != std::string::npos, what + ": refused, saying \"" + reason + "\": " + result.why);
                check(seen() == before, what + ": the rows, the registry and the list are as they were");
                check(captured.says(reason), what + ": the log says why");
            };
            none_moved("a Stabled wagon", jana, stabled.guid, "is in state 1, not Active");
            check(rows_of(database, stabled.guid) == "0:" + crate_n(7).id && where_is(database, crate_n(7).id) == crate_place && row_of(stabled.guid).integer(0, 0) == StabledVehicle::kStabled,
                  "... the Stabled wagon keeps its crate and its state");
            none_moved("another character's wagon", jana, karls.guid, "is not one of");
            none_moved("a guid that is none", jana, id_of(0xdead), "is not one of");
            none_moved("another character asking for jana's Destroyed wagon", karl, target.guid, "is not one of");
            // A vehicle that another process changed behind memory's back: the list still says Active.
            database.session().exec("update player.stabled_vehicles set state = 2 where vehicle_guid = $1", {bystander.guid});
            none_moved("a vehicle another process changed to WaitingDeploy", jana, bystander.guid, "is in state 2, not Active");
            database.session().exec("update player.stabled_vehicles set state = 3, vehicle_type = 2 where vehicle_guid = $1", {bystander.guid});
            none_moved("a ship (the boats lane's)", jana, bystander.guid, "is not a caravan");
            database.session().exec("update player.stabled_vehicles set vehicle_type = 1 where vehicle_guid = $1", {bystander.guid});
            check(rows_of(database, bystander.guid) == "1:" + crate_n(3).id, "(the bystander is Active again and holds its crate)");

            // The store's own refusal is a VehicleWriteRefused, and the tables' limits are refused before any statement is sent.
            check(throws<VehicleWriteRefused>([&] { store.destroy(jana, stabled.guid); }) && throws<VehicleWriteRefused>([&] { store.destroy(jana, karls.guid); }), "the store refuses with a VehicleWriteRefused");
            const auto sent = statements_of([&] {
                for (const auto& attempt : std::vector<std::function<void()>>{[&] { store.destroy("", bystander.guid); }, [&] { store.destroy(jana, "not a guid"); }})
                    check(throws<std::invalid_argument>(attempt), "a character with no id and a guid that is none are refused");
            });
            check(sent == 0, "... before any statement is sent");
            {
                const auto before = seen();
                const auto none = stored.destroy_vehicle("", bystander.guid);
                check(!none.done && !none.healed && !none.unresolved && !none.why.empty() && seen() == before, "the persistence refuses a character with no id too, with a reason and without throwing");
            }
            std::cout << "  [ok] a Stabled wagon, one that is WaitingDeploy, a ship, another character's, a Destroyed one asked by another and a guid that is none are refused with the rows, the registry and the list as they were\n";
        }

        // ---- (d) an owner who is not connected ----
        {
            check(stored.vehicles(lena).empty() && !stored.vehicles_restored(lena), "(the server holds no list of lena)");
            check(!stored.vehicles_held_as_not_read(lena), "(and holds her vehicles as not read no more than it has read them: a character this process never read is no closed gate)");
            const auto result = stored.destroy_vehicle(lena, lenas.guid);
            check(result.done && !result.healed && !result.unresolved && result.why.empty(), "an owner who is not connected is destroyed all the same");
            const auto row = row_of(lenas.guid);
            check(row.integer(0, 0) == StabledVehicle::kDestroyed && row.null(0, 3) && row.null(0, 7), "the row says Destroyed with no place");
            check(rows_of(database, lenas.guid).empty() && where_is(database, crate_n(5).id).empty() && where_is(database, crate_n(6).id).empty(), "her two crates left the database");
            check(stored.vehicles(lena).empty() && !stored.vehicles_restored(lena), "the server still holds no list of her: none is made");
            stored.restore(lena);
            check(stored.vehicles(lena).size() == 1 && stored.vehicles(lena)[0].state == StabledVehicle::kDestroyed && stored.vehicles(lena)[0].crates.held() == 0 && !stored.vehicles(lena)[0].parked,
                  "her next login reads it Destroyed, empty and standing nowhere");

            // The login gate is not asked either: a character whose vehicles are held as not read is destroyed all the same.
            const StabledVehicle gated = wagon(0x7000, 0, parked);
            store.add_active(karl, gated);
            store.save_crates(karl, gated.guid, crates_with({{1, 8}}));
            stored.restore(karl);
            stored.mark_vehicle_crates_unread(karl);
            check(!stored.vehicles_restored(karl) && stored.vehicles_held_as_not_read(karl), "(karl's vehicles are held as not read: the gate is closed, and the character's)");
            const auto closed = stored.destroy_vehicle(karl, gated.guid);
            check(closed.done && row_of(gated.guid).integer(0, 0) == StabledVehicle::kDestroyed && rows_of(database, gated.guid).empty() && where_is(database, crate_n(8).id).empty(),
                  "a destroy needs no login gate: the row is Destroyed and its crate is out of the database");
            check(!stored.vehicles_restored(karl) && stored.vehicles(karl).empty(), "... and the gate stays closed, no list is invented");
            stored.restore(karl);
            const auto* his = held(karl, karls.guid);
            const auto* dead = held(karl, gated.guid);
            check(stored.vehicles_restored(karl) && !stored.vehicles_held_as_not_read(karl) && his && his->state == StabledVehicle::kActive && his->crates.held() == 1 && dead && dead->state == StabledVehicle::kDestroyed && dead->crates.held() == 0,
                  "the next read finds each wagon as the database holds it: his own Active with its crate, the other Destroyed and empty");
            // A hold on a character this process has not read at all is recorded as well: the gate is the character's (a recovery read that failed for an owner who is offline holds it so), and the next restore opens it.
            const std::string unread = "00000000000000000000000000009999";
            check(!stored.vehicles_held_as_not_read(unread), "(a character nothing has touched is no closed gate)");
            stored.mark_vehicle_crates_unread(unread);
            check(stored.vehicles_held_as_not_read(unread) && !stored.vehicles_restored(unread), "a hold on a character never read is recorded: the gate is closed, and is the character's");
            std::cout << "  [ok] an owner who is not connected -- and one whose vehicles are held as not read -- is destroyed from the row, keyed by the character id\n";
        }

        // ---- (e) the slot is freed ----
        {
            const uint32_t limit = 2;
            const StabledVehicle home = wagon(0x8000, kWinstead, parked);    // launched from Winstead and born there: its place at the node is its slot
            const StabledVehicle kept = wagon(0x8100, 0, parked);            // a caravan kept in the stable at Winstead
            const StabledVehicle gm = wagon(0x8200, 0, parked);              // an Active wagon, to be turned in at Winstead
            store.add_active(karl, home);
            store.add_active(karl, kept);
            store.add_active(karl, gm);
            stabled_at_winstead(karl, kept);
            stored.restore(karl);
            const auto places = [&] {
                size_t n = 0;
                for (const auto& vehicle : stored.vehicles(karl))
                    if (vehicle.kept_at(kWinstead)) ++n;   // the rule the Caravan Master's list and purchase count by
                return n;
            };
            check(places() == 2, "(karl keeps two caravans at Winstead: the launched one and the Stabled one)");
            const auto full = stored.turn_in_vehicle(karl, gm.guid, kWinstead, limit);
            check(!full.done && full.why.find("already keeps 2 or more caravans") != std::string::npos, "at the limit a turn-in at Winstead is refused");
            check(stored.destroy_vehicle(karl, home.guid).done && held(karl, home.guid)->state == StabledVehicle::kDestroyed, "the launched wagon is destroyed");
            check(places() == 1, "the character's list holds one place at Winstead now: a Destroyed wagon keeps none");
            const auto taken = stored.turn_in_vehicle(karl, gm.guid, kWinstead, limit);
            check(taken.done && row_of(gm.guid).integer(0, 0) == StabledVehicle::kStabled && places() == 2, "the next wagon takes the freed place: its turn-in at Winstead is done, and the node is full again");
            std::cout << "  [ok] a Destroyed wagon holds no place at its node: the list does not count it and a turn-in at the limit is done after it\n";
        }

        // ---- (f) the crates' instances are free ----
        {
            check(where_is(database, crate_n(1).id).empty() && where_is(database, crate_n(2).id).empty(), "(the destroyed wagon's crates are in no place)");
            store.save_crates(jana, bystander.guid, crates_with({{0, 1}, {1, 3}, {2, 2}}));   // would be a 23505 at COMMIT if a row of the destroyed wagon still held them
            check(rows_of(database, bystander.guid) == "0:" + crate_n(1).id + ",1:" + crate_n(3).id + ",2:" + crate_n(2).id && where_is(database, crate_n(1).id) == crate_place && where_is(database, crate_n(2).id) == crate_place,
                  "an instance of the destroyed wagon's store is in another wagon's store, once in the registry");
            store.save_crates(jana, bystander.guid, crates_with({{1, 3}}));   // back as it was
            stored.restore(jana);
            std::cout << "  [ok] the destroyed wagon's crate instances may sit in another wagon's store at once: no row or registry entry is left behind\n";
        }

        // ---- (g) an unknown outcome ----
        {
            LogCapture captured;
            const auto unknown = [] { return DatabaseError("server closed the connection unexpectedly"); };
            const auto make = [&](uint64_t n, uint32_t crate) {
                const StabledVehicle vehicle = wagon(n, 0, parked);
                store.add_active(jana, vehicle);
                store.save_crates(jana, vehicle.guid, crates_with({{0, crate}}));
                stored.restore(jana);
                return vehicle;
            };
            // (1) The transaction did NOT commit and the answer is a failure with no SQLSTATE: the row is read again, still Active with its crate, and the destroy did not happen; a retry then does it.
            {
                const StabledVehicle fresh = make(0x9000, 9);
                const auto before = seen();
                const auto result = stored.destroy_vehicle(jana, fresh.guid, [&](Session&) { throw unknown(); });
                check(result.healed && !result.done && !result.why.empty() && !result.unresolved, "an unknown outcome that the database says did not commit: healed, and the destroy did not happen");
                check(captured.says("outcome unknown, re-read") && captured.says("so the destruction did not happen"), "the log says the outcome was unknown and what the database said: " + captured.text());
                check(row_of(fresh.guid).integer(0, 0) == StabledVehicle::kActive && rows_of(database, fresh.guid) == "0:" + crate_n(9).id && held(jana, fresh.guid)->state == StabledVehicle::kActive && seen() == before,
                      "the row, its crate, the registry and the list are as they were");
                const auto retried = stored.destroy_vehicle(jana, fresh.guid);
                check(retried.done && !retried.healed && row_of(fresh.guid).integer(0, 0) == StabledVehicle::kDestroyed && rows_of(database, fresh.guid).empty() && where_is(database, crate_n(9).id).empty(),
                      "the retry does it");
            }
            // (2) The transaction COMMITTED and its answer was lost: the hook commits it itself and then fails, as a connection that died around the COMMIT does.
            {
                const StabledVehicle fresh = make(0xa000, 10);
                const auto result = stored.destroy_vehicle(jana, fresh.guid, [&](Session& session) {
                    session.exec("COMMIT");
                    throw unknown();
                });
                check(result.healed && result.done && result.why.empty() && !result.unresolved, "an unknown outcome that the database says committed: healed, and the destroy happened");
                check(captured.says("so the destruction happened"), "the log says so");
                const auto* now = held(jana, fresh.guid);
                check(row_of(fresh.guid).integer(0, 0) == StabledVehicle::kDestroyed && now && now->state == StabledVehicle::kDestroyed && now->crates.held() == 0 && !now->parked && rows_of(database, fresh.guid).empty() &&
                          where_is(database, crate_n(10).id).empty(),
                      "the list adopts what the database holds: Destroyed, empty, standing nowhere");
                const auto retried = stored.destroy_vehicle(jana, fresh.guid);
                check(retried.done && !retried.healed, "a retry after the lost answer is done at once: the row says Destroyed");
            }
            // (3) A verdict of the server -- a SQLSTATE of its own -- is a rollback and is not healed, and neither are the store's own refusals; the classes that say the connection went away ARE unknown.
            {
                const StabledVehicle fresh = make(0xb000, 11);
                const auto before = seen();
                LogCapture quiet;
                const auto verdict = stored.destroy_vehicle(jana, fresh.guid, [&](Session&) { throw DatabaseError("deadlock detected", "40P01"); });
                check(!verdict.healed && !verdict.done && !verdict.unresolved && seen() == before && !quiet.says("outcome unknown"), "a SQLSTATE of the server's own is a rollback: not healed, not unresolved, nothing changed");
                check(!verdict.refused && quiet.says("rolled back"), "and it is NOT the store's refusal (CommitOutcome::refused): the same destruction may commit the next time, which the death asks again");
                const auto full_disk = stored.destroy_vehicle(jana, fresh.guid, [&](Session&) { throw DatabaseError("could not extend file", "53100"); });
                check(!full_disk.healed && !full_disk.done && !full_disk.unresolved && !full_disk.refused && seen() == before, "a full disk (53100) is a rollback too, and not refused");
                const auto gone = stored.destroy_vehicle(jana, id_of(0x9999));
                check(!gone.healed && !gone.done && !gone.unresolved && !quiet.says("outcome unknown"), "the store's own refusal is not healed either");
                check(gone.refused && quiet.says("refused by the store"), "and it IS the store's refusal (VehicleWriteRefused): the only answer that no try will change");
                const auto lost = stored.destroy_vehicle(jana, fresh.guid, [&](Session&) { throw DatabaseError("terminating connection", "57P01"); });
                check(lost.healed && !lost.done && !lost.unresolved && quiet.says("outcome unknown, re-read") && seen() == before, "a 57 class is an unknown outcome, healed: the row is still Active");
            }
            // (4) The vehicle is gone from the database behind the transaction's back, its crates with it: the list lets go of it.
            {
                const StabledVehicle doomed = make(0xc000, 12);
                check(held(jana, doomed.guid) != nullptr, "(the list holds it)");
                const auto result = stored.destroy_vehicle(jana, doomed.guid, [&](Session& session) {
                    session.exec("delete from player.stabled_vehicles where vehicle_guid = $1", {doomed.guid});
                    session.exec("COMMIT");
                    throw unknown();
                });
                check(result.healed && !result.done && !result.unresolved && result.why == "the vehicle is gone from the database", "an unknown outcome whose vehicle is gone: healed, not done, and the reason says so");
                check(held(jana, doomed.guid) == nullptr && where_is(database, crate_n(12).id).empty(), "the list let go of the vehicle, and its crate went with its row");
            }
            // (5) The database cannot be read again either (a crate row the tables hold and a vehicle's read refuses -- a creation state the domain rejects -- stands for it): UNRESOLVED. The transaction DID commit
            // here (the hook commits it), the row says Destroyed, and a retry of the destroy is safe: the row answers done.
            {
                const std::string poison_id = id_of(0xbad);
                const StabledVehicle fresh = make(0xd000, 13);
                LogCapture loud;
                const auto result = stored.destroy_vehicle(jana, fresh.guid, [&](Session& session) {
                    session.exec("insert into item.stabled_vehicle_crates (vehicle_guid, slot, instance_id, item_id, variation_id, quality, durability, creation_time) values ($1, 2, $2, 1, 0, 1, 0, 0)", {fresh.guid, poison_id});
                    session.exec("COMMIT");
                    throw unknown();
                });
                check(result.unresolved && !result.healed && !result.done && !result.why.empty(), "a committed destroy whose answer is lost and whose row cannot be read: unresolved, not done, not healed");
                check(row_of(fresh.guid).integer(0, 0) == StabledVehicle::kDestroyed, "and the transaction DID commit: the row says Destroyed");
                check(!stored.vehicles_restored(jana) && stored.vehicles(jana).empty() && loud.says("outcome unknown and the database cannot be read again") && loud.says("held as not read until its next login"),
                      "memory holds nothing of the character's vehicles (the gate is closed), and the log says so");
                const auto retried = stored.destroy_vehicle(jana, fresh.guid);
                check(retried.done && !retried.healed && !retried.unresolved, "a retry of the destroy is safe: the row says Destroyed, so it is done -- and no read of the poisoned row is made");
                check(!stored.reread_vehicles(jana) && !stored.vehicles_restored(jana), "(the poisoned row is refused by the re-read too: false, nothing held)");
                database.session().exec("delete from item.stabled_vehicle_crates where instance_id = $1", {poison_id});
                check(stored.reread_vehicles(jana) && stored.vehicles_restored(jana) && held(jana, fresh.guid) && held(jana, fresh.guid)->state == StabledVehicle::kDestroyed && held(jana, fresh.guid)->crates.held() == 0,
                      "(the poison is gone: the re-read works, the gate is open and the wagon is Destroyed and empty in the list)");
            }
            std::cout << "  [ok] an unknown outcome is read again once: the list adopts what the database holds -- committed or not --, a server verdict and the store's own refusals are not healed, a vehicle that is gone leaves the list, and an unreadable database is unresolved with a retry that is safe\n";
        }
        std::cout << "test_caravan_destroy_store: all checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "test_caravan_destroy_store: FAILED: " << error.what() << "\n";
        return 1;
    }
}
