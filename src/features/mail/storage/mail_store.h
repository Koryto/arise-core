#pragma once
// Retail in-game mail's rows (player.mail, item.mail_items, item.mail_claimed_items, migration 111; docs/mail.md "Storage",
// docs/persistence.md). Retail's mail is a backend service whose mails live 30 days and reach offline players (SEEN: the sold
// mail and the entitlement mails), so this one is stored.
//
// An attached item is a live instance, registered (item.track_instances), so it is in one place only: never on a mail and in a
// bag at once (23505 at COMMIT). A claim moves the slot's description into item.mail_claimed_items (not registered) so the
// mail still shows it, claimed, at the same index. Item columns are the inventory's own (PostgresInventoryRepository::read_item).
//
// Every write that moves an item or money is the companion of one inventory save (CharacterPersistence::store_with_money's
// `also`), or a transaction of its own here: the static calls take the caller's open transaction. A claim is guarded by the
// statements that make it (`delete ... where mail_id and slot and instance_id`, `update ... where not copper_claimed`): two
// claims of one mail serialise on the row locks, and the one that finds nothing is refused with MailRefused (Gone), its
// transaction rolled back whole. That guard is the duplicate check.
//
// status_flags is retail's bit mask (1 claimed, 2 deleted, 4 read) and is only ever OR'd, never replaced (SEEN: a bulk delete
// of 2 was answered 7 and 3). Times are Unix milliseconds.
//
// The store names no table (migration 162): it reads and writes through player.mail_*, item.mail_items_of and mail_take_item, and
// economy.marketplace_sales_owed and marketplace_sale_paid_by_mail, each in the caller's session (and so its transaction); a new mail's
// items travel in item.replace_inventory's jsonb shape (add_json_item).
#include "items/inventory.h"
#include "storage/postgres/connection.h"
#include "storage/postgres/wallet_adjust.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <string>
#include <vector>

namespace aoc::storage::pg {

/// A mail write the database refused, and why. Thrown inside the caller's transaction, which then rolls back whole.
class MailRefused : public DatabaseError {
public:
    enum class Reason {
        Gone,  // the mail, the slot or the money is no longer there as the request named it (claimed, deleted, not the character's)
    };
    MailRefused(Reason reason, const std::string& what) : DatabaseError(what), reason_(reason) {}
    Reason reason() const { return reason_; }

private:
    Reason reason_;
};

/// The status bits (FMailHeader/FMailPersistenceData StatusFlags; SEEN in the client code and the captures).
inline constexpr uint32_t kMailClaimed = 1, kMailDeleted = 2, kMailRead = 4;
/// What a mail is (player.mail.kind).
enum class MailKind : int16_t { Gm = 0, MarketplaceSale = 1, MarketplaceReturn = 2, Shop = 3 };

/// One attached item, live (item.mail_items) or claimed (item.mail_claimed_items).
struct MailItemRow {
    int32_t slot = 0;              // the MailItemIndex, 0-9
    aoc::items::ItemInstance item;  // its id: the live instance, or for a claimed copy the attachment's old id
    bool claimed = false;
    int64_t claimed_ms = 0;
    bool operator==(const MailItemRow&) const = default;
};

/// One mail.
struct MailRow {
    std::string id;         // the MailGuid, 32 lowercase hex digits
    std::string character;  // the recipient
    std::string sender, title, body;
    uint32_t flags = 0;
    int64_t issued_ms = 0, expires_ms = 0;
    uint64_t copper = 0;  // the one Money attachment
    bool copper_claimed = false;
    MailKind kind = MailKind::Gm;
    std::optional<int64_t> marketplace_sale;  // economy.marketplace_sales.id of a sale's mail
    std::string listing_id;                   // the listing a returned item came from
    std::vector<MailItemRow> items;           // slot order, live and claimed: mail() and insert(); headers() leaves it empty
    bool has_attachments = false;             // copper, or any item row live or claimed (headers(), mail())
    bool holds_unclaimed = false;             // unclaimed copper or a live item row (headers(), mail())
    bool operator==(const MailRow&) const = default;
};

/// A sale a `hold` run left owed (economy.marketplace_sales.paid_at null).
struct MailOwedSale {
    int64_t id = 0;
    std::string seller;
    int64_t node = 0;
    std::string item_name;
    int32_t quantity = 0;
    uint64_t price = 0;  // per unit
    double sold_at = 0;  // unix seconds
};

/// What one expiry sweep removed.
struct MailSwept {
    std::string id, character;
    uint32_t flags = 0;
    uint64_t copper_discarded = 0;                  // a deleted mail's unclaimed money (logged)
    std::vector<aoc::items::ItemInstance> discarded;  // a deleted mail's live items (logged one by one)
};

class MailStore {
public:
    explicit MailStore(Database& database) : database_(database) {}

