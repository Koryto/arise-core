#ifdef NDEBUG
#undef NDEBUG
#endif
// ProcessingJobStore (features/crafting/storage/processing_job_store.h, migration 17,
// docs/crafting-wire.md "Processing stations"): a job round-trips through the database with its
// rolls and both times, a second save replaces it whole, jobs come back in queue order per
// character, remove deletes one, and deleting the character takes its jobs along.
//
// The `state` column's text (the job's base output after the state) is checked first, without a database; the rest is
// skipped without AOC_DATABASE_URL, the same as every other Postgres test, and runs in a schema of its own
// (aoc::test::OwnDatabase, pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/crafting/net/processing_jobs.h"
#include "features/crafting/storage/processing_job_store.h"
#include "storage/postgres/schema.h"
#include "world/game_clock.h"

#include <cassert>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

using namespace aoc::storage::pg;
using aoc::protocol::emit::CraftItemState;

namespace {

ProcessingJobRecord job(const std::string& character, const std::string& craft, int64_t seq, double start) {
    ProcessingJobRecord out;
    out.character_id = character;
    out.station_key = "nlr:station:1";
    out.seq = seq;
    out.effective_start = start;
    out.state.recipe_id = 0x5429e3ea2aea0000ULL;
    out.state.start_time = 1000;
    out.state.duration = 235.25f;
    out.state.quantity = 10;
    out.state.general = {{0x63484c5856bcULL, {{1, 10, false}}}};
    out.state.client_transaction_id = "302c1d7a44fc4d3c55095e8feb11d370";
    out.state.craft_id = craft;
    out.state.xp_rolls = {{0, 0x638dd0f95687ULL, 1340}, {0, 0, 1120}};
    aoc::protocol::emit::PlainItemWireState roll;
    roll.instance = {"00000000000000000000000000001234", {0x63484db656c4ULL, 0}, aoc::items::ItemCreationState{6, 0.0f, 99}, 10};
    roll.quantity = 10;
    roll.quality = 6;
    roll.creation_time = 99;
    out.state.item_rolls = {roll};
    out.state.player_level_at_queue = 15;
    return out;
}

}  // namespace

// #2097: a format-2 row queued before the 2026-12-20 re-epoch keeps its blob's queue time on the old epoch (migration 232
// shifts the effective_start column, not the bytea), so a Pending job read back ~7.2e6 s (83 d) in the future. Without a
// database: the stored bytes of such a row, the conversion `load` applies, and what the wire then shows.
void reepoched_queue_time() {
    constexpr double kShift = ProcessingJobStore::kReepoch232Shift;
    constexpr double kRunStart = 9'570'000.0, kQueued = 9'571'000.0, kNow = 9'572'000.0;
    constexpr double kDuration = 7200.0;  // the 2 h cooking job of the report
    auto waiting = job("anna", "0000000000000000000000000000aa0a", 7, kRunStart + kDuration);  // behind a running job
    waiting.state.start_time = kQueued + kShift;  // stored before 232: effective_start moved, this did not
    waiting.state.duration = static_cast<float>(kDuration);
    // What load does with the stored row, and what the wire then shows.
    {   // before the fix: Pending, and the wire's StartTime + Duration reads 83 d 2 h
        const auto wire = aoc::net::ProcessingJobs::wire_state(waiting, kNow);
        assert(wire.start_time + static_cast<double>(wire.duration) - kNow > kShift);
    }
    const auto fixed = ProcessingJobStore::reepoched_queue_time(waiting.state.start_time, waiting.effective_start);
    assert(fixed && *fixed == kQueued);
    waiting.state.start_time = *fixed;
    assert(aoc::net::ProcessingJobs::status_at(waiting, kNow) == aoc::net::ProcessingJobs::Status::Pending);
    const auto wire = aoc::net::ProcessingJobs::wire_state(waiting, kNow);
    assert(wire.start_time == kQueued && static_cast<double>(wire.duration) == kDuration);
    // Converted once: the value it saves is not converted again.
    assert(!ProcessingJobStore::reepoched_queue_time(*fixed, waiting.effective_start));
    // A row that was right stays: a queue time before, at or just after effective_start (`!finishjobs` moves
    // effective_start back by the duration, a cancel's move-up by up to the queue ahead), and an unset 0.
    assert(!ProcessingJobStore::reepoched_queue_time(1000, 1300));
    assert(!ProcessingJobStore::reepoched_queue_time(1300, 1300));
    assert(!ProcessingJobStore::reepoched_queue_time(kNow - 100, kNow - kDuration));
    assert(!ProcessingJobStore::reepoched_queue_time(0, 1300));
    // A day's lag is told from the stale ones. A stale row that `!finishjobs` had touched (queue time after
    // effective_start by up to a duration) gets its exact queue time back, not effective_start.
    assert(!ProcessingJobStore::reepoched_queue_time(kQueued + 86400, kQueued));
    assert(*ProcessingJobStore::reepoched_queue_time(kQueued + kShift + 50, kQueued) == kQueued + 50);
    std::cout << "  [ok] a format-2 blob's queue time from before the re-epoch converts once; wire_state gives the 2 h job its own 2 h\n";
}

