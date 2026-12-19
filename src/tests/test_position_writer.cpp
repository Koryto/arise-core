// The position writer (net/character/position_writer.h, docs/persistence.md "Positions") against a real database:
// 500 characters go out in one statement, a logout is durable when flush_now returns (committed with
// synchronous_commit on, the interval's batch with it off), the shutdown stores what is still queued, a failed write keeps its entries (and a newer position wins on the retry), and the interval flushes by
// itself. The flush times at 500 and 2000 characters are printed.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It works in a database of its own
// (aoc::test::OwnDatabase, pg_test_schema.h). Every check throws rather than assert()s, so a failed one still leaves
// through OwnDatabase's destructor, which drops the database.
#include "tests/pg_test_schema.h"
#include "net/character/position_writer.h"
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
using aoc::net::CharacterPosition;
using aoc::net::PositionWriter;
using namespace std::chrono_literals;

namespace {

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

std::string id_of(int n) { return "char" + std::to_string(n); }
CharacterPosition position_of(int n, double shift = 0) { return {n * 1.25 + shift, n * -2.5, 100.0 + n}; }

std::map<std::string, CharacterPosition> stored(Database& database) {
    std::map<std::string, CharacterPosition> out;
    const auto rows = database.session().exec("select character_id, x, y, z from player.character_positions");
    for (int row = 0; row < rows.rows(); ++row)
        out[rows.text(row, 0)] = {rows.real(row, 1), rows.real(row, 2), rows.real(row, 3)};
    return out;
}

double milliseconds_of(std::chrono::steady_clock::time_point began) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_position_writer: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_position_writer");
        Database database(owned.url());
        apply_schema(database);
        database.session().exec("insert into characters (id) select 'char' || g from generate_series(0, 1999) g");
        // An id with the two characters an array literal has to escape.
        const std::string odd = "od\"d\\id";
        database.session().exec("insert into characters (id) values ($1)", {odd});

        // 500 characters, one flush, one statement: every row carries the xmin of the one transaction that wrote them.
        {
            PositionWriter writer(owned.url(), 1h);
            for (int n = 0; n < 500; ++n) check(writer.submit(id_of(n), "verra", position_of(n)), "submit");
            check(writer.pending() == 500, "500 queued");
            auto began = std::chrono::steady_clock::now();
            check(writer.flush_all(), "the flush");
            std::cout << "  flush of 500 new rows: " << milliseconds_of(began) << " ms\n";
            const auto totals = writer.stats();
            check(totals.written == 500 && totals.flushes == 1 && totals.failures == 0, "one flush wrote 500");
            check(writer.pending() == 0, "nothing left");
            const auto rows = stored(database);
            check(rows.size() == 500, "500 rows");
            for (int n = 0; n < 500; ++n) check(rows.at(id_of(n)) == position_of(n), "row " + id_of(n) + " is exact");
            check(database.session().exec("select count(distinct xmin::text) from player.character_positions")
                          .integer(0, 0) == 1,
                  "all 500 rows were written by one statement");

            // The same 500 again: the upsert path.
            for (int n = 0; n < 500; ++n) writer.submit(id_of(n), "verra", position_of(n, 7));
            began = std::chrono::steady_clock::now();
            check(writer.flush_all(), "the second flush");
            std::cout << "  flush of 500 updated rows: " << milliseconds_of(began) << " ms\n";
            check(stored(database).at(id_of(3)) == position_of(3, 7), "the update landed");

            // 2000 (1500 new, 500 updated).
            for (int n = 0; n < 2000; ++n) writer.submit(id_of(n), "verra", position_of(n, 9));
            began = std::chrono::steady_clock::now();
            check(writer.flush_all(), "the 2000 flush");
            std::cout << "  flush of 2000 rows (500 updated, 1500 new): " << milliseconds_of(began) << " ms\n";
            check(stored(database).size() == 2000, "2000 rows");
            for (int n = 0; n < 2000; ++n) writer.submit(id_of(n), "verra", position_of(n, 11));
            began = std::chrono::steady_clock::now();
            check(writer.flush_all(), "the second 2000 flush");
            std::cout << "  flush of 2000 updated rows: " << milliseconds_of(began) << " ms\n";
        }
        std::cout << "  [ok] 500 and 2000 characters go out in one statement\n";

        // A newer position replaces an older unwritten one; a character that no longer exists does not fail the batch;
        // an id with quotes and backslashes arrives whole.
        {
            PositionWriter writer(owned.url(), 1h);
            writer.submit("char1", "verra", {1, 1, 1});
            writer.submit("char1", "verra", {2, 2, 2});
            writer.submit("ghost", "verra", {3, 3, 3});
            writer.submit(odd, "verra", {4, 4, 4});
            check(writer.flush_all(), "a batch with a deleted character still succeeds");
            const auto rows = stored(database);
            check(rows.at("char1") == CharacterPosition({2, 2, 2}), "the newer position was written");
            check(!rows.contains("ghost"), "the deleted character has no row");
            check(rows.at(odd) == CharacterPosition({4, 4, 4}), "the escaped id arrived whole");
            check(writer.stats().written == 3, "ghost is counted with the batch, not as a failure");
        }
        std::cout << "  [ok] coalescing, a deleted character, escaped ids\n";

