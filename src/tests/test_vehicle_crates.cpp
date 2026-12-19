// The crates in a vehicle's store, in the database (docs/caravans-master.md C.7, docs/caravans.md M7.4 slice 5 part 2, docs/persistence.md "Stabled vehicles" and "One place per item"):
// StabledVehicleStore::{write_crates, save_crates, load_crates, load, load_world} and CharacterPersistence::{store_vehicle_crates_with_goods, store_vehicle_crates_with_rows}.
//
//   (a) THE ROWS: a vehicle's crates are one row per occupied slot, read back whole -- the template's grid, every crate as it was -- by `load` and by `load_crates`; a write REPLACES the rows (what left
//       is gone from the registry); a vehicle that is not the character's is refused and nothing is written; what the tables cannot hold is refused before a statement.
//   (b) A CRATE MOVES BETWEEN THE BACK AND THE STORE IN ONE TRANSACTION: the vehicle's rows are the companion of the inventory save, so the crate is in the bag or in the vehicle's rows at COMMIT, and the
//       registry follows; memory takes the store only after the commit.
//   (c) EACH HALF FAILING leaves the rows, the bag, the registry, the cache and memory as they were: the vehicle's rows refused, the goods that fail or save nothing, a stale inventory (AR002), the same
//       instance in the bag and the vehicle's rows at the commit (23505).
//   (d) THE GATE: before this session's read of the vehicles, for a vehicle that is not the character's, a grid that is not the vehicle's, a character who is not in the world, no goods -- refused with no statement.
//   (e) AN UNKNOWN OUTCOME (an exception that does not say whether the COMMIT landed) is healed ONCE, in the function: the inventory's cache and the vehicle's rows are read again and memory adopts what the
//       database holds -- a crate is never in memory in one place and in the database in another -- while the server's own verdicts and the domain's refusals are not healed.
//   (f) A RESTART: a relog's `restore` and the server's `load_world` read the crates back; a vehicle that was launched and placed keeps them.
//   (g) A VEHICLE THAT IS DELETED leaves no crate instance in the registry.
//   (h) THE WAREHOUSE'S CRATE TAB (Pack Crates): `store_vehicle_crates_with_rows` moves a crate between a warehouse's rows and a stabled vehicle's in ONE transaction, with the same halves failing and the same heal.
//   (i) THE BACK AND A STABLED VEHICLE'S BOX (Pack Crates, the drag of the equipment's slot 53): the goods are EquipmentService's own -- the ones GameServer's `caravan_move_crate` runs -- and the inventory's row
//       and the vehicle's row move together or not at all, with the registry; a taken back, a crate that is not on it, a vehicle's row that is refused and a crate left in two places refuse the move, and
//       an unknown outcome is healed.
//   (j) A CRATE FROM THE GROUND (Collect Cargo, docs/caravans.md M7.3): a crate with no row on the ground arrives in the vehicle's rows alone -- `store_vehicle_crates_with_rows` with no
//       other half -- and the registry has the instance in ONE place afterwards; a second crate adds a row and the first stays (the store written is the complete one); a relog reads both back; a store of
//       another grid, another character's vehicle, an instance the registry holds in the warehouse already (23505) and a vehicle row that is another character's refuse the transaction with everything as
//       it was, not healed. A crate WITH a row in item.ground_crates (#646) gives it up in the same transaction, as the `rows` companion (GroundCrateStore::take): without the companion it is in two tables at
//       COMMIT and refused (23505); a row that is not there is GroundCrateGone and refuses the move, not healed.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It works in a database of its own (aoc::test::OwnDatabase, pg_test_schema.h). Every check throws rather than assert()s, so a failed one still
// leaves through OwnDatabase's destructor, which drops the database.
#include "tests/pg_test_schema.h"
#include "features/caravans/data/basic_caravan.h"
#include "features/caravans/data/stabled_vehicle.h"
#include "features/caravans/storage/stabled_vehicle_store.h"
#include "features/warehouse/storage/warehouse_store.h"
#include "items/equipment_service.h"
#include "items/inventory.h"
#include "items/inventory_session.h"
#include "net/character/character_persistence.h"
#include "net/world_state/world_state.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/character_store.h"
#include "storage/postgres/ground_crate_store.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::storage::pg;
using aoc::items::CrateOrigin;
using aoc::items::EquipmentService;
using aoc::items::EquipSlot;
using aoc::items::InventorySession;
using aoc::items::InventorySnapshot;
using aoc::items::ItemCreationState;
using aoc::items::ItemInstance;
using aoc::items::ItemVariant;
using aoc::items::PostgresInventoryRepository;
using aoc::items::StartingEquipmentCatalog;
using aoc::items::StartingItem;
using aoc::net::BasicCaravan;
using aoc::net::CrateStore;
using aoc::net::DeployedAt;
using aoc::net::ParkedAt;
using aoc::net::StabledVehicle;
using aoc::net::VehicleMint;

