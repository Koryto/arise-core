// Holds the bodies moved out of connection.h.
// The header's own file comment explains the thing.
#include "storage/postgres/connection.h"

#include <spdlog/spdlog.h>

#include <cctype>
#include <string_view>

namespace aoc::storage::pg {

Result::Result(PGresult* result) : result_(result, &PQclear) {
    if (!result_) throw DatabaseError("Postgres returned no result (out of memory or a dead connection)");
    const auto status = PQresultStatus(result_.get());
    if (status != PGRES_TUPLES_OK && status != PGRES_COMMAND_OK) {
        const char* state = PQresultErrorField(result_.get(), PG_DIAG_SQLSTATE);
        std::string sqlstate = state ? state : "";
        // The checked functions word their message with the character and the operation, so this one line is the
        // log entry for every caller, whichever of them catches the error.
        if (sqlstate.rfind("AR", 0) == 0) {
            const char* primary = PQresultErrorField(result_.get(), PG_DIAG_MESSAGE_PRIMARY);
            spdlog::warn("[Db] {} {}", sqlstate, primary ? primary : "");
        }
        throw DatabaseError(std::string("Postgres statement failed: ") + PQresultErrorMessage(result_.get()),
                            std::move(sqlstate));
    }
}

std::string Result::text(int row, int column) const {
    check(row, column);
    if (null(row, column)) throw DatabaseError("Postgres cell is NULL where text was expected");
    return PQgetvalue(result_.get(), row, column);
}

int64_t Result::integer(int row, int column) const {
    const auto value = text(row, column);
    try {
        size_t consumed = 0;
        const auto result = std::stoll(value, &consumed);
        if (consumed != value.size()) throw std::invalid_argument("trailing characters");
        return result;
    } catch (const std::exception&) {
        throw DatabaseError("Postgres cell '" + value + "' is not a whole number");
    }
}

uint64_t Result::unsigned_integer(int row, int column) const {
    const auto value = integer(row, column);
    if (value < 0) throw DatabaseError("Postgres cell is negative where a count was expected");
    return static_cast<uint64_t>(value);
}

uint64_t Result::identifier(int row, int column) const {
    const auto value = text(row, column);
    try {
        size_t consumed = 0;
        const auto result = std::stoull(value, &consumed);
        if (consumed != value.size()) throw std::invalid_argument("trailing characters");
        return result;
    } catch (const std::exception&) {
        throw DatabaseError("Postgres cell '" + value + "' is not an identifier");
    }
}

double Result::real(int row, int column) const {
    const auto value = text(row, column);
    try {
        size_t consumed = 0;
        const auto result = std::stod(value, &consumed);
        if (consumed != value.size()) throw std::invalid_argument("trailing characters");
        return result;
    } catch (const std::exception&) {
        throw DatabaseError("Postgres cell '" + value + "' is not a number");
    }
}

bool Result::boolean(int row, int column) const {
    const auto value = text(row, column);
    if (value == "t" || value == "true") return true;
    if (value == "f" || value == "false") return false;
    throw DatabaseError("Postgres cell '" + value + "' is not a boolean");
}

std::string with_network_bounds(const std::string& url) {
    // libpq parameters (https://www.postgresql.org/docs/current/libpq-connect.html); seconds, tcp_user_timeout in milliseconds. OUR
    // CHOICE, first the marketplace reads' own (reads_connection_url): a silent database is bounded to well under half a minute while
    // a busy one still answers.
    static constexpr std::pair<const char*, const char*> kBounds[] = {
        {"connect_timeout", "5"},       // PQconnectdb gives up after 5 s instead of the OS's minutes
        {"tcp_user_timeout", "10000"},  // data unacknowledged for 10 s kills the socket
        {"keepalives", "1"},
        {"keepalives_idle", "30"},      // an idle connection is probed after 30 s,
        {"keepalives_interval", "10"},  // every 10 s,
        {"keepalives_count", "3"}};     // and dropped after 3 misses
    const bool uri = url.starts_with("postgresql://") || url.starts_with("postgres://");
    std::string out = url;
    for (const auto& [key, value] : kBounds) {
        // A key the URL names already is the operator's: `?key=`/`&key=` in a URI, `key=` at a word's start otherwise.
        const std::string named = std::string(key) + "=";
        bool set = false;
        for (size_t at = url.find(named); at != std::string::npos && !set; at = url.find(named, at + 1))
            set = uri ? at > 0 && (url[at - 1] == '?' || url[at - 1] == '&') : at == 0 || std::isspace(static_cast<unsigned char>(url[at - 1]));
        if (set) continue;
        if (uri) out += (out.find('?') == std::string::npos ? "?" : "&");
        else if (!out.empty()) out += ' ';
        out += named + value;
    }
    return out;
}

Connection::Connection(const std::string& url)
    : url_(with_network_bounds(url)), handle_(PQconnectdb(url_.c_str()), &PQfinish) {
    if (!handle_ || PQstatus(handle_.get()) != CONNECTION_OK)
        throw DatabaseError(std::string("Cannot connect to Postgres: ") +
                            (handle_ ? PQerrorMessage(handle_.get()) : "out of memory"));
    use_default_search_path();
}

// Migration 28 (schema.h) moved the tables into schemas and also sets this search path on the database, but
// a database-level setting is lost by a pg_restore without -C or a copy from a template, and 28 never reruns.
// So every connection sets it itself. It only replaces Postgres' own default ("$user", public): a search_path
// that came from the URL's `options`, the role or the database stays, which tests rely on to point a
// connection elsewhere. The schemas need not exist yet: Postgres skips a missing one in the path, so this is
// also right before 28 has run.
void Connection::use_default_search_path() {
    Result(PQexec(handle_.get(),
                  "select set_config('search_path', 'public, player, item, economy, node, craft, quest, world', false)"
                  " where current_setting('search_path') = '\"$user\", public'"));
}

bool Connection::reset() {
    if (!handle_) return false;
    PQreset(handle_.get());
    prepared_.clear();  // a new server session knows none of the names
    if (!good()) return false;
    try {
        use_default_search_path();
    } catch (const DatabaseError&) {
        return false;
    }
    return true;
}

namespace {
// DML only: the statements the stores repeat. DDL, BEGIN/COMMIT and the migrations' own text stay unprepared.
bool preparable(const std::string& statement) {
    size_t at = statement.find_first_not_of(" \t\r\n");
    if (at == std::string::npos) return false;
    size_t end = at;
    while (end < statement.size() && std::isalpha(static_cast<unsigned char>(statement[end]))) ++end;
    std::string word = statement.substr(at, end - at);
    for (char& c : word) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return word == "select" || word == "insert" || word == "update" || word == "delete" || word == "with";
}
// More distinct statement texts than this (a store that splices a variable-length list into its SQL) run
// unprepared, so the per-connection cache cannot grow without bound.
constexpr size_t kMaxPrepared = 512;
}  // namespace

Result Connection::exec(const std::string& statement, const Parameters& parameters) {
    const WaitTimer waited(statement);  // the round trip, on a game thread that watches its waits (wait_ledger.h)
    std::vector<const char*> values;
    values.reserve(parameters.size());
    for (const auto& parameter : parameters) {
        // libpq takes a parameter as a C string, so a NUL byte would cut the value short without a word: "alice\0x" would
        // be stored, compared and rate-limited as "alice". Postgres itself refuses a NUL in text with 22021; so do we.
        if (parameter && parameter->find('\0') != std::string::npos)
            throw DatabaseError("a text parameter holds a NUL byte", "22021");
        values.push_back(parameter ? parameter->c_str() : nullptr);
    }
    const auto unprepared = [&] {
        return Result(PQexecParams(handle_.get(), statement.c_str(), static_cast<int>(values.size()), nullptr,
                                   values.data(), nullptr, nullptr, 0));
    };
    if (!preparable(statement)) return unprepared();
    // Parse and plan once per connection and statement text (perf audit finding 17): a repeated statement is
    // then one Bind/Execute round trip without the parse. Parameter types are inferred exactly as
    // PQexecParams infers them.
    auto it = prepared_.find(statement);
    if (it == prepared_.end()) {
        if (prepared_.size() >= kMaxPrepared) return unprepared();
        const std::string name = "aoc" + std::to_string(++prepared_counter_);
        std::unique_ptr<PGresult, decltype(&PQclear)> parsed(
            PQprepare(handle_.get(), name.c_str(), statement.c_str(), 0, nullptr), &PQclear);
        // A failed prepare (a syntax error, an aborted transaction, a pooler that refuses) is reported by the
        // unprepared run below with the server's own message.
        if (PQresultStatus(parsed.get()) != PGRES_COMMAND_OK) return unprepared();
        it = prepared_.emplace(statement, name).first;
    }
    PGresult* result = PQexecPrepared(handle_.get(), it->second.c_str(), static_cast<int>(values.size()),
                                      values.data(), nullptr, nullptr, 0);
    if (PQresultStatus(result) == PGRES_FATAL_ERROR) {
        // 26000: the name is gone (the session was swapped under us); 0A000: "cached plan must not change
        // result type" after a migration changed a table. Forget the name and run this call unprepared; the next
        // call prepares again.
        const char* state = PQresultErrorField(result, PG_DIAG_SQLSTATE);
        if (state && (std::string_view(state) == "26000" || std::string_view(state) == "0A000")) {
            PQclear(result);
            PQclear(PQexec(handle_.get(), ("DEALLOCATE " + it->second).c_str()));
            prepared_.erase(it);
            return unprepared();
        }
    }
    return Result(result);
}

Database::Database(std::string url, size_t capacity)
    : url_(std::move(url)), capacity_(capacity ? capacity : 1) {
    // Open one connection immediately: a wrong URL or an unreachable
    // database must fail at startup, not at the first character login.
    idle_.push_back(std::make_unique<Connection>(url_));
    opened_ = 1;
}

Session Database::session() {
    // A full pool or a fresh connect is a wait on the database too.
    const WaitTimer waited("(a pool connection)");
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        // Prefer an already-healthy idle connection with zero network or cooldown overhead.
        for (size_t i = idle_.size(); i-- > 0;) {
            if (idle_[i] && idle_[i]->good()) {
                auto connection = std::move(idle_[i]);
                idle_.erase(idle_.begin() + static_cast<std::ptrdiff_t>(i));
                return Session(*this, std::move(connection));
            }
        }
        // Remaining idle connections are broken; reset one outside the mutex unless cooling down.
        if (!idle_.empty()) {
            auto connection = std::move(idle_.back());
            idle_.pop_back();
            const auto now = std::chrono::steady_clock::now();
            if (reconnect_cooldown_.cooling_down(now)) {
                --opened_;
                available_.notify_one();
                throw DatabaseError("Postgres reconnect cooling down after failure: " + reconnect_cooldown_.last_error());
            }
            lock.unlock();
            const auto attempt_start = std::chrono::steady_clock::now();
            const bool ok = connection && connection->reset();
            const auto attempt_end = std::chrono::steady_clock::now();
            lock.lock();
            if (ok) {
                reconnect_cooldown_.clear();
                return Session(*this, std::move(connection));
            }
            reconnect_cooldown_.note_failure(attempt_end, attempt_end - attempt_start, "connection reset failed");
            --opened_;
            available_.notify_one();
            continue;
        }
        if (opened_ < capacity_) {
            const auto now = std::chrono::steady_clock::now();
            if (reconnect_cooldown_.cooling_down(now)) {
                throw DatabaseError("Postgres reconnect cooling down after failure: " + reconnect_cooldown_.last_error());
            }
            ++opened_;
            lock.unlock();
            const auto attempt_start = std::chrono::steady_clock::now();
            try {
                auto fresh = std::make_unique<Connection>(url_);
                lock.lock();
                reconnect_cooldown_.clear();
                return Session(*this, std::move(fresh));
            } catch (const std::exception& e) {
                const auto attempt_end = std::chrono::steady_clock::now();
                lock.lock();
                reconnect_cooldown_.note_failure(attempt_end, attempt_end - attempt_start, e.what());
                --opened_;
                available_.notify_one();
                throw;
            } catch (...) {
                const auto attempt_end = std::chrono::steady_clock::now();
                lock.lock();
                reconnect_cooldown_.note_failure(attempt_end, attempt_end - attempt_start, "unknown connect error");
                --opened_;
                available_.notify_one();
                throw;
            }
        }
        available_.wait(lock);
    }
}

void Database::give_back(std::unique_ptr<Connection> connection) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (connection && connection->good()) idle_.push_back(std::move(connection));
    else --opened_;
    available_.notify_one();
}

}  // namespace aoc::storage::pg
