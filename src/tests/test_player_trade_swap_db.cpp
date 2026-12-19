// The storing of a player trade (docs/player-trade.md section 14, "The stored step", :3127-3184):
// the inventories of two characters, the item-ledger rows they book and both wallets commit in ONE transaction or not
// at all (PostgresInventoryRepository::save_together, CharacterPersistence::store_trade). The sides are staged the way
// the trade's steps stage them -- InventorySession calls on a StagingInventoryRepository -- and stored through
// store_trade. Every case then checks what it claims in two places: the database, read back by a repository of its own
// that has no cache (the inventories, character_currencies, item.ledger_entries, item.instances), and the memory the
// server answers from (the attached repository's cache, the characters' purses, a bot's held inventory).
//
// What that section promises is (a) to (e) below, (d) as two cases: (a) both inventories, both wallets and the ledger
// rows commit together; (b) a purse that cannot pay (AR001) and (c) a stale inventory (AR002) roll all of it back; (d) the
// owners are saved in character-id order, whichever way they are listed (the sides and the staging taker first, the roles
// as in (a)) and whichever of them gives (the roles reversed: the giver has the higher id); (e) a bot's half is applied
// in memory after the commit of the persistent side, and not at all if that fails. The rest pins what store_trade,
// save_together and adjust_copper (on a bot) refuse beyond that, one case each for a swap of two items, a trade of money
// alone, an instance held by a third character and an item moved under its own id, and the transactions whose outcome
// is unknown. The database decides those when it is read again: by the stored inventory of a side that staged one, and
// only without one by the wallets, and the log line of each ending says which of the two decided (the cases pin it).
// A COMMIT that landed with its answer lost is the trade (Done, the bot's half applied, also when a purse in memory had
// drifted from its wallet and also when a wallet cannot be read again, which is then held as not read), one that
// committed nothing is not (Failed, nothing moved). A trade of money alone is decided by its wallets, in both
// directions, while no purse has drifted; one whose wallet says neither is undecided (healed, answered Failed, logged
// as possibly owed), and so are inventories that contradict each other (store_trade's doc comment in
// character_persistence.h, "A transaction that ended in DOUBT", and reread_trade).
//
// An item changes hands the way the trade gives it: the receiver gets it under a new instance id, the offered CreationTime
// kept, unless it joins an equal stack it holds; no id changes owner (docs/player-trade.md:953, :3078-3080). So every case
// that moves an item stages received_as(offered, a new id) for the receiver and checks the ledger rows and the instance
// registry for both ids: the giver's id is gone and the new one is registered once, in the receiver's inventory (nowhere
// for a bot, which has no rows). Two cases hand an inventory an id that another one still holds, on purpose: "an instance
// held by a third character" (a forged collision) and "an item moved under its own id to the owner that sorts first", which
// pins the limit of the two-owner save: item.inventory_items has unique (instance_id), checked at every row, not at the
// commit (schema.h:686), and save_together saves the owners one after the other in owner-id order
// (inventory_repository.cpp:54-56 and :71), so a receiver that sorts before the giver inserts the id while the giver's row
// still stands (23505) and the trade is refused whole.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it (it skips without one). It works in a database of its
// own (aoc::test::OwnDatabase, pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "items/staging_inventory_repository.h"
#include "items/transient_inventory_repository.h"
#include "net/character/character_persistence.h"
#include "net/test_player.h"
#include "net/world_state/world_state.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/character_store.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace aoc::storage::pg;
using namespace aoc::items;

namespace {

using Persistence = aoc::net::CharacterPersistence;
using TradeSide = Persistence::TradeSide;
using TradeStored = Persistence::TradeStored;
using SavedTogether = PostgresInventoryRepository::SavedTogether;
using TradeCompanion = PostgresInventoryRepository::Companion;

constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;           // CurrencyDef Copper
constexpr uint64_t kFighterArchetype = 0x5429e69540ee0138ULL;  // the archetype test_money_writers' character has
constexpr int64_t kOneGold = 10000;                            // docs/player-trade.md:367 -- "1 gold is 10000" copper

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

// What a call threw, told apart exactly: invalid_argument is a logic_error too, and the two mean different things here.
enum class Thrown { Nothing, LogicError, InvalidArgument, Other };

template <class F>
Thrown thrown_by(F&& action) {
    try {
        action();
    } catch (const std::invalid_argument&) {
        return Thrown::InvalidArgument;
    } catch (const std::logic_error&) {
        return Thrown::LogicError;
    } catch (...) {
        return Thrown::Other;
    }
    return Thrown::Nothing;
}

std::string verdict_of(TradeStored stored) {
    switch (stored) {
        case TradeStored::Done: return "Done";
        case TradeStored::NoFunds: return "NoFunds";
        case TradeStored::Stale: return "Stale";
        case TradeStored::Failed: return "Failed";
    }
    return "an unknown verdict";
}

std::string verdict_of(SavedTogether saved) {
    switch (saved) {
        case SavedTogether::Committed: return "Committed";
        case SavedTogether::Stale: return "Stale";
    }
    return "an unknown verdict";
}

// An instance id is 32 lowercase hex digits, not zero (CharacterInventory::restore refuses anything else).
std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

// Each ware has a CreationTime of its own, so that a copy which "keeps the offered CreationTime" (received_as) cannot be
// mistaken for one that was given a default.
ItemInstance ware(uint64_t n) { return ItemInstance{id_of(n), {0x3001, 0}, ItemCreationState{1, 100.0f, 1000 + n}, 1}; }

// What the trade makes of an offered item for its receiver, unless it joins an equal stack the receiver holds: the same
// item under a new instance id, the offered CreationTime (and all else) kept -- docs/player-trade.md:953, :3078-3080. No id
// changes owner: the giver's id is gone from the world once the trade is stored; the new one is the receiver's.
ItemInstance received_as(const ItemInstance& offered, uint64_t new_id) {
    ItemInstance received = offered;
    received.id = id_of(new_id);
    return received;
}

// The last four hex digits of an instance id: how the ledger lines below name an item.
std::string last4(const ItemInstance& item) { return item.id.substr(item.id.size() - 4); }

// The catalog's class records, as test_money_writers builds them.
std::map<std::string, std::vector<StartingItem>> starters() {
    std::map<std::string, std::vector<StartingItem>> records{
        {"Fighter", {StartingItem{EquipSlot::Chest, ItemVariant{0x1001, 0}}}}};
    return records;
}

InventorySnapshot snapshot_of(const std::string& owner, std::map<uint32_t, ItemInstance> items, uint64_t revision = 0) {
    InventorySnapshot snapshot;
    snapshot.owner_id = owner;
    snapshot.class_name = "Fighter";
    snapshot.backpack_capacity = 10;
    snapshot.starting_equipment_granted = !items.empty();
    snapshot.revision = revision;
    snapshot.backpack = std::move(items);
    return snapshot;
}

// An inventory in a line, for the message of a check that failed.
std::string show(const std::optional<InventorySnapshot>& snapshot) {
    if (!snapshot) return "(nothing)";
    std::ostringstream out;
    out << "rev " << snapshot->revision << (snapshot->starting_equipment_granted ? " granted" : " ungranted")
        << " backpack[";
    for (const auto& [slot, item] : snapshot->backpack) out << " " << slot << "=" << last4(item);
    out << " ] equipment[";
    for (const auto& [slot, item] : snapshot->equipment) out << " " << static_cast<int>(slot) << "=" << last4(item);
    out << " ]";
    return out.str();
}

std::string show_all(const std::map<std::string, std::optional<InventorySnapshot>>& all) {
    std::string out;
    for (const auto& entry : all) out += "{" + entry.first + ": " + show(entry.second) + "} ";
    return out;
}

template <class Number>
std::string show_numbers(const std::map<std::string, Number>& all) {
    std::string out;
    for (const auto& entry : all) out += "{" + entry.first + ": " + std::to_string(entry.second) + "} ";
    return out;
}

void expect_inventory(const std::optional<InventorySnapshot>& got, const std::optional<InventorySnapshot>& want,
                      const std::string& what) {
    check(got == want, what + ": it is " + show(got) + ", it must be " + show(want));
}

// What a bot's inventory repository is told, and when: `store_trade` hands the bots' half to it after the commit.
struct WatchedBots final : IInventoryRepository {
    explicit WatchedBots(IInventoryRepository& base_repository) : base(base_repository) {}
    IInventoryRepository& base;
    int saves = 0;
    std::function<void()> on_save;  // runs when a save arrives, before the base is told

    std::optional<InventorySnapshot> load(const std::string& owner) const override { return base.load(owner); }
    void save(const InventorySnapshot& snapshot) override {
        ++saves;
        if (on_save) on_save();
        base.save(snapshot);
    }
};

// The server loses the answer itself, as test_vehicle_unknown_outcome's Fault does: a constraint trigger raises the
// class-57 error at the COMMIT (every trade books a ledger row, so every trade fires it) and the transaction ends with
// nothing stored -- an outcome the connection cannot tell from a COMMIT whose answer was lost. Created only after the
// case has seeded its characters (the seeds book ledger rows too) and dropped when it goes out of scope.
struct RefuseCommit {
    Database& database;
    explicit RefuseCommit(Database& d) : database(d) {
        database.session().exec(
            "create function trade_test_refuse_commit() returns trigger language plpgsql as $$ begin raise exception "
            "'terminating connection due to administrator command' using errcode = '57P01'; end $$");
        database.session().exec(
            "create constraint trigger trade_test_refuse_commit after insert on item.ledger_entries deferrable "
            "initially deferred for each row execute function trade_test_refuse_commit()");
    }
    ~RefuseCommit() {
        try {
            database.session().exec("drop trigger if exists trade_test_refuse_commit on item.ledger_entries");
            database.session().exec("drop function if exists trade_test_refuse_commit()");
        } catch (...) {
        }
    }
    RefuseCommit(const RefuseCommit&) = delete;
    RefuseCommit& operator=(const RefuseCommit&) = delete;
};

// The server cannot read the wallets: the table is renamed, so a statement that names it fails with 42P01 -- a prepared
// one too, Postgres plans it again by name -- and the re-read of a lost answer meets a wallet it cannot read. `hide` runs
// from LostAnswer::after_commit, after the COMMIT, so that only the read that follows the lost answer is refused. The
// name comes back when this goes out of scope, whichever way the case ends, so that a case that fails does not take the
// wallets from the ones after it (the database is shared). Needs the table's owner, as RefuseCommit's trigger does.
struct HiddenWallets {
    Database& database;
    explicit HiddenWallets(Database& d) : database(d) {}
    void hide(Session& session) {
        session.exec("alter table economy.character_currencies rename to character_currencies_hidden");
    }
    ~HiddenWallets() {
        try {
            database.session().exec(
                "alter table if exists economy.character_currencies_hidden rename to character_currencies");
        } catch (...) {
        }
    }
    HiddenWallets(const HiddenWallets&) = delete;
    HiddenWallets& operator=(const HiddenWallets&) = delete;
};

// The log, kept: the lines a live round is read from -- that the outcome was unknown and what the database said when it
// was read again -- are part of what store_trade promises (test_vehicle_unknown_outcome pins them the same way for a
// launch and a purchase). They are also the only thing that tells the decided endings of a lost answer from the undecided
// one when the answer is Failed in both.
struct LogCapture {
    std::ostringstream stream;
    std::shared_ptr<spdlog::logger> previous = spdlog::default_logger();
    LogCapture() {
        auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(stream, true);
        auto logger = std::make_shared<spdlog::logger>("capture", sink);
        logger->set_level(spdlog::level::info);
        logger->set_pattern("%v");
        spdlog::set_default_logger(logger);
    }
    ~LogCapture() { spdlog::set_default_logger(previous); }
    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;
    std::string text() const { return stream.str(); }
    bool says(const std::string& needle) const { return text().find(needle) != std::string::npos; }
};

// A transaction whose answer is lost, made through the hook store_trade runs inside the transaction (`also`: after the
// wallets' adjusts, before its own COMMIT), as test_vehicle_unknown_outcome's purchase (2b) loses one: the hook throws what
// a dying connection throws, a DatabaseError with no SQLSTATE, which CharacterPersistence::nothing_committed does not take
// for a rollback. With `commits_first` the hook COMMITS the transaction itself before it throws -- the COMMIT landed and
// only its answer was lost; a connection killed at that one instant is not something a test can do otherwise. Without
// it nothing is committed, and the transaction is rolled back when save_together's session leaves it. `after_commit` runs
// between the COMMIT and the throw, on the session that committed, and changes what the read that follows will meet
// (HiddenWallets takes the wallets away, an inventory is put back to an older revision); it never runs without
// `commits_first`, where its statements would join the transaction that is about to be rolled back.
struct LostAnswer {
    explicit LostAnswer(bool commits_first) : commits(commits_first) {}
    const bool commits;
    int ran = 0;  // how often the hook ran: a trade that never reached it proves nothing
    std::function<void(Session&)> after_commit;

    std::function<void(Session&)> hook() {
        return [this](Session& session) {
            ++ran;
            if (commits) {
                session.exec("COMMIT");
                if (after_commit) after_commit(session);
            }
            throw DatabaseError("server closed the connection unexpectedly");
        };
    }
};

// Everything a failed trade must not move, read in every place it could show.
struct Observed {
    std::map<std::string, std::optional<InventorySnapshot>> stored;  // the database's inventories
    std::map<std::string, std::optional<InventorySnapshot>> cached;  // the attached repository's entries
    std::map<std::string, std::optional<InventorySnapshot>> held;    // a bot's inventory in memory
    std::map<std::string, int64_t> wallet;                           // the stored Copper (-1: no row)
    std::map<std::string, uint64_t> purse;                           // the Copper in the character's memory
    std::string ledger, registry;                                    // item.ledger_entries and item.instances
};

// One realm per case: a world, the stores and the repositories a server would hold for two characters. The database is
// shared by the cases, so each case uses characters and instance ids of its own.
struct TradeRealm {
    Database& database;
    CharacterStore character_store;
    WalletStore wallets;
    aoc::net::world_state::WorldState world;
    Persistence persistence;
    PostgresInventoryRepository repository;  // the server's: its cache is attached for every player added
    PostgresInventoryRepository elsewhere;   // never attached: reads the true database and can make a REAL stale write
    TransientInventoryRepository transient;  // the bots' inventories; everyone else goes to `repository`
    StartingEquipmentCatalog catalog;

