#ifdef NDEBUG
#undef NDEBUG
#endif
// NodeReputationStore (features/nodes/storage/node_reputation_store.h, migration 36): a grant adds to the stored amount
// instead of replacing it, a first grant starts the row at the amount and the time given, a later one keeps the time (every
// captured grant leaves LastDecayTime alone), a character's rows are its own, a rolled-back grant leaves nothing, and the
// character's delete takes its rows. Skipped without AOC_DATABASE_URL, in a database of its own (pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/nodes/storage/node_reputation_store.h"
#include "storage/postgres/schema.h"

#include <cassert>
#include <cstdlib>
#include <iostream>

using namespace aoc::storage::pg;
using aoc::world::NodeReputation;

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_node_reputation_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }

    const aoc::test::OwnDatabase schema(url, "aoc_test_node_reputation_store");
    Database database(schema.url());
    assert(apply_schema(database) >= 36);
    for (const char* id : {"anna", "bert"}) database.session().exec("insert into characters (id) values ($1)", {id});
    NodeReputationStore store(database);

    constexpr int64_t kKalTorhum = 0x5429e82cbafb002bLL, kWildport = 0x5429e7f7f7100000LL;
    constexpr int64_t kTicks = 639049613377020000LL;
    assert(store.load("anna").empty());

    // The first grant makes the row, the second adds to it and keeps the first's time: 73980 + 666 = 74646 (deliver_mining).
    {
        auto session = database.session();
        const auto first = NodeReputationStore::add(session, "anna", kKalTorhum, 73980.0f, kTicks);
        assert((first == NodeReputation{73980.0f, kTicks}));
        const auto second = NodeReputationStore::add(session, "anna", kKalTorhum, 666.0f, kTicks + 5);
        assert((second == NodeReputation{74646.0f, kTicks}));
    }
    std::cout << "  [ok] a grant adds, the first one's decay time stays\n";

    // A full 64-bit node guid, a second node, a second character.
    {
        auto session = database.session();
        NodeReputationStore::add(session, "anna", kWildport, 1500.0f, kTicks + 1);
        NodeReputationStore::add(session, "bert", kKalTorhum, 666.0f, kTicks + 2);
    }
    const auto anna = store.load("anna");
    assert(anna.size() == 2 && anna.at(kKalTorhum) == NodeReputation({74646.0f, kTicks}) &&
           anna.at(kWildport) == NodeReputation({1500.0f, kTicks + 1}));
    assert(store.load("bert").size() == 1 && store.load("bert").at(kKalTorhum).amount == 666.0f);
    std::cout << "  [ok] rows per character and node, the guid exact\n";

    // A grant inside a transaction that rolls back is gone (the delivery's crate and plot row share it).
    {
        auto session = database.session();
        Transaction transaction(session);
        NodeReputationStore::add(session, "anna", kKalTorhum, 666.0f, kTicks);
        // no commit
    }
    assert(store.load("anna").at(kKalTorhum).amount == 74646.0f);
    std::cout << "  [ok] a rolled-back grant leaves the amount\n";

    // The cap, the top threshold of CityNodeReputationToLevel (inferred from two captures at exactly 100000.0): a grant past
    // it stops there, in an existing row and in a first one.
    {
        auto session = database.session();
        assert((NodeReputationStore::add(session, "bert", kWildport, 99800.0f, kTicks) == NodeReputation{99800.0f, kTicks}));
        assert(NodeReputationStore::add(session, "bert", kWildport, 666.0f, kTicks).amount == 100000.0f);
        assert(NodeReputationStore::add(session, "bert", kWildport, 666.0f, kTicks).amount == 100000.0f);
        assert(NodeReputationStore::add(session, "bert", 0x1234, 250000.0f, kTicks).amount == 100000.0f);
    }
    assert(store.load("bert").at(kWildport).amount == 100000.0f && store.load("bert").size() == 3);
    std::cout << "  [ok] reputation stops at 100000\n";

    // A node nobody ever heard of is no problem, a character that does not exist is refused by the foreign key.
    bool refused = false;
    try {
        auto session = database.session();
        NodeReputationStore::add(session, "nobody", kKalTorhum, 1.0f, kTicks);
    } catch (const DatabaseError&) {
        refused = true;
    }
    assert(refused);
    database.session().exec("delete from characters where id = 'bert'");
    assert(store.load("bert").empty());
    std::cout << "  [ok] the foreign key refuses a stranger, a deleted character takes its rows\n";
    return 0;
}
