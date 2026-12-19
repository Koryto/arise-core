// NodeLevelStore round-trips a node's level through Postgres
// (protocol notes, idx 26's `current_level`).
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It runs in a
// database of its own (aoc::test::OwnDatabase, pg_test_schema.h), as every other
// database test does, so apply_schema builds node_levels there and never in
// the target database. Every check throws rather than assert()s, so a failed one still
// leaves through OwnDatabase's destructor, which drops the database.
#include "tests/pg_test_schema.h"
#include "storage/postgres/node_level_store.h"
#include "storage/postgres/schema.h"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>

using namespace aoc::storage::pg;

static void check(bool condition, const char* what) {
    if (!condition) throw std::runtime_error(what);
}

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_node_level_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }

    try {
        const aoc::test::OwnDatabase schema(url, "aoc_test_node_level_store");
        Database database(schema.url());
        apply_schema(database);
        NodeLevelStore store(database);

        // Empty table, nothing to load.
        check(store.load_all().empty(), "a fresh schema's node_levels must start empty");

        // Round trip.
        store.save(1001, 3);
        auto levels = store.load_all();
        check(levels.size() == 1 && levels.at(1001) == 3, "the saved level did not round-trip");

        // A second save on the same guid upserts, not inserts.
        store.save(1001, 5);
        levels = store.load_all();
        check(levels.size() == 1 && levels.at(1001) == 5, "a second save must overwrite, not add a row");

        // A second node coexists with the first.
        store.save(2002, 0);
        levels = store.load_all();
        check(levels.size() == 2 && levels.at(1001) == 5 && levels.at(2002) == 0,
             "two distinct guids must both be present");

        // ENodeLevel has no value past 6 (Metropolis); 7 is refused, not clamped.
        bool refused = false;
        try { store.save(3003, 7); } catch (const std::invalid_argument&) { refused = true; }
        check(refused, "level 7 must be refused");
        check(store.load_all().size() == 2, "a refused write must leave nothing behind");
    } catch (const std::exception& error) {
        std::cout << "test_node_level_store: FAILED: " << error.what() << "\n";
        return 1;
    }

    std::cout << "test_node_level_store: ok\n";
    return 0;
}
