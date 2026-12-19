// Every money write that comes with goods is ONE transaction (docs/persistence.md "Database functions"):
// CharacterPersistence::store_with_money runs an inventory save with economy.adjust as its companion, and
// WarehouseStore::purchase an unlock row with the charge. For each pair the server makes -- a vendor buy, a vendor
// sale, a certificate or crate bought, a crate sold, a craft with its fee, a loot box with its currency, a warehouse
// tab bought -- a failure of EITHER half leaves the bags, the stored wallet AND the character's wallet in memory
// exactly as they were, and a success stores both and lets the character adopt the stored balance.
//
// The goods are the InventorySession operations the EquipmentService calls make (grant_item, remove_item,
// take_and_grant, grant_equipped); the money half fails with AR001 (a debit past the balance) or, for a credit, with
// a bigint overflow in economy.adjust.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It works in a database of its own
// (aoc::test::OwnDatabase, pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/warehouse/storage/warehouse_store.h"
#include "net/character/character_persistence.h"
#include "net/world_state/world_state.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/character_store.h"
#include "storage/postgres/ground_crate_store.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/mule_cargo_store.h"
#include "storage/postgres/schema.h"

#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

using namespace aoc::storage::pg;
using namespace aoc::items;

namespace {

constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;        // CurrencyDef Copper
constexpr uint64_t kNodeCurrency = 0x5429e4be54e80001ULL;  // Node_Currency_Def
constexpr uint64_t kFull = 0x5429e4107d6e0002ULL;          // held at the bigint maximum: any credit overflows

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

ItemInstance ware(uint64_t n) { return ItemInstance{id_of(n), {0x3001, 0}, ItemCreationState{1, 100.0f, 777}, 1}; }
ItemInstance crate_item(uint64_t n) { return ItemInstance{id_of(n), {0x4001, 0}, ItemCreationState{1, 100.0f, 777}, 1}; }

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_money_writers: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_money_writers");
        Database database(owned.url());
        apply_schema(database);
        const std::string id = "mw-a";

        CharacterStore character_store(database);
        CharacterRecord record;
        record.id = id;
        record.name = "Writer";
        record.world_id = "na-east-live-01";
        record.class_name = "Fighter";
        record.race_name = "Kaelar";
        record.gender_name = "Male";
        record.archetype_id = 0x5429e69540ee0138ULL;
        record.level = 5;
        character_store.save(record);

        WalletStore wallets(database);
        wallets.adjust(id, kCopper, 1000, aoc::test::kSeedMoney);
        wallets.adjust(id, kFull, INT64_MAX, aoc::test::kSeedMoney);
        aoc::net::world_state::WorldState world(character_store);
        check(world.login("conn", id), "mw-a must log in");
        aoc::net::CharacterPersistence stored(database, world, character_store);
        stored.restore(id);
        check(stored.copper(id) == 1000, "the wallet is restored");

        PostgresInventoryRepository repository(database);
        std::map<std::string, std::vector<StartingItem>> starter_records{
            {"Fighter", {StartingItem{EquipSlot::Chest, ItemVariant{0x1001, 0}}}}};
        StartingEquipmentCatalog catalog(starter_records);
        catalog.allow_item(ItemVariant{0x3001, 0});
        catalog.allow(ItemVariant{0x4001, 0}, EquipSlot::CargoHold);
        const auto session = [&] { return InventorySession(catalog, repository, id, "Fighter", 10); };

        // What a failed pair must not move: the stored bags, both stored currencies, and the character's own map.
        using Seen = std::tuple<std::optional<InventorySnapshot>, int64_t, int64_t, uint64_t, uint64_t>;
        const auto stored_amount = [&](uint64_t currency) {
            const auto rows = database.session().exec(
                "select amount from character_currencies where character_id = $1 and currency_def = $2::bigint",
                {id, std::to_string(currency)});
            return rows.empty() ? int64_t{-1} : rows.integer(0, 0);
        };
        const auto seen = [&]() -> Seen {
            const auto now = world.find(id);
            return {repository.load(id), stored_amount(kCopper), stored_amount(kFull), stored.copper(id),
                    now ? now->currencies.at(kFull) : 0};
        };
        const auto both_unchanged = [&](const std::string& what, const std::function<void()>& pair) {
            const auto before = seen();
            bool threw = false;
            try {
                pair();
            } catch (const std::exception&) {
                threw = true;
            }
            check(threw, what + ": the pair must be refused");
            check(seen() == before, what + ": the bags, the stored wallet and the character's wallet must be as they were");
        };
        const auto pay = [&](uint64_t currency, int64_t delta, const std::function<void()>& goods) {
            return stored.store_with_money(repository, id, currency, delta, aoc::test::kSeedMoney, goods);
        };
        const auto bag = [&] { return repository.load(id).value_or(InventorySnapshot{}).backpack; };

