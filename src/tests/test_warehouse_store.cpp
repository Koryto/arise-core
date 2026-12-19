#ifdef NDEBUG
#undef NDEBUG
#endif
// WarehouseStore (features/warehouse/storage/warehouse_store.h, migration 26, docs/warehouse.md "Persistence"): a
// container's items round-trip with their GUID, creation state and crate origin; a rewrite replaces a container whole;
// the unlocks keep their purchase order; and a move between the inventory and a container is ONE transaction
// (PostgresInventoryRepository::with_companion): when the inventory save fails the container is not written, and when
// the companion fails the inventory is not.
//
// Skipped without AOC_DATABASE_URL, like every Postgres test; runs in a database of its own (pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/caravans/storage/stabled_vehicle_store.h"   // VehicleWriteRefused: the refusal replace_container throws
#include "features/warehouse/storage/warehouse_store.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"

#include <cassert>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>

using namespace aoc::storage::pg;
using aoc::items::InventorySnapshot;
using aoc::items::ItemInstance;
using aoc::items::PostgresInventoryRepository;

namespace {

ItemInstance stack(const std::string& id, uint64_t item, uint32_t quantity) {
    ItemInstance out{id, {item, 0}, aoc::items::ItemCreationState{1, 100.0f, 777}, quantity};
    return out;
}
// A 32-hex instance id: `where` and the number, padded.
std::string fmt_id(char where, int n) {
    std::string out = std::to_string(n);
    return std::string(31 - out.size(), '0') + where + out;
}
ItemInstance crate(const std::string& id) {
    ItemInstance out{id, {0x5429e50873150005ULL, 0}, aoc::items::ItemCreationState{3, 100.0f, 9}, 1};
    out.crate = aoc::items::CrateOrigin{"6a30b7315159474abdcbd3298264359d", 0x5429e82cbafb002bULL};
    return out;
}
const std::string kA = "00000000000000000000000000000a01", kB = "00000000000000000000000000000a02",
                  kC = "00000000000000000000000000000a03", kD = "00000000000000000000000000000a04";
constexpr uint64_t kNode = 0x5429e82cbafb002bULL, kTab = 0x5429e6a232260000ULL, kCrateTab = 0x5429e6a3b0850001ULL;

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_warehouse_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    const aoc::test::OwnDatabase schema(url, "aoc_test_warehouse_store");
    Database database(schema.url());
    assert(apply_schema(database) >= 26);
    for (const char* id : {"anna", "bert"}) database.session().exec("insert into characters (id) values ($1)", {id});
    WarehouseStore store(database);
    PostgresInventoryRepository inventories(database);

    assert(store.load("anna", kNode).containers.empty());
    auto enchanted = stack(kA, 0x5429e42c5199001fULL, 20);
    enchanted.enchantment = 7;
    store.save_container("anna", kNode, kTab, {{3, enchanted}, {0, stack(kB, 0x5429e42c5199002fULL, 3)}});
    store.save_container("anna", kNode, kCrateTab, {{19, crate(kC)}});
    store.save_container("bert", kNode, kTab, {{0, stack(kD, 1, 1)}});  // instance ids are unique (migration 29)
    {
        const auto holding = store.load("anna", kNode);
        assert(holding.containers.size() == 2 && holding.containers.at(kTab).size() == 2);
        const auto& got = holding.containers.at(kTab).at(3);
        assert(got.id == kA && got.quantity == 20 && got.variant.item_id == 0x5429e42c5199001fULL);
        assert(got.creation && got.creation->quality == 1 && got.creation->creation_time == 777);
        assert(got.enchantment == 7);
        const auto& held = holding.containers.at(kCrateTab).at(19);
        assert(held.crate && held.crate->crate_guid == "6a30b7315159474abdcbd3298264359d" &&
               held.crate->node_purchased_from == 0x5429e82cbafb002bULL);
        assert(store.load("anna", kNode + 1).containers.empty());  // another node
        std::cout << "  [ok] items round-trip with their GUID, creation state and crate origin\n";
    }
    store.save_container("anna", kNode, kTab, {{5, stack(kB, 0x5429e42c5199002fULL, 3)}});
    assert(store.load("anna", kNode).containers.at(kTab).size() == 1 && store.load("anna", kNode).containers.at(kTab).count(5));
    store.save_container("anna", kNode, kTab, {});
    assert(store.load("anna", kNode).containers.count(kTab) == 0 && store.load("bert", kNode).containers.at(kTab).size() == 1);
    std::cout << "  [ok] a rewrite replaces the container whole\n";

