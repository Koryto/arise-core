// A buy-order turn-in is ONE transaction (docs/persistence.md "Node writes", docs/buy-orders.md "Turn-in"): the stacks leave the
// player's bags (item.replace_inventory), the player is paid Node_Currency (economy.adjust), and BuyOrderStore::fulfil raises the
// order, the player's contribution and the node's stock. This is GameServer::buy_order_settle's composition --
// CharacterPersistence::store_with_money with the goods and BuyOrderStore::fulfil as its `also` -- run against a real database:
// a failure of any half (the stacks, the payout, the order's own guard) leaves the bags, the stored wallet, the character's wallet
// in memory, the order, the contributions and the stock exactly as they were, and a success stores all of them. Two players racing
// for the last unit of an order: one gets it, the other keeps its items and is paid nothing.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It works in a database of its own (aoc::test::OwnDatabase).
#include "tests/pg_test_schema.h"
#include "features/nodes/data/buy_order_warehouse.h"
#include "features/nodes/storage/buy_order_store.h"
#include "features/warehouse/storage/warehouse_store.h"
#include "net/character/character_persistence.h"
#include "net/world_state/world_state.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/character_store.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

using namespace aoc::storage::pg;
using namespace aoc::items;

namespace {

constexpr uint64_t kNodeCurrency = 0x5429e4be54e80001ULL;  // Node_Currency_Def, what a turn-in pays
constexpr uint64_t kFull = 0x5429e4107d6e0002ULL;          // held at the bigint maximum: any credit overflows
constexpr uint64_t kHalcyonite = 0x5429e42c4f04000dULL, kTin = 0x5429e42c4f640010ULL, kSpirits = 0x5429e4345f15011fULL;
constexpr int64_t kNode = 0x62d024b45678LL;
constexpr int64_t kNow = 1771365885;

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

ItemInstance stack(uint64_t n, uint64_t item, uint32_t quantity) {
    return ItemInstance{id_of(n), {item, 0}, ItemCreationState{1, 100.0f, 777}, quantity};
}

aoc::world::BuyOrder order_of(const std::string& id, const std::string& mayor, int32_t requested, int32_t limit) {
    aoc::world::BuyOrder order;
    order.id = id;
    order.node = kNode;
    order.commodity = kSpirits;
    order.recipe = 0x5429e436d29d001eULL;
    order.reward = aoc::world::kBuyOrderRewardTable;
    order.materials = {{kHalcyonite, 5}, {kTin, 5}};
    order.requested = requested;
    order.limit = limit;
    order.reward_quantity = 10;
    order.cost = 55125;
    order.created_by = mayor;
    order.created_at = kNow - 100;
    order.expires_at = kNow + 100000;
    return order;
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_buy_order_turn_in: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_buy_order_turn_in");
        Database database(owned.url());
        apply_schema(database);
        const std::string anna = "bo-anna", bert = "bo-bert";

        CharacterStore character_store(database);
        for (const auto& id : {anna, bert}) {
            CharacterRecord record;
            record.id = id;
            record.name = id;
            record.world_id = "na-east-live-01";
            record.class_name = "Fighter";
            record.race_name = "Kaelar";
            record.gender_name = "Male";
            record.archetype_id = 0x5429e69540ee0138ULL;
            record.level = 5;
            character_store.save(record);
        }
        WalletStore wallets(database);
        wallets.adjust(anna, kFull, INT64_MAX, aoc::test::kSeedMoney);
        aoc::net::world_state::WorldState world(character_store);
        check(world.login("conn-a", anna), "anna must log in");
        aoc::net::CharacterPersistence stored(database, world, character_store);
        stored.restore(anna);

        PostgresInventoryRepository repository(database);
        std::map<std::string, std::vector<StartingItem>> starter_records{
            {"Fighter", {StartingItem{EquipSlot::Chest, ItemVariant{0x1001, 0}}}}};
        StartingEquipmentCatalog catalog(starter_records);
        catalog.allow_item(ItemVariant{kHalcyonite, 0});
        catalog.allow_item(ItemVariant{kTin, 0});
        const auto session = [&] { return InventorySession(catalog, repository, anna, "Fighter", 10); };

        // The mayor's order, 10 units asked, a player's limit of 6: the creator must be a character (created_by is a foreign key).
        BuyOrderStore orders(database);
        const std::string order_id = id_of(0xA0);
        orders.add(order_of(order_id, anna, 10, 6));

        {
            uint64_t serial = 0x1000;
            auto first = session();
            check(first.grant_starting_equipment([&] { return id_of(++serial); }), "the starting grant");
            first.grant_item(0, stack(1, kHalcyonite, 20));
            first.grant_item(1, stack(2, kTin, 30));
        }

        using Seen = std::tuple<std::optional<InventorySnapshot>, int64_t, uint64_t, int64_t, int64_t, int64_t>;
        const auto scalar = [&](const std::string& sql) {
            const auto rows = database.session().exec(sql);
            return rows.empty() || rows.null(0, 0) ? int64_t{-1} : rows.integer(0, 0);
        };
        const auto seen = [&]() -> Seen {
            return {repository.load(anna),
                    scalar("select amount from economy.character_currencies where character_id = 'bo-anna' and currency_def = " +
                           std::to_string(kNodeCurrency) + "::numeric::bigint"),
                    world.find(anna)->currencies.count(kNodeCurrency) ? world.find(anna)->currencies.at(kNodeCurrency) : 0,
                    scalar("select filled from node.buy_orders where id = '" + order_id + "'"),
                    scalar("select coalesce(sum(units), 0) from node.buy_order_contributions where order_id = '" + order_id + "'"),
                    scalar("select coalesce(sum(quantity), 0) from node.node_inventory_items where node_guid = " +
                           std::to_string(static_cast<uint64_t>(kNode)))};
        };

        // GameServer::buy_order_settle's composition: the stacks, the payout and the order's fulfilment, one transaction.
        BuyOrderFulfilled done;
        const auto turn_in = [&](int32_t units, int64_t reward, uint64_t currency, const std::vector<InventorySession::Take>& takes,
                                 int64_t now = kNow, int32_t limit = 6) {
            const BuyOrderFulfilment fulfilment{order_id, anna, kNode, kSpirits, units, limit, now};
            stored.store_with_money(
                repository, anna, {{currency, reward, aoc::test::kSeedMoney}},
                [&] {
                    auto goods = session();
                    goods.take_and_grant(takes, {});
                },
                [&](Session& companion) { done = BuyOrderStore::fulfil(companion, fulfilment); });
        };
        const auto nothing_moved = [&](const std::string& what, const std::function<void()>& attempt) {
            const auto before = seen();
            bool threw = false;
            try {
                attempt();
            } catch (const std::exception&) {
                threw = true;
            }
            check(threw, what + ": the turn-in must be refused");
            check(seen() == before, what + ": the bags, both wallets, the order, the contributions and the stock must be as they were");
        };

        // ---- each half failing ----
        nothing_moved("the stacks are not held", [&] { turn_in(2, 20, kNodeCurrency, {{id_of(1), 10}, {id_of(99), 10}}); });
        nothing_moved("a stack holds fewer than taken", [&] { turn_in(2, 20, kNodeCurrency, {{id_of(1), 25}, {id_of(2), 10}}); });
        nothing_moved("the payout overflows", [&] { turn_in(2, 20, kFull, {{id_of(1), 10}, {id_of(2), 10}}); });
        nothing_moved("the order would be over-filled", [&] { turn_in(11, 110, kNodeCurrency, {{id_of(1), 10}, {id_of(2), 10}}); });
        nothing_moved("the player is over its limit", [&] { turn_in(7, 70, kNodeCurrency, {{id_of(1), 10}, {id_of(2), 10}}); });
        nothing_moved("the order has expired", [&] { turn_in(2, 20, kNodeCurrency, {{id_of(1), 10}, {id_of(2), 10}}, kNow + 100000); });
        std::cout << "  [ok] a failed half leaves every part of the turn-in as it was\n";

        // ---- the success: all of it stored, the wallet adopts the stored balance ----
        turn_in(2, 20, kNodeCurrency, {{id_of(1), 10}, {id_of(2), 10}});
        {
            const auto [bags, wallet, memory, filled, contributed, stock] = seen();
            check(done.filled == 2 && done.contributed == 2 && done.stock == 2, "fulfil reports what it stored");
            check(wallet == 20 && memory == 20 && filled == 2 && contributed == 2 && stock == 2,
                  "the payout, the order, the contribution and the stock are stored");
            check(bags->backpack.at(0).quantity == 10 && bags->backpack.at(1).quantity == 20, "the stacks lost what they gave");
        }
        // A second turn-in adds up: 4 of the player's 6, and takes a stack to nothing (a removed row, not a zero).
        turn_in(2, 20, kNodeCurrency, {{id_of(1), 10}, {id_of(2), 10}});
        {
            const auto [bags, wallet, memory, filled, contributed, stock] = seen();
            check(wallet == 40 && memory == 40 && filled == 4 && contributed == 4 && stock == 4, "the second turn-in adds up");
            check(!bags->backpack.contains(0) && bags->backpack.at(1).quantity == 10, "an emptied stack leaves its slot");
        }
        std::cout << "  [ok] a turn-in stores the bags, the payout, the order, the contribution and the stock together\n";

        // The limit is 6: the next two combinations fit (fresh stacks), a seventh unit does not and moves nothing.
        {
            auto more = session();
            more.grant_item(3, stack(3, kHalcyonite, 100));
            more.grant_item(4, stack(4, kTin, 100));
        }
        turn_in(2, 20, kNodeCurrency, {{id_of(3), 10}, {id_of(4), 10}});
        check(done.contributed == 6 && done.filled == 6 && done.stock == 6, "six is the player's limit");
        nothing_moved("one more than the limit", [&] { turn_in(1, 10, kNodeCurrency, {{id_of(3), 5}, {id_of(4), 5}}); });
        std::cout << "  [ok] the player's limit holds across turn-ins\n";

        // Two players race for the last of an order: 3 units asked, each wants 2. Each thread has its own repository (the
        // companion is the repository's state), one transaction each; the order's row lock lets one through and the other finds
        // the order full -- keeping its items and its coin.
        for (const auto& id : {bert}) {
            auto first = InventorySession(catalog, repository, id, "Fighter", 10);
            uint64_t serial = 0x2000;
            check(first.grant_starting_equipment([&] { return id_of(++serial); }), "bert's starting grant");
            first.grant_item(0, stack(0x51, kHalcyonite, 100));
            first.grant_item(1, stack(0x52, kTin, 100));
        }
        for (unsigned round = 0; round < 3; ++round) {
            const std::string race_id = id_of(0xB0 + round);
            orders.add(order_of(race_id, anna, 3, 100));
            struct Racer {
                std::string who;
                std::string halcyonite, tin;
                std::optional<InventorySnapshot> bags_before;
                int64_t coin_before = 0;
                bool won = false, refused = false;
            };
            std::vector<Racer> racers{{anna, id_of(3), id_of(4), {}, 0, false, false}, {bert, id_of(0x51), id_of(0x52), {}, 0, false, false}};
            for (auto& racer : racers) {
                racer.bags_before = repository.load(racer.who);
                racer.coin_before = wallets.adjust(racer.who, kNodeCurrency, 0, aoc::test::kSeedMoney);
            }
            std::atomic<int> ready{0};
            std::vector<std::thread> threads;
            for (auto& racer : racers)
                threads.emplace_back([&, &racer = racer] {
                    PostgresInventoryRepository mine(database);
                    ready.fetch_add(1);
                    while (ready.load() < 2) std::this_thread::yield();
                    try {
                        mine.with_companion(
                            [&](Session& companion) {
                                WalletStore::adjust(companion, racer.who, kNodeCurrency, 20, aoc::test::kSeedMoney);
                                BuyOrderStore::fulfil(companion, {race_id, racer.who, kNode, kSpirits, 2, 100, kNow});
                            },
                            [&] {
                                InventorySession goods(catalog, mine, racer.who, "Fighter", 10);
                                goods.take_and_grant({{racer.halcyonite, 10}, {racer.tin, 10}}, {});
                            });
                        racer.won = true;
                    } catch (const BuyOrderRefused& error) {
                        racer.refused = error.reason() == BuyOrderRefused::Reason::Full;
                    }
                });
            for (auto& thread : threads) thread.join();
            check(racers[0].won != racers[1].won, "exactly one of two racers for the last units gets them");
            for (const auto& racer : racers) {
                const auto bags = repository.load(racer.who);
                const auto coin = wallets.adjust(racer.who, kNodeCurrency, 0, aoc::test::kSeedMoney);
                if (racer.won) {
                    check(coin == racer.coin_before + 20, "the winner is paid");
                } else {
                    check(racer.refused && coin == racer.coin_before, "the loser finds the order full and is paid nothing");
                    check(bags->backpack == racer.bags_before->backpack, "the loser keeps its items");
                }
            }
            check(scalar("select filled from node.buy_orders where id = '" + race_id + "'") == 2, "the order took one racer's two units");
        }
        std::cout << "  [ok] two players racing for the last units: one gets them, the other keeps its items and coin\n";

        // ---- #1978: settlement warehouse + global item chunks in ONE transaction ----
        {
            constexpr uint64_t kMatTab = 0x5429e66b29520000ULL;
            constexpr uint64_t kItemChunk = 0x5429e67ef4cd0000ULL;
            WarehouseStore warehouses(database);
            const std::string wh_order_id = id_of(0xC0);
            orders.add(order_of(wh_order_id, anna, 10, 10));

            // Seed one material in anna's node material tab and one in her carried backpack (mixed turn-in).
            warehouses.save_container(anna, static_cast<uint64_t>(kNode), kMatTab, {{0, stack(0x61, kHalcyonite, 15)}});
            warehouses.save_container(anna, WarehouseStore::kGlobalItems, kItemChunk, {{0, stack(0x62, kTin, 10)}});
            {
                auto more = session();
                more.grant_item(5, stack(0x63, kTin, 10));
            }

            // Mixed bag + node warehouse turn-in (1 unit = 5 Halcyonite from warehouse + 5 Tin from bag).
            {
                const auto inv_before = repository.load(anna);
                const auto wh_node = warehouses.load(anna, static_cast<uint64_t>(kNode));
                const auto wh_global = warehouses.load(anna, WarehouseStore::kGlobalItems);
                const auto plan = aoc::world::plan_buy_order_takes(
                    *inv_before, static_cast<uint64_t>(kNode), wh_node, wh_global, {{id_of(0x61), 5}, {id_of(0x63), 5}});
                check(plan.bag_takes.size() == 1 && plan.warehouse_changes.size() == 1, "mixed plan splits bag and warehouse");
                const auto coin_before = wallets.adjust(anna, kNodeCurrency, 0, aoc::test::kSeedMoney);
                stored.store_with_money(
                    repository, anna, {{kNodeCurrency, 10, aoc::test::kSeedMoney}},
                    [&] {
                        auto goods = session();
                        goods.take_and_grant({{plan.bag_takes[0].instance, plan.bag_takes[0].quantity}}, {});
                    },
                    [&](Session& companion) {
                        for (const auto& change : plan.warehouse_changes)
                            WarehouseStore::replace_container(companion, anna, change.store_node, change.container,
                                                              change.before, change.after);
                        done = BuyOrderStore::fulfil(companion, {wh_order_id, anna, kNode, kSpirits, 1, 10, kNow});
                    });
                const auto inv_after = repository.load(anna);
                const auto wh_after = warehouses.load(anna, static_cast<uint64_t>(kNode));
                check(done.filled == 1, "mixed turn-in filled 1 unit");
                check(world.find(anna)->currencies.at(kNodeCurrency) == coin_before + 10, "mixed turn-in credited wallet");
                check(inv_after->backpack.at(5).quantity == 5, "mixed turn-in decremented bag stack");
                check(wh_after.containers.at(kMatTab).at(0).quantity == 10, "mixed turn-in decremented warehouse stack");
            }

            // Warehouse-only turn-in (2 units = 10 Halcyonite from node tab + 10 Tin from global item chunk) via store_money_with_also.
            {
                const auto inv_before = repository.load(anna);
                const auto wh_node = warehouses.load(anna, static_cast<uint64_t>(kNode));
                const auto wh_global = warehouses.load(anna, WarehouseStore::kGlobalItems);
                const auto plan = aoc::world::plan_buy_order_takes(
                    *inv_before, static_cast<uint64_t>(kNode), wh_node, wh_global, {{id_of(0x61), 10}, {id_of(0x62), 10}});
                check(plan.bag_takes.empty() && plan.warehouse_changes.size() == 2, "warehouse-only plan touches node + global");
                const auto coin_before = world.find(anna)->currencies.at(kNodeCurrency);
                stored.store_money_with_also(
                    anna, {{kNodeCurrency, 20, aoc::test::kSeedMoney}}, [&](Session& companion) {
                        for (const auto& change : plan.warehouse_changes)
                            WarehouseStore::replace_container(companion, anna, change.store_node, change.container,
                                                              change.before, change.after);
                        done = BuyOrderStore::fulfil(companion, {wh_order_id, anna, kNode, kSpirits, 2, 10, kNow});
                    });
                const auto wh_node_after = warehouses.load(anna, static_cast<uint64_t>(kNode));
                const auto wh_global_after = warehouses.load(anna, WarehouseStore::kGlobalItems);
                check(done.filled == 3, "warehouse-only turn-in raised filled to 3");
                check(world.find(anna)->currencies.at(kNodeCurrency) == coin_before + 20, "warehouse-only turn-in credited wallet");
                check(!wh_node_after.containers.count(kMatTab) || wh_node_after.containers.at(kMatTab).empty(),
                      "emptied node material tab row is removed");
                check(!wh_global_after.containers.count(kItemChunk) || wh_global_after.containers.at(kItemChunk).empty(),
                      "emptied global item chunk row is removed");
            }

            // Stale warehouse snapshot (AR004) rolls back bags, wallet and order alike.
            warehouses.save_container(anna, static_cast<uint64_t>(kNode), kMatTab, {{0, stack(0x64, kHalcyonite, 10)}});
            {
                const auto inv_before = repository.load(anna);
                const auto wh_stale = warehouses.load(anna, static_cast<uint64_t>(kNode));
                const auto wh_global = warehouses.load(anna, WarehouseStore::kGlobalItems);
                const auto plan = aoc::world::plan_buy_order_takes(
                    *inv_before, static_cast<uint64_t>(kNode), wh_stale, wh_global, {{id_of(0x64), 5}, {id_of(0x63), 5}});
                // Concurrent modification between read and commit changes the stored stack quantity.
                warehouses.save_container(anna, static_cast<uint64_t>(kNode), kMatTab, {{0, stack(0x64, kHalcyonite, 6)}});
                const auto coin_before = world.find(anna)->currencies.at(kNodeCurrency);
                bool threw = false;
                try {
                    stored.store_with_money(
                        repository, anna, {{kNodeCurrency, 10, aoc::test::kSeedMoney}},
                        [&] {
                            auto goods = session();
                            goods.take_and_grant({{plan.bag_takes[0].instance, plan.bag_takes[0].quantity}}, {});
                        },
                        [&](Session& companion) {
                            for (const auto& change : plan.warehouse_changes)
                                WarehouseStore::replace_container(companion, anna, change.store_node, change.container,
                                                                  change.before, change.after);
                            done = BuyOrderStore::fulfil(companion, {wh_order_id, anna, kNode, kSpirits, 1, 10, kNow});
                        });
                } catch (const std::exception&) {
                    threw = true;
                }
                check(threw, "stale warehouse snapshot must be refused (AR004)");
                check(world.find(anna)->currencies.at(kNodeCurrency) == coin_before, "AR004 leaves wallet untouched");
                check(repository.load(anna)->backpack.at(5).quantity == 5, "AR004 rolls back bag take");
                check(warehouses.load(anna, static_cast<uint64_t>(kNode)).containers.at(kMatTab).at(0).quantity == 6,
                      "AR004 preserves concurrent warehouse contents");
                check(scalar("select filled from node.buy_orders where id = '" + wh_order_id + "'") == 3,
                      "AR004 leaves buy order filled count untouched");
            }
            std::cout << "  [ok] mixed and warehouse-only buy-order turn-ins commit atomically and roll back on AR004 (#1978)\n";
        }

        std::cout << "test_buy_order_turn_in: ok\n";
    } catch (const std::exception& error) {
        std::cerr << "test_buy_order_turn_in: FAILED: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