// The `state` column's text without a database: the base output after the state, a row without one as it always was, and
// a server that knows nothing of the base output reads the same state from a row that has one.
void state_text() {
    const auto record = job("anna", "0000000000000000000000000000aa09", 1, 1000);
    const ProcessingJobBase base{0x63484db656c4ULL, 6};
    const auto plain = ProcessingJobStore::encode_state(record.state, std::nullopt);
    const auto with_base = ProcessingJobStore::encode_state(record.state, base);
    // Without a base: write_state's bytes alone, as every row before it.
    auto complete = record.state;
    complete.status = CraftItemState::kComplete;
    aoc::protocol::emit::BunchWriter alone;
    aoc::protocol::emit::CraftItemStateCodec::write_state(alone, complete);
    assert(plain.size() == 2 + 2 * ((alone.bit_pos() + 7) / 8));
    assert(with_base.size() == plain.size() + 2 * 13 && with_base.compare(0, plain.size(), plain) == 0);
    {
        const auto [state, read_base] = ProcessingJobStore::decode_state(with_base);
        assert(read_base && *read_base == base);
        assert(ProcessingJobStore::encode_state(state, std::nullopt) == plain);
        assert(state.item_rolls.size() == 1 && state.item_rolls[0].quality == 6 && state.xp_rolls.size() == 2);
    }
    {
        const auto [state, read_base] = ProcessingJobStore::decode_state(plain);
        assert(!read_base && ProcessingJobStore::encode_state(state, std::nullopt) == plain);
    }
    {   // A server before the base output reads the state and stops at its end.
        std::vector<uint8_t> bytes;
        for (size_t i = 2; i + 1 < with_base.size(); i += 2) bytes.push_back(static_cast<uint8_t>(std::stoi(with_base.substr(i, 2), nullptr, 16)));
        size_t pos = 0;
        const auto old = aoc::protocol::emit::CraftItemStateCodec::read_state(bytes.data(), bytes.size() * 8, pos);
        assert(pos == alone.bit_pos() && ProcessingJobStore::encode_state(old, std::nullopt) == plain);
    }
    {   // Bytes after the state that are no base output are left unread.
        const auto [state, read_base] = ProcessingJobStore::decode_state(plain + "ff00");
        assert(!read_base && ProcessingJobStore::encode_state(state, std::nullopt) == plain);
        const auto [short_state, short_base] = ProcessingJobStore::decode_state(with_base.substr(0, with_base.size() - 2));
        assert(!short_base && ProcessingJobStore::encode_state(short_state, std::nullopt) == plain);
    }
    std::cout << "  [ok] the state's text: the base output after the state, read back; a row without it as before; an older reader unaffected\n";
}