    // A free tab or chunk (copper 0): the purchase is the unlock row alone. The priced case is test_money_writers.
    assert(store.purchase("anna", kNode, 0x5429e695240c0004ULL, 1, 0) && store.purchase("anna", kNode, 0x5429e6952d770001ULL, 1, 0));
    assert(!store.purchase("anna", kNode, 0x5429e695240c0004ULL, 1, 0));
    const auto unlocked = store.load("anna", kNode).unlocked;
    assert(unlocked.size() == 2 && unlocked[0] == 0x5429e695240c0004ULL && unlocked[1] == 0x5429e6952d770001ULL);
    assert(store.load("bert", kNode).unlocked.empty());
    std::cout << "  [ok] unlocks come back in purchase order, a repeat is refused\n";

    // A deposit: the item leaves the inventory and enters the container in ONE transaction.
    {
        InventorySnapshot before;
        before.owner_id = "anna";
        before.class_name = "Fighter";
        before.backpack_capacity = 10;
        before.backpack.emplace(2, stack(kA, 0x5429e42c5199001fULL, 20));
        inventories.save(before);
        auto after = before;
        after.backpack.clear();
        inventories.with_companion(
            [&](Session& session) { WarehouseStore::write_container(session, "anna", kNode, kTab, {{0, before.backpack.at(2)}}); },
            [&] { inventories.save(after); });
        assert(inventories.load("anna")->backpack.empty());
        assert(store.load("anna", kNode).containers.at(kTab).at(0).id == kA);

        // A companion that fails takes the inventory write with it.
        bool threw = false;
        try {
            inventories.with_companion(
                [&](Session&) { throw DatabaseError("the warehouse write failed"); }, [&] { inventories.save(before); });
        } catch (const DatabaseError&) { threw = true; }
        assert(threw && inventories.load("anna")->backpack.empty());  // `before` was not stored
        // An inventory save that fails (no owner) never runs the companion.
        threw = false;
        try {
            InventorySnapshot nobody;
            inventories.with_companion(
                [&](Session& session) { WarehouseStore::write_container(session, "anna", kNode, kTab, {}); },
                [&] { inventories.save(nobody); });
        } catch (const std::exception&) { threw = true; }
        assert(threw && store.load("anna", kNode).containers.at(kTab).size() == 1);
        // An operation that saves nothing is refused, not silently dropped.
        threw = false;
        try { inventories.with_companion([](Session&) {}, [] {}); } catch (const DatabaseError&) { threw = true; }
        assert(threw);
        std::cout << "  [ok] a deposit is one transaction: a failing companion or inventory save changes neither\n";
    }

