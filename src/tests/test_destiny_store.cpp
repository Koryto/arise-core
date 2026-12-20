// DestinyStore (features/destinies/storage/destiny_store.h, migration 90: quest.character_destinies and quest.character_destiny_tasks) against a real
// database: what a service saves is what the next load returns (the instance GUIDs, the milestone times with their -1, the counts per leaf, a running
// task's absent completion), a second save updates the rows and leaves the GUIDs and the start as they were, a character with no rows loads empty,
// the migration's checks refuse a malformed GUID and a negative reward, and deleting the character takes its rows. The paid markers (a task's `paid`,
// a bit of `milestones_paid`) come back as saved, only ever go up in a later save, and `save_in` writes them in the caller's transaction: rolled back
// with it, kept with it -- which is how a reward's items and its marker commit together.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It works in a database of its own (aoc::test::OwnDatabase, pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/destinies/storage/destiny_store.h"
#include "storage/postgres/schema.h"

#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace aoc::storage::pg;
using namespace aoc::destinies;

namespace {

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

const std::string kAnna = "000000000000000000000000000000c1", kBert = "000000000000000000000000000000c2";
const std::string kGuidA = "00112233445566778899aabbccddeeff", kGuidB = "ffeeddccbbaa99887766554433221100";

void make_character(Database& database, const std::string& id, const std::string& name) {
    database.session().exec("insert into player.characters (id, name, world_id, account_id) values ($1, $2, 'na-east-live-01', '00000000-0000-0000-0000-000000000001'::uuid)",
                            {id, name});
}

int64_t count_of(Database& database, const std::string& sql, const Parameters& parameters = {}) {
    return database.session().exec(sql, parameters).integer(0, 0);
}

template <class F>
std::string sqlstate_of(F&& action) {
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
        std::cout << "test_destiny_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_destiny_store");
        Database database(owned.url());
        apply_schema(database);
        DestinyStore store(database);
        make_character(database, kAnna, "Anna");
        make_character(database, kBert, "Bert");

        check(count_of(database, "select count(*) from information_schema.tables where table_schema = 'quest' and table_name in ('character_destinies', 'character_destiny_tasks')") == 2,
              "migration 90 makes both tables");
        check(store.load(kAnna).empty(), "a character with no rows loads empty");

        DestinyTrackRow track;
        track.track_quest = 0x5429e90dec930002ULL;   // above 2^62: the numeric column holds it
        track.instance = kGuidA;
        track.blacklisted = false;
        // Kept in Unix seconds (migration 232), where a double holds 2^-21 s: these fractions survive to the last bit.
        track.started_at = 12901184.53125;
        track.reward = 3;
        track.milestone_at = {12912538.25, -1, 13070227.375, -1};
        track.milestones_paid = 1;
        DestinyTaskRow done, running;
        done.task_quest = 0x5429e91daf351588ULL;
        done.instance = kGuidB;
        done.counts = {10};
        done.done_mask = 1;
        done.completed_at = 12950000.25;
        done.paid = true;
        running.task_quest = 0x5429e91daf3a158eULL;
        running.instance = "0123456789abcdef0123456789abcdef";
        running.counts = {2, 0, 0};
        running.done_mask = 0;
        running.completed_at = -1;
        store.save(kAnna, {track}, {done, running});

        const auto loaded = store.load(kAnna);
        check(loaded.tracks.size() == 1 && loaded.tasks.size() == 2, "one track and two tasks come back");
        const auto& t = loaded.tracks[0];
        check(t.track_quest == track.track_quest && t.instance == kGuidA && !t.blacklisted && t.started_at == track.started_at && t.reward == 3 &&
                  t.milestone_at == track.milestone_at && t.milestones_paid == 1,
              "the track row is what was saved, the milestone times to the last digit");
        check(loaded.tasks[0].task_quest == running.task_quest || loaded.tasks[1].task_quest == running.task_quest, "both tasks are there");
        for (const auto& task : loaded.tasks) {
            const auto& want = task.task_quest == done.task_quest ? done : running;
            check(task.instance == want.instance && task.counts == want.counts && task.done_mask == want.done_mask && task.completed_at == want.completed_at &&
                      task.paid == want.paid,
                  "a task row is what was saved: a running task's completion stays absent (-1), and only the finished one is paid");
        }
        check(store.load(kBert).empty(), "another character's rows are its own");

