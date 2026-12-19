#include "features/accounts/net/session_watch.h"

#include "features/accounts/net/game_token_resolver.h"
#include "features/anticheat/data/suspect.h"   // is_account_id: the one test of the 32-digit form

#include <chrono>
#include <memory>
#include <utility>

#include <libpq-fe.h>
#include <spdlog/spdlog.h>

namespace aoc::accounts {

namespace {

bool is_uuid(std::string_view text) {
    if (text.size() != 36) return false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

using Connection = std::unique_ptr<PGconn, decltype(&PQfinish)>;

// The account's status through account.status_of (migration 88: the status and nothing else), or nothing when it cannot be read (no such account, no
// EXECUTE, a lost connection).
std::optional<std::string> status_of(PGconn* conn, const std::string& account, std::string* error) {
    const char* values[1] = {account.c_str()};
    std::unique_ptr<PGresult, decltype(&PQclear)> result(
        PQexecParams(conn, "select account.status_of($1::uuid)", 1, nullptr, values, nullptr, nullptr, 0), &PQclear);
    if (PQresultStatus(result.get()) != PGRES_TUPLES_OK) {
        if (error) *error = PQerrorMessage(conn);
        return std::nullopt;
    }
    if (PQntuples(result.get()) != 1 || PQgetisnull(result.get(), 0, 0)) return std::nullopt;
    return std::string(PQgetvalue(result.get(), 0, 0));
}

// '{"a","b"}' as a text[] literal. Every element is 32 hex digits or a kind name from anticheat::kind_name: nothing in it needs quoting beyond the double quotes.
std::string array_literal(const std::vector<std::string>& items) {
    std::string out = "{";
    for (size_t i = 0; i < items.size(); ++i) out += (i ? ",\"" : "\"") + items[i] + "\"";
    return out + "}";
}

// One row of account.probation_of (the columns of read_probation's select) as facts. nullopt for a row that does not parse.
std::optional<std::pair<std::string, ProbationFacts>> probation_row(const PGresult* result, int row) {
    const auto text = [&](int column) { return std::string(PQgetvalue(result, row, column)); };
    const auto number = [&](int column) -> std::optional<int64_t> {
        try {
            return std::stoll(text(column));
        } catch (...) {
            return std::nullopt;
        }
    };
    const auto played = number(1), age = number(2), hours = number(7), age_hours = number(8), device_hours = number(9), link_age = number(10), clear_age = number(11);
    if (!played || !age || !hours || !age_hours || !device_hours || !link_age || !clear_age || *hours < 0 || *age_hours < 0 || *device_hours < 0) return std::nullopt;
    ProbationFacts facts;
    facts.played_seconds = *played;
    facts.age_seconds = *age;
    facts.link_age_seconds = *link_age;
    facts.clear_age_seconds = *clear_age;
    facts.exempt = text(3) == "t";
    facts.linked = text(4) == "t";
    facts.untrusted = text(5) == "t";
    const auto override_text = text(6);
    facts.override_ = override_text == "cleared" ? ProbationOverride::Cleared : override_text == "held" ? ProbationOverride::Held : ProbationOverride::None;
    facts.settings = {static_cast<uint32_t>(*hours), static_cast<uint32_t>(*age_hours), static_cast<uint32_t>(*device_hours)};
    return std::make_pair(text(0), facts);
}

}  // namespace

static std::string with_connect_timeout(const std::string& url) {
    if (url.find("connect_timeout") != std::string::npos) return url;
    if (url.rfind("postgresql://", 0) == 0 || url.rfind("postgres://", 0) == 0) return url + (url.find('?') == std::string::npos ? "?" : "&") + "connect_timeout=5";
    return url + " connect_timeout=5";   // the keyword form
}

std::optional<std::string> account_to_kick(const SessionNotice& notice, std::string_view status) {
    if (status != "banned" && status != "suspended") return std::nullopt;
    // The form ClientState::account has: a ticket carries canonical_account_id (32 hex digits), the NOTIFY the dashed UUID.
    return canonical_account_id(notice.account);
}

std::optional<SessionNotice> parse_session_notice(std::string_view payload) {
    const auto comma = payload.find(',');
    if (comma == std::string_view::npos) return std::nullopt;
    const auto session = payload.substr(0, comma), account = payload.substr(comma + 1);
    if (!is_uuid(session) || !is_uuid(account)) return std::nullopt;
    return SessionNotice{std::string(session), std::string(account)};
}

std::optional<std::string> parse_guard_notice(std::string_view payload) {
    if (!is_uuid(payload)) return std::nullopt;
    return canonical_account_id(std::string(payload));
}

void SessionWatch::start() {
    if (thread_.joinable()) return;
    stop_ = false;
    thread_ = std::thread([this] { run(); });
}

void SessionWatch::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

std::vector<std::string> SessionWatch::take_inactive() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> out(inactive_.begin(), inactive_.end());
    inactive_.clear();
    return out;
}

std::vector<SessionNotice> SessionWatch::take_revocations() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<SessionNotice> out;
    out.swap(revocations_);
    return out;
}