    explicit TradeRealm(Database& db)
        : database(db), character_store(db), wallets(db), world(character_store),
          persistence(db, world, character_store), repository(db), elsewhere(db), transient(repository),
          catalog(starters()) {
        catalog.allow_item(ItemVariant{0x3001, 0});
    }
    TradeRealm(const TradeRealm&) = delete;
    TradeRealm& operator=(const TradeRealm&) = delete;

    // A character with a row, `copper` stored in its wallet, `items` stored (revision 1) before it logs in, its wallet
    // restored unless `restore` is false, and its inventory attached and loaded into the repository's cache.
    void add_player(const std::string& id, int64_t copper, std::map<uint32_t, ItemInstance> items, bool restore = true) {
        CharacterRecord record;
        record.id = id;
        record.name = "Trader " + id;
        record.world_id = "na-east-live-01";
        record.class_name = "Fighter";
        record.race_name = "Kaelar";
        record.gender_name = "Male";
        record.archetype_id = kFighterArchetype;
        record.level = 5;
        character_store.save(record);
        if (copper > 0) wallets.adjust(id, kCopper, copper, aoc::test::kSeedMoney);
        if (!items.empty())
            repository.with_reason({aoc::storage::pg::ItemReason::Pickup}, [&] { repository.save(snapshot_of(id, std::move(items))); });
        check(world.login("conn-" + id, id), id + " must log in");
        if (restore) {
            persistence.restore(id);
            check(persistence.wallet_restored(id) && persistence.copper(id) == static_cast<uint64_t>(copper),
                  id + ": the stored wallet must be restored");
        }
        repository.attach(id);
        repository.load(id);  // fills the entry
    }

    // A bot (WorldState::login_transient, the identity the server's sink builds): no row, an inventory in memory only,
    // a purse in memory only.
    void add_bot(const std::string& id, uint64_t copper, std::map<uint32_t, ItemInstance> items = {}) {
        aoc::net::TestPlayerIdentity bot;
        bot.id = id;
        bot.name = "Bot " + id;
        bot.class_name = "Fighter";
        bot.level = 5;
        check(world.login_transient("bot:" + id, aoc::net::world_identity_of(bot)), id + " must log in as a bot");
        check(!world.persistent(id), id + " must be a transient session");
        check(world.set_currency(id, kCopper, copper), id + ": its purse must be set");
        transient.hold(id);
        if (!items.empty()) transient.save(snapshot_of(id, std::move(items)));
    }

    // ---- the database, read back --------------------------------------------------------------------------------

    std::optional<InventorySnapshot> stored_inventory(const std::string& id) { return elsewhere.load(id); }

    int64_t stored_copper(const std::string& id) {
        const auto rows = database.session().exec(
            "select amount from character_currencies where character_id = $1 and currency_def = $2::bigint",
            {id, std::to_string(kCopper)});
        return rows.empty() ? int64_t{-1} : rows.integer(0, 0);
    }

    std::string text(const std::string& sql, const Parameters& values = {}) {
        const auto rows = database.session().exec(sql, values);
        return rows.empty() ? std::string() : rows.text_or(0, 0, "");
    }

    int64_t number(const std::string& sql, const Parameters& values = {}) {
        return database.session().exec(sql, values).integer(0, 0);
    }

    // The ledger rows a character booked under `reason`, in booking order: "<last 4 of the instance> <quantity>
    // <from>><to> <reason>" -- the instance left a slot ("backpack:0>"), or arrived in one (">backpack:2").
    std::string ledger_rows(const std::string& id, const std::string& reason = "player_trade") {
        return text(
            "select coalesce(string_agg(right(instance_id, 4) || ' ' || quantity || ' ' || moved_from || '>' || "
            "moved_to || ' ' || coalesce(reason, '-'), '; ' order by id), '') from item.ledger_entries "
            "where character_id = $1 and reason = $2::text",
            {id, reason});
    }

    // The instance the ledger says `instance` was made from ("-" when it says none).
    std::string made_from(const std::string& instance) {
        return text("select coalesce(string_agg(coalesce(from_instance, '-'), ',' order by id), 'no row') from item.ledger_entries where instance_id = $1", {instance});
    }

    // The id of the first ledger row the character booked under `reason`: rows are booked in the order the owners are
    // saved, so a lower id is an owner saved earlier in the same transaction.
    int64_t first_ledger_id(const std::string& id, const std::string& reason) {
        return number(
            "select coalesce(min(id), 0) from item.ledger_entries where character_id = $1 and reason = $2::text",
            {id, reason});
    }

    std::string ledger_digest() {
        return text(
            "select coalesce(string_agg(id || ':' || character_id || ':' || instance_id || ':' || quantity || ':' || "
            "moved_from || '>' || moved_to || ':' || coalesce(reason, '-'), ';' order by id), '') "
            "from item.ledger_entries");
    }

    std::string registry_digest() {
        return text("select coalesce(string_agg(instance_id || '@' || location, ';' order by instance_id), '') "
                    "from item.instances");
    }

    // How often the registry says an inventory holds the instance: once for an instance somebody carries, never for one
    // a bot carries (it has no rows).
    int64_t registered_in_inventories(const std::string& instance) {
        return number("select count(*) from item.instances where instance_id = $1 and location = "
                      "'item.inventory_items'",
                      {instance});
    }

    // The characters whose inventory rows hold the instance, comma-separated ("" for none): whose the registry's one
    // 'item.inventory_items' entry for it is (the registry itself names a table, not an owner).
    std::string holders_of(const std::string& instance) {
        return text("select coalesce(string_agg(character_id, ',' order by character_id), '') from item.inventory_items "
                    "where instance_id = $1",
                    {instance});
    }

    uint64_t purse(const std::string& id) { return persistence.copper(id); }

