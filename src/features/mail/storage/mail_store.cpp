#include "features/mail/storage/mail_store.h"

#include "storage/postgres/inventory_repository.h"

#include <format>
#include <set>
#include <stdexcept>

namespace aoc::storage::pg {

namespace {

std::string u64(uint64_t value) { return std::to_string(value); }
std::string i64(int64_t value) { return std::to_string(value); }
std::string seconds(double value) { return std::format("{}", value); }

// A text[] literal of mail ids: 32 lowercase hex digits each (checked), so no quoting is needed.
std::string id_array(const std::vector<std::string>& ids) {
    std::string out = "{";
    for (const auto& id : ids) {
        if (id.size() != 32 || id.find_first_not_of("0123456789abcdef") != std::string::npos)
            throw std::invalid_argument("A mail id is 32 lowercase hex digits");
        if (out.size() > 1) out += ',';
        out += id;
    }
    return out + "}";
}

// A row of player.mail_list or player.mail_of (migration 162), in their column order.
MailRow read_mail(const Result& rows, int row) {
    MailRow out;
    out.id = rows.text(row, 0);
    out.character = rows.text(row, 1);
    out.sender = rows.text(row, 2);
    out.title = rows.text(row, 3);
    out.body = rows.text(row, 4);
    out.flags = static_cast<uint32_t>(rows.integer(row, 5));
    out.issued_ms = rows.integer(row, 6);
    out.expires_ms = rows.integer(row, 7);
    out.copper = static_cast<uint64_t>(rows.integer(row, 8));
    out.copper_claimed = rows.boolean(row, 9);
    out.kind = static_cast<MailKind>(rows.integer(row, 10));
    if (!rows.null(row, 11)) out.marketplace_sale = rows.integer(row, 11);
    out.listing_id = rows.text(row, 12);
    const bool live = rows.boolean(row, 13);
    const bool claimed = rows.boolean(row, 14);
    out.has_attachments = out.copper > 0 || live || claimed;
    out.holds_unclaimed = (out.copper > 0 && !out.copper_claimed) || live;
    return out;
}

// The item columns from 3 on are the inventory's order (PostgresInventoryRepository::read_item), custom_data and enchantment by name.
std::vector<MailItemRow> read_items(Session& session, const std::string& mail) {
    const auto rows = session.exec("select * from item.mail_items_of($1)", {mail});
    std::vector<MailItemRow> out;
    for (int row = 0; row < rows.rows(); ++row) {
        MailItemRow item;
        item.slot = static_cast<int32_t>(rows.integer(row, 0));
        item.claimed = rows.boolean(row, 1);
        item.claimed_ms = rows.integer(row, 2);
        item.item = aoc::items::PostgresInventoryRepository::read_item(rows, row, 3);
        out.push_back(std::move(item));
    }
    return out;
}

std::vector<MailRow> list(Database& database, const std::string& character, size_t limit, bool deleted_too) {
    auto session = database.session();
    // The newest `limit`, then in ascending issue: the client keeps the server's order (no sort was seen, protocol-ref).
    const auto rows = session.exec("select * from player.mail_list($1, $2::integer, $3::boolean)",
                                   {character, std::to_string(limit), deleted_too ? "true" : "false"});
    std::vector<MailRow> out;
    for (int row = 0; row < rows.rows(); ++row) out.push_back(read_mail(rows, row));
    return out;
}

}  // namespace

void MailStore::probe() {
    auto session = database_.session();
    // The list function reads all three tables (migration 162).
    session.exec("select 1 from player.mail_list('', 1, true)");
}

std::vector<MailRow> MailStore::headers(const std::string& character, size_t limit) {
    return list(database_, character, limit, false);
}

std::vector<MailRow> MailStore::recent(const std::string& character, size_t limit) {
    return list(database_, character, limit, true);
}

std::optional<MailRow> MailStore::mail(const std::string& character, const std::string& id) {
    auto session = database_.session();
    const auto rows = session.exec("select * from player.mail_of($1, $2)", {character, id});
    if (rows.empty()) return std::nullopt;
    auto out = read_mail(rows, 0);
    out.items = read_items(session, id);
    return out;
}

int32_t MailStore::unread(const std::string& character) {
    auto session = database_.session();
    return static_cast<int32_t>(session.exec("select player.mail_unread($1)", {character}).integer(0, 0));
}

std::vector<MailStore::Flagged> MailStore::or_flags(const std::string& character, const std::vector<std::string>& ids,
                                                    uint32_t bits, bool skip_attached) {
    if (ids.empty() || !bits) return {};
    if (bits > 7) throw std::invalid_argument("A mail's status bits are 1, 2 and 4");
    auto session = database_.session();
    const auto rows = session.exec(
        "select * from player.mail_or_flags($1, $2::text[], $3::integer, $4::boolean)",
        {character, id_array(ids), std::to_string(bits), skip_attached ? "true" : "false"});
    std::vector<Flagged> out;
    for (int row = 0; row < rows.rows(); ++row)
        out.push_back({rows.text(row, 0), static_cast<uint32_t>(rows.integer(row, 1)), static_cast<uint32_t>(rows.integer(row, 2))});
    return out;
}

MailStore::CopperClaim MailStore::claim_copper(const std::string& character, const std::string& mail, uint64_t currency) {
    if (character.empty() || !currency || currency > static_cast<uint64_t>(INT64_MAX))
        throw std::invalid_argument("A mail's money claim needs a character and a storable CurrencyDef");
    auto session = database_.session();
    Transaction transaction(session);
    CopperClaim out;
    out.copper = take_copper(session, character, mail);
    // economy.adjust (migration 30), as WalletStore::adjust: the wallet moves under its row lock in this transaction.
    out.balance = adjust_wallet(session, character, currency, static_cast<int64_t>(out.copper), {MoneyReason::MailClaim});
    out.flags = mark_claimed_if_done(session, mail);
    transaction.commit();
    return out;
}

std::vector<MailSwept> MailStore::sweep(int64_t now_ms, size_t limit) {
    auto session = database_.session();
    // One statement (migration 162): the mails locked (skip locked), read with their live items -- only a DELETED one can hold any, and each is logged by the
    // caller -- and deleted. A row per mail and item, mails in sweep order, items in slot order; a mail without one has null item columns.
    const auto rows = session.exec("select * from player.mail_sweep($1::bigint, $2::integer)", {i64(now_ms), std::to_string(limit)});
    std::vector<MailSwept> out;
    for (int row = 0; row < rows.rows(); ++row) {
        if (out.empty() || out.back().id != rows.text(row, 0)) {
            MailSwept swept;
            swept.id = rows.text(row, 0);
            swept.character = rows.text(row, 1);
            swept.flags = static_cast<uint32_t>(rows.integer(row, 2));
            swept.copper_discarded = static_cast<uint64_t>(rows.integer(row, 3));
            out.push_back(std::move(swept));
        }
        if (!rows.null(row, 4)) out.back().discarded.push_back(aoc::items::PostgresInventoryRepository::read_item(rows, row, 5));
    }
    return out;
}

size_t MailStore::expire_now(const std::string& character, int64_t now_ms) {
    auto session = database_.session();
    return static_cast<size_t>(
        session.exec("select player.mail_expire_now($1, $2::bigint)", {character, i64(now_ms)}).integer(0, 0));
}

std::optional<std::pair<std::string, std::string>> MailStore::character_named(const std::string& name) {
    auto session = database_.session();
    const auto rows = session.exec("select id, name from player.characters_named($1)", {name});
    if (rows.rows() != 1) return std::nullopt;
    return std::make_pair(rows.text(0, 0), rows.text(0, 1));
}

std::vector<MailOwedSale> MailStore::owed_sales(size_t limit) {
    auto session = database_.session();
    const auto rows = session.exec("select * from economy.marketplace_sales_owed($1::integer)", {std::to_string(limit)});
    std::vector<MailOwedSale> out;
    for (int row = 0; row < rows.rows(); ++row) {
        MailOwedSale sale;
        sale.id = rows.integer(row, 0);
        sale.seller = rows.text(row, 1);
        sale.node = static_cast<int64_t>(rows.identifier(row, 2));
        sale.item_name = rows.text(row, 3);
        sale.quantity = static_cast<int32_t>(rows.integer(row, 4));
        sale.price = static_cast<uint64_t>(rows.integer(row, 5));
        sale.sold_at = rows.real(row, 6);
        out.push_back(std::move(sale));
    }
    return out;
}

bool MailStore::mail_owed_sale(const MailOwedSale& sale, const MailRow& mail, double now) {
    auto session = database_.session();
    Transaction transaction(session);
    if (!session.exec("select economy.marketplace_sale_paid_by_mail($1::bigint, $2::double precision)", {i64(sale.id), seconds(now)})
             .boolean(0, 0))
        return false;  // another run paid it; the transaction rolls back
    auto row = mail;
    row.marketplace_sale = sale.id;
    insert(session, row);
    transaction.commit();
    return true;
}

void MailStore::insert(Session& session, const MailRow& m) {
    if (m.id.size() != 32 || m.character.empty() || m.expires_ms < m.issued_ms || m.flags > 7)
        throw std::invalid_argument("A mail needs its id, its recipient, an expiry after its issue and retail's status bits");
    std::set<int32_t> slots;
    for (const auto& item : m.items)
        if (item.slot < 0 || item.slot > 9 || !slots.insert(item.slot).second || item.item.id.empty() || !item.item.quantity ||
            item.claimed)
            throw std::invalid_argument("A mail's items are live instances in slots 0-9, each once, with a quantity");
    // The mail and its items in one call (migration 162), the items in item.replace_inventory's jsonb shape with the MailItemIndex as the slot.
    std::string items = "[";
    for (const auto& entry : m.items) aoc::items::PostgresInventoryRepository::add_json_item(items, 0, 0, static_cast<uint32_t>(entry.slot), entry.item, {});
    session.exec(
        "select player.mail_insert($1, $2, $3, $4, $5, $6::integer, $7::bigint, $8::bigint, $9::bigint, $10::boolean, $11::smallint, $12::bigint, $13,"
        " $14::jsonb)",
        {m.id, m.character, m.sender, m.title, m.body, std::to_string(m.flags), i64(m.issued_ms), i64(m.expires_ms),
         u64(m.copper), m.copper_claimed ? "true" : "false", std::to_string(static_cast<int16_t>(m.kind)),
         m.marketplace_sale ? Parameter(i64(*m.marketplace_sale)) : std::nullopt,
         m.listing_id.empty() ? std::nullopt : Parameter(m.listing_id), items + "]"});
}

void MailStore::take_items(Session& session, const std::string& character, const std::string& mail,
                           const std::vector<MailItemRow>& wanted, int64_t now_ms) {
    for (const auto& item : wanted) {
        // The row lock the function's delete takes is what serialises two claims of one slot: the other finds nothing and is refused.
        if (!session.exec("select item.mail_take_item($1, $2, $3::integer, $4, $5::bigint)",
                          {character, mail, std::to_string(item.slot), item.item.id, i64(now_ms)})
                 .boolean(0, 0))
            throw MailRefused(MailRefused::Reason::Gone,
                              std::format("slot {} of mail {} is no longer there as named (claimed, deleted, another's)",
                                          item.slot, mail));
    }
}

uint64_t MailStore::take_copper(Session& session, const std::string& character, const std::string& mail) {
    const auto rows = session.exec("select player.mail_take_copper($1, $2)", {character, mail});
    if (rows.null(0, 0))
        throw MailRefused(MailRefused::Reason::Gone, "mail " + mail + " holds no unclaimed money of the character");
    return static_cast<uint64_t>(rows.integer(0, 0));
}

uint32_t MailStore::mark_claimed_if_done(Session& session, const std::string& mail) {
    return static_cast<uint32_t>(session.exec("select player.mail_mark_claimed_if_done($1)", {mail}).integer(0, 0));
}

}  // namespace aoc::storage::pg