bool SessionWatch::note_device(std::string account, DeviceKind kind, std::string hash) {
    if (!devices_enabled_ || !aoc::anticheat::is_account_id(account)) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (sightings_.size() >= kMaxQueuedSightings) {
        spdlog::warn("[SessionWatch] the device sighting queue is full ({}); a sighting is dropped", kMaxQueuedSightings);
        return false;
    }
    sightings_.push_back({std::move(account), kind, std::move(hash)});
    return true;
}

void SessionWatch::enable_probation(const ProbationSettings& defaults) {
    probation_defaults_ = defaults;
    effective_hours_ = defaults.hours;
    probation_enabled_ = true;
}

void SessionWatch::note_probation(const std::string& account) {
    (void)probation(account);
}

std::optional<SessionWatch::ProbationLookup> SessionWatch::probation(const std::string& account) {
    if (!probation_enabled_ || account.empty()) return std::nullopt;
    const auto now = clock_();
    std::lock_guard<std::mutex> lock(mutex_);
    const auto queue = [&] {
        if (aoc::anticheat::is_account_id(account) && probation_queue_.size() < kMaxQueuedLookups) probation_queue_.insert(account);
    };
    const auto found = probation_.find(account);
    if (found == probation_.end()) {
        queue();
        return std::nullopt;
    }
    found->second.asked = now;
    const auto age = std::chrono::duration_cast<std::chrono::seconds>(now - found->second.fetched);
    if (age >= kProbationRefresh) queue();
    if (age >= kProbationStale) return std::nullopt;   // too old to say: pending, until the read lands
    return ProbationLookup{found->second.facts, age};
}

std::optional<std::string> SessionWatch::probation_refusal(const std::string& account, std::string_view activity, bool pending_restricts) {
    if (!probation_enabled_) return std::nullopt;
    const auto lookup = probation(account);
    if (!lookup && !pending_restricts) return std::nullopt;
    // Probation is off (the hours in force are 0: the defaults', until a row of the database says otherwise): nothing is refused, not even while nothing is known.
    if (effective_hours_ == 0) return std::nullopt;
    const auto state = probation_state(account, lookup ? std::optional<ProbationFacts>(lookup->facts) : std::nullopt, lookup ? lookup->elapsed : std::chrono::seconds(0));
    if (state == ProbationState::Free) return std::nullopt;
    return probation_text(state, lookup ? lookup->facts.settings : probation_defaults_, activity);
}

bool SessionWatch::note_suspects(std::vector<SuspectCount> counts) {
    if (!suspects_enabled_) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    bool whole = true;
    for (auto& count : counts) {
        if (suspects_.size() >= kMaxQueuedSuspects) {
            whole = false;
            continue;
        }
        suspects_.push_back(std::move(count));
    }
    if (!whole) spdlog::warn("[SessionWatch] the suspect count queue is full ({}); counts are dropped", kMaxQueuedSuspects);
    return whole;
}

