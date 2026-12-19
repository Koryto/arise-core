#include "features/marketplace/storage/marketplace_store_reads.h"

#include <memory>
#include <utility>

namespace aoc::storage::pg {

namespace {
bool is_uri(const std::string& url) { return url.rfind("postgresql://", 0) == 0 || url.rfind("postgres://", 0) == 0; }

// The server went away under the connection: no SQLSTATE at all (libpq's own "server closed the connection"), class 08
// (connection exception) or 57P (operator intervention: 57P01 admin_shutdown is what pg_terminate_backend sends). 57014, a
// statement over its timeout, is NOT one: the connection is fine and a repeat would only wait again.
bool connection_lost(const DatabaseError& error) {
    const std::string& state = error.sqlstate();
    return state.empty() || state.rfind("08", 0) == 0 || state.rfind("57P", 0) == 0;
}
}  // namespace

std::string reads_connection_url(const std::string& url) {
    // Every connection's network bounds (with_network_bounds, storage/postgres/connection.h), named here so the worker's own connection
    // shows them, and its name for pg_stat_activity.
    std::string out = with_network_bounds(url);
    if (url.find("application_name=") == std::string::npos)
        out += std::string(!is_uri(url) ? " " : out.find('?') == std::string::npos ? "?" : "&") + "application_name=" + kReadsApplicationName;
    return out;
}

MarketplaceStoreReads::MarketplaceStoreReads(std::string url, std::chrono::milliseconds statement_timeout)
    : url_(std::move(url)), statement_timeout_(statement_timeout) {}

Database& MarketplaceStoreReads::database() {
    if (!database_) {
        database_ = std::make_unique<Database>(reads_connection_url(url_), 1);  // throws while the database is down
    }
    return *database_;
}

// The session is given back before the store takes it again (the pool holds one connection).
void MarketplaceStoreReads::arm_statement_timeout(Session& session, std::chrono::milliseconds timeout) {
    session.exec("select set_config('statement_timeout', $1, false)", {std::to_string(timeout.count())});
}

template <typename Read>
auto MarketplaceStoreReads::run(Read&& read) {
    const auto arm = [this] {
        auto session = database().session();
        arm_statement_timeout(session, statement_timeout_);
    };
    try {
        arm();
        MarketplaceStore store(*database_);
        return read(store);
    } catch (const DatabaseError& error) {
        if (!connection_lost(error)) throw;
    }
    arm();  // the pool dropped the lost connection and opens a new one
    MarketplaceStore store(*database_);
    return read(store);
}

MarketplaceStore::Headers MarketplaceStoreReads::headers(int64_t node, const std::string& requester, double now) {
    return run([&](MarketplaceStore& store) { return store.headers(node, requester, now); });
}
std::vector<MarketplaceListingRow> MarketplaceStoreReads::listings(int64_t node, const std::string& seller) {
    return run([&](MarketplaceStore& store) { return store.listings(node, seller); });
}
std::vector<MarketplaceListingRow> MarketplaceStoreReads::live(int64_t node, double now) {
    return run([&](MarketplaceStore& store) { return store.live(node, now); });
}
std::vector<MarketplaceListingRow> MarketplaceStoreReads::due(double now, size_t limit) {
    return run([&](MarketplaceStore& store) { return store.due(now, limit); });
}
std::optional<MarketplaceListingRow> MarketplaceStoreReads::listing(const std::string& id) {
    return run([&](MarketplaceStore& store) { return store.listing(id); });
}
int64_t MarketplaceStoreReads::count(int64_t node, const std::string& seller) {
    return run([&](MarketplaceStore& store) { return store.count(node, seller); });
}

}  // namespace aoc::storage::pg