    // A move or a swap between two containers of one node (the clerk's chunk to chunk, tab to tab): warehouse_items' unique (instance_id) is not deferrable, so written one container after the other the first
    // insert meets the row the second still holds (23505). write_containers deletes every container's rows first. Anna's two chunks: kChunk1 holds kE and kF, kChunk2 holds kG.
    {
        const std::string kE = "00000000000000000000000000000b05", kF = "00000000000000000000000000000b06", kG = "00000000000000000000000000000b07";
        constexpr uint64_t kChunk1 = 0x5429e67ef4cd0000ULL, kChunk2 = 0x5429e6952d770001ULL;
        using Slots = std::map<uint32_t, ItemInstance>;
        const auto write = [&](const std::map<uint64_t, Slots>& containers) {
            auto session = database.session();
            Transaction transaction(session);
            WarehouseStore::write_containers(session, "anna", kNode, containers);
            transaction.commit();
        };
        const auto ids = [&](uint64_t container) {
            const auto holding = store.load("anna", kNode);
            const auto found = holding.containers.find(container);
            std::string out;
            if (found != holding.containers.end())
                for (const auto& [slot, item] : found->second) out += (out.empty() ? "" : ",") + std::to_string(slot) + ":" + item.id + "x" + std::to_string(item.quantity);
            return out;
        };
        store.save_container("anna", kNode, kChunk1, {{0, stack(kE, 1, 4)}, {1, stack(kF, 2, 1)}});
        store.save_container("anna", kNode, kChunk2, {{0, stack(kG, 3, 5)}});
        // A Move: kE leaves the first chunk for the second, its instance kept.
        write({{kChunk1, {{1, stack(kF, 2, 1)}}}, {kChunk2, {{0, stack(kG, 3, 5)}, {1, stack(kE, 1, 4)}}}});
        assert(ids(kChunk1) == "1:" + kF + "x1" && ids(kChunk2) == "0:" + kG + "x5,1:" + kE + "x4");
        // A Swap: kF and kG exchange containers, each keeping its instance; in the first-touch order this would fail on kChunk1's insert of kG.
        write({{kChunk1, {{1, stack(kG, 3, 5)}}}, {kChunk2, {{0, stack(kF, 2, 1)}, {1, stack(kE, 1, 4)}}}});
        assert(ids(kChunk1) == "1:" + kG + "x5" && ids(kChunk2) == "0:" + kF + "x1,1:" + kE + "x4");
        // Both orders of the containers in the map are the same write, and a container written empty loses its rows.
        write({{kChunk2, {}}, {kChunk1, {{1, stack(kE, 1, 4)}, {2, stack(kG, 3, 5)}}}});
        assert(ids(kChunk1) == "1:" + kE + "x4,2:" + kG + "x5" && ids(kChunk2).empty());
        // A duplicate instance across the containers is still refused, and rolls the whole write back.
        bool threw = false;
        try { write({{kChunk1, {{1, stack(kE, 1, 4)}}}, {kChunk2, {{0, stack(kE, 1, 4)}}}}); } catch (const DatabaseError&) { threw = true; }
        assert(threw && ids(kChunk1) == "1:" + kE + "x4,2:" + kG + "x5" && ids(kChunk2).empty());
        // The checks are the single writer's: no container record is refused before anything is deleted.
        threw = false;
        try { write({{0, {}}}); } catch (const std::invalid_argument&) { threw = true; }
        assert(threw);
        store.save_container("anna", kNode, kChunk1, {});
        std::cout << "  [ok] a move or a swap between two containers is written in two phases (delete all, insert all); a duplicate instance rolls it back\n";
    }

