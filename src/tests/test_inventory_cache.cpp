// The inventory cache (docs/persistence.md "Inventory cache"): PostgresInventoryRepository answers the loads of a
// character the server attached at login from memory, and takes a new entry only from a commit that succeeded.
//
//   - lifecycle: not attached = the database every time; attached = filled by the first load, then free; detach drops
//     it; a relog reads the database afresh;
//   - what the cache holds equals what the database holds after every kind of change (the entry is the committed
//     snapshot, normalized the way a load reads it);
//   - a commit that fails (AR001 from a companion, 23505 from the function, a companion that throws, AR002) leaves
//     the entry exactly as it was, except that AR002 replaces it by the database's row;
//   - no staged change reaches the entry before its commit (a load is a copy);
//   - a writer that bypasses the cache (another process, the importer's unconditional save) is seen as AR002 by the
//     next action, which fails cleanly once and then runs;
//   - the round trips of a move, a vendor buy, a crate delivery and a warehouse deposit, with the character cached
//     and without (the "before"), counted by Database::statements().
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It works in a database of its own
// (aoc::test::OwnDatabase, pg_test_schema.h). Every check throws rather than assert()s, so a failed one still leaves
// through OwnDatabase's destructor, which drops the database.
#include "tests/pg_test_schema.h"
#include "features/plots/storage/node_plot_store.h"
#include "features/warehouse/storage/warehouse_store.h"
#include "items/inventory_cache.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::storage::pg;
using namespace aoc::items;

