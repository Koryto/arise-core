// PopulationRespawnStore round-trips a population point's pending respawn
// through Postgres (migration 124, world.population_respawns; docs/monster-
// population.md "Long respawns"), the half of a world boss's respawn that
// outlives a restart.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It runs in a
// database of its own (aoc::test::OwnDatabase, pg_test_schema.h). Every check
// throws rather than assert()s, so a failed one still leaves through
// OwnDatabase's destructor, which drops the database.
#include "tests/pg_test_schema.h"
#include "storage/postgres/population_respawn_store.h"
#include "storage/postgres/schema.h"

#include <cmath>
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
        std::cout << "test_population_respawn_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }

    try {
        const aoc::test::OwnDatabase schema(url, "aoc_test_population_respawn_store");
        Database database(schema.url());
        apply_schema(database);
        PopulationRespawnStore store(database);

        check(store.load().empty(), "a fresh schema's population_respawns must start empty");

        // Tumok's slot, dead at a wall time, back 259200 s (72 h) later.
        const double died = 1'800'000'000.250;
        store.save({"b9ee707a6be8aecfbb16552d", died, died + 259200});
        auto rows = store.load();
        check(rows.size() == 1 && rows[0].slot == "b9ee707a6be8aecfbb16552d", "the saved slot did not round-trip");
        check(std::fabs(rows[0].died_at_epoch_s - died) < 0.002, "died_at did not round-trip");
        check(std::fabs(rows[0].respawn_at_epoch_s - (died + 259200)) < 0.002, "respawn_at did not round-trip");

        // A second death on the same point replaces its row.
        store.save({"b9ee707a6be8aecfbb16552d", died + 300000, died + 560000});
        rows = store.load();
        check(rows.size() == 1 && std::fabs(rows[0].respawn_at_epoch_s - (died + 560000)) < 0.002,
              "a second save must overwrite, not add a row");

        // A second point coexists; forgetting one leaves the other.
        store.save({"other-slot", died, died + 4000});
        check(store.load().size() == 2, "two points must both be present");
        store.forget("b9ee707a6be8aecfbb16552d");
        rows = store.load();
        check(rows.size() == 1 && rows[0].slot == "other-slot", "forget must delete exactly its own row");
        store.forget("never-saved");   // no row: no error
        check(store.load().size() == 1, "forgetting an absent slot must change nothing");

        // A respawn before its death and an empty slot are refused, not clamped.
        bool refused = false;
        try { store.save({"backwards", died, died - 1}); } catch (const std::invalid_argument&) { refused = true; }
        check(refused, "a respawn before its death must be refused");
        refused = false;
        try { store.save({"", died, died}); } catch (const std::invalid_argument&) { refused = true; }
        check(refused, "an empty slot must be refused");
        check(store.load().size() == 1, "a refused write must leave nothing behind");
    } catch (const std::exception& error) {
        std::cout << "test_population_respawn_store: FAILED: " << error.what() << "\n";
        return 1;
    }

    std::cout << "test_population_respawn_store: ok\n";
    return 0;
}