    // The reviewer review CR4b, finding E: a container is replaced from a snapshot only if its rows are STILL that snapshot, read again in the transaction by the statement that deletes them. A move between a tab and a
    // stabled vehicle runs no inventory save whose revision could refuse it, and another server process that serves the same character's tab can change it between the caller's read and its write: replacing the whole
    // container from the old snapshot then erases what that process put there. Anna's crate tab holds one crate (slot 19).
    {
        const std::string kE = "00000000000000000000000000000a05", kF = "00000000000000000000000000000a06", kG = "00000000000000000000000000000a07", kH = "00000000000000000000000000000a08";
        const auto tab_ids = [&] {
            const auto holding = store.load("anna", kNode);
            const auto found = holding.containers.find(kCrateTab);
            std::string out;
            if (found != holding.containers.end())
                for (const auto& [slot, item] : found->second) out += (out.empty() ? "" : ",") + std::to_string(slot) + ":" + item.id;
            return out;
        };
        using Slots = std::map<uint32_t, ItemInstance>;
        const auto replace = [&](const Slots& expected, const Slots& slots) {
            auto session = database.session();
            Transaction transaction(session);
            WarehouseStore::replace_container(session, "anna", kNode, kCrateTab, expected, slots);
            transaction.commit();
        };
        const auto refused = [&](const Slots& expected, const Slots& slots) {
            try {
                replace(expected, slots);
            } catch (const VehicleWriteRefused&) {
                return true;
            }
            return false;
        };
        // The ordinary move: the container is what the caller read, and is replaced.
        const Slots read = store.load("anna", kNode).containers.at(kCrateTab);
        assert(read.size() == 1 && read.at(19).id == kC);
        replace(read, {{19, crate(kC)}, {20, crate(kE)}});
        assert(tab_ids() == "19:" + kC + ",20:" + kE);
        // Another session ADDED a row since the read: refused, and the row is still there with the rest.
        const Slots two = {{19, crate(kC)}, {20, crate(kE)}};
        store.save_container("anna", kNode, kCrateTab, {{19, crate(kC)}, {20, crate(kE)}, {21, crate(kF)}});
        assert(refused(two, {{19, crate(kC)}, {20, crate(kE)}, {22, crate(kG)}}));
        assert(tab_ids() == "19:" + kC + ",20:" + kE + ",21:" + kF);
        // Another session REMOVED rows since the read.
        const Slots three = {{19, crate(kC)}, {20, crate(kE)}, {21, crate(kF)}};
        store.save_container("anna", kNode, kCrateTab, {{19, crate(kC)}});
        assert(refused(three, {}));
        assert(tab_ids() == "19:" + kC);
        // Another session put ANOTHER instance in the slot the snapshot names: the same slots, not the same crates.
        store.save_container("anna", kNode, kCrateTab, {{19, crate(kH)}});
        assert(refused({{19, crate(kC)}}, {{19, crate(kC)}}));
        assert(tab_ids() == "19:" + kH);
        // Another session changed a stack's QUANTITY in place (a Claim to Warehouse adds onto a stack: the same slot, the same instance): the
        // snapshot's quantity is not the row's, and the replacement would write over what that session added.
        {
            auto topped = stack(kH, 1, 7), was = topped;
            was.quantity = 5;
            store.save_container("anna", kNode, kCrateTab, {{19, topped}});
            auto planned = was;
            planned.quantity = 9;
            assert(refused({{19, was}}, {{19, planned}}));
            assert(store.load("anna", kNode).containers.at(kCrateTab).at(19).quantity == 7);
            replace({{19, topped}}, {{19, crate(kH)}});  // the snapshot that IS the row is replaced
            assert(tab_ids() == "19:" + kH);
        }
        // The review's schedule: the snapshot is an EMPTY tab, another process has put a crate in it since, and the stale replacement would delete it.
        assert(refused({}, {{3, crate(kG)}}));
        assert(tab_ids() == "19:" + kH);
        // A refusal rolls back what the transaction did before it: a row written first is not left behind.
        {
            bool threw = false;
            try {
                auto session = database.session();
                Transaction transaction(session);
                WarehouseStore::write_container(session, "anna", kNode, kTab, {{1, stack(kG, 1, 1)}});   // another container of the same character, written first
                WarehouseStore::replace_container(session, "anna", kNode, kCrateTab, {}, {{3, crate(kF)}});
                transaction.commit();
            } catch (const VehicleWriteRefused&) { threw = true; }
            const auto holding = store.load("anna", kNode);
            assert(threw && holding.containers.at(kTab).size() == 1 && holding.containers.at(kTab).at(0).id == kA && tab_ids() == "19:" + kH);   // the other container still holds the row it held
        }
        // An empty tab that is still empty is replaced; the rows of another character or of another container of the same one are not the container's and are left alone.
        store.save_container("anna", kNode, kCrateTab, {});
        replace({}, {{3, crate(kG)}});
        assert(tab_ids() == "3:" + kG && store.load("bert", kNode).containers.at(kTab).size() == 1);
        replace({{3, crate(kG)}}, {});
        assert(tab_ids().empty());
        // The function's own refusal (migration 148) is AR004, whose message names the counts; the store maps it to VehicleWriteRefused (above).
        {
            store.save_container("anna", kNode, kCrateTab, {{19, crate(kH)}});
            std::string state, what;
            try {
                auto session = database.session();
                session.exec("select item.warehouse_replace_container('anna', $1::numeric, $2::numeric, '[]'::jsonb, '[]'::jsonb)", {std::to_string(kNode), std::to_string(kCrateTab)});
            } catch (const DatabaseError& error) { state = error.sqlstate(); what = error.what(); }
            assert(state == kWarehouseChanged && what.find("holds 1 item(s) now and the move was decided on 0") != std::string::npos && tab_ids() == "19:" + kH);
            store.save_container("anna", kNode, kCrateTab, {});
        }
        // What the tables cannot hold is refused before anything is deleted, by both writers (they share the check): no character, no container. Node 0 is no refusal:
        // it is the item storage (WarehouseStore::kGlobalItems, migration 201).
        {
            const auto invalid = [&](const std::function<void(Session&)>& write) {
                try {
                    auto session = database.session();
                    write(session);
                } catch (const std::invalid_argument&) {
                    return true;
                }
                return false;
            };
            assert(invalid([&](Session& session) { WarehouseStore::replace_container(session, "", kNode, kCrateTab, {}, {}); }));
            assert(invalid([&](Session& session) { WarehouseStore::write_container(session, "", kNode, kCrateTab, {}); }));
            assert(invalid([&](Session& session) { WarehouseStore::write_container(session, "anna", kNode, 0, {}); }));
        }
        std::cout << "  [ok] replace_container: the container is replaced only if its rows are still the snapshot -- an added row, a removed one, another instance in the slot and a crate in a tab read as empty each refuse it "
                     "(VehicleWriteRefused, nothing written, the transaction rolled back), and the ordinary move goes\n";
    }