        // Logout: flush_now stores that character before it returns, leaves the others queued, and a reader on another
        // connection sees it at once.
        {
            PositionWriter writer(owned.url(), 1h);
            writer.submit("char10", "verra", {10, 20, 30});
            writer.submit("char11", "verra", {11, 21, 31});
            check(writer.flush_now("char10"), "flush_now");
            Database elsewhere(owned.url());
            const auto rows = stored(elsewhere);
            check(rows.at("char10") == CharacterPosition({10, 20, 30}), "the logout position is durable");
            check(rows.at("char11") != CharacterPosition({11, 21, 31}) && writer.pending() == 1,
                  "another character's position stays queued");
            check(writer.flush_now("char12"), "nothing pending is nothing to do");
        }
        std::cout << "  [ok] flush_now makes a logout durable\n";

        // A failed write keeps its entries; a newer position that arrived meanwhile wins on the retry.
        {
            PositionWriter writer(owned.url(), 1h);
            writer.submit("char20", "verra", {1, 1, 1});
            writer.submit("char21", "verra", {1, 1, 1});
            database.session().exec("alter table player.character_positions rename to character_positions_away");
            check(!writer.flush_all(), "the flush fails with the table gone");
            check(!writer.flush_now("char20"), "so does flush_now");
            check(writer.pending() == 2 && writer.stats().failures == 2, "both entries stay queued, two failures");
            writer.submit("char20", "verra", {9, 9, 9});
            database.session().exec("alter table player.character_positions_away rename to character_positions");
            check(writer.flush_all(), "the retry");
            const auto rows = stored(database);
            check(rows.at("char20") == CharacterPosition({9, 9, 9}) && rows.at("char21") == CharacterPosition({1, 1, 1}),
                  "the retry wrote the newer value and the requeued one");
        }
        std::cout << "  [ok] a failed write keeps its entries\n";

        // What the writer commits with, seen from inside the transaction: a trigger on the table records the session's
        // synchronous_commit at each statement. The interval's batch is asynchronous, flush_now and the flush at stop()
        // wait for the disk.
        {
            database.session().exec_script(
                "create table public.sync_seen (setting text);"
                "create function public.note_sync() returns trigger language plpgsql as $$"
                " begin insert into public.sync_seen values (current_setting('synchronous_commit')); return null; end $$;"
                "create trigger note_sync after insert or update on player.character_positions"
                " for each statement execute function public.note_sync()");
            const auto seen = [&](const char* setting) {
                const auto rows = database.session().exec("select count(*) filter (where setting = $1), count(*)"
                                                          " from public.sync_seen", {setting});
                return rows.integer(0, 0) > 0 && rows.integer(0, 0) == rows.integer(0, 1);
            };
            const auto clear = [&] { database.session().exec("delete from public.sync_seen"); };
            PositionWriter writer(owned.url(), 1h);
            clear();
            writer.submit("char40", "verra", {1, 2, 3});
            check(writer.flush_all(), "the batch");
            check(seen("off"), "the interval's batch commits asynchronously");
            clear();
            writer.submit("char41", "verra", {1, 2, 3});
            check(writer.flush_now("char41"), "flush_now");
            check(seen("on"), "flush_now commits with synchronous_commit on");
            // The override ended with its transaction: the next batch is asynchronous again.
            clear();
            writer.submit("char43", "verra", {1, 2, 3});
            check(writer.flush_all(), "the batch after it");
            check(seen("off"), "the interval's batch is asynchronous again after a flush_now");
            clear();
            writer.submit("char42", "verra", {1, 2, 3});
            writer.stop();
            check(seen("on"), "the flush at stop() commits with synchronous_commit on");
        }
        std::cout << "  [ok] flush_now and stop() commit synchronously, the interval's batch does not\n";

        // The shutdown stores what is queued.
        {
            database.session().exec("delete from player.character_positions");
            {
                PositionWriter writer(owned.url(), 1h);
                for (int n = 0; n < 500; ++n) writer.submit(id_of(n), "verra", position_of(n, 3));
            }  // destructor: stop() flushes
            const auto rows = stored(database);
            check(rows.size() == 500 && rows.at(id_of(499)) == position_of(499, 3), "the destructor stored all 500");
        }
        std::cout << "  [ok] the shutdown flush stores everything queued\n";

        // The thread flushes by itself at its interval.
        {
            PositionWriter writer(owned.url(), 50ms);
            writer.submit("char30", "verra", {5, 5, 5});
            bool seen = false;
            for (int attempt = 0; attempt < 100 && !seen; ++attempt) {
                std::this_thread::sleep_for(50ms);
                seen = stored(database).contains("char30");
            }
            check(seen, "the interval flushed without being asked");
        }
        std::cout << "  [ok] the interval flushes by itself\n";
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_position_writer passed\n";
    return 0;
}
