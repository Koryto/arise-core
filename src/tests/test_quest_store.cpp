#ifdef NDEBUG
#undef NDEBUG
#endif
// QuestStore (storage/postgres/quest_store.h, migrations 44, 104 and 107): a character's commissions. A commission with one objective is
// stored and read back as it always was, with the five next_ columns of migration 104 null; a commission with two (a fishing one: a
// Collect, then a TurnIn, world/commission_state.h CommissionStep) keeps its second objective's record, InstanceGuid, count, target and
// the time it woke in them, and a later save moves its count and its wake time. Those columns are all null or all set: the table's check
// says so, and the loader refuses a row that has only some of them (the check is dropped here to write one). Skipped without
// AOC_DATABASE_URL, the same as every other Postgres test, and runs in a database of its own.
//
// Migration 107's steps column is a multi-step go-to's reached points (CommissionInstance::steps_done, world/commission_steps.h): one bit
// for each, 32 at most. A row saved with none reads 0, a mask comes back as written, saving the commission again replaces it, the column
// refuses what is not a 32-bit mask, the loader refuses one too, and a row stored before the migration reads 0 once it has run (twice).
#include "tests/pg_test_schema.h"
#include "storage/postgres/quest_store.h"
#include "storage/postgres/schema.h"

#include <cassert>
#include <cstdlib>
#include <iostream>
#include <set>
#include <string>

using namespace aoc::storage::pg;
using aoc::world::CommissionGuid;
using aoc::world::CommissionInstance;
using aoc::world::CommissionStatus;
using aoc::world::CommissionStep;

