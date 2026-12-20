// The ship's row in the same transaction as the goods and the coin it goes with (docs/boats.md 4.1, docs/persistence.md
// "Database functions"). The ship changes of boats.inl -- a purchase, a launch, a part installed, a crate put into a
// tank and taken out of it -- are an inventory change with the ship's row as its companion
// (StabledShipStore::save(Session&, ship) inside PostgresInventoryRepository::with_companion, the purse's
// WalletStore::adjust beside it), so a failure of EITHER half leaves the bags, the purse and the ship's row exactly as
// they were, and a success stores all of them. MR !142's correctness review found each of them committing the
// inventory first and writing the row after, ignoring its failure (test_atomic_call_sites holds that the server now
// calls these transactions).
//
// The row half fails with a CHECK constraint the test adds to the table, which is how a real database failure of that
// half looks (test_node_writes does the same); the goods half fails with a stale session (AR002), a fee past the purse
// (AR001) or a crate the back cannot take.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It works in a database of its own
// (aoc::test::OwnDatabase, pg_test_schema.h). Every check throws rather than assert()s, so a failed one still leaves
// through OwnDatabase's destructor, which drops the database.
#include "tests/pg_test_schema.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"
#include "storage/postgres/stabled_ship_store.h"
#include "world/boats/stabled_vehicles.h"
#include "world/game_clock.h"

#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::storage::pg;
using namespace aoc::items;
using aoc::world::boats::CaravanState;
using aoc::world::boats::StabledVehicle;