namespace {

constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;
constexpr uint64_t kWinstead = 0x62d024b45678ULL;
constexpr uint64_t kMade = 639058533760000000ULL;
constexpr uint64_t kCrate = 0x5429e85c4d73002dULL;         // Crate_Construction_Gathering_Lumberjacking: the crate of the live rounds
constexpr uint64_t kSailfishCrate = 0x5429e8b94dcb0059ULL; // a Sailfish fry crate (tank_203_open_one_fish_pkt506): FishLength 6, FishWeight 7
constexpr uint64_t kWare = 0x3001;                          // an item that is not a crate
constexpr uint64_t kDeployItem = 0x5429e4da02f00007ULL;   // Caravan_Spawn_Item
constexpr uint64_t kTab = 0x5429e6a3b0850001ULL;           // the warehouse's crate tab (_DefaultCargoTab)

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

// The log, kept: the lines a live round is read from (the unknown outcome, and what the database said when it was read again) are part of what is promised.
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
ItemInstance ware_n(uint32_t n) { return ItemInstance{id_of(0xa0000 + n), {kWare, 0}, ItemCreationState{1, 100.0f, kMade}, 1}; }

int64_t count_of(Database& database, const std::string& sql, const Parameters& parameters = {}) { return database.session().exec(sql, parameters).integer(0, 0); }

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

template <class Error, class F>
bool throws(F&& action) {
    try {
        action();
    } catch (const Error&) {
        return true;
    }
    return false;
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

StabledVehicle caravan(uint64_t n, uint64_t node) {
    uint64_t next = n;
    const auto vehicle = VehicleMint::basic_caravan([&next] { return id_of(next++); }, kMade, node);
    check(vehicle.has_value(), "the vehicle is minted");
    return *vehicle;
}

CrateStore empty_store() { return CrateStore::of_size(BasicCaravan::kCrateStoreWidth, BasicCaravan::kCrateStoreHeight); }

CrateStore store_with(const std::vector<std::pair<size_t, ItemInstance>>& crates) {
    CrateStore out = empty_store();
    for (const auto& [slot, crate] : crates) out.slots.at(slot) = crate;
    return out;
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_vehicle_crates: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_vehicle_crates");
        Database database(owned.url());
        apply_schema(database);
        const std::string ida = id_of(0xb101), joe = id_of(0xb102);
        CharacterStore character_store(database);
        make_character(character_store, ida, "Ida");
        make_character(character_store, joe, "Joe");
        WalletStore wallets(database);
        for (const auto& who : {ida, joe}) wallets.adjust(who, kCopper, 90000, aoc::test::kSeedMoney);
        StabledVehicleStore store(database);
        WarehouseStore warehouse(database);
        aoc::net::world_state::WorldState world(character_store);
        check(world.login("conn-i", ida) && world.login("conn-j", joe), "ida and joe log in");
        aoc::net::CharacterPersistence stored(database, world, character_store);
        using Sale = aoc::net::CharacterPersistence::VehicleSale;
        using Launch = aoc::net::CharacterPersistence::VehicleLaunch;

        // `repository` is the server's: it holds Ida's inventory in its cache. `elsewhere` is ANOTHER writer on the same database (a second process, a hand-run call): what it saves moves behind the cache's back.
        PostgresInventoryRepository repository(database), elsewhere(database);
        std::map<std::string, std::vector<StartingItem>> starter{{"Fighter", {StartingItem{EquipSlot::Chest, ItemVariant{0x1001, 0}}}}};
        StartingEquipmentCatalog catalog(starter);
        catalog.allow(ItemVariant{kCrate, 0}, EquipSlot::CargoHold);
        catalog.allow(ItemVariant{kSailfishCrate, 0}, EquipSlot::CargoHold);
        catalog.allow_item(ItemVariant{kWare, 0});
        catalog.allow_item(ItemVariant{kDeployItem, 0});
        const auto session = [&](const std::string& character, PostgresInventoryRepository& through) { return InventorySession(catalog, through, character, "Fighter", 6); };
        uint64_t serial = 0x70000;
        for (const auto& who : {ida, joe}) check(session(who, repository).grant_starting_equipment([&] { return id_of(++serial); }), "a starting inventory is stored");
        repository.attach(ida);
        repository.attach(joe);
        stored.restore(ida);
        stored.restore(joe);
        const auto statements_of = [&](const std::function<void()>& action) {
            const auto start = database.statements();
            action();
            return database.statements() - start;
        };
        const auto grant_back = [&](const ItemInstance& crate) { session(ida, repository).grant_equipped(EquipSlot::CargoHold, crate); };
        const auto take_back = [&](const ItemInstance& crate) { session(ida, repository).remove_item(crate.id); };
        const auto goods_take = [&](const ItemInstance& crate) { return std::function<void()>([&, crate] { take_back(crate); }); };
        const auto goods_give = [&](const ItemInstance& crate) { return std::function<void()>([&, crate] { grant_back(crate); }); };

        // ---- the characters' vehicles: two of Ida's in the stable at Winstead, one of Joe's ----
        const StabledVehicle v1 = caravan(0x1000, kWinstead), v2 = caravan(0x2000, kWinstead), joes = caravan(0x3000, kWinstead);
        check(stored.purchase_vehicle(ida, v1, kCopper, 1000) == Sale::Done && stored.purchase_vehicle(ida, v2, kCopper, 1000) == Sale::Done &&
                  stored.purchase_vehicle(joe, joes, kCopper, 1000) == Sale::Done,
              "the caravans are bought");
        check(v1.crates == empty_store() && v1.crates.capacity() == 3 && v1.crates.width == 3 && v1.crates.height == 1 && v1.crates.held() == 0,
              "a vehicle is born with the template's empty store: 3 x 1");

        // What a failed transaction must not move: the rows of every vehicle, the registry, the bag as the database and as the cache hold it, and memory.
        struct Seen {
            std::string rows_v1, rows_v2, rows_joes;
            int64_t registered_crates, registered_inventory;
            std::optional<InventorySnapshot> database_bag, cached_bag;
            std::vector<StabledVehicle> memory;
            bool operator==(const Seen&) const = default;
        };
        const auto seen = [&]() -> Seen {
            auto bag = elsewhere.load(ida);
            auto cached = repository.load(ida);
            if (bag) bag->revision = 0;       // the revision moves with every save and is not what is asked
            if (cached) cached->revision = 0;
            return {rows_of(database, v1.guid), rows_of(database, v2.guid), rows_of(database, joes.guid),
                    count_of(database, "select count(*) from item.instances where location = 'item.stabled_vehicle_crates'"),
                    count_of(database, "select count(*) from item.instances where location = 'item.inventory_items'"), bag, cached, stored.vehicles(ida)};
        };

        // ---- (a) the rows ----
        {
            const CrateStore two = store_with({{2, crate_n(1)}, {0, crate_n(2)}});
            store.save_crates(ida, v1.guid, two);
            check(rows_of(database, v1.guid) == "0:" + crate_n(2).id + ",2:" + crate_n(1).id, "one row per occupied slot");
            check(where_is(database, crate_n(1).id) == "item.stabled_vehicle_crates" && where_is(database, crate_n(2).id) == "item.stabled_vehicle_crates", "and each is in the registry under its own table");
            const auto loaded = store.load(ida);
            check(loaded.size() == 2 && loaded[0].guid == v1.guid && loaded[0].crates == two, "load reads the store back whole: the template's grid and every crate as it was (guid, record, quantity, quality, durability, creation, CrateGuid, node)");
            check(loaded[1].guid == v2.guid && loaded[1].crates == empty_store(), "a vehicle with no rows holds the template's empty store");
            check(store.load_crates(ida, v1.guid) == two && store.load_crates(ida, v2.guid) == empty_store(), "load_crates is the same read of one vehicle");
            check(!store.load_crates(joe, v1.guid) && !store.load_crates(ida, joes.guid) && !store.load_crates(ida, id_of(0xdead)),
                  "a vehicle that is not the character's, or that nobody has, has no store to read");
            // A write REPLACES: what left is gone, and so is its registry entry.
            const CrateStore one = store_with({{1, crate_n(3)}});
            store.save_crates(ida, v1.guid, one);
            check(rows_of(database, v1.guid) == "1:" + crate_n(3).id && where_is(database, crate_n(1).id).empty() && where_is(database, crate_n(2).id).empty() &&
                      where_is(database, crate_n(3).id) == "item.stabled_vehicle_crates",
                  "a write replaces the rows: the crates that left are in no place");
            // A crate with no creation state, one with only its node, and one with only its CrateGuid: each round-trips.
            CrateStore odd = empty_store();
            odd.slots[0] = ItemInstance{id_of(0xc1000), {kCrate, 0}, std::nullopt, 1};
            odd.slots[1] = ItemInstance{id_of(0xc1001), {kCrate, 0}, ItemCreationState{2, 0.5f, kMade}, 1, CrateOrigin{"", kWinstead}};
            odd.slots[2] = ItemInstance{id_of(0xc1002), {kCrate, 7}, ItemCreationState{3, 0.0f, kMade}, 1, CrateOrigin{id_of(0xe1002), 0}};
            store.save_crates(ida, v1.guid, odd);
            check(store.load_crates(ida, v1.guid) == odd, "a crate without a creation state, one with only its node and one with only its CrateGuid come back as they were");
            // Another character's vehicle is not written, whoever asks, and nothing of the transaction stays.
            const auto before = seen();
            check(throws<VehicleWriteRefused>([&] { store.save_crates(joe, v1.guid, one); }) && throws<VehicleWriteRefused>([&] { store.save_crates(ida, joes.guid, one); }),
                  "a vehicle is found by the character AND the guid: another character's is refused, both ways");
            check(throws<VehicleWriteRefused>([&] { store.save_crates(ida, id_of(0xdead), one); }), "and so is a vehicle that is not there");
            check(seen() == before && rows_of(database, joes.guid).empty(), "and nothing was written");
            // What the tables cannot hold is refused before a statement is sent.
            check(statements_of([&] {
                      check(throws<std::invalid_argument>([&] { store.save_crates("", v1.guid, one); }), "no character");
                      check(throws<std::invalid_argument>([&] { store.save_crates(ida, "not-a-guid", one); }), "a guid that is no FGuid");
                      CrateStore nameless = one;
                      nameless.slots[1]->id.clear();
                      check(throws<std::invalid_argument>([&] { store.save_crates(ida, v1.guid, nameless); }), "a crate with no instance id");
                      CrateStore broken = one;
                      broken.slots[1]->creation = ItemCreationState{1, 100.0f, 0};
                      check(throws<std::invalid_argument>([&] { store.save_crates(ida, v1.guid, broken); }), "a creation state the tables cannot hold");
                      check(throws<std::invalid_argument>([&] { (void)store.load_crates("", v1.guid); }) && throws<std::invalid_argument>([&] { (void)store.load_crates(ida, "x"); }), "and the read asks the same");
                  }) == 0,
                  "each is refused before a statement");
            // A vehicle is stored with its store EMPTY: crates are written by write_crates and by nothing else.
            StabledVehicle stuffed = caravan(0x4000, kWinstead);
            stuffed.crates.slots[0] = crate_n(9);
            check(throws<std::invalid_argument>([&] { store.purchase(ida, stuffed, kCopper, 1000); }) && stored.purchase_vehicle(ida, stuffed, kCopper, 1000) == Sale::Failed,
                  "a vehicle with crates in its copy is not stored by a purchase: its memory would hold crates the database does not");
            store.save_crates(ida, v1.guid, empty_store());
            check(rows_of(database, v1.guid).empty() && count_of(database, "select count(*) from item.instances where location = 'item.stabled_vehicle_crates'") == 0, "(the rows are empty again)");
            stored.restore(ida);   // memory reads the rows as they are now
            std::cout << "  [ok] the rows: one per occupied slot, read back whole by load and load_crates, replaced by a write, never another character's, refused before a statement when the tables cannot hold them\n";
        }

        // ---- (b) a crate between the back and the store, in ONE transaction ----
        const ItemInstance crate_a = crate_n(11), crate_b = crate_n(12);
        {
            grant_back(crate_a);
            check(where_is(database, crate_a.id) == "item.inventory_items", "the crate on the back is in the registry as the inventory's");
            const CrateStore loaded = store_with({{1, crate_a}});
            const auto load = stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, loaded, goods_take(crate_a));
            check(load.done && !load.healed && load.why.empty(), "the load commits");
            check(rows_of(database, v1.guid) == "1:" + crate_a.id && where_is(database, crate_a.id) == "item.stabled_vehicle_crates", "the crate is in the vehicle's rows and nowhere else, and the registry follows");
            check(!elsewhere.load(ida)->equipment.contains(EquipSlot::CargoHold) && !repository.load(ida)->equipment.contains(EquipSlot::CargoHold), "the back is empty: in the database and in the cache");
            check(stored.vehicles(ida)[0].crates == loaded && *stored.vehicle_crates(ida, v1.guid) == loaded, "memory holds the store after the commit");
            check(store.load_crates(ida, v1.guid) == loaded, "which is what the database holds");
            const CrateStore emptied = empty_store();
            const auto unload = stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, emptied, goods_give(crate_a));
            check(unload.done && !unload.healed, "the unload commits");
            check(rows_of(database, v1.guid).empty() && where_is(database, crate_a.id) == "item.inventory_items" && repository.load(ida)->equipment.at(EquipSlot::CargoHold) == crate_a,
                  "the crate is on the back as the same instance and in no vehicle row");
            check(stored.vehicles(ida)[0].crates == emptied, "and memory holds the empty store");
            // The second vehicle is another store: a crate in v2 is in v1's rows no more than in a bag.
            const auto second = stored.store_vehicle_crates_with_goods(repository, ida, v2.guid, store_with({{0, crate_a}}), goods_take(crate_a));
            check(second.done && rows_of(database, v2.guid) == "0:" + crate_a.id && rows_of(database, v1.guid).empty() && stored.vehicles(ida)[0].crates == empty_store() &&
                      stored.vehicles(ida)[1].crates == store_with({{0, crate_a}}),
                  "a crate in the second vehicle is in its rows and its store alone");
            check(stored.store_vehicle_crates_with_goods(repository, ida, v2.guid, empty_store(), goods_give(crate_a)).done, "(it comes back onto the back)");
            std::cout << "  [ok] a crate goes from the back into a vehicle's rows and out again in one transaction: the registry, the bag, the cache and memory follow the commit\n";
        }

