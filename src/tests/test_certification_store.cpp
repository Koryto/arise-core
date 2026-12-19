#ifdef NDEBUG
#undef NDEBUG
#endif
// CertificationStore (features/professions/storage/certification_store.h, migration 85): a tier above Novice is one
// row per character and profession, a new tier replaces the old one, deleting the row is the way back to Novice, and
// deleting the character takes its rows along.
//
// Skipped without AOC_DATABASE_URL, the same as every other Postgres test, and runs in a database of
// its own (aoc::test::OwnDatabase, pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/professions/storage/certification_store.h"
#include "storage/postgres/schema.h"

#include <cassert>
#include <cstdlib>
#include <iostream>

using namespace aoc::storage::pg;

int main() {
    // The decision needs no database: the starting tier (Novice, 0x630cbbb05678) and 0 are no row, any other tier is.
    assert(!CertificationStore::stores_row(0, 0x630cbbb05678ull));
    assert(!CertificationStore::stores_row(0x630cbbb05678ull, 0x630cbbb05678ull));
    assert(CertificationStore::stores_row(0x630cbbc15679ull, 0x630cbbb05678ull));
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_certification_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    const aoc::test::OwnDatabase schema(url, "aoc_test_certification_store");
    Database database(schema.url());
    assert(apply_schema(database) >= 85);
    for (const char* id : {"anna", "bert"})
        database.session().exec("insert into player.characters (id) values ($1)", {id});
    CertificationStore store(database);
    constexpr uint64_t kFishing = 0x638dceee5678ull, kHunting = 0x638dceee5679ull;
    constexpr uint64_t kApprentice = 0x630cbbc15679ull, kJourneyman = 0x630cbbd4567aull;

    assert(store.load("anna").empty());
    store.set("anna", kFishing, kApprentice);
    store.set("anna", kHunting, kApprentice);
    store.set("bert", kFishing, kJourneyman);
    assert((store.load("anna") == std::map<uint64_t, uint64_t>{{kFishing, kApprentice}, {kHunting, kApprentice}}));
    assert((store.load("bert") == std::map<uint64_t, uint64_t>{{kFishing, kJourneyman}}));
    std::cout << "  [ok] one row per character and profession\n";

    store.set("anna", kFishing, kJourneyman);  // promoted again: the row is replaced, not doubled
    assert(store.load("anna").at(kFishing) == kJourneyman && store.load("anna").size() == 2);
    store.clear("anna", kFishing);  // demoted to Novice: no row
    assert((store.load("anna") == std::map<uint64_t, uint64_t>{{kHunting, kApprentice}}));
    store.clear("anna", kFishing);  // nothing to delete is not an error
    std::cout << "  [ok] upsert replaces, delete is the way back to Novice\n";

    database.session().exec("delete from player.characters where id = $1", {"anna"});
    assert(store.load("anna").empty() && store.load("bert").size() == 1);
    std::cout << "  [ok] the cascade on character delete\n";
    std::cout << "test_certification_store: ok\n";
    return 0;
}