        // A second save updates; the GUID and the start stay what the row was made with.
        track.reward = 4;
        track.instance = kGuidB;
        track.started_at = 1;
        track.blacklisted = true;
        running.counts = {3, 0, 0};
        store.save(kAnna, {track}, {running});
        const auto again = store.load(kAnna);
        check(again.tracks.size() == 1 && again.tracks[0].reward == 4 && again.tracks[0].blacklisted && again.tracks[0].instance == kGuidA &&
                  again.tracks[0].started_at == 12901184.53125,
              "an update changes the numbers, not the identity of the row");
        check(again.tasks.size() == 2, "the task that was not saved again is kept");
        store.save(kAnna, {}, {});   // nothing to save is nothing

        // A paid marker only goes up: an older state saved late does not un-pay it.
        done.paid = false;
        track.milestones_paid = 0;
        store.save(kAnna, {track}, {done});
        const auto sticky = store.load(kAnna);
        check(sticky.tracks[0].milestones_paid == 1, "a milestone paid stays paid when an older state is saved");
        for (const auto& task : sticky.tasks)
            if (task.task_quest == done.task_quest) check(task.paid, "a task paid stays paid when an older state is saved");
        track.milestones_paid = 3;   // and more bits are added
        store.save(kAnna, {track}, {});
        check(store.load(kAnna).tracks[0].milestones_paid == 3, "a milestone paid is added");

        // save_in is the caller's transaction: rolled back, the markers are not there; committed, they are.
        running.paid = true;
        track.milestones_paid = 7;
        {
            auto session = database.session();
            Transaction transaction(session);
            DestinyStore::save_in(session, kAnna, {track}, {running});
        }   // no commit
        check(store.load(kAnna).tracks[0].milestones_paid == 3, "a rolled back companion leaves the milestone as it was");
        for (const auto& task : store.load(kAnna).tasks)
            if (task.task_quest == running.task_quest) check(!task.paid, "a rolled back companion leaves the task unpaid");
        {
            auto session = database.session();
            Transaction transaction(session);
            DestinyStore::save_in(session, kAnna, {track}, {running});
            transaction.commit();
        }
        check(store.load(kAnna).tracks[0].milestones_paid == 7, "a committed companion keeps the milestone");
        for (const auto& task : store.load(kAnna).tasks)
            if (task.task_quest == running.task_quest) check(task.paid, "a committed companion keeps the task paid");
        track.milestones_paid = 1;

        // The migration's checks.
        track.track_quest = 0x1234;
        track.instance = "not a guid";
        check(!sqlstate_of([&] { store.save(kAnna, {track}, {}); }).empty(), "a malformed GUID is refused");
        track.instance = kGuidA;
        track.reward = -1;
        check(sqlstate_of([&] { store.save(kAnna, {track}, {}); }) == "23514", "a negative Destiny_Reward is refused");
        check(store.load(kAnna).tracks.size() == 1, "a refused save is rolled back whole");
        track.reward = 0;
        check(!sqlstate_of([&] { store.save("no-such-character", {track}, {}); }).empty(), "a character that does not exist has no rows");

        database.session().exec("delete from player.characters where id = $1", {kAnna});
        check(count_of(database, "select count(*) from quest.character_destinies") == 0 && count_of(database, "select count(*) from quest.character_destiny_tasks") == 0,
              "deleting the character takes its destiny rows");
    } catch (const std::exception& error) {
        std::cerr << "test_destiny_store: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_destiny_store: ok\n";
    return 0;
}