        // ---- a vendor buy, and a certificate bought into the backpack: the goods granted, the coin debited ----
        {
            uint64_t serial = 0x1000;
            auto first = session();
            check(first.grant_starting_equipment([&] { return id_of(++serial); }), "the starting grant");
            first.grant_item(0, ware(1));
        }
        both_unchanged("buy, the purse cannot pay (AR001)", [&] { pay(kCopper, -5000, [&] { session().grant_item(1, ware(2)); }); });
        both_unchanged("buy, the goods do not fit (the slot is taken)", [&] { pay(kCopper, -100, [&] { session().grant_item(0, ware(3)); }); });
        check(pay(kCopper, -300, [&] { session().grant_item(1, ware(2)); }) == 700 && stored_amount(kCopper) == 700 &&
                  stored.copper(id) == 700 && bag().size() == 2,
              "a buy stores the goods and the debit, and the character holds the stored balance");

        // ---- a vendor sale: an item taken, the payment credited ----
        both_unchanged("sale, the item is not held", [&] { pay(kCopper, 50, [&] { session().remove_item(id_of(99)); }); });
        both_unchanged("sale, the payment overflows", [&] { pay(kFull, 1, [&] { session().remove_item(ware(2).id); }); });
        check(pay(kCopper, 300, [&] { session().remove_item(ware(2).id); }) == 1000 && stored_amount(kCopper) == 1000 &&
                  stored.copper(id) == 1000 && bag().size() == 1,
              "a sale takes the item and pays together");

        // ---- a crate bought onto the back (the trader's pack-on-purchase), then sold ----
        both_unchanged("crate bought, the purse cannot pay", [&] { pay(kCopper, -5000, [&] { session().grant_equipped(EquipSlot::CargoHold, crate_item(10)); }); });
        check(pay(kCopper, -400, [&] { session().grant_equipped(EquipSlot::CargoHold, crate_item(10)); }) == 600 &&
                  repository.load(id)->equipment.contains(EquipSlot::CargoHold),
              "a crate bought lands on the back with its debit");
        both_unchanged("crate bought, the back is taken", [&] { pay(kCopper, -100, [&] { session().grant_equipped(EquipSlot::CargoHold, crate_item(11)); }); });
        both_unchanged("crate sold, it is not on the back", [&] { pay(kCopper, 900, [&] { session().remove_item(crate_item(12).id); }); });
        both_unchanged("crate sold, the payout overflows", [&] { pay(kFull, 1, [&] { session().remove_item(crate_item(10).id); }); });
        check(pay(kCopper, 900, [&] { session().remove_item(crate_item(10).id); }) == 1500 &&
                  !repository.load(id)->equipment.contains(EquipSlot::CargoHold) && stored.copper(id) == 1500,
              "a crate sold leaves the back and pays together");

        // ---- a craft: materials taken, the product made, the fee debited ----
        const auto craft = [&](const std::string& material) {
            InventorySession::Grant grant;
            grant.slot = 2;
            grant.item = ware(20);
            auto crafting = session();
            crafting.take_and_grant({{material, 1}}, {grant});
        };
        both_unchanged("craft, the fee is past the purse", [&] { pay(kCopper, -5000, [&] { craft(ware(1).id); }); });
        both_unchanged("craft, the material is not held", [&] { pay(kCopper, -100, [&] { craft(id_of(98)); }); });
        check(pay(kCopper, -100, [&] { craft(ware(1).id); }) == 1400 && bag().size() == 1 && bag().contains(2) &&
                  stored.copper(id) == 1400,
              "a craft stores the materials, the product and the fee together");