    Observed observe(const std::vector<std::string>& players, const std::vector<std::string>& bots = {}) {
        Observed seen;
        for (const auto& id : players) {
            seen.stored[id] = stored_inventory(id);
            seen.cached[id] = repository.cache().get(id);
            seen.wallet[id] = stored_copper(id);
            seen.purse[id] = purse(id);
        }
        for (const auto& id : bots) {
            seen.stored[id] = stored_inventory(id);
            seen.held[id] = transient.load(id);
            seen.wallet[id] = stored_copper(id);
            seen.purse[id] = purse(id);
        }
        seen.ledger = ledger_digest();
        seen.registry = registry_digest();
        return seen;
    }
};

// `caches` false for a case that resyncs (the entries are then read again, and the case says what they hold);
// `purses` false for a case that heals (the purse in memory is then read again).
void check_unchanged(const Observed& before, const Observed& after, const std::string& what, bool caches = true,
                     bool purses = true) {
    check(after.stored == before.stored, what + ": the stored inventories must be as they were: " +
                                             show_all(after.stored) + "(was " + show_all(before.stored) + ")");
    if (caches)
        check(after.cached == before.cached, what + ": the cached inventories must be as they were: " +
                                                 show_all(after.cached) + "(was " + show_all(before.cached) + ")");
    check(after.held == before.held, what + ": the bots' inventories must be as they were: " + show_all(after.held) +
                                         "(was " + show_all(before.held) + ")");
    check(after.wallet == before.wallet, what + ": the stored wallets must be as they were: " +
                                             show_numbers(after.wallet) + "(was " + show_numbers(before.wallet) + ")");
    if (purses)
        check(after.purse == before.purse, what + ": the purses in memory must be as they were: " +
                                               show_numbers(after.purse) + "(was " + show_numbers(before.purse) + ")");
    check(after.ledger == before.ledger, what + ": the ledger must have no new row: " + after.ledger);
    check(after.registry == before.registry, what + ": the instance registry must be as it was: " + after.registry);
}

// ---- staging, as the trade's steps do it ----------------------------------------------------------------------------

InventorySession session_of(TradeRealm& realm, IInventoryRepository& repository, const std::string& id) {
    return InventorySession(realm.catalog, repository, id, "Fighter", 10);
}

TradeSide side_of(const StagingInventoryRepository& staging, const std::string& id, int64_t copper) {
    TradeSide side;
    side.character_id = id;
    if (const StagedInventory* staged = staging.find(id)) side.inventory = *staged;
    side.copper = copper;
    return side;
}

TradeSide money_side(const std::string& id, int64_t copper) {
    TradeSide side;
    side.character_id = id;
    side.copper = copper;
    return side;
}

// A giver sells one item to a taker for a gold. The giver holds x (slot 0) and one item more, the taker two items; the
// giver is paid, the taker pays, and the taker gets x under a new instance id (received_as). Everything the
// trade must make of them is worked out here, from what the database says after the seeds: both inventories at
// revision 1, the wallets as stored.
struct ItemForGold {
    std::string giver, taker;
    ItemInstance x;         // the giver's item, as offered
    ItemInstance received;  // the taker's copy of it: a NEW instance id, the offered CreationTime kept (received_as)
    InventorySnapshot giver_before, taker_before, giver_after, taker_after;
    uint64_t giver_copper = 0, taker_copper = 0;  // the stored wallets before the trade
};

ItemForGold seed_item_for_gold(TradeRealm& realm, const std::string& giver, const std::string& taker, uint64_t base,
                               int64_t taker_copper = 25000, bool taker_restored = true) {
    ItemForGold trade;
    trade.giver = giver;
    trade.taker = taker;
    trade.giver_copper = 500;
    trade.taker_copper = static_cast<uint64_t>(taker_copper);
    realm.add_player(giver, 500, {{0, ware(base + 1)}, {1, ware(base + 2)}});
    realm.add_player(taker, taker_copper, {{0, ware(base + 3)}, {1, ware(base + 4)}}, taker_restored);
    const auto giver_stored = realm.stored_inventory(giver);
    const auto taker_stored = realm.stored_inventory(taker);
    check(giver_stored && taker_stored && giver_stored->revision == 1 && taker_stored->revision == 1,
          "the seeds must be stored at revision 1");
    trade.giver_before = *giver_stored;
    trade.taker_before = *taker_stored;
    trade.x = trade.giver_before.backpack.at(0);
    trade.received = received_as(trade.x, base + 0x50);
    trade.giver_after = trade.giver_before;
    trade.giver_after.backpack.erase(uint32_t{0});
    trade.giver_after.revision = 2;
    trade.taker_after = trade.taker_before;
    trade.taker_after.backpack.emplace(2, trade.received);
    trade.taker_after.revision = 2;
    return trade;
}

// The steps: the giver gives x up, the taker gets its copy under the new id into slot 2. `taker_first` stages them in the
// other order.
void stage(TradeRealm& realm, const ItemForGold& trade, StagingInventoryRepository& staging,
           bool taker_first = false) {
    const auto give = [&] { session_of(realm, staging, trade.giver).remove_item(trade.x.id); };
    const auto take = [&] { session_of(realm, staging, trade.taker).grant_item(2, trade.received); };
    if (taker_first) {
        take();
        give();
    } else {
        give();
        take();
    }
}

std::vector<TradeSide> gold_sides(const ItemForGold& trade, const StagingInventoryRepository& staging,
                                  bool taker_first = false) {
    const TradeSide give = side_of(staging, trade.giver, kOneGold);
    TradeSide take = side_of(staging, trade.taker, -kOneGold);
    take.from.emplace(trade.received.id, trade.x.id);   // what settle() collects: the taker's new id was made from the giver's instance
    if (taker_first) return std::vector<TradeSide>{take, give};
    return std::vector<TradeSide>{give, take};
}

// A trade of ItemForGold that went through: the database, the cache and the purses all say so.
void check_item_for_gold_done(TradeRealm& realm, const ItemForGold& trade, const std::string& what) {
    const int64_t giver_paid = static_cast<int64_t>(trade.giver_copper) + kOneGold;
    const int64_t taker_left = static_cast<int64_t>(trade.taker_copper) - kOneGold;
    // The database, read back.
    expect_inventory(realm.stored_inventory(trade.giver), trade.giver_after, what + ": the giver's stored inventory");
    expect_inventory(realm.stored_inventory(trade.taker), trade.taker_after, what + ": the taker's stored inventory");
    const int64_t giver_stored = realm.stored_copper(trade.giver);
    const int64_t taker_stored = realm.stored_copper(trade.taker);
    check(giver_stored == giver_paid && taker_stored == taker_left,
          what + ": the stored wallets must be " + std::to_string(giver_paid) + " and " + std::to_string(taker_left) +
              ", they are " + std::to_string(giver_stored) + " and " + std::to_string(taker_stored));
    check(realm.ledger_rows(trade.giver) == last4(trade.x) + " -1 backpack:0> player_trade",
          what + ": the giver's ledger rows are: " + realm.ledger_rows(trade.giver));
    check(realm.ledger_rows(trade.taker) == last4(trade.received) + " 1 >backpack:2 player_trade",
          what + ": the taker's ledger rows are: " + realm.ledger_rows(trade.taker));
    // The ledger's lineage (migration 133): the taker's new instance appeared made from the giver's, and the giver's own row names none.
    check(realm.made_from(trade.received.id) == trade.x.id && realm.made_from(trade.x.id).find(trade.received.id) == std::string::npos,
          what + ": the taker's instance must be booked as made from the giver's, it is: " + realm.made_from(trade.received.id));
    // The registry: the giver's id is gone, and the taker's new id is registered once, in the taker's inventory.
    check(realm.registered_in_inventories(trade.x.id) == 0 && realm.holders_of(trade.x.id).empty(),
          what + ": the giver's instance id must be gone, it is held by '" + realm.holders_of(trade.x.id) + "'");
    check(realm.registered_in_inventories(trade.received.id) == 1 && realm.holders_of(trade.received.id) == trade.taker,
          what + ": the taker's new instance id must be registered once, in the taker's inventory, it is held by '" +
              realm.holders_of(trade.received.id) + "'");
    // The memory: the repository's cache took what was stored, the purses took the stored balances.
    expect_inventory(realm.repository.cache().get(trade.giver), trade.giver_after, what + ": the giver's cache");
    expect_inventory(realm.repository.cache().get(trade.taker), trade.taker_after, what + ": the taker's cache");
    check(realm.purse(trade.giver) == static_cast<uint64_t>(giver_paid) &&
              realm.purse(trade.taker) == static_cast<uint64_t>(taker_left),
          what + ": the purses in memory must be the stored balances, they are " +
              std::to_string(realm.purse(trade.giver)) + " and " + std::to_string(realm.purse(trade.taker)));
    // The owners were saved in owner-id order: the lower id booked its rows first.
    const std::string& lower = trade.giver < trade.taker ? trade.giver : trade.taker;
    const std::string& higher = trade.giver < trade.taker ? trade.taker : trade.giver;
    check(realm.first_ledger_id(lower, "player_trade") < realm.first_ledger_id(higher, "player_trade"),
          what + ": the lower id (" + lower + ") must have been saved before the higher (" + higher + ")");
}

// A player sells one item to a bot for a gold: the player holds x (slot 0) and one item more, the bot holds nothing. The
// bot gets x under a new instance id (received_as).
struct SaleToBot {
    std::string player, bot;
    ItemInstance x;         // the player's item, as offered
    ItemInstance received;  // the bot's copy of it: a NEW instance id, the offered CreationTime kept (received_as)
    InventorySnapshot player_before, player_after;
    uint64_t player_copper = 0, bot_copper = 0;
};

SaleToBot seed_sale_to_bot(TradeRealm& realm, const std::string& player, const std::string& bot, uint64_t base,
                           uint64_t bot_copper = 25000) {
    SaleToBot sale;
    sale.player = player;
    sale.bot = bot;
    sale.player_copper = 500;
    sale.bot_copper = bot_copper;
    realm.add_player(player, 500, {{0, ware(base + 1)}, {1, ware(base + 2)}});
    realm.add_bot(bot, bot_copper);
    const auto stored = realm.stored_inventory(player);
    check(stored && stored->revision == 1, "the seed must be stored at revision 1");
    sale.player_before = *stored;
    sale.x = sale.player_before.backpack.at(0);
    sale.received = received_as(sale.x, base + 0x50);
    sale.player_after = sale.player_before;
    sale.player_after.backpack.erase(uint32_t{0});
    sale.player_after.revision = 2;
    return sale;
}

// The staging repository's base is the TransientInventoryRepository: a bot's inventory is read from memory, everyone
// else's from the real repository behind it.
void stage_sale(TradeRealm& realm, const SaleToBot& sale, StagingInventoryRepository& staging) {
    session_of(realm, staging, sale.player).remove_item(sale.x.id);
    session_of(realm, staging, sale.bot).grant_item(2, sale.received);
}

std::vector<TradeSide> sale_sides(const SaleToBot& sale, const StagingInventoryRepository& staging) {
    return std::vector<TradeSide>{side_of(staging, sale.player, kOneGold), side_of(staging, sale.bot, -kOneGold)};
}

// A trade the gates refuse: Failed, not one statement sent, nobody's half written, nothing moved anywhere.
void expect_refused(TradeRealm& realm, const std::vector<TradeSide>& sides, const std::vector<std::string>& players,
                    const std::string& what, const std::vector<std::string>& bot_ids = {}) {
    WatchedBots bots(realm.transient);
    const auto before = realm.observe(players, bot_ids);
    const uint64_t first = realm.database.statements();
    const auto stored = realm.persistence.store_trade(realm.repository, bots, sides);
    const uint64_t sent = realm.database.statements() - first;
    check(stored == TradeStored::Failed, what + ": the trade must be Failed, it was " + verdict_of(stored));
    check(sent == 0, what + ": nothing may be sent to the database, " + std::to_string(sent) + " statements were");
    check(bots.saves == 0, what + ": no bot's half may be written");
    check_unchanged(before, realm.observe(players, bot_ids), what);
}

// ======================================================================================================================
// the cases (a) to (e) of the header
// ======================================================================================================================

// (a) A's item goes to B and B's 1 gold goes to A, in one commit: both inventories, both balances and the ledger.
void item_for_gold(Database& database) {
    TradeRealm realm(database);
    const auto trade = seed_item_for_gold(realm, "ta-a", "ta-b", 0x100);
    StagingInventoryRepository staging(realm.repository);
    stage(realm, trade, staging);
    check(staging.staged().size() == 2 && realm.stored_inventory(trade.giver) == trade.giver_before &&
              realm.stored_inventory(trade.taker) == trade.taker_before,
          "(a) staging must record both sides and write nothing");
    const auto sides = gold_sides(trade, staging);
    const uint64_t first = database.statements();
    const auto stored = realm.persistence.store_trade(realm.repository, realm.transient, sides);
    const uint64_t sent = database.statements() - first;
    check(stored == TradeStored::Done, "(a) the trade must be stored, it was " + verdict_of(stored));
    check(sent == 6, "(a) BEGIN, two inventory replaces, two wallet adjusts and COMMIT are six statements of ONE "
                     "transaction, " + std::to_string(sent) + " were sent");
    check_item_for_gold_done(realm, trade, "(a)");
}

// (b) B's adjust fails with AR001: both inventories, balances, ledger rows and caches are unchanged. The same sides then
// go through once the stored purse can pay, which also shows the staged records are still good.
void purse_cannot_pay(Database& database) {
    TradeRealm realm(database);
    auto trade = seed_item_for_gold(realm, "tb-a", "tb-b", 0x200, 5000);
    // The taker's stored purse (5000) cannot pay the 10000; its purse in memory has drifted to a figure that could, so
    // that only the database refuses, and a trade that adopted or believed memory would show.
    check(realm.world.set_currency(trade.taker, kCopper, 99999), "(b) the taker's purse in memory must be set");
    StagingInventoryRepository staging(realm.repository);
    stage(realm, trade, staging);
    const auto sides = gold_sides(trade, staging);
    const std::vector<std::string> players{trade.giver, trade.taker};
    const auto before = realm.observe(players);
    const auto refused = realm.persistence.store_trade(realm.repository, realm.transient, sides);
    check(refused == TradeStored::NoFunds,
          "(b) a purse that cannot pay is NoFunds (AR001), it was " + verdict_of(refused));
    check_unchanged(before, realm.observe(players), "(b)");
    check(realm.stored_copper(trade.giver) == 500 && realm.stored_copper(trade.taker) == 5000 &&
              realm.purse(trade.taker) == uint64_t{99999},
          "(b) the giver's credit, which ran before the taker's debit, must be rolled back with it");
    check(realm.ledger_rows(trade.giver) == "" && realm.ledger_rows(trade.taker) == "",
          "(b) a refused trade books no 'player_trade' ledger row");

    realm.wallets.adjust(trade.taker, kCopper, 6000, aoc::test::kSeedMoney);  // stored 11000
    trade.taker_copper = 11000;
    const auto again = realm.persistence.store_trade(realm.repository, realm.transient, sides);
    check(again == TradeStored::Done, "(b) the same sides must go through once the stored purse can pay, they were " +
                                          verdict_of(again));
    check_item_for_gold_done(realm, trade, "(b) retried");
}

// (c) B's revision is stale (AR002), made stale by a REAL write between the load and the trade: nothing changes and
// both owners are resynced.
void stale_revision(Database& database) {
    TradeRealm realm(database);
    auto trade = seed_item_for_gold(realm, "tc-a", "tc-b", 0x300);
    StagingInventoryRepository staging(realm.repository);
    stage(realm, trade, staging);
    const auto sides = gold_sides(trade, staging);

    // Another writer saves the taker after the load: a second repository with a cache of its own, and a save that
    // names no revision, so the stored one moves to 2.
    const ItemInstance bystander_item = ware(0x309);
    InventorySnapshot written = trade.taker_before;
    written.backpack.emplace(5, bystander_item);
    realm.elsewhere.save(written);
    InventorySnapshot taker_now = trade.taker_before;
    taker_now.backpack.emplace(5, bystander_item);
    taker_now.revision = 2;
    expect_inventory(realm.stored_inventory(trade.taker), taker_now, "(c) the bystander's save");

    // The giver's entry is emptied, so that a resync of the giver (whose own revision is current) shows as a refilled
    // entry; the taker's entry still holds revision 1.
    realm.repository.attach(trade.giver);
    const std::vector<std::string> players{trade.giver, trade.taker};
    const auto before = realm.observe(players);
    check(!before.cached.at(trade.giver) && before.cached.at(trade.taker) == trade.taker_before,
          "(c) before: the giver's entry must be empty and the taker's the old inventory");

    const auto stale = realm.persistence.store_trade(realm.repository, realm.transient, sides);
    check(stale == TradeStored::Stale, "(c) a stale revision is Stale, it was " + verdict_of(stale));
    const auto after = realm.observe(players);
    check_unchanged(before, after, "(c)", /*caches=*/false);
    expect_inventory(after.stored.at(trade.giver), trade.giver_before, "(c) the giver in the database");
    expect_inventory(after.stored.at(trade.taker), taker_now, "(c) the taker in the database");
    expect_inventory(after.cached.at(trade.giver), trade.giver_before,
                     "(c) the giver's entry must be read again from the database");
    expect_inventory(after.cached.at(trade.taker), taker_now,
                     "(c) the taker's entry must be read again from the database");
    check(realm.ledger_rows(trade.giver) == "" && realm.ledger_rows(trade.taker) == "",
          "(c) a stale trade books no 'player_trade' ledger row");

    // The sides are worked out again from the resynced entries, and now they go through.
    StagingInventoryRepository again(realm.repository);
    session_of(realm, again, trade.giver).remove_item(trade.x.id);
    session_of(realm, again, trade.taker).grant_item(2, trade.received);
    const auto retried = realm.persistence.store_trade(realm.repository, realm.transient, gold_sides(trade, again));
    check(retried == TradeStored::Done, "(c) the sides staged again must go through, they were " + verdict_of(retried));
    trade.taker_after = taker_now;
    trade.taker_after.backpack.emplace(2, trade.received);
    trade.taker_after.revision = 3;
    check_item_for_gold_done(realm, trade, "(c) retried");
}

// (d) The owners in the other order give the same result -- the list order: the taker staged and listed first, the
// roles as in (a). The roles reversed is the next case.
void listed_taker_first(Database& database) {
    TradeRealm realm(database);
    const auto trade = seed_item_for_gold(realm, "td-a", "td-b", 0x400);
    StagingInventoryRepository staging(realm.repository);
    stage(realm, trade, staging, /*taker_first=*/true);
    const auto sides = gold_sides(trade, staging, /*taker_first=*/true);
    check(staging.staged().front().snapshot.owner_id == trade.taker && sides.front().character_id == trade.taker,
          "(d) the taker must be staged and listed first");
    const auto stored = realm.persistence.store_trade(realm.repository, realm.transient, sides);
    check(stored == TradeStored::Done, "(d) the trade must be stored, it was " + verdict_of(stored));
    check_item_for_gold_done(realm, trade, "(d) the taker listed first");
}

// (d) The owners in the other order give the same result -- the roles: here the giver has the HIGHER id, so save_together
// saves the taker first, and what it inserts for the taker is the item's new instance id (received_as).
void roles_reversed(Database& database) {
    TradeRealm realm(database);
    const auto trade = seed_item_for_gold(realm, "tx-b", "tx-a", 0x500);  // the giver "tx-b" sorts after the taker "tx-a"
    StagingInventoryRepository staging(realm.repository);
    stage(realm, trade, staging);
    const auto sides = gold_sides(trade, staging);
    const auto stored = realm.persistence.store_trade(realm.repository, realm.transient, sides);
    check(stored == TradeStored::Done,
          "(d) the roles reversed (the giver has the HIGHER id) must give the same result as (a), the trade was " +
              verdict_of(stored));
    check_item_for_gold_done(realm, trade, "(d) the roles reversed");
}

// Two items swapped, nothing else: each owner gives one up and gets a copy of the other's, under a new instance id.
// Beyond (a) to (e): each owner inserts an id nobody holds, so neither of them meets a row the other still has to delete.
void two_way_swap(Database& database) {
    TradeRealm realm(database);
    realm.add_player("ts-a", 0, {{0, ware(0x601)}, {1, ware(0x602)}});
    realm.add_player("ts-b", 0, {{0, ware(0x603)}, {1, ware(0x604)}});
    const auto a_before = realm.stored_inventory("ts-a");
    const auto b_before = realm.stored_inventory("ts-b");
    check(a_before && b_before, "the swap's seeds must be stored");
    const ItemInstance x = a_before->backpack.at(0);     // A gives x and gets a copy of y
    const ItemInstance y = b_before->backpack.at(0);     // B gives y and gets a copy of x
    const ItemInstance x_for_b = received_as(x, 0x651);  // the copies: new instance ids, the offered CreationTimes kept
    const ItemInstance y_for_a = received_as(y, 0x652);
    InventorySnapshot a_after = *a_before;
    a_after.backpack[0] = y_for_a;
    a_after.revision = 2;
    InventorySnapshot b_after = *b_before;
    b_after.backpack[0] = x_for_b;
    b_after.revision = 2;

    StagingInventoryRepository staging(realm.repository);
    InventorySession::Grant gets_y;
    gets_y.slot = 0;
    gets_y.item = y_for_a;
    InventorySession::Grant gets_x;
    gets_x.slot = 0;
    gets_x.item = x_for_b;
    session_of(realm, staging, "ts-a").take_and_grant({}, {gets_y}, {x.id});
    session_of(realm, staging, "ts-b").take_and_grant({}, {gets_x}, {y.id});
    const std::vector<TradeSide> sides{side_of(staging, "ts-a", 0), side_of(staging, "ts-b", 0)};
    const uint64_t first = database.statements();
    const auto stored = realm.persistence.store_trade(realm.repository, realm.transient, sides);
    const uint64_t sent = database.statements() - first;
    check(stored == TradeStored::Done, "a swap of two items must be stored, the trade was " + verdict_of(stored));
    check(sent == 4, "BEGIN, two inventory replaces and COMMIT are four statements, " + std::to_string(sent) + " were sent");
    expect_inventory(realm.stored_inventory("ts-a"), a_after, "the swap: A in the database");
    expect_inventory(realm.stored_inventory("ts-b"), b_after, "the swap: B in the database");
    expect_inventory(realm.repository.cache().get("ts-a"), a_after, "the swap: A's cache");
    expect_inventory(realm.repository.cache().get("ts-b"), b_after, "the swap: B's cache");
    // The ledger books the instances that were there first, then the new ones (item.replace_inventory).
    check(realm.ledger_rows("ts-a") ==
              last4(x) + " -1 backpack:0> player_trade; " + last4(y_for_a) + " 1 >backpack:0 player_trade",
          "the swap: A's ledger rows are: " + realm.ledger_rows("ts-a"));
    check(realm.ledger_rows("ts-b") ==
              last4(y) + " -1 backpack:0> player_trade; " + last4(x_for_b) + " 1 >backpack:0 player_trade",
          "the swap: B's ledger rows are: " + realm.ledger_rows("ts-b"));
    // The registry: both ids that were given up are gone, and each new id is registered once, in its receiver's inventory.
    check(realm.registered_in_inventories(x.id) == 0 && realm.registered_in_inventories(y.id) == 0 &&
              realm.holders_of(x.id).empty() && realm.holders_of(y.id).empty(),
          "the swap: the ids that were given up must be gone");
    check(realm.registered_in_inventories(x_for_b.id) == 1 && realm.holders_of(x_for_b.id) == "ts-b" &&
              realm.registered_in_inventories(y_for_a.id) == 1 && realm.holders_of(y_for_a.id) == "ts-a",
          "the swap: each new id must be registered once, in its receiver's inventory");
}

// (e) One persistent owner and one transient owner: the transient half changes only after the commit.
void sale_to_a_bot(Database& database) {
    TradeRealm realm(database);
    const auto sale = seed_sale_to_bot(realm, "te1-p", "te1-bot", 0x700);
    StagingInventoryRepository staging(realm.transient);
    stage_sale(realm, sale, staging);
    const auto sides = sale_sides(sale, staging);
    WatchedBots bots(realm.transient);
    const std::vector<std::string> players{sale.player}, bot_ids{sale.bot};
    const auto before = realm.observe(players, bot_ids);
    check(!before.held.at(sale.bot) && before.purse.at(sale.bot) == sale.bot_copper,
          "(e) before: the bot holds nothing and its purse is " + std::to_string(sale.bot_copper));

    // What the world looks like at the moment the bot's half is written: the player's rows are committed already, the
    // bot's purse and inventory are still as they were.
    const uint64_t first = database.statements();
    uint64_t sent_by_then = 0;
    std::optional<InventorySnapshot> player_then, held_then;
    int64_t player_wallet_then = -2;
    uint64_t bot_purse_then = 0;
    bots.on_save = [&] {
        sent_by_then = database.statements() - first;
        player_then = realm.stored_inventory(sale.player);
        player_wallet_then = realm.stored_copper(sale.player);
        bot_purse_then = realm.purse(sale.bot);
        held_then = realm.transient.load(sale.bot);
    };
    const auto stored = realm.persistence.store_trade(realm.repository, bots, sides);
    check(stored == TradeStored::Done, "(e) the sale must be stored, it was " + verdict_of(stored));
    check(bots.saves == 1, "(e) the bot's inventory must be saved once, it was saved " + std::to_string(bots.saves) + " times");
    check(sent_by_then == 4, "(e) BEGIN, the player's replace, the player's adjust and COMMIT -- four statements -- must "
                             "all be sent before the bot's half is written, " + std::to_string(sent_by_then) + " were");
    expect_inventory(player_then, sale.player_after, "(e) the player's rows when the bot's half was written");
    check(player_wallet_then == int64_t{500} + kOneGold,
          "(e) the player's stored wallet when the bot's half was written is " + std::to_string(player_wallet_then));
    check(bot_purse_then == sale.bot_copper && !held_then,
          "(e) the bot's purse and inventory must still be the old ones when its half is written");

    // The player's half: the database and the memory.
    const int64_t player_paid = int64_t{500} + kOneGold;
    expect_inventory(realm.stored_inventory(sale.player), sale.player_after, "(e) the player in the database");
    check(realm.stored_copper(sale.player) == player_paid && realm.purse(sale.player) == static_cast<uint64_t>(player_paid),
          "(e) the player's wallet, stored and in memory, must be " + std::to_string(player_paid));
    check(realm.ledger_rows(sale.player) == last4(sale.x) + " -1 backpack:0> player_trade",
          "(e) the player's ledger rows are: " + realm.ledger_rows(sale.player));
    expect_inventory(realm.repository.cache().get(sale.player), sale.player_after, "(e) the player's cache");
    check(realm.registered_in_inventories(sale.x.id) == 0 && realm.registered_in_inventories(sale.received.id) == 0,
          "(e) the item is a bot's now: no inventory may register it, under either id");
    // The bot's half: memory only, the item under its new id.
    expect_inventory(realm.transient.load(sale.bot), snapshot_of(sale.bot, {{2, sale.received}}, 1),
                     "(e) the bot's held inventory");
    check(realm.purse(sale.bot) == sale.bot_copper - static_cast<uint64_t>(kOneGold),
          "(e) the bot's purse must be " + std::to_string(sale.bot_copper - static_cast<uint64_t>(kOneGold)) +
              ", it is " + std::to_string(realm.purse(sale.bot)));
    check(realm.stored_copper(sale.bot) == -1 && !realm.stored_inventory(sale.bot),
          "(e) a bot has no wallet row and no inventory rows");
}

// (e) ... and not at all if the commit fails: a bot sells an item to a player who cannot pay it from the stored purse.
void purchase_from_a_bot(Database& database) {
    TradeRealm realm(database);
    const std::string player = "te2-p", bot = "te2-bot";
    realm.add_player(player, 5000, {{0, ware(0x801)}});
    realm.add_bot(bot, 25000, {{0, ware(0x802)}, {1, ware(0x803)}});
    const auto player_before = realm.stored_inventory(player);
    const auto held_before = realm.transient.load(bot);
    check(player_before && held_before, "(e) the seeds must be stored");
    const ItemInstance y = held_before->backpack.at(0);
    const ItemInstance y_for_player = received_as(y, 0x850);  // the player's copy: a new instance id, the CreationTime kept
    InventorySnapshot player_after = *player_before;
    player_after.backpack.emplace(2, y_for_player);
    player_after.revision = 2;
    InventorySnapshot held_after = *held_before;
    held_after.backpack.erase(uint32_t{0});
    held_after.revision = 1;
    // The stored purse (5000) cannot pay the 10000; memory says it can.
    check(realm.world.set_currency(player, kCopper, 99999), "(e) the player's purse in memory must be set");

    StagingInventoryRepository staging(realm.transient);
    session_of(realm, staging, bot).remove_item(y.id);
    session_of(realm, staging, player).grant_item(2, y_for_player);
    const std::vector<TradeSide> sides{side_of(staging, bot, kOneGold), side_of(staging, player, -kOneGold)};
    WatchedBots bots(realm.transient);
    const std::vector<std::string> players{player}, bot_ids{bot};
    const auto before = realm.observe(players, bot_ids);
    const auto refused = realm.persistence.store_trade(realm.repository, bots, sides);
    check(refused == TradeStored::NoFunds, "(e) the commit that fails must be NoFunds, it was " + verdict_of(refused));
    check(bots.saves == 0, "(e) the bot's half must not be written when the commit failed");
    check_unchanged(before, realm.observe(players, bot_ids), "(e) a commit that fails");
    expect_inventory(realm.transient.load(bot), held_before, "(e) the bot's held inventory after the failed commit");

    // With the stored purse topped up the same sides go through, and then the bot's half follows.
    realm.wallets.adjust(player, kCopper, 6000, aoc::test::kSeedMoney);  // stored 11000
    const auto done = realm.persistence.store_trade(realm.repository, bots, sides);
    check(done == TradeStored::Done, "(e) the same sides must go through once the stored purse can pay, they were " +
                                         verdict_of(done));
    check(bots.saves == 1, "(e) the bot's half must be written once, after the commit");
    expect_inventory(realm.stored_inventory(player), player_after, "(e) the player in the database");
    expect_inventory(realm.repository.cache().get(player), player_after, "(e) the player's cache");
    check(realm.stored_copper(player) == 1000 && realm.purse(player) == uint64_t{1000},
          "(e) the player's wallet, stored and in memory, must be 1000");
    check(realm.ledger_rows(player) == last4(y_for_player) + " 1 >backpack:2 player_trade",
          "(e) the player's ledger rows are: " + realm.ledger_rows(player));
    // The bot's own id was never registered (a bot has no rows); the player's new id is, once, in the player's inventory.
    check(realm.registered_in_inventories(y.id) == 0 && realm.registered_in_inventories(y_for_player.id) == 1 &&
              realm.holders_of(y_for_player.id) == player,
          "(e) the player's new instance id must be registered once, in the player's inventory");
    expect_inventory(realm.transient.load(bot), held_after, "(e) the bot's held inventory");
    check(realm.purse(bot) == uint64_t{35000}, "(e) the bot's purse must be 35000, it is " + std::to_string(realm.purse(bot)));
}

// (e) A stale persistent side leaves the bot's half unwritten.
void stale_player_and_a_bot(Database& database) {
    TradeRealm realm(database);
    const auto sale = seed_sale_to_bot(realm, "te3-p", "te3-bot", 0x900);
    StagingInventoryRepository staging(realm.transient);
    stage_sale(realm, sale, staging);
    const auto sides = sale_sides(sale, staging);
    const ItemInstance bystander_item = ware(0x909);
    InventorySnapshot written = sale.player_before;
    written.backpack.emplace(5, bystander_item);
    realm.elsewhere.save(written);  // a REAL write: the stored revision is 2, the cache's entry still holds 1
    InventorySnapshot player_now = sale.player_before;
    player_now.backpack.emplace(5, bystander_item);
    player_now.revision = 2;

    WatchedBots bots(realm.transient);
    const std::vector<std::string> players{sale.player}, bot_ids{sale.bot};
    const auto before = realm.observe(players, bot_ids);
    const auto stale = realm.persistence.store_trade(realm.repository, bots, sides);
    check(stale == TradeStored::Stale, "(e) a stale player is Stale, it was " + verdict_of(stale));
    check(bots.saves == 0, "(e) the bot's half must not be written");
    const auto after = realm.observe(players, bot_ids);
    check_unchanged(before, after, "(e) a stale player", /*caches=*/false);
    expect_inventory(after.stored.at(sale.player), player_now, "(e) the player in the database");
    expect_inventory(after.cached.at(sale.player), player_now, "(e) the player's entry must be read again");
    check(realm.purse(sale.bot) == sale.bot_copper && !realm.transient.load(sale.bot),
          "(e) the bot must keep its purse and its empty inventory");
}

// (e) A bot that cannot pay from its purse in memory is refused before anything is stored: nothing can refuse it later.
void bot_cannot_pay(Database& database) {
    TradeRealm realm(database);
    const auto sale = seed_sale_to_bot(realm, "te4-p", "te4-bot", 0xa00, /*bot_copper=*/5000);
    StagingInventoryRepository staging(realm.transient);
    stage_sale(realm, sale, staging);
    const auto sides = sale_sides(sale, staging);
    WatchedBots bots(realm.transient);
    const std::vector<std::string> players{sale.player}, bot_ids{sale.bot};
    const auto before = realm.observe(players, bot_ids);
    const uint64_t first = database.statements();
    const auto refused = realm.persistence.store_trade(realm.repository, bots, sides);
    const uint64_t sent = database.statements() - first;
    check(refused == TradeStored::NoFunds, "(e) a bot that cannot pay is NoFunds, it was " + verdict_of(refused));
    check(sent == 0 && bots.saves == 0, "(e) nothing may be sent or written, " + std::to_string(sent) + " statements were sent");
    check_unchanged(before, realm.observe(players, bot_ids), "(e) a bot that cannot pay");
}

// ======================================================================================================================
// what store_trade refuses beyond (a) to (e): Failed, nothing sent to the database
// ======================================================================================================================

void refuses_a_ghost(Database& database) {
    TradeRealm realm(database);
    const auto trade = seed_item_for_gold(realm, "tr1-a", "tr1-b", 0xb00);
    StagingInventoryRepository staging(realm.repository);
    stage(realm, trade, staging);
    // The first side is sound; the second is no character of this world.
    const std::vector<TradeSide> sides{side_of(staging, trade.giver, kOneGold), money_side("tr1-ghost", -kOneGold)};
    expect_refused(realm, sides, {trade.giver, trade.taker}, "a side that is not a character in the world");
}

void refuses_a_duplicate(Database& database) {
    TradeRealm realm(database);
    const auto trade = seed_item_for_gold(realm, "tr2-a", "tr2-b", 0xc00);
    StagingInventoryRepository staging(realm.repository);
    stage(realm, trade, staging);
    const TradeSide giver = side_of(staging, trade.giver, kOneGold);
    expect_refused(realm, std::vector<TradeSide>{giver, giver}, {trade.giver, trade.taker}, "a side listed twice");
}

void refuses_crossed_inventories(Database& database) {
    TradeRealm realm(database);
    const auto trade = seed_item_for_gold(realm, "tr3-a", "tr3-b", 0xd00);
    StagingInventoryRepository staging(realm.repository);
    stage(realm, trade, staging);
    // The giver's side carries the inventory that was staged for the taker.
    TradeSide crossed;
    crossed.character_id = trade.giver;
    crossed.inventory = *staging.find(trade.taker);
    crossed.copper = kOneGold;
    expect_refused(realm, std::vector<TradeSide>{crossed, side_of(staging, trade.taker, -kOneGold)},
                   {trade.giver, trade.taker}, "an inventory staged for another owner");
}

void refuses_an_unrestored_wallet(Database& database) {
    TradeRealm realm(database);
    const auto trade = seed_item_for_gold(realm, "tr4-a", "tr4-b", 0xe00, 25000, /*taker_restored=*/false);
    check(realm.persistence.wallet_restored(trade.giver) && !realm.persistence.wallet_restored(trade.taker),
          "only the taker's wallet is unrestored");
    StagingInventoryRepository staging(realm.repository);
    stage(realm, trade, staging);
    expect_refused(realm, gold_sides(trade, staging), {trade.giver, trade.taker},
                   "a persistent side whose wallet was not restored");
}

// A stored wallet is a signed bigint: no purse in memory is made that none could hold.
void refuses_a_bot_credit_overflow(Database& database) {
    TradeRealm realm(database);
    realm.add_player("tr5-p", 500, {});
    realm.add_bot("tr5-bot", static_cast<uint64_t>(INT64_MAX) - 5);
    expect_refused(realm, std::vector<TradeSide>{money_side("tr5-p", -10), money_side("tr5-bot", 10)}, {"tr5-p"},
                   "a bot credit past what a wallet holds", {"tr5-bot"});
}

// ======================================================================================================================
// save_together itself
// ======================================================================================================================

// The owners are saved in owner-id order whatever order they are given in: the taker, the higher id, is passed first. An
// unsorted run would book the taker's rows first, and the ledger ids tell which owner was written first.
void save_together_sorts(Database& database) {
    TradeRealm realm(database);
    const auto trade = seed_item_for_gold(realm, "tt1-a", "tt1-b", 0xf00);
    StagingInventoryRepository staging(realm.repository);
    stage(realm, trade, staging);
    std::vector<StagedInventory> owners{*staging.find(trade.taker), *staging.find(trade.giver)};
    SavedTogether saved = SavedTogether::Stale;
    const uint64_t first = database.statements();
    realm.repository.with_reason({aoc::storage::pg::ItemReason::PlayerTrade}, [&] { saved = realm.repository.save_together(owners, TradeCompanion()); });
    const uint64_t sent = database.statements() - first;
    check(saved == SavedTogether::Committed, "save_together must store the owners passed in descending id order, it was " +
                                                 verdict_of(saved));
    check(sent == 4, "BEGIN, two replaces and COMMIT are four statements, " + std::to_string(sent) + " were sent");
    expect_inventory(realm.stored_inventory(trade.giver), trade.giver_after, "the giver in the database");
    expect_inventory(realm.stored_inventory(trade.taker), trade.taker_after, "the taker in the database");
    expect_inventory(realm.repository.cache().get(trade.giver), trade.giver_after, "the giver's cache");
    expect_inventory(realm.repository.cache().get(trade.taker), trade.taker_after, "the taker's cache");
    check(realm.ledger_rows(trade.giver, "player_trade") == last4(trade.x) + " -1 backpack:0> player_trade" &&
              realm.ledger_rows(trade.taker, "player_trade") == last4(trade.received) + " 1 >backpack:2 player_trade",
          "the ledger rows carry the reason of with_reason: " + realm.ledger_rows(trade.giver, "player_trade") + " / " +
              realm.ledger_rows(trade.taker, "player_trade"));
    check(realm.first_ledger_id(trade.giver, "player_trade") < realm.first_ledger_id(trade.taker, "player_trade"),
          "the lower id must have been saved first");
    check(realm.stored_copper(trade.giver) == 500 && realm.stored_copper(trade.taker) == 25000,
          "an empty companion moves no wallet");
}

void save_together_repeated_owner(Database& database) {
    TradeRealm realm(database);
    const auto trade = seed_item_for_gold(realm, "tt2-a", "tt2-b", 0x1000);
    StagingInventoryRepository staging(realm.repository);
    stage(realm, trade, staging);
    const std::vector<std::string> players{trade.giver, trade.taker};
    const auto before = realm.observe(players);
    std::vector<StagedInventory> twice{*staging.find(trade.giver), *staging.find(trade.giver)};
    const uint64_t first = database.statements();
    const Thrown thrown = thrown_by([&] { realm.repository.save_together(twice, TradeCompanion()); });
    const uint64_t sent = database.statements() - first;
    check(thrown == Thrown::InvalidArgument, "an owner twice must throw std::invalid_argument (Thrown " +
                                                 std::to_string(static_cast<int>(thrown)) + ")");
    check(sent == 0, "an owner twice must be refused before any statement, " + std::to_string(sent) + " were sent");
    check_unchanged(before, realm.observe(players), "an owner twice");
}

void save_together_pending_companion(Database& database) {
    TradeRealm realm(database);
    const auto trade = seed_item_for_gold(realm, "tt3-a", "tt3-b", 0x1100);
    StagingInventoryRepository staging(realm.repository);
    stage(realm, trade, staging);
    const std::vector<std::string> players{trade.giver, trade.taker};
    const std::vector<StagedInventory> owners{*staging.find(trade.giver), *staging.find(trade.taker)};
    const auto before = realm.observe(players);
    bool ran = false;
    Thrown refusal = Thrown::Nothing;
    Observed inside;
    // The pending companion would be dropped by save_together and reported after the commit: the call is refused. The
    // operation then makes its own save, which consumes the companion, as with_companion demands.
    realm.repository.with_companion(
        [&](Session& session) {
            ran = true;
            WalletStore::adjust(session, trade.giver, kCopper, 7, aoc::test::kSeedMoney);
        },
        [&] {
            refusal = thrown_by([&] { realm.repository.save_together(owners, TradeCompanion()); });
            inside = realm.observe(players);
            realm.repository.save(*realm.stored_inventory(trade.giver));
        });
    check(refusal == Thrown::LogicError, "save_together while a with_companion is pending must throw std::logic_error "
                                         "(Thrown " + std::to_string(static_cast<int>(refusal)) + ")");
    check_unchanged(before, inside, "save_together while a with_companion is pending");
    check(ran && realm.stored_copper(trade.giver) == 507,
          "the pending companion must still run, with the operation's own save: the giver's wallet is " +
              std::to_string(realm.stored_copper(trade.giver)));
}

// No owner at all is allowed: the companion then runs alone in a transaction (a trade of money alone is stored so).
void save_together_companion_alone(Database& database) {
    TradeRealm realm(database);
    realm.add_player("tt4-a", 500, {});
    const std::vector<std::string> players{"tt4-a"};
    const auto before = realm.observe(players);
    const uint64_t first = database.statements();
    const auto saved = realm.repository.save_together(std::vector<StagedInventory>{}, [&](Session& session) {
        WalletStore::adjust(session, "tt4-a", kCopper, 7, aoc::test::kSeedMoney);
    });
    const uint64_t sent = database.statements() - first;
    check(saved == SavedTogether::Committed, "a companion alone must be Committed, it was " + verdict_of(saved));
    check(sent == 3, "BEGIN, the adjust and COMMIT are three statements, " + std::to_string(sent) + " were sent");
    check(realm.stored_copper("tt4-a") == 507, "the companion's adjust must be stored");
    const auto after = realm.observe(players);
    check(after.stored == before.stored && after.cached == before.cached && after.ledger == before.ledger &&
              after.purse == before.purse,
          "nothing but the stored wallet may move: save_together adopts no balance, it is its caller's");
}

// ======================================================================================================================
// other trades and other failures
// ======================================================================================================================

// A trade of money alone: no inventory is staged, so the companion runs alone, in one transaction, for both wallets.
void money_only_trade(Database& database) {
    TradeRealm realm(database);
    realm.add_player("tm-a", 500, {});
    realm.add_player("tm-b", 25000, {});
    const std::vector<std::string> players{"tm-a", "tm-b"};
    const auto before = realm.observe(players);
    const std::vector<TradeSide> sides{money_side("tm-a", kOneGold), money_side("tm-b", -kOneGold)};
    const uint64_t first = database.statements();
    const auto stored = realm.persistence.store_trade(realm.repository, realm.transient, sides);
    const uint64_t sent = database.statements() - first;
    check(stored == TradeStored::Done, "a trade of money alone must be stored, it was " + verdict_of(stored));
    check(sent == 4, "BEGIN, two adjusts and COMMIT are four statements, " + std::to_string(sent) + " were sent");
    const auto after = realm.observe(players);
    check(after.wallet.at("tm-a") == 10500 && after.wallet.at("tm-b") == 15000,
          "the stored wallets must be 10500 and 15000: " + show_numbers(after.wallet));
    check(after.purse.at("tm-a") == uint64_t{10500} && after.purse.at("tm-b") == uint64_t{15000},
          "the purses in memory must be the stored balances: " + show_numbers(after.purse));
    check(after.stored == before.stored && after.cached == before.cached && after.ledger == before.ledger &&
              after.registry == before.registry,
          "a trade of money alone books no item and changes no inventory");
    // The money ledger (migration 131): each wallet's change is a player_trade row naming the other side, both under one transfer.
    check(realm.number("select count(*) from economy.money_ledger where reason = 'player_trade' and party_kind = 'character' and"
                       " ((holder = 'tm-a' and party = 'tm-b' and delta = " + std::to_string(kOneGold) + " and balance_after = 10500) or"
                       "  (holder = 'tm-b' and party = 'tm-a' and delta = -" + std::to_string(kOneGold) + " and balance_after = 15000))") == 2 &&
              realm.number("select count(distinct transfer) from economy.money_ledger where reason = 'player_trade' and holder in ('tm-a', 'tm-b')") == 1,
          "both wallets' changes are player_trade rows naming each other, in one transfer");
}

// (g) The taker is staged with an instance a third character holds: the database refuses the second owner's rows
// (unique (instance_id), 23505) and the first owner's rows, written before them in the same transaction, go back too.
void instance_held_elsewhere(Database& database) {
    TradeRealm realm(database);
    const auto trade = seed_item_for_gold(realm, "tg-a", "tg-b", 0x1200);
    const ItemInstance z = ware(0x1209);
    realm.add_player("tg-c", 0, {{0, z}});
    StagingInventoryRepository staging(realm.repository);
    session_of(realm, staging, trade.giver).remove_item(trade.x.id);
    session_of(realm, staging, trade.taker).grant_item(2, z);  // z is the third character's
    const std::vector<std::string> players{trade.giver, trade.taker, "tg-c"};
    const auto before = realm.observe(players);
    const auto stored = realm.persistence.store_trade(realm.repository, realm.transient, gold_sides(trade, staging));
    check(stored == TradeStored::Failed, "an instance held by a third character must make the trade Failed, it was " +
                                             verdict_of(stored));
    check_unchanged(before, realm.observe(players), "an instance held by a third character");
    check(realm.registered_in_inventories(z.id) == 1 && realm.registered_in_inventories(trade.x.id) == 1,
          "each instance must still be registered once");
}

// The limit of the two-owner save. An item that changes owners under its OWN instance id is stored only when the giver is
// saved before the receiver: item.inventory_items' unique (instance_id) is checked at every row and not at the commit
// (schema.h:686; only item.instances' primary key is deferred, schema.h:868), and save_together saves the owners one after
// the other in id order, so a receiver that sorts first inserts the id while the giver's row still stands: 23505. A trade
// never moves an item that way -- no id changes owner (docs/player-trade.md:3078-3080) -- and a move that does is
// refused WHOLE: store_trade answers Failed and neither the database nor the memory moves.
void own_id_to_the_lower_owner(Database& database) {
    TradeRealm realm(database);
    const auto trade = seed_item_for_gold(realm, "tl-b", "tl-a", 0x1400);  // the giver "tl-b" sorts after the taker "tl-a"
    StagingInventoryRepository staging(realm.repository);
    session_of(realm, staging, trade.giver).remove_item(trade.x.id);
    session_of(realm, staging, trade.taker).grant_item(2, trade.x);  // under its OWN id, not trade.received
    const std::vector<std::string> players{trade.giver, trade.taker};
    const auto before = realm.observe(players);
    const auto stored = realm.persistence.store_trade(realm.repository, realm.transient, gold_sides(trade, staging));
    check(stored == TradeStored::Failed,
          "an item moved under its own id to the owner that sorts first must make the trade Failed, it was " +
              verdict_of(stored));
    check_unchanged(before, realm.observe(players), "an item moved under its own id to the owner that sorts first");
    check(realm.ledger_rows(trade.giver) == "" && realm.ledger_rows(trade.taker) == "",
          "a refused trade books no 'player_trade' ledger row");
    check(realm.registered_in_inventories(trade.x.id) == 1 && realm.holders_of(trade.x.id) == trade.giver,
          "the item must still be registered once, in the giver's inventory");
}

// The rule (docs/player-trade.md:3172-3184, character_persistence.h:172-176): adjust_copper refuses a bot, because a bot's
// wallet is never restored, and the bot's purse in memory stays as it is. A bot's money moves only through store_trade,
// after the commit of the persistent side, which the (e) cases above pin.
void adjust_copper_refuses_a_bot(Database& database) {
    TradeRealm realm(database);
    realm.add_bot("tf-bot", 5000);
    check(!realm.persistence.wallet_restored("tf-bot"), "a bot's wallet must not count as restored");
    // Both directions; the refusal comes before the database is asked, so no statement runs.
    const int64_t deltas[] = {100, -100};
    for (const int64_t delta : deltas) {
        const uint64_t first = database.statements();
        const bool changed = realm.persistence.adjust_copper("tf-bot", delta, aoc::test::kSeedMoney);
        const uint64_t sent = database.statements() - first;
        check(!changed, "adjust_copper(" + std::to_string(delta) + ") on a bot must be refused");
        check(sent == 0, "a refused adjust_copper on a bot must run no statement, it ran " + std::to_string(sent));
        check(realm.purse("tf-bot") == uint64_t{5000},
              "the bot's purse must stay 5000, it is " + std::to_string(realm.purse("tf-bot")));
    }
    check(realm.stored_copper("tf-bot") == -1, "a bot has no wallet row");
}

// A trade whose transaction ends in DOUBT (the class-57 error at the COMMIT, as a dying connection would end it) is read
// again once, in store_trade, and what the database holds decides (reread_trade). The stored inventory decides: the
// player's is still at the revision the trade was staged from, so the trade DID NOT happen -- although the player's purse
// in memory has drifted from the stored balance (99999 against 500), which would have left the wallet alone undecided (it
// is neither the purse plus the trade's change, 109999, nor the purse itself). It is healed -- the player's cache and
// purse are read again -- and answered Failed, the bot's half is not written, and nothing is said to be owed. The same
// sides then go through once the fault is gone. A COMMIT that landed (Done, whatever a purse says) and a trade that only
// its wallet could decide (undecided) are the cases below.
void outcome_unknown_is_healed(Database& database) {
    TradeRealm realm(database);
    const auto sale = seed_sale_to_bot(realm, "th-p", "th-bot", 0x1300);
    StagingInventoryRepository staging(realm.transient);
    stage_sale(realm, sale, staging);
    const auto sides = sale_sides(sale, staging);
    WatchedBots bots(realm.transient);
    // The purse in memory has drifted from the stored 500 and the entry is empty: both are what the heal puts right, and
    // the drift is what the inventory's word outweighs.
    check(realm.world.set_currency(sale.player, kCopper, 99999), "the player's purse in memory must be set");
    realm.repository.attach(sale.player);
    const std::vector<std::string> players{sale.player}, bot_ids{sale.bot};
    const auto before = realm.observe(players, bot_ids);
    {
        const RefuseCommit refuse(database);
        LogCapture log;
        const auto lost = realm.persistence.store_trade(realm.repository, bots, sides);
        check(lost == TradeStored::Failed,
              "a trade of unknown outcome is Failed, it was " + verdict_of(lost) + ": " + log.text());
        check(log.says("outcome unknown, re-read") &&
                  log.says("1 of its inventories as they were, so the trade did not happen"),
              "the log must say that the outcome was unknown and that the stored inventory holds the trade as it was: " +
                  log.text());
        check(!log.says("so the trade happened") && !log.says("stays unknown") && !log.says("may be owed"),
              "the inventory decides it, so the trade is neither landed nor undecided and nothing is owed: " + log.text());
    }
    const auto after = realm.observe(players, bot_ids);
    check_unchanged(before, after, "a trade whose COMMIT was refused", /*caches=*/false, /*purses=*/false);
    expect_inventory(after.stored.at(sale.player), sale.player_before, "the player in the database");
    expect_inventory(after.cached.at(sale.player), sale.player_before,
                     "the player's entry must be read again and hold what the database holds");
    check(realm.persistence.wallet_restored(sale.player) && realm.purse(sale.player) == uint64_t{500},
          "the player's purse must be read again (500) and its wallet held as read, it is " +
              std::to_string(realm.purse(sale.player)));
    check(bots.saves == 0 && realm.purse(sale.bot) == sale.bot_copper && !realm.transient.load(sale.bot),
          "the bot's half must not be written");

    const auto done = realm.persistence.store_trade(realm.repository, bots, sides);
    check(done == TradeStored::Done, "the same sides must go through once the fault is gone, they were " + verdict_of(done));
    check(bots.saves == 1, "the bot's half must be written once, after the commit");
    expect_inventory(realm.stored_inventory(sale.player), sale.player_after, "the player in the database");
    check(realm.stored_copper(sale.player) == int64_t{500} + kOneGold &&
              realm.purse(sale.player) == static_cast<uint64_t>(int64_t{500} + kOneGold),
          "the player's wallet, stored and in memory, must be 10500");
    check(realm.purse(sale.bot) == sale.bot_copper - static_cast<uint64_t>(kOneGold),
          "the bot's purse must be debited once the trade is stored");
}

// ======================================================================================================================
// a lost answer, decided by the database
// ======================================================================================================================
//
// A transaction whose answer is lost is read again once (CharacterPersistence::reread_trade) and the trade is what the
// database holds. The stored inventories decide when a side staged one: one stored as the trade staged it, and it LANDED
// -- Done: each wallet takes its stored balance, whatever the purse in memory said, and a bot's half is applied as after
// any commit --; one still at the revision it was staged from, and it DID NOT -- Failed, healed, nothing moved; one of
// each is a contradiction no transaction leaves, and stays undecided. Only a trade with no inventory to read is decided
// by its wallets -- each at the purse plus its change landed, each at the purse did not, in both directions (the cases of
// money alone with no drift) --, and what they cannot decide is undecided -- Failed, healed, logged as possibly owed (the
// case of money alone with a drifted purse). The log line of each ending names what decided it, inventories or wallets,
// and the cases pin that wording: while no purse has drifted the verdict is the same on both roads. A COMMIT that lands
// with its answer lost is something only the hook can make (LostAnswer); every case here has its own characters and
// instance ids.

// Landed, between two players: both inventories as the trade staged them (at the revision the save gives, the received item
// under its NEW instance id) and both wallets at the trade's balances are in the database. The answer is Done, and the
// caches and the purses take what the database holds. Nothing is booked twice and nothing is lost: one ledger row each,
// each id once in the registry, the lower id saved first (check_item_for_gold_done).
void landed_commit_between_players(Database& database) {
    TradeRealm realm(database);
    const auto trade = seed_item_for_gold(realm, "tu1-a", "tu1-b", 0x1500);
    StagingInventoryRepository staging(realm.repository);
    stage(realm, trade, staging);
    const auto sides = gold_sides(trade, staging);
    LostAnswer lost(/*commits_first=*/true);
    LogCapture log;
    const auto stored = realm.persistence.store_trade(realm.repository, realm.transient, sides, lost.hook());
    check(lost.ran == 1, "the hook that loses the answer must have run once, it ran " + std::to_string(lost.ran) + " times");
    check(stored == TradeStored::Done,
          "a COMMIT that landed with its answer lost must be Done, it was " + verdict_of(stored) + ": " + log.text());
    check(log.says("outcome unknown, re-read") &&
              log.says("2 of its inventories as the trade made them, so the trade happened"),
          "the log must say that the outcome was unknown and that the stored inventories hold the trade: " + log.text());
    check_item_for_gold_done(realm, trade, "a landed commit between two players");
}

// A sale of SaleToBot that went through, however its answer came: the player's rows and wallet are in the database and the
// same in the player's cache and purse, the item is in the bot's held inventory under its new id and the bot's purse is
// debited, and the copper was moved, not made (`copper_before` is the player's stored balance and the bot's purse together).
// `wallet_read` false is the sale whose wallet could not be read again after the lost answer: the stored balance is the
// trade's all the same, but the purse in memory is not known to be it, so that is not compared, and the wallet is held as
// not read until the next login.
void check_sale_done(TradeRealm& realm, const SaleToBot& sale, int64_t copper_before, const std::string& what,
                     bool wallet_read = true) {
    // The player's half: the database and the memory.
    const int64_t player_paid = static_cast<int64_t>(sale.player_copper) + kOneGold;
    expect_inventory(realm.stored_inventory(sale.player), sale.player_after, what + ": the player in the database");
    expect_inventory(realm.repository.cache().get(sale.player), sale.player_after, what + ": the player's cache");
    check(realm.stored_copper(sale.player) == player_paid,
          what + ": the player's stored wallet must be " + std::to_string(player_paid) + ", it is " +
              std::to_string(realm.stored_copper(sale.player)));
    if (wallet_read) {
        check(realm.purse(sale.player) == static_cast<uint64_t>(player_paid),
              what + ": the player's purse in memory must be the stored balance " + std::to_string(player_paid) +
                  ", it is " + std::to_string(realm.purse(sale.player)));
    }
    check(realm.persistence.wallet_restored(sale.player) == wallet_read,
          what + ": the player's wallet must be held as " + (wallet_read ? "read" : "not read"));
    check(realm.ledger_rows(sale.player) == last4(sale.x) + " -1 backpack:0> player_trade",
          what + ": the player's ledger rows are: " + realm.ledger_rows(sale.player));
    check(realm.registered_in_inventories(sale.x.id) == 0 && realm.holders_of(sale.x.id).empty() &&
              realm.registered_in_inventories(sale.received.id) == 0,
          what + ": the item is a bot's now: no inventory may register it, under either id");
    // The bot's half: memory only, the item under its new id.
    expect_inventory(realm.transient.load(sale.bot), snapshot_of(sale.bot, {{2, sale.received}}, 1),
                     what + ": the bot's held inventory");
    const uint64_t bot_left = sale.bot_copper - static_cast<uint64_t>(kOneGold);
    check(realm.purse(sale.bot) == bot_left,
          what + ": the bot's purse must be " + std::to_string(bot_left) + ", it is " + std::to_string(realm.purse(sale.bot)));
    check(realm.stored_copper(sale.bot) == -1 && !realm.stored_inventory(sale.bot),
          what + ": a bot has no wallet row and no inventory rows");
    // Moved, not made: what the player gained is what the bot lost.
    const int64_t copper_after = realm.stored_copper(sale.player) + static_cast<int64_t>(realm.purse(sale.bot));
    check(copper_after == copper_before, what + ": no copper may be made or lost: the player and the bot held " +
                                             std::to_string(copper_before) + " together, they hold " +
                                             std::to_string(copper_after));
}

// Landed, a player sells an item to a bot: the player's rows and wallet are in the database, so the trade happened and the
// bot's half follows as after any commit -- the item under its new id in the bot's held inventory, its purse debited --
// where a Failed would have left a player's item destroyed and its payment minted. The player's wallet in memory is the
// stored balance. The item exists once, the bot's; the copper is moved, not made.
void landed_commit_sale_to_a_bot(Database& database) {
    TradeRealm realm(database);
    const auto sale = seed_sale_to_bot(realm, "tu2-p", "tu2-bot", 0x1600);
    StagingInventoryRepository staging(realm.transient);
    stage_sale(realm, sale, staging);
    const auto sides = sale_sides(sale, staging);
    WatchedBots bots(realm.transient);
    const int64_t copper_before = realm.stored_copper(sale.player) + static_cast<int64_t>(realm.purse(sale.bot));
    LostAnswer lost(/*commits_first=*/true);
    LogCapture log;
    const auto stored = realm.persistence.store_trade(realm.repository, bots, sides, lost.hook());
    check(lost.ran == 1, "the hook that loses the answer must have run once, it ran " + std::to_string(lost.ran) + " times");
    check(stored == TradeStored::Done,
          "a sale whose COMMIT landed with its answer lost must be Done, it was " + verdict_of(stored) + ": " + log.text());
    check(log.says("outcome unknown, re-read") &&
              log.says("1 of its inventories as the trade made them, so the trade happened"),
          "the log must say that the outcome was unknown and that the stored inventory holds the trade: " + log.text());
    check(bots.saves == 1, "the bot's half must be written once, it was written " + std::to_string(bots.saves) + " times");

    check_sale_done(realm, sale, copper_before, "a landed commit, a sale to a bot");
}

// Landed, a bot gives an item to a player: the player's rows and wallet are in the database, so the trade happened and the
// bot's half follows -- the item gone from the bot's held inventory, its purse credited -- where a Failed would have
// kept the bot's item and the player's both. The player holds it once, under its new id; nothing is duplicated.
void landed_commit_purchase_from_a_bot(Database& database) {
    TradeRealm realm(database);
    const std::string player = "tu3-p", bot = "tu3-bot";
    realm.add_player(player, 15000, {{0, ware(0x1701)}});
    realm.add_bot(bot, 25000, {{0, ware(0x1702)}, {1, ware(0x1703)}});
    const auto player_before = realm.stored_inventory(player);
    const auto held_before = realm.transient.load(bot);
    check(player_before && held_before, "the seeds must be stored");
    const ItemInstance y = held_before->backpack.at(0);
    const ItemInstance y_for_player = received_as(y, 0x1750);  // the player's copy: a new instance id, the CreationTime kept
    InventorySnapshot player_after = *player_before;
    player_after.backpack.emplace(2, y_for_player);
    player_after.revision = 2;
    InventorySnapshot held_after = *held_before;
    held_after.backpack.erase(uint32_t{0});
    held_after.revision = 1;

    StagingInventoryRepository staging(realm.transient);
    session_of(realm, staging, bot).remove_item(y.id);
    session_of(realm, staging, player).grant_item(2, y_for_player);
    const std::vector<TradeSide> sides{side_of(staging, bot, kOneGold), side_of(staging, player, -kOneGold)};
    WatchedBots bots(realm.transient);
    const int64_t copper_before = realm.stored_copper(player) + static_cast<int64_t>(realm.purse(bot));
    LostAnswer lost(/*commits_first=*/true);
    LogCapture log;
    const auto stored = realm.persistence.store_trade(realm.repository, bots, sides, lost.hook());
    check(lost.ran == 1, "the hook that loses the answer must have run once, it ran " + std::to_string(lost.ran) + " times");
    check(stored == TradeStored::Done,
          "a purchase whose COMMIT landed with its answer lost must be Done, it was " + verdict_of(stored) + ": " +
              log.text());
    check(log.says("outcome unknown, re-read") &&
              log.says("1 of its inventories as the trade made them, so the trade happened"),
          "the log must say that the outcome was unknown and that the stored inventory holds the trade: " + log.text());
    check(bots.saves == 1, "the bot's half must be written once, it was written " + std::to_string(bots.saves) + " times");

    // The player's half: the item under its new id, once, and the price paid, in the database and in memory.
    expect_inventory(realm.stored_inventory(player), player_after, "the player in the database");
    expect_inventory(realm.repository.cache().get(player), player_after, "the player's cache");
    check(realm.stored_copper(player) == 5000 && realm.purse(player) == uint64_t{5000},
          "the player's wallet, stored and in memory, must be 5000, it is " + std::to_string(realm.stored_copper(player)) +
              " and " + std::to_string(realm.purse(player)));
    check(realm.ledger_rows(player) == last4(y_for_player) + " 1 >backpack:2 player_trade",
          "the player's ledger rows are: " + realm.ledger_rows(player));
    check(realm.registered_in_inventories(y.id) == 0 && realm.holders_of(y.id).empty() &&
              realm.registered_in_inventories(y_for_player.id) == 1 && realm.holders_of(y_for_player.id) == player,
          "the player's new instance id must be registered once, in the player's inventory, and the bot's own id nowhere");
    // The bot's half: y is gone from its held inventory, under either id, and its purse took the price.
    const auto held_now = realm.transient.load(bot);
    check(held_now.has_value(), "the bot must still hold an inventory");
    for (const auto& [slot, item] : held_now->backpack)
        check(item.id != y.id && item.id != y_for_player.id,
              "the bot must hold neither y nor its copy, it holds " + last4(item) + " in slot " + std::to_string(slot));
    expect_inventory(held_now, held_after, "the bot's held inventory");
    check(realm.purse(bot) == uint64_t{35000}, "the bot's purse must be 35000, it is " + std::to_string(realm.purse(bot)));
    // Moved, not made: what the player paid is what the bot got.
    const int64_t copper_after = realm.stored_copper(player) + static_cast<int64_t>(realm.purse(bot));
    check(copper_after == copper_before, "no copper may be made or lost: the player and the bot held " +
                                             std::to_string(copper_before) + " together, they hold " +
                                             std::to_string(copper_after));
}

// Landed under a drifted purse: a player sells an item to a bot while the player's purse in memory is not the stored balance
// (99999 against 500), the COMMIT lands and its answer is lost. The stored inventory is the one the trade staged, so the
// trade happened whatever the purse says -- Done: the wallet takes the stored balance (10500), not the drifted purse plus
// the trade's change (109999) nor the drifted purse, and the bot's half follows. Judged by the wallet against the drifted
// purse it would be undecided, and answered Failed it would leave the player's item destroyed, its payment minted and the
// bot as it was. Nothing is owed; the after-state is the one of the sale without a drift (check_sale_done).
void landed_commit_with_a_drifted_purse(Database& database) {
    TradeRealm realm(database);
    const auto sale = seed_sale_to_bot(realm, "tv-p", "tv-bot", 0x1900);
    StagingInventoryRepository staging(realm.transient);
    stage_sale(realm, sale, staging);
    const auto sides = sale_sides(sale, staging);
    WatchedBots bots(realm.transient);
    check(realm.world.set_currency(sale.player, kCopper, 99999), "the player's purse in memory must be set");
    check(realm.purse(sale.player) == uint64_t{99999} && realm.stored_copper(sale.player) == int64_t{500},
          "the purse in memory must have drifted from the stored 500, it is " + std::to_string(realm.purse(sale.player)));
    const int64_t copper_before = realm.stored_copper(sale.player) + static_cast<int64_t>(realm.purse(sale.bot));
    LostAnswer lost(/*commits_first=*/true);
    LogCapture log;
    const auto stored = realm.persistence.store_trade(realm.repository, bots, sides, lost.hook());
    check(lost.ran == 1, "the hook that loses the answer must have run once, it ran " + std::to_string(lost.ran) + " times");
    check(stored == TradeStored::Done,
          "a sale whose COMMIT landed with its answer lost must be Done although the player's purse had drifted, it was " +
              verdict_of(stored) + ": " + log.text());
    check(log.says("outcome unknown, re-read") &&
              log.says("1 of its inventories as the trade made them, so the trade happened"),
          "the log must say that the outcome was unknown and that the stored inventory holds the trade, the drifted wallet "
          "notwithstanding: " + log.text());
    check(!log.says("so the trade did not happen") && !log.says("stays unknown") && !log.says("may be owed"),
          "a trade that landed is decided by its inventory and nothing is owed: " + log.text());
    check(bots.saves == 1, "the bot's half must be written once, it was written " + std::to_string(bots.saves) + " times");
    check_sale_done(realm, sale, copper_before, "a landed commit under a drifted purse");
}

// Did not land: the answer is lost before the COMMIT, so the transaction is rolled back with it, and the database holds
// every part of the trade as it was. The answer is Failed and nothing moved -- the database, the cache, the purses, the
// ledger, the registry -- and the bot's half is not written. The log says that the trade did not happen, not that it is
// undecided. The same sides then go through, which shows the staged records are still good.
void lost_answer_nothing_committed(Database& database) {
    TradeRealm realm(database);
    const auto sale = seed_sale_to_bot(realm, "tu4-p", "tu4-bot", 0x1800);
    StagingInventoryRepository staging(realm.transient);
    stage_sale(realm, sale, staging);
    const auto sides = sale_sides(sale, staging);
    WatchedBots bots(realm.transient);
    const std::vector<std::string> players{sale.player}, bot_ids{sale.bot};
    const auto before = realm.observe(players, bot_ids);
    {
        LostAnswer lost(/*commits_first=*/false);
        LogCapture log;
        const auto failed = realm.persistence.store_trade(realm.repository, bots, sides, lost.hook());
        check(lost.ran == 1, "the hook that loses the answer must have run once, it ran " + std::to_string(lost.ran) + " times");
        check(failed == TradeStored::Failed,
              "a transaction that committed nothing and lost its answer must be Failed, it was " + verdict_of(failed) +
                  ": " + log.text());
        check(log.says("outcome unknown, re-read") &&
                  log.says("1 of its inventories as they were, so the trade did not happen"),
              "the log must say that the outcome was unknown and that the stored inventory holds the trade as it was: " +
                  log.text());
        check(!log.says("so the trade happened") && !log.says("stays unknown") && !log.says("may be owed"),
              "a trade that did not happen is decided, and nothing is owed: " + log.text());
    }
    check(bots.saves == 0, "the bot's half must not be written");
    check_unchanged(before, realm.observe(players, bot_ids), "a transaction that committed nothing and lost its answer");
    check(realm.persistence.wallet_restored(sale.player), "the player's wallet must be held as read");
    check(realm.purse(sale.bot) == sale.bot_copper && !realm.transient.load(sale.bot),
          "the bot must keep its purse and its empty inventory");

    const auto done = realm.persistence.store_trade(realm.repository, bots, sides);
    check(done == TradeStored::Done, "the same sides must go through once the answer is not lost, they were " + verdict_of(done));
    check(bots.saves == 1, "the bot's half must be written once, after the commit");
    expect_inventory(realm.stored_inventory(sale.player), sale.player_after, "the player in the database");
    check(realm.stored_copper(sale.player) == int64_t{500} + kOneGold &&
              realm.purse(sale.player) == static_cast<uint64_t>(int64_t{500} + kOneGold),
          "the player's wallet, stored and in memory, must be 10500");
    expect_inventory(realm.transient.load(sale.bot), snapshot_of(sale.bot, {{2, sale.received}}, 1),
                     "the bot's held inventory");
    check(realm.purse(sale.bot) == sale.bot_copper - static_cast<uint64_t>(kOneGold),
          "the bot's purse must be debited once the trade is stored");
}

// Undecided: a trade of money alone with a bot, the player's purse in memory drifted from the stored balance (99999 against
// 500), the transaction ended before its COMMIT and its answer is lost. No side staged an inventory, so the wallet is all
// there is to decide by, and the stored 500 is neither the purse plus the trade's change (109999) nor the purse itself
// (99999): the database cannot say whether the trade happened. It is healed -- the player's purse is read again -- and
// answered Failed, the bot's half is not applied (its purse stays as it was), and the log says that it may be owed. The
// same sides then go through once the fault is gone.
void lost_answer_undecided_money_only(Database& database) {
    TradeRealm realm(database);
    const std::string player = "tw-p", bot = "tw-bot";
    realm.add_player(player, 500, {});
    realm.add_bot(bot, 25000);
    const std::vector<TradeSide> sides{money_side(player, kOneGold), money_side(bot, -kOneGold)};
    WatchedBots bots(realm.transient);
    check(realm.world.set_currency(player, kCopper, 99999), "the player's purse in memory must be set");
    const std::vector<std::string> players{player}, bot_ids{bot};
    const auto before = realm.observe(players, bot_ids);
    {
        LostAnswer lost(/*commits_first=*/false);
        LogCapture log;
        const auto failed = realm.persistence.store_trade(realm.repository, bots, sides, lost.hook());
        check(lost.ran == 1, "the hook that loses the answer must have run once, it ran " + std::to_string(lost.ran) + " times");
        check(failed == TradeStored::Failed,
              "a trade the database cannot decide is Failed, it was " + verdict_of(failed) + ": " + log.text());
        check(log.says("outcome unknown, re-read") && log.says("stays unknown") && log.says("may be owed"),
              "the log must say that the outcome was unknown, stays unknown and that the bot's half may be owed: " +
                  log.text());
        check(!log.says("so the trade happened") && !log.says("so the trade did not happen"),
              "an undecided trade is neither of the decided endings: " + log.text());
    }
    check(bots.saves == 0, "the bot's half must not be written");
    check_unchanged(before, realm.observe(players, bot_ids), "an undecided trade of money alone", /*caches=*/true,
                    /*purses=*/false);
    check(realm.persistence.wallet_restored(player) && realm.purse(player) == uint64_t{500},
          "the player's purse must be read again (500) and its wallet held as read, it is " +
              std::to_string(realm.purse(player)));
    check(realm.purse(bot) == uint64_t{25000} && !realm.transient.load(bot),
          "the bot must keep its purse (25000) and its empty inventory");

    const auto done = realm.persistence.store_trade(realm.repository, bots, sides);
    check(done == TradeStored::Done, "the same sides must go through once the fault is gone, they were " + verdict_of(done));
    check(realm.stored_copper(player) == int64_t{500} + kOneGold &&
              realm.purse(player) == static_cast<uint64_t>(int64_t{500} + kOneGold),
          "the player's wallet, stored and in memory, must be 10500");
    check(realm.purse(bot) == uint64_t{15000},
          "the bot's purse must be debited once the trade is stored, it is " + std::to_string(realm.purse(bot)));
}

// ---- a trade of money alone, decided by its wallet ----------------------------------------------------------------------

// The lost-answer cases above that are decided stage an inventory, and an inventory decides before a wallet is looked at;
// the one case of money alone drifts the purse, and a drifted purse is undecided. So none of them reaches the road on which
// a wallet decides. These four do (reread_trade, purse_standing): a player (25000 copper, stored and in memory: no drift)
// and a bot (40000 in its purse) trade money alone. The player's side is `player_change` and the bot's the opposite: the
// bot pays when it is positive, the player when it is negative -- both, because the change is added as an unsigned number
// and a sum with the wrong sign is wrong in one of them. No side stages an inventory, so the stored wallet against the
// purse in memory (which is what the database held before the trade) is all there is to decide by. The balances differ,
// so that a half applied twice, or with the wrong sign, shows.
constexpr int64_t kMoneyPlayer = 25000;
constexpr int64_t kMoneyBot = 40000;

// The COMMIT lands and its answer is lost. The player's stored balance is the purse plus the change, so the trade
// happened: Done, the wallet takes the stored balance, the bot's purse moves exactly once, nothing is owed, and the log
// names the wallet as what decided. Judged with the sum the wrong way round the trade would be undecided and answered
// Failed, with the bot's half not applied: copper made if the bot was paying, destroyed if the player was.
void money_only_lands(Database& database, const std::string& player, const std::string& bot, int64_t player_change) {
    const std::string who = player_change > 0 ? "the bot pays" : "the player pays";
    const int64_t player_after = kMoneyPlayer + player_change;
    const int64_t bot_after = kMoneyBot - player_change;
    TradeRealm realm(database);
    realm.add_player(player, kMoneyPlayer, {});
    realm.add_bot(bot, static_cast<uint64_t>(kMoneyBot));
    const std::vector<TradeSide> sides{money_side(player, player_change), money_side(bot, -player_change)};
    WatchedBots bots(realm.transient);
    const std::vector<std::string> players{player}, bot_ids{bot};
    const auto before = realm.observe(players, bot_ids);
    LostAnswer lost(/*commits_first=*/true);
    LogCapture log;
    const auto stored = realm.persistence.store_trade(realm.repository, bots, sides, lost.hook());
    check(lost.ran == 1, "the hook that loses the answer must have run once, it ran " + std::to_string(lost.ran) + " times");
    check(stored == TradeStored::Done,
          "a trade of money alone whose COMMIT landed with its answer lost must be Done (" + who + "), it was " +
              verdict_of(stored) + ": " + log.text());
    check(log.says("outcome unknown, re-read") &&
              log.says("1 of its wallets as the trade made them, so the trade happened"),
          "the log must say that the outcome was unknown and that the stored wallet holds the trade (" + who + "): " +
              log.text());
    check(!log.says("of its inventories") && !log.says("stays unknown") && !log.says("may be owed"),
          "no inventory was staged, so the wallet decides it, and nothing is undecided or owed (" + who + "): " +
              log.text());
    // The player: the wallet took the stored balance, in the database and in memory.
    check(realm.stored_copper(player) == player_after && realm.purse(player) == static_cast<uint64_t>(player_after),
          "the player's wallet, stored and in memory, must be " + std::to_string(player_after) + " (" + who + "), it is " +
              std::to_string(realm.stored_copper(player)) + " and " + std::to_string(realm.purse(player)));
    check(realm.persistence.wallet_restored(player), "the player's wallet must be held as read (" + who + ")");
    // The bot: its half followed the commit, once, and the copper was moved, not made.
    check(realm.purse(bot) == static_cast<uint64_t>(bot_after),
          "the bot's purse must have moved once, to " + std::to_string(bot_after) + " (" + who + "), it is " +
              std::to_string(realm.purse(bot)));
    const int64_t together = realm.stored_copper(player) + static_cast<int64_t>(realm.purse(bot));
    check(together == kMoneyPlayer + kMoneyBot,
          "no copper may be made or lost (" + who + "): the player and the bot held " +
              std::to_string(kMoneyPlayer + kMoneyBot) + " together, they hold " + std::to_string(together));
    // A trade of money alone books no item and changes no inventory.
    const auto after = realm.observe(players, bot_ids);
    check(bots.saves == 0 && after.stored == before.stored && after.cached == before.cached &&
              after.held == before.held && after.ledger == before.ledger && after.registry == before.registry,
          "a trade of money alone books no item and changes no inventory (" + who + ")");
}

// The answer is lost before the COMMIT, so the transaction is rolled back with it. The player's stored balance is the
// purse itself, so the trade did not happen: Failed, nothing moved anywhere, the bot untouched, nothing owed, and the log
// names the wallet as what decided. (Inside the transaction the adjust had already given the balance the trade would have
// left; only the read from the database after the rollback tells this from a trade that landed.) The same sides then go
// through, which shows the staged records are still good.
void money_only_rolls_back(Database& database, const std::string& player, const std::string& bot, int64_t player_change) {
    const std::string who = player_change > 0 ? "the bot pays" : "the player pays";
    const int64_t player_after = kMoneyPlayer + player_change;
    const int64_t bot_after = kMoneyBot - player_change;
    TradeRealm realm(database);
    realm.add_player(player, kMoneyPlayer, {});
    realm.add_bot(bot, static_cast<uint64_t>(kMoneyBot));
    const std::vector<TradeSide> sides{money_side(player, player_change), money_side(bot, -player_change)};
    WatchedBots bots(realm.transient);
    const std::vector<std::string> players{player}, bot_ids{bot};
    const auto before = realm.observe(players, bot_ids);
    {
        LostAnswer lost(/*commits_first=*/false);
        LogCapture log;
        const auto failed = realm.persistence.store_trade(realm.repository, bots, sides, lost.hook());
        check(lost.ran == 1, "the hook that loses the answer must have run once, it ran " + std::to_string(lost.ran) + " times");
        check(failed == TradeStored::Failed,
              "a trade of money alone that committed nothing and lost its answer must be Failed (" + who + "), it was " +
                  verdict_of(failed) + ": " + log.text());
        check(log.says("outcome unknown, re-read") &&
                  log.says("1 of its wallets as they were, so the trade did not happen"),
              "the log must say that the outcome was unknown and that the stored wallet holds the trade as it was (" + who +
                  "): " + log.text());
        check(!log.says("of its inventories") && !log.says("so the trade happened") && !log.says("stays unknown") &&
                  !log.says("may be owed"),
              "no inventory was staged, so the wallet decides it, and nothing is undecided or owed (" + who + "): " +
                  log.text());
    }
    check(bots.saves == 0, "the bot's half must not be written (" + who + ")");
    check_unchanged(before, realm.observe(players, bot_ids),
                    "a trade of money alone that committed nothing and lost its answer (" + who + ")");
    check(realm.persistence.wallet_restored(player), "the player's wallet must be held as read (" + who + ")");

    const auto done = realm.persistence.store_trade(realm.repository, bots, sides);
    check(done == TradeStored::Done,
          "the same sides must go through once the answer is not lost (" + who + "), they were " + verdict_of(done));
    check(realm.stored_copper(player) == player_after && realm.purse(player) == static_cast<uint64_t>(player_after) &&
              realm.purse(bot) == static_cast<uint64_t>(bot_after),
          "the player's wallet, stored and in memory, must be " + std::to_string(player_after) + " and the bot's purse " +
              std::to_string(bot_after) + " once the trade is stored (" + who + ")");
}

void money_only_landed_bot_pays(Database& database) { money_only_lands(database, "ty1-p", "ty1-bot", kOneGold); }
void money_only_landed_player_pays(Database& database) { money_only_lands(database, "ty2-p", "ty2-bot", -kOneGold); }
void money_only_rolled_back_bot_pays(Database& database) {
    money_only_rolls_back(database, "ty3-p", "ty3-bot", kOneGold);
}
void money_only_rolled_back_player_pays(Database& database) {
    money_only_rolls_back(database, "ty4-p", "ty4-bot", -kOneGold);
}

// ---- two endings the re-read cannot finish cleanly -----------------------------------------------------------------------

// Landed, but the player's wallet cannot be read again: a player sells an item to a bot, the COMMIT lands and its answer is
// lost, and when the database is read again the wallets are not there (HiddenWallets, from the hook, after the COMMIT: a
// database that stops answering for that one read, which nothing else can make). The stored inventory is the one the
// trade staged, so the trade happened whatever the wallet says: Done, the bot's half follows, and the log says that the
// wallet could not be read. The wallet cannot vouch for the purse in memory, so it is held as not read until the next
// login: the stored balance is the trade's (checked once the table is back), and adjust_copper refuses the character
// without asking the database. Failed over it would leave the player's item destroyed, its payment minted and the bot as
// it was; a wallet adopted from the transaction's own figure would claim a balance nobody read.
void landed_commit_with_an_unreadable_wallet(Database& database) {
    TradeRealm realm(database);
    const auto sale = seed_sale_to_bot(realm, "ty5-p", "ty5-bot", 0x1a00);
    StagingInventoryRepository staging(realm.transient);
    stage_sale(realm, sale, staging);
    const auto sides = sale_sides(sale, staging);
    WatchedBots bots(realm.transient);
    const int64_t copper_before = realm.stored_copper(sale.player) + static_cast<int64_t>(realm.purse(sale.bot));
    {
        HiddenWallets hidden(database);
        LostAnswer lost(/*commits_first=*/true);
        lost.after_commit = [&](Session& session) { hidden.hide(session); };
        LogCapture log;
        const auto stored = realm.persistence.store_trade(realm.repository, bots, sides, lost.hook());
        check(lost.ran == 1, "the hook that loses the answer must have run once, it ran " + std::to_string(lost.ran) + " times");
        check(stored == TradeStored::Done,
              "a COMMIT that landed with its answer lost must be Done although the wallet cannot be read again, it was " +
                  verdict_of(stored) + ": " + log.text());
        check(log.says("outcome unknown, re-read") &&
                  log.says("1 of its inventories as the trade made them, so the trade happened"),
              "the log must say that the outcome was unknown and that the stored inventory holds the trade: " + log.text());
        check(log.says("The trade of unknown outcome: " + sale.player + " cannot be read again") &&
                  log.says("The wallet of " + sale.player + " could not be read again after a trade of unknown outcome; "
                           "it is held as not read until its next login"),
              "the log must say that the wallet could not be read again and is held as not read: " + log.text());
        check(!log.says("so the trade did not happen") && !log.says("stays unknown") && !log.says("may be owed"),
              "a trade that landed is decided by its inventory and nothing is owed: " + log.text());
        check(!realm.persistence.wallet_restored(sale.player),
              "the wallet that could not be read again must be held as not read");
        check(bots.saves == 1, "the bot's half must be written once, it was written " + std::to_string(bots.saves) + " times");
    }
    // The table is back. The trade is what it is in the database and in the bot's memory, and the player's wallet stays
    // held as not read: its writers refuse until the next login, without asking the database.
    check_sale_done(realm, sale, copper_before, "a landed commit with an unreadable wallet", /*wallet_read=*/false);
    const uint64_t first = database.statements();
    const bool changed = realm.persistence.adjust_copper(sale.player, 100, aoc::test::kSeedMoney);
    const uint64_t sent = database.statements() - first;
    check(!changed && sent == 0, "adjust_copper on a wallet held as not read must be refused before the database is asked, " +
                                     std::to_string(sent) + " statements were sent");
    check(realm.stored_copper(sale.player) == int64_t{500} + kOneGold,
          "the refused adjust must leave the stored wallet as the trade made it, it is " +
              std::to_string(realm.stored_copper(sale.player)));
}

// Inventories that contradict each other: two players trade an item for a gold, the COMMIT lands and its answer is lost,
// and one inventory is then found as the trade made it (the giver's, at the revision the save gives) while the other is at
// the revision it was staged from (the taker's). One transaction cannot leave that, so nothing can be said about the trade
// from it: it stays undecided and is answered Failed -- not Done, which would take the one inventory's word, nor "did not
// happen", which would take the other's --, the log names the contradiction, and memory takes what the database holds
// (both caches, both wallets) and no more. The state is made in the hook, after the COMMIT: the taker's header is written
// back to the revision it was staged from, under the marker item.replace_inventory writes under (the header trigger,
// schema.h:1012-1022, keeps a revision that is written under it; a plain UPDATE would move it on to 3, which is neither
// the one nor the other).
void lost_answer_inventories_contradict(Database& database) {
    TradeRealm realm(database);
    const auto trade = seed_item_for_gold(realm, "ty6-a", "ty6-b", 0x1b00);
    StagingInventoryRepository staging(realm.repository);
    stage(realm, trade, staging);
    const auto sides = gold_sides(trade, staging);
    LostAnswer lost(/*commits_first=*/true);
    lost.after_commit = [&](Session& session) {
        Transaction put_back(session);
        session.exec("select set_config('arise.inventory_writer', 'replace', true)");
        session.exec("update item.inventories set revision = $2::bigint where character_id = $1",
                     {trade.taker, std::to_string(trade.taker_before.revision)});
        put_back.commit();
    };
    LogCapture log;
    const auto stored = realm.persistence.store_trade(realm.repository, realm.transient, sides, lost.hook());
    check(lost.ran == 1, "the hook that loses the answer must have run once, it ran " + std::to_string(lost.ran) + " times");
    check(stored == TradeStored::Failed,
          "inventories that contradict each other are undecided and answered Failed, it was " + verdict_of(stored) + ": " +
              log.text());
    check(log.says("outcome unknown, re-read") &&
              log.says("1 inventories are as the trade made them and 1 as they were, which one transaction cannot leave") &&
              log.says("stays unknown"),
          "the log must name the contradiction and say that it stays unknown: " + log.text());
    check(!log.says("so the trade happened") && !log.says("so the trade did not happen"),
          "a contradiction is neither of the decided endings: " + log.text());
    // The COMMIT did land: the database holds the trade, with the taker's header at the revision it was put back to.
    InventorySnapshot taker_put_back = trade.taker_after;
    taker_put_back.revision = trade.taker_before.revision;
    expect_inventory(realm.stored_inventory(trade.giver), trade.giver_after, "the giver in the database");
    expect_inventory(realm.stored_inventory(trade.taker), taker_put_back, "the taker in the database");
    const int64_t giver_paid = static_cast<int64_t>(trade.giver_copper) + kOneGold;
    const int64_t taker_left = static_cast<int64_t>(trade.taker_copper) - kOneGold;
    check(realm.stored_copper(trade.giver) == giver_paid && realm.stored_copper(trade.taker) == taker_left,
          "the stored wallets must be the trade's, " + std::to_string(giver_paid) + " and " + std::to_string(taker_left) +
              ", they are " + std::to_string(realm.stored_copper(trade.giver)) + " and " +
              std::to_string(realm.stored_copper(trade.taker)));
    check(realm.ledger_rows(trade.giver) == last4(trade.x) + " -1 backpack:0> player_trade" &&
              realm.ledger_rows(trade.taker) == last4(trade.received) + " 1 >backpack:2 player_trade",
          "the trade is booked once: " + realm.ledger_rows(trade.giver) + " / " + realm.ledger_rows(trade.taker));
    // Memory takes what the database holds: the caches are read again, the purses are the stored balances, held as read.
    expect_inventory(realm.repository.cache().get(trade.giver), trade.giver_after, "the giver's cache");
    expect_inventory(realm.repository.cache().get(trade.taker), taker_put_back, "the taker's cache");
    check(realm.purse(trade.giver) == static_cast<uint64_t>(giver_paid) &&
              realm.purse(trade.taker) == static_cast<uint64_t>(taker_left) &&
              realm.persistence.wallet_restored(trade.giver) && realm.persistence.wallet_restored(trade.taker),
          "the purses must be read again, the stored balances " + std::to_string(giver_paid) + " and " +
              std::to_string(taker_left) + ", and held as read; they are " + std::to_string(realm.purse(trade.giver)) +
              " and " + std::to_string(realm.purse(trade.taker)));
}

struct SwapCase {
    const char* name;
    void (*body)(Database&);
};

const SwapCase kCases[] = {
    {"(a) an item for a gold is stored in one commit", &item_for_gold},
    {"(b) a purse that cannot pay changes nothing, and the same sides go through once it can", &purse_cannot_pay},
    {"(c) a stale revision changes nothing and resyncs both owners", &stale_revision},
    {"(d) the owners listed in the other order give the same result", &listed_taker_first},
    {"(d) the roles reversed (the giver has the higher id) give the same result", &roles_reversed},
    {"two items swapped between the owners are stored", &two_way_swap},
    {"(e) an item sold to a bot: the bot's half follows the commit", &sale_to_a_bot},
    {"(e) a commit that fails leaves the bot as it was", &purchase_from_a_bot},
    {"(e) a stale player leaves the bot as it was", &stale_player_and_a_bot},
    {"(e) a bot that cannot pay is refused before anything is stored", &bot_cannot_pay},
    {"store_trade refuses a side that is not in the world", &refuses_a_ghost},
    {"store_trade refuses a side listed twice", &refuses_a_duplicate},
    {"store_trade refuses an inventory staged for another owner", &refuses_crossed_inventories},
    {"store_trade refuses a persistent side whose wallet was not restored", &refuses_an_unrestored_wallet},
    {"store_trade refuses a bot credit past what a wallet holds", &refuses_a_bot_credit_overflow},
    {"save_together saves the owners in owner-id order", &save_together_sorts},
    {"save_together refuses an owner twice", &save_together_repeated_owner},
    {"save_together refuses while a with_companion is pending", &save_together_pending_companion},
    {"save_together with no owner runs its companion alone", &save_together_companion_alone},
    {"a trade of money alone is stored in one commit", &money_only_trade},
    {"an instance held by a third character rolls the whole trade back", &instance_held_elsewhere},
    {"an item moved under its own id to the owner that sorts first is refused whole", &own_id_to_the_lower_owner},
    {"adjust_copper refuses a bot and leaves its purse as it was", &adjust_copper_refuses_a_bot},
    {"a transaction of unknown outcome whose inventory is as it was did not happen: a drifted purse is healed and the bot's half is not written",
     &outcome_unknown_is_healed},
    {"a COMMIT that landed with its answer lost: a trade between two players is Done", &landed_commit_between_players},
    {"a COMMIT that landed with its answer lost: an item sold to a bot is Done and the bot's half follows",
     &landed_commit_sale_to_a_bot},
    {"a COMMIT that landed with its answer lost: an item bought from a bot is Done and the bot's half follows",
     &landed_commit_purchase_from_a_bot},
    {"a COMMIT that landed with its answer lost under a drifted purse: a sale to a bot is Done and the bot's half follows",
     &landed_commit_with_a_drifted_purse},
    {"a transaction that committed nothing and lost its answer is Failed, moves nothing and leaves the bot as it was",
     &lost_answer_nothing_committed},
    {"a trade of money alone that its wallet cannot decide is healed, answered Failed and logged as possibly owed",
     &lost_answer_undecided_money_only},
    {"a COMMIT that landed with its answer lost: a trade of money alone, the bot paying, is decided by the wallet and Done",
     &money_only_landed_bot_pays},
    {"a COMMIT that landed with its answer lost: a trade of money alone, the player paying, is decided by the wallet and Done",
     &money_only_landed_player_pays},
    {"a transaction that committed nothing and lost its answer: a trade of money alone, the bot paying, is decided by the wallet and Failed",
     &money_only_rolled_back_bot_pays},
    {"a transaction that committed nothing and lost its answer: a trade of money alone, the player paying, is decided by the wallet and Failed",
     &money_only_rolled_back_player_pays},
    {"a COMMIT that landed with its answer lost and a wallet that cannot be read again: a sale to a bot is Done and the wallet is held as not read",
     &landed_commit_with_an_unreadable_wallet},
    {"inventories that contradict each other after a lost answer are undecided: Failed, and memory takes what the database holds",
     &lost_answer_inventories_contradict},
};

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_player_trade_swap_db: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_player_trade_swap_db");
        Database database(owned.url());
        apply_schema(database);
        size_t failed = 0;
        for (const SwapCase& test : kCases) {
            try {
                test.body(database);
                std::cout << "  [ok] " << test.name << std::endl;
            } catch (const std::exception& error) {
                ++failed;
                std::cerr << "  [FAILED] " << test.name << ": " << error.what() << std::endl;
            }
        }
        if (failed != 0) {
            std::cerr << "test_player_trade_swap_db: FAILED: " << failed << " of " << std::size(kCases)
                      << " cases failed\n";
            return 1;
        }
        std::cout << "player trade swap db ok" << std::endl;
    } catch (const std::exception& error) {
        std::cerr << "test_player_trade_swap_db: FAILED: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