    /// Reads player.mail once: throws DatabaseError when the tables cannot be read (migration 162 not applied, no database).
    void probe();
    /// The character's mails that are not DELETED, the newest `limit`, in ascending IssueDate (the one captured list: 3 of 3).
    /// Throws.
    std::vector<MailRow> headers(const std::string& character, size_t limit);
    /// The character's newest `limit` mails, DELETED ones included (the GM command). Throws.
    std::vector<MailRow> recent(const std::string& character, size_t limit);
    /// One mail of the character, with its items; nullopt when it is not there or not the character's. Throws.
    std::optional<MailRow> mail(const std::string& character, const std::string& id);
    /// The character's mails neither read, claimed nor deleted ((flags & 7) = 0): NumUnreadMail. Throws.
    int32_t unread(const std::string& character);
    struct Flagged {
        std::string id;
        uint32_t before = 0, after = 0;
        bool operator==(const Flagged&) const = default;
    };
    /// `bits` OR'd into each of `ids` that is the character's, on one statement, skipping a mail that still holds an unclaimed
    /// attachment when `skip_attached` (the bulk delete's rule). Each mail touched, with its flags before and after. Throws.
    std::vector<Flagged> or_flags(const std::string& character, const std::vector<std::string>& ids, uint32_t bits,
                                  bool skip_attached);
    /// The money alone, claimed in a transaction of its own (no item moves): the guarded copper update, `currency`'s
    /// economy.adjust and the claimed flag when nothing is left. Throws MailRefused(Gone) when there is no unclaimed money.
    struct CopperClaim {
        uint64_t copper = 0;
        int64_t balance = 0;  // the wallet's stored balance after it
        uint32_t flags = 0;   // the mail's flags after it
    };
    CopperClaim claim_copper(const std::string& character, const std::string& mail, uint64_t currency);

    /// The expiry sweep: up to `limit` mails past `now_ms` that are DELETED (their attachments go with them) or hold nothing
    /// left to claim are removed, each listed. A past-expiry mail with an unclaimed attachment stays (docs/mail.md M27). Throws.
    std::vector<MailSwept> sweep(int64_t now_ms, size_t limit);
    /// The GM command's: the character's mails expire now (expires_ms = issued_ms, or now when that is earlier). Their count.
    size_t expire_now(const std::string& character, int64_t now_ms);
    /// The one character whose name is `name`, any case: its id and its name as stored; nullopt for none or more than one (the
    /// GM command's). Throws.
    std::optional<std::pair<std::string, std::string>> character_named(const std::string& name);
    /// Up to `limit` owed sales of sellers that still exist, oldest first. Throws.
    std::vector<MailOwedSale> owed_sales(size_t limit);
    /// One owed sale mailed: its guarded `paid_at is null` update to paid_by 2 and the sold mail, one transaction. False when
    /// another run paid it first (nothing stored). Throws.
    bool mail_owed_sale(const MailOwedSale& sale, const MailRow& mail, double now);

    // ---- on the caller's transaction ----
    /// The new mail and its items (every one live). Throws (23505: an attached instance is held elsewhere, or the id is taken).
    static void insert(Session& session, const MailRow& mail);
    /// A claim's items: each of `wanted` (slot and instance) deleted from item.mail_items of a mail of the character that is not
    /// DELETED, and its copy put in item.mail_claimed_items. Throws MailRefused(Gone) when one of them is not there.
    static void take_items(Session& session, const std::string& character, const std::string& mail,
                           const std::vector<MailItemRow>& wanted, int64_t now_ms);
    /// A claim's money: copper_claimed set on a mail of the character that is not DELETED and holds unclaimed copper; returns it.
    /// Throws MailRefused(Gone) when there is none.
    static uint64_t take_copper(Session& session, const std::string& character, const std::string& mail);
    /// After a claim's takes: the CLAIMED bit when nothing is left to claim. Returns the mail's flags.
    static uint32_t mark_claimed_if_done(Session& session, const std::string& mail);

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