// Writes what note_device() queued. A failed write is logged (quietly, log_error) and not retried: the account's next login sights the device again.
void SessionWatch::write_sightings(PGconn* conn, const std::function<void(const std::string&)>& log_error) {
    std::deque<Sighting> batch;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        batch.swap(sightings_);
    }
    for (const auto& sighting : batch) {
        const char* values[3] = {sighting.account.c_str(), device_kind_name(sighting.kind), sighting.hash.c_str()};
        std::unique_ptr<PGresult, decltype(&PQclear)> result(
            PQexecParams(conn, "select account.note_device($1::uuid, $2, $3::bytea)", 3, nullptr, values, nullptr, nullptr, 0), &PQclear);
        if (PQresultStatus(result.get()) != PGRES_TUPLES_OK) {
            log_error(std::string("cannot note a device (does the game role have EXECUTE on account.note_device, migration 114?): ") + PQerrorMessage(conn));
            continue;
        }
        if (PQntuples(result.get()) == 1 && std::string_view(PQgetvalue(result.get(), 0, 0)) == "held")
            spdlog::info("[SessionWatch] account {} is held: first seen on a banned device or on a device of a banned account", sighting.account);
    }
}

// Writes what note_suspects() queued, in one call. A failed write is logged (quietly) and not retried: these are counts for the moderators' view.
void SessionWatch::write_suspects(PGconn* conn, const std::function<void(const std::string&)>& log_error) {
    std::deque<SuspectCount> batch;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        batch.swap(suspects_);
    }
    while (!batch.empty()) {
        std::vector<std::string> accounts, kinds, counts;
        for (size_t i = 0; i < 1000 && !batch.empty(); ++i) {   // account.note_suspects takes at most 1000 entries
            accounts.push_back(std::move(batch.front().account));
            kinds.push_back(std::move(batch.front().kind));
            counts.push_back(std::to_string(batch.front().events));
            batch.pop_front();
        }
        const std::string a = array_literal(accounts), k = array_literal(kinds), c = "{" + [&] {
            std::string joined;
            for (size_t i = 0; i < counts.size(); ++i) joined += (i ? "," : "") + counts[i];
            return joined;
        }() + "}";
        const char* values[3] = {a.c_str(), k.c_str(), c.c_str()};
        std::unique_ptr<PGresult, decltype(&PQclear)> result(
            PQexecParams(conn, "select account.note_suspects($1::text[], $2::text[], $3::bigint[])", 3, nullptr, values, nullptr, nullptr, 0), &PQclear);
        if (PQresultStatus(result.get()) != PGRES_TUPLES_OK)
            log_error(std::string("cannot count suspects (does the game role have EXECUTE on account.note_suspects, migration 116?): ") + PQerrorMessage(conn));
    }
}

// Reads the facts of the queued accounts (up to kLookupBatch at a time) through account.probation_of and keeps them. An account the query does not return stays
// as it was: pending if it had no facts, which is restricted. A failed read puts the accounts back for the next pass.
void SessionWatch::read_probation(PGconn* conn, const std::function<void(const std::string&)>& log_error) {
    std::vector<std::string> accounts;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        while (!probation_queue_.empty() && accounts.size() < kLookupBatch) {
            accounts.push_back(*probation_queue_.begin());
            probation_queue_.erase(probation_queue_.begin());
        }
    }
    if (accounts.empty()) return;
    const std::string list = array_literal(accounts);
    const std::string hours = std::to_string(probation_defaults_.hours), age_hours = std::to_string(probation_defaults_.age_hours),
                      device_hours = std::to_string(probation_defaults_.device_hours);
    const char* values[4] = {list.c_str(), hours.c_str(), age_hours.c_str(), device_hours.c_str()};
    std::unique_ptr<PGresult, decltype(&PQclear)> result(
        PQexecParams(conn,
                     "select replace(p.account_id::text, '-', ''), p.played_seconds, p.age_seconds, p.exempt, p.linked, p.untrusted, coalesce(p.override, ''),"
                     " p.hours, p.age_hours, p.device_hours, p.link_age_seconds, p.clear_age_seconds from account.probation_of($1::uuid[], $2::integer, $3::integer, $4::integer) p",
                     4, nullptr, values, nullptr, nullptr, 0),
        &PQclear);
    if (PQresultStatus(result.get()) != PGRES_TUPLES_OK) {
        log_error(std::string("cannot read probation (does the game role have EXECUTE on account.probation_of, migration 116?): ") + PQerrorMessage(conn));
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& account : accounts)
            if (probation_queue_.size() < kMaxQueuedLookups) probation_queue_.insert(std::move(account));
        return;
    }
    for (int row = 0; row < PQntuples(result.get()); ++row)
        if (auto parsed = probation_row(result.get(), row)) adopt_probation(parsed->first, parsed->second);
}

