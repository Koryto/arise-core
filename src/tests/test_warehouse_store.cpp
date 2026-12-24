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
#include "features/warehouse/data/warehouse_catalog.h"
#include "features/warehouse/storage/warehouse_store.h"
#include "protocol/emit/wallet_codec.h"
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

    // The Codex review CR4b, finding E: a container is replaced from a snapshot only if its rows are STILL that snapshot, read again in the transaction by the statement that deletes them. A move between a tab and a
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

    // Migration 201: the item chunks of every node become ONE item storage at node 0, and no item is lost. A database at 200 holds anna's chunks at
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

    // Purchased storage sections consolidation: what migration 201 takes from a character who kept full item storage at three nodes
    // and bought the same chunk at two of them. This pins what the merge does today (it passes on develop); it changes and compensates nothing. A database at
    // 200 holds perun's chunks at Joeva (_Default full, Level3_General and Level3_Citizen bought and full), Halcyon (_Default 5 items, Level5_General bought,
    // 3 items) and Miraleth (_Default full, Level3_General bought AGAIN and Level4_General, both full). Costs are design/warehouses.json item_chunks (Gold): Level3_Citizen 1, Level3_General 5, Level4_General 10, Level5_General 15.
    {
        // Verra_RVR_Joeva, _Halcyon, _Miraleth (design/warehouses.json nodes), ids ascending: the order the merge walks them.
        constexpr uint64_t kJoeva = 0x62d025765679ULL, kHalcyon = 0x62d042a5567cULL, kMiraleth = 0x62d042ef567dULL;
        constexpr uint64_t kDefault = 0x5429e67ef4cd0000ULL, kL3General = 0x5429e6952d770001ULL, kL3Citizen = 0x5429e6952d350000ULL,
                           kL4General = 0x5429e6952e470005ULL, kL5General = 0x5429e6952e4b0006ULL;
        const std::map<uint64_t, int> slots_of{{kDefault, 40}, {kL3General, 8}, {kL3Citizen, 8}, {kL4General, 8}, {kL5General, 8}};
        const std::map<uint64_t, int> gold_of{{kL3General, 5}, {kL3Citizen, 1}, {kL4General, 10}, {kL5General, 15}};
        const aoc::test::OwnDatabase old_schema(url, "aoc_test_warehouse_store_1971", aoc::test::OwnDatabase::Mode::Empty);
        Database old(old_schema.url());
        std::vector<Migration> before;
        for (const auto& migration : migrations())
            if (migration.version < 201) before.push_back(migration);
        assert(apply_schema(old, before) < 201);
        old.session().exec("insert into characters (id) values ('perun')");
        // Instance ids: the node's letter (j, h, m), then container index * 100 + slot.
        const auto node_letter = [](const std::string& instance) { return instance[instance.find_first_not_of('0')]; };
        std::map<uint64_t, std::vector<uint64_t>> bought;  // node -> chunk records, in purchase order
        int rows_in = 0;
        const auto fill = [&](uint64_t node, char where, int index, uint64_t container, int count) {
            for (int slot = 0; slot < count; ++slot, ++rows_in)
                old.session().exec("insert into item.warehouse_items (character_id, node_id, container_record, slot, instance_id, item_id, variation_id, quantity)"
                                   " values ('perun', $1::numeric, $2::numeric, $3, $4, 7, 0, 1)",
                                   {std::to_string(node), std::to_string(container), std::to_string(slot), fmt_id(where, index * 100 + slot)});
        };
        const auto buy = [&](uint64_t node, uint64_t record) {
            bought[node].push_back(record);
            old.session().exec("insert into item.warehouse_unlocks (character_id, node_id, record, seq) values ('perun', $1::numeric, $2::numeric, $3)",
                               {std::to_string(node), std::to_string(record), std::to_string(bought[node].size())});
        };
        buy(kJoeva, kL3General), buy(kJoeva, kL3Citizen), buy(kHalcyon, kL5General), buy(kMiraleth, kL3General), buy(kMiraleth, kL4General);
        // The wallet: a Gold row (the currency every chunk is priced in, WarehouseCatalog::kGold) and a Copper row (the coin a purchase is
        // charged in, WalletCodec::kCopper; WarehouseCatalog::kCopperPerGold is their 10000 ratio). A Copper refund would show in its row; the
        // Gold row does not live to the end (migration 231 strips it, below), so a Gold refund is what the ledger count is for.
        constexpr uint64_t kGold = aoc::world::WarehouseCatalog::kGold, kCopper = aoc::protocol::emit::WalletCodec::kCopper;
        old.session().exec("insert into economy.character_currencies (character_id, currency_def, amount) values ('perun', $1, 7), ('perun', $2, 123456)",
                           {std::to_string(kGold), std::to_string(kCopper)});
        const auto wallet_of = [&]() {
            std::vector<std::pair<std::string, std::string>> out;
            const auto rows = old.session().exec("select currency_def::text, amount::text from economy.character_currencies where character_id = 'perun' order by 1");
            for (int row = 0; row < rows.rows(); ++row) out.emplace_back(rows.text(row, 0), rows.text(row, 1));
            return out;
        };
        const auto wallet_before = wallet_of();
        assert(wallet_before.size() == 2);
        fill(kJoeva, 'j', 0, kDefault, 40), fill(kJoeva, 'j', 1, kL3General, 8), fill(kJoeva, 'j', 2, kL3Citizen, 8);
        fill(kHalcyon, 'h', 0, kDefault, 5), fill(kHalcyon, 'h', 1, kL5General, 3);
        fill(kMiraleth, 'm', 0, kDefault, 40), fill(kMiraleth, 'm', 1, kL3General, 8), fill(kMiraleth, 'm', 2, kL4General, 8);

        // Before 201 each node is a storage of its own: _Default's 40 free slots plus 8 per chunk bought THERE.
        int slots_before = 0, gold_before = 0;
        for (const uint64_t node : {kJoeva, kHalcyon, kMiraleth}) {
            slots_before += slots_of.at(kDefault);
            for (const auto record : bought[node]) slots_before += slots_of.at(record), gold_before += gold_of.at(record);
        }
        assert(slots_before == 160 && rows_in == 120 && gold_before == 36);
        const auto rows_of = [&]() {
            std::map<std::string, std::pair<uint64_t, int>> out;  // instance -> (container, slot), whatever its node
            const auto rows = old.session().exec("select instance_id, container_record::text, slot from item.warehouse_items where character_id = 'perun'");
            for (int row = 0; row < rows.rows(); ++row) out[rows.text(row, 0)] = {std::stoull(rows.text(row, 1)), static_cast<int>(rows.integer(row, 2))};
            return out;
        };
        const auto before_rows = rows_of();
        assert(static_cast<int>(before_rows.size()) == 120);

        assert(apply_schema(old) >= 201);
        WarehouseStore migrated(old);
        const auto items = migrated.load("perun", WarehouseStore::kGlobalItems);
        // Items: none is lost, every one is under node 0 with its instance and registry row.
        const auto after_rows = rows_of();
        assert(after_rows.size() == before_rows.size());
        for (const auto& [instance, at] : before_rows) assert(after_rows.contains(instance));
        assert(old.session().exec("select count(*) from item.warehouse_items where character_id = 'perun' and node_id <> 0").integer(0, 0) == 0);
        assert(old.session().exec("select count(*) from item.instances i join item.warehouse_items w using (instance_id) where i.location = 'item.warehouse_items'"
                                  " and w.character_id = 'perun'").integer(0, 0) == 120);
        // Unlocks: the five purchases are four, the Level3_General bought at Miraleth is gone and not refunded (the function touches no wallet: the gold stays paid).
        assert((items.unlocked == std::vector<uint64_t>{kL3General, kL3Citizen, kL5General, kL4General}));
        assert(old.session().exec("select count(*) from item.warehouse_unlocks where character_id = 'perun'").integer(0, 0) == 4);
        int gold_kept = 0, slots_after = slots_of.at(kDefault);
        for (const auto record : items.unlocked) gold_kept += gold_of.at(record), slots_after += slots_of.at(record);
        assert(slots_after == 72 && gold_before - gold_kept == gold_of.at(kL3General));
        // ... and nothing is paid back: the Copper row holds what it held, no row is added, and no ledger line names perun. The Gold row
        // is gone, and not by 201: apply_schema runs to the newest migration, and 231 ("strip non-base Money-tier currency rows",
        // src/storage/postgres/schema.h) deletes every Gold and Silver row of the wallet table without touching Copper.
        const auto wallet_after = wallet_of();
        assert(wallet_after.size() == 1 && wallet_after.front().first == std::to_string(kCopper) && wallet_after.front().second == "123456");
        assert(old.session().exec("select count(*) from economy.money_ledger where holder = 'perun'").integer(0, 0) == 0);
        // Slots: 160 usable become 72. The 88 lost are two of the three nodes' _Default (2 * 40) and the second Level3_General (8).
        // Where the 120 items lie: every bought chunk full and inside its 8 slots; _Default holds the other 88, slots 0..87 without a gap, 48 of them past slot 39.
        int moved_from_miraleth = 0;
        for (const auto& [record, rows] : items.containers) {
            assert(slots_of.contains(record));
            if (record != kDefault) assert(static_cast<int>(rows.size()) == slots_of.at(record) && rows.rbegin()->first < static_cast<uint32_t>(slots_of.at(record)));
        }
        const auto& def = items.containers.at(kDefault);
        assert(def.size() == 88 && def.rbegin()->first == 87);
        // Joeva (the lowest node id) keeps every slot. Then the merge walks a node's rows by chunk record, then slot (schema.h warehouse_merge_items' cursor), and a
        // row whose slot is taken goes to the first free slot of _Default, then of the bought chunks in unlock order, then past _Default's last slot:
        // Halcyon's _Default 0..4 take Level5_General 0..4 and its Level5_General 0..2 take 5..7; Miraleth's _Default 0..7 take Level4_General's 8 slots, its
        // _Default 8..39 go to _Default 40..71, its Level3_General to 72..79 and its own Level4_General, whose slots are now taken, to 80..87.
        for (const auto& [instance, at] : before_rows) {
            const auto& now = after_rows.at(instance);
            if (node_letter(instance) == 'j') assert(now == at);
            if (node_letter(instance) == 'm') moved_from_miraleth += now != at;
        }
        assert(moved_from_miraleth == 56);
        const auto& l5 = items.containers.at(kL5General);
        for (int slot = 0; slot < 5; ++slot) assert(l5.at(slot).id == fmt_id('h', slot));
        for (int slot = 5; slot < 8; ++slot) assert(l5.at(slot).id == fmt_id('h', 100 + slot - 5));
        for (int slot = 0; slot < 8; ++slot) assert(items.containers.at(kL4General).at(slot).id == fmt_id('m', slot));
        for (int slot = 40; slot < 72; ++slot) assert(def.at(slot).id == fmt_id('m', slot - 32));
        for (int slot = 72; slot < 80; ++slot) assert(def.at(slot).id == fmt_id('m', 100 + slot - 72));
        for (int slot = 80; slot < 88; ++slot) assert(def.at(slot).id == fmt_id('m', 200 + slot - 80));
        std::cout << "  [ok] #1971 migration 201: 120 items kept; usable slots 160 -> 72; the Level3_General bought twice is one unlock, its 5 Gold"
                     " not refunded (wallet and ledger untouched); Miraleth's 56 items all moved, 48 past _Default's slot 39\n";
    }

    database.session().exec("delete from characters where id = $1", {"anna"});
    assert(store.load("anna", kNode).containers.empty() && store.load("anna", kNode).unlocked.empty() && store.load("anna", kNode).specialized.empty());
    assert(database.session().exec("select count(*) from warehouse_specializations where character_id = 'anna'").integer(0, 0) == 0);
    assert(store.load("bert", kNode).specialized.size() == 1);  // bert's row is not touched by anna's cascade
    std::cout << "  [ok] the cascade on character delete\n";
    std::cout << "test_warehouse_store: ok\n";
    return 0;
}