    // Specialization (migration 100, docs/warehouse.md "Specialization"): the SWTD record a tab was changed to, per character, node and tab, written only while the tab holds no item. Anna's kTab still holds
    // kA here (the deposit above), kEmptyTab holds nothing.
    {
        constexpr uint64_t kEmptyTab = 0x5429e6a232260002ULL, kOtherEmptyTab = 0x5429e6a232260003ULL;
        constexpr uint64_t kLumber = 0x5429e6eeeb7a000dULL, kMining = 0x5429e6eeef4d002cULL;
        assert(store.load("anna", kNode).specialized.empty());
        // specialize -> load: the record comes back under the tab's container record; another node, another character and another tab see nothing of it.
        assert(store.specialize("anna", kNode, kEmptyTab, kLumber));
        {
            const auto holding = store.load("anna", kNode);
            assert(holding.specialized.size() == 1 && holding.specialized.at(kEmptyTab) == kLumber);
            assert(store.load("anna", kNode + 1).specialized.empty() && store.load("bert", kNode).specialized.empty());
        }
        // The same tab again overwrites (the empty tab may be changed to another kind), it does not add a row; a second tab keeps its own record.
        assert(store.specialize("anna", kNode, kEmptyTab, kMining));
        assert(store.specialize("anna", kNode, kOtherEmptyTab, kLumber));
        {
            const auto holding = store.load("anna", kNode);
            assert(holding.specialized.size() == 2 && holding.specialized.at(kEmptyTab) == kMining && holding.specialized.at(kOtherEmptyTab) == kLumber);
            assert(database.session().exec("select count(*) from warehouse_specializations where character_id = 'anna' and node_id = $1", {std::to_string(kNode)}).integer(0, 0) == 2);
        }
        // A tab that holds an item is refused: false, and nothing is written -- no new row for it, and the record of a tab that was specialized before it was filled stays as it was.
        assert(!store.specialize("anna", kNode, kTab, kLumber));
        assert(store.load("anna", kNode).specialized.count(kTab) == 0);
        store.save_container("anna", kNode, kEmptyTab, {{0, stack("00000000000000000000000000000c01", 0x5429e42c5199001fULL, 5)}});
        assert(!store.specialize("anna", kNode, kEmptyTab, kLumber));
        assert(store.load("anna", kNode).specialized.at(kEmptyTab) == kMining);
        // The same container of ANOTHER character is not the item's owner's: bert's empty tab specializes though anna's is full.
        assert(store.specialize("bert", kNode, kEmptyTab, kLumber) && store.load("bert", kNode).specialized.at(kEmptyTab) == kLumber);
        // What the table cannot hold is refused before anything is written: no record, no container.
        bool threw = false;
        try { store.specialize("anna", kNode, kOtherEmptyTab, 0); } catch (const std::invalid_argument&) { threw = true; }
        assert(threw && store.load("anna", kNode).specialized.at(kOtherEmptyTab) == kLumber);
        threw = false;
        try { store.specialize("anna", kNode, 0, kLumber); } catch (const std::invalid_argument&) { threw = true; }
        assert(threw);
        store.save_container("anna", kNode, kEmptyTab, {});
        std::cout << "  [ok] specialize: stored per character, node and tab; a repeat overwrites; a tab holding an item is refused with nothing written\n";
    }

