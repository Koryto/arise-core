// NodeExperienceStore (features/nodes/storage/node_experience_store.h, migration 37) against a real database: the grants
// are summed per node and stored in ONE statement for all nodes, the sum stops at the cap, a failed write queues its sums
// again, the shutdown stores what is pending (durably), `set` replaces the row and drops what was pending for the node, and
// the interval flushes by itself. Skipped without AOC_DATABASE_URL, like every Postgres test; it works in a database of its
// own (aoc::test::OwnDatabase, pg_test_schema.h). Every check throws rather than assert()s, so a failed one still leaves
// through OwnDatabase's destructor, which drops the database.
#include "tests/pg_test_schema.h"
#include "features/nodes/data/node_experience.h"
#include "features/nodes/storage/node_experience_store.h"
#include "storage/postgres/schema.h"

#include <chrono>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>

using namespace aoc::storage::pg;
using namespace std::chrono_literals;

namespace {

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

constexpr int64_t kCap = aoc::world::NodeExperience::kCap;
constexpr int64_t kKalTorhum = 0x5429e82cbafb002bLL;
constexpr int64_t kJoeva = 0x62d025765679LL;  // a full 64-bit guid must arrive exact

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_node_experience_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_node_experience_store");
        Database database(owned.url());
        apply_schema(database);
        const auto rows = [&] {
            std::map<int64_t, int64_t> out;
            const auto result = database.session().exec("select node_guid, xp from node.node_experience");
            for (int row = 0; row < result.rows(); ++row)
                out[static_cast<int64_t>(result.identifier(row, 0))] = result.integer(row, 1);
            return out;
        };

        // Coalescing: many grants, one sum per node, nothing written before the flush.
        {
            NodeExperienceStore store(database, owned.url(), 1h);
            check(store.load_all().empty(), "an empty table");
            for (int n = 0; n < 100; ++n) store.add(kKalTorhum, 28);
            store.add(kJoeva, 310);
            store.add(kJoeva, 5);
            check(store.pending() == 2 && rows().empty(), "two sums pending, nothing written");
            check(store.flush(), "the flush");
            const auto after = rows();
            check(after.size() == 2 && after.at(kKalTorhum) == 2800 && after.at(kJoeva) == 315, "the sums, the guid exact");
            check(store.stats().nodes_written == 2 && store.stats().flushes == 1 && store.pending() == 0, "one flush");
            // A second flush adds in place.
            store.add(kKalTorhum, 200);
            check(store.flush() && rows().at(kKalTorhum) == 3000, "an existing row adds in place");
            check(store.load_all() == rows(), "load_all reads what is stored");
            bool refused = false;
            try { store.add(kJoeva, 0); } catch (const std::invalid_argument&) { refused = true; }
            check(refused, "an amount that is not an addition is refused");
        }
        std::cout << "  [ok] grants are summed per node and added in place\n";

        // One statement for N nodes: every row carries the xmin of the one transaction that wrote it.
        {
            database.session().exec("delete from node.node_experience");
            NodeExperienceStore store(database, owned.url(), 1h);
            for (int n = 0; n < 500; ++n) store.add(0x5429e80000000000LL + n, n + 1);
            check(store.flush(), "the 500 flush");
            check(rows().size() == 500 && store.stats().flushes == 1, "500 rows, one flush");
            check(database.session().exec("select count(distinct xmin::text) from node.node_experience").integer(0, 0) == 1,
                  "all 500 rows were written by one statement");
            for (int n = 0; n < 500; ++n) store.add(0x5429e80000000000LL + n, 1);
            check(store.flush() && database.session()
                      .exec("select count(distinct xmin::text) from node.node_experience").integer(0, 0) == 1,
                  "the update path is one statement too");
            check(rows().at(0x5429e80000000000LL + 499) == 501, "and adds");
        }
        std::cout << "  [ok] 500 nodes go out in one statement\n";