void SessionWatch::adopt_probation(const std::string& account, const ProbationFacts& facts) {
    const auto now = clock_();
    effective_hours_ = facts.settings.hours;
    std::lock_guard<std::mutex> lock(mutex_);
    auto& entry = probation_[account];
    if (entry.asked == Clock::time_point{}) entry.asked = now;
    entry.facts = facts;
    entry.fetched = now;
}

size_t SessionWatch::probation_known() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return probation_.size();
}

size_t SessionWatch::probation_queued() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return probation_queue_.size();
}

// Every 5 s (and at once on a NOTIFY): a NOTIFY or a lost connection asks for every account asked about lately again; an account asked about lately and read 5
// minutes ago is read again; one nobody asked about for an hour is forgotten, and one nobody asked about for 10 minutes is no longer read (the game server asks
// about each connected account once a minute, so a connected account is always in the first group).
void SessionWatch::maintain_probation(Clock::time_point now) {
    const bool all = probation_refresh_all_.exchange(false);
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = probation_.begin(); it != probation_.end();) {
        if (now - it->second.asked >= kProbationForget) {
            it = probation_.erase(it);
            continue;
        }
        const bool active = now - it->second.asked < kProbationActive;
        if (active && (all || now - it->second.fetched >= kProbationRefresh) && probation_queue_.size() < kMaxQueuedLookups) probation_queue_.insert(it->first);
        ++it;
    }
}