    // Migration 201 (#1638): the item chunks of every node become ONE item storage at node 0, and no item is lost. A database at 200 holds anna's chunks at
    // Winstead (all 40 _Default slots), at Kal Torhum (_Default 0, 1 and 39, Level3_General 0) and under an estate (20 more _Default rows, written by the freehold's
    // old `own` mode), her Level3_General bought at two nodes and Level4_General at one, and a material tab and its unlock at Kal Torhum.
    {
        constexpr uint64_t kWinstead = 0x62d024b45678ULL, kEstate = 0x5429e7e3f6a10099ULL;
        constexpr uint64_t kDefault = 0x5429e67ef4cd0000ULL, kL3General = 0x5429e6952d770001ULL, kL4General = 0x5429e6952e470005ULL, kL3Tab = 0x5429e695240c0004ULL;
        const aoc::test::OwnDatabase old_schema(url, "aoc_test_warehouse_store_before_201", aoc::test::OwnDatabase::Mode::Empty);
        Database old(old_schema.url());
        std::vector<Migration> before;
        for (const auto& migration : migrations())
            if (migration_module_of(migration) == "core" && migration.version < 201) before.push_back(migration);
        assert(apply_schema(old, before) < 201);
        for (const char* id : {"anna", "bert"}) old.session().exec("insert into characters (id) values ($1)", {id});
        const auto put = [&](const std::string& who, uint64_t node, uint64_t container, int slot, const std::string& id) {
            old.session().exec("insert into item.warehouse_items (character_id, node_id, container_record, slot, instance_id, item_id, variation_id, quantity)"
                               " values ($1, $2::numeric, $3::numeric, $4, $5, 7, 0, 1)",
                               {who, std::to_string(node), std::to_string(container), std::to_string(slot), id});
        };
        const auto unlock = [&](uint64_t node, uint64_t record, int seq) {
            old.session().exec("insert into item.warehouse_unlocks (character_id, node_id, record, seq) values ('anna', $1::numeric, $2::numeric, $3)",
                               {std::to_string(node), std::to_string(record), std::to_string(seq)});
        };
        const auto id = [](char where, int n) { return fmt_id(where, n); };
        for (int slot = 0; slot < 40; ++slot) put("anna", kWinstead, kDefault, slot, id('w', slot));
        for (const int slot : {0, 1, 39}) put("anna", kNode, kDefault, slot, id('k', slot));
        put("anna", kNode, kL3General, 0, id('g', 0));
        put("anna", kNode, kL3Tab, 3, id('t', 3));
        for (int n = 0; n < 20; ++n) put("anna", kEstate, kDefault, n, id('e', n));
        put("bert", kNode, kDefault, 0, id('b', 0));
        unlock(kNode, kL3Tab, 1);
        unlock(kNode, kL3General, 2);
        unlock(kWinstead, kL3General, 1);
        unlock(kWinstead, kL4General, 2);
        const auto ids_of = [&](const std::string& who) {
            std::set<std::string> out;
            const auto rows = old.session().exec("select instance_id from item.warehouse_items where character_id = $1", {who});
            for (int row = 0; row < rows.rows(); ++row) out.insert(rows.text(row, 0));
            return out;
        };
        const auto anna_before = ids_of("anna");
        assert(anna_before.size() == 65);

        assert(apply_schema(old) >= 201);
        // Every item is still there, under the same instance, and still in the registry; only the tab's row stays at its node.
        assert(ids_of("anna") == anna_before);
        assert(old.session().exec("select count(*) from item.instances i join item.warehouse_items w using (instance_id) where i.location = 'item.warehouse_items'"
                                  " and w.character_id = 'anna'").integer(0, 0) == 65);
        assert(old.session().exec("select count(*) from item.warehouse_items where character_id = 'anna' and node_id <> 0").integer(0, 0) == 1);
        WarehouseStore migrated(old);
        const auto tabs = migrated.load("anna", kNode);
        assert(tabs.containers.size() == 1 && tabs.containers.at(kL3Tab).at(3).id == id('t', 3) && tabs.unlocked == std::vector<uint64_t>{kL3Tab});
        const auto items = migrated.load("anna", WarehouseStore::kGlobalItems);
        // The chunk bought at both nodes is one unlock, in the order of its first purchase (Winstead's node id is the lower): Level3_General, then Level4_General.
        assert((items.unlocked == std::vector<uint64_t>{kL3General, kL4General}));
        // Node order: Winstead's rows (the lowest node id) keep their slots; the estate's find _Default full and fill Level3_General, then Level4_General, the last
        // four go past _Default's 40 slots; Kal Torhum's four collide with taken slots and follow them there: 40 + 8 + 8 = 56 slots for 64 chunk items.
        const auto& def = items.containers.at(kDefault);
        for (int slot = 0; slot < 40; ++slot) assert(def.at(slot).id == id('w', slot));
        assert(items.containers.at(kL3General).size() == 8 && items.containers.at(kL3General).at(0).id == id('e', 0));
        assert(items.containers.at(kL4General).size() == 8 && items.containers.at(kL4General).at(7).id == id('e', 15));
        assert(def.size() == 48 && def.at(40).id == id('e', 16) && def.at(44).id == id('k', 0) && def.at(47).id == id('g', 0));
        // bert's one row moved alone, into his own store.
        assert(ids_of("bert").size() == 1 && migrated.load("bert", WarehouseStore::kGlobalItems).containers.at(kDefault).at(0).id == id('b', 0));

        // A binary from before 201 that still runs during the release's countdown writes a chunk under a node: the next read of the item storage takes it in.
        put("anna", kNode, kDefault, 5, id('s', 5));
        const auto after = migrated.load("anna", WarehouseStore::kGlobalItems);
        assert(after.containers.at(kDefault).size() == 49 && after.containers.at(kDefault).at(48).id == id('s', 5));
        assert(old.session().exec("select count(*) from item.warehouse_items where character_id = 'anna' and node_id <> 0").integer(0, 0) == 1);
        std::cout << "  [ok] migration 201: every node's item chunks and chunk unlocks become one item storage at node 0, every item kept (overflow past _Default's 40 slots); a late row is taken in on the next read\n";
    }

    database.session().exec("delete from characters where id = $1", {"anna"});
    assert(store.load("anna", kNode).containers.empty() && store.load("anna", kNode).unlocked.empty() && store.load("anna", kNode).specialized.empty());
    assert(database.session().exec("select count(*) from warehouse_specializations where character_id = 'anna'").integer(0, 0) == 0);
    assert(store.load("bert", kNode).specialized.size() == 1);  // bert's row is not touched by anna's cascade
    std::cout << "  [ok] the cascade on character delete\n";
    std::cout << "test_warehouse_store: ok\n";
    return 0;
}
