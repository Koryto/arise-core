#pragma once
// The server's connection to Postgres.
//
// Everything the server writes — who exists, what they carry, where they
// stand — lives in one database the operator hosts; the players never see it
// (docs/persistence.md). This is the only place that talks to libpq: the
// stores above it speak in domain objects and never in PGresult.
//
// A `Database` owns a small pool of connections rather than one, for two
// reasons: the lobby (gRPC threads) and the world (its own thread) write
// concurrently, and libpq runs one command at a time per connection; and a
// hosted database is reached over a network that drops, so a borrowed
// connection that is no longer good is reset before it is handed out. A
// `Session` borrows one connection for the length of one operation and
// returns it; a `Transaction` on that session makes several statements one
// unit, which is the whole point of moving off the seven separate JSON files
// the stores used to own.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <libpq-fe.h>

#include "storage/postgres/wait_ledger.h"

namespace aoc::storage::pg {

// A value handed to a parameterised statement: text, or SQL NULL.
using Parameter = std::optional<std::string>;
using Parameters = std::vector<Parameter>;

// Every failure this layer raises, so callers can tell a database problem
// from a domain problem (an invalid character id stays an invalid_argument).
//
// A failure the server itself reported carries the statement's SQLSTATE (PG_DIAG_SQLSTATE), so a caller can tell
// "the debit would go below zero" from "the connection died" without parsing a message. Empty when there was no
// result to read it from (a dead connection, a cell read as the wrong type).
class DatabaseError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
    DatabaseError(const std::string& what, std::string sqlstate)
        : std::runtime_error(what), sqlstate_(std::move(sqlstate)) {}
    const std::string& sqlstate() const { return sqlstate_; }
    bool is(const char* code) const { return sqlstate_ == code; }
    /// Whether the server went away under the connection or an operator ended it, so a COMMIT in flight may or may not have landed:
    /// no SQLSTATE at all (libpq's own "server closed the connection"), or class 08 (connection exception), 57 (operator
    /// intervention; 57P01 admin_shutdown is what pg_terminate_backend sends, 57014 a statement over its timeout), 58 (system error)
    /// or XX (internal error).
    bool connection_gone() const {
        if (sqlstate_.empty()) return true;
        for (const char* gone : {"08", "57", "58", "XX"})
            if (sqlstate_.rfind(gone, 0) == 0) return true;
        return false;
    }

private:
    std::string sqlstate_;
};

// The checked database functions' own SQLSTATEs (docs/persistence.md "Database functions", migration 30). Class AR is
// ours; Postgres' own classes (appendix A of its manual) never start with it.
// AR001: economy.adjust would take a balance below zero.
inline constexpr const char* kInsufficientFunds = "AR001";
// AR002: item.replace_inventory was given a revision other than the stored one, another writer got there first.
inline constexpr const char* kStaleRevision = "AR002";
// AR003: item.ledger_entries is append-only; an UPDATE, DELETE or TRUNCATE of it was refused (migration 84).
inline constexpr const char* kAppendOnly = "AR003";
// AR004: item.warehouse_replace_container found the container's rows other than the caller decided on (migration 148).
inline constexpr const char* kWarehouseChanged = "AR004";
// AR005: a player.stabled_vehicle* / item.stabled_vehicle_* function refused a write whose check has several reasons (migration 151): another caravan in the world, a vehicle that is not the character's, a store holding crates.
inline constexpr const char* kStabledVehicleRefused = "AR005";
// AR201: a support ticket holds 200 items of its owner already (migration 98).
inline constexpr const char* kSupportTicketFull = "AR201";

// The rows one statement returned. Owns its PGresult and reads cells as the
// types the stores expect; a cell that does not hold that type is an error,
// never a silent zero.
class Result {
public:
    explicit Result(PGresult* result);