void SessionWatch::run() {
    using namespace std::chrono;
    // ponytail: a 250 ms poll of the connection instead of select() on its socket: it needs no per-platform socket header, and a ban
    // taking a quarter of a second longer to land is no cost. Switch to PQsocket + select if the poll ever shows in a profile.
    constexpr auto kPoll = milliseconds(250);
    constexpr auto kRetry = seconds(5), kQuietAfterError = seconds(60);
    Connection conn(nullptr, &PQfinish);
    auto last_error_log = steady_clock::time_point{};
    const auto log_error = [&](const std::string& what) {
        const auto now = steady_clock::now();
        if (now - last_error_log < kQuietAfterError) return;
        last_error_log = now;
        spdlog::warn("[SessionWatch] {}", what);
    };
    auto next_connect = steady_clock::time_point{}, next_maintenance = steady_clock::time_point{};
    while (!stop_) {
        if (!conn || PQstatus(conn.get()) != CONNECTION_OK) {
            if (steady_clock::now() < next_connect) {
                std::this_thread::sleep_for(kPoll);
                continue;
            }
            next_connect = steady_clock::now() + kRetry;
            conn.reset(PQconnectdb(with_connect_timeout(url_).c_str()));
            if (PQstatus(conn.get()) != CONNECTION_OK) {
                log_error(std::string("cannot connect: ") + PQerrorMessage(conn.get()));
                conn.reset();
                continue;
            }
            // A status read that hangs must not stall the loop: a lost reply is a failed read, which the next announcement asks again.
            PQclear(PQexec(conn.get(), "set statement_timeout = 5000"));
            std::unique_ptr<PGresult, decltype(&PQclear)> listen(PQexec(conn.get(), "listen arise_session"), &PQclear);
            if (PQresultStatus(listen.get()) != PGRES_COMMAND_OK) {
                log_error(std::string("cannot listen: ") + PQerrorMessage(conn.get()));
                conn.reset();
                continue;
            }
            spdlog::info("[SessionWatch] listening on arise_session");
            std::unique_ptr<PGresult, decltype(&PQclear)> listen_probation(PQexec(conn.get(), "listen arise_probation"), &PQclear);
            if (PQresultStatus(listen_probation.get()) != PGRES_COMMAND_OK) {
                log_error(std::string("cannot listen for probation: ") + PQerrorMessage(conn.get()));
                conn.reset();
                continue;
            }
            if (!extra_kick_channel_.empty()) {
                const std::string cmd = "listen " + extra_kick_channel_;
                std::unique_ptr<PGresult, decltype(&PQclear)> listen_guard(PQexec(conn.get(), cmd.c_str()), &PQclear);
                if (PQresultStatus(listen_guard.get()) != PGRES_COMMAND_OK) {
                    log_error(std::string("cannot listen on extra kick channel: ") + PQerrorMessage(conn.get()));
                    conn.reset();
                    continue;
                }
            }
            refresh_probation();   // a change announced while the connection was down is not replayed: read everything again
        }
        if (!PQconsumeInput(conn.get())) {   // the status check at the top of the loop reconnects
            std::this_thread::sleep_for(kPoll);
            continue;
        }
        while (PGnotify* note = PQnotifies(conn.get())) {
            // arise_probation (migration 116): a moderator or the administrator changed something; the payload (an account, or nothing) is not used, every known
            // account is read again, which is a handful of rows.
            if (note->relname && std::string_view(note->relname) == "arise_probation") {
                refresh_probation();
                PQfreemem(note);
                continue;
            }
            // Optional module-provided kick notify channel: no status to read, the account goes straight into the queue.
            if (!extra_kick_channel_.empty() && note->relname && std::string_view(note->relname) == extra_kick_channel_) {
                const auto dropped = parse_guard_notice(note->extra ? note->extra : "");
                PQfreemem(note);
                if (!dropped) continue;
                spdlog::info("[SessionWatch] account {} is dropped: its guard stopped beating", *dropped);
                std::lock_guard<std::mutex> lock(mutex_);
                inactive_.insert(*dropped);
                continue;
            }
            const auto notice = parse_session_notice(note->extra ? note->extra : "");
            PQfreemem(note);
            if (!notice) continue;
            {
                // The revocation remains authoritative after a quick unban or a failed status lookup.
                std::lock_guard<std::mutex> lock(mutex_);
                revocations_.push_back(*notice);
            }
            std::string error;
            const auto status = status_of(conn.get(), notice->account, &error);
            if (!status) {
                if (!error.empty()) log_error("cannot read the account's status (does the game role have EXECUTE on account.status_of, migration 88?): " + error);
                continue;
            }
            // A login that superseded or trimmed a session leaves the account active; nobody is kicked for it.
            const auto account = account_to_kick(*notice, *status);
            if (!account) continue;
            std::lock_guard<std::mutex> lock(mutex_);
            inactive_.insert(*account);
        }
        // The sightings first: a hold or a pair they make is in the database before the facts are read.
        write_sightings(conn.get(), log_error);
        write_suspects(conn.get(), log_error);
        if (probation_enabled_) {
            const auto now = clock_();
            if (now >= next_maintenance || probation_refresh_all_) {   // a NOTIFY is read at once, the upkeep every 5 s
                next_maintenance = now + seconds(5);
                maintain_probation(now);
            }
            read_probation(conn.get(), log_error);
        }
        std::this_thread::sleep_for(kPoll);
    }
}

}  // namespace aoc::accounts
