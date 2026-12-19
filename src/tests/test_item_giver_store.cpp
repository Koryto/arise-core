// ItemGiverStore (features/item_givers/storage/item_giver_store.h, migration 93: world.item_givers and player.item_giver_claims) against a real
// database: a placement comes back as stored (the doubles exactly), ids ascend and are never reused, a removal answers whether the row was there;
// a claim is made in the caller's transaction, a second one for the same character and label throws AlreadyClaimed, a claim rolled back with its
// transaction leaves no row (which is how a scroll the inventory save refused is not counted as given), another label and another character claim
// on their own, an empty label is refused, and deleting the character takes its claims.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It works in a database of its own (aoc::test::OwnDatabase, pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/item_givers/storage/item_giver_store.h"
#include "storage/postgres/schema.h"

#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace aoc::storage::pg;
using aoc::item_givers::AlreadyClaimed;
using aoc::item_givers::GiverPlacement;

namespace {

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

const std::string kAnna = "000000000000000000000000000000d1", kBert = "000000000000000000000000000000d2";

void make_character(Database& database, const std::string& id, const std::string& name) {
    database.session().exec("insert into player.characters (id, name, world_id, account_id) values ($1, $2, 'na-east-live-01', '00000000-0000-0000-0000-000000000001'::uuid)",
                            {id, name});
}

int64_t count_of(Database& database, const std::string& sql, const Parameters& parameters = {}) {
    return database.session().exec(sql, parameters).integer(0, 0);
}

// What the claim does when the caller commits it, and when the caller's transaction ends without a commit.
void claim_committed(Database& database, ItemGiverStore& store, const std::string& character, const std::string& label) {
    auto session = database.session();
    Transaction transaction(session);
    store.claim_in(session, character, label);
    transaction.commit();
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_item_giver_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_item_giver_store");
        Database database(owned.url());
        apply_schema(database);
        ItemGiverStore store(database);
        make_character(database, kAnna, "Anna");
        make_character(database, kBert, "Bert");

        check(count_of(database, "select count(*) from information_schema.tables where (table_schema, table_name) in (('world', 'item_givers'), ('player', 'item_giver_claims'))") == 2,
              "migration 93 makes both tables");

        // ---- placements ----
        check(store.list().empty(), "no giver is stored at first");
        GiverPlacement first{0, "Project Arise", -776793.25, 624177.125, 15936.0 + 98.0, 266.1, "Anna"};
        GiverPlacement second{0, "Project Arise", 1.5, -2.5, 3.5, 0.0, ""};
        const auto first_id = store.insert(first);
        const auto second_id = store.insert(second);
        check(first_id > 0 && second_id > first_id, "ids ascend");
        auto rows = store.list();
        check(rows.size() == 2 && rows[0].id == first_id && rows[1].id == second_id, "list returns both in id order");
        check(rows[0].label == "Project Arise" && rows[0].x_cm == first.x_cm && rows[0].y_cm == first.y_cm && rows[0].z_cm == first.z_cm &&
                  rows[0].yaw_deg == first.yaw_deg && rows[0].placed_by == "Anna",
              "a placement comes back exactly as stored");
        check(store.remove(first_id), "removing a stored giver says it was there");
        check(!store.remove(first_id), "removing it again says it was not");
        const auto third_id = store.insert(second);
        check(third_id > second_id, "a removed id is not handed out again");
        check(store.list().size() == 2, "one removed, one added");
        std::string refused;
        try {
            store.insert({0, "", 0, 0, 0, 0, ""});
        } catch (const DatabaseError& error) {
            refused = error.sqlstate();
        }
        check(refused == "23514", "an empty label is refused");

        // ---- claims ----
        check(store.claimed(kAnna).empty(), "a character that took nothing has no claims");
        claim_committed(database, store, kAnna, "Project Arise");
        check(store.claimed(kAnna) == std::set<std::string>{"Project Arise"}, "the claim is read back");
        bool again = false;
        try {
            claim_committed(database, store, kAnna, "Project Arise");
        } catch (const AlreadyClaimed&) {
            again = true;
        }
        check(again, "a second claim of the same label throws AlreadyClaimed");
        check(count_of(database, "select count(*) from player.item_giver_claims where character_id = $1", {kAnna}) == 1, "and leaves the one row");
        check(store.claimed(kBert).empty(), "another character's claims are its own");
        claim_committed(database, store, kBert, "Project Arise");
        claim_committed(database, store, kAnna, "Another Label");
        check(store.claimed(kAnna).size() == 2, "another label is claimed on its own");

        // A claim whose transaction ends without a commit -- the inventory save refused, the item was never given -- leaves no row.
        {
            auto session = database.session();
            {
                Transaction transaction(session);
                store.claim_in(session, kBert, "Rolled Back");
            }   // no commit
        }
        check(store.claimed(kBert) == std::set<std::string>{"Project Arise"}, "a claim rolled back with its transaction leaves no row");
        claim_committed(database, store, kBert, "Rolled Back");
        check(store.claimed(kBert).size() == 2, "and can be made afterwards");

        database.session().exec("delete from player.characters where id = $1", {kAnna});
        check(count_of(database, "select count(*) from player.item_giver_claims where character_id = $1", {kAnna}) == 0,
              "deleting the character takes its claims");
        check(count_of(database, "select count(*) from player.item_giver_claims") == 2, "and only its own");
    } catch (const std::exception& error) {
        std::cerr << "test_item_giver_store: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_item_giver_store: ok\n";
    return 0;
}
