// What a GM's `!caravan` wagon is in the database (docs/caravans.md M7.4 slice 5, docs/caravans-master.md C.6, docs/persistence.md "Stabled vehicles"): a ROW of the character's vehicles,
// Active from its first moment, written by StabledVehicleStore::add_active and CharacterPersistence::add_active_vehicle -- so that it stands again after a restart (the user, 2026-10-04:
// "Im not seeing that caravan that I spawned ealeir").
//
//   (a) THE ROW is written in ONE transaction with its parts: state 3, stabled at node 0 (a GM's wagon has none), the parked place to the last digit and its mode, no placement, six parts in
//       retail's order, each in the registry of item instances; `load` reads the record back exactly and `load_world` stands it, with its owner, among the vehicles that are in the world;
//   (b) EACH HALF FAILING leaves nothing: a part instance held in a backpack, a warehouse, a mule's bag or another vehicle (23505 at COMMIT, so the row goes with it), a guid that is taken, a
//       character that does not exist (23503); and what the tables cannot hold, or a vehicle that is not Active or says nowhere where it stands, is refused before any statement;
//   (c) CharacterPersistence: refused without a statement before this session's read of the vehicles and for a character that is not in the world; memory holds the vehicle only AFTER the
//       commit, and a store that fails changes neither the database nor the list;
//   (d) it is a vehicle like any other afterwards: its place is saved at every settled change (`park_vehicle`, a raft staying a raft) and `delete_vehicle` -- `!caravan clear` -- takes the
//       row, its parts and their registry entries away, and only its own.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It works in a database of its own (aoc::test::OwnDatabase, pg_test_schema.h). Every check throws rather than
// assert()s, so a failed one still leaves through OwnDatabase's destructor, which drops the database.
#include "tests/pg_test_schema.h"
#include "features/caravans/data/stabled_vehicle.h"
#include "features/caravans/storage/stabled_vehicle_store.h"
#include "net/character/character_persistence.h"
#include "net/world_state/world_state.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/character_store.h"
#include "storage/postgres/schema.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::storage::pg;
using aoc::net::ParkedAt;
using aoc::net::StabledVehicle;
using aoc::net::VehicleMint;

