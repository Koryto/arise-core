// Which migrations a database still needs (storage/postgres/migration_plan.h).
//
// A migration runs whenever its number is missing from schema_version, not
// only above the newest one applied, so branches whose numbers interleave --
// the Emberspring 9 and 10 against the unmerged item ledger's 6 and 7 and
// gathering's 8 -- land in whatever order they merge. A database holding a
// number this build does not know is refused, as before.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "storage/postgres/migration_plan.h"

#include <cassert>
#include <iostream>
#include <set>
#include <vector>

using aoc::storage::pg::plan_migrations;

int main() {
    const std::vector<int> today{1, 2, 3, 4, 5, 9, 10};

    // A fresh database runs everything, in order.
    {
        const auto plan = plan_migrations({}, today);
        assert((plan.to_run == std::vector<int>{1, 2, 3, 4, 5, 9, 10}));
        assert(plan.unknown.empty());
    }

    // The shared dev database, at 5 today, gets the two Emberspring tables.
    {
        const auto plan = plan_migrations({1, 2, 3, 4, 5}, today);
        assert((plan.to_run == std::vector<int>{9, 10}));
        assert(plan.unknown.empty());
    }

    // Up to date: nothing runs.
    {
        const auto plan = plan_migrations({1, 2, 3, 4, 5, 9, 10}, today);
        assert(plan.to_run.empty());
        assert(plan.unknown.empty());
    }

    // A later build that also carries the item ledger (6, 7) and gathering
    // (8), against a database that already ran 9 and 10: all three still run.
    // Under "above the newest applied" they were skipped for good.
    {
        const std::vector<int> later{1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
        const auto plan = plan_migrations({1, 2, 3, 4, 5, 9, 10}, later);
        assert((plan.to_run == std::vector<int>{6, 7, 8}));
        assert(plan.unknown.empty());
    }

    // A database written by a newer build (11), or by the pre-renumbering
    // Emberspring build (6 and 7 meant the Emberspring tables there): refused,
    // not written over.
    {
        const auto newer = plan_migrations({1, 2, 3, 4, 5, 9, 10, 11}, today);
        assert((newer.unknown == std::vector<int>{11}));
        const auto old_numbers = plan_migrations({1, 2, 3, 4, 5, 6, 7}, today);
        assert((old_numbers.unknown == std::vector<int>{6, 7}));
    }

    // The crate trade's wallet and crate origin are 40 (schema.h), clear of
    // develop's sequential 11, 12, 13. A database at 10 runs 40 alone; one
    // that ran it and then meets develop's next migrations runs those too --
    // had the trade taken 12, develop's own 12 would count as applied there.
    {
        const std::vector<int> trading{1, 2, 3, 4, 5, 9, 10, 40};
        const auto first = plan_migrations({1, 2, 3, 4, 5, 9, 10}, trading);
        assert((first.to_run == std::vector<int>{40}) && first.unknown.empty());
        const std::vector<int> merged{1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 40};
        const auto later = plan_migrations({1, 2, 3, 4, 5, 9, 10, 40}, merged);
        assert((later.to_run == std::vector<int>{8, 11, 12, 13}) && later.unknown.empty());
        // And a build without it refuses a database that ran it, as it
        // refuses any number it does not know.
        const auto without = plan_migrations({1, 2, 3, 4, 5, 9, 10, 40}, today);
        assert((without.unknown == std::vector<int>{40}));
    }

    // A crate mule's cargo is 41. A database that ran 40 (M2 on the live
    // database) runs 41 alone; one at 10 runs both; develop's numbers still
    // run after it; and the M2 build, which knows 40 alone, refuses a
    // database that ran 41.
    {
        const std::vector<int> trading{1, 2, 3, 4, 5, 9, 10, 40, 41};
        const auto after_m2 = plan_migrations({1, 2, 3, 4, 5, 9, 10, 40}, trading);
        assert((after_m2.to_run == std::vector<int>{41}) && after_m2.unknown.empty());
        const auto fresh = plan_migrations({1, 2, 3, 4, 5, 9, 10}, trading);
        assert((fresh.to_run == std::vector<int>{40, 41}) && fresh.unknown.empty());
        const std::vector<int> merged{1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 40, 41};
        const auto later = plan_migrations({1, 2, 3, 4, 5, 9, 10, 40, 41}, merged);
        assert((later.to_run == std::vector<int>{8, 11, 12, 13}) && later.unknown.empty());
        const std::vector<int> m2{1, 2, 3, 4, 5, 9, 10, 40};
        const auto m2_build = plan_migrations({1, 2, 3, 4, 5, 9, 10, 40, 41}, m2);
        assert((m2_build.unknown == std::vector<int>{41}));
    }

    // A node's crate turn-ins are 42. A database that ran 40 and 41 (M3)
    // runs 42 alone; one at 10 runs all three; develop's numbers still run
    // after them; and the M3 build refuses a database that ran 42.
    {
        const std::vector<int> trading{1, 2, 3, 4, 5, 9, 10, 40, 41, 42};
        const auto after_m3 = plan_migrations({1, 2, 3, 4, 5, 9, 10, 40, 41}, trading);
        assert((after_m3.to_run == std::vector<int>{42}) && after_m3.unknown.empty());
        const auto fresh = plan_migrations({1, 2, 3, 4, 5, 9, 10}, trading);
        assert((fresh.to_run == std::vector<int>{40, 41, 42}) && fresh.unknown.empty());
        const std::vector<int> merged{1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 40, 41, 42};
        const auto later = plan_migrations({1, 2, 3, 4, 5, 9, 10, 40, 41, 42}, merged);
        assert((later.to_run == std::vector<int>{8, 11, 12, 13}) && later.unknown.empty());
        const std::vector<int> m3{1, 2, 3, 4, 5, 9, 10, 40, 41};
        const auto m3_build = plan_migrations({1, 2, 3, 4, 5, 9, 10, 40, 41, 42}, m3);
        assert((m3_build.unknown == std::vector<int>{42}));
    }

    // Processing jobs are 43 (docs/crafting.md C3), beside the crate trade's
    // three. A database that ran the trade's 40-42 (the live one) runs 43
    // alone; one at 10 runs all four; develop's numbers still run after them;
    // the crate trade's build refuses a database that ran 43.
    {
        const std::vector<int> crafting{1, 2, 3, 4, 5, 9, 10, 40, 41, 42, 43};
        const auto after_trade = plan_migrations({1, 2, 3, 4, 5, 9, 10, 40, 41, 42}, crafting);
        assert((after_trade.to_run == std::vector<int>{43}) && after_trade.unknown.empty());
        const auto fresh = plan_migrations({1, 2, 3, 4, 5, 9, 10}, crafting);
        assert((fresh.to_run == std::vector<int>{40, 41, 42, 43}) && fresh.unknown.empty());
        const std::vector<int> merged{1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 40, 41, 42, 43};
        const auto later = plan_migrations({1, 2, 3, 4, 5, 9, 10, 40, 41, 42, 43}, merged);
        assert((later.to_run == std::vector<int>{8, 11, 12, 13}) && later.unknown.empty());
        const std::vector<int> trade{1, 2, 3, 4, 5, 9, 10, 40, 41, 42};
        const auto trade_build = plan_migrations({1, 2, 3, 4, 5, 9, 10, 40, 41, 42, 43}, trade);
        assert((trade_build.unknown == std::vector<int>{43}));
    }

    // Commissions are 44 (docs/crafting.md C5), after processing's 43. A
    // database that ran 40-43 (a C3/C4 test server) runs 44 alone; the crate
    // trade's live one runs 43 and 44; one at 10 runs all five; develop's
    // numbers still run after them; the C4 build refuses a database that ran
    // 44.
    {
        const std::vector<int> commissions{1, 2, 3, 4, 5, 9, 10, 40, 41, 42, 43, 44};
        const auto after_c4 = plan_migrations({1, 2, 3, 4, 5, 9, 10, 40, 41, 42, 43}, commissions);
        assert((after_c4.to_run == std::vector<int>{44}) && after_c4.unknown.empty());
        const auto after_trade = plan_migrations({1, 2, 3, 4, 5, 9, 10, 40, 41, 42}, commissions);
        assert((after_trade.to_run == std::vector<int>{43, 44}) && after_trade.unknown.empty());
        const auto fresh = plan_migrations({1, 2, 3, 4, 5, 9, 10}, commissions);
        assert((fresh.to_run == std::vector<int>{40, 41, 42, 43, 44}) && fresh.unknown.empty());
        const std::vector<int> merged{1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 40, 41, 42, 43, 44};
        const auto later = plan_migrations({1, 2, 3, 4, 5, 9, 10, 40, 41, 42, 43, 44}, merged);
        assert((later.to_run == std::vector<int>{8, 11, 12, 13}) && later.unknown.empty());
        const std::vector<int> c4{1, 2, 3, 4, 5, 9, 10, 40, 41, 42, 43};
        const auto c4_build = plan_migrations({1, 2, 3, 4, 5, 9, 10, 40, 41, 42, 43, 44}, c4);
        assert((c4_build.unknown == std::vector<int>{44}));
    }

    // The develop sync (2026-10-01): origin/develop's 1-5 and 8-21 and
    // playtest's 40-45 in one list, then 46, which copies 40's wallet rows
    // into develop's character_currencies (16) and moves 43-45's stored
    // times onto develop's clock (19 moved develop's own). 40-45 keep their
    // numbers -- the live schema_version holds them -- and 46 is above all
    // of them, so it runs after the tables it reads and writes exist.
    {
        std::vector<int> develop{1, 2, 3, 4, 5};
        for (int version = 8; version <= 21; ++version) develop.push_back(version);
        const std::vector<int> playtest{1, 2, 3, 4, 5, 9, 10, 40, 41, 42, 43, 44, 45};
        std::vector<int> merged = develop;
        for (int version = 40; version <= 46; ++version) merged.push_back(version);
        std::vector<int> develop_and_46;  // what the live database still needs
        for (int version : develop)
            if (version == 8 || version >= 11) develop_and_46.push_back(version);
        develop_and_46.push_back(46);

        // The live database (playtest's) runs develop's 8 and 11-21, then 46
        // last, in one start: 16 (character_currencies) and 19 (the clock)
        // before the 46 that relies on them.
        const std::set<int> live(playtest.begin(), playtest.end());
        const auto first = plan_migrations(live, merged);
        assert(first.to_run == develop_and_46 && first.unknown.empty());
        assert(first.to_run.back() == 46);

        // A database develop's build made (1-5, 8-21) runs playtest's 40-45,
        // then 46: character_wallet exists, empty, before 46 copies from it.
        const auto from_develop = plan_migrations(std::set<int>(develop.begin(), develop.end()), merged);
        assert((from_develop.to_run == std::vector<int>{40, 41, 42, 43, 44, 45, 46}) &&
               from_develop.unknown.empty());

        // A fresh database runs everything, in the list's order.
        const auto fresh = plan_migrations({}, merged);
        assert(fresh.to_run == merged && fresh.unknown.empty());

        // Once migrated, nothing runs again: 46 copies the wallet once.
        const std::set<int> migrated(merged.begin(), merged.end());
        const auto again = plan_migrations(migrated, merged);
        assert(again.to_run.empty() && again.unknown.empty());

        // It is a one-way door: playtest's build refuses the migrated
        // database for develop's numbers and 46, and develop's build refuses
        // it for playtest's 40-45 and 46.
        const auto old_playtest = plan_migrations(migrated, playtest);
        assert(old_playtest.unknown == develop_and_46);
        const auto old_develop = plan_migrations(migrated, develop);
        assert((old_develop.unknown == std::vector<int>{40, 41, 42, 43, 44, 45, 46}));

        // A build of the merge that lacked 46 would refuse a database that
        // ran it, not quietly skip the copy.
        const std::vector<int> without_46(merged.begin(), merged.end() - 1);
        const auto missing = plan_migrations(migrated, without_46);
        assert((missing.unknown == std::vector<int>{46}));
    }

    // Module-namespaced migrations (migration 229 / plan_module_migrations):
    // core always precedes non-core modules; two modules can independently use
    // version 1, 2, ... without colliding with each other or with core.
    {
        using aoc::storage::pg::MigrationKey;
        using aoc::storage::pg::plan_module_migrations;

        const std::vector<MigrationKey> known{
            {"core", 1}, {"core", 229},
            {"anticheat", 1}, {"anticheat", 2},
            {"shop", 1},
        };

        // Fresh DB runs core first, then non-core modules alphabetically by version.
        const auto fresh = plan_module_migrations({}, known);
        assert(fresh.unknown.empty());
        assert((fresh.to_run == std::vector<MigrationKey>{
            {"core", 1}, {"core", 229}, {"anticheat", 1}, {"anticheat", 2}, {"shop", 1}}));

        // Pre-229 DB already has core:1; gets core:229 first, then module namespaces.
        const auto upgraded = plan_module_migrations({{"core", 1}}, known);
        assert(upgraded.unknown.empty());
        assert((upgraded.to_run == std::vector<MigrationKey>{
            {"core", 229}, {"anticheat", 1}, {"anticheat", 2}, {"shop", 1}}));

        // Adding a new shop:2 migration runs only shop:2 and leaves core/anticheat alone.
        auto with_shop2 = known;
        with_shop2.push_back({"shop", 2});
        const std::set<MigrationKey> at_known(known.begin(), known.end());
        const auto next_shop = plan_module_migrations(at_known, with_shop2);
        assert((next_shop.to_run == std::vector<MigrationKey>{{"shop", 2}}) && next_shop.unknown.empty());

        // A build without shop:2 refuses a database that applied shop:2.
        auto applied_with_shop2 = at_known;
        applied_with_shop2.insert({"shop", 2});
        const auto refused = plan_module_migrations(applied_with_shop2, known);
        assert((refused.unknown == std::vector<MigrationKey>{{"shop", 2}}) && refused.to_run.empty());
    }

    std::cout << "test_schema_migrations: ok\n";
}