        // ---- (c) each half failing leaves everything as it was ----
        {
            // A on the back (as at the end of (b)); a ware in the backpack for the goods that must not matter.
            check(repository.load(ida)->equipment.contains(EquipSlot::CargoHold), "(the crate is on the back)");
            session(ida, repository).grant_item(2, ware_n(1));
            const auto before = seen();
            const CrateStore loaded = store_with({{0, crate_a}});
            const auto refused = [&](const std::string& what, const aoc::net::CommitOutcome& result) {
                check(!result.done && !result.why.empty(), what + ": refused, with a reason");
                check(seen() == before, what + ": the rows, the registry, the bag (database and cache) and memory are as they were");
            };

            // The vehicle's rows are refused (the row is another character's behind memory's back): the goods ran inside the transaction and go back with it.
            database.session().exec("update player.stabled_vehicles set character_id = $2 where vehicle_guid = $1", {v2.guid, joe});
            {
                const auto result = stored.store_vehicle_crates_with_goods(repository, ida, v2.guid, loaded, goods_take(crate_a));
                refused("the vehicle's rows refused", result);
                check(!result.healed, "a refusal of the store's own is no doubt: not healed");
                check(repository.load(ida)->equipment.contains(EquipSlot::CargoHold), "the crate is still on the back");
            }
            database.session().exec("update player.stabled_vehicles set character_id = $2 where vehicle_guid = $1", {v2.guid, ida});

            // The goods fail: the crate is not on the back.
            refused("the goods fail", stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, loaded, goods_take(crate_b)));
            // The goods save nothing: the companion has nothing to ride on.
            refused("goods that save nothing", stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, loaded, [] {}));
            // The goods throw something that is not the domain's: not known to have changed nothing, so the database is read again -- and finds nothing changed.
            refused("goods that throw", stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, loaded, [] { throw std::runtime_error("something that is nobody's"); }));

            // A stale inventory: another writer saved behind the cache, so the save is refused (AR002) before the companion runs.
            session(ida, elsewhere).grant_item(3, ware_n(2));
            {
                const auto then = seen();
                const auto result = stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, loaded, goods_take(crate_a));
                check(!result.done && !result.healed, "a stale inventory (AR002) is the database's verdict: refused, not healed");
                const auto now = seen();
                check(now.rows_v1 == then.rows_v1 && now.rows_v2 == then.rows_v2 && now.registered_crates == then.registered_crates && now.memory == then.memory &&
                          repository.load(ida)->equipment.contains(EquipSlot::CargoHold),
                      "AR002: the rows, the registry, memory and the crate on the back are as they were");
                check(repository.load(ida)->backpack.contains(3) && repository.load(ida)->backpack == elsewhere.load(ida)->backpack,
                      "and the cache has resynced itself: it holds the other writer's ware");
            }
            session(ida, repository).remove_item(ware_n(2).id);

            // The same instance in the bag and in the vehicle's rows at the commit: the goods leave the crate on the back (they take the ware), the store names it: 23505 from the registry.
            {
                const auto result = stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, loaded, goods_take(ware_n(1)));
                check(!result.done && !result.healed, "the registry's refusal at the commit (23505) is the database's verdict: refused, not healed");
                check(repository.load(ida)->backpack.contains(2) && repository.load(ida)->equipment.contains(EquipSlot::CargoHold) && rows_of(database, v1.guid).empty() &&
                          where_is(database, crate_a.id) == "item.inventory_items",
                      "the crate is in the bag only, the ware is still in the backpack, no row was written");
            }
            // And the other way round: a crate that is in the vehicle's rows is not granted to the back (the goods put it there, the store keeps it).
            check(stored.store_vehicle_crates_with_goods(repository, ida, v2.guid, store_with({{0, crate_a}}), goods_take(crate_a)).done, "(the crate goes into the second vehicle)");
            {
                const auto in_store = seen();
                const auto result = stored.store_vehicle_crates_with_goods(repository, ida, v2.guid, store_with({{0, crate_a}}), goods_give(crate_a));
                check(!result.done && !result.healed, "a crate granted to the back that the store keeps: 23505 at the commit");
                check(seen() == in_store && where_is(database, crate_a.id) == "item.stabled_vehicle_crates", "and nothing moved: the crate is in the vehicle's rows only");
            }
            check(stored.store_vehicle_crates_with_goods(repository, ida, v2.guid, empty_store(), goods_give(crate_a)).done, "(the crate is on the back again)");
            check(!seen().database_bag->backpack.empty() && repository.load(ida)->backpack.contains(2), "(the ware is where it was)");
            std::cout << "  [ok] each half failing -- the vehicle's rows, the goods, goods that save nothing, a stale inventory, the same instance in two places -- leaves the rows, the bag, the registry, the cache and memory as they were\n";
        }

        // ---- (d) the gate ----
        {
            const auto before = seen();
            const CrateStore loaded = store_with({{0, crate_a}});
            // Each refusal says why, and the reason is the gate's own: the first check that applies, not a later one that would refuse it too (the list that was never read is empty, so a vehicle of it is "not one of the
            // character's" as well; the gate is what says the list was not read).
            const auto no_statement = [&](const std::string& what, const std::function<aoc::net::CommitOutcome()>& attempt, const std::string& reason) {
                aoc::net::CommitOutcome result;
                check(statements_of([&] { result = attempt(); }) == 0, what + ": refused without a statement");
                check(!result.done && !result.healed && !result.why.empty(), what + ": refused, with a reason");
                check(result.why.find(reason) != std::string::npos, what + ": the reason is \"" + reason + "\", not \"" + result.why + "\"");
                check(seen() == before, what + ": nothing moved");
            };
            // Never restored this session: a row written over a list that was not read would lose the crates in it.
            aoc::net::CharacterPersistence blank(database, world, character_store);
            no_statement("a persistence that never read the vehicles", [&] { return blank.store_vehicle_crates_with_goods(repository, ida, v1.guid, loaded, goods_take(crate_a)); },
                         "were not read this session");
            no_statement("the same with rows", [&] { return blank.store_vehicle_crates_with_rows(ida, v1.guid, loaded, [](Session&) {}); }, "were not read this session");
            check(!blank.vehicles_restored(ida), "(it never read them)");
            // A vehicle that is not one of the character's list: Joe's, asked from wire analysis; and one nobody has.
            no_statement("another character's vehicle", [&] { return stored.store_vehicle_crates_with_goods(repository, ida, joes.guid, loaded, goods_take(crate_a)); }, "is not one of the character's");
            no_statement("a vehicle nobody has", [&] { return stored.store_vehicle_crates_with_goods(repository, ida, id_of(0xdead), loaded, goods_take(crate_a)); }, "is not one of the character's");
            // A store that is not the vehicle's grid.
            no_statement("a store of 6 x 1", [&] { return stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, CrateStore::of_size(6, 1), goods_take(crate_a)); },
                         "not the grid of the vehicle's");
            no_statement("a store of 1 x 3", [&] { return stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, CrateStore::of_size(1, 3), goods_take(crate_a)); },
                         "not the grid of the vehicle's");
            no_statement("a store with no grid", [&] { return stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, CrateStore{}, goods_take(crate_a)); }, "not the grid of the vehicle's");
            // No goods at all.
            no_statement("no goods", [&] { return stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, loaded, std::function<void()>()); }, "none was given");
            // The owner is the character the call names, never a connection: Ida's id writing Joe's vehicle is "not one of hers", and Joe's id writing hers is "not one of his".
            no_statement("Joe's id naming Ida's vehicle", [&] { return stored.store_vehicle_crates_with_rows(joe, v1.guid, loaded, [](Session&) {}); }, "is not one of the character's");
            // A character who is not in the world.
            world.logout("conn-j");
            {
                aoc::net::CommitOutcome left;
                check(statements_of([&] { left = stored.store_vehicle_crates_with_rows(joe, joes.guid, store_with({{0, crate_n(30)}}), [](Session&) {}); }) == 0,
                      "a character who was restored and has left the world is refused without a statement");
                check(!left.done && left.why.find("is not in the world") != std::string::npos, "a character who has left the world: refused, and the reason is that: " + left.why);
            }
            check(world.login("conn-j2", joe), "(Joe comes back)");
            std::cout << "  [ok] the gate: before the read of the vehicles, for a vehicle that is not the character's, for a grid that is not the vehicle's, for no goods and for a character who has left the world -- refused with no statement, nothing moved\n";
        }

        // ---- (e) an unknown outcome is healed once, from the database ----
        {
            const CrateStore loaded = store_with({{1, crate_a}});
            const auto unknown = [] { return DatabaseError("server closed the connection unexpectedly"); };
            // (1) The transaction COMMITTED -- another writer's complete move, behind the cache -- and the answer was lost: the exception has no SQLSTATE. The cache still holds the crate on the back, memory holds an
            // empty store: both are wrong, and both are brought to the database's.
            {
                check(repository.load(ida)->equipment.contains(EquipSlot::CargoHold) && stored.vehicles(ida)[0].crates == empty_store(), "(before: the crate on the back, the store empty)");
                LogCapture captured;
                const auto result = stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, loaded, [&] {
                    session(ida, elsewhere).remove_item(crate_a.id);   // another writer's complete move, committed behind the cache
                    store.save_crates(ida, v1.guid, loaded);
                    throw unknown();
                });
                check(result.healed && result.done && result.why.empty() && !result.unresolved, "an unknown outcome that the database says committed: healed, and the move happened");
                check(captured.says("which does not say whether it committed -- outcome unknown, re-read") &&
                          captured.says("were read again: the database holds 1 crate there, so the move happened"),
                      "the log says the outcome was unknown and read again, and what the database said: " + captured.text());
                check(rows_of(database, v1.guid) == "1:" + crate_a.id && where_is(database, crate_a.id) == "item.stabled_vehicle_crates", "the crate is in the vehicle's rows, once");
                check(stored.vehicles(ida)[0].crates == loaded, "memory holds what the database holds");
                check(!repository.load(ida)->equipment.contains(EquipSlot::CargoHold) && repository.load(ida)->backpack == elsewhere.load(ida)->backpack &&
                          repository.load(ida)->equipment == elsewhere.load(ida)->equipment,
                      "the inventory's cache was read again (the cache's own resync): the crate is not on the back any more");
                check(*stored.vehicle_crates(ida, v1.guid) == loaded, "and the sink's view of the store is the same");
            }
            // (2) The transaction did NOT commit and the exception has no SQLSTATE: the database is read, found unchanged, and memory is as it was -- the answer is no.
            {
                const auto before = seen();
                const CrateStore emptied = empty_store();
                LogCapture captured;
                const auto result = stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, emptied, [&] { throw unknown(); });
                check(result.healed && !result.done && !result.why.empty() && !result.unresolved, "an unknown outcome that the database says did not commit: healed, and the move did not happen");
                check(captured.says("outcome unknown, re-read") && captured.says("were read again: the database holds 1 crate there, so the move did not happen"),
                      "the log says it was read again and the move did not happen: " + captured.text());
                check(seen() == before && stored.vehicles(ida)[0].crates == loaded, "everything is as it was");
            }
            // (2b) The transaction did NOT commit, and ANOTHER crate stands in the slot the move named (another writer's, committed behind memory): the same slots are occupied, but not by the same crates -- the
            // move did not happen, and memory holds what the database holds.
            {
                const ItemInstance other = crate_n(40);
                store.save_crates(ida, v1.guid, store_with({{1, other}}));
                const auto result = stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, loaded, [&] { throw unknown(); });
                check(result.healed && !result.done && !result.why.empty(), "an unknown outcome whose slot holds ANOTHER crate: the move did not happen");
                check(stored.vehicles(ida)[0].crates == store_with({{1, other}}) && rows_of(database, v1.guid) == "1:" + other.id, "and memory holds what the database holds");
                check(stored.store_vehicle_crates_with_rows(ida, v1.guid, loaded, [](Session&) {}).done && stored.vehicles(ida)[0].crates == loaded, "(the store is as it was)");
            }
            // (3) A verdict of the server, or the domain's refusal, leaves no doubt and costs no re-read: not a statement more.
            {
                const auto before = seen();
                for (const char* state : {"AR001", "AR002", "23505", "23503", "40001", "22003"}) {
                    aoc::net::CommitOutcome result;
                    check(statements_of([&] { result = stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, empty_store(), [&] { throw DatabaseError("a verdict", state); }); }) == 0,
                          std::string("the server's verdict ") + state + " costs no re-read");
                    check(!result.done && !result.healed && !result.unresolved, std::string("the server's verdict ") + state + " is a refusal, not healed and not unresolved");
                }
                aoc::net::CommitOutcome result;
                check(statements_of([&] { result = stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, empty_store(), [] { throw std::invalid_argument("Equipment slot occupied"); }); }) == 0 &&
                          !result.done && !result.healed,
                      "an item that does not fit (std::invalid_argument) is a refusal, not healed");
                check(seen() == before, "(nothing moved)");
                // The classes that say the connection or the server went away are NOT a verdict: a pooler or a dying backend says them after the COMMIT too.
                for (const char* state : {"08006", "08P01", "57P01", "58030", "XX000"}) {
                    aoc::net::CommitOutcome healed;
                    check(statements_of([&] { healed = stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, empty_store(), [&] { throw DatabaseError("a pooler says", state); }); }) > 0 &&
                              healed.healed && !healed.done && !healed.unresolved,
                          std::string("SQLSTATE ") + state + " does not say that nothing committed: the database is read again");
                }
                check(seen() == before, "(and found as it was)");
            }
            // (4) The vehicle is gone from the database behind the transaction (another process deleted it): memory lets go of it.
            {
                const StabledVehicle doomed = caravan(0x5000, kWinstead);
                check(stored.purchase_vehicle(ida, doomed, kCopper, 1000) == Sale::Done && stored.vehicles(ida).size() == 3, "(a third vehicle)");
                database.session().exec("delete from player.stabled_vehicles where vehicle_guid = $1", {doomed.guid});
                LogCapture captured;
                const auto result = stored.store_vehicle_crates_with_goods(repository, ida, doomed.guid, empty_store(), [&] { throw unknown(); });
                check(result.healed && !result.done && !result.unresolved && stored.vehicles(ida).size() == 2 && !stored.vehicle_crates(ida, doomed.guid), "a vehicle the database no longer has is let go of by memory");
                check(captured.says("is not in the database: the list lets go of it"), "and the log says so: " + captured.text());
            }
            // (5) The database cannot be read again either (a poisoned row stands for it): memory holds nothing, the gate closes, and the next login's read opens it.
            {
                database.session().exec("insert into item.stabled_vehicle_crates (vehicle_guid, slot, instance_id, item_id, variation_id, quality, durability, creation_time) values ($1, 2, $2, 1, 0, 1, 0, 0)",
                                        {v2.guid, id_of(0xbad)});
                LogCapture captured;
                const auto result = stored.store_vehicle_crates_with_goods(repository, ida, v2.guid, empty_store(), [&] { throw unknown(); });
                check(!result.done && !result.healed && result.why.find("could not be read again") != std::string::npos, "an unknown outcome that cannot be read again is refused, and says so");
                // The reviewer review CR4b: it is refused as a definite refusal is -- not done, not healed -- and ONLY `unresolved` tells the two apart: the move may have committed, and the callers that hold a copy of the store
                // (the wagon's, the ground's, the warehouse session's) must not take it for "nothing happened".
                check(result.unresolved, "and it is UNRESOLVED: nothing says whether the COMMIT landed, which a definite refusal does say");
                check(captured.says("outcome unknown and the database cannot be read again") && captured.says("held as not read until its next login"), "and the log says the vehicles are held as not read: " + captured.text());
                check(!stored.vehicles_restored(ida) && stored.vehicles(ida).empty(), "the character's vehicles are held as not read this session");
                check(statements_of([&] { check(!stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, empty_store(), goods_give(crate_a)).done, "refused by the gate"); }) == 0,
                      "and every later write is refused without a statement");
                database.session().exec("delete from item.stabled_vehicle_crates where instance_id = $1", {id_of(0xbad)});
                stored.restore(ida);
                check(stored.vehicles_restored(ida) && stored.vehicles(ida).size() == 2 && stored.vehicles(ida)[0].crates == loaded, "the next login's restore reads them again: the crate is in the first vehicle's store");
            }
            // (5b) The same, and the transaction DID COMMIT: the hook writes the poisoned row the next read refuses, commits the transaction itself -- the vehicle's rows hold a crate that came from the ground, which is in no table --
            // and loses the answer. The database holds the move and the answer is UNRESOLVED: what the wagon's copy of the store lacks is in the rows, and only the next read of them (a login's restore) says so (the reviewer review CR4b).
            {
                const ItemInstance from_the_ground = crate_n(50);
                LogCapture captured;
                const auto result = stored.store_vehicle_crates_with_rows(ida, v2.guid, store_with({{0, from_the_ground}}), [&](Session& session) {
                    session.exec("insert into item.stabled_vehicle_crates (vehicle_guid, slot, instance_id, item_id, variation_id, quality, durability, creation_time) values ($1, 2, $2, 1, 0, 1, 0, 0)",
                                 {v2.guid, id_of(0xbad)});
                    session.exec("COMMIT");
                    throw unknown();
                });
                check(result.unresolved && !result.healed && !result.done && !result.why.empty(), "a committed move whose answer is lost and whose rows cannot be read: unresolved, not done, not healed");
                check(rows_of(database, v2.guid) == "0:" + from_the_ground.id + ",2:" + id_of(0xbad) && where_is(database, from_the_ground.id) == "item.stabled_vehicle_crates",
                      "and the transaction DID commit: the crate is a row of the vehicle");
                check(!stored.vehicles_restored(ida) && stored.vehicles(ida).empty() && !stored.vehicle_crates(ida, v2.guid) && captured.says("outcome unknown and the database cannot be read again"),
                      "memory holds nothing of the character's vehicles, and the log says why");
                database.session().exec("delete from item.stabled_vehicle_crates where instance_id = $1", {id_of(0xbad)});
                stored.restore(ida);
                check(stored.vehicles_restored(ida) && stored.vehicle_crates(ida, v2.guid) && *stored.vehicle_crates(ida, v2.guid) == store_with({{0, from_the_ground}}),
                      "the next login's restore finds the move: the database's store is what a copy held across the failure must follow");
                store.save_crates(ida, v2.guid, empty_store());   // for what follows
                stored.restore(ida);
                check(stored.vehicle_crates(ida, v2.guid) && stored.vehicle_crates(ida, v2.guid)->held() == 0 && where_is(database, from_the_ground.id).empty(), "(the second vehicle's store is empty again)");
            }
            // The crate goes back onto the back for what follows.
            check(stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, empty_store(), goods_give(crate_a)).done && repository.load(ida)->equipment.contains(EquipSlot::CargoHold), "(it is on the back again)");
            std::cout << "  [ok] an unknown outcome is read again once: the cache and memory take what the database holds -- committed or not --, a verdict of the server and a refusal of the domain are not healed, the classes that say the "
                         "connection went are, and a database that cannot be read again closes the gate until the next login\n";
        }

        // ---- (f) a restart: load, load_world, a deployable that was placed ----
        const ItemInstance crate_c = crate_n(13), crate_d = crate_n(14);
        const CrateStore holding = store_with({{0, crate_a}, {2, crate_b}});
        {
            check(stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, store_with({{0, crate_a}}), goods_take(crate_a)).done, "a crate in slot 0 of the first vehicle");
            grant_back(crate_b);
            check(stored.store_vehicle_crates_with_goods(repository, ida, v1.guid, holding, goods_take(crate_b)).done, "and one in slot 2");
            check(rows_of(database, v1.guid) == "0:" + crate_a.id + ",2:" + crate_b.id, "(the rows)");
            // A relog: a fresh persistence reads the vehicles the way a login does, and holds exactly what memory holds.
            aoc::net::CharacterPersistence later(database, world, character_store);
            later.restore(ida);
            check(later.vehicles_restored(ida) && later.vehicles(ida) == stored.vehicles(ida) && later.vehicles(ida)[0].crates == holding, "a relog's restore finds the crates where they were put, and memory held exactly them");
            check(*later.vehicle_crates(ida, v1.guid) == holding && !later.vehicle_crates(ida, joes.guid), "and vehicle_crates says so");

            // A GM's wagon (Active, standing) holds crates and stands again after a restart with them: load_world reads them.
            StabledVehicle wagon = caravan(0x6000, 0);
            wagon.state = StabledVehicle::kActive;
            wagon.parked = ParkedAt{-613714.157, 383657.673, 12505.07, 12.5, ParkedAt::kGround};
            check(stored.add_active_vehicle(ida, wagon), "an Active wagon");
            grant_back(crate_c);
            check(stored.store_vehicle_crates_with_goods(repository, ida, wagon.guid, store_with({{1, crate_c}}), goods_take(crate_c)).done, "with a crate in its store");
            const auto world_of = [&](const std::string& guid) -> std::optional<StabledVehicleStore::World> {
                for (auto& entry : stored.world_vehicles())
                    if (entry.vehicle.guid == guid) return entry;
                return std::nullopt;
            };
            const auto standing = world_of(wagon.guid);
            check(standing && standing->character_id == ida && standing->vehicle.state == StabledVehicle::kActive && standing->vehicle.crates == store_with({{1, crate_c}}),
                  "load_world reads the wagon with its crate: it stands again after a restart with what was in its store");
            check(!world_of(v1.guid), "(a vehicle in the stable is not in the world)");

            // A vehicle that is launched and placed keeps its crates: they stay in its rows (the launch destroys the container on the client, nothing more), and the deployable's birth finds them.
            const StabledVehicle v3 = caravan(0x7000, kWinstead);
            check(stored.purchase_vehicle(ida, v3, kCopper, 1000) == Sale::Done, "a third caravan in the stable");
            grant_back(crate_d);
            check(stored.store_vehicle_crates_with_goods(repository, ida, v3.guid, store_with({{1, crate_d}}), goods_take(crate_d)).done, "with a crate");
            const std::string item_id = id_of(0xd0001);
            check(stored.launch_vehicle(repository, ida, v3.guid, kCopper, 1000, item_id, [&] {
                      session(ida, repository).grant_item(repository.load(ida)->first_free_backpack_slot(), ItemInstance{item_id, {kDeployItem, 0}, ItemCreationState{1, 0.0f, kMade}, 1});
                  }) == Launch::Done,
                  "launched: WaitingDeploy");
            check(stored.vehicle_crates(ida, v3.guid) && *stored.vehicle_crates(ida, v3.guid) == store_with({{1, crate_d}}), "its crate is in memory still");
            check(stored.place_vehicle(repository, ida, v3.guid, item_id, DeployedAt{-613714.1, 383657.6, 12405.0, 75.0, 13899658.25}, [&] { session(ida, repository).remove_item(item_id); }),
                  "and placed: a pile stands");
            const auto placed = world_of(v3.guid);
            check(placed && placed->vehicle.state == StabledVehicle::kWaitingDeploy && placed->vehicle.placed && placed->vehicle.crates == store_with({{1, crate_d}}),
                  "load_world reads the placed deployable with its crate: the birth stands the wagon with them");
            check(rows_of(database, v3.guid) == "1:" + crate_d.id, "(the row has stood the whole time)");
            aoc::net::CharacterPersistence again(database, world, character_store);
            again.restore(ida);
            check(again.vehicles(ida) == stored.vehicles(ida), "a second relog holds exactly what memory holds: three stable vehicles' stores, the wagon's and the deployable's");

            // ---- (g) a vehicle that is deleted leaves no crate instance behind ----
            check(stored.delete_vehicle(wagon.guid) && rows_of(database, wagon.guid).empty() && where_is(database, crate_c.id).empty(),
                  "a deleted wagon takes its crate with it: no row, no registry entry");
            check(store.remove(v3.guid) && where_is(database, crate_d.id).empty() && count_of(database, "select count(*) from item.stabled_vehicle_crates where vehicle_guid = $1", {v3.guid}) == 0,
                  "and so does a deleted deployable");
            stored.restore(ida);
            check(rows_of(database, v1.guid) == "0:" + crate_a.id + ",2:" + crate_b.id && where_is(database, crate_a.id) == "item.stabled_vehicle_crates", "(the first vehicle's crates are untouched)");
            std::cout << "  [ok] a relog and a restart find the crates: load, load_world (a standing wagon, a placed deployable), and a deleted vehicle leaves no crate instance in the registry\n";
        }

        // ---- (h) the warehouse's crate tab: a crate between a warehouse's rows and a stabled vehicle's, in ONE transaction ----
        {
            // v1 holds two crates (slots 0 and 2); a third crate stands in the warehouse's crate tab at Winstead, slot 5.
            const ItemInstance crate_x = crate_n(40);
            warehouse.save_container(ida, kWinstead, kTab, {{5, crate_x}});
            check(where_is(database, crate_x.id) == "item.warehouse_items", "(the crate is in the warehouse's rows)");
            const auto tab_rows = [&] {
                return count_of(database, "select count(*) from item.warehouse_items where character_id = $1 and node_id = $2 and container_record = $3", {ida, std::to_string(kWinstead), std::to_string(kTab)});
            };
            const CrateStore packed = store_with({{0, crate_a}, {1, crate_x}, {2, crate_b}});
            const auto leaves_the_tab = [&](Session& session) { WarehouseStore::write_container(session, ida, kWinstead, kTab, {}); };
            const auto before = seen();
            const auto seen_tab = [&] { return warehouse.load(ida, kWinstead).containers; };
            const auto tab_before = seen_tab();

            // Each half failing: the vehicle's rows refused (the row is Joe's behind memory's back: the warehouse's rows are not even reached), the warehouse's rows that fail after the vehicle's were written, and the
            // same instance in both at the commit.
            database.session().exec("update player.stabled_vehicles set character_id = $2 where vehicle_guid = $1", {v1.guid, joe});
            {
                bool reached = false;
                const auto result = stored.store_vehicle_crates_with_rows(ida, v1.guid, packed, [&](Session& session) {
                    reached = true;
                    leaves_the_tab(session);
                });
                check(!result.done && !result.healed && !reached && seen_tab() == tab_before, "the vehicle's rows refused: not healed, the warehouse's rows never reached, nothing moved");
            }
            database.session().exec("update player.stabled_vehicles set character_id = $2 where vehicle_guid = $1", {v1.guid, ida});
            {
                const auto result = stored.store_vehicle_crates_with_rows(ida, v1.guid, packed, [&](Session& session) {
                    leaves_the_tab(session);
                    throw std::invalid_argument("the warehouse's rows cannot be written");
                });
                check(!result.done && !result.healed && !result.why.empty(), "the warehouse's rows fail after the vehicle's were written: refused, not healed");
                check(seen() == before && seen_tab() == tab_before && tab_rows() == 1, "the vehicle's rows went back with them: both sides are as they were");
            }
            {
                const auto result = stored.store_vehicle_crates_with_rows(ida, v1.guid, packed, [](Session&) {});   // the crate would be in the warehouse and in the vehicle
                check(!result.done && !result.healed, "the same instance in the warehouse's rows and the vehicle's at the commit: 23505, refused, not healed");
                check(seen() == before && seen_tab() == tab_before && where_is(database, crate_x.id) == "item.warehouse_items", "nothing moved");
            }
            // The move: the crate leaves the tab and enters the vehicle's rows in one commit.
            {
                const auto result = stored.store_vehicle_crates_with_rows(ida, v1.guid, packed, leaves_the_tab);
                check(result.done && !result.healed, "the move commits");
                check(tab_rows() == 0 && rows_of(database, v1.guid) == "0:" + crate_a.id + ",1:" + crate_x.id + ",2:" + crate_b.id && where_is(database, crate_x.id) == "item.stabled_vehicle_crates",
                      "the crate is in the vehicle's rows and in no warehouse row, and the registry follows");
                check(*stored.vehicle_crates(ida, v1.guid) == packed && store.load_crates(ida, v1.guid) == packed, "memory holds the store after the commit, which is what the database holds");
            }
            // And back: the vehicle's slot 1 empties and the tab takes the crate at slot 7.
            {
                const auto result = stored.store_vehicle_crates_with_rows(ida, v1.guid, holding, [&](Session& session) { WarehouseStore::write_container(session, ida, kWinstead, kTab, {{7, crate_x}}); });
                check(result.done && tab_rows() == 1 && rows_of(database, v1.guid) == "0:" + crate_a.id + ",2:" + crate_b.id && where_is(database, crate_x.id) == "item.warehouse_items" &&
                          *stored.vehicle_crates(ida, v1.guid) == holding,
                      "the reverse move commits: the crate is in the warehouse's row at slot 7 and in no vehicle row");
            }
            // An unknown outcome: the move was committed behind (another writer), and this call's answer was lost -- the vehicle's rows are read again and memory adopts them.
            {
                store.save_crates(ida, v1.guid, packed, [&](Session& session) { WarehouseStore::write_container(session, ida, kWinstead, kTab, {}); });   // the other writer's complete move
                check(*stored.vehicle_crates(ida, v1.guid) == holding, "(memory still holds the store as it was)");
                const auto result = stored.store_vehicle_crates_with_rows(ida, v1.guid, packed, [](Session&) { throw DatabaseError("server closed the connection unexpectedly"); });
                check(result.healed && result.done && *stored.vehicle_crates(ida, v1.guid) == packed, "an unknown outcome the database says committed: healed, done, memory adopts the vehicle's rows");
                const auto lost = stored.store_vehicle_crates_with_rows(ida, v1.guid, holding, [](Session&) { throw DatabaseError("server closed the connection unexpectedly"); });
                check(lost.healed && !lost.done && *stored.vehicle_crates(ida, v1.guid) == packed && rows_of(database, v1.guid) == "0:" + crate_a.id + ",1:" + crate_x.id + ",2:" + crate_b.id,
                      "one that the database says did not commit: healed, not done, memory and rows are as they were");
            }
            // The tab changed between the read and the write (the reviewer review CR4b, finding E): the move is decided on a snapshot of the tab, and the warehouse's half replaces the container only if its rows are STILL that
            // snapshot -- read again inside the transaction. Here the snapshot is the empty tab, and another session put a crate in it since (the schedule of two server processes on one database): refused, a definite
            // refusal, with nothing written -- the vehicle's rows, memory, the registry and the tab, with the other session's crate in it, are as they were.
            {
                const ItemInstance other = crate_n(41);
                const std::map<uint32_t, ItemInstance> read;                    // the tab as the move was decided on: empty
                const CrateStore unpacked = holding;                            // the move: the vehicle's slot 1 empties, its crate goes to slot 3 of the tab
                warehouse.save_container(ida, kWinstead, kTab, {{0, other}});   // ... and another process put a crate in the tab since
                const auto then = seen();
                const auto tab_then = seen_tab();
                const auto result = stored.store_vehicle_crates_with_rows(ida, v1.guid, unpacked, [&](Session& session) {
                    WarehouseStore::replace_container(session, ida, kWinstead, kTab, read, {{3, crate_x}});
                });
                check(!result.done && !result.healed && !result.unresolved && result.why.find("another writer changed it") != std::string::npos,
                      "the tab changed since it was read: a DEFINITE refusal -- not done, not healed, not unresolved -- that says why");
                check(rows_of(database, v1.guid) == "0:" + crate_a.id + ",1:" + crate_x.id + ",2:" + crate_b.id && *stored.vehicle_crates(ida, v1.guid) == packed && seen_tab() == tab_then && seen() == then &&
                          where_is(database, other.id) == "item.warehouse_items" && where_is(database, crate_x.id) == "item.stabled_vehicle_crates",
                      "nothing was written: the vehicle's rows, memory, the registry and the tab -- the other session's crate is still in it -- are as they were");
                // The ordinary move, against the tab as it is: the snapshot is what the database holds, and the crate goes in beside the other one.
                const auto read_now = warehouse.load(ida, kWinstead).containers.at(kTab);
                const auto moved = stored.store_vehicle_crates_with_rows(ida, v1.guid, unpacked, [&](Session& session) {
                    WarehouseStore::replace_container(session, ida, kWinstead, kTab, read_now, {{0, other}, {3, crate_x}});
                });
                check(moved.done && !moved.healed && !moved.unresolved && rows_of(database, v1.guid) == "0:" + crate_a.id + ",2:" + crate_b.id && tab_rows() == 2 &&
                          where_is(database, crate_x.id) == "item.warehouse_items" && *stored.vehicle_crates(ida, v1.guid) == unpacked,
                      "the ordinary move, against a tab that is as it was read, goes");
                // For what follows: the vehicle holds its three crates again and the tab is empty.
                store.save_crates(ida, v1.guid, packed, [&](Session& session) { WarehouseStore::write_container(session, ida, kWinstead, kTab, {}); });
                stored.restore(ida);
                check(*stored.vehicle_crates(ida, v1.guid) == packed && tab_rows() == 0 && where_is(database, other.id).empty(), "(the first vehicle holds its three crates again and the tab is empty)");
            }
            std::cout << "  [ok] a crate between a warehouse's crate tab and a stabled vehicle's store is one transaction: each half failing leaves both sides as they were, the same instance in both is refused at the commit, memory follows "
                         "the commit, an unknown outcome is healed, and a tab that another writer changed since it was read refuses the move with nothing written\n";
        }

        // ---- (i) the back and a STABLED vehicle's box, with the goods GameServer's `caravan_move_crate` runs ----
        {
            // The captured drag of the crate on the back (the equipment's slot 53) into a stabled caravan's box and out again (CratePacking, `pack_with_back`) is the wagon's own transaction for a vehicle that stands
            // in the stable: the goods are EquipmentService's -- a Load is `remove_item` of the crate on the back, an Unload `place_equipped` into the cargo hold, as caravans.inl has them -- and the snapshot each
            // hands back is the back as it stands after, which the equipment sync is given. v2 stands in the stable at Winstead and its box is empty; v1's is full and must not move.
            aoc::items::ItemDefinitionCatalog definitions;
            const EquipmentService service(catalog, definitions, repository);
            const ItemInstance crate_p = crate_n(60), crate_q = crate_n(61), crate_r = crate_n(62);
            std::optional<InventorySnapshot> after;   // what the goods handed back
            const auto load = [&](const ItemInstance& crate, const std::string& vehicle, const CrateStore& next) {
                after.reset();
                return stored.store_vehicle_crates_with_goods(repository, ida, vehicle, next, [&] { after = service.remove_item(ida, "Fighter", 6, crate.id); });
            };
            const auto unload = [&](const ItemInstance& crate, const std::string& vehicle, const CrateStore& next) {
                after.reset();
                return stored.store_vehicle_crates_with_goods(repository, ida, vehicle, next, [&] { after = service.place_equipped(ida, "Fighter", 6, crate, EquipSlot::CargoHold).inventory; });
            };
            const auto back_of = [&]() -> std::optional<ItemInstance> {
                const auto bag = repository.load(ida);
                const auto found = bag->equipment.find(EquipSlot::CargoHold);
                if (found == bag->equipment.end()) return std::nullopt;
                return found->second;
            };
            const std::string first_rows = rows_of(database, v1.guid);
            check(stored.vehicles(ida)[1].guid == v2.guid && stored.vehicles(ida)[1].state == StabledVehicle::kStabled && stored.vehicle_crates(ida, v2.guid)->held() == 0 && !back_of() &&
                      !first_rows.empty(),
                  "(the second vehicle stands in the stable with an empty box, the back is empty, the first vehicle's box is full)");

            // A Load: the crate on the back goes into slot 0 of the stabled vehicle's box.
            grant_back(crate_p);
            const CrateStore holding_p = store_with({{0, crate_p}});
            const auto packed_p = load(crate_p, v2.guid, holding_p);
            check(packed_p.done && !packed_p.healed && packed_p.why.empty(), "a Load commits");
            check(rows_of(database, v2.guid) == "0:" + crate_p.id && where_is(database, crate_p.id) == "item.stabled_vehicle_crates" && rows_of(database, v1.guid) == first_rows,
                  "the crate is in the stabled vehicle's rows and nowhere else, the registry follows, and the other vehicle's rows did not move");
            check(!back_of() && !elsewhere.load(ida)->equipment.contains(EquipSlot::CargoHold), "the back is empty: in the cache and in the database");
            check(after && !after->equipment.contains(EquipSlot::CargoHold) && after->backpack == repository.load(ida)->backpack && after->equipment == repository.load(ida)->equipment,
                  "the snapshot the goods handed back is the back as it stands after: without the crate");
            check(*stored.vehicle_crates(ida, v2.guid) == holding_p && store.load_crates(ida, v2.guid) == holding_p, "memory holds the box after the commit, which is what the database holds");

            // An Unload: the crate leaves slot 0 and is on the back again, the same instance (its GUID, creation, CrateGuid and node).
            const auto unpacked_p = unload(crate_p, v2.guid, empty_store());
            check(unpacked_p.done && !unpacked_p.healed, "an Unload commits");
            check(back_of() == crate_p && elsewhere.load(ida)->equipment.at(EquipSlot::CargoHold) == crate_p && after && after->equipment.at(EquipSlot::CargoHold) == crate_p,
                  "the crate is on the back as the instance that went in, in the cache, the database and the snapshot the goods handed back");
            check(rows_of(database, v2.guid).empty() && where_is(database, crate_p.id) == "item.inventory_items" && rows_of(database, v1.guid) == first_rows &&
                      *stored.vehicle_crates(ida, v2.guid) == empty_store(),
                  "the box has no row and the registry says the bag; the other vehicle's rows did not move");

            // A second crate waits in the box (slot 1) while the first is on the back: what the refusals work on. Each step is a transaction of its own.
            check(load(crate_p, v2.guid, holding_p).done, "(the first crate goes into slot 0)");
            grant_back(crate_q);
            const CrateStore holding_pq = store_with({{0, crate_p}, {1, crate_q}}), holding_q = store_with({{1, crate_q}});
            check(load(crate_q, v2.guid, holding_pq).done, "(the second goes into slot 1)");
            check(unload(crate_p, v2.guid, holding_q).done && back_of() == crate_p && rows_of(database, v2.guid) == "1:" + crate_q.id,
                  "(the first is on the back again: the box holds the second alone)");

            // Each refusal leaves the rows, the registry, the bag (database and cache) and memory as they were, and is not healed: the domain's and the database's verdicts leave no doubt.
            const auto before = seen();
            const auto refused = [&](const std::string& what, const aoc::net::CommitOutcome& result) {
                check(!result.done && !result.healed && !result.why.empty(), what + ": refused, with a reason, not healed");
                check(seen() == before, what + ": the rows, the registry, the bag (database and cache) and memory are as they were");
            };
            // The back is taken: an Unload of the second crate onto it. `place_equipped` throws, nothing is stored.
            refused("an Unload onto a back that is taken", unload(crate_q, v2.guid, empty_store()));
            check(!after && back_of() == crate_p, "the goods threw: no snapshot, and the first crate is on the back still");
            // The crate is not on the back: a Load of a crate the character does not own. `remove_item` throws, nothing is stored.
            refused("a Load of a crate that is not on the back", load(crate_r, v2.guid, store_with({{1, crate_q}, {2, crate_r}})));
            check(!after, "the goods threw: no snapshot");
            // The vehicle's row is refused (it is another character's behind memory's back): the goods' own save runs the vehicle's write inside its transaction, and the refusal comes out of the save -- the crate
            // left the back in the transaction and went back with its rollback.
            database.session().exec("update player.stabled_vehicles set character_id = $2 where vehicle_guid = $1", {v2.guid, joe});
            refused("a Load into a vehicle whose row is refused", load(crate_p, v2.guid, store_with({{0, crate_p}, {1, crate_q}})));
            check(!after && back_of() == crate_p && where_is(database, crate_p.id) == "item.inventory_items",
                  "the refusal came out of the goods' save: no snapshot, the crate is on the back and in the registry as the inventory's");
            database.session().exec("update player.stabled_vehicles set character_id = $2 where vehicle_guid = $1", {v2.guid, ida});

            // The same instance on the back and in the box at the commit: the crate is in the box's rows (`next` keeps it) and the Unload puts it on the back too. The registry refuses it (23505).
            check(load(crate_p, v2.guid, holding_pq).done && !back_of(), "(the first crate goes into the box again, the back is free)");
            {
                const auto then = seen();
                const auto result = unload(crate_q, v2.guid, holding_pq);
                check(!result.done && !result.healed && seen() == then && !back_of() && where_is(database, crate_q.id) == "item.stabled_vehicle_crates",
                      "an Unload that leaves the crate in the box's rows: 23505 at the commit, refused, not healed, the crate is in the rows only");
            }

            // An unknown outcome: the transaction COMMITTED -- the goods' own save is the commit, the inventory's row and the box's rows together -- and the answer was lost. The database is read again, once: it holds
            // the move, so it happened, and the cache and memory are the database's.
            grant_back(crate_r);
            {
                const CrateStore three = store_with({{0, crate_p}, {1, crate_q}, {2, crate_r}});
                LogCapture captured;
                const auto result = stored.store_vehicle_crates_with_goods(repository, ida, v2.guid, three, [&] {
                    service.remove_item(ida, "Fighter", 6, crate_r.id);
                    throw DatabaseError("server closed the connection unexpectedly");
                });
                check(result.healed && result.done && result.why.empty(), "an unknown outcome that the database says committed: healed, and the move happened");
                check(captured.says("outcome unknown, re-read") && captured.says("were read again: the database holds 3 crates there, so the move happened"),
                      "the log says it was read again and what the database held: " + captured.text());
                check(rows_of(database, v2.guid) == "0:" + crate_p.id + ",1:" + crate_q.id + ",2:" + crate_r.id && where_is(database, crate_r.id) == "item.stabled_vehicle_crates" && !back_of() &&
                          *stored.vehicle_crates(ida, v2.guid) == three && rows_of(database, v1.guid) == first_rows,
                      "the crate is in the box's rows once, the back is empty, memory holds the box, and the other vehicle's rows did not move");
            }
            // And one the database says did NOT commit: the goods lose the connection before they save.
            {
                const auto then = seen();
                const auto result = stored.store_vehicle_crates_with_goods(repository, ida, v2.guid, holding_pq, [] { throw DatabaseError("server closed the connection unexpectedly"); });
                check(result.healed && !result.done && seen() == then, "an unknown outcome that the database says did not commit: healed, the move did not happen, everything is as it was");
            }
            std::cout << "  [ok] the back and a stabled vehicle's box, with EquipmentService's goods: a Load and an Unload move the inventory's row and the vehicle's rows together and the registry follows; a taken back, a crate that is not on "
                         "it, a refused vehicle row and a crate left in two places refuse the move with everything as it was; an unknown outcome is healed\n";
        }
        // ---- (j) a crate from the GROUND: Collect Cargo's transaction, the vehicle's rows alone ----
        {
            // A crate with NO row on the ground (its dropper's bags were memory only) is in NO table: it left the back's row, and the registry's entry with it, when it was dropped. Collect Cargo (CaravanCollect, through
            // GameServer's `caravan_collect_store`) then writes the vehicle's rows alone -- `store_vehicle_crates_with_rows` with no other half. A fourth caravan, empty, takes the crates.
            const StabledVehicle v4 = caravan(0x8000, kWinstead);
            check(stored.purchase_vehicle(ida, v4, kCopper, 1000) == Sale::Done, "(a fourth caravan, with an empty box)");
            const ItemInstance crate_g = crate_n(70), crate_h = crate_n(71);
            check(where_is(database, crate_g.id).empty() && where_is(database, crate_h.id).empty(), "a crate on the ground is in no place the registry knows");
            const CrateStore with_g = store_with({{0, crate_g}});
            const auto first = stored.store_vehicle_crates_with_rows(ida, v4.guid, with_g, {});
            check(first.done && !first.healed && first.why.empty(), "the crate from the ground commits with the vehicle's rows alone");
            check(rows_of(database, v4.guid) == "0:" + crate_g.id && where_is(database, crate_g.id) == "item.stabled_vehicle_crates", "it is a row of the vehicle, and the registry has the instance in one place");
            check(*stored.vehicle_crates(ida, v4.guid) == with_g && store.load_crates(ida, v4.guid) == with_g, "memory holds the store after the commit, which is what the database holds");
            // A second crate takes the next slot: the complete store, both crates.
            const CrateStore with_gh = store_with({{0, crate_g}, {1, crate_h}});
            check(stored.store_vehicle_crates_with_rows(ida, v4.guid, with_gh, {}).done && rows_of(database, v4.guid) == "0:" + crate_g.id + ",1:" + crate_h.id &&
                      where_is(database, crate_h.id) == "item.stabled_vehicle_crates" && where_is(database, crate_g.id) == "item.stabled_vehicle_crates",
                  "a second crate from the ground adds a row, and the first stays: the store written is the complete one");
            // A relog (a restart reads the same rows) finds them: the vehicle's crates are in its row for good.
            aoc::net::CharacterPersistence relogged(database, world, character_store);
            relogged.restore(ida);
            const auto found = [&](aoc::net::CharacterPersistence& persistence) -> const StabledVehicle* {
                for (const auto& vehicle : persistence.vehicles(ida))
                    if (vehicle.guid == v4.guid) return &vehicle;
                return nullptr;
            };
            check(found(relogged) && found(relogged)->crates == with_gh && found(stored) && found(stored)->crates == with_gh, "a relog reads both crates back into the vehicle's store");

            // The refusals leave everything as it was and are not healed: a store of another grid, a vehicle that is not the character's, an instance the registry holds elsewhere already -- the same crate in the
            // warehouse's crate tab (a crate that is on the ground AND in a table: the registry's commit-time check, 23505) -- and a vehicle whose row is another character's behind memory's back.
            const CrateStore with_ghx = store_with({{0, crate_g}, {1, crate_h}, {2, crate_n(72)}});
            const auto then = seen();
            const auto rows_then = rows_of(database, v4.guid);
            {
                CrateStore wider = with_gh;
                wider.slots.push_back(std::nullopt);
                const auto result = stored.store_vehicle_crates_with_rows(ida, v4.guid, wider, {});
                check(!result.done && !result.healed && !result.why.empty() && rows_of(database, v4.guid) == rows_then && *stored.vehicle_crates(ida, v4.guid) == with_gh,
                      "a store of another grid than the vehicle's is refused, nothing written");
            }
            {
                const auto result = stored.store_vehicle_crates_with_rows(joe, v4.guid, with_ghx, {});
                check(!result.done && !result.healed && rows_of(database, v4.guid) == rows_then, "another character's call for the vehicle is refused");
            }
            warehouse.save_container(ida, kWinstead, kTab, {{5, crate_n(72)}});
            {
                const auto result = stored.store_vehicle_crates_with_rows(ida, v4.guid, with_ghx, {});
                check(!result.done && !result.healed && !result.why.empty(), "an instance the registry holds in the warehouse already is refused at the commit (23505), not healed");
                check(rows_of(database, v4.guid) == rows_then && *stored.vehicle_crates(ida, v4.guid) == with_gh && where_is(database, crate_n(72).id) == "item.warehouse_items" && seen() == then,
                      "the vehicle's rows, memory, the warehouse and the registry are as they were");
            }
            database.session().exec("update player.stabled_vehicles set character_id = $2 where vehicle_guid = $1", {v4.guid, joe});
            {
                const auto result = stored.store_vehicle_crates_with_rows(ida, v4.guid, with_gh, {});
                check(!result.done && !result.healed && *stored.vehicle_crates(ida, v4.guid) == with_gh,
                      "a vehicle whose row is another character's behind memory's back is refused by the rows' own compare-and-set");
            }
            database.session().exec("update player.stabled_vehicles set character_id = $2 where vehicle_guid = $1", {v4.guid, ida});
            warehouse.save_container(ida, kWinstead, kTab, {});
            check(where_is(database, crate_n(72).id).empty(), "(the warehouse's crate is gone again)");
            // #646: a crate on the ground that HAS A ROW in item.ground_crates (migration 190), which is how every crate lies there now. The row is under the instance registry as the vehicle's rows are, so the
            // crate in both at COMMIT is refused (23505); Collect Cargo (GameServer's `caravan_collect_store`) gives the row up in the same transaction, as the `rows` companion of this very call
            // (GroundCrateStore::take), and the registry then has the instance in ONE place. A row that is not there (another pick-up got there first) is GroundCrateGone, which refuses the move.
            {
                const ItemInstance crate_row = crate_n(73), crate_gone = crate_n(74);
                const CrateStore with_row = store_with({{0, crate_g}, {1, crate_h}, {2, crate_row}});
                const CrateStore with_gone = store_with({{0, crate_g}, {1, crate_h}, {2, crate_gone}});
                GroundCrateStore ground(database);
                GroundCrateRow row;
                row.item = crate_row;
                row.dropped_by_id = ida;
                row.dropped_by_name = "Dropper";
                row.spawn = {1, 2, 3};
                row.rest = {1, 2, 4};
                {
                    auto session = database.session();
                    Transaction transaction(session);
                    GroundCrateStore::insert(session, row, 43200);
                    transaction.commit();
                }
                check(where_is(database, crate_row.id) == "item.ground_crates", "(a crate that lies on the ground is a row of item.ground_crates, and the registry knows it there)");
                const auto take_row = [&](const std::string& instance) { return [instance](Session& session) { GroundCrateStore::take(session, instance); }; };
                // The row is gone before the pick: the companion's take throws GroundCrateGone, a rollback -- nothing written, not healed.
                {
                    const auto result = stored.store_vehicle_crates_with_rows(ida, v4.guid, with_gone, take_row(crate_gone.id));
                    check(!result.done && !result.healed && result.why.find("is not there any more") != std::string::npos,
                          "a crate whose row is gone is refused with GroundCrateGone's words, and not healed: " + result.why);
                    check(rows_of(database, v4.guid) == rows_then && where_is(database, crate_gone.id).empty() && *stored.vehicle_crates(ida, v4.guid) == with_gh,
                          "the vehicle's rows, memory and the registry are as they were");
                }
                // No companion: the instance would be in the vehicle's rows AND in its ground row -- refused at the commit (23505), nothing changes, and the ground row is still there.
                {
                    const auto result = stored.store_vehicle_crates_with_rows(ida, v4.guid, with_row, {});
                    check(!result.done && !result.healed && !result.why.empty(), "a crate stored without giving up its ground row is in two tables at COMMIT: refused (23505), not healed");
                    check(rows_of(database, v4.guid) == rows_then && where_is(database, crate_row.id) == "item.ground_crates" && ground.find(crate_row.id) && *stored.vehicle_crates(ida, v4.guid) == with_gh,
                          "the ground row is still there, the vehicle's rows and memory as they were");
                }
                // With the companion that takes the row: ONE transaction, the instance in one place.
                {
                    const auto result = stored.store_vehicle_crates_with_rows(ida, v4.guid, with_row, take_row(crate_row.id));
                    check(result.done && !result.healed && result.why.empty(), "a crate stored together with the take of its ground row commits");
                    check(rows_of(database, v4.guid) == "0:" + crate_g.id + ",1:" + crate_h.id + ",2:" + crate_row.id && where_is(database, crate_row.id) == "item.stabled_vehicle_crates" &&
                              !ground.find(crate_row.id) && *stored.vehicle_crates(ida, v4.guid) == with_row,
                          "it is a row of the vehicle and no longer a row of the ground; the registry has the instance in one place, and memory holds the store");
                }
            }
            // A vehicle that is deleted takes the crates that came from the ground with it, as the Caravan Master's reset says.
            check(stored.delete_vehicle(v4.guid) && rows_of(database, v4.guid).empty() && where_is(database, crate_g.id).empty() && where_is(database, crate_h.id).empty() && where_is(database, crate_n(73).id).empty(),
                  "a deleted vehicle leaves no crate instance in the registry");
            std::cout << "  [ok] a crate from the ground is a row of the vehicle in one transaction with no other half: the registry has it in one place, a relog finds it, and a refusal -- another grid, another character's "
                         "vehicle, an instance registered elsewhere -- leaves everything as it was\n";
        }
        // ---- (k) what a crate carries survives a relog, a disconnect and a restart exactly: fish crates (length 6, weight 7), mixed quality and origin ----
        {
            // A disconnect saves nothing a move had not: every move into or out of the store commits its rows in the move's own transaction, so a relog, a
            // disconnect and a restart all read the same rows back (CharacterPersistence::restore, StabledVehicleStore::load_world). The fish fields are the
            // captured ones (captured_trade_crate_add_fish_pkt309, tank_203_open_one_fish_pkt506): PersistedItemInstanceCustomData, as the item stores keep it.
            const auto fish_n = [&](uint32_t n, std::string length, std::string weight, uint32_t quality, uint64_t node) {
                ItemInstance crate{id_of(0xf0000 + n), {kSailfishCrate, 0}, ItemCreationState{quality, 100.0f, kMade + n}, 1, CrateOrigin{id_of(0xf1000 + n), node}};
                crate.custom_data = {{6, std::move(length)}, {7, std::move(weight)}};
                return crate;
            };
            const ItemInstance fish_a = fish_n(1, "58.534733", "7.179314", 3, kWinstead);
            const ItemInstance fish_b = fish_n(2, "52.822756", "5.852506", 1, kWinstead + 7);
            const ItemInstance pack = crate_n(80);  // a trade pack: quality 80, a CrateGuid and a node of its own
            check(fish_a.custom_data != fish_b.custom_data && fish_a.crate->node_purchased_from != fish_b.crate->node_purchased_from &&
                      pack.crate->node_purchased_from != fish_a.crate->node_purchased_from && pack.creation->quality != fish_a.creation->quality &&
                      fish_a.creation->quality != fish_b.creation->quality,
                  "(three crates, Caravan_Basic's 3 x 1, that differ in every field a store could mix up)");

            // A wagon in the world (Active, standing), as a driver who loaded it would leave it.
            StabledVehicle wagon = caravan(0x9000, 0);
            wagon.state = StabledVehicle::kActive;
            wagon.parked = ParkedAt{-613714.157, 383657.673, 12505.07, 12.5, ParkedAt::kGround};
            check(stored.add_active_vehicle(ida, wagon), "(an Active wagon)");
            CrateStore loaded = empty_store();
            const std::vector<std::pair<size_t, ItemInstance>> order{{0, pack}, {1, fish_a}, {2, fish_b}};
            for (const auto& [slot, crate] : order) {
                grant_back(crate);
                loaded.slots.at(slot) = crate;
                check(stored.store_vehicle_crates_with_goods(repository, ida, wagon.guid, loaded, goods_take(crate)).done, "a crate from the back into slot " + std::to_string(slot));
            }
            check(rows_of(database, wagon.guid) == "0:" + pack.id + ",1:" + fish_a.id + ",2:" + fish_b.id, "the three rows");
            const auto stored_fish = database.session().exec("select custom_data, quality, crate_guid from item.stabled_vehicle_crates where instance_id = $1", {fish_a.id});
            check(stored_fish.text(0, 0) == "6=58.534733;7=7.179314" && stored_fish.integer(0, 1) == 3 && stored_fish.text(0, 2) == fish_a.crate->crate_guid,
                  "the row holds the fish's length and weight as the item stores keep them, its quality and its CrateGuid");
            // Stored cargo is not carried: what a Collect objective, a hand-over and Player_GetItemCount count (for_each_carried) sees none of it.
            {
                int carried = 0;
                repository.load(ida)->for_each_carried([&](const ItemInstance& item) {
                    if (item.variant.item_id == kSailfishCrate || item.variant.item_id == kCrate) ++carried;
                });
                check(carried == 0, "a crate in the wagon is not a carried item: quest counts and hand-overs do not see it");
            }

            const auto wagon_in = [&](aoc::net::CharacterPersistence& persistence) -> const StabledVehicle* {
                for (const auto& vehicle : persistence.vehicles(ida))
                    if (vehicle.guid == wagon.guid) return &vehicle;
                return nullptr;
            };
            // A relog, and a disconnect (the same restore at the next login): exactly the three crates, every field.
            for (const char* how : {"a relog", "a disconnect and a login"}) {
                aoc::net::CharacterPersistence later(database, world, character_store);
                later.restore(ida);
                const StabledVehicle* back = wagon_in(later);
                check(back && back->crates == loaded, std::string(how) + " reads the wagon's store back exactly: ownership, slots, contents, quality, origin and the fish's measurements");
                check(back && back->crates.slots.at(1)->custom_data == fish_a.custom_data && back->crates.slots.at(2)->custom_data == fish_b.custom_data &&
                          back->crates.slots.at(2)->crate->node_purchased_from == kWinstead + 7 && back->crates.slots.at(0)->creation->quality == pack.creation->quality,
                      std::string("(") + how + ": the fish lengths and weights, the second fish's node and the pack's quality, field by field)");
            }
            // A restart: load_world stands the wagon again with them, still the owner's.
            bool stood = false;
            for (const auto& entry : stored.world_vehicles())
                if (entry.vehicle.guid == wagon.guid) {
                    stood = true;
                    check(entry.character_id == ida && entry.vehicle.state == StabledVehicle::kActive && entry.vehicle.crates == loaded,
                          "a restart's load_world stands the wagon, still the owner's, with the three crates exactly");
                }
            check(stood, "(the wagon is in the world after the restart)");
            check(store.load_crates(ida, wagon.guid) == loaded, "and the store's own read is the same");

            // Unloading one fish to the back keeps the other crates as they were, and the fish comes back with its measurements.
            CrateStore unloaded = loaded;
            unloaded.slots.at(1).reset();
            check(stored.store_vehicle_crates_with_goods(repository, ida, wagon.guid, unloaded, goods_give(fish_a)).done, "the first fish is unloaded to the back");
            const auto back_after = repository.load(ida);  // held: a range-for over load(...)->equipment would outlive the snapshot
            const auto on_back = back_after->equipment.find(EquipSlot::CargoHold);
            check(on_back != back_after->equipment.end() && on_back->second == fish_a, "the fish on the back is the one loaded: its length, weight, quality and origin");
            aoc::net::CharacterPersistence after(database, world, character_store);
            after.restore(ida);
            check(wagon_in(after) && wagon_in(after)->crates == unloaded, "a relog after the unload finds the two that stayed, exactly");
            take_back(fish_a);
            check(stored.delete_vehicle(wagon.guid) && rows_of(database, wagon.guid).empty(), "(the wagon is deleted again)");
            std::cout << "  [ok] fish crates (length, weight) and trade packs of mixed quality and origin: a relog, a disconnect and a restart read the wagon's store back exactly; "
                         "stored cargo is not carried; an unload keeps the measurements\n";
        }
        std::cout << "test_vehicle_crates: ok\n";
    } catch (const std::exception& error) {
        std::cerr << "test_vehicle_crates: FAILED: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
