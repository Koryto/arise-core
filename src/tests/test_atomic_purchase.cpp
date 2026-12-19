// The C++ side of migration 30 (docs/persistence.md "Database functions"): InventorySession saves through
// PostgresInventoryRepository::save_from (item.replace_inventory) and adopts the stored revision only after the
// commit; a session whose inventory another writer changed first is refused with AR002 and publishes nothing; and a
// vendor buy, the item grant with WalletStore::adjust as its companion, commits both or neither (AR001 leaves the
// bags and the purse as they were).
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It works in a database of its own
// (aoc::test::OwnDatabase, pg_test_schema.h). Every check throws rather than assert()s, so a failed one still leaves
// through OwnDatabase's destructor, which drops the database.
#include "tests/pg_test_schema.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"

#include <cstdlib>
#include <exception>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::storage::pg;
using namespace aoc::items;

namespace {

constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

template <class F>
std::string sqlstate_of(F&& action) {
    try {
        action();
    } catch (const DatabaseError& error) {
        return error.sqlstate().empty() ? "?" : error.sqlstate();
    }
    return "";
}

std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

ItemInstance ware(uint64_t n) { return ItemInstance{id_of(n), {0x3001, 0}, ItemCreationState{1, 100.0f, 777}, 1}; }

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
        std::cout << "test_atomic_purchase: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_atomic_purchase");
        Database database(owned.url());
        apply_schema(database);
        for (const char* id : {"anna", "bert"}) database.session().exec("insert into characters (id) values ($1)", {id});
        PostgresInventoryRepository repository(database);
        WalletStore wallets(database);

        std::map<std::string, std::vector<StartingItem>> starter_records{
            {"Fighter", {StartingItem{EquipSlot::Chest, ItemVariant{0x1001, 0}}}}};
        StartingEquipmentCatalog catalog(starter_records);
        catalog.allow_item(ItemVariant{0x3001, 0});
        uint64_t serial = 0;
        const auto new_id = [&] { return id_of(++serial); };

        // A session's commit stores through item.replace_inventory and adopts the revision the database returns.
        InventorySession a(catalog, repository, "anna", "Fighter", 10);
        check(a.snapshot().revision == 0, "a new inventory starts at revision 0");
        check(a.grant_starting_equipment(new_id), "the starting grant");
        check(a.snapshot().revision == 1 && repository.load("anna")->revision == 1,
              "the session carries the revision the database stored");
        a.grant_item(0, ware(0x100));
        check(a.snapshot().revision == 2 && repository.load("anna")->revision == 2, "the second commit stores revision 2");
        check(*repository.load("anna") == a.snapshot(), "what is stored is what the session holds");
        std::cout << "  [ok] a session adopts the stored revision after each commit\n";

        // Two sessions that loaded revision 2: the first to save wins, the other is refused and publishes nothing.
        InventorySession first(catalog, repository, "anna", "Fighter", 10);
        InventorySession second(catalog, repository, "anna", "Fighter", 10);
        first.grant_item(1, ware(0x101));
        const auto before = second.snapshot();
        check(sqlstate_of([&] { second.grant_item(2, ware(0x102)); }) == kStaleRevision,
              "a session behind the stored revision is refused with AR002");
        check(second.snapshot() == before, "the refused session holds the inventory it had");
        const auto stored = repository.load("anna");
        check(stored->revision == 3 && stored->backpack.size() == 2 && !stored->backpack.contains(2),
              "the refused save stored nothing");
        // The next operation loads afresh (as every EquipmentService call does) and goes through.
        InventorySession reloaded(catalog, repository, "anna", "Fighter", 10);
        reloaded.grant_item(2, ware(0x102));
        check(reloaded.snapshot().revision == 4 && repository.load("anna")->backpack.size() == 3, "a reload then saves");
        std::cout << "  [ok] a stale session raises AR002, publishes nothing, and a reload saves\n";

        // A vendor buy: the grant is the operation, WalletStore::adjust the companion of its save.
        wallets.adjust("anna", kCopper, 1000, aoc::test::kSeedMoney);
        const auto buy = [&](uint64_t item, uint64_t slot, int64_t price) {
            InventorySession session(catalog, repository, "anna", "Fighter", 10);
            int64_t balance = -1;
            repository.with_companion(
                [&](Session& companion) { balance = WalletStore::adjust(companion, "anna", kCopper, -price, aoc::test::kSeedMoney); },
                [&] { session.grant_item(static_cast<uint32_t>(slot), ware(item)); });
            return balance;
        };
        check(buy(0x200, 3, 300) == 700, "a buy returns the stored balance");
        check(copper_of(database, "anna") == 700 && repository.load("anna")->backpack.size() == 4,
              "a buy stores the item and the debit together");

        const auto bags = repository.load("anna");
        check(sqlstate_of([&] { buy(0x201, 4, 800); }) == kInsufficientFunds,
              "a buy past the balance is refused with AR001");
        check(copper_of(database, "anna") == 700, "the refused buy left the money");
        const auto after = repository.load("anna");
        check(*after == *bags && !after->backpack.contains(4), "the refused buy left the bags, revision included");

        // The other direction: the companion would succeed but the inventory save fails (stale), so no coin moves.
        InventorySession stale(catalog, repository, "anna", "Fighter", 10);
        InventorySession mover(catalog, repository, "anna", "Fighter", 10);
        mover.grant_item(4, ware(0x202));  // the stored revision moves after `stale` loaded
        check(sqlstate_of([&] {
                  repository.with_companion(
                      [&](Session& companion) { WalletStore::adjust(companion, "anna", kCopper, -100, aoc::test::kSeedMoney); },
                      [&] { stale.grant_item(5, ware(0x203)); });
              }) == kStaleRevision,
              "a buy from a stale session is refused with AR002");
        check(copper_of(database, "anna") == 700, "and takes no coin");
        std::cout << "  [ok] a buy commits the item and the debit together, or neither\n";

        // An instance id cannot be held twice, not even by two characters (migration 29's unique, 23505).
        InventorySession bert(catalog, repository, "bert", "Fighter", 10);
        bert.grant_starting_equipment(new_id);
        check(sqlstate_of([&] { bert.grant_item(0, ware(0x100)); }) == "23505",
              "an instance another character holds raises 23505");
        std::cout << "  [ok] a duplicate instance across characters raises 23505\n";

        // A relog keeps quality (kanban t_d67fa888): a stack bought at each rarity's floor quality (vendors.json's
        // per-rarity listings grant 1/6/16/31/51/71) is stored by item.replace_inventory and loaded back, by a new
        // session as a login makes one, at that quality, not at Common's 1.
        InventorySession buyer(catalog, repository, "bert", "Fighter", 10);
        const std::vector<uint32_t> floors{1, 6, 16, 31, 51, 71};
        for (size_t i = 0; i < floors.size(); ++i) {
            auto stack = ware(0x300 + i);
            stack.creation->quality = floors[i];
            stack.quantity = 25;
            buyer.grant_item(static_cast<uint32_t>(i), stack);
        }
        const InventorySession relogged(catalog, repository, "bert", "Fighter", 10);
        check(relogged.snapshot() == buyer.snapshot(), "a relog loads what was stored");
        const auto loaded = relogged.snapshot();
        for (size_t i = 0; i < floors.size(); ++i) {
            const auto& held = loaded.backpack.at(static_cast<uint32_t>(i));
            check(held.creation && held.creation->quality == floors[i] && held.quantity == 25,
                  "a relog keeps a stack's quality and count");
        }
        std::cout << "  [ok] a relog loads each stack at the quality it was bought at\n";
        std::cout << "test_atomic_purchase: ok\n";
    } catch (const std::exception& error) {
        std::cerr << "test_atomic_purchase: FAILED: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
