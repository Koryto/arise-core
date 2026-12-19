// PostgresInventoryRepository::store_staged and the reads that take a session (load_stored, WalletStore::load): what the
// marketplace worker's store step is made of. The worker owns its own connection and a transaction; the statics must
// store a StagedInventory by the statement `replace` runs, revision guarded (AR002), and touch no member of a
// repository (companion_, reason_, cache_ are not synchronised and the game thread uses them).
//
// Needs AOC_DATABASE_URL and skips without one; a database of its own (OwnDatabase). Every check throws rather than
// assert()s, so a failed one still leaves through OwnDatabase's destructor.
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"

#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::storage::pg;
using namespace aoc::items;

namespace {

constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;
constexpr uint64_t kWare = 0x3002;

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

ItemInstance ware(uint64_t n) { return ItemInstance{id_of(n), {kWare, 0}, ItemCreationState{1, 100.0f, 777}, 1}; }

template <class F>
std::string sqlstate_of(F&& action) {
    try {
        action();
    } catch (const DatabaseError& error) {
        return error.sqlstate().empty() ? "?" : error.sqlstate();
    }
    return "";
}

int64_t count(Database& database, const std::string& sql) {
    return database.session().exec(sql).integer(0, 0);
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_inventory_store_staged: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_inventory_store_staged");
        Database database(owned.url());
        apply_schema(database);
        database.session().exec("insert into characters (id) values ($1)", {"anna"});
        PostgresInventoryRepository repository(database);
        WalletStore wallets(database);
        wallets.adjust("anna", kCopper, 1000, aoc::test::kSeedMoney);

        InventorySnapshot first;
        first.owner_id = "anna";
        first.class_name = "Fighter";
        first.backpack_capacity = 10;
        first.starting_equipment_granted = true;
        first.backpack.emplace(0, ware(0x100));
        first.backpack.emplace(1, ware(0x101));
        first.revision = repository.save_from(first, 0);
        repository.attach("anna");
        const auto cached = repository.load("anna");  // the entry is filled: the statics must leave it alone
        check(cached && cached->backpack.size() == 2, "anna holds two wares");

        // The static read: the stored rows on the caller's session, a character with no inventory is nullopt.
        {
            auto session = database.session();
            const auto read = PostgresInventoryRepository::load_stored(session, "anna");
            check(read && read->revision == first.revision && read->backpack.size() == 2 && read->class_name == "Fighter",
                  "load_stored reads the stored bags on a session");
            check(!PostgresInventoryRepository::load_stored(session, "nobody"), "no inventory is nullopt");
            const auto purse = WalletStore::load(session, "anna");
            check(purse.size() == 1 && purse.at(kCopper) == 1000, "WalletStore::load reads the purse on a session");
        }

        // A listing's store step: the ware leaves the bags and the coin moves, in ONE transaction, with a reason.
        StagedInventory listing{*cached, cached->revision};
        listing.snapshot.backpack.erase(0);
        uint64_t stored = 0;
        {
            auto session = database.session();
            Transaction transaction(session);
            stored = PostgresInventoryRepository::store_staged(session, listing, aoc::storage::pg::ItemTag{aoc::storage::pg::ItemReason::MarketplaceList});
            WalletStore::adjust(session, "anna", kCopper, -200, aoc::test::kSeedMoney);
            transaction.commit();
        }
        check(stored > first.revision, "the revision stored is the next one");
        check(count(database, "select count(*) from inventory_items where character_id = 'anna'") == 1,
              "one ware is left in the bags");
        check(count(database, "select count(*) from item.ledger_entries where reason = 'marketplace_list'") >= 1,
              "the ledger rows carry the reason given");
        check(count(database, "select amount from character_currencies where character_id = 'anna'") == 800,
              "and the coin moved with it");
        check(repository.cache().get("anna")->backpack.size() == 2,
              "the repository's cache was not touched: the caller resyncs it after the commit");
        repository.resync("anna");
        check(repository.load("anna")->backpack.size() == 1 && repository.load("anna")->revision == stored,
              "after resync memory is the database's");

        // Stale: the same staged inventory again. AR002, and the coin written before it in the transaction is undone.
        {
            auto session = database.session();
            Transaction transaction(session);
            WalletStore::adjust(session, "anna", kCopper, -100, aoc::test::kSeedMoney);
            check(sqlstate_of([&] { PostgresInventoryRepository::store_staged(session, listing, std::nullopt); }) ==
                      kStaleRevision,
                  "a staged inventory derived from an old revision is refused with AR002");
        }
        check(count(database, "select amount from character_currencies where character_id = 'anna'") == 800,
              "the refused transaction left the purse as it was");
        check(count(database, "select count(*) from inventory_items where character_id = 'anna'") == 1,
              "and the bags");

        // A debit past the purse after the goods (AR001): the goods are undone with it.
        {
            StagedInventory next{*repository.load("anna"), stored};
            next.snapshot.backpack.clear();
            const auto state = sqlstate_of([&] {
                auto session = database.session();
                Transaction transaction(session);
                PostgresInventoryRepository::store_staged(session, next, std::nullopt);
                WalletStore::adjust(session, "anna", kCopper, -5000, aoc::test::kSeedMoney);
                transaction.commit();
            });
            check(state == kInsufficientFunds, "a debit past the purse is AR001: " + state);
            check(count(database, "select count(*) from inventory_items where character_id = 'anna'") == 1,
                  "and the goods stored before it are undone");
        }

        // No revision, no store: this one is never unconditional.
        {
            auto session = database.session();
            bool refused = false;
            try {
                PostgresInventoryRepository::store_staged(session, StagedInventory{listing.snapshot, std::nullopt},
                                                          std::nullopt);
            } catch (const std::invalid_argument&) {
                refused = true;
            }
            check(refused, "a staged inventory without its revision is refused");
        }
    } catch (const std::exception& error) {
        std::cerr << "test_inventory_store_staged: FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_inventory_store_staged: all checks passed\n";
    return 0;
}
