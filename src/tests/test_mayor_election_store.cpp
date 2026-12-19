#ifdef NDEBUG
#undef NDEBUG
#endif
// MayorElectionStore (features/elections/storage/mayor_election_store.h, migration 130): a node's election, its candidates
// and its ranked ballots round-trip in their order, a second save replaces all three, a result comes back whole, and a
// removed node takes its candidates and ballots with it. Skipped without AOC_DATABASE_URL, like every Postgres test, in a
// database of its own (aoc::test::OwnDatabase, pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/elections/storage/mayor_election_store.h"
#include "storage/postgres/schema.h"

#include <cassert>
#include <cstdlib>
#include <iostream>

using namespace aoc::elections;

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_mayor_election_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    const aoc::test::OwnDatabase schema(url, "aoc_test_mayor_election_store");
    aoc::storage::pg::Database database(schema.url());
    assert(aoc::storage::pg::apply_schema(database) >= 130);
    MayorElectionStore store(database);
    assert(store.load_all().empty());

    constexpr int64_t kWinstead = 0x62d024b45678LL;
    constexpr int64_t kKalTorhum = 0x5429e82cbafb002bLL;   // above 2^62: the guid must come back exact
    const std::string kook(32, 'a'), kloin(32, 'b'), voter(32, 'c');

    MayorElection winstead;
    winstead.node = kWinstead;
    winstead.state = MayorElectionState::ActiveElection;
    winstead.kind = CycleKind::Scheduled;
    winstead.phase_started_at = 1793491200;
    winstead.phase_ends_at = 1793923200;
    winstead.registration_start = 1793059200;
    winstead.election_start = 1793491200;
    winstead.election_end = 1793923200;
    winstead.results_at = 1793926800;
    winstead.candidates = {{kook, "KOOK", "acc-1", 1793420462}, {kloin, "Kloin", "acc-2", 1793438273}};
    winstead.ballots = {{voter, "acc-3", {kloin, kook}, 1793500000}, {kook, "acc-1", {kook}, 1793500100}};
    store.save(winstead);

    MayorElection kal;
    kal.node = kKalTorhum;
    kal.state = MayorElectionState::PostElection;
    kal.kind = CycleKind::Unscheduled;
    kal.unscheduled = true;
    kal.first_term_too_short = true;
    kal.last_result = ElectionResult{kook, "KOOK", 7, 1793926800};
    store.save(kal);

    auto all = store.load_all();
    assert(all.size() == 2);
    const auto& w = all.at(kWinstead);
    assert(w.state == MayorElectionState::ActiveElection && w.kind == CycleKind::Scheduled && !w.unscheduled);
    assert(w.phase_ends_at == 1793923200 && w.registration_start == 1793059200 && w.results_at == 1793926800);
    assert(w.candidates.size() == 2 && w.candidates[0].character_id == kook && w.candidates[1].name == "Kloin" &&
           w.candidates[1].account == "acc-2" && w.candidates[0].registered_at == 1793420462);
    assert(w.ballots.size() == 2 && w.ballots[0].voter_id == voter &&
           w.ballots[0].ranked == (std::vector<std::string>{kloin, kook}) && w.ballots[1].ranked.size() == 1 &&
           w.ballots[1].cast_at == 1793500100);
    assert(!w.last_result);
    const auto& k = all.at(kKalTorhum);
    assert(k.unscheduled && k.first_term_too_short && k.kind == CycleKind::Unscheduled && k.candidates.empty());
    assert(k.last_result && k.last_result->winner_id == kook && k.last_result->votes == 7 &&
           k.last_result->decided_at == 1793926800);
    std::cout << "  [ok] two elections round-trip, order and guids exact\n";

    // A replaced ballot goes to the end (change_mayor_vote); a withdrawn candidate leaves.
    winstead.candidates.erase(winstead.candidates.begin());
    winstead.ballots = {{kook, "acc-1", {kloin}, 1793500200}, {voter, "acc-3", {kloin}, 1793500300}};
    store.save(winstead);
    all = store.load_all();
    assert(all.at(kWinstead).candidates.size() == 1 && all.at(kWinstead).candidates[0].character_id == kloin);
    assert(all.at(kWinstead).ballots.size() == 2 && all.at(kWinstead).ballots[0].voter_id == kook &&
           all.at(kWinstead).ballots[1].voter_id == voter);
    std::cout << "  [ok] a second save replaces the candidates and ballots in their new order\n";

    store.remove(kWinstead);
    all = store.load_all();
    assert(all.size() == 1 && all.count(kKalTorhum));
    auto session = database.session();
    assert(session.exec("select count(*) from node.mayor_candidates").integer(0, 0) == 0);
    assert(session.exec("select count(*) from node.mayor_ballots").integer(0, 0) == 0);
    std::cout << "  [ok] a removed node takes its candidates and ballots\n";
    return 0;
}