        // The cap: a sum past it, a first row and an existing one, stops at it.
        {
            database.session().exec("delete from node.node_experience");
            NodeExperienceStore store(database, owned.url(), 1h);
            store.add(kJoeva, kCap + 7);
            check(store.flush() && rows().at(kJoeva) == kCap, "a first row stops at the cap");
            store.add(kJoeva, 1000);
            store.add(kKalTorhum, kCap - 10);
            check(store.flush() && rows().at(kJoeva) == kCap && rows().at(kKalTorhum) == kCap - 10, "an existing row stops at it");
            store.add(kKalTorhum, 500);
            check(store.flush() && rows().at(kKalTorhum) == kCap, "and so does a row that reaches it");
        }
        std::cout << "  [ok] the sum stops at the cap\n";

        // A failed write queues its sums again; what arrived meanwhile adds to them.
        {
            database.session().exec("delete from node.node_experience");
            NodeExperienceStore store(database, owned.url(), 1h);
            store.add(kKalTorhum, 10);
            store.add(kJoeva, 20);
            database.session().exec("alter table node.node_experience rename to node_experience_away");
            check(!store.flush(), "the flush fails with the table gone");
            check(store.pending() == 2 && store.stats().failures == 1, "both sums stay queued");
            store.add(kKalTorhum, 5);
            database.session().exec("alter table node.node_experience_away rename to node_experience");
            check(store.flush(), "the retry");
            check(rows().at(kKalTorhum) == 15 && rows().at(kJoeva) == 20, "the retry wrote the requeued sums and the newer grant");
        }
        std::cout << "  [ok] a failed write keeps its sums\n";

        // The shutdown stores what is pending, and commits it with synchronous_commit on (the interval's batch off):
        // a trigger records the session's setting at each statement.
        {
            database.session().exec("delete from node.node_experience");
            database.session().exec_script(
                "create table public.sync_seen (setting text);"
                "create function public.note_sync() returns trigger language plpgsql as $$"
                " begin insert into public.sync_seen values (current_setting('synchronous_commit')); return null; end $$;"
                "create trigger note_sync after insert or update on node.node_experience"
                " for each statement execute function public.note_sync()");
            const auto seen = [&](const char* setting) {
                const auto result = database.session().exec("select count(*) filter (where setting = $1), count(*)"
                                                            " from public.sync_seen", {setting});
                return result.integer(0, 0) > 0 && result.integer(0, 0) == result.integer(0, 1);
            };
            {
                NodeExperienceStore store(database, owned.url(), 1h);
                store.add(kJoeva, 1);
                check(store.flush(), "a flush");
                check(seen("off"), "the interval's batch commits asynchronously");
                database.session().exec("delete from public.sync_seen");
                for (int n = 0; n < 50; ++n) store.add(kKalTorhum, 2);
            }  // destructor: stop() stores durably
            check(rows().at(kKalTorhum) == 100, "the shutdown stored the pending sum");
            check(seen("on"), "the flush at stop() commits with synchronous_commit on");
        }
        std::cout << "  [ok] the shutdown flush stores what is pending, durably\n";

        // set replaces the row and drops the node's pending additions (the other nodes' stay).
        {
            NodeExperienceStore store(database, owned.url(), 1h);
            store.add(kKalTorhum, 500);
            store.add(kJoeva, 40);
            store.set(kKalTorhum, 7);
            check(rows().at(kKalTorhum) == 7 && store.pending() == 1, "set wrote the row at once and dropped the pending sum");
            check(store.flush() && rows().at(kKalTorhum) == 7 && rows().at(kJoeva) == 41, "the other node's sum was kept");
            store.set(0x1234LL, 99);
            check(rows().at(0x1234LL) == 99, "set inserts a row");
        }
        std::cout << "  [ok] set replaces the row and drops what was pending for the node\n";

        // The thread flushes by itself at its interval.
        {
            NodeExperienceStore store(database, owned.url(), 50ms);
            store.add(0x77LL, 5);
            bool seen = false;
            for (int attempt = 0; attempt < 100 && !seen; ++attempt) {
                std::this_thread::sleep_for(50ms);
                seen = rows().contains(0x77LL);
            }
            check(seen, "the interval flushed without being asked");
        }
        std::cout << "  [ok] the interval flushes by itself\n";
    } catch (const std::exception& error) {
        std::cerr << "test_node_experience_store: FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_node_experience_store: ok\n";
    return 0;
}
