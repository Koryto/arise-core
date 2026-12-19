#ifdef NDEBUG
#undef NDEBUG
#endif
// NodeMaintenanceStore (features/nodes/storage/node_maintenance_store.h, migration 205, docs/settlement-building-boons.md "Maintenance")
// against a real database: a bill is paid line by line out of the treasury and the stockpile, all or nothing per line; the copper leaves as
// ONE ledger row of reason node_maintenance; the same node and instant a second time -- a restart, a second session -- gets its recorded lines
// back and loses nothing more; two sessions racing for it book one charge; a line the treasury or the stockpile cannot cover is recorded as
// missed and takes nothing, and the treasury never goes below 0; maintenance_latest says how each node's last instant went.
//
// Skipped without AOC_DATABASE_URL, like every Postgres test; runs in a database of its own (pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/nodes/storage/node_maintenance_store.h"
#include "storage/postgres/money_tag.h"
#include "storage/postgres/schema.h"

#include <atomic>
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace aoc::storage::pg;
using aoc::world::MaintenanceLine;

namespace {

constexpr int64_t kNode = 0x5429e82cbafb002bLL;   // Kal Torhum
constexpr int64_t kOther = 0x5429e89c7dcf02c6LL;  // Befallen Forge
constexpr int64_t kIron = 0x5429e4345e5500feLL, kWood = 0x5429e4345e4300fbLL, kScrap = 0x5429e4345f04011cLL;
constexpr int64_t kDue = 1796886249, kNextDue = 1796886249 + 604800;  // Thu 2026-12-10 07:04:09 UTC and a week on

int64_t scalar(Database& database, const std::string& statement) { return database.session().exec(statement).integer(0, 0); }

int64_t treasury(Database& database, int64_t node) {
    return scalar(database, "select coalesce((select copper from node.node_inventories where node_guid = " + std::to_string(node) + "), 0)");
}

int64_t stock(Database& database, int64_t node, int64_t item) {
    return scalar(database, "select coalesce((select quantity from node.node_inventory_items where node_guid = " + std::to_string(node) +
                                " and item = " + std::to_string(item) + "), 0)");
}

int64_t node_rows(Database& database, int64_t node) {
    return scalar(database, "select count(*) from economy.money_ledger where holder_kind = 'node' and holder = '" + std::to_string(node) +
                                "' and reason = 'node_maintenance'");
}

// The node's treasury set to `copper` and its stock to the given items, through the functions the server uses.
void set_node(Database& database, int64_t node, int64_t copper, const std::vector<std::pair<int64_t, int32_t>>& items) {
    auto session = database.session();
    const auto held = treasury(database, node);
    if (copper != held)
        session.exec("select node.adjust_copper($1::numeric, $2::bigint, 'mayor_commission', 'system', null, null)", {std::to_string(node), std::to_string(copper - held)});
    else
        session.exec("select node.adjust_copper($1::numeric, 0::bigint, null::text, null::text, null::text, null::text)", {std::to_string(node)});
    std::string ids = "{", quantities = "{";
    for (const auto& [item, quantity] : items) {
        ids += (ids.size() > 1 ? "," : "") + std::to_string(item);
        quantities += (quantities.size() > 1 ? "," : "") + std::to_string(quantity);
    }
    session.exec("select node.node_stock_replace($1::numeric, $2::numeric[], $3::integer[])", {std::to_string(node), ids + "}", quantities + "}"});
}

MaintenanceLine line(int64_t plot, int64_t copper, std::map<int64_t, int32_t> items) { return {plot, 0x5429e400d4ed000dULL, copper, std::move(items)}; }

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_node_maintenance_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    const aoc::test::OwnDatabase schema(url, "aoc_test_node_maintenance_store");
    Database database(schema.url());
    assert(apply_schema(database) >= 205);
    NodeMaintenanceStore store(database);

    assert(store.latest().empty());