        // ---- a loot box: the box taken, the item given, two currencies credited ----
        const auto open_box = [&](const std::vector<aoc::net::CharacterPersistence::MoneyChange>& payout) {
            return stored.store_with_money(repository, id, payout, [&] {
                InventorySession::Grant grant;
                grant.slot = 3;
                grant.item = ware(30);
                auto opening = session();
                opening.take_and_grant({{ware(20).id, 1}}, {grant});
            });
        };
        both_unchanged("loot box, the second currency overflows after the first", [&] { open_box({{kCopper, 10, aoc::test::kSeedMoney}, {kFull, 1, aoc::test::kSeedMoney}}); });
        const auto paid = open_box({{kCopper, 10, aoc::test::kSeedMoney}, {kNodeCurrency, 5, aoc::test::kSeedMoney}});
        check(paid == std::vector<uint64_t>{1410, 5} && stored.copper(id) == 1410 && stored_amount(kNodeCurrency) == 5 &&
                  bag().contains(3) && !bag().contains(2),
              "a loot box stores the swap and both currencies together");

        // ---- a queued processing job: the materials taken, the fee, and the job's row (`also`) ----
        {
            const auto queue = [&](bool row_fails) {
                stored.store_with_money(repository, id, {{kCopper, -100, aoc::test::kSeedMoney}}, [&] { session().remove_item(ware(30).id); },
                                        [&](Session& companion) {
                                            if (row_fails) throw std::runtime_error("the job row cannot be stored");
                                            companion.exec("insert into item.warehouse_unlocks (character_id, node_id, record,"
                                                           " seq) values ($1, 9, 9, 1)", {id});
                                        });
            };
            const auto rows = [&] {
                return database.session().exec("select count(*) from item.warehouse_unlocks where node_id = 9").integer(0, 0);
            };
            both_unchanged("job queued, its row fails", [&] { queue(true); });
            check(rows() == 0, "and no row was stored");
            queue(false);
            check(rows() == 1 && !bag().contains(3) && stored.copper(id) == 1310 && stored_amount(kCopper) == 1310,
                  "a job's row, its materials and its fee are stored together");
            database.session().exec("delete from item.warehouse_unlocks where node_id = 9");
        }

        // ---- a warehouse tab bought: the unlock row and the charge ----
        WarehouseStore warehouse(database);
        constexpr uint64_t kNode = 0x5429e82cbafb002bULL, kTab = 7, kOtherTab = 8;
        const auto unlocked = [&] { return warehouse.load(id, kNode).unlocked; };
        {
            const auto before = seen();
            bool refused = false;
            try {
                warehouse.purchase(id, kNode, kTab, kCopper, 99999);
            } catch (const DatabaseError& error) {
                refused = error.is(kInsufficientFunds);
            }
            check(refused && unlocked().empty() && seen() == before,
                  "a tab the purse cannot pay for is not unlocked either (AR001 rolls the unlock back)");
        }
        const auto balance = warehouse.purchase(id, kNode, kTab, kCopper, 500);
        check(balance && *balance == 810 && stored_amount(kCopper) == 810 && unlocked() == std::vector<uint64_t>{kTab},
              "a tab bought is unlocked and charged together");
        const auto bought_already = warehouse.purchase(id, kNode, kTab, kCopper, 500);
        check(!bought_already && stored_amount(kCopper) == 810 && unlocked().size() == 1,
              "a tab bought already charges nothing");
        check(warehouse.purchase(id, kNode, kOtherTab, kCopper, 0) && stored_amount(kCopper) == 810 &&
                  unlocked().size() == 2,
              "a free tab is unlocked without a charge");
        std::cout << "  [ok] every goods+money pair commits both or neither\n";

