// The carried crate drop's write block (features/inventory/net/carried_crate_drop.h, CarriedCrateDrop::writes_blocked):
// while the outcome of a crate's transfer off a carrier's back is unknown, nothing writes the carrier's stored
// inventory. Every writer honours it:
//   - PostgresInventoryRepository's save, save_from and save_together (the trade's save) refuse a blocked owner before
//     a statement is sent, every owner of a save_together asked, and store nothing of the trade;
//   - the refusal is one nothing_committed reads as nothing stored, so a refused trade answers that it was not stored;
//   - an owner that is not blocked is stored while another is, and the trade is stored once the block is gone;
//   - store_staged is static and runs on the marketplace worker, which cannot ask: the game thread refuses a blocked
//     owner when it plans the job (GameServer::marketplace_plannable), which each of the three plans calls (pinned in
//     the source).
//
// The source pins need nothing. The repository's checks need AOC_DATABASE_URL and skip without one; a database of
// their own (OwnDatabase). Every check throws rather than assert()s, so a failed one still leaves through
// OwnDatabase's destructor.
#include "items/inventory.h"
#include "items/staging_inventory_repository.h"
#include "net/character/character_persistence.h"
#include "storage/postgres/connection.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"
#include "tests/source_pins.h"

#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::storage::pg;
using namespace aoc::items;

namespace {

constexpr uint64_t kWare = 0x3002;

// PostgresInventoryRepository::check_write's refusal (storage/postgres/inventory_repository.h).
const std::string kBlocked = "The carried crate drop must be reconciled before this inventory write";

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

ItemInstance ware(uint64_t n) { return ItemInstance{id_of(n), {kWare, 0}, ItemCreationState{1, 100.0f, 777}, 1}; }

InventorySnapshot bags_of(const std::string& owner, std::initializer_list<uint64_t> wares) {
    InventorySnapshot snapshot;
    snapshot.owner_id = owner;
    snapshot.class_name = "Fighter";
    snapshot.backpack_capacity = 10;
    snapshot.starting_equipment_granted = true;
    uint32_t slot = 0;
    for (const auto n : wares) snapshot.backpack.emplace(slot++, ware(n));
    return snapshot;
}

int64_t count(Database& database, const std::string& sql) { return database.session().exec(sql).integer(0, 0); }

int64_t items_of(Database& database, const std::string& owner) {
    return count(database, "select count(*) from inventory_items where character_id = '" + owner + "'");
}

uint64_t stored_revision(Database& database, const std::string& owner) {
    auto session = database.session();
    const auto stored = PostgresInventoryRepository::load_stored(session, owner);
    check(stored.has_value(), owner + " has a stored inventory");
    return stored->revision;
}

struct Thrown {
    bool any = false;
    std::string what;
    bool nothing_committed = false;
};

Thrown thrown_by(const std::function<void()>& write) {
    try {
        write();
    } catch (const std::exception& error) {
        return {true, error.what(), aoc::net::CharacterPersistence::nothing_committed(error)};
    }
    return {};
}

void the_marketplace_plan_asks_the_block() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto market =
        source_pins::without_comments(source_pins::read_source(root / "src/net/game_server/marketplace.cpp"));
    const auto between = [&](const char* first, const char* last, const std::string& rule) {
        return source_pins::between(market, first, last, rule);
    };
    check(source_pins::has(between("GameServer::marketplace_plannable(", "GameServer::marketplace_plan_listing(",
                                   "the plan asks the write block"),
                           "carried_crate_drop_.writes_blocked(character)"),
          "the plan asks the write block");
    check(source_pins::has(between("GameServer::marketplace_plan_listing(", "GameServer::marketplace_plan_purchase(",
                                   "a listing is planned through it"),
                           "marketplace_plannable(order.client_key, order.character, true,"),
          "a listing is planned through it");
    check(source_pins::has(between("GameServer::marketplace_plan_purchase(", "GameServer::marketplace_plan_removal(",
                                   "a purchase is planned through it"),
                           "marketplace_plannable(order.client_key, order.buyer, true,"),
          "a purchase is planned through it");
    check(source_pins::has(between("GameServer::marketplace_plan_removal(", "GameServer::marketplace_client_of(",
                                   "a removal is planned through it"),
                           "marketplace_plannable(order.client_key, order.character, false,"),
          "a removal is planned through it");
}