    {   // Two lines in plot order, both covered: the copper leaves as one ledger row, the items from the stock, an emptied item is gone.
        set_node(database, kNode, 200000, {{kIron, 150}, {kWood, 60}, {kScrap, 9}});
        const auto charge = store.charge(kNode, kDue, {line(1, 60000, {{kIron, 60}, {kWood, 60}}), line(2, 120000, {{kIron, 30}})});
        assert(charge.lines.size() == 2 && charge.lines[0].plot == 1 && charge.lines[0].paid && charge.lines[1].plot == 2 && charge.lines[1].paid);
        assert(charge.lines[0].copper == 60000 && charge.lines[1].copper == 120000 && charge.lines[0].building == 0x5429e400d4ed000dULL);
        assert(charge.treasury == 20000 && treasury(database, kNode) == 20000);
        assert(charge.stock == (std::map<int64_t, int32_t>{{kIron, 60}, {kScrap, 9}}));
        assert(stock(database, kNode, kIron) == 60 && stock(database, kNode, kWood) == 0 && stock(database, kNode, kScrap) == 9);
        assert(node_rows(database, kNode) == 1);
        assert(scalar(database, "select delta from economy.money_ledger where reason = 'node_maintenance'") == -180000);
        assert(scalar(database, "select balance_after from economy.money_ledger where reason = 'node_maintenance'") == 20000);
        std::cout << "  [ok] a bill is paid in plot order, the copper as one 'node_maintenance' ledger row, the items from the stock\n";
    }
    {   // The same instant again: the recorded lines come back, nothing more leaves.
        auto changed = line(1, 60000, {{kIron, 60}});
        changed.building = 0x1234;  // the plot has been rebuilt since: the recorded building comes back, not this one
        const auto again = store.charge(kNode, kDue, {changed, line(2, 120000, {}), line(3, 1, {})});
        assert(again.lines[0].building == 0x5429e400d4ed000dULL);
        assert(again.lines.size() == 2 && again.lines[0].paid && again.lines[1].paid);
        assert(again.treasury == 20000 && again.stock.at(kIron) == 60);
        assert(treasury(database, kNode) == 20000 && stock(database, kNode, kIron) == 60 && node_rows(database, kNode) == 1);
        assert(scalar(database, "select count(*) from node.maintenance_charges") == 2);
        std::cout << "  [ok] the same node and instant again returns the recorded lines and charges nothing\n";
    }
    {   // The next instant: the first line fits, the second does not (copper), the third does not (items); the treasury and the stock of the missed ones stay.
        const auto charge = store.charge(kNode, kNextDue, {line(1, 15000, {{kIron, 10}}), line(2, 20000, {}), line(3, 1000, {{kScrap, 10}}), line(4, 5000, {{kScrap, 9}})});
        assert(charge.lines.size() == 4 && charge.lines[0].paid && !charge.lines[1].paid && !charge.lines[2].paid && charge.lines[3].paid);
        assert(charge.treasury == 0 && treasury(database, kNode) == 0);
        assert(stock(database, kNode, kIron) == 50 && stock(database, kNode, kScrap) == 0);
        assert(node_rows(database, kNode) == 2 && scalar(database, "select delta from economy.money_ledger where reason = 'node_maintenance' order by id desc limit 1") == -20000);
        std::cout << "  [ok] a line the treasury or the stock cannot cover is recorded as missed and takes nothing; materials only with the copper\n";
    }
    {   // Nothing left: every line missed, no ledger row, the balance stays 0.
        const auto charge = store.charge(kNode, kNextDue + 604800, {line(1, 60000, {{kIron, 10}}), line(2, 0, {{kIron, 5}})});
        assert(charge.lines.size() == 2 && !charge.lines[0].paid && charge.lines[1].paid);  // a line of no copper only needs its items
        assert(charge.treasury == 0 && stock(database, kNode, kIron) == 45 && node_rows(database, kNode) == 2);
        assert(scalar(database, "select count(*) from node.maintenance_charges where paid") == 2 + 2 + 1);
        std::cout << "  [ok] a short treasury never goes below 0; a line of no copper is paid out of the stock alone\n";
    }
    {   // maintenance_latest: per node the last instant, the copper of its paid and missed lines, and how many buildings missed.
        set_node(database, kOther, 100000, {{kIron, 10}});
        store.charge(kOther, kDue, {line(7, 60000, {{kIron, 60}}), line(8, 30000, {})});
        const auto latest = store.latest();
        assert(latest.size() == 2);
        assert(latest.at(kNode).due == kNextDue + 604800 && latest.at(kNode).copper_paid == 0 && latest.at(kNode).copper_missed == 60000 && latest.at(kNode).missed == 1);
        assert(latest.at(kOther).due == kDue && latest.at(kOther).copper_paid == 30000 && latest.at(kOther).copper_missed == 60000 && latest.at(kOther).missed == 1);
        std::cout << "  [ok] maintenance_latest: each node's last instant, its paid and missed copper and its missed buildings\n";
    }
    {   // A bill the function refuses writes nothing.
        auto refused = [&](const std::string& bill) {
            try {
                database.session().exec("select * from node.maintenance_charge($1::numeric, 1::bigint, $2::jsonb)", {std::to_string(kOther), bill});
            } catch (const DatabaseError& error) {
                return error.sqlstate() == "22023";
            }
            return false;
        };
        assert(refused("[]") && refused("{}") && refused("[1]") && refused(R"([{"plot": 1, "building": 2}])") &&
               refused(R"([{"plot": 1, "building": 2, "copper": -5, "items": {}}])") && refused(R"([{"plot": 1, "building": 2, "copper": 5, "items": {"7": 0}}])"));
        assert(scalar(database, "select count(*) from node.maintenance_charges where due_at = 1") == 0 && treasury(database, kOther) == 70000);
        try {
            store.charge(kOther, 1, {});
            assert(false);
        } catch (const std::invalid_argument&) {
        }
        std::cout << "  [ok] a malformed bill is refused (22023) and writes nothing\n";
    }
    {   // Two sessions racing for one node and instant: one charge, one ledger row, the same answer for both.
        constexpr int64_t kRace = 0x5429e82cbafb0099LL;
        for (int round = 0; round < 3; ++round) {
            const int64_t due = kDue + 86400 * (round + 1);
            set_node(database, kRace, 100000, {{kIron, 100}});
            const auto before = node_rows(database, kRace);
            std::atomic<int> start{0};
            std::vector<aoc::world::MaintenanceCharge> answers(4);
            std::vector<std::thread> threads;
            for (int t = 0; t < 4; ++t)
                threads.emplace_back([&, t] {
                    start.fetch_add(1);
                    while (start.load() < 4) std::this_thread::yield();
                    answers[static_cast<size_t>(t)] = store.charge(kRace, due, {line(1, 60000, {{kIron, 60}}), line(2, 60000, {{kIron, 60}})});
                });
            for (auto& thread : threads) thread.join();
            // 100000 copper and 100 iron cover one of the two lines (60000 and 60), once.
            for (const auto& answer : answers) {
                assert(answer.lines.size() == 2 && answer.lines[0].paid && !answer.lines[1].paid);
                assert(answer.treasury == 40000 && answer.stock.at(kIron) == 40);
            }
            assert(treasury(database, kRace) == 40000 && stock(database, kRace, kIron) == 40);
            assert(node_rows(database, kRace) == before + 1);
        }
        std::cout << "  [ok] four racing sessions book one charge, one ledger row, and all see the same lines\n";
    }
    {   // A node with no treasury row yet: the charge makes it (every line missed).
        constexpr int64_t kNew = 0x5429e82cbafb00aaLL;
        const auto charge = store.charge(kNew, kDue, {line(1, 60000, {{kIron, 60}})});
        assert(charge.lines.size() == 1 && !charge.lines[0].paid && charge.treasury == 0 && charge.stock.empty());
        assert(treasury(database, kNew) == 0);
        std::cout << "  [ok] a node with no treasury yet misses every line and keeps 0\n";
    }
    std::cout << "test_node_maintenance_store: ok\n";
    return 0;
}