        // ---- a crate onto a mule's saddle bag and back (the server's load_saddle_bag / unload_saddle_bag) ----
        // The bag is the inventory save's companion, so the crate moves between inventory_items and mule_cargo in ONE
        // transaction; item.instances (migration 31) would refuse it in both tables at COMMIT.
        {
            constexpr uint64_t kMule = 0x5429e4a1b2c30001ULL;
            auto crate = crate_item(40);
            crate.enchantment = 7;
            session().grant_equipped(EquipSlot::CargoHold, crate);
            const auto where = [&](const std::string& instance) {
                return database.session().exec("select coalesce(string_agg(location, ','), '') from item.instances"
                                               " where instance_id = $1", {instance}).text(0, 0);
            };
            const auto bag_rows = [&] {
                return database.session().exec("select count(*) from item.mule_cargo where character_id = $1",
                                               {id}).integer(0, 0);
            };
            check(where(crate.id) == "item.inventory_items", "the crate on the back is registered in the inventory");
            MuleCargo loaded;
            loaded.bags[0] = crate;
            both_unchanged("load, the crate is not on the back", [&] {
                stored.store_mule_cargo_with_goods(repository, id, kMule, loaded, [&] { session().remove_item(id_of(98)); });
            });
            check(bag_rows() == 0 && stored.mule_cargo(id, kMule).loaded() == 0 && where(crate.id) == "item.inventory_items",
                  "a refused load leaves the bag empty, in the database and in memory");
            check(stored.store_mule_cargo_with_goods(repository, id, kMule, loaded, [&] { session().remove_item(crate.id); }),
                  "the load commits");
            check(bag_rows() == 1 && stored.mule_cargo(id, kMule).loaded() == 1 &&
                      !repository.load(id)->equipment.contains(EquipSlot::CargoHold) && where(crate.id) == "item.mule_cargo",
                  "a load moves the crate from the back to the bag, and the registry follows");
            check(MuleCargoStore(database).load(id).at(kMule).bags[0]->enchantment == 7,
                  "the mule cargo round trip keeps the crate's enchantment");
            // Unload with the back taken: the crate stays in the bag and the back keeps what it holds.
            session().grant_equipped(EquipSlot::CargoHold, crate_item(41));
            MuleCargo emptied;
            both_unchanged("unload, the back is taken", [&] {
                stored.store_mule_cargo_with_goods(repository, id, kMule, emptied,
                                                   [&] { session().grant_equipped(EquipSlot::CargoHold, crate); });
            });
            check(bag_rows() == 1 && stored.mule_cargo(id, kMule).loaded() == 1 && where(crate.id) == "item.mule_cargo",
                  "a refused unload leaves the crate in the bag");
            session().remove_item(crate_item(41).id);
            check(stored.store_mule_cargo_with_goods(repository, id, kMule, emptied,
                                                     [&] { session().grant_equipped(EquipSlot::CargoHold, crate); }),
                  "the unload commits");
            check(bag_rows() == 0 && stored.mule_cargo(id, kMule).loaded() == 0 &&
                      repository.load(id)->equipment.contains(EquipSlot::CargoHold) && where(crate.id) == "item.inventory_items",
                  "an unload moves the crate from the bag to the back, and the registry follows");
            std::cout << "  [ok] a crate moves between the back and a saddle bag in one transaction, with the registry active\n";

            // A despawning crate mule lays its crates on the ground (crate_drop.inl drop_mule_cargo): its bags are
            // stored emptied on their own, the crate's instance leaves item.instances with its row, and the pick-up
            // that puts it on a back registers it in the inventory again -- in one table at a time, or (on the
            // ground, memory only) in none.
            check(stored.store_mule_cargo_with_goods(repository, id, kMule, loaded, [&] { session().remove_item(crate.id); }),
                  "the crate is loaded again");
            MuleCargo more = loaded;
            more.bags[1] = crate_item(42);
            check(!stored.store_mule_cargo_emptied(id, kMule, more) && bag_rows() == 1 &&
                      stored.mule_cargo(id, kMule) == loaded && where(crate_item(42).id).empty(),
                  "nothing goes into a bag without the inventory change that goes with it");
            check(stored.store_mule_cargo_emptied(id, kMule, emptied), "the despawning mule's bags are stored empty");
            check(bag_rows() == 0 && stored.mule_cargo(id, kMule).loaded() == 0 && where(crate.id).empty() &&
                      !repository.load(id)->equipment.contains(EquipSlot::CargoHold),
                  "a crate laid on the ground off a mule with no row (its owner's bags are memory only) is in no table and registered nowhere");
            session().grant_equipped(EquipSlot::CargoHold, crate);
            check(where(crate.id) == "item.inventory_items", "picked up, the same instance is registered in the inventory");
            check(stored.store_mule_cargo_with_goods(repository, id, kMule, loaded, [&] { session().remove_item(crate.id); }) &&
                      bag_rows() == 1 && where(crate.id) == "item.mule_cargo",
                  "and it goes into a bag again like any crate");
            std::cout << "  [ok] a despawning mule's crate leaves its bag for the ground and comes back, the registry in step\n";

            // #646: every other crate that a despawning mule lays on the ground has a ROW in item.ground_crates (migration 190), written in the very transaction that stores the bags without it
            // (the `ground_rows` companion of store_mule_cargo_emptied, crate_drop.inl drop_mule_cargo): at COMMIT the instance is in its bag or in its ground row, never both (the registry
            // refuses it, 23505), never neither, and the pick-up takes the row in the transaction that puts the crate on a back.
            GroundCrateStore ground(database);
            const auto ground_row = [&](const ItemInstance& laid) {
                GroundCrateRow row;
                row.item = laid;
                row.dropped_by_id = id;
                row.dropped_by_name = "Writer";
                row.came_from = "saddle bag 1 of a mule";
                row.spawn = {1, 2, 3};
                row.rest = {1, 2, 4};
                return row;
            };
            const auto lay_rows = [&](std::vector<ItemInstance> laid) {
                return std::function<void(Session&)>([&, laid](Session& session) {
                    for (const auto& one : laid) GroundCrateStore::insert(session, ground_row(one), 43200);
                });
            };
            const auto refused = [](const std::function<void()>& write) {
                try {
                    write();
                } catch (const std::exception&) {
                    return true;
                }
                return false;
            };
            const ItemInstance second = crate_item(42);
            session().grant_equipped(EquipSlot::CargoHold, second);
            MuleCargo both = loaded;
            both.bags[1] = second;
            check(stored.store_mule_cargo_with_goods(repository, id, kMule, both, [&] { session().remove_item(second.id); }) && bag_rows() == 2 && stored.mule_cargo(id, kMule) == both,
                  "a second crate goes into the other bag");
            MuleCargo first_gone = both;
            first_gone.bags[0].reset();
            check(refused([&] {
                      stored.store_mule_cargo_emptied(id, kMule, first_gone, [&](Session& session) {
                          GroundCrateStore::insert(session, ground_row(crate), 43200);
                          throw std::runtime_error("the rows' write fails after its insert");
                      });
                  }) && bag_rows() == 2 && stored.mule_cargo(id, kMule) == both && where(crate.id) == "item.mule_cargo" && !ground.find(crate.id),
                  "a mule store whose ground row fails goes back whole: both bags, memory, the registry as they were, and no row");
            check(refused([&] { stored.store_mule_cargo_emptied(id, kMule, first_gone, lay_rows({crate, second})); }) && bag_rows() == 2 && stored.mule_cargo(id, kMule) == both &&
                      where(second.id) == "item.mule_cargo" && !ground.find(crate.id) && !ground.find(second.id),
                  "a row for a crate that stays in its bag puts the instance in two tables at COMMIT: the whole store is refused");
            check(stored.store_mule_cargo_emptied(id, kMule, first_gone, lay_rows({crate})), "the first crate is laid on the ground with its row, the second stays in its bag");
            const auto on_ground = ground.find(crate.id);
            check(bag_rows() == 1 && stored.mule_cargo(id, kMule) == first_gone && where(crate.id) == "item.ground_crates" && where(second.id) == "item.mule_cargo" && on_ground && on_ground->item == crate &&
                      on_ground->came_from == "saddle bag 1 of a mule" && on_ground->dropped_by_id == id && !ground.find(second.id),
                  "its bag row is gone and its ground row is there in the same commit: the registry has it on the ground, the whole crate stored, the other still in its bag");
            repository.with_companion([&](Session& session) { GroundCrateStore::take(session, crate.id); },
                                      [&] { session().grant_equipped(EquipSlot::CargoHold, crate); });
            check(where(crate.id) == "item.inventory_items" && !ground.find(crate.id) && repository.load(id)->equipment.contains(EquipSlot::CargoHold),
                  "picked up, the crate is on a back and its ground row is gone in the same transaction");
            check(stored.store_mule_cargo_emptied(id, kMule, emptied, lay_rows({second})) && bag_rows() == 0 && where(second.id) == "item.ground_crates" && ground.find(second.id),
                  "the second crate is laid on the ground with its row, the bags empty");
            ground.remove(second.id, ground.find(second.id)->dropped_at);
            check(where(second.id).empty(), "a row removed (its time up) leaves the instance registered nowhere");
            std::cout << "  [ok] a despawning mule's crate is a row of the ground in the commit that empties its bag, and the pick-up takes the row\n";
        }

        // ---- the database is the authority: a character whose memory drifted adopts the stored balance ----
        check(world.set_currency(id, kCopper, 50'000), "memory drifts above the database");
        check(!stored.adjust_copper(id, -1000, aoc::test::kSeedMoney) && stored.copper(id) == 50'000,
              "a debit past the stored balance is refused although memory could pay it");
        check(stored.adjust_copper(id, -10, aoc::test::kSeedMoney) && stored.copper(id) == 800, "and the next committed change adopts the stored balance");
        std::cout << "test_money_writers: ok\n";
    } catch (const std::exception& error) {
        std::cerr << "test_money_writers: FAILED: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