namespace {

constexpr uint64_t kMade = 639058533760000000ULL;

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

template <class F>
std::string sqlstate_of(F&& action) {
    try {
        action();
    } catch (const DatabaseError& error) {
        return error.sqlstate().empty() ? "?" : error.sqlstate();
    }
    return "";
}

// The vehicle `CaravanService::spawn` mints for a GM: its own guid n, its parts n+1 .. n+6, Active, stabled at no node, and says where it stands.
StabledVehicle gm_wagon(uint64_t n, const ParkedAt& parked, uint64_t ticks = kMade) {
    uint64_t next = n;
    auto vehicle = VehicleMint::basic_caravan([&next] { return id_of(next++); }, ticks, 0);
    check(vehicle.has_value(), "the vehicle is minted");
    vehicle->state = StabledVehicle::kActive;
    vehicle->parked = parked;
    return *vehicle;
}

int64_t count_of(Database& database, const std::string& sql, const Parameters& parameters = {}) { return database.session().exec(sql, parameters).integer(0, 0); }

// What a store that fails must not move: the vehicles, their parts and the registry's entries for them.
struct Seen {
    int64_t vehicles, parts, registered;
    bool operator==(const Seen&) const = default;
};
Seen seen(Database& database) {
    return {count_of(database, "select count(*) from player.stabled_vehicles"), count_of(database, "select count(*) from item.stabled_vehicle_parts"),
            count_of(database, "select count(*) from item.instances where location = 'item.stabled_vehicle_parts'")};
}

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
        std::cout << "test_gm_wagon_row: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_gm_wagon_row");
        Database database(owned.url());
        apply_schema(database);
        const std::string gwen = id_of(0xa001), hugo = id_of(0xa002);
        CharacterStore character_store(database);
        make_character(character_store, gwen, "Gwen");
        make_character(character_store, hugo, "Hugo");
        StabledVehicleStore store(database);
        aoc::net::world_state::WorldState world(character_store);
        check(world.login("conn-g", gwen) && world.login("conn-h", hugo), "gwen and hugo log in");
        aoc::net::CharacterPersistence stored(database, world, character_store);
        const auto statements_of = [&](const std::function<void()>& action) {
            const auto start = database.statements();
            action();
            return database.statements() - start;
        };
        // A place in numbers a coordinate really has: more than six decimals, a yaw that is not a whole number.
        const ParkedAt parked{-613714.1570360106, 383657.67292763636, 12405.0923035625, 213.5, ParkedAt::kGround};

        // ---- (a) the row, its parts and the registry, in one transaction ----
        {
            const StabledVehicle wagon = gm_wagon(0x1000, parked);
            check(seen(database) == Seen{0, 0, 0}, "(nothing is stored yet)");
            store.add_active(gwen, wagon);
            check(seen(database) == Seen{1, 6, 6}, "one vehicle, six parts, six registry entries: written together");
            const auto row = database.session().exec("select state, stabled_node, vehicle_type, template_id, created_ticks, character_id, parked_x, parked_y, parked_z, parked_yaw_deg, vehicle_mode,"
                                                     " deploy_item_id, deploy_x, deploy_y, deploy_z, deploy_yaw_deg, deploy_due_at from player.stabled_vehicles where vehicle_guid = $1", {wagon.guid});
            check(row.rows() == 1 && row.integer(0, 0) == StabledVehicle::kActive, "the row is Active (state 3)");
            check(row.integer(0, 1) == 0, "stabled at node 0: a GM's wagon was never stabled");
            check(row.integer(0, 2) == 1 && row.text(0, 3) == std::to_string(wagon.template_id) && row.text(0, 4) == std::to_string(kMade) && row.text(0, 5) == gwen,
                  "a Caravan, the Basic template, the purchase second, the character's own");
            check(row.real(0, 6) == parked.x_cm && row.real(0, 7) == parked.y_cm && row.real(0, 8) == parked.z_cm && row.real(0, 9) == parked.yaw_deg && row.integer(0, 10) == ParkedAt::kGround,
                  "where it stands is stored to the last digit, and its mode");
            for (int column = 11; column <= 16; ++column) check(row.null(0, column), "no placement: the deploy columns are NULL: " + std::to_string(column));
            const auto parts = database.session().exec("select ordinal, slot, is_base, instance_id from item.stabled_vehicle_parts where vehicle_guid = $1 order by ordinal", {wagon.guid});
            check(parts.rows() == 6, "six parts");
            const int slots[6] = {42, 43, 44, 46, 45, 47};   // retail's order: the Harness 46 before the BeastOfBurden 45
            for (int part = 0; part < 6; ++part)
                check(parts.integer(part, 0) == part && parts.integer(part, 1) == slots[part] && parts.boolean(part, 2) && parts.text(part, 3) == wagon.parts[static_cast<size_t>(part)].item.id,
                      "each part: its place in the list, its slot, a base part, its own instance");
            check(count_of(database, "select count(*) from item.instances where location = 'item.stabled_vehicle_parts' and instance_id = $1", {wagon.parts[0].item.id}) == 1,
                  "and every part is registered in item.instances");
            // `load` reads the record back exactly: guid, node 0, state 3, the six parts, where it stands -- and no placement.
            const auto loaded = store.load(gwen);
            check(loaded.size() == 1 && loaded[0] == wagon, "load returns the vehicle exactly as it was stored: node 0, Active, its parked place and mode, the six parts in order");
            check(loaded[0].stabled_node == 0 && loaded[0].parked == parked && !loaded[0].placed && loaded[0].deploy_item.empty(), "(spelled out)");
            check(store.load(hugo).empty(), "another character's vehicles are its own");
            // It stands in the world: `load_world` hands it to a restart with its owner's id and name.
            const auto in_the_world = store.load_world();
            check(in_the_world.size() == 1 && in_the_world[0].vehicle == wagon && in_the_world[0].character_id == gwen && in_the_world[0].character_name == "Gwen",
                  "a restart finds it among the vehicles that stand: owner, node 0, place, parts");
            std::cout << "  [ok] a GM's wagon is one transaction: the Active row at node 0 with its place and mode, six registered parts; load and load_world read it back exactly\n";
        }

        // ---- (b) each half failing leaves nothing ----
        {
            const auto before = seen(database);
            // A part instance held somewhere else is refused at COMMIT with 23505, and the row goes with it.
            const auto where = [&](const std::string& sql_insert, const std::string& what) {
                StabledVehicle dup = gm_wagon(0x2000, parked);
                database.session().exec(sql_insert, {});
                const auto then = seen(database);
                check(sqlstate_of([&] { store.add_active(gwen, dup); }) == "23505", what + ": the part instance is in two places, refused with 23505");
                check(seen(database) == then, what + ": the refused commit stored no vehicle and no part");
            };
            const std::string held = id_of(0x2002);   // the second part of gm_wagon(0x2000, ...): its own guid is 0x2000, the parts' 0x2001..0x2006
            database.session().exec("insert into item.inventories (character_id) values ($1)", {gwen});
            where("insert into item.inventory_items (character_id, container, bag_slot, slot, instance_id, item_id, variation_id) values ('" + gwen + "', 0, 0, 0, '" + held + "', 1, 0)", "a part in the backpack");
            database.session().exec("delete from item.inventory_items where instance_id = $1", {held});
            where("insert into item.warehouse_items (character_id, node_id, container_record, slot, instance_id, item_id, variation_id) values ('" + gwen + "', 1, 1, 0, '" + held + "', 1, 0)",
                  "a part in a warehouse");
            database.session().exec("delete from item.warehouse_items where instance_id = $1", {held});
            where("insert into item.mule_cargo (character_id, mount_item_id, bag, instance_id, item_id, variation_id) values ('" + gwen + "', 1, 0, '" + held + "', 1, 0)", "a part in a mule's bag");
            database.session().exec("delete from item.mule_cargo where instance_id = $1", {held});
            check(seen(database) == before, "(the failures left the one wagon of (a) and nothing else)");
            // ... or in another vehicle: the part's own table says so at once.
            StabledVehicle twin = gm_wagon(0x3000, parked);
            twin.parts[0].item.id = gm_wagon(0x1000, parked).parts[0].item.id;
            check(sqlstate_of([&] { store.add_active(gwen, twin); }) == "23505" && seen(database) == before, "a part of another vehicle is refused with 23505 and nothing of it is stored");
            // The guid of a vehicle is taken: 23505 too.
            check(sqlstate_of([&] { store.add_active(gwen, gm_wagon(0x1000, parked)); }) == "23505" && seen(database) == before, "a vehicle stored twice is refused with 23505 (the guid is the key)");
            // A character that does not exist: 23503.
            check(sqlstate_of([&] { store.add_active(id_of(0xdead), gm_wagon(0x4000, parked)); }) == "23503" && seen(database) == before, "a character that does not exist is refused with 23503");
            // What the tables cannot hold, and what is not a vehicle that stands, is refused before a statement is sent.
            const auto sent = statements_of([&] {
                const auto refuses = [&](const std::string& what, const std::string& character, const StabledVehicle& vehicle) {
                    bool refused = false;
                    try {
                        store.add_active(character, vehicle);
                    } catch (const std::invalid_argument&) {
                        refused = true;
                    }
                    check(refused, what + " is refused as invalid");
                };
                const StabledVehicle ok = gm_wagon(0x5000, parked);
                refuses("a vehicle with no character", "", ok);
                StabledVehicle v = ok;
                v.guid = "not-a-guid";
                refuses("a vehicle with no guid", gwen, v);
                v = ok;
                v.state = StabledVehicle::kStabled;
                refuses("a vehicle that is Stabled, not Active", gwen, v);
                v = ok;
                v.parked.reset();
                refuses("an Active vehicle that does not say where it stands", gwen, v);
                v = ok;
                v.parked->mode = 3;
                refuses("a vehicle in mode 3", gwen, v);
                v = ok;
                v.parked->x_cm = std::numeric_limits<double>::quiet_NaN();
                refuses("a place that is no number", gwen, v);
                v = ok;
                v.parked->yaw_deg = std::numeric_limits<double>::infinity();
                refuses("a heading at infinity", gwen, v);
                v = ok;
                v.parts[0].item.creation.reset();
                refuses("a part with no creation state", gwen, v);
                v = ok;
                v.parts[0].slot = 128;
                refuses("a part in a slot of eight bits", gwen, v);
                v = ok;
                v.template_id = 0;
                refuses("a vehicle with no template", gwen, v);
            });
            check(sent == 0, "none of them sent a statement: no round trip, no transaction");
            std::cout << "  [ok] a part held elsewhere, a guid taken and a character that is not there store nothing -- the row goes with the part -- and what cannot be a standing vehicle is refused before a statement\n";
        }

        // ---- (c) CharacterPersistence: the gate, and memory after the commit ----
        {
            const ParkedAt there{-900000.5, 400000.25, 12000.0, 0.0, ParkedAt::kGround};
            const StabledVehicle wagon = gm_wagon(0x6000, there);
            aoc::net::CharacterPersistence blank(database, world, character_store);
            const auto before = seen(database);
            check(statements_of([&] { check(!blank.add_active_vehicle(gwen, wagon), "never restored: refused"); }) == 0 && seen(database) == before,
                  "a wagon stored before this session's read of the vehicles is refused without a statement: a list that was not read is counted on nothing");
            stored.restore(gwen);
            stored.restore(hugo);
            check(stored.vehicles_restored(gwen) && stored.vehicles(gwen).size() == 1, "(the login's read finds the wagon of (a): the GM's wagon is on the list like any vehicle)");
            check(statements_of([&] { check(!stored.add_active_vehicle(id_of(0xdead), wagon), "a character that is not in the world: refused"); }) == 0, "and a character that is not in the world is refused without a statement");
            // One that WAS restored and has left the world since is refused as well: whether the character is in the world is the world's question, which the restored gate does not answer.
            world.logout("conn-h");
            check(statements_of([&] { check(!stored.add_active_vehicle(hugo, wagon), "a character that has left the world: refused"); }) == 0 &&
                      count_of(database, "select count(*) from player.stabled_vehicles where character_id = $1", {hugo}) == 0,
                  "and so is one that was restored and has left the world: no statement, nothing stored for it");

            // A store that fails leaves the database AND the list as they were.
            StabledVehicle held = gm_wagon(0x7000, there);
            database.session().exec("insert into item.inventory_items (character_id, container, bag_slot, slot, instance_id, item_id, variation_id) values ($1, 0, 0, 0, $2, 1, 0)", {gwen, held.parts[1].item.id});
            const auto list_before = stored.vehicles(gwen);
            const auto rows_before = seen(database);
            check(!stored.add_active_vehicle(gwen, held), "a part held in the backpack: the store fails");
            check(seen(database) == rows_before && stored.vehicles(gwen) == list_before, "the database and the list are as they were: memory follows the commit, never leads it");
            database.session().exec("delete from item.inventory_items where instance_id = $1", {held.parts[1].item.id});

            // The store that commits: the list holds the vehicle only now, in the order of the vehicles.
            check(stored.add_active_vehicle(gwen, wagon), "the wagon is stored");
            check(stored.vehicles(gwen).size() == 2 && stored.vehicles(gwen).back() == wagon, "and the character's list holds it after the commit");
            check(seen(database) == Seen{rows_before.vehicles + 1, rows_before.parts + 6, rows_before.registered + 6}, "one more vehicle, six parts, six registry entries");
            check(store.load(gwen).size() == 2 && store.load(gwen).back() == wagon, "(and a fresh read finds it)");
            aoc::net::CharacterPersistence later(database, world, character_store);
            later.restore(gwen);
            check(later.vehicles(gwen) == stored.vehicles(gwen), "a relog's restore holds exactly what memory held");
            check(!stored.add_active_vehicle(gwen, wagon) && stored.vehicles(gwen).size() == 2, "the same vehicle again is refused (the guid is taken) and the list does not hold it twice");
            std::cout << "  [ok] CharacterPersistence stores a GM's wagon behind the restored gate, takes it into the list only after the commit, and a store that fails changes nothing\n";
        }

        // ---- (d) a vehicle like any other: saved where it stands, deleted by `clear` ----
        {
            const auto wagons = stored.vehicles(gwen);
            const StabledVehicle& wagon = wagons.back();
            const ParkedAt moved{-880000.5, 410000.25, 12010.0, 33.0, ParkedAt::kRaft};
            check(stored.park_vehicle(wagon.guid, moved), "its place is saved at a settled change");
            check(store.load(gwen).back().parked == moved && stored.vehicles(gwen).back().parked == moved, "the place, the yaw and the mode -- a raft stays a raft -- are stored and held");
            const auto others_before = count_of(database, "select count(*) from item.stabled_vehicle_parts");
            check(stored.delete_vehicle(wagon.guid), "`!caravan clear` deletes it");
            check(count_of(database, "select count(*) from player.stabled_vehicles where vehicle_guid = $1", {wagon.guid}) == 0 &&
                      count_of(database, "select count(*) from item.stabled_vehicle_parts where vehicle_guid = $1", {wagon.guid}) == 0 &&
                      count_of(database, "select count(*) from item.instances where instance_id = $1", {wagon.parts[0].item.id}) == 0 &&
                      count_of(database, "select count(*) from item.stabled_vehicle_parts") == others_before - 6,
                  "its row, its parts and the registry's entries for them are gone, and only its own");
            check(stored.vehicles(gwen).size() == 1 && store.load_world().size() == 1, "memory lets go of it, and a restart no longer stands it (the first wagon still does)");
            std::cout << "  [ok] the wagon's place and mode are saved at every settled change, and `clear` deletes it with its parts and registry entries\n";
        }
        std::cout << "test_gm_wagon_row: ok\n";
    } catch (const std::exception& error) {
        std::cerr << "test_gm_wagon_row: FAILED: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
