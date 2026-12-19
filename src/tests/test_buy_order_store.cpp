#ifdef NDEBUG
#undef NDEBUG
#endif
// BuyOrderStore (features/nodes/storage/buy_order_store.h, migration 62, docs/buy-orders.md "Storage") against a real database: an
// order round-trips; a fulfilment raises the order, the player's contribution and the node's stock together and is refused
// -- leaving every one of them as it was -- when the order is gone, would be over-filled or the player is over its limit; a window
// that ran out starts again; sweep removes what is over; and eight racing turn-ins of one order never pass what was requested.
//
// Skipped without AOC_DATABASE_URL, like every Postgres test; runs in a database of its own (pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/nodes/storage/buy_order_store.h"
#include "features/plots/storage/node_plot_store.h"
#include "storage/postgres/money_tag.h"
#include "storage/postgres/schema.h"

#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <thread>
#include <tuple>
#include <vector>

using namespace aoc::storage::pg;
using aoc::world::BuyOrder;

namespace {

const std::string kMayor = "00000000000000000000000000000b01", kAnna = "00000000000000000000000000000b02",
                  kBert = "00000000000000000000000000000b03", kCara = "00000000000000000000000000000b04";
constexpr int64_t kNode = 0x5429e82cbafb002bLL, kOtherNode = 0x62d024b45678LL;
constexpr uint64_t kItem = 0x5429e4345f15011fULL;  // Commodity_Spirits_T1's item
constexpr int64_t kNow = 1770000000;

std::string id_of(unsigned n) {
    char text[33];
    std::snprintf(text, sizeof(text), "%032x", n);
    return text;
}

BuyOrder order(unsigned n, int32_t requested = 100, int32_t limit = 40, int64_t expires = kNow + 8 * 86400) {
    BuyOrder out;
    out.id = id_of(n);
    out.node = kNode;
    out.commodity = kItem;
    out.recipe = 0x5429e436d0000015ULL;
    out.reward = 0x5429e436d1c2001aULL;
    out.materials = {{0x5429e53baaca0089ULL, 10}, {0x5429e421cfce000eULL, 10}};
    out.requested = requested;
    out.limit = limit;
    out.reward_quantity = 10;
    out.cost = 36666;
    out.created_by = kMayor;
    out.created_at = kNow;
    out.expires_at = expires;
    return out;
}

BuyOrderFulfilment fulfilment(const std::string& id, const std::string& who, int32_t units, int64_t now = kNow + 60,
                              int64_t node = kNode) {
    return {id, who, node, kItem, units, 40, now};
}

// One fulfilment on a transaction of its own, as the turn-in's companion runs it.
BuyOrderFulfilled attempt(Database& database, const BuyOrderFulfilment& f) {
    auto session = database.session();
    Transaction transaction(session);
    const auto done = BuyOrderStore::fulfil(session, f);
    transaction.commit();
    return done;
}

bool refused(Database& database, const BuyOrderFulfilment& f, BuyOrderRefused::Reason reason) {
    try {
        attempt(database, f);
    } catch (const BuyOrderRefused& error) {
        return error.reason() == reason;
    }
    return false;
}

int64_t scalar(Database& database, const std::string& sql) { return database.session().exec(sql).integer(0, 0); }

int64_t filled(Database& database, unsigned n) {
    return scalar(database, "select filled from node.buy_orders where id = '" + id_of(n) + "'");
}
int64_t stock(Database& database, int64_t node = kNode) {
    return database.session().exec("select coalesce(sum(quantity), 0) from node.node_inventory_items where node_guid = " +
                                   std::to_string(static_cast<uint64_t>(node))).integer(0, 0);
}
int64_t contributions(Database& database) { return scalar(database, "select count(*) from node.buy_order_contributions"); }

bool throws_with(const std::function<void()>& run, const char* sqlstate) {
    try {
        run();
    } catch (const DatabaseError& error) {
        return error.is(sqlstate);
    }
    return false;
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_buy_order_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    const aoc::test::OwnDatabase owned(url, "aoc_test_buy_order_store");
    Database database(owned.url());
    assert(apply_schema(database) >= 62);
    for (const auto* id : {&kMayor, &kAnna, &kBert, &kCara})
        database.session().exec("insert into player.characters (id, name, class_name, level) values ($1,$2,'Cleric',10)", {*id, "c" + id->substr(28)});
    BuyOrderStore store(database);

    // An order round-trips; a full 64-bit id and a list of materials survive.
    store.add(order(1));
    {
        const auto loaded = store.load_open(kNow);
        assert(loaded.orders.size() == 1 && loaded.contributions.empty());
        assert(loaded.orders[0] == order(1));
        assert(loaded.orders[0].materials[0].item == 0x5429e53baaca0089ULL);
    }
    // An expired order is not loaded (a filled one is: migration 192).
    store.add(order(2, 50, 40, kNow + 100));
    assert(store.load_open(kNow).orders.size() == 2 && store.load_open(kNow + 100).orders.size() == 1);
    assert(throws_with([&] { store.add(order(1)); }, "23505"));                            // the id is taken
    auto stranger = order(3);
    stranger.created_by = std::string(32, 'f');
    assert(throws_with([&] { store.add(stranger); }, "23503"));                            // no such mayor
    auto backwards = order(3);
    backwards.expires_at = backwards.created_at;
    assert(throws_with([&] { store.add(backwards); }, "23514"));                           // it must expire after it began
    auto empty = order(3, 0);
    assert(throws_with([&] { store.add(empty); }, "23514"));
    assert(store.load_open(kNow).orders.size() == 2);
    std::cout << "  [ok] an order round-trips; a taken id, a stranger mayor and an empty or backwards order are refused\n";

    // A fulfilment raises the order, the player's contribution and the node's stock together, and the stock is made on first use.
    assert(stock(database) == 0 && contributions(database) == 0);
    auto done = attempt(database, fulfilment(id_of(1), kAnna, 10));
    assert(done.filled == 10 && done.contributed == 10 && done.window_start == kNow + 60 && done.stock == 10);
    done = attempt(database, fulfilment(id_of(1), kAnna, 5, kNow + 120));
    assert(done.filled == 15 && done.contributed == 15 && done.window_start == kNow + 60 && done.stock == 15);
    done = attempt(database, fulfilment(id_of(1), kBert, 7, kNow + 130));
    assert(done.filled == 22 && done.contributed == 7 && done.stock == 22);
    assert(filled(database, 1) == 22 && stock(database) == 22 && contributions(database) == 2);
    {
        const auto loaded = store.load_open(kNow + 200);
        assert(loaded.orders[0].filled == 22);
        assert(loaded.contributions.at(id_of(1)).at(kAnna).units == 15 && loaded.contributions.at(id_of(1)).at(kAnna).window_start == kNow + 60);
        assert(loaded.contributions.at(id_of(1)).at(kBert).units == 7);
    }
    std::cout << "  [ok] a fulfilment raises the order, the contribution and the stock; contributions add up per player\n";

    // Each refusal says why and leaves all three as they were (the caller's transaction rolls back whole).
    const auto before = std::tuple(filled(database, 1), stock(database), contributions(database));
    const auto unchanged = [&] { return before == std::tuple(filled(database, 1), stock(database), contributions(database)); };
    assert(refused(database, fulfilment(id_of(99), kAnna, 1), BuyOrderRefused::Reason::Gone));            // no such order
    assert(refused(database, fulfilment(id_of(1), kAnna, 1, kNow + 60, kOtherNode), BuyOrderRefused::Reason::Gone));  // another node's
    assert(refused(database, fulfilment(id_of(2), kAnna, 1, kNow + 100), BuyOrderRefused::Reason::Gone));  // expired at kNow + 100
    assert(refused(database, fulfilment(id_of(1), kAnna, 79), BuyOrderRefused::Reason::Full));            // 22 + 79 > 100
    assert(unchanged());
    assert(refused(database, fulfilment(id_of(1), kAnna, 26), BuyOrderRefused::Reason::Limit));           // 15 + 26 > 40, the order has room
    assert(refused(database, fulfilment(id_of(1), kBert, 41), BuyOrderRefused::Reason::Limit));           // a first delivery over the limit
    assert(unchanged());
    bool invalid = false;  // no units is the caller's mistake, not the database's
    try { attempt(database, fulfilment(id_of(1), kAnna, 0)); } catch (const std::invalid_argument&) { invalid = true; }
    assert(invalid && unchanged());
    assert(throws_with([&] { attempt(database, fulfilment(id_of(1), std::string(32, 'e'), 1)); }, "23503"));  // no such character
    assert(unchanged());
    // The exact edges are allowed: up to the limit, up to what was requested.
    assert(attempt(database, fulfilment(id_of(1), kAnna, 25)).contributed == 40);
    assert(refused(database, fulfilment(id_of(1), kAnna, 1), BuyOrderRefused::Reason::Limit));
    std::cout << "  [ok] gone, full and limit refusals leave the order, the stock and the contributions untouched\n";

    // A window that has run out starts again with the next delivery.
    assert(refused(database, fulfilment(id_of(1), kAnna, 1, kNow + 86400 + 59), BuyOrderRefused::Reason::Limit));      // 1 s before it ends
    done = attempt(database, fulfilment(id_of(1), kAnna, 3, kNow + 86400 + 60));                                       // the window began at kNow + 60
    assert(done.contributed == 3 && done.window_start == kNow + 86400 + 60 && done.filled == 22 + 25 + 3);
    std::cout << "  [ok] a contribution window of a day: the limit holds inside it and starts again after it\n";

    // Migration 192: only an expired order is swept, with its contributions. A filled one stays until it expires, and load_open still returns
    // it: BuyOrders derives the cooldown of its materials from the row (docs/buy-orders.md "Cooldowns").
    {
        auto session = database.session();
        NodePlotStore::credit_copper(session, kNode, 1000, {MoneyReason::GmNodeGold, PartyKind::System, {}, kMayor});
    }
    auto reserved_full = order(4, 10, 40, kNow + 500);
    reserved_full.reserved = 700;  // its reserve is spent on the 10 units it got: sweeping it gives nothing back
    assert(store.add(reserved_full) == std::optional<int64_t>(300));
    attempt(database, fulfilment(id_of(4), kBert, 10));                                   // complete
    assert(filled(database, 4) == 10 && refused(database, fulfilment(id_of(4), kBert, 1), BuyOrderRefused::Reason::Full));
    const auto swept = store.sweep(kNow + 100).ids;                                       // 2 has expired at kNow + 100, 4 is complete and stays
    assert(swept.size() == 1 && swept[0] == id_of(2));
    {
        const auto loaded = store.load_open(kNow + 100);
        assert(loaded.orders.size() == 2 && loaded.orders[0].id == id_of(1) && loaded.orders[1].id == id_of(4) && loaded.orders[1].filled == 10);
    }
    assert(scalar(database, "select count(*) from node.buy_order_contributions where order_id = '" + id_of(4) + "'") == 1);
    assert(store.sweep(kNow + 100).ids.empty());
    assert(store.sweep(kNow + 499).ids.empty() && store.load_open(kNow + 499).orders.size() == 2);
    const auto swept_full = store.sweep(kNow + 500);                                      // the filled order's own expiry
    const auto& expired = swept_full.ids;
    assert(expired.size() == 1 && expired[0] == id_of(4));
    assert(swept_full.refunds.empty() && scalar(database, "select count(*) from economy.money_ledger where reason = 'buy_order_refund'") == 0);
    assert(store.load_open(kNow + 500).orders.size() == 1 && store.load_open(kNow + 500).orders[0].id == id_of(1));
    assert(scalar(database, "select count(*) from node.buy_order_contributions where order_id = '" + id_of(4) + "'") == 0);
    std::cout << "  [ok] sweep removes expired orders only: a filled one stays, and goes with its contributions when it expires\n";

    // Round 18 (migration 138): a reserve leaves the treasury with its order, a treasury that holds less refuses both (AR001), and the
    // sweep returns the undelivered share (aoc::world::buy_order_refund) in the transaction that deletes the order.
    {
        const auto copper = [&] {
            return scalar(database, "select coalesce(sum(copper), 0) from node.node_inventories where node_guid = " +
                                        std::to_string(static_cast<uint64_t>(kOtherNode)));
        };
        {
            auto session = database.session();
            NodePlotStore::credit_copper(session, kOtherNode, 50000, {MoneyReason::GmNodeGold, PartyKind::System, {}, kMayor});
        }
        auto reserved = order(6, 100, 40, kNow + 50);
        reserved.node = kOtherNode;
        reserved.reserved = 36666;
        assert(store.add(reserved) == std::optional<int64_t>(50000 - 36666) && copper() == 13334);
        auto broke = order(7, 100, 40, kNow + 50);
        broke.node = kOtherNode;
        broke.reserved = 36666;
        assert(throws_with([&] { store.add(broke); }, kInsufficientFunds) && copper() == 13334);
        assert(scalar(database, "select count(*) from node.buy_orders where id = '" + id_of(7) + "'") == 0);
        assert(store.load_open(kNow).orders.back().id == id_of(6) && store.load_open(kNow).orders.back().reserved == 36666);
        attempt(database, fulfilment(id_of(6), kAnna, 25, kNow + 10, kOtherNode));
        const auto back = store.sweep(kNow + 50);  // 6 has expired with 25 of its 100 units delivered
        assert(back.ids.size() == 1 && back.ids[0] == id_of(6) && back.refunds.size() == 1);
        assert(back.refunds[0].node == kOtherNode && back.refunds[0].copper == 27499 && back.refunds[0].treasury == 13334 + 27499);
        assert(copper() == 13334 + 27499);
        assert(scalar(database, "select count(*) from economy.money_ledger where reason in ('buy_order_reserve', 'buy_order_refund')") == 3);  // 4's reserve, 6's reserve and refund
    }
    std::cout << "  [ok] a reserve leaves the treasury with its order and its undelivered share returns at the sweep\n";
    // A deleted character takes its contributions and leaves its orders.
    auto cara = order(5);
    cara.created_by = kCara;
    store.add(cara);
    attempt(database, fulfilment(id_of(5), kCara, 4, kNow + 90));
    database.session().exec("delete from player.characters where id = $1", {kCara});
    {
        const auto loaded = store.load_open(kNow + 100);
        assert(loaded.orders.size() == 2 && loaded.orders[1].id == id_of(5) && loaded.orders[1].created_by.empty() && loaded.orders[1].filled == 4);
        assert(!loaded.contributions.count(id_of(5)));
    }
    database.session().exec("delete from node.buy_orders where id = $1", {id_of(5)});
    std::cout << "  [ok] a deleted character takes its contributions and leaves its orders\n";

    // Eight racing turn-ins of three units against 20 requested: six fit, two find the order full, and the order, the stock and the
    // contributions agree. Run three times, each on a fresh order, with a barrier so that they start together.
    for (unsigned round = 0; round < 3; ++round) {
        const auto id = id_of(10 + round);
        store.add(order(10 + round, 20, 40, kNow + 1000));
        const int64_t stock_before = stock(database);
        std::atomic<int> start{0}, fitted{0}, full{0}, other{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 8; ++t)
            threads.emplace_back([&, t] {
                start.fetch_add(1);
                while (start.load() < 8) std::this_thread::yield();
                try {
                    attempt(database, fulfilment(id, t % 2 ? kAnna : kBert, 3));
                    ++fitted;
                } catch (const BuyOrderRefused& error) {
                    ++(error.reason() == BuyOrderRefused::Reason::Full ? full : other);
                }
            });
        for (auto& thread : threads) thread.join();
        assert(other == 0 && fitted == 6 && full == 2);
        assert(filled(database, 10 + round) == 18 && stock(database) - stock_before == 18);
        assert(scalar(database, "select coalesce(sum(units), 0) from node.buy_order_contributions where order_id = '" + id + "'") == 18);
    }
    // The same player from four threads against a limit of 10 and plenty of room: three units each, three fit.
    store.add(order(20, 100, 10, kNow + 1000));
    {
        std::atomic<int> start{0}, fitted{0}, limited{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t)
            threads.emplace_back([&] {
                start.fetch_add(1);
                while (start.load() < 4) std::this_thread::yield();
                try {
                    attempt(database, {id_of(20), kAnna, kNode, kItem, 3, 10, kNow + 60});
                    ++fitted;
                } catch (const BuyOrderRefused& error) {
                    assert(error.reason() == BuyOrderRefused::Reason::Limit);
                    ++limited;
                }
            });
        for (auto& thread : threads) thread.join();
        assert(fitted == 3 && limited == 1 && filled(database, 20) == 9);
        assert(scalar(database, "select units from node.buy_order_contributions where order_id = '" + id_of(20) + "'") == 9);
    }
    std::cout << "  [ok] racing turn-ins never pass what was requested, nor a player's limit\n";

    std::cout << "test_buy_order_store: ok\n";
    return 0;
}