    int rows() const { return PQntuples(result_.get()); }
    int columns() const { return PQnfields(result_.get()); }
    // The column's name as the statement spelled it ("" outside the result): lets a shared reader take an optional
    // trailing item columns (custom_data and enchantment) only where a select names them.
    std::string column_name(int column) const {
        if (column < 0 || column >= columns()) return {};
        const char* name = PQfname(result_.get(), column);
        return name ? name : "";
    }
    bool empty() const { return rows() == 0; }

    bool null(int row, int column) const {
        check(row, column);
        return PQgetisnull(result_.get(), row, column) == 1;
    }
    std::string text(int row, int column) const;
    std::string text_or(int row, int column, std::string fallback) const {
        return null(row, column) ? std::move(fallback) : text(row, column);
    }
    int64_t integer(int row, int column) const;
    uint64_t unsigned_integer(int row, int column) const;
    // Postgres has no unsigned types: ids the client counts in full 64 bits
    // (item ids, stat ids) are stored as `numeric` and read back as digits.
    uint64_t identifier(int row, int column) const;
    double real(int row, int column) const;
    bool boolean(int row, int column) const;

private:
    void check(int row, int column) const {
        if (row < 0 || row >= rows() || column < 0 || column >= columns())
            throw DatabaseError("Postgres cell is outside the result");
    }
    std::unique_ptr<PGresult, decltype(&PQclear)> result_;
};

// `url` with the network bounds every connection of this server keeps unless the URL sets its own (docs/persistence.md
// "Network bounds"): connect_timeout 5 s, tcp_user_timeout 10 s, keepalives idle 30 s, every 10 s, 3 lost. A round
// trip on a link that went down then fails within seconds instead of waiting until it comes back: the combat thread
// waited 78.6 s on one GM-policy read while the database's uplink flapped, every other night (#1128). The pool drops
// the broken connection and opens a new one. Both the URI form (postgresql://...) and the key=value form.
std::string with_network_bounds(const std::string& url);

/// Bounds repeated Postgres reconnect attempts during a brief database/network outage so sequential
/// game-thread callers fast-fail instead of stacking multiple 5 s connect timeouts past the client's
/// 60 s silence limit (#2031).
class ReconnectCooldown {
public:
    static constexpr std::chrono::seconds kDefaultWindow{2};
    /// Only arm the cooldown when a failed connect/reset stalled at least this long (e.g. a
    /// 3-5 s TCP/ARP outage), never on fast server-side rejections like `datallowconn = false`.
    static constexpr std::chrono::milliseconds kSlowFailureThreshold{250};
    explicit ReconnectCooldown(std::chrono::steady_clock::duration window = kDefaultWindow,
                               std::chrono::steady_clock::duration slow_threshold = kSlowFailureThreshold)
        : window_(window), slow_threshold_(slow_threshold) {}

    /// True while a recent failed reconnect is still inside its cooldown window.
    bool cooling_down(std::chrono::steady_clock::time_point now) const {
        return until_ != std::chrono::steady_clock::time_point{} && now < until_;
    }
    const std::string& last_error() const { return last_error_; }
    /// Record a failed connect/reset at `now`, opening a cooldown window only when `elapsed`
    /// met or exceeded the slow-failure threshold. Returns true if the cooldown was armed.
    bool note_failure(std::chrono::steady_clock::time_point now,
                      std::chrono::steady_clock::duration elapsed,
                      std::string error) {
        if (elapsed < slow_threshold_) return false;
        until_ = now + window_;
        last_error_ = std::move(error);
        return true;
    }
    /// Clear any active cooldown after a successful connect/reset.
    void clear() {
        until_ = {};
        last_error_.clear();
    }

private:
    std::chrono::steady_clock::duration window_;
    std::chrono::steady_clock::duration slow_threshold_;
    std::chrono::steady_clock::time_point until_{};
    std::string last_error_;
};

// One libpq connection. Created by the pool, never by a store.
class Connection {
public:
    explicit Connection(const std::string& url);

    bool good() const { return handle_ && PQstatus(handle_.get()) == CONNECTION_OK; }
    // Re-opens a connection the network dropped. Returns whether it is usable
    // again; the pool discards it otherwise.
    bool reset();