int main() {
    state_text();
    reepoched_queue_time();
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_processing_job_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    const aoc::test::OwnDatabase schema(url, "aoc_test_processing_job_store");
    Database database(schema.url());
    assert(apply_schema(database) >= 19);
    for (const char* id : {"anna", "bert"})
        database.session().exec("insert into characters (id) values ($1)", {id});
    ProcessingJobStore store(database);
    const std::string first = "0000000000000000000000000000aa01", second = "0000000000000000000000000000aa02";

    assert(store.load("anna").empty());
    store.save(job("anna", second, 2, 1300));
    store.save(job("anna", first, 1, 1000));
    store.save(job("bert", "0000000000000000000000000000bb01", 1, 5));
    {
        const auto jobs = store.load("anna");
        assert(jobs.size() == 2 && jobs[0].state.craft_id == first && jobs[1].state.craft_id == second);  // queue order
        const auto& got = jobs[1];
        const auto want = job("anna", second, 2, 1300);
        assert(got.station_key == want.station_key && got.effective_start == 1300 && got.seq == 2);
        assert(got.state.start_time == 1000 && got.state.duration == 235.25f && got.state.quantity == 10);
        assert(got.state.recipe_id == want.state.recipe_id && got.state.client_transaction_id == want.state.client_transaction_id);
        assert(got.state.general.size() == 1 && got.state.general[0].rarities[0].count == 10);
        // The rolls come back although the stored status is not the running one.
        assert(got.state.xp_rolls.size() == 2 && got.state.xp_rolls[0].xp == 1340 && got.state.item_rolls.size() == 1);
        assert(got.state.item_rolls[0].quantity == 10 && got.state.item_rolls[0].quality == 6 &&
               got.state.item_rolls[0].instance.id == "00000000000000000000000000001234");
        assert(got.state.player_level_at_queue == 15);
        std::cout << "  [ok] round trip: state, rolls, both times, queue order\n";
    }
    {   // The base output comes back with its row; a row saved without one has none.
        auto based = job("anna", first, 1, 1000);
        based.base = ProcessingJobBase{0x63484db656c4ULL, 6};
        store.save(based);
        const auto jobs = store.load("anna");
        assert(jobs.size() == 2 && jobs[0].base && *jobs[0].base == *based.base && !jobs[1].base);
        std::cout << "  [ok] the base output round-trips with its row\n";
    }
    {
        auto changed = job("anna", first, 1, 1000);
        changed.state.item_rolls.clear();  // a partial claim keeps the rest
        store.save(changed);
        const auto jobs = store.load("anna");
        assert(jobs.size() == 2 && jobs[0].state.item_rolls.empty());
        std::cout << "  [ok] a second save replaces the job whole\n";
    }
    // A row of another format, and one that does not decode, are skipped; the character's other job still loads.
    {
        const std::string other_format = "0000000000000000000000000000aa03", garbage = "0000000000000000000000000000aa04";
        store.save(job("anna", other_format, 3, 1400));
        store.save(job("anna", garbage, 4, 1500));
        database.session().exec("update processing_jobs set format = 3 where craft_id = $1", {other_format});
        database.session().exec("update processing_jobs set state = '\\x0102' where craft_id = $1", {garbage});
        const auto jobs = store.load("anna");
        assert(jobs.size() == 2 && jobs[0].state.craft_id == first && jobs[1].state.craft_id == second);
        database.session().exec("delete from processing_jobs where craft_id in ($1, $2)", {other_format, garbage});
        std::cout << "  [ok] a row of another format or an undecodable state is skipped, not thrown\n";
    }
    // A format-1 row holds Unix seconds: load converts its blob's start_time once and writes it back as format 2.
    // (effective_start is converted by migration 19's SQL, so it is read as stored.)
    {
        const std::string unix_row = "0000000000000000000000000000aa05";
        constexpr double kSync = 9'772'338.0;
        const double unix_start = kSync + static_cast<double>(aoc::world::GameClock::kEpoch);
        auto old = job("anna", unix_row, 5, kSync);
        old.state.start_time = unix_start;
        store.save(old);
        database.session().exec("update processing_jobs set format = 1 where craft_id = $1", {unix_row});
        auto jobs = store.load("anna");
        assert(jobs.size() == 3 && jobs[2].state.craft_id == unix_row);
        assert(jobs[2].state.start_time == kSync && jobs[2].effective_start == kSync);
        {
            auto session = database.session();
            assert(session.exec("select format from processing_jobs where craft_id = $1", {unix_row}).integer(0, 0) == 2);
        }
        jobs = store.load("anna");
        assert(jobs[2].state.start_time == kSync);  // converted once, not again
        database.session().exec("delete from processing_jobs where craft_id = $1", {unix_row});
        std::cout << "  [ok] a format-1 row's start_time moves to the synchronized clock and is saved as format 2\n";
    }
    // A format-2 row queued before the 2026-12-20 re-epoch (#2097): migration 232 shifted its effective_start column
    // but not the blob's queue time, so a Pending job read back ~7.2e6 s (83 d) in the future. load moves the blob's
    // start_time onto the new epoch and saves it (what the wire then shows: reepoched_queue_time above).
    {
        constexpr double kShift = ProcessingJobStore::kReepoch232Shift;
        const std::string running = "0000000000000000000000000000aa06", pending = "0000000000000000000000000000aa07";
        constexpr double kRunStart = 9'570'000.0, kQueued = 9'571'000.0, kDuration = 7200.0;
        auto ahead = job("anna", running, 6, kRunStart);
        ahead.state.start_time = kRunStart;  // already running: its wire start_time is effective_start, never the blob's
        ahead.state.duration = static_cast<float>(kDuration);
        auto waiting = job("anna", pending, 7, kRunStart + kDuration);  // behind the running job
        waiting.state.start_time = kQueued + kShift;                      // the old epoch's value, as the column was before 232
        waiting.state.duration = static_cast<float>(kDuration);
        store.save(ahead);
        store.save(waiting);
        const auto find = [&](const std::vector<ProcessingJobRecord>& jobs, const std::string& craft) -> const ProcessingJobRecord& {
            for (const auto& j : jobs) if (j.state.craft_id == craft) return j;
            throw std::logic_error("job not loaded");
        };
        auto jobs = store.load("anna");
        const auto& got = find(jobs, pending);
        assert(got.effective_start == kRunStart + kDuration && got.state.start_time == kQueued);
        assert(find(jobs, running).state.start_time == kRunStart);
        // Saved once: a second load reads the same, and the stored blob is the converted one.
        jobs = store.load("anna");
        assert(find(jobs, pending).state.start_time == kQueued);
        for (const auto& id : {running, pending})
            database.session().exec("delete from processing_jobs where craft_id = $1", {id});
        std::cout << "  [ok] a format-2 row's blob queue time from before the re-epoch moves to the new epoch, once\n";
    }
    store.remove(first);
    assert(store.load("anna").size() == 1 && store.load("bert").size() == 1);
    database.session().exec("delete from characters where id = $1", {"anna"});
    assert(store.load("anna").empty() && store.load("bert").size() == 1);
    std::cout << "  [ok] remove, and the cascade on character delete\n";
    std::cout << "test_processing_job_store: ok\n";
    return 0;
}
