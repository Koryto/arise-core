#ifdef NDEBUG
#undef NDEBUG
#endif
// MayorCommissionStore (features/commissions/storage/mayor_commission_store.h, migration 21,
// docs/mayor-commissions.md "State"): a node's hand, active and cooling commissions and its hand time round-trip in
// order (the cooling ones with their completed flag, the node boons of migration 112, the war tokens of migration 135), a second
// save replaces the node's rows,
// another node's are its own, and a row of a kind the table does not know is refused.
//
// Skipped without AOC_DATABASE_URL, the same as every other Postgres test, and runs in a database of its own
// (aoc::test::OwnDatabase, pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/commissions/storage/mayor_commission_store.h"
#include "storage/postgres/schema.h"

#include <cassert>
#include <cstdlib>
#include <iostream>

using namespace aoc::storage::pg;
using aoc::world::NodeMayorCommissions;

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_mayor_commission_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }

    const aoc::test::OwnDatabase schema(url, "aoc_test_mayor_commission_store");
    Database database(schema.url());
    assert(apply_schema(database) >= 21);
    MayorCommissionStore store(database);

    constexpr int64_t kNode = 0x5429e82cbafb002bLL;  // Kal Torhum
    constexpr int64_t kOther = 0x62d025765679LL;
    assert(store.load_all().empty());

    NodeMayorCommissions state;
    state.hand = {0x5429e8cf356f1bf2ULL, 0x5429e8cf356f1bd8ULL, 0x5429e8cf356d1191ULL};
    state.active = {{{1001458433u, 2292404100u, 2956523147u, 1995414805u}, 0x5429e8cf356f1be4ULL, 14320703, 2, true}};
    // one that ran out and one that was completed (issue #213: the flag is kept in the cooling row's `completions`)
    state.cooling = {{0x5429e8cf356f1bc9ULL, 14342303}, {0x5429e8cf356d1191ULL, 14400000, true}};
    // the node boons a finished commission gave (migration 112: kind 'boon', record_id the NodeModification, time its end)
    state.boons = {{0x5429e85c1f98006cULL, 14'086'400}, {0x5429e85c3fc8007fULL, 14'086'400}};
    // two finished War Preparations' war tokens (migration 135: kind 'war_token', record_id the FWarRecordV2, time the completion;
    // completions = 1 when spent so a restart does not re-grant it while its cooling entry stands)
    state.war_tokens = {{0x5429e893a7ad0000ULL, 14'000'100, true}, {0x5429e893a7ad0000ULL, 14'000'200, false}};
    state.hand_refilled_at = 14'000'000;
    store.save(kNode, state);
    store.save(kOther, NodeMayorCommissions{});
    auto all = store.load_all();
    assert(all.size() == 2 && all.at(kNode) == state && all.at(kOther).hand.empty());
    assert(!all.at(kNode).cooling.at(0).completed && all.at(kNode).cooling.at(1).completed && all.at(kNode).boons.size() == 2);
    assert(all.at(kNode).war_tokens.size() == 2 && all.at(kNode).war_tokens[0].spent && !all.at(kNode).war_tokens[1].spent &&
           all.at(kNode).war_tokens[1].granted_at == 14'000'200);
    std::cout << "  [ok] round trip, in order\n";

    state.hand.erase(state.hand.begin());
    state.active.clear();
    state.boons.pop_back();  // a boon that ended
    state.hand_refilled_at = 14'014'400;
    store.save(kNode, state);
    all = store.load_all();
    assert(all.at(kNode) == state && all.at(kNode).hand.size() == 2 && all.at(kNode).active.empty() &&
           all.at(kNode).boons.size() == 1);
    std::cout << "  [ok] a second save replaces the node's rows\n";

    bool refused = false;
    try {
        auto session = database.session();
        session.exec("insert into node_mayor_commissions (node_id, kind, seq, record_id) values (1, 'bought', 0, 1)");
    } catch (const std::exception&) {
        refused = true;
    }
    assert(refused);
    std::cout << "  [ok] an unknown kind is refused\n";
    return 0;
}
