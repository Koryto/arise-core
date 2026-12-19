// A crate lying on the ground, kept in item.ground_crates (migration 190, #646, storage/postgres/ground_crate_store.h): a row written keeps every field and the time that
// is left on it, a crate whose 12 hours ran out is deleted by `load` and never returned, the second pick-up of a crate is GroundCrateGone and takes the inventory half of its
// transaction back, a crate picked up does not come back, and deleting the character that dropped it keeps the row (the crate is the world's). A delete without a pick-up (the
// expiry) names the drop its row is (`dropped_at`, returned by `insert`): the row a later drop of the same instance id wrote is left alone. The rows are under the
// instance registry (migration 31): the move between the bag and the ground in one transaction commits, the crate in both at COMMIT is refused (23505).
//
// Runs in a database of its own (aoc::test::OwnDatabase, pg_test_schema.h). Needs AOC_DATABASE_URL and skips without one, the same as every other Postgres test. Every check
// throws rather than assert()s, so a failed one still leaves through OwnDatabase's destructor, which drops the database.
#include "tests/pg_test_schema.h"
#include "items/inventory.h"
#include "storage/postgres/ground_crate_store.h"
#include "storage/postgres/schema.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

using namespace aoc::storage::pg;
using aoc::items::CrateOrigin;
using aoc::items::ItemCreationState;
using aoc::items::ItemInstance;