namespace {

CommissionInstance one_objective() {
    CommissionInstance c;
    c.instance = {1, 2, 3, 4};
    c.objective_instance = {5, 6, 7, 8};
    c.preview = {9, 10, 11, 12};
    c.quest = 0x5429e8cf356d114aULL;
    c.objective = 0x5429e8cf356d114bULL;
    c.board = "avens_end:starting_area";
    c.node = 0x5429e82cb6570010ULL;
    c.count = 3;
    c.target = 20;
    c.accepted_at = 1234.5;
    return c;
}

CommissionInstance two_objectives() {
    auto c = one_objective();
    c.instance = {21, 22, 23, 24};
    c.quest = 0x5429e8cf356f1b31ULL;
    c.objective = 0x5429e8cf356f1b32ULL;
    c.target = 10;
    c.count = 4;
    CommissionStep next;
    next.instance = {31, 32, 33, 34};
    next.objective = 0x5429e8cf356f1b33ULL;
    next.target = 10;
    c.next = next;
    return c;
}

bool refused(Database& database, const std::string& sql) {
    try {
        database.session().exec(sql);
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_quest_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }

    const aoc::test::OwnDatabase schema(url, "aoc_test_quest_store");
    Database database(schema.url());
    assert(apply_schema(database) >= 107);
    database.session().exec("insert into player.characters (id, name) values ('qs-a', 'Quester')");
    QuestStore store(database);
    const auto next_columns = [&](const char* guid) {
        // How many of the five next_ columns of one row are set.
        return database.session()
            .exec("select (next_objective_id is not null)::int + (next_objective_instance is not null)::int"
                  "       + (next_progress is not null)::int + (next_target is not null)::int"
                  "       + (next_started_at is not null)::int from character_quests where instance_guid = '" +
                  std::string(guid) + "'")
            .integer(0, 0);
    };

    // A one-objective commission: stored, read back, the second objective's columns null.
    const auto single = one_objective();
    store.save("qs-a", single);
    auto rows = store.load("qs-a");
    assert(rows.size() == 1 && !rows[0].next && rows[0].instance == single.instance && rows[0].count == 3 && rows[0].target == 20 &&
           rows[0].objective == single.objective && rows[0].accepted_at == 1234.5);
    assert(next_columns(aoc::world::commission_guid_hex(single.instance).c_str()) == 0);
    std::cout << "  [ok] a one-objective commission has none of the next_ columns\n";

    // A two-objective one with its second objective asleep: the objective, the InstanceGuid, the count and target, started_at -1.
    auto fish = two_objectives();
    store.save("qs-a", fish);
    rows = store.load("qs-a");
    assert(rows.size() == 2);
    const auto find = [&](const CommissionGuid& instance) -> const CommissionInstance& {
        for (const auto& row : rows)
            if (row.instance == instance) return row;
        assert(false && "the row is stored");
        return rows.front();
    };
    {
        const auto& stored = find(fish.instance);
        assert(stored.next && stored.next->instance == (CommissionGuid{31, 32, 33, 34}) &&
               stored.next->objective == 0x5429e8cf356f1b33ULL && stored.next->count == 0 && stored.next->target == 10 &&
               stored.next->started_at == -1.0 && stored.count == 4 && stored.status == CommissionStatus::Active);
        assert(next_columns(aoc::world::commission_guid_hex(fish.instance).c_str()) == 5);
        // The one-objective row beside it is as it was.
        assert(!find(single.instance).next);
    }
    std::cout << "  [ok] a two-objective commission keeps its second objective, asleep\n";

    // The first objective done: the second wakes at a moment (to the last bit of a double) and counts; a save moves both.
    fish.count = 10;
    fish.next->started_at = 1781.0 / 3.0;
    fish.next->count = 7;
    store.save("qs-a", fish);
    rows = store.load("qs-a");
    {
        const auto& stored = find(fish.instance);
        assert(stored.count == 10 && stored.next && stored.next->count == 7 && stored.next->started_at == 1781.0 / 3.0 &&
               stored.next->target == 10 && stored.next->instance == (CommissionGuid{31, 32, 33, 34}));
    }
    std::cout << "  [ok] a later save moves the second objective's count and wake time\n";

    // Every objective done: Done, then Completed (the row kept for bCompletedAlready) with its second objective as it ended.
    fish.next->count = 10;
    fish.status = CommissionStatus::Done;
    store.save("qs-a", fish);
    fish.status = CommissionStatus::Completed;
    fish.completed_at = 2000.25;
    store.save("qs-a", fish);
    rows = store.load("qs-a");
    {
        const auto& stored = find(fish.instance);
        assert(stored.status == CommissionStatus::Completed && stored.completed_at == 2000.25 && stored.next &&
               stored.next->count == 10 && stored.done());
    }
    std::cout << "  [ok] a completed commission keeps its second objective\n";

    // A Completed row replaces an earlier completion of the same quest AT THE SAME NODE (C3): a mayoral commission's repeat rule is
    // per bought commission, by its preview (world::mayoral_completed_already), and a node runs one purchase of a record at a time,
    // so the latest completion at each node is what a restart must still know. Another node's completion stays beside it.
    database.session().exec("insert into player.characters (id, name) values ('qs-b', 'Mayoral')");
    {
        const auto at_node = [](uint32_t n, uint64_t node, double completed_at) {
            auto c = one_objective();
            c.instance = {100u + n, 2u, 3u, 4u};
            c.preview = {200u + n, 2u, 3u, 4u};
            c.node = node;
            c.count = c.target;
            c.status = CommissionStatus::Completed;
            c.completed_at = completed_at;
            return c;
        };
        store.save("qs-b", at_node(1, 0x5429e82cb9bc0024ULL, 10));   // Vhalgadim
        store.save("qs-b", at_node(2, 0x5429e7f7f7100000ULL, 20));   // Wildport: kept beside it
        assert(store.load("qs-b").size() == 2);
        store.save("qs-b", at_node(3, 0x5429e82cb9bc0024ULL, 30));   // Vhalgadim again: replaces its earlier one
        const auto completed = store.load("qs-b");
        std::set<CommissionGuid> previews;
        for (const auto& row : completed) previews.insert(row.preview);
        assert(completed.size() == 2 && (previews == std::set<CommissionGuid>{{202u, 2u, 3u, 4u}, {203u, 2u, 3u, 4u}}));
    }
    std::cout << "  [ok] a completion replaces the same quest's earlier one at its node, and keeps another node's\n";

    // Migration 104 again changes nothing (idempotent: the columns are there, the check is made once).
    for (const auto& migration : migrations())
        if (migration.version == 104) database.session().exec_script(migration.statements);
    assert(store.load("qs-a").size() == 2);

    // All or none: the table's check refuses a row with only some of the columns.
    assert(refused(database, "update character_quests set next_target = null where instance_guid = '" +
                                 aoc::world::commission_guid_hex(fish.instance) + "'"));
    assert(refused(database, "update character_quests set next_objective_id = 5 where instance_guid = '" +
                                 aoc::world::commission_guid_hex(single.instance) + "'"));
    assert(refused(database, "update character_quests set next_progress = -1 where instance_guid = '" +
                                 aoc::world::commission_guid_hex(fish.instance) + "'"));
    assert(refused(database, "update character_quests set next_target = 0 where instance_guid = '" +
                                 aoc::world::commission_guid_hex(fish.instance) + "'"));
    std::cout << "  [ok] the table refuses a row with some of the next_ columns, a negative count and a target of 0\n";

    // And the loader refuses one if the check were not there (a build older than the check, a hand-edited database).
    database.session().exec("alter table quest.character_quests drop constraint character_quests_next_all_or_none");
    database.session().exec("update character_quests set next_target = null where instance_guid = '" +
                            aoc::world::commission_guid_hex(fish.instance) + "'");
    bool loader_refused = false;
    try {
        (void)store.load("qs-a");
    } catch (const std::exception& error) {
        loader_refused = std::string(error.what()).find("second objective") != std::string::npos;
    }
    assert(loader_refused);
    std::cout << "  [ok] the loader refuses a row that has only some of the next_ columns\n";

    // ---- migration 107: a multi-step go-to's reached points ----------------------------------------------------------------
    // The block before left a row the loader refuses, on purpose; this one starts from none.
    store.remove_all("qs-a");
    assert(store.load("qs-a").empty());
    {
        CommissionInstance path;
        path.instance = {1, 2, 3, 4};
        path.objective_instance = {5, 6, 7, 8};
        path.preview = {9, 10, 11, 12};
        path.quest = 0x5429e8cf356e16feULL;  // zLegacy_Com_SAN_Goto_GiantCave_Path, four points
        path.objective = 0x5429e8cf356e16ffULL;  // its Custom, whose count is the number of points
        path.board = "plot:test";
        path.node = 0x62d025765679ULL;
        path.count = 2;
        path.target = 4;
        path.accepted_at = 5000.0;
        auto plain = one_objective();
        plain.instance = {21, 22, 23, 24};
        path.steps_done = 0b0011;  // the first two points reached
        store.save("qs-a", path);
        store.save("qs-a", plain);
        const auto stored = store.load("qs-a");
        assert(stored.size() == 2);
        for (const auto& row : stored) {
            if (row.instance == path.instance)
                assert(row.steps_done == 0b0011 && row.quest == path.quest && row.count == 2 && row.target == 4);
            else
                assert(row.instance == plain.instance && row.steps_done == 0);
        }
        path.steps_done = 0x80000001u;  // the whole of the 32 bits: the first point and the 32nd
        path.count = 3;
        store.save("qs-a", path);  // the same commission, saved at its next change
        const auto replaced = store.load("qs-a");
        assert(replaced.size() == 2);
        for (const auto& row : replaced)
            if (row.instance == path.instance) assert(row.steps_done == 0x80000001u && row.count == 3);
        // A mask is stored as a number and the column checks it: past 32 bits, or below 0, is no mask. The refusal is the CHECK's
        // (SQLSTATE 23514), not another DatabaseError that would pass as one (a missing column is 42703).
        for (const char* mask : {"4294967296", "-1"}) {
            auto session = database.session();
            std::string sqlstate = "accepted";
            try {
                session.exec(std::string("update character_quests set steps = ") + mask + " where character_id = $1", {"qs-a"});
            } catch (const DatabaseError& error) {
                sqlstate = error.sqlstate();
            }
            assert(sqlstate == "23514");
        }
        for (const auto& row : store.load("qs-a"))
            if (row.instance == path.instance) assert(row.steps_done == 0x80000001u);  // the refused updates changed nothing
        // The largest mask there is, 2^32 - 1, is stored and read back whole (bit 31 is not a sign).
        path.steps_done = 0xFFFFFFFFu;
        store.save("qs-a", path);
        for (const auto& row : store.load("qs-a"))
            if (row.instance == path.instance) assert(row.steps_done == 0xFFFFFFFFu);
        std::cout << "  [ok] a go-to's reached points are stored, replaced and read back to the 32nd bit, and the column refuses the rest\n";

        // The load refuses a mask past 32 bits as well, should a database ever hold one. Reaching that takes the column's CHECK away,
        // which this does in the test's own database (it is dropped with the test).
        {
            auto session = database.session();
            const auto checks = session.exec(
                "select conname from pg_constraint where conrelid = 'quest.character_quests'::regclass and contype = 'c'"
                " and pg_get_constraintdef(oid) like '%steps%'");
            assert(checks.rows() == 1);
            session.exec("alter table quest.character_quests drop constraint " + checks.text(0, 0));
            session.exec("update character_quests set steps = 4294967296 where character_id = $1", {"qs-a"});
            std::string said;
            try {
                (void)store.load("qs-a");
            } catch (const DatabaseError& error) {
                said = error.what();
            }
            assert(said.find("reached points are 32 bits at most") != std::string::npos);
            session.exec("update character_quests set steps = 4294967295 where character_id = $1", {"qs-a"});
            const auto largest = store.load("qs-a");  // 2^32 - 1 is the last mask, not the first refused one
            assert(largest.size() == 2);
            for (const auto& row : largest) assert(row.steps_done == 0xFFFFFFFFu);
        }
        std::cout << "  [ok] the loader refuses a mask past 32 bits and takes 2^32 - 1\n";

        // A row stored before migration 107 has no steps column. Written the way build 106 wrote it, then migrated: it reads 0 (none
        // reached), the CHECK is back with the column, and running the migration again changes nothing and does not fail.
        {
            const Migration* migration_107 = nullptr;
            for (const auto& migration : migrations())
                if (migration.version == 107) migration_107 = &migration;
            assert(migration_107);
            store.remove_all("qs-a");
            auto session = database.session();
            session.exec("alter table quest.character_quests drop column steps");
            session.exec(
                "insert into character_quests (character_id, instance_guid, quest_id, objective_id, objective_instance, preview_guid,"
                "                              board, node_id, progress, target, state, accepted_at)"
                " values ($1, $2, 7, 8, $3, $4, 'plot:old', 9, 2, 5, 1, 100.0)",
                {"qs-a", aoc::world::commission_guid_hex({31, 32, 33, 34}), aoc::world::commission_guid_hex({35, 36, 37, 38}),
                 aoc::world::commission_guid_hex({39, 40, 41, 42})});
            const auto old_row_reads_zero = [&] {
                const auto old_rows = store.load("qs-a");
                return old_rows.size() == 1 && old_rows[0].steps_done == 0 && old_rows[0].quest == 7 && old_rows[0].count == 2 &&
                       old_rows[0].target == 5 && old_rows[0].board == "plot:old" &&
                       old_rows[0].instance == aoc::world::CommissionGuid{31, 32, 33, 34};
            };
            session.exec_script(migration_107->statements);
            assert(old_row_reads_zero());
            session.exec_script(migration_107->statements);  // a second run
            assert(old_row_reads_zero());
            {
                auto checked = database.session();
                std::string sqlstate = "accepted";
                try {
                    checked.exec("update character_quests set steps = 4294967296 where character_id = $1", {"qs-a"});
                } catch (const DatabaseError& error) {
                    sqlstate = error.sqlstate();
                }
                assert(sqlstate == "23514");
            }
            session.exec("update character_quests set steps = 5 where character_id = $1", {"qs-a"});  // and the column takes a mask
            assert(store.load("qs-a").at(0).steps_done == 5);
        }
        std::cout << "  [ok] a row stored before migration 107 reads no points reached, and the migration runs twice\n";
        store.remove_all("qs-a");
        assert(store.load("qs-a").empty());
    }
    return 0;
}