void the_repository_refuses_a_blocked_owner(const char* url) {
    const aoc::test::OwnDatabase owned(url, "aoc_test_inventory_write_block");
    Database database(owned.url());
    apply_schema(database);
    for (const char* id : {"able", "carrier"}) database.session().exec("insert into characters (id) values ($1)", {id});
    PostgresInventoryRepository repository(database);
    std::string blocked;  // the carrier whose crate drop has an unknown outcome; empty while nobody's has
    std::vector<std::string> asked;
    repository.set_write_blocked([&](const std::string& owner) {
        asked.push_back(owner);
        return owner == blocked;
    });
    const auto able_revision = repository.save_from(bags_of("able", {0x200}), 0);
    const auto carrier_revision = repository.save_from(bags_of("carrier", {0x300}), 0);
    blocked = "carrier";

    auto sent = database.statements();
    const auto save = thrown_by([&] { repository.save(bags_of("carrier", {})); });
    check(save.what == kBlocked, "save refuses a blocked owner: " + save.what);
    check(save.nothing_committed, "nothing_committed reads the block's refusal as nothing stored");
    const auto save_from = thrown_by([&] { (void)repository.save_from(bags_of("carrier", {}), carrier_revision); });
    check(save_from.what == kBlocked, "save_from refuses a blocked owner: " + save_from.what);
    check(database.statements() == sent, "neither sent a statement");

    // The trade's save: the carrier alone, and as the receiving side of a trade with able. Owners are taken in
    // owner-id order, so able is asked first and the carrier's block still refuses the whole trade.
    const StagedInventory receives{bags_of("carrier", {0x300, 0x301}), carrier_revision};
    const StagedInventory gives_all{bags_of("able", {}), able_revision};
    asked.clear();
    sent = database.statements();
    const auto alone = thrown_by([&] { (void)repository.save_together({receives}, {}); });
    check(alone.what == kBlocked, "save_together refuses a blocked owner: " + alone.what);
    check(alone.nothing_committed, "a trade refused by the block answers that it was not stored");
    const auto trade = thrown_by([&] { (void)repository.save_together({receives, gives_all}, {}); });
    check(trade.what == kBlocked, "save_together refuses a trade with one blocked side: " + trade.what);
    check(database.statements() == sent, "no statement was sent for either");
    check(asked == std::vector<std::string>{"carrier", "able", "carrier"}, "every owner of a save_together is asked");
    check(items_of(database, "able") == 1 && items_of(database, "carrier") == 1,
          "and neither side of the refused trade changed");

    // An owner that is not blocked is stored while another one is.
    check(repository.save_together({StagedInventory{bags_of("able", {0x200, 0x202}), able_revision}}, {}) ==
              PostgresInventoryRepository::SavedTogether::Committed,
          "save_together stores an owner that is not blocked while another is");
    check(items_of(database, "able") == 2, "able holds both wares");

    // The drop resolved: the trade is stored.
    blocked.clear();
    const StagedInventory gives{bags_of("able", {0x202}), stored_revision(database, "able")};
    check(repository.save_together({receives, gives}, {}) == PostgresInventoryRepository::SavedTogether::Committed,
          "once the drop is resolved the trade is stored");
    check(items_of(database, "able") == 1 && items_of(database, "carrier") == 2, "and both sides were stored");
}

}  // namespace

int main() {
    try {
        the_marketplace_plan_asks_the_block();
        const char* url = std::getenv("AOC_DATABASE_URL");
        if (!url || !*url) {
            std::cout << "test_inventory_write_block: the marketplace pins passed; the repository's checks skipped "
                         "(set AOC_DATABASE_URL to run them)\n";
            return 0;
        }
        the_repository_refuses_a_blocked_owner(url);
    } catch (const std::exception& error) {
        std::cerr << "test_inventory_write_block: FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_inventory_write_block: all checks passed\n";
    return 0;
}
