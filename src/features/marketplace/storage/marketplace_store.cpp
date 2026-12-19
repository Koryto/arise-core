#include "features/marketplace/storage/marketplace_store.h"

#include "storage/postgres/inventory_repository.h"

#include <format>
#include <stdexcept>

namespace aoc::storage::pg {

namespace {

std::string u64(uint64_t value) { return std::to_string(value); }
std::string node_text(int64_t node) { return std::to_string(static_cast<uint64_t>(node)); }
// A double as the shortest text that reads back as the same number (the times are stored to the microsecond and beyond).
std::string seconds(double value) { return std::format("{}", value); }

// A row of node.marketplace_listing_of, listings_of, live, due, take_expired (migration 163), listings_at or take_closed (migration 200), in their column order; the item columns from
// kListingItemColumn on are the inventory's order (PostgresInventoryRepository::read_item), custom_data and enchantment by name.
constexpr int kListingItemColumn = 9;

MarketplaceListingRow read_listing(const Result& rows, int row) {
    MarketplaceListingRow out;
    out.id = rows.text(row, 0);
    out.node = static_cast<int64_t>(rows.identifier(row, 1));
    out.seller = rows.text(row, 2);
    out.seller_name = rows.text(row, 3);
    out.item_name = rows.text(row, 4);
    out.price = static_cast<uint64_t>(rows.integer(row, 5));
    out.issued_at = rows.real(row, 6);
    out.expires_at = rows.real(row, 7);
    out.status = static_cast<uint8_t>(rows.integer(row, 8));
    out.item = aoc::items::PostgresInventoryRepository::read_item(rows, row, kListingItemColumn);
    return out;
}

std::vector<MarketplaceListingRow> read_listings(const Result& rows) {
    std::vector<MarketplaceListingRow> out;
    for (int row = 0; row < rows.rows(); ++row) out.push_back(read_listing(rows, row));
    return out;
}

}  // namespace

// Every statement is a node.marketplace_* or economy.marketplace_sale_insert function (migration 163). A write that changes what a node's headers
// or listings show bumps node.marketplace_header_versions inside its function, after the listing or storefront row it wrote is locked: the lock
// order is listing row, then version row, in every write, so two writers never wait on each other in a circle.

std::optional<MarketplaceListingRow> MarketplaceStore::listing(const std::string& id) {
    auto session = database_.session();
    const auto rows = session.exec("select * from node.marketplace_listing_of($1)", {id});
    if (rows.empty()) return std::nullopt;
    return read_listing(rows, 0);
}

MarketplaceStore::Headers MarketplaceStore::headers(int64_t node, const std::string& requester, double now) {
    auto session = database_.session();
    // One statement, so the version and the storefronts are one snapshot. There is always a row: every column after the first is null when
    // no storefront is there.
    const auto rows = session.exec("select * from node.marketplace_headers($1::numeric, $2, $3::double precision)",
                                   {node_text(node), requester, seconds(now)});
    Headers out;
    out.version = rows.integer(0, 0);
    for (int row = 0; row < rows.rows(); ++row) {
        if (rows.null(row, 1)) continue;
        MarketplaceStorefrontRow front;
        front.node = node;
        front.character = rows.text(row, 1);
        front.name = rows.text(row, 2);
        front.description = rows.text(row, 3);
        front.issued_at = rows.real(row, 4);
        out.storefronts.push_back(std::move(front));
    }
    return out;
}

std::vector<MarketplaceListingRow> MarketplaceStore::listings(int64_t node, const std::string& seller) {
    auto session = database_.session();
    return read_listings(session.exec("select * from node.marketplace_listings_of($1::numeric, $2)", {node_text(node), seller}));
}

std::vector<MarketplaceListingRow> MarketplaceStore::live(int64_t node, double now) {
    auto session = database_.session();
    return read_listings(session.exec("select * from node.marketplace_live($1::numeric, $2::double precision)", {node_text(node), seconds(now)}));
}

std::vector<MarketplaceListingRow> MarketplaceStore::due(double now, size_t limit) {
    auto session = database_.session();
    return read_listings(
        session.exec("select * from node.marketplace_due($1::double precision, $2::integer)", {seconds(now), std::to_string(limit)}));
}

int64_t MarketplaceStore::count(int64_t node, const std::string& seller) {
    auto session = database_.session();
    return session.exec("select node.marketplace_listing_count($1::numeric, $2)", {node_text(node), seller}).integer(0, 0);
}

std::vector<std::string> MarketplaceStore::expire(double now) {
    auto session = database_.session();
    // One statement (shape: MailStore::sweep): the due rows locked with skip locked, so two processes sweeping at once take disjoint rows and
    // each id comes back once; the distinct nodes of what was expired are bumped in the same statement.
    const auto rows = session.exec("select * from node.marketplace_expire($1::double precision)", {seconds(now)});
    std::vector<std::string> out;
    for (int row = 0; row < rows.rows(); ++row) out.push_back(rows.text(row, 0));
    return out;
}

std::vector<MarketplaceExpiredRow> MarketplaceStore::expire_now(const std::string& character, int64_t node, double now) {
    auto session = database_.session();
    // The time is moved to now, so the row is EXPIRED as the sweep would have left it (expires_at > issued_at still holds: a listing made this
    // very second keeps the check by a microsecond); the node is bumped once when any was.
    const auto rows = session.exec("select * from node.marketplace_expire_now($1, $2::numeric, $3::double precision)",
                                   {character, node_text(node), seconds(now)});
    std::vector<MarketplaceExpiredRow> out;
    for (int row = 0; row < rows.rows(); ++row) out.push_back({rows.text(row, 0), rows.real(row, 1)});
    return out;
}

void MarketplaceStore::insert_listing(Session& session, const MarketplaceListingRow& l) {
    if (l.id.size() != 32 || l.item.id.empty() || !l.item.quantity || !l.price)
        throw std::invalid_argument("A marketplace listing needs its id, its instance, a quantity and a price");
    // The item in item.replace_inventory's jsonb shape (add_json_item validates its creation state); the function ignores the placement keys.
    std::string item;
    aoc::items::PostgresInventoryRepository::add_json_item(item, 0, 0, 0, l.item, {});
    session.exec(
        "select node.marketplace_listing_insert($1, $2::numeric, $3, $4, $5::bigint, $6::double precision, $7::double precision, $8::smallint,"
        " $9::jsonb)",
        {l.id, node_text(l.node), l.seller, l.item_name, std::to_string(l.price), seconds(l.issued_at), seconds(l.expires_at),
         std::to_string(l.status), item});
}

bool MarketplaceStore::ensure_storefront(Session& session, int64_t node, const std::string& character, const std::string& description,
                                         double issued_at) {
    return session
        .exec("select node.marketplace_storefront_ensure($1::numeric, $2, $3, $4::double precision)",
              {node_text(node), character, description, seconds(issued_at)})
        .boolean(0, 0);
}

int32_t MarketplaceStore::take(Session& session, const std::string& listing, int64_t node, int32_t quantity, double now) {
    if (quantity <= 0) throw std::invalid_argument("A marketplace purchase takes at least one");
    // The row lock the function's update takes is what serialises two buyers of one listing; the WHERE is evaluated again after the other's
    // commit, so the one that no longer fits finds nothing (null). A take that leaves 0 deletes the row and bumps; a partial one does not.
    const auto rows = session.exec("select node.marketplace_take($1, $2::numeric, $3::integer, $4::double precision)",
                                   {listing, node_text(node), std::to_string(quantity), seconds(now)});
    if (rows.null(0, 0)) throw MarketplaceRefused(MarketplaceRefused::Reason::Gone, "the listing is gone or holds less");
    return static_cast<int32_t>(rows.integer(0, 0));
}

void MarketplaceStore::remove(Session& session, const std::string& listing, int64_t node, const std::string& seller,
                              int32_t quantity) {
    // The quantity is what the caller puts back into the seller's bag: a buyer (in this or another process) who took part of the
    // listing since leaves a row that holds less, and the removal must not hand back units that were sold.
    if (!session
             .exec("select node.marketplace_listing_remove($1, $2::numeric, $3, $4::integer)",
                   {listing, node_text(node), seller, std::to_string(quantity)})
             .boolean(0, 0))
        throw MarketplaceRefused(MarketplaceRefused::Reason::Gone, "the listing is not the seller's here, or holds another quantity");
}

void MarketplaceStore::set_description(Session& session, int64_t node, const std::string& character, const std::string& description,
                                       double issued_at) {
    session.exec("select node.marketplace_storefront_describe($1::numeric, $2, $3, $4::double precision)",
                 {node_text(node), character, description, seconds(issued_at)});
}

int64_t MarketplaceStore::insert_sale(Session& session, const MarketplaceSaleRow& sale) {
    if (sale.paid && sale.paid_by != 1 && sale.paid_by != 2) throw std::invalid_argument("A paid sale is paid by the purse (1) or a mail (2)");
    return session
        .exec("select economy.marketplace_sale_insert($1, $2::numeric, $3, $4, $5::numeric, $6, $7::integer, $8::bigint, $9::bigint,"
              " $10::double precision, $11::double precision, $12::smallint)",
              {sale.listing, node_text(sale.node), sale.seller, sale.buyer, u64(sale.item), sale.item_name,
               std::to_string(sale.quantity), std::to_string(sale.price), std::to_string(sale.tax), seconds(sale.sold_at),
               sale.paid ? Parameter(seconds(sale.sold_at)) : std::nullopt,
               sale.paid ? Parameter(std::to_string(sale.paid_by)) : std::nullopt})
        .integer(0, 0);
}

MarketplaceListingRow MarketplaceStore::take_expired(Session& session, const std::string& listing, double now) {
    // The function's delete row lock serialises the return with a Cancel or a last purchase of the same listing: only one finds the row.
    const auto rows = session.exec("select * from node.marketplace_take_expired($1, $2::double precision)", {listing, seconds(now)});
    if (rows.empty()) throw MarketplaceRefused(MarketplaceRefused::Reason::Gone, "the listing is gone or not yet due");
    return read_listing(rows, 0);
}

std::vector<std::pair<int64_t, int32_t>> MarketplaceStore::listing_nodes(Session& session) {
    const auto rows = session.exec("select * from node.marketplace_nodes()");
    std::vector<std::pair<int64_t, int32_t>> out;
    for (int row = 0; row < rows.rows(); ++row)
        out.emplace_back(static_cast<int64_t>(rows.identifier(row, 0)), static_cast<int32_t>(rows.integer(row, 1)));
    return out;
}

std::vector<MarketplaceListingRow> MarketplaceStore::listings_at(Session& session, int64_t node) {
    return read_listings(session.exec("select * from node.marketplace_listings_at($1::numeric)", {node_text(node)}));
}

MarketplaceListingRow MarketplaceStore::take_closed(Session& session, const std::string& listing, int64_t node) {
    // The function's delete row lock serialises the take with a Cancel, a purchase's last unit or the expiry's return of the same listing: only one finds the row.
    const auto rows = session.exec("select * from node.marketplace_take_closed($1, $2::numeric)", {listing, node_text(node)});
    if (rows.empty())
        throw MarketplaceRefused(MarketplaceRefused::Reason::Gone, "Marketplace listing " + listing + " is not at node " + node_text(node) + " any more");
    return read_listing(rows, 0);
}

}  // namespace aoc::storage::pg
