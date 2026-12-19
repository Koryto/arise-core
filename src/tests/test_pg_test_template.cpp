// Verifies OwnDatabase's pre-migrated template cloning (tests/pg_test_schema.h):
// - Default Mode::Migrated builds a content-addressed template once and clones ready-to-use databases from it,
//   preserving database-level search_path and keeping clones isolated from one another.
// - Mode::Empty clones directly from template0 with no schema_version table yet.
// - Concurrent clones from multiple threads serialize cleanly without SQLSTATE 55006 failures.
#include "storage/postgres/connection.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"

#include <atomic>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

void check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_pg_test_template: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }

    try {
        const int latest = aoc::storage::pg::core_migrations().back().version;

        // 1. Mode::Empty gives an unmigrated database from template0.
        {
            const aoc::test::OwnDatabase empty(url, "aoc_test_pg_tpl_empty", aoc::test::OwnDatabase::Mode::Empty);
            check(empty.template_name().empty(), "Mode::Empty must not record a migrated template name");
            aoc::storage::pg::Database db(empty.url());
            auto s = db.session();
            check(!s.exec("select to_regclass('schema_version') is not null").boolean(0, 0),
                  "Mode::Empty database must not have schema_version yet");
        }

        // 2. Two default Mode::Migrated databases share the same template, start at latest schema version with
        //    search_path intact, and are isolated from each other.
        {
            const aoc::test::OwnDatabase first(url, "aoc_test_pg_tpl_one");
            const aoc::test::OwnDatabase second(url, "aoc_test_pg_tpl_two");
            check(!first.template_name().empty() && first.template_name() == second.template_name(),
                  "migrated OwnDatabase clones must share one content-addressed template");

            aoc::storage::pg::Database db1(first.url());
            aoc::storage::pg::Database db2(second.url());
            check(aoc::storage::pg::apply_schema(db1) == latest, "first clone did not stand at latest schema version");
            check(aoc::storage::pg::apply_schema(db2) == latest, "second clone did not stand at latest schema version");

            auto s1 = db1.session();
            auto s2 = db2.session();
            check(s1.exec("select current_setting('search_path')").text(0, 0).find("player") != std::string::npos,
                  "cloned database lost database-level search_path");
            s1.exec("insert into world.live_rates (key, factor, min_factor, max_factor, description, updated_by) "
                    "values ('tpl_probe', 2.0, 0.5, 5.0, 'template isolation probe', 'test')");
            check(s2.exec("select count(*) from world.live_rates where key = 'tpl_probe'").integer(0, 0) == 0,
                  "writes in one cloned database leaked into another");
        }

        // 3. Concurrent clones across 4 threads never collide on CREATE DATABASE ... TEMPLATE (SQLSTATE 55006).
        {
            std::atomic<int> failures{0};
            std::vector<std::thread> threads;
            for (int i = 0; i < 4; ++i) {
                threads.emplace_back([&, i] {
                    try {
                        const aoc::test::OwnDatabase clone(url, "aoc_test_pg_tpl_t" + std::to_string(i));
                        aoc::storage::pg::Database db(clone.url());
                        if (aoc::storage::pg::apply_schema(db) != latest) ++failures;
                    } catch (const std::exception& e) {
                        std::cerr << "thread " << i << " failed: " << e.what() << "\n";
                        ++failures;
                    }
                });
            }
            for (auto& t : threads) t.join();
            check(failures.load() == 0, "concurrent OwnDatabase clones failed");
        }

        std::cout << "test_pg_test_template: ok (latest=" << latest << ")\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "test_pg_test_template: FAIL: " << e.what() << "\n";
        return 1;
    }
}