    // One statement, with its values as parameters rather than spliced into
    // the text. This is the only way the stores talk to the database.
    Result exec(const std::string& statement, const Parameters& parameters = {});

    // Several statements at once, which the parameterised call cannot do
    // ("cannot insert multiple commands into a prepared statement"). Only the
    // schema migrations use it, and only with the text compiled into the
    // binary: a script cannot take parameters, so nothing that came from
    // outside the program may ever reach it.
    Result exec_script(const std::string& statements) {
        const WaitTimer waited(statements);
        return Result(PQexec(handle_.get(), statements.c_str()));
    }

    const std::string& url() const { return url_; }

private:
    // Sets the schemas' search path unless the session already has one of its own (see connection.cpp).
    void use_default_search_path();

    std::string url_;
    std::unique_ptr<PGconn, decltype(&PQfinish)> handle_;
    // SQL text -> the name it is prepared under on this connection (dropped with the server session on reset).
    std::unordered_map<std::string, std::string> prepared_;
    uint64_t prepared_counter_ = 0;
};

class Database;

// A connection borrowed for the length of one operation, returned when it
// goes out of scope. Not copyable and not shared between threads.
class Session {
public:
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&& other) noexcept
        : database_(other.database_), connection_(std::move(other.connection_)) { other.database_ = nullptr; }
    ~Session();

    // Counts into Database::statements() (defined below Database).
    inline Result exec(const std::string& statement, const Parameters& parameters = {});
    // Migrations only; see Connection::exec_script.
    Result exec_script(const std::string& statements) { return connection_->exec_script(statements); }

private:
    friend class Database;
    Session(Database& database, std::unique_ptr<Connection> connection)
        : database_(&database), connection_(std::move(connection)) {}
    Database* database_;
    std::unique_ptr<Connection> connection_;
};

// Several statements as one unit. Commits when `commit()` is called and rolls
// back otherwise, including when an exception leaves the scope — a half
// written character is exactly what the file stores could not prevent.
class Transaction {
public:
    explicit Transaction(Session& session) : session_(session) { session_.exec("BEGIN"); }
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    ~Transaction() {
        if (done_) return;
        try { session_.exec("ROLLBACK"); } catch (const std::exception&) { /* the connection is going away anyway */ }
    }
    void commit() {
        session_.exec("COMMIT");
        done_ = true;
    }

private:
    Session& session_;
    bool done_ = false;
};

// The pool. One per server; stores hold a reference to it.
class Database {
public:
    // `url` is a libpq connection string or URI, e.g.
    // "postgresql://aoc:secret@db.example.net:5432/arise". `capacity` bounds how
    // many connections the server opens; the default matches the handful of
    // writers a single world has.
    explicit Database(std::string url, size_t capacity = 4);

    // Borrows a connection, opening one when the pool is empty and waiting
    // when it is at capacity.
    Session session();

    const std::string& url() const { return url_; }

    // Statements sent through this pool's sessions since it was built: one round trip each, BEGIN and COMMIT
    // included. Tests read it before and after an action to prove what the action costs (test_inventory_cache);
    // nothing in the server branches on it.
    uint64_t statements() const { return statements_.load(std::memory_order_relaxed); }

private:
    friend class Session;
    void give_back(std::unique_ptr<Connection> connection);

    std::string url_;
    size_t capacity_;
    size_t opened_ = 0;
    std::vector<std::unique_ptr<Connection>> idle_;
    std::mutex mutex_;
    std::condition_variable available_;
    ReconnectCooldown reconnect_cooldown_;
    std::atomic<uint64_t> statements_{0};
};

inline Result Session::exec(const std::string& statement, const Parameters& parameters) {
    database_->statements_.fetch_add(1, std::memory_order_relaxed);
    return connection_->exec(statement, parameters);
}

inline Session::~Session() {
    if (database_) database_->give_back(std::move(connection_));
}
}
