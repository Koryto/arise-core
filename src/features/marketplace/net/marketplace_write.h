#pragma once
// MarketplaceWrite: one stored step of the market (a listing, a purchase, a removal, a description) as VALUES and ONE
// transaction on the worker's own connection (docs/marketplace.md "Storage", docs/persistence.md "Node writes"). The statement order is:
// the staged bags, the buyer's coin, the listing's take or insert, the seller's coin, the treasury, the sale row, the sold mail.
//
// It takes values only -- no GameServer, no world, no cache, no companion_/reason_ of a repository -- so it runs on the
// MarketplaceWorker thread. The game thread's continuation adopts the result.
//
// How the outcome tells a refusal from a doubt (docs/persistence.md "Node writes", CharacterPersistence::nothing_committed):
//   - the statements before COMMIT: the database's own refusal says what (Stale AR002, NoFunds AR001, Gone, Failed), a statement over
//     its timeout (57014) or a connection that went away (no SQLSTATE, 08, 57P, 58) is Maintenance -- the server rolls a dropped
//     transaction back, so nothing was stored.
//   - the COMMIT: a connection that goes away there is Doubt -- the transaction may have landed. A read AFTER a COMMIT that returned
//     (the unread mail count) is not a doubt: the step is Done, `unread` empty. A COMMIT the server refused with a SQLSTATE of its own (a deferred key, 23505) is Failed: it
//     rolled back.
// There is no retry here: a repeated store could write twice.
#include "features/mail/storage/mail_store.h"
#include "features/marketplace/storage/marketplace_store.h"
#include "features/marketplace/storage/marketplace_store_reads.h"
#include "items/staging_inventory_repository.h"
#include "storage/postgres/connection.h"
#include "storage/postgres/item_reason.h"
#include "storage/postgres/money_tag.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace aoc::marketplace {

/// What one stored step writes. Absent parts are skipped.
struct MarketplaceWriteJob {
    /// The seller's or buyer's bags, stored against the revision they were derived from (AR002 when another writer got there).
    std::optional<aoc::items::StagedInventory> inventory;
    std::optional<aoc::storage::pg::ItemTag> reason;  // the item ledger's reason (MarketplaceList, ...) and the lineage of the instances the step mints

    /// The coin that moves with the bags: `character`'s `currency` by `delta` (a fee or a price is negative); zero skips it. `delta_tag`
    /// says what for in the money ledger (docs/item-ledger.md "Money"); a delta without one fails the job and stores nothing.
    std::string character;
    uint64_t currency = 0;
    int64_t delta = 0;
    std::optional<aoc::storage::pg::MoneyTag> delta_tag;

    struct Storefront {
        int64_t node = 0;
        std::string character, description;
        double issued_at = 0;
    };
    std::optional<Storefront> storefront;                             // ensure_storefront, before the insert
    std::optional<aoc::storage::pg::MarketplaceListingRow> insert;   // a new listing
    struct Take {
        std::string listing;
        int64_t node = 0;
        int32_t quantity = 0;
        double now = 0;
    };
    std::optional<Take> take;  // a purchase's quantity, by the store's guard
    struct Removal {
        std::string listing;
        int64_t node = 0;
        std::string seller;
        int32_t quantity = 0;
    };
    std::optional<Removal> removal;
    struct Description {
        int64_t node = 0;
        std::string character, description;
        double issued_at = 0;  // the storefront's issued_at when the description makes it (a seller with nothing listed)
    };
    std::optional<Description> description;

    /// The seller is paid in the purse at the sale (the stand-in): `pay_seller` copper of `currency` to `seller`. Its ledger row and the
    /// treasury's name `character`, the buyer.
    std::string seller;
    int64_t pay_seller = 0;
    int64_t node = 0;      // the treasury's node
    int64_t credited = 0;  // the tax the treasury takes (already capped by the caller), 0 = none
    std::optional<aoc::storage::pg::MarketplaceSaleRow> sale;
    /// The sold mail, stored with the sale (its marketplace_sale is set to the sale's id).
    std::optional<aoc::storage::pg::MailRow> mail;
};

enum class MarketplaceWriteOutcome {
    Done,         // committed
    Stale,        // AR002: the bags moved since they were read; nothing stored
    NoFunds,      // AR001: a purse cannot pay; nothing stored
    Gone,         // the store refused the row (sold out, removed, not the seller's); nothing stored
    Failed,       // another refusal of the database or of the job; nothing stored
    Maintenance,  // statement timeout (57014) or a connection lost before the COMMIT; nothing stored
    Doubt,        // the connection was lost at or after the COMMIT: the transaction may have landed
};

/// What the transaction read, as absolute values (set only when Done).
struct MarketplaceWriteResult {
    MarketplaceWriteOutcome outcome = MarketplaceWriteOutcome::Failed;
    std::string what;      // the exception's text, for the log
    std::string sqlstate;  // its SQLSTATE, when it had one
    std::optional<uint64_t> bag_revision;   // the stored revision of the bags
    std::optional<int64_t> buyer_balance;   // `character`'s balance after its delta
    std::optional<int64_t> seller_balance;  // `seller`'s after the sale's pay
    std::optional<int64_t> treasury;        // the node's copper after the credit
    std::optional<int64_t> sale_id;
    std::optional<int32_t> unread;          // the mail's recipient's unread count, read after the commit
};

/// Runs `job` as ONE transaction on `database` (the worker's own connection: Database(reads_connection_url(url), 1)); a session
/// setting statement_timeout bounds each statement, lock waits included. Never throws for a database failure.
MarketplaceWriteResult run_marketplace_write(aoc::storage::pg::Database& database, const MarketplaceWriteJob& job,
                                             std::chrono::milliseconds statement_timeout = aoc::storage::pg::kWorkerStatementTimeout);

}  // namespace aoc::marketplace
