// run_marketplace_write (features/marketplace/net/marketplace_write.h) on the real stores: a listing, a purchase, a removal and a
// description each commit every row of the step in ONE transaction, and the result's absolute values equal the database's. A stale
// bag revision (Stale, AR002), a purse that is short (NoFunds, AR001), a row lock held past the statement timeout (Maintenance,
// 57014) and a connection killed while the transaction waited (Maintenance) store nothing; a connection killed during the COMMIT
// is Doubt. The step that follows a killed connection runs on the same Database: the pool opens a new one. A fee is a marketplace_fee
// row, a purchase is three legs of one transfer in the money ledger, and a coin move with no tag stores nothing.
//
// Needs AOC_DATABASE_URL and skips without one; a database of its own (OwnDatabase). Every check throws rather than assert()s, so a
// failed one still leaves through OwnDatabase's destructor.
#include "features/marketplace/net/marketplace_write.h"

#include "features/marketplace/storage/marketplace_store_reads.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>

using namespace aoc::storage::pg;
using namespace aoc::items;
using namespace aoc::marketplace;
using Outcome = MarketplaceWriteOutcome;

namespace {

constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;
constexpr uint64_t kOak = 0x63484c5856bcULL;
constexpr int64_t kNode = 0x62d024b45678LL;
constexpr double kNow = 1'790'000'000.0;
constexpr int64_t kNowMs = 1'790'000'000'000LL;
const char* const kWriterName = "aoc_marketplace_write_test";

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

ItemInstance oak(uint64_t n, uint32_t quantity) {
    return ItemInstance{id_of(n), {kOak, 0}, ItemCreationState{1, 100.0f, 777}, quantity};
}

const std::string kSeller = id_of(0xC01), kBuyer = id_of(0xB01);

int64_t scalar(Database& database, const std::string& sql) { return database.session().exec(sql).integer(0, 0); }

MarketplaceListingRow listing_row(uint64_t n, const ItemInstance& item) {
    MarketplaceListingRow out;
    out.id = id_of(n);
    out.node = kNode;
    out.seller = kSeller;
    out.seller_name = "Seller";
    out.item = item;
    out.item_name = "Oak Wood";
    out.price = 100;
    out.issued_at = kNow;
    out.expires_at = kNow + 259200.0;
    return out;
}

/// The owner's stored bags as a staged inventory, derived from the revision the database holds.
StagedInventory staged(Database& database, const std::string& owner) {
    auto session = database.session();
    auto snapshot = PostgresInventoryRepository::load_stored(session, owner);
    if (!snapshot) throw std::runtime_error("no inventory for " + owner);
    const auto revision = snapshot->revision;
    return StagedInventory{std::move(*snapshot), revision};
}

/// Everything a step could write, as one comparable text: "nothing stored" is this text unchanged.
std::string fingerprint(Database& database) {
    std::ostringstream out;
    for (const std::string& sql : {
             "select count(*) from inventory_items",
             "select coalesce(sum(revision), 0) from inventories",
             "select coalesce(sum(amount), 0) from character_currencies",
             "select count(*) from node.marketplace_listings",
             "select coalesce(sum(quantity), 0) from node.marketplace_listings",
             "select count(*) from node.marketplace_storefronts",
             "select count(*) from economy.marketplace_sales",
             "select count(*) from player.mail",
             "select coalesce(sum(copper), 0) from node.node_inventories"})
        out << scalar(database, sql) << "|";
    return out.str();
}

MarketplaceWriteJob description_job(const std::string& text) {
    MarketplaceWriteJob job;
    job.description = MarketplaceWriteJob::Description{kNode, kSeller, text, kNow + 3};
    return job;
}

std::string with_application_name(const std::string& url) {
    return url + (url.find('?') == std::string::npos && url.rfind("postgres", 0) == 0 ? "?" : url.rfind("postgres", 0) == 0 ? "&" : " ") +
           "application_name=" + kWriterName;
}

/// Polls pg_stat_activity until the writer's backend satisfies `where`, then ends it (pg_terminate_backend).
bool kill_writer_when(Database& database, const std::string& where) {
    for (int attempt = 0; attempt < 100; ++attempt) {
        const auto killed = database.session().exec(
            "select count(*) from (select pg_terminate_backend(pid) from pg_stat_activity where application_name = '" +
            std::string(kWriterName) + "' and datname = current_database() and " + where + ") k");
        if (killed.integer(0, 0) > 0) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return false;
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_marketplace_write: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_marketplace_write");
        Database database(owned.url());
        check(apply_schema(database) >= 125, "the schema is migrated");
        for (const auto& [id, name] : {std::pair{kSeller, "Seller"}, std::pair{kBuyer, "Buyer"}})
            database.session().exec("insert into player.characters (id, name, class_name, level) values ($1, $2, 'Fighter', 10)",
                                    {id, name});
        WalletStore wallets(database);
        wallets.adjust(kSeller, kCopper, 500, aoc::test::kSeedMoney);
        wallets.adjust(kBuyer, kCopper, 1000, aoc::test::kSeedMoney);
        PostgresInventoryRepository repository(database);
        for (const auto& owner : {kSeller, kBuyer}) {
            InventorySnapshot first;
            first.owner_id = owner;
            first.class_name = "Fighter";
            first.backpack_capacity = 10;
            first.starting_equipment_granted = true;
            if (owner == kSeller) {
                first.backpack.emplace(0, oak(0x100, 20));
                first.backpack.emplace(1, oak(0x101, 3));
            }
            repository.save_from(first, 0);
        }
        MailStore mails(database);

        // The worker's own connection, as the market opens it (the reads' options), under a name the test can find.
        Database writer(with_application_name(reads_connection_url(owned.url())), 1);
        const auto run = [&](const MarketplaceWriteJob& job, std::chrono::milliseconds timeout = std::chrono::seconds(5)) {
            return run_marketplace_write(writer, job, timeout);
        };
        const auto nothing_stored = [&](const MarketplaceWriteJob& job, Outcome expected, const char* what,
                                        std::chrono::milliseconds timeout = std::chrono::seconds(5)) {
            const auto before = fingerprint(database);
            const auto result = run(job, timeout);
            check(result.outcome == expected, std::string(what) + ": outcome " + std::to_string(static_cast<int>(result.outcome)) +
                                                  " (" + result.what + ")");
            check(fingerprint(database) == before, std::string(what) + ": nothing was stored");
            check(!result.bag_revision && !result.buyer_balance && !result.treasury && !result.unread,
                  std::string(what) + ": no value to adopt");
            return result;
        };

        // ---- a listing: the ware leaves the bags into escrow, the fee leaves the purse, the storefront and the listing appear ----
        const auto wood = listing_row(0x1001, oak(0x100, 20));
        {
            MarketplaceWriteJob job;
            job.inventory = staged(database, kSeller);
            job.inventory->snapshot.backpack.erase(0);
            job.reason = aoc::storage::pg::ItemTag{aoc::storage::pg::ItemReason::MarketplaceList};
            job.character = kSeller;
            job.currency = kCopper;
            job.delta = -50;
            job.delta_tag = MoneyTag{MoneyReason::MarketplaceFee};
            job.storefront = MarketplaceWriteJob::Storefront{kNode, kSeller, "Seller's Storefront", kNow};
            job.insert = wood;
            const auto result = run(job);
            check(result.outcome == Outcome::Done, "the listing commits: " + result.what);
            check(scalar(database, "select count(*) from node.marketplace_listings") == 1 &&
                      scalar(database, "select count(*) from node.marketplace_storefronts") == 1,
                  "the listing and the storefront are stored");
            check(scalar(database, "select count(*) from inventory_items where character_id = '" + kSeller + "'") == 1,
                  "one ware is left in the seller's bags");
            check(wallets.adjust(kSeller, kCopper, 0, aoc::test::kSeedMoney) == 450 && result.buyer_balance == 450, "the fee left the purse; the result says 450");
            check(scalar(database, "select count(*) from economy.money_ledger where reason = 'marketplace_fee' and holder = '" + kSeller +
                                       "' and party_kind = 'system' and delta = -50") == 1,
                  "the fee is a marketplace_fee row naming nobody");
            auto session = database.session();
            check(result.bag_revision == PostgresInventoryRepository::load_stored(session, kSeller)->revision,
                  "the result's revision is the stored one");
            check(scalar(database, "select count(*) from item.ledger_entries where reason = 'marketplace_list'") >= 1,
                  "the ledger carries the reason");
        }

        // ---- refusals store nothing ----
        {
            // Stale: the bags moved since they were read.
            MarketplaceWriteJob job;
            job.inventory = staged(database, kBuyer);
            job.inventory->snapshot.backpack.emplace(0, oak(0x200, 1));
            job.inventory->loaded_revision = *job.inventory->loaded_revision + 7;
            job.character = kBuyer;
            job.currency = kCopper;
            job.delta = -10;
            job.delta_tag = MoneyTag{MoneyReason::MarketplaceBuy, PartyKind::Character, kSeller};
            const auto result = nothing_stored(job, Outcome::Stale, "a moved bag revision");
            check(result.sqlstate == kStaleRevision, "Stale is AR002");

            // NoFunds: the purse is short; the bags stored before the debit are undone.
            job.inventory = staged(database, kBuyer);
            job.inventory->snapshot.backpack.emplace(0, oak(0x200, 1));
            job.delta = -5000;
            const auto poor = nothing_stored(job, Outcome::NoFunds, "a short purse");
            check(poor.sqlstate == kInsufficientFunds, "NoFunds is AR001");

            // Gone: a purchase of a listing that is not there stores nothing, not even the bags and the debit before it.
            job.delta = -10;
            job.take = MarketplaceWriteJob::Take{id_of(0xDEAD), kNode, 1, kNow + 1};
            nothing_stored(job, Outcome::Gone, "a listing that is gone");

            // Failed: a coin move with no reason. The ledger could not say what it was for, so the step stores nothing.
            job.take.reset();
            job.delta_tag.reset();
            nothing_stored(job, Outcome::Failed, "a delta with no tag");
        }

        // ---- a purchase: bags, buyer's coin, take, seller's coin, treasury, sale, sold mail; ONE commit ----
        {
            MarketplaceWriteJob job;
            job.inventory = staged(database, kBuyer);
            job.inventory->snapshot.backpack.emplace(0, oak(0x300, 5));
            job.reason = aoc::storage::pg::ItemTag{aoc::storage::pg::ItemReason::MarketplaceBuy};
            job.reason->from.emplace(id_of(0x300), wood.item.id);   // as plan_purchase: the bought instance is made from the listed one
            job.character = kBuyer;
            job.currency = kCopper;
            job.delta = -525;  // 5 x 100 and 25 tax
            job.delta_tag = MoneyTag{MoneyReason::MarketplaceBuy, PartyKind::Character, kSeller};
            job.take = MarketplaceWriteJob::Take{wood.id, kNode, 5, kNow + 1};
            job.seller = kSeller;
            job.pay_seller = 500;
            job.node = kNode;
            job.credited = 20;
            job.sale = MarketplaceSaleRow{wood.id, kNode, kSeller, kBuyer, kOak, "Oak Wood", 5, 100, 25, kNow + 1, true, 1};
            MailRow mail;
            mail.id = id_of(0xA5);
            mail.character = kSeller;
            mail.sender = "System";
            mail.title = "Marketplace item sold at Winstead";
            mail.body = "Sold.";
            mail.issued_ms = kNowMs;
            mail.expires_ms = kNowMs + 2'592'000'000LL;
            mail.copper = 500;
            mail.kind = MailKind::MarketplaceSale;
            job.mail = mail;
            const auto result = run(job);
            check(result.outcome == Outcome::Done, "the purchase commits: " + result.what);
            check(scalar(database, "select quantity from node.marketplace_listings") == 15, "the listing holds what is left");
            check(result.buyer_balance == 475 && wallets.adjust(kBuyer, kCopper, 0, aoc::test::kSeedMoney) == 475, "the buyer's purse: result = database");
            check(result.seller_balance == 950 && wallets.adjust(kSeller, kCopper, 0, aoc::test::kSeedMoney) == 950, "the seller's purse: result = database");
            check(result.treasury == 20 && scalar(database, "select copper from node.node_inventories") == 20,
                  "the treasury: result = database");
            check(scalar(database, "select count(*) from economy.money_ledger where reason = 'marketplace_buy' and holder = '" + kBuyer +
                                       "' and party_kind = 'character' and party = '" + kSeller + "' and delta = -525") == 1 &&
                      scalar(database, "select count(*) from economy.money_ledger where reason = 'marketplace_sale' and holder = '" + kSeller +
                                           "' and party_kind = 'character' and party = '" + kBuyer + "' and delta = 500") == 1 &&
                      scalar(database, "select count(*) from economy.money_ledger where reason = 'marketplace_tax' and holder_kind = 'node' and "
                                       "party_kind = 'character' and party = '" + kBuyer + "' and delta = 20") == 1,
                  "the buyer's leg names the seller, the seller's and the treasury's name the buyer");
            check(scalar(database, "select count(distinct transfer) from economy.money_ledger where reason in "
                                   "('marketplace_buy', 'marketplace_sale', 'marketplace_tax')") == 1,
                  "the three legs are one transfer");
            check(result.sale_id && scalar(database, "select max(id) from economy.marketplace_sales") == *result.sale_id &&
                      scalar(database, "select count(*) from economy.marketplace_sales") == 1,
                  "the sale row");
            const auto sold = mails.mail(kSeller, id_of(0xA5));
            check(sold && sold->marketplace_sale == result.sale_id && sold->copper == 500, "the sold mail names the sale");
            check(result.unread == 1 && mails.unread(kSeller) == 1, "the unread count: result = database");
            auto session = database.session();
            check(result.bag_revision == PostgresInventoryRepository::load_stored(session, kBuyer)->revision &&
                      PostgresInventoryRepository::load_stored(session, kBuyer)->backpack.count(0) == 1,
                  "the buyer's bags: result = database");
            check(scalar(database, "select count(*) from item.ledger_entries where instance_id = '" + id_of(0x300) + "' and reason = 'marketplace_buy' and from_instance = '" + wood.item.id + "'") == 1,
                  "the ledger books the bought ware as made from the listed one");
        }

        // ---- a row lock held past the timeout, and a connection killed while the step waits for it: Maintenance, nothing stored ----
        {
            MarketplaceWriteJob job;
            job.inventory = staged(database, kBuyer);
            job.inventory->snapshot.backpack.emplace(1, oak(0x301, 1));
            job.character = kBuyer;
            job.currency = kCopper;
            job.delta = -10;
            job.delta_tag = MoneyTag{MoneyReason::MarketplaceBuy, PartyKind::Character, kSeller};
            job.take = MarketplaceWriteJob::Take{wood.id, kNode, 1, kNow + 1};

            Database holder(owned.url());
            auto session = holder.session();
            Transaction lock(session);
            session.exec("select 1 from node.marketplace_listings where id = $1 for update", {wood.id});

            const auto begun = std::chrono::steady_clock::now();
            const auto timed_out = nothing_stored(job, Outcome::Maintenance, "a lock past the statement timeout",
                                                  std::chrono::milliseconds(300));
            check(timed_out.sqlstate == "57014", "the timeout is 57014: " + timed_out.sqlstate);
            check(std::chrono::steady_clock::now() - begun < std::chrono::seconds(5), "it did not wait for the lock");

            const auto before = fingerprint(database);
            MarketplaceWriteResult killed;
            std::thread worker([&] { killed = run(job, std::chrono::seconds(30)); });
            const bool found = kill_writer_when(database, "wait_event_type = 'Lock'");
            worker.join();
            check(found, "the writer's backend was found waiting for the lock");
            check(killed.outcome == Outcome::Maintenance, "a connection killed mid-transaction is Maintenance: " + killed.what);
            check(fingerprint(database) == before, "and nothing was stored");
        }

        // The lock is released; the same Database opens a new connection and the step runs (no retry inside the call above).
        {
            const auto result = run(description_job("A new description"));
            check(result.outcome == Outcome::Done, "the next step runs on a new connection: " + result.what);
            check(database.session().exec("select description from node.marketplace_storefronts").text(0, 0) == "A new description",
                  "a description commits");
            // The description is an upsert: a character with no storefront at the node gets one, issued at the job's time (a seller with
            // nothing listed may describe).
            MarketplaceWriteJob made;
            made.description = MarketplaceWriteJob::Description{kNode, kBuyer, "Buyer words", kNow + 4};
            const auto created = run(made);
            check(created.outcome == Outcome::Done, "a description with no storefront commits: " + created.what);
            auto session = database.session();
            const auto row = session.exec("select description, issued_at from node.marketplace_storefronts where character_id = $1", {kBuyer});
            check(row.rows() == 1 && row.text(0, 0) == "Buyer words" && row.real(0, 1) == kNow + 4, "the storefront it made holds the text");
            session.exec("delete from node.marketplace_storefronts where character_id = $1", {kBuyer});
        }

        // ---- a connection killed during the COMMIT is Doubt, and here the transaction did not land ----
        {
            database.session().exec(
                "create function public.slow_commit() returns trigger language plpgsql as $$ begin perform pg_sleep(3); return null; end $$");
            database.session().exec("create constraint trigger slow_commit after insert on economy.marketplace_sales deferrable"
                                    " initially deferred for each row execute function public.slow_commit()");
            MarketplaceWriteJob job;
            job.sale = MarketplaceSaleRow{wood.id, kNode, kSeller, kBuyer, kOak, "Oak Wood", 1, 100, 5, kNow + 2, false, 1};
            const auto before = fingerprint(database);
            MarketplaceWriteResult result;
            std::thread worker([&] { result = run(job); });
            const bool found = kill_writer_when(database, "state = 'active' and query like 'COMMIT%'");
            worker.join();
            check(found, "the writer's backend was found inside its COMMIT");
            check(result.outcome == Outcome::Doubt, "a connection lost at the COMMIT is Doubt: " + result.what);
            check(fingerprint(database) == before, "the killed transaction did not land");
            database.session().exec("drop trigger slow_commit on economy.marketplace_sales");
        }

        // ---- a read that fails AFTER a COMMIT that returned is not a doubt: the step is Done, with no unread count ----
        // (review of feature/market-listings-db, 2026-10-31: the unread read was classed Doubt, so a stored sale was answered ERROR_GENERIC
        // and the bags and purse read again.) The COMMIT is slowed by 1 s; while it runs another session queues an ACCESS EXCLUSIVE lock on
        // player.mail, which is granted the moment the COMMIT lets go and so stands in front of the unread count's select; the writer's backend is ended
        // while that select waits, so the read fails.
        {
            database.session().exec(
                "create function public.commit_for_1s() returns trigger language plpgsql as $$ begin perform pg_sleep(1); return null; end $$");
            database.session().exec("create constraint trigger commit_for_1s after insert on economy.marketplace_sales deferrable"
                                    " initially deferred for each row execute function public.commit_for_1s()");
            MarketplaceWriteJob job;
            job.sale = MarketplaceSaleRow{wood.id, kNode, kSeller, kBuyer, kOak, "Oak Wood", 1, 100, 5, kNow + 3, true, 1};
            MailRow mail;
            mail.id = id_of(0xA6);
            mail.character = kSeller;
            mail.sender = "System";
            mail.title = "Marketplace item sold at Winstead";
            mail.body = "Sold.";
            mail.issued_ms = kNowMs;
            mail.expires_ms = kNowMs + 2'592'000'000LL;
            mail.copper = 0;
            mail.kind = MailKind::MarketplaceSale;
            job.mail = mail;
            const auto sales_before = scalar(database, "select count(*) from economy.marketplace_sales");
            const auto mails_before = scalar(database, "select count(*) from player.mail");
            std::thread holder([&] {
                Database other(owned.url());  // connected before the COMMIT starts: the lock request must be in during its 1 s
                auto session = other.session();
                bool committing = false;
                for (int attempt = 0; attempt < 200 && !committing; ++attempt) {
                    committing = database.session().exec(
                        "select count(*) from pg_stat_activity where application_name = '" + std::string(kWriterName) +
                        "' and datname = current_database() and state = 'active' and query like 'COMMIT%'").integer(0, 0) > 0;
                    if (!committing) std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
                if (!committing) return;
                Transaction lock(session);
                session.exec("lock table player.mail in access exclusive mode");  // granted when the COMMIT lets go
                // The unread count's select now waits behind the lock; the writer's backend is ended there, so the read fails.
                kill_writer_when(database, "wait_event_type = 'Lock'");
            });
            const auto result = run(job);
            holder.join();
            database.session().exec("drop trigger commit_for_1s on economy.marketplace_sales");
            check(scalar(database, "select count(*) from economy.marketplace_sales") == sales_before + 1 &&
                      scalar(database, "select count(*) from player.mail") == mails_before + 1,
                  "the sale and its mail are stored (the COMMIT returned)");
            check(result.outcome == Outcome::Done, "a failed unread count after a returned COMMIT leaves the step Done, not Doubt: " + result.what);
            check(!result.unread, "and the count is empty: there is none to send");
            check(result.sale_id.has_value(), "the sale's id is still the result's");
        }

        // ---- a removal: the rest of the listing comes back to the bags, the listing is deleted ----
        {
            MarketplaceWriteJob job;
            job.inventory = staged(database, kSeller);
            job.inventory->snapshot.backpack.emplace(0, oak(0x400, 15));
            job.reason = aoc::storage::pg::ItemTag{aoc::storage::pg::ItemReason::MarketplaceRemove};
            job.reason->from.emplace(id_of(0x400), wood.item.id);   // as plan_removal
            job.removal = MarketplaceWriteJob::Removal{wood.id, kNode, kSeller, 15};
            const auto result = run(job);
            check(result.outcome == Outcome::Done, "the removal commits: " + result.what);
            check(scalar(database, "select count(*) from node.marketplace_listings") == 0, "the listing is deleted");
            auto session = database.session();
            const auto bags = PostgresInventoryRepository::load_stored(session, kSeller);
            check(bags && bags->backpack.at(0).quantity == 15 && result.bag_revision == bags->revision,
                  "the returned ware is in the bags; the result's revision is the stored one");
            check(!result.buyer_balance, "a removal moves no coin");
            check(scalar(database, "select count(*) from item.ledger_entries where instance_id = '" + id_of(0x400) + "' and reason = 'marketplace_remove' and from_instance = '" + wood.item.id + "'") == 1,
                  "the ledger books the returned ware as made from the listed one");
        }
    } catch (const std::exception& error) {
        std::cerr << "test_marketplace_write: FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_marketplace_write: all checks passed\n";
    return 0;
}