namespace {

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

// What nothing_committed keys on (character_persistence.cpp:31): a std::logic_error is a rollback.
static_assert(std::is_base_of_v<std::logic_error, GroundCrateGone>, "a pick-up that lost the race must read as a rollback");

std::string id_of(uint64_t n) {
    char text[40];
    std::snprintf(text, sizeof text, "%032llx", static_cast<unsigned long long>(n));
    return text;
}

// A crate item with everything an ItemInstance can carry: the creation state (a float that is no short decimal), the crate's origin, a measure and an enchantment.
ItemInstance crate_item(uint64_t n) {
    ItemInstance item;
    item.id = id_of(n);
    item.variant = {0x5429e50c59040156ULL, 0x5429e69540ee0138ULL};
    item.creation = ItemCreationState{3, 0.1f, 639000000123456789ULL};
    item.quantity = 1;
    item.enchantment = 7;
    item.custom_data = {{6, "58.534733"}, {7, "7.179314"}};
    item.crate = CrateOrigin{id_of(0xC4A7E000 + n), 0x5429e5ffffffff01ULL};
    return item;
}

// A crate off a mule's bag, with every field of the row set to something that is not a default and coordinates that are no short decimals.
GroundCrateRow full_crate(uint64_t n) {
    GroundCrateRow crate;
    crate.item = crate_item(n);
    crate.dropped_by_id = "gc-dropper";
    crate.dropped_by_name = "Dropper Dan";
    crate.dropped_by_account = id_of(0xACC0 + n);
    crate.came_from = "saddle bag 1 of Alpine Baghorn Crate Mule";
    crate.died = true;
    crate.mule_died = true;
    crate.mule_lost = true;
    crate.spawn = {-1268138.9123456789, -464148.70000000013, 5569.8};
    crate.yaw = 41.078123456789;
    crate.rest = {-1268138.9123456789, -464148.70000000013, 5600.0};
    return crate;
}

// A crate off a back: every optional field at its default.
GroundCrateRow plain_crate(uint64_t n) {
    GroundCrateRow crate;
    crate.item = crate_item(n);
    crate.item.custom_data.clear();
    crate.item.crate.reset();
    crate.spawn = {10, 20, 30};
    crate.rest = {10, 20, 60.2};
    return crate;
}

// Runs `action` and returns the SQLSTATE of the DatabaseError it raised; empty when it raised none.
std::string sqlstate_of(const std::function<void()>& action) {
    try {
        action();
    } catch (const DatabaseError& error) {
        return error.sqlstate().empty() ? "?" : error.sqlstate();
    }
    return "";
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_ground_crate_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_ground_crate_store");
        Database database(owned.url());
        apply_schema(database);
        GroundCrateStore crates(database);

        // The writes of a drop and a pick-up go in a transaction of the caller's (the statics of GroundCrateStore, which the server composes with the inventory save): each helper is one of
        // them in a transaction of its own, committed, and a throw inside it takes it back.
        const auto in_transaction = [&](const std::function<void(Session&)>& write) {
            auto session = database.session();
            Transaction transaction(session);
            write(session);
            transaction.commit();
        };
        // The row's `dropped_at`, which `insert` returns: the drop the row is, as the expiry's delete names it.
        const auto insert = [&](const GroundCrateRow& crate, double expiry_seconds) {
            int64_t dropped_at = 0;
            in_transaction([&](Session& session) { dropped_at = GroundCrateStore::insert(session, crate, expiry_seconds); });
            return dropped_at;
        };
        const auto take = [&](const std::string& id) {
            in_transaction([&](Session& session) { GroundCrateStore::take(session, id); });
        };
        // The registry's view (migration 31): which ids it holds under the ground's table, and how many rows the table has.
        const auto registered = [&] {
            return database.session().exec("select coalesce(string_agg(instance_id, ',' order by instance_id), '') from item.instances where location = 'item.ground_crates'").text(0, 0);
        };
        const auto rows_in_table = [&] { return database.session().exec("select count(*) from item.ground_crates").integer(0, 0); };
        const auto by_id = [](const std::vector<GroundCrateRow>& rows) {
            std::map<std::string, GroundCrateRow> out;
            for (const auto& row : rows) out.emplace(row.item.id, row);
            return out;
        };
        const auto same_fields = [](const GroundCrateRow& got, const GroundCrateRow& want) {
            return got.item == want.item && got.dropped_by_id == want.dropped_by_id && got.dropped_by_name == want.dropped_by_name &&
                   got.dropped_by_account == want.dropped_by_account && got.came_from == want.came_from && got.died == want.died && got.mule_died == want.mule_died && got.mule_lost == want.mule_lost && got.spawn == want.spawn &&
                   got.yaw == want.yaw && got.rest == want.rest;
        };

        check(crates.load().empty() && registered().empty(), "a new database has no crate on the ground");

        // ---- a row written keeps every field and the time that is left on it ----
        {
            const auto full = full_crate(1), plain = plain_crate(2);
            const auto full_at = insert(full, 43200);
            insert(plain, 3600);
            check(registered() == full.item.id + "," + plain.item.id, "the registry holds both crates under the ground's table: " + registered());
            check(full_at != 0, "an insert returns the drop its row is");

            const auto rows = by_id(crates.load());
            check(rows.size() == 2 && rows.count(full.item.id) == 1 && rows.count(plain.item.id) == 1, "load returns both crates");
            const auto& got = rows.at(full.item.id);
            check(same_fields(got, full), "load keeps every field of a crate off a mule's bag, the item whole and the coordinates to the last bit");
            check(got.item.creation->durability == 0.1f && got.item.custom_data.size() == 2 && got.item.crate && got.item.crate->crate_guid == full.item.crate->crate_guid,
                  "and the item keeps its durability, its measures and its origin");
            check(got.remaining_seconds > 43190 && got.remaining_seconds <= 43200, "and the 12 hours are running: " + std::to_string(got.remaining_seconds));
            const auto& other = rows.at(plain.item.id);
            check(same_fields(other, plain) && other.dropped_by_id.empty() && other.dropped_by_account.empty() && other.came_from.empty() && !other.died && !other.mule_died && !other.mule_lost,
                  "a crate off a back keeps its defaults: no dropper, no account, no place it came from, no flag");
            check(other.remaining_seconds > 3590 && other.remaining_seconds <= 3600, "with its own clock: " + std::to_string(other.remaining_seconds));

            const auto found = crates.find(full.item.id);
            check(found && same_fields(*found, full) && found->remaining_seconds > 43190, "find reads one crate as it is stored");
            check(found->dropped_at == full_at && got.dropped_at == full_at, "and find and load read the drop the insert returned, to the microsecond");
            check(!crates.find(id_of(0xDEAD)), "and nothing for a crate that has no row");

            // A restart: another pool on the same database reads the same crates.
            Database restarted(owned.url());
            const auto again = by_id(GroundCrateStore(restarted).load());
            check(again.size() == 2 && same_fields(again.at(full.item.id), full) && same_fields(again.at(plain.item.id), plain), "a new pool reads the crates back");

            // A drop written and not committed is not there, and a crate that has a row cannot be laid down again.
            check(sqlstate_of([&] {
                      auto session = database.session();
                      Transaction transaction(session);
                      GroundCrateStore::insert(session, plain_crate(3), 100);
                  }).empty() && crates.load().size() == 2,
                  "an insert whose transaction is not committed leaves no row");
            check(sqlstate_of([&] { insert(full, 100); }) == "23505", "an id that has a row is refused by the database (23505)");
            check(crates.load().size() == 2 && by_id(crates.load()).at(full.item.id).remaining_seconds > 43190, "and the refused insert left the first crate as it was, clock included");
            bool refused = false;
            try {
                GroundCrateRow nameless = plain_crate(4);
                nameless.item.id.clear();
                insert(nameless, 100);
            } catch (const std::invalid_argument&) {
                refused = true;
            }
            check(refused && crates.load().size() == 2, "a crate without an item id is refused before anything is written");
        }
        std::cout << "  [ok] a crate written keeps every field and its remaining time; a drop not committed is not there; an id with a row is refused\n";

        // ---- the three flags are three columns: a killed mule's crate (#646, the review of the merge with develop) ----
        // `died` (its carrier's death), `mule_died` (its mule was killed: 10 minutes more on its clock) and `mule_lost` (loot: killed, or put away while its owner lay dead) are read back each
        // as it was written, whichever of the others are set -- a restart must not turn a lost crate into one laid down on purpose, which a picker on probation may take.
        {
            for (int bits = 0; bits < 8; ++bits) {
                auto crate = plain_crate(70 + static_cast<uint64_t>(bits));
                crate.died = (bits & 1) != 0;
                crate.mule_died = (bits & 2) != 0;
                crate.mule_lost = (bits & 4) != 0;
                insert(crate, 43800);
                const auto found = crates.find(crate.item.id);
                const auto text = " (died " + std::to_string(crate.died) + ", mule_died " + std::to_string(crate.mule_died) + ", mule_lost " + std::to_string(crate.mule_lost) + ")";
                check(found && found->died == crate.died && found->mule_died == crate.mule_died && found->mule_lost == crate.mule_lost, "find reads the three flags as they were written" + text);
                const auto loaded = by_id(crates.load()).at(crate.item.id);
                check(loaded.died == crate.died && loaded.mule_died == crate.mule_died && loaded.mule_lost == crate.mule_lost, "load reads the three flags as they were written" + text);
                check(loaded.remaining_seconds > 43790 && loaded.remaining_seconds <= 43800, "and a killed mule's 12 hours and 10 minutes are the row's own: " + std::to_string(loaded.remaining_seconds));
                take(crate.item.id);
            }
        }
        std::cout << "  [ok] died, mule_died and mule_lost are three columns, each read back as it was written; the row keeps the killed mule's longer clock\n";

        // ---- the move between the bag and the ground is one transaction ----
        {
            database.session().exec("insert into characters (id) values ('gc-bag')");
            database.session().exec("insert into item.inventories (character_id) values ('gc-bag')");
            const auto bag_row = [&](Session& session, const std::string& instance) {
                session.exec("insert into item.inventory_items (character_id, container, bag_slot, slot, instance_id, item_id, variation_id) values ('gc-bag', 0, 0, 0, $1, 1, 0)", {instance});
            };
            const auto bag_count = [&] { return database.session().exec("select count(*) from item.inventory_items where character_id = 'gc-bag'").integer(0, 0); };
            const auto in_bag = [&] {
                return database.session().exec("select coalesce(string_agg(instance_id, ',' order by instance_id), '') from item.instances where location = 'item.inventory_items'").text(0, 0);
            };
            const auto crate = plain_crate(10);
            {
                auto session = database.session();
                bag_row(session, crate.item.id);
            }
            check(in_bag() == crate.item.id, "the crate is on the back");
            // A drop: the crate leaves the bag and lands on the ground in one transaction.
            in_transaction([&](Session& session) {
                session.exec("delete from item.inventory_items where instance_id = $1", {crate.item.id});
                GroundCrateStore::insert(session, crate, 43200);
            });
            check(bag_count() == 0 && in_bag().empty() && registered().find(crate.item.id) != std::string::npos, "a drop moves the registration from the bag to the ground");
            // A pick-up: the row is taken as the crate arrives on the back.
            in_transaction([&](Session& session) {
                GroundCrateStore::take(session, crate.item.id);
                bag_row(session, crate.item.id);
            });
            check(bag_count() == 1 && in_bag() == crate.item.id && registered().find(crate.item.id) == std::string::npos, "and a pick-up moves it back");
            check(!crates.find(crate.item.id), "the crate picked up is not on the ground");

            // The crate in the bag and on the ground at COMMIT is the registry's refusal, and nothing of the transaction stays.
            check(sqlstate_of([&] { in_transaction([&](Session& session) { GroundCrateStore::insert(session, crate, 43200); }); }) == "23505",
                  "a crate laid on the ground while the back still holds it is refused at COMMIT (23505)");
            check(bag_count() == 1 && !crates.find(crate.item.id), "and it stays on the back");
            database.session().exec("delete from item.inventory_items where character_id = 'gc-bag'");
        }
        std::cout << "  [ok] a drop and a pick-up move the crate between the bag and the ground in one transaction; both places at once is refused\n";

        // ---- a pick-up: the second take is GroundCrateGone and takes the transaction back ----
        {
            const auto crate = plain_crate(20);
            insert(crate, 43200);
            take(crate.item.id);
            check(!crates.find(crate.item.id) && crates.load().size() == 2 && registered().find(crate.item.id) == std::string::npos, "a crate picked up does not come back");

            bool gone = false, as_logic_error = false;
            {
                auto session = database.session();
                Transaction transaction(session);
                session.exec("insert into item.inventory_items (character_id, container, bag_slot, slot, instance_id, item_id, variation_id) values ('gc-bag', 0, 0, 1, $1, 1, 0)", {id_of(0xBAC)});
                try {
                    GroundCrateStore::take(session, crate.item.id);
                    transaction.commit();
                } catch (const GroundCrateGone& error) {
                    gone = true;
                    as_logic_error = dynamic_cast<const std::logic_error*>(&error) != nullptr;
                }
            }
            check(gone && as_logic_error, "the second pick-up of a crate is GroundCrateGone, a logic_error");
            check(database.session().exec("select count(*) from item.inventory_items where instance_id = $1", {id_of(0xBAC)}).integer(0, 0) == 0,
                  "and the transaction it was the companion of went back with it: the picker holds nothing");

            // A take whose transaction is not committed leaves the crate where it lay.
            const auto kept = plain_crate(21);
            insert(kept, 43200);
            {
                auto session = database.session();
                Transaction transaction(session);
                GroundCrateStore::take(session, kept.item.id);
            }
            check(crates.find(kept.item.id) && registered().find(kept.item.id) != std::string::npos, "a take that is not committed leaves the crate on the ground");
            take(kept.item.id);
        }
        std::cout << "  [ok] the second take is GroundCrateGone and goes back with its transaction; a crate picked up does not come back\n";

        // ---- the 12 hours: expired rows are deleted by load, and find and take ignore the deadline ----
        {
            const auto lapsed = plain_crate(30), alive = plain_crate(31);
            insert(lapsed, 0);
            const auto alive_at = insert(alive, 3600);
            // A pick-up the game thread has claimed is not refused by a deadline a few milliseconds off the memory clock's.
            const auto found = crates.find(lapsed.item.id);
            check(found && found->remaining_seconds <= 0, "find returns a crate past its deadline, with no time left");
            take(lapsed.item.id);
            check(!crates.find(lapsed.item.id), "and take takes it");

            insert(lapsed, 0);
            const auto rows = by_id(crates.load());
            check(rows.count(lapsed.item.id) == 0 && rows.count(alive.item.id) == 1, "load returns a crate with time left, not the one that expired");
            check(rows_in_table() == static_cast<int64_t>(rows.size()) && registered().find(lapsed.item.id) == std::string::npos && !crates.find(lapsed.item.id),
                  "the expired row was deleted, registry included");
            crates.remove(alive.item.id, alive_at);
            check(!crates.find(alive.item.id) && registered().find(alive.item.id) == std::string::npos, "remove deletes a crate");
            crates.remove(alive.item.id, alive_at);  // nothing to delete: nothing happens
        }
        std::cout << "  [ok] expired crates are deleted by load and not returned; find and take ignore the deadline; remove deletes\n";

        // ---- one instance id, two drops: the expiry of a stale crate deletes the row of ITS drop and no other ----
        // The crate is laid (drop 1), picked up -- the COMMIT lands but the ack is lost, so the memory crate S1 stays -- and laid again at logout (drop 2). S1's expiry deletes "its" row:
        // keyed by the instance id alone it took drop 2's row, and the crate was in no table and no memory (#646, the review of fix/crate-lost-at-logout).
        {
            const auto crate = plain_crate(60);
            const auto first = insert(crate, 43200);
            take(crate.item.id);
            const auto second = insert(crate, 43200);
            check(first != 0 && second != 0 && first != second, "a crate laid, picked up and laid again has two drops that differ");

            crates.remove(crate.item.id, first);   // S1's expiry
            const auto kept = crates.find(crate.item.id);
            check(kept && kept->dropped_at == second && registered().find(crate.item.id) != std::string::npos,
                  "the expiry of the first drop leaves the row of the second: the crate laid again is not lost");
            check(by_id(crates.load()).count(crate.item.id) == 1 && kept->remaining_seconds > 43190, "and a restart still restores it, on its own clock");

            bool refused = false;
            try {
                crates.remove(crate.item.id, 0);
            } catch (const std::invalid_argument&) {
                refused = true;
            }
            check(refused && crates.find(crate.item.id), "a delete that names no drop is refused before anything is deleted");

            crates.remove(crate.item.id, second);   // S2's own expiry
            check(!crates.find(crate.item.id) && registered().find(crate.item.id) == std::string::npos, "the second drop's own expiry deletes its row");
        }
        std::cout << "  [ok] the expiry of the first of two drops of one crate leaves the row of the second\n";

        // ---- the same under another DateStyle and TimeZone: the drop is a count of microseconds, not text a session reads back its own way ----
        // `dropped_at::text` under DateStyle 'Postgres' and Asia/Kolkata says "IST", which timestamptz parses as Israel (+02): the delete matched 0 rows without a word.
        {
            const auto crate = plain_crate(61);
            // Every statement that makes or names a drop runs on a pool whose connections start with a style that is not ISO (the startup option -c, as OwnDatabase::url_with_role passes
            // a role): a drop that is text (`dropped_at::text`) would be "... 2026 IST" here, and read back as Israel (+02). The inserts and takes run in the caller's own transactions, as the server's do.
            const bool uri = owned.url().rfind("postgresql://", 0) == 0 || owned.url().rfind("postgres://", 0) == 0;
            Database styled(uri ? owned.url() + (owned.url().find('?') == std::string::npos ? "?" : "&") + "options=-c%20DateStyle%3DPostgres%20-c%20TimeZone%3DAsia%2FKolkata"
                                : owned.url() + " options='-c DateStyle=Postgres -c TimeZone=Asia/Kolkata'");
            GroundCrateStore styled_crates(styled);
            auto session = styled.session();
            check(session.exec("show DateStyle").text(0, 0).rfind("Postgres", 0) == 0 && session.exec("show TimeZone").text(0, 0) == "Asia/Kolkata", "the styled pool really runs under DateStyle Postgres and Asia/Kolkata");
            const auto in_style = [&](const std::function<void()>& write) {
                Transaction transaction(session);
                write();
                transaction.commit();
            };
            int64_t first = 0, second = 0;
            in_style([&] { first = GroundCrateStore::insert(session, crate, 43200); });
            in_style([&] { GroundCrateStore::take(session, crate.item.id); });
            in_style([&] { second = GroundCrateStore::insert(session, crate, 43200); });
            check(first != 0 && second != 0 && first != second, "two drops laid in a session of DateStyle Postgres and Asia/Kolkata differ");
            styled_crates.remove(crate.item.id, first);
            const auto kept = crates.find(crate.item.id);
            check(kept && kept->dropped_at == second, "under DateStyle Postgres and Asia/Kolkata the first drop's delete still leaves the second drop's row");
            styled_crates.remove(crate.item.id, second);
            check(!crates.find(crate.item.id), "and the second drop's delete deletes it");
        }
        std::cout << "  [ok] a session's DateStyle and TimeZone do not change which row a drop deletes\n";

        // ---- the crate is the world's: deleting the dropper keeps the row ----
        {
            database.session().exec("insert into characters (id) values ('gc-dropper')");
            const auto dropped = full_crate(40);
            insert(dropped, 43200);
            check(database.session().exec("select count(*) from pg_constraint where conrelid = 'item.ground_crates'::regclass and contype = 'f'").integer(0, 0) == 0,
                  "the table has no foreign key");
            database.session().exec("delete from characters where id = 'gc-dropper'");
            const auto found = crates.find(dropped.item.id);
            check(found && same_fields(*found, dropped), "deleting the character that dropped a crate keeps the crate, and who dropped it");
            check(by_id(crates.load()).count(dropped.item.id) == 1, "and load returns it");
            take(dropped.item.id);
        }
        std::cout << "  [ok] deleting the dropper keeps the row\n";

        // ---- one row that cannot be read is left out and the others come back ----
        {
            database.session().exec("delete from item.ground_crates");  // the crates of the sections above, so the table holds only these three
            const auto broken = plain_crate(50), mismatched = plain_crate(51), fine = full_crate(52);
            const auto broken_at = insert(broken, 43200);
            const auto mismatched_at = insert(mismatched, 43200);
            const auto fine_at = insert(fine, 43200);
            // An item of the row that is no item (no item_id), as a row written by hand or by another build could be; and an item whose own id is not the row's key.
            database.session().exec("update item.ground_crates set item = '{\"instance_id\": \"" + broken.item.id + "\"}'::jsonb where instance_id = $1", {broken.item.id});
            database.session().exec("update item.ground_crates set item = jsonb_set(item, '{instance_id}', to_jsonb($2::text)) where instance_id = $1", {mismatched.item.id, id_of(0xFEED)});
            const auto rows = by_id(crates.load());
            check(rows.size() == 1 && rows.count(fine.item.id) == 1 && same_fields(rows.at(fine.item.id), fine), "an unreadable row and a mismatched one are left out; the other crate comes back");
            check(rows_in_table() == 3, "and neither row is deleted for it");
            crates.remove(broken.item.id, broken_at);
            crates.remove(mismatched.item.id, mismatched_at);
            crates.remove(fine.item.id, fine_at);
            check(rows_in_table() == 0 && registered().empty(), "remove clears them");
        }
        std::cout << "  [ok] one row that cannot be read is left out and the others come back\n";

        std::cout << "test_ground_crate_store: ok\n";
    } catch (const std::exception& error) {
        std::cerr << "test_ground_crate_store: FAILED: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
