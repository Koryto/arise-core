#pragma once
// MarketplaceStoreReads: the marketplace's reads on a connection of their own, for the worker thread (docs/marketplace.md "Storage").
// It owns Database(url, 1) -- one connection, not the server's four -- so a slow or dead read can never hold a connection the game's
// saves need. The connection is opened by the first call that finds none (run() and database()), on the worker, and again by every
// call after a failed open: a database that is down at start or goes away leaves the market answering as a failed read does (an
// empty window, 17 for a write) and it recovers without a restart.
//
// Two guards, because they catch different failures:
//   - statement_timeout, set at the start of every call: a statement that runs too long fails with SQLSTATE 57014 and the connection
//     stays usable. It cannot catch a dead socket (the server never answers, so no statement is running to cancel).
//   - the connection's own options (reads_connection_url): connect_timeout for a database that does not answer, tcp_user_timeout and
//     keepalives for a socket that went silent mid-statement.
// A call that finds the connection lost (the server restarted, pg_terminate_backend) opens a new one and runs once more: the reads
// change nothing, so repeating one is safe. A second loss, or any other failure, throws.
#include "features/marketplace/storage/i_marketplace_reads.h"
#include "storage/postgres/connection.h"

#include <chrono>
#include <memory>
#include <string>

namespace aoc::storage::pg {

/// The statement_timeout of the worker's connection, for its reads and its stored steps alike. OUR CHOICE: long enough for the
/// largest read on a loaded database, short enough that the worker (a stop waits for the running job) is not held for long.
inline constexpr std::chrono::milliseconds kWorkerStatementTimeout{5000};

/// The application_name of the reads' connection: how an operator, or a test, finds it in pg_stat_activity.
inline constexpr const char* kReadsApplicationName = "aoc_marketplace_reads";

/// `url` with the options a worker's long-lived connection needs (connect_timeout, tcp_user_timeout, keepalives, application_name),
/// each only where the URL does not name it already. Database and the other callers' connections are untouched.
std::string reads_connection_url(const std::string& url);

class MarketplaceStoreReads : public IMarketplaceReads {
public:
    /// Opens nothing: the first call does, and throws DatabaseError while the database cannot be reached, like Database does.
    explicit MarketplaceStoreReads(std::string url, std::chrono::milliseconds statement_timeout = kWorkerStatementTimeout);

    /// Sets the session's statement_timeout (a session setting, so every call sets it: a connection opened after a loss has none).
    /// The reads arm it themselves; the worker's stored steps arm it on the session they open (run_marketplace_write).
    static void arm_statement_timeout(Session& session, std::chrono::milliseconds timeout);

    MarketplaceStore::Headers headers(int64_t node, const std::string& requester, double now) override;
    std::vector<MarketplaceListingRow> listings(int64_t node, const std::string& seller) override;
    std::vector<MarketplaceListingRow> live(int64_t node, double now) override;
    std::vector<MarketplaceListingRow> due(double now, size_t limit) override;
    std::optional<MarketplaceListingRow> listing(const std::string& id) override;
    int64_t count(int64_t node, const std::string& seller) override;

    /// The worker's one connection, for the steps that are not reads (run_marketplace_write, the re-reads of the stored bags and purses):
    /// the same Database, so a write in flight and a read never hold two connections of the worker. Only the worker's thread uses it.
    /// Opens the connection when there is none (throws while the database is down).
    Database& database();

private:
    template <typename Read>
    auto run(Read&& read);

    std::string url_;
    std::unique_ptr<Database> database_;
    std::chrono::milliseconds statement_timeout_;
};

}  // namespace aoc::storage::pg