namespace {

constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;
constexpr uint64_t kHull = 0x3002;
constexpr uint64_t kPart = 0x3003;
constexpr uint64_t kDeed = 0x3004;
constexpr uint64_t kCrate = 0x3005;
constexpr uint64_t kVessel = 0x5429e8c0aa000001ULL;
constexpr uint64_t kHarbour = 0x5429e8c0bb000001ULL;

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

/// How an action failed: the server's SQLSTATE, "exception" for anything else, "" when it did not fail.
template <class F>
std::string failure_of(F&& action) {
    try {
        action();
    } catch (const DatabaseError& error) {
        return error.sqlstate().empty() ? "?" : error.sqlstate();
    } catch (const std::exception&) {
        return "exception";
    }
    return "";
}

std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

ItemInstance item(uint64_t n, uint64_t item_id) {
    return ItemInstance{id_of(n), {item_id, 0}, ItemCreationState{1, 100.0f, 777}, 1};
}

StabledVehicle ship_of(uint64_t n) {
    StabledVehicle ship;
    ship.guid = id_of(0xa000 + n);
    ship.character_id = "anna";
    ship.template_id = kVessel;
    ship.home_node = kHarbour;
    ship.state = CaravanState::Stabled;
    ship.created_at = 1000.0 + static_cast<double>(n);
    ship.updated_at = 1000.0 + static_cast<double>(n);
    return ship;
}

int64_t copper_of(Database& database, const std::string& character) {
    const auto rows = database.session().exec(
        "select amount from character_currencies where character_id = $1 and currency_def = $2::bigint",
        {character, std::to_string(kCopper)});
    return rows.empty() ? -1 : rows.integer(0, 0);
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_boat_atomicity: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_boat_atomicity");
        Database database(owned.url());
        apply_schema(database);
        database.session().exec("insert into characters (id) values ($1)", {"anna"});
        PostgresInventoryRepository repository(database);
        WalletStore wallets(database);
        StabledShipStore ships(database);

        std::map<std::string, std::vector<StartingItem>> starter_records{
            {"Fighter", {StartingItem{EquipSlot::Chest, ItemVariant{0x1001, 0}}}}};
        StartingEquipmentCatalog catalog(starter_records);
        for (const uint64_t id : {kHull, kPart, kDeed}) catalog.allow_item(ItemVariant{id, 0});
        catalog.allow(ItemVariant{kCrate, 0}, EquipSlot::CargoHold);
        const auto session = [&] { return InventorySession(catalog, repository, "anna", "Fighter", 10); };

        uint64_t serial = 0x2000;
        {
            auto first = session();
            check(first.grant_starting_equipment([&] { return id_of(++serial); }), "the starting grant");
            first.grant_item(0, item(0x100, kHull));
            first.grant_item(1, item(0x101, kHull));
            first.grant_item(2, item(0x102, kPart));
            first.grant_equipped(EquipSlot::CargoHold, item(0x104, kCrate));
        }
        wallets.adjust("anna", kCopper, 1000, aoc::test::kSeedMoney);

        const auto in_bags = [&](uint64_t n) {
            const auto inventory = *repository.load("anna");
            for (const auto& [slot, held] : inventory.backpack)
                if (held.id == id_of(n)) return true;
            return false;
        };
        const auto on_back = [&] { return repository.load("anna")->equipment.contains(EquipSlot::CargoHold); };
        const auto copper = [&] { return copper_of(database, "anna"); };
        const auto stored = [&] { return ships.load("anna"); };
        // The shape of boats.inl's transactions: the inventory change is the operation, and the purse and the ship's
        // row are the companion of its save.
        const auto with_ship = [&](const StabledVehicle& ship, int64_t copper_delta, const std::function<void()>& goods) {
            repository.with_companion(
                [&](Session& transaction) {
                    if (copper_delta) WalletStore::adjust(transaction, "anna", kCopper, copper_delta, aoc::test::kSeedMoney);
                    StabledShipStore::save(transaction, ship);
                },
                goods);
        };

        // ---- A purchase: the hull leaves the bags, the copper goes, the new ship's row is stored -------------------
        const auto bought = ship_of(1);
        with_ship(bought, -300, [&] { session().remove_item(id_of(0x100)); });
        check(copper() == 700 && !in_bags(0x100), "a purchase takes the hull and the copper");
        check(stored().size() == 1 && stored().front() == bought, "and stores the ship as it is");

        // The ship's row refused (a CHECK, as a real database refuses a row): the hull and the copper, which ran
        // before it in the same transaction, are undone, and there is no row to take back.
        // The row holds Unix seconds (migration 232): the bound is clock second 5000 as the store writes it.
        database.session().exec("alter table item.stabled_ships add constraint no_late_ships check (updated_at < " +
                                std::to_string(aoc::world::GameClock::to_unix(5000)) + ")");
        auto refused = ship_of(2);
        refused.updated_at = 9000;
        check(failure_of([&] { with_ship(refused, -300, [&] { session().remove_item(id_of(0x101)); }); }) == "23514",
              "the refused row fails the purchase");
        check(copper() == 700 && in_bags(0x101) && stored().size() == 1,
              "the hull, the copper and the stored ships are as they were");
        // The goods half refused first (AR002, a hull the session no longer has the revision of): the companion never
        // runs, so neither coin nor row is stored -- what a row written BEFORE the hull's removal would break.
        {
            auto stale = session();
            session().grant_item(8, item(0x1f0, kPart));  // the stored revision moves after `stale` loaded
            check(failure_of([&] { with_ship(ship_of(3), -300, [&] { stale.remove_item(id_of(0x101)); }); }) == kStaleRevision,
                  "a stale session is refused with AR002");
            check(copper() == 700 && in_bags(0x101) && stored().size() == 1, "and stores no coin and no row");
        }
        std::cout << "  [ok] a purchase stores the hull, the copper and the ship together, or none of them\n";

        // ---- A launch: the deed arrives, the fee goes and the ship is WaitingDeploy holding the deed's id ----------
        auto launched = stored().front();
        launched.state = CaravanState::WaitingDeploy;
        launched.deed_instance_id = id_of(0x200);
        launched.updated_at = 2000;
        check(failure_of([&] { with_ship(launched, -5000, [&] { session().grant_item(4, item(0x200, kDeed)); }); }) ==
                  kInsufficientFunds,
              "a fee past the purse is refused with AR001");
        check(copper() == 700 && !in_bags(0x200) && stored().front().state == CaravanState::Stabled &&
                  stored().front().deed_instance_id.empty(),
              "no deed, no fee and no new state were stored");
        // The ship's row refused (the CHECK is still in place): the deed and the fee, which ran before it in the same
        // transaction, are undone, and the ship stays Stabled. The case above fails earlier, at the fee; this one is
        // the row written after the goods and the coin, the order the old launch had.
        auto refused_launch = launched;
        refused_launch.updated_at = 9000;
        check(failure_of([&] { with_ship(refused_launch, -100, [&] { session().grant_item(4, item(0x200, kDeed)); }); }) ==
                  "23514",
              "the refused row fails the launch");
        check(copper() == 700 && !in_bags(0x200) && stored().front().state == CaravanState::Stabled,
              "no deed, no fee and no new state were stored");
        with_ship(launched, -100, [&] { session().grant_item(4, item(0x200, kDeed)); });
        check(copper() == 600 && in_bags(0x200) && stored().front() == launched,
              "a launch stores the deed, the fee and the new state together");
        std::cout << "  [ok] a launch stores the deed, the fee and the ship's new state together, or none of them\n";

        // ---- A part installed: it leaves the bags and the ship's row takes it -------------------------------------
        auto installed = stored().front();
        installed.components.push_back({56, false, item(0x102, kPart)});
        installed.updated_at = 2100;
        auto refused_install = installed;
        refused_install.updated_at = 9000;
        check(failure_of([&] { with_ship(refused_install, 0, [&] { session().remove_item(id_of(0x102)); }); }) == "23514",
              "the refused row fails the install");
        check(in_bags(0x102) && stored().front().components.empty(),
              "the part stays in the bags and is not on the ship");
        with_ship(installed, 0, [&] { session().remove_item(id_of(0x102)); });
        check(!in_bags(0x102) && stored().front() == installed, "an install takes the part off the bags and onto the ship");
        std::cout << "  [ok] an install moves the part from the bags to the ship, or leaves it where it was\n";

        // ---- A crate into a tank and out of it ----------------------------------------------------------------
        auto deposited = stored().front();
        deposited.fish.push_back({62, 0, item(0x104, kCrate)});
        deposited.updated_at = 2200;
        auto refused_deposit = deposited;
        refused_deposit.updated_at = 9000;
        check(failure_of([&] { with_ship(refused_deposit, 0, [&] { session().remove_item(id_of(0x104)); }); }) == "23514",
              "the refused row fails the deposit");
        check(on_back() && stored().front().fish.empty(), "the crate stays on the back and the tank stays empty");
        with_ship(deposited, 0, [&] { session().remove_item(id_of(0x104)); });
        check(!on_back() && stored().front() == deposited, "a deposit frees the back and fills the tank together");

        auto withdrawn = deposited;
        withdrawn.fish.clear();
        withdrawn.updated_at = 2300;
        session().grant_equipped(EquipSlot::CargoHold, item(0x105, kCrate));  // the back carries a crate already
        check(failure_of([&] {
                  with_ship(withdrawn, 0, [&] { session().grant_equipped(EquipSlot::CargoHold, item(0x104, kCrate)); });
              }) == "exception",
              "a back that cannot take the crate fails the withdrawal");
        check(stored().front() == deposited, "and the tank keeps its crate");
        session().remove_item(id_of(0x105));
        // The tank's row refused: the crate the placement put on the back, in the same transaction, is undone. (The case
        // above fails in the goods, before the row is written; this one is the row written after the goods.)
        auto refused_withdrawal = withdrawn;
        refused_withdrawal.updated_at = 9000;
        check(failure_of([&] {
                  with_ship(refused_withdrawal, 0,
                            [&] { session().grant_equipped(EquipSlot::CargoHold, item(0x104, kCrate)); });
              }) == "23514",
              "the refused row fails the withdrawal");
        check(!on_back() && stored().front() == deposited, "the crate stays in the tank and is not on the back");
        with_ship(withdrawn, 0, [&] { session().grant_equipped(EquipSlot::CargoHold, item(0x104, kCrate)); });
        check(on_back() && stored().front() == withdrawn, "a withdrawal puts the crate on the back and empties the tank together");
        std::cout << "  [ok] a deposit and a withdrawal move the crate between the back and the tank, or leave it\n";

        // ---- A placement (boat_place): the deed leaves the bags and the ship goes Active with no deed on its row --------
        // The fresh review of MR !142 (minor 5) found the deed taken in one write and the row marked Active in another.
        auto placed = stored().front();
        check(placed.state == CaravanState::WaitingDeploy && placed.deed_instance_id == id_of(0x200) && in_bags(0x200),
              "the ship waits for its deed, which is in the bags");
        placed.state = CaravanState::Active;
        placed.deed_instance_id.clear();
        placed.updated_at = 2400;
        auto refused_placement = placed;
        refused_placement.updated_at = 9000;
        check(failure_of([&] { with_ship(refused_placement, 0, [&] { session().remove_item(id_of(0x200)); }); }) == "23514",
              "the refused row fails the placement");
        check(in_bags(0x200) && stored().front().state == CaravanState::WaitingDeploy &&
                  stored().front().deed_instance_id == id_of(0x200),
              "the deed stays in the bags and the ship stays WaitingDeploy with its deed");
        // A deed that is no longer in the bags (moved away between the use and the placement): the removal fails first, so
        // the row is never written and the ship is not marked Active.
        check(failure_of([&] { with_ship(placed, 0, [&] { session().remove_item(id_of(0x777)); }); }) == "exception",
              "a deed that is not in the bags fails the placement");
        check(in_bags(0x200) && stored().front().state == CaravanState::WaitingDeploy, "and the ship is not marked Active");
        with_ship(placed, 0, [&] { session().remove_item(id_of(0x200)); });
        check(!in_bags(0x200) && stored().front() == placed, "a placement takes the deed off the bags and marks the ship Active together");
        std::cout << "  [ok] a placement takes the deed and marks the ship Active together, or leaves both as they were\n";

        std::cout << "test_boat_atomicity: ok\n";
    } catch (const std::exception& error) {
        std::cerr << "test_boat_atomicity: FAILED: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
