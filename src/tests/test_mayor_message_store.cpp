#ifdef NDEBUG
#undef NDEBUG
#endif
// MayorMessageStore (features/nodes/storage/mayor_message_store.h, migration 35): a node's message and edit time round-trip
// through node.mayor_messages -- a full 64-bit node guid, a multi-line and non-ASCII text, an empty text -- and a
// second save replaces the row. Skipped without AOC_DATABASE_URL, the same as every other Postgres test, and runs in a
// database of its own (aoc::test::OwnDatabase, pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/nodes/storage/mayor_message_store.h"
#include "storage/postgres/schema.h"

#include <cassert>
#include <cstdlib>
#include <iostream>

using namespace aoc::storage::pg;
using aoc::world::MayorMessage;

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_mayor_message_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }

    const aoc::test::OwnDatabase schema(url, "aoc_test_mayor_message_store");
    Database database(schema.url());
    assert(apply_schema(database) >= 35);
    MayorMessageStore store(database);

    constexpr int64_t kKalTorhum = 0x5429e82cbafb002bLL;
    constexpr int64_t kJoeva = 0x62d025765679LL;
    assert(store.load_all().empty());

    store.save(kKalTorhum, {"Thanks to all players !\r\n\tit was an honor \xC3\xA4\xE2\x82\xAC", 1770577367});
    store.save(kJoeva, {"", 60});
    auto all = store.load_all();
    assert(all.size() == 2);
    assert(all.at(kKalTorhum).text == "Thanks to all players !\r\n\tit was an honor \xC3\xA4\xE2\x82\xAC" &&
           all.at(kKalTorhum).edited_at == 1770577367);
    assert(all.at(kJoeva).text.empty() && all.at(kJoeva).edited_at == 60);
    std::cout << "  [ok] round trip per node, the guid exact\n";

    store.save(kKalTorhum, {"second", 1770577427});
    all = store.load_all();
    assert(all.size() == 2 && all.at(kKalTorhum).text == "second" && all.at(kKalTorhum).edited_at == 1770577427);
    std::cout << "  [ok] a second save replaces the row\n";
    return 0;
}