namespace {

constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;
constexpr uint64_t kCrateItem = 0x5429e85c4b090000ULL;  // Crate_Construction_Gathering_Mining (test_node_writes)
constexpr int64_t kNode = 0x5429e82cbafb002bLL, kPlot = 0x5429e4344e4000aaLL, kWoodshop = 0x5429e45e56d60812LL;

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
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

std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

ItemInstance ware(uint64_t n) { return ItemInstance{id_of(n), {0x3001, 0}, ItemCreationState{1, 100.0f, 777}, 1}; }
ItemInstance crate(uint64_t n) {
    return ItemInstance{id_of(n), {kCrateItem, 0}, ItemCreationState{1, 100.0f, 777}, 1};
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_inventory_cache: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_inventory_cache");
        Database database(owned.url());
        apply_schema(database);
        for (const char* id : {"anna", "bert", "carol", "erin", "ashes"})
            database.session().exec("insert into characters (id) values ($1)", {id});
        PostgresInventoryRepository repository(database);  // the server's, with a cache
        PostgresInventoryRepository elsewhere(database);   // another process: an admin tool, another server, the importer
        WalletStore wallets(database);

        std::map<std::string, std::vector<StartingItem>> starter_records{
            {"Fighter", {StartingItem{EquipSlot::Chest, ItemVariant{0x1001, 0}},
                         StartingItem{EquipSlot::ResourceBag, ItemVariant{0x1004, 0}}}}};
        StartingEquipmentCatalog catalog(starter_records);
        catalog.allow_item(ItemVariant{0x3001, 0});
        catalog.allow(ItemVariant{kCrateItem, 0}, EquipSlot::CargoHold);
        uint64_t serial = 0x1000;
        const auto new_id = [&] { return id_of(++serial); };
        const auto session = [&](PostgresInventoryRepository& from, const std::string& owner) {
            return InventorySession(catalog, from, owner, "Fighter", 10);
        };
        const auto statements = [&](const std::function<void()>& action) {
            const auto before = database.statements();
            action();
            return database.statements() - before;
        };
        // What the database holds, whatever the cache says.
        const auto stored = [&](const std::string& owner) { return elsewhere.load(owner)  /* never attached: the database */; };
        const auto cached = [&](const std::string& owner) { return repository.cache().get(owner); };

        // The pending-owner guard sits before every real durable write. A
        // refused companion must neither execute nor leak into the next save.
        {
            const std::string owner = "guard-owner", other = "guard-other";
            database.session().exec("insert into characters (id) values ($1), ($2)", {owner, other});
            auto first = session(repository, owner);
            first.grant_starting_equipment(new_id);
            auto unrelated = session(repository, other);
            unrelated.grant_starting_equipment(new_id);
            repository.attach(owner);
            const auto original = *repository.load(owner);
            repository.set_write_blocked([&](const std::string& id) { return id == owner; });
            const auto expect_refusal = [&](const std::function<void()>& action) {
                bool refused = false;
                const auto before = database.statements();
                try { action(); } catch (const std::logic_error&) { refused = true; }
                check(refused && database.statements() == before, "owner write refused before SQL");
                check(*repository.load(owner) == original && *cached(owner) == original,
                      "guard leaves readable inventory/cache proof unchanged");
            };
            expect_refusal([&] { repository.save(original); });
            expect_refusal([&] { repository.save_from(original, original.revision); });
            bool companion_ran = false;
            expect_refusal([&] {
                repository.with_companion([&](Session&) { companion_ran = true; },
                                          [&] { repository.save_from(original, original.revision); });
            });
            unrelated.grant_item(0, ware(0xd099));
            check(!companion_ran && stored(other)->backpack.at(0) == ware(0xd099),
                  "other owner writes work; refused companion does not leak");
            repository.set_write_blocked({});
            auto resumed = session(repository, owner);
            resumed.grant_item(0, ware(0xd098));
            check(stored(owner)->backpack.at(0) == ware(0xd098), "durable owner writes resume when guard clears");
            repository.detach(owner);
        }

        // ---- coherent carried-crate outcome read -------------------------------------------------------------
        {
            const std::string owner = "death-read", next_owner = "death-other";
            database.session().exec("insert into characters (id) values ($1), ($2)", {owner, next_owner});
            auto first = session(elsewhere, owner);
            check(first.grant_starting_equipment(new_id), "death-read starting equipment");
            auto original = crate(0xd001);
            original.creation = ItemCreationState{3, 85.5f, 1759400000};
            original.crate = CrateOrigin{"0123456789abcdef0123456789abcdef", 0x5429e3cd7b120000ULL};
            first.grant_equipped(EquipSlot::CargoHold, original);
            first.grant_item(0, ware(0xd002));
            repository.attach(owner);
            const auto before = *repository.load(owner);
            check(before.equipment.at(EquipSlot::CargoHold) == original, "carried crate stores complete identity and provenance");

            // The independent writer commits while this attached owner's cache
            // still describes the back before removal, as a lost reply can leave it.
            session(elsewhere, owner).remove_item(original.id);
            const auto expected = *stored(owner);
            auto exactly_removed = before;
            exactly_removed.equipment.erase(EquipSlot::CargoHold);
            ++exactly_removed.revision;
            check(expected == exactly_removed, "the committed state is only the original crate removed at revision+1");
            check(cached(owner) == before, "the attached cache still holds the original before the authoritative read");

            const auto [after, registered] = repository.reread_instance(owner, original.id);
            check(after && *after == expected && !registered, "coherent reread returns exact removal and registry absence");
            check(cached(owner) == after && repository.load(owner) == after,
                  "successful coherent reread replaces the attached cache with its complete stored snapshot");

            auto receiver = session(elsewhere, next_owner);
            check(receiver.grant_starting_equipment(new_id), "death-other starting equipment");
            receiver.grant_equipped(EquipSlot::CargoHold, original);
            const auto [still_removed, now_registered] = repository.reread_instance(owner, original.id);
            check(still_removed && *still_removed == expected && now_registered,
                  "registry presence elsewhere prevents mistaking another owner's crate for an unregistered drop");
            const auto [received, received_registered] = repository.reread_instance(next_owner, original.id);
            check(received && received_registered && received->equipment.at(EquipSlot::CargoHold) == original,
                  "the next owner's read preserves original instance, variant, quantity, creation, CrateGuid and node");

            // The next owner's removal is in flight: its statement ran and it holds the
            // commit gate, but its COMMIT has not landed (a reply that will be lost).
            {
                auto pending = database.session();
                Transaction delayed(pending);
                auto removed = *stored(next_owner);
                removed.equipment.erase(EquipSlot::CargoHold);
                PostgresInventoryRepository::store_staged(pending, {removed, removed.revision}, ItemTag{ItemReason::CrateDrop});
                PostgresInventoryRepository::lock_commit(pending, next_owner);
                bool unread = false;
                try { (void)repository.reread_instance(next_owner, original.id); }
                catch (const DatabaseError&) { unread = true; }
                check(unread, "a removal still holding the commit gate is not read back as uncommitted");
                delayed.commit();
            }
            const auto [landed, landed_registered] = repository.reread_instance(next_owner, original.id);
            check(landed && !landed->equipment.contains(EquipSlot::CargoHold) && !landed_registered,
                  "once the gate is released the read sees the late commit");
            std::cout << "  [ok] coherent crate read: stale cache bypass, exact removal/revision, registry absence, other owner\n";
        }

        // ---- the cache class alone ---------------------------------------------------------------------------
        {
            InventoryCache bare;
            InventorySnapshot snapshot;
            snapshot.owner_id = "x";
            snapshot.revision = 5;
            bare.put(snapshot);
            check(!bare.attached("x") && !bare.get("x"), "an owner that is not attached is never cached");
            bare.attach("x");
            check(bare.attached("x") && !bare.get("x"), "an attached owner starts empty");
            bare.put(snapshot);
            snapshot.revision = 4;
            bare.put(snapshot);
            check(bare.get("x")->revision == 5, "an older revision does not turn the entry back");
            snapshot.revision = 6;
            snapshot.backpack[0] = ItemInstance{id_of(1), {1, 0}, std::nullopt, 1, CrateOrigin{"", 0}};
            bare.put(snapshot);
            check(bare.get("x")->revision == 6 && !bare.get("x")->backpack.at(0).crate,
                  "an empty origin is stored as none, the way a load reads it");
            bare.invalidate("x");
            check(bare.attached("x") && !bare.get("x"), "invalidate empties the entry and keeps it attached");
            bare.detach("x");
            check(!bare.attached("x"), "detach removes it");
            std::cout << "  [ok] the cache class: attach, put, newer-only, normalize, invalidate, detach\n";
        }

        // ---- lifecycle -----------------------------------------------------------------------------------------
        {
            auto first = session(repository, "anna");  // not attached: the database, as before the cache
            check(first.grant_starting_equipment(new_id), "the starting grant");
            first.grant_item(0, ware(0x100));
            first.grant_item(1, ware(0x101));
            check(!cached("anna"), "an owner that is not attached is never cached, saves included");
            check(statements([&] { repository.load("anna"); }) == 2 && statements([&] { repository.load("anna"); }) == 2,
                  "without an entry every load is two statements (header, items)");

            repository.attach("anna");
            check(!cached("anna"), "attach alone reads nothing");
            check(statements([&] { repository.load("anna"); }) == 2, "the first load fills the entry from the database");
            check(cached("anna") && *cached("anna") == *stored("anna"), "the filled entry equals the database");
            check(statements([&] { repository.load("anna"); repository.load("anna"); }) == 0,
                  "an attached owner's loads are free");

            // Logout drops it; a relog loads fresh -- including what another writer changed meanwhile.
            repository.detach("anna");
            check(!cached("anna") && !repository.cache().attached("anna"), "logout drops the entry");
            check(statements([&] { repository.load("anna"); }) == 2, "after logout the database is read again");
            auto behind = stored("anna");
            behind->backpack.erase(1);
            elsewhere.save(*behind);  // a writer that is not the cache owner
            repository.attach("anna");
            check(repository.load("anna")->backpack.size() == 1 && *cached("anna") == *stored("anna"),
                  "a relog starts from the database, not from what an earlier session held");
            std::cout << "  [ok] lifecycle: filled by the first load, free afterwards, dropped at logout, fresh at relog\n";
        }

        // ---- a no-pile death cannot be replanned over a late COMMIT ------------------------------------------
        {
            // The inventory write is record-agnostic: this stack models a Glint-only loss, 25 -> 23, with no pile row as a receipt.
            InventorySnapshot initial;
            initial.owner_id = "ashes";
            initial.class_name = "Fighter";
            initial.backpack_capacity = 10;
            initial.backpack[0] = ware(0xa50);
            initial.backpack[0].quantity = 25;
            repository.save(initial);
            repository.attach(initial.owner_id);
            const auto before = *repository.load(initial.owner_id);
            auto charged = before;
            charged.backpack.at(0).quantity = 23;
            auto pending = database.session();
            Transaction delayed(pending);
            charged.revision = PostgresInventoryRepository::store_staged(pending, {charged, before.revision},
                ItemTag{ItemReason::PlayerDeath});
            PostgresInventoryRepository::lock_commit(pending, initial.owner_id);
            for (int attempt = 0; attempt < 3; ++attempt) {
                check(!repository.resync_after_commit(initial.owner_id),
                      "a no-pile death's in-flight commit remains pending after repeated read-back attempts");
                check(!cached(initial.owner_id), "a pending commit never publishes the uncommitted or stale snapshot to the cache");
            }
            check(stored(initial.owner_id)->backpack.at(0).quantity == 25, "the first death write has not committed yet");
            delayed.commit();  // Its answer was delayed past all the failed read-backs, not just the first one.
            check(repository.resync_after_commit(initial.owner_id), "read-back proceeds once the original commit released its gate");
            check(cached(initial.owner_id) && *cached(initial.owner_id) == *stored(initial.owner_id)
                && cached(initial.owner_id)->backpack.at(0).quantity == 23
                && cached(initial.owner_id)->revision == before.revision + 1,
                "the late no-pile commit is read back exactly once, without a second Glint charge");
            check(database.session().exec("select count(*) from item.loot_piles where character_id=$1", {initial.owner_id}).integer(0, 0) == 0,
                  "the Glint-only guard needs no synthetic pile receipt row");

            const auto committed = *cached(initial.owner_id);
            {
                auto rollback_session = database.session();
                Transaction abandoned(rollback_session);
                auto uncommitted = committed;
                uncommitted.backpack.at(0).quantity = 21;
                PostgresInventoryRepository::store_staged(rollback_session, {uncommitted, committed.revision},
                    ItemTag{ItemReason::PlayerDeath});
                PostgresInventoryRepository::lock_commit(rollback_session, initial.owner_id);
                check(!repository.resync_after_commit(initial.owner_id), "an abandoned death write is pending until it rolls back");
            }
            check(repository.resync_after_commit(initial.owner_id) && *cached(initial.owner_id) == committed,
                  "after rollback read-back proves that the death write did not land");
            auto retried = committed;
            retried.backpack.at(0).quantity = 21;
            repository.with_companion(
                [&](Session& companion) { PostgresInventoryRepository::lock_commit(companion, initial.owner_id); },
                [&] { repository.with_reason(ItemTag{ItemReason::PlayerDeath}, [&] {
                    repository.save_from(retried, committed.revision);
                }); });
            check(repository.resync_after_commit(initial.owner_id) && cached(initial.owner_id)->backpack.at(0).quantity == 21
                && cached(initial.owner_id)->revision == committed.revision + 1,
                "a rolled-back no-pile death may be retried once in an explicit gated transaction");
            std::cout << "  [ok] no-pile death read-back waits for a late commit or rollback, with no duplicate Glint charge\n";
        }

        // ---- the entry equals the database after every kind of change ---------------------------------------
        {
            const auto same = [&](const std::string& what) {
                check(cached("anna") && *cached("anna") == *stored("anna"), "the cache differs from the database after " + what);
            };
            auto s = session(repository, "anna");
            s.grant_item(2, ware(0x102));
            same("a grant");
            ItemInstance plain = ware(0x103);
            plain.crate = CrateOrigin{"", 0};  // no origin at all, as a load reads it
            s.grant_item(3, plain);
            same("an item with an empty crate origin");
            ItemInstance bought = ware(0x104);
            bought.crate = CrateOrigin{"", 0x5429e82cbafb002bULL};
            s.grant_item(4, bought);
            same("an item with a node origin");
            s.move_backpack_item(4, 5, bought.id);
            same("a move");
            session(repository, "anna").move_to_resource_bag(EquipSlot::ResourceBag, 5, 0, 4, bought.id);
            same("a move into the resource bag");
            session(repository, "anna").move_from_resource_bag(EquipSlot::ResourceBag, 0, 5, bought.id);
            same("the last item leaving the resource bag");
            check(cached("anna")->equipment.contains(EquipSlot::ResourceBag) && cached("anna")->resource_bags.empty(),
                  "the bag stayed worn and is empty again, with no row of its own");
            session(repository, "anna").remove_item(plain.id);
            same("a removal");
            session(repository, "anna").grant_equipped(EquipSlot::CargoHold, crate(0x105));
            same("a crate onto the back");
            // The quest storage (migration 82): its rows are container 3, read back into InventorySnapshot::quest.
            const auto orders = ware(0x106);
            session(repository, "anna").grant_quest_item(7, orders);
            same("a grant into the quest storage");
            check(stored("anna")->quest.size() == 1 && stored("anna")->quest.at(7) == orders,
                  "the quest storage's stack is read back from its rows as it was saved");
            session(repository, "anna").move_items({{Container::quest(), 7, Container::quest(), 99, orders.id}});
            same("a move within the quest storage");
            check(stored("anna")->quest.contains(99) && !stored("anna")->quest.contains(7) &&
                      !stored("anna")->backpack.contains(99),
                  "the move is stored in the quest storage, not the backpack");
            session(repository, "anna").remove_item(orders.id);
            same("a removal from the quest storage");
            check(stored("anna")->quest.empty(), "the quest storage is empty again");
            std::cout << "  [ok] the entry equals the database after grants, origins, moves, bag moves and removals\n";
        }

        // ---- a failed commit leaves the entry exactly as it was ---------------------------------------------
        {
            wallets.adjust("anna", kCopper, 1000, aoc::test::kSeedMoney);
            auto holder = session(repository, "carol");  // carol keeps an item anna will try to take too
            holder.grant_starting_equipment(new_id);
            holder.grant_item(0, ware(0x900));

            const auto before = *cached("anna");
            const auto unchanged = [&](const std::string& what) {
                check(cached("anna") && *cached("anna") == before, what + ": the entry must be exactly as it was");
                check(*stored("anna") == before, what + ": the database must be as it was");
            };

            // AR001: the companion's debit passes the balance, so the whole save rolls back.
            auto buy = session(repository, "anna");
            const auto buy_snapshot = buy.snapshot();
            check(sqlstate_of([&] {
                      repository.with_companion(
                          [&](Session& companion) { WalletStore::adjust(companion, "anna", kCopper, -5000, aoc::test::kSeedMoney); },
                          [&] { buy.grant_item(6, ware(0x200)); });
                  }) == kInsufficientFunds,
                  "a debit past the balance is AR001");
            unchanged("AR001");
            check(buy.snapshot() == buy_snapshot, "AR001: the session publishes nothing either");

            // 23505: an instance carol holds.
            auto twice = session(repository, "anna");
            check(sqlstate_of([&] { twice.grant_item(6, ware(0x900)); }) == "23505", "an instance held twice is 23505");
            unchanged("23505");

            // A companion that throws something that is not a database error.
            auto thrown = session(repository, "anna");
            bool threw = false;
            try {
                repository.with_companion([&](Session&) { throw std::runtime_error("companion"); },
                                          [&] { thrown.grant_item(6, ware(0x201)); });
            } catch (const std::runtime_error&) {
                threw = true;
            }
            check(threw, "the companion's exception reaches the caller");
            unchanged("a throwing companion");

            // A staged copy is a copy: changing what a load returned changes nothing in the entry.
            auto taken = *repository.load("anna");
            taken.backpack.clear();
            taken.equipment.clear();
            taken.revision = 99;
            unchanged("a caller editing the copy a load returned");
            std::cout << "  [ok] AR001, 23505, a throwing companion and a caller's edits leave the entry as it was\n";
        }

        // ---- AR002: another writer changed the row ---------------------------------------------------------
        {
            const auto behind = *cached("anna");
            auto bypass = session(elsewhere, "anna");  // GM tool / import / another server: not the cache owner
            bypass.grant_item(7, ware(0x300));
            check(*cached("anna") == behind && cached("anna")->revision < stored("anna")->revision,
                  "the writer behind the cache leaves the entry behind");

            auto action = session(repository, "anna");  // staged from the stale entry
            uint64_t cost = 0;
            const auto state = [&] {
                const auto start = database.statements();
                const auto sqlstate = sqlstate_of([&] { action.grant_item(8, ware(0x301)); });
                cost = database.statements() - start;
                return sqlstate;
            }();
            check(state == kStaleRevision, "an action staged from a stale entry is AR002");
            check(cost == 3, "AR002 costs the save and the reload (1 + 2 statements)");
            check(*cached("anna") == *stored("anna"), "after AR002 the cache equals the database");
            check(stored("anna")->backpack.contains(7) && !stored("anna")->backpack.contains(8),
                  "the refused action stored nothing, the other writer's change stands");

            // Fail + reload, no retry: the next action is staged from the fresh entry and runs, in one statement.
            check(statements([&] { session(repository, "anna").grant_item(8, ware(0x301)); }) == 1, "the next action is one statement");
            check(*cached("anna") == *stored("anna") && stored("anna")->backpack.contains(8), "and it stored");

            // The importer's unconditional save (expected revision NULL) bumps the revision as well.
            auto imported = *stored("anna");
            imported.backpack.erase(8);
            elsewhere.save(imported);
            check(sqlstate_of([&] { session(repository, "anna").grant_item(9, ware(0x302)); }) == kStaleRevision,
                  "an unconditional save behind the cache is seen as AR002 too");
            check(*cached("anna") == *stored("anna") && !cached("anna")->backpack.contains(8), "and the cache follows it");

            // A companion on a stale entry: the save is refused before the companion runs, and the entry follows the row.
            session(elsewhere, "anna").grant_item(9, ware(0x303));
            check(sqlstate_of([&] {
                      auto s = session(repository, "anna");
                      repository.with_companion(
                          [&](Session& companion) { WalletStore::adjust(companion, "anna", kCopper, -1, aoc::test::kSeedMoney); },
                          [&] { s.grant_item(8, ware(0x304)); });
                  }) == kStaleRevision,
                  "a stale entry under a companion is AR002 before the companion runs");
            check(*cached("anna") == *stored("anna"), "and the cache equals the database");
            std::cout << "  [ok] AR002: the action fails once, the cache equals the database, the next action runs\n";
        }

        // ---- hand-written SQL (migration 32): a direct change moves the revision, the cache never overwrites it ----
        {
            Database admin_pool(owned.url());  // a second connection pool: psql, the admin tool
            const auto admin = [&](const std::string& sql, const Parameters& values = {}) {
                admin_pool.session().exec(sql, values);
            };
            const auto revision = [&](const std::string& who) { return stored(who)->revision; };
            const auto moves = [&](const std::string& who, const std::string& what, const std::function<void()>& action,
                                   uint64_t by = 1) {
                const auto was = revision(who);
                action();
                check(revision(who) == was + by, what + ": the revision must move by exactly " + std::to_string(by) +
                                                     " (was " + std::to_string(was) + ", is " +
                                                     std::to_string(revision(who)) + ")");
            };
            const auto free_slot = [&] {
                for (uint32_t slot = 0; slot < 10; ++slot)
                    if (!stored("anna")->backpack.contains(slot)) return slot;
                throw std::runtime_error("no free slot for anna");
            };
            const auto slot_of = [](const InventorySnapshot& snapshot, const std::string& id) {
                for (const auto& [slot, item] : snapshot.backpack)
                    if (item.id == id) return std::optional<uint32_t>(slot);
                return std::optional<uint32_t>();
            };

            // item.replace_inventory still moves it by exactly one, whatever mix of rows it writes.
            const auto held = stored("anna")->backpack.begin()->second;
            moves("anna", "an insert by the function", [&] { session(repository, "anna").grant_item(free_slot(), ware(0x700)); });
            moves("anna", "an update by the function", [&] {
                session(repository, "anna").add_to_stack(Container::backpack(), *slot_of(*stored("anna"), held.id), 1, held.id, 20);
            });
            moves("anna", "a move (delete and insert) by the function", [&] {
                session(repository, "anna").move_backpack_item(*slot_of(*stored("anna"), held.id), free_slot(), held.id);
            });
            moves("anna", "a delete by the function", [&] { session(repository, "anna").remove_item(id_of(0x700)); });
            check(*cached("anna") == *stored("anna"), "the cache equals the database after the function's own writes");

            // A direct UPDATE of one item: +1, and the server's next save is AR002 -- it does not overwrite the change.
            moves("anna", "a direct UPDATE of one item", [&] {
                admin("update item.inventory_items set quantity = 7 where instance_id = $1", {held.id});
            });
            check(cached("anna")->revision < revision("anna"), "the cache is behind the admin's change");
            check(sqlstate_of([&] { session(repository, "anna").grant_item(free_slot(), ware(0x701)); }) == kStaleRevision,
                  "the server's next save after a direct UPDATE is AR002");
            check(*cached("anna") == *stored("anna"), "after AR002 the cache equals the database");
            const auto changed = [&](const InventorySnapshot& snapshot) {
                return snapshot.backpack.at(*slot_of(snapshot, held.id)).quantity;
            };
            check(changed(*cached("anna")) == 7, "the cache holds the admin's change");
            session(repository, "anna").grant_item(free_slot(), ware(0x701));
            check(changed(*stored("anna")) == 7, "the next save did not undo the admin's change");

            // Many rows in one statement: one bump. Two characters in one statement: one bump each.
            moves("anna", "a statement over every row of one character",
                  [&] { admin("update item.inventory_items set quantity = quantity where character_id = 'anna'"); });
            {
                const auto carol = revision("carol");
                moves("anna", "a statement over two characters", [&] {
                    admin("update item.inventory_items set quantity = quantity where character_id in ('anna', 'carol')");
                });
                check(revision("carol") == carol + 1, "the other character's revision moved too");
            }
            moves("anna", "a statement that touches no row of hers", [&] {
                admin("update item.inventory_items set quantity = quantity where character_id = 'carol'");
            }, 0);

            // A direct DELETE of an item: the cache must not resurrect it.
            const auto gone = stored("anna")->backpack.rbegin()->second;
            moves("anna", "a direct DELETE of an item", [&] {
                admin("delete from item.inventory_items where instance_id = $1", {gone.id});
            });
            check(cached("anna")->backpack.size() == stored("anna")->backpack.size() + 1, "the cache still holds the deleted item");
            check(sqlstate_of([&] { session(repository, "anna").grant_item(free_slot(), ware(0x702)); }) == kStaleRevision,
                  "the save made from the stale entry is refused");
            check(!slot_of(*stored("anna"), gone.id), "the refused save did not bring the deleted item back");
            session(repository, "anna").grant_item(free_slot(), ware(0x702));
            check(!slot_of(*stored("anna"), gone.id) && !slot_of(*cached("anna"), gone.id),
                  "the deleted item stays deleted after the next save");
            check(*cached("anna") == *stored("anna"), "the cache equals the database");

            // A direct INSERT, and a direct change of the header.
            moves("anna", "a direct INSERT of an item", [&] {
                admin("insert into item.inventory_items (character_id, container, bag_slot, slot, instance_id, item_id,"
                      " variation_id, quantity, quality, durability, creation_time)"
                      " values ('anna', 0, 0, $1::integer, $2, 12289, 0, 1, 1, 100, 777)",
                      {std::to_string(free_slot()), id_of(0x703)});
            });
            check(sqlstate_of([&] { session(repository, "anna").grant_item(free_slot(), ware(0x704)); }) == kStaleRevision &&
                      cached("anna")->revision == revision("anna"),
                  "a save after a direct INSERT is AR002 and the cache follows");
            check(slot_of(*cached("anna"), id_of(0x703)).has_value(), "the cache holds the admin's item");
            moves("anna", "a direct UPDATE of the header", [&] {
                admin("update item.inventories set backpack_capacity = backpack_capacity where character_id = 'anna'");
            });
            check(sqlstate_of([&] { session(repository, "anna").grant_item(free_slot(), ware(0x704)); }) == kStaleRevision,
                  "a save after a direct header UPDATE is AR002");
            session(repository, "anna").grant_item(free_slot(), ware(0x704));
            check(*cached("anna") == *stored("anna"), "the cache equals the database at the end");

            // TRUNCATE has no rows to name: every header moves by one, and the cache does not bring the items back.
            {
                const auto carol = revision("carol");
                moves("anna", "a TRUNCATE of the items", [&] { admin("truncate item.inventory_items"); });
                check(revision("carol") == carol + 1, "and every other header moved by exactly one too");
                check(!cached("anna")->backpack.empty(), "the cache still holds the wiped items");
                uint32_t unused = 0;  // free in the stale entry too, or staging would fail before the save
                while (cached("anna")->backpack.contains(unused)) ++unused;
                check(sqlstate_of([&] { session(repository, "anna").grant_item(unused, ware(0x705)); }) == kStaleRevision,
                      "the save from the stale entry is AR002");
                check(*cached("anna") == *stored("anna") && cached("anna")->backpack.empty() &&
                          cached("anna")->equipment.empty(),
                      "after AR002 the cache is empty like the database: nothing was re-inserted");
                session(repository, "anna").grant_item(free_slot(), ware(0x705));
                check(stored("anna")->backpack.size() == 1 && stored("anna")->equipment.empty(),
                      "the next save stores only its own item");
            }
            std::cout << "  [ok] hand-written SQL moves the revision once per statement and character, the function by one, "
                         "and the cache neither overwrites nor resurrects\n";
        }

        // ---- round trips -------------------------------------------------------------------------------------
        {
            struct Cost { uint64_t move = 0, buy = 0, delivery = 0, deposit = 0; };
            NodePlotStore plots(database);
            const aoc::world::NodePlotState woodshop{kWoodshop, 1, 14751229, {}, 0, 0, 0};
            plots.save(kNode, kPlot, &woodshop);

            // The same character twice: bert is never attached (the "before"), erin is (the "after").
            const auto measure = [&](const std::string& owner, uint64_t base) {
                auto setup = session(repository, owner);
                setup.grant_starting_equipment(new_id);
                setup.grant_item(0, ware(base + 1));
                setup.grant_item(1, ware(base + 2));
                setup.grant_equipped(EquipSlot::CargoHold, crate(base + 3));
                wallets.adjust(owner, kCopper, 1000, aoc::test::kSeedMoney);
                repository.load(owner);  // the login's load

                Cost cost;
                const std::string moved = repository.load(owner)->backpack.at(0).id;
                cost.move = statements([&] { session(repository, owner).move_backpack_item(0, 5, moved); });
                cost.buy = statements([&] {
                    auto s = session(repository, owner);
                    repository.with_companion(
                        [&](Session& companion) { WalletStore::adjust(companion, owner, kCopper, -100, aoc::test::kSeedMoney); },
                        [&] { s.grant_item(6, ware(base + 4)); });
                });
                // deliver_carried_crate: the read of the back, then the crate leaves with the plot's row.
                cost.delivery = statements([&] {
                    const auto held = repository.load(owner);
                    const auto on_back = held->equipment.at(EquipSlot::CargoHold);
                    auto s = session(repository, owner);
                    repository.with_companion(
                        [&](Session& companion) { NodePlotStore::write(companion, kNode, kPlot, &woodshop); },
                        [&] { s.remove_item(on_back.id); });
                });
                // carried_commit (warehouse.inl): the read of the bags, then the item leaves them with the container's rows.
                cost.deposit = statements([&] {
                    const auto held = repository.load(owner);
                    const auto item = held->backpack.at(1);
                    auto s = session(repository, owner);
                    repository.with_companion(
                        [&](Session& companion) {
                            WarehouseStore::write_container(companion, owner, kNode, 0x5429e6a232260000ULL, {{0, item}});
                        },
                        [&] { s.remove_item(item.id); });
                });
                return cost;
            };

            repository.attach("erin");
            const Cost before = measure("bert", 0x400);
            const Cost after = measure("erin", 0x500);
            check(*cached("erin") == *stored("erin"), "the cached character equals the database after the whole run");
            check(!cached("bert"), "the character that was never attached is still not cached");

            std::cout << "  statements per action        before  after\n"
                      << "    move an item               " << std::setw(6) << before.move << std::setw(7) << after.move << "\n"
                      << "    vendor buy (item + copper) " << std::setw(6) << before.buy << std::setw(7) << after.buy << "\n"
                      << "    crate delivery             " << std::setw(6) << before.delivery << std::setw(7) << after.delivery << "\n"
                      << "    warehouse deposit          " << std::setw(6) << before.deposit << std::setw(7) << after.deposit << "\n";
            // A save is one statement; a companion's transaction is BEGIN, the save, the companion's, COMMIT.
            check(before.move == 3 && after.move == 1, "a move: load(2)+save(1) before, the save alone after");
            check(before.buy == 6 && after.buy == 4, "a buy: load(2) + BEGIN, save, adjust, COMMIT before; no load after");
            check(after.delivery + 4 == before.delivery && after.delivery >= 4,
                  "a delivery loses both loads (the handler's read and the session's), nothing else");
            check(after.deposit + 4 == before.deposit && after.deposit >= 4,
                  "a deposit loses both loads (the handler's read and the session's), nothing else");
            std::cout << "  [ok] round trips: a cached action pays for its save and nothing else\n";
        }
    } catch (const std::exception& error) {
        std::cerr << "test_inventory_cache: FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_inventory_cache: all checks passed\n";
    return 0;
}
