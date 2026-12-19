#pragma once
// The game server's ear on the account system: a ban or a suspension (account.set_status) revokes the account's sessions, and every
// revocation is announced on the channel arise_session as '<session>,<account>' (storage/postgres/schema.h, delivered at commit).
// A connection already in the world holds a ticket spent long ago, so without this a banned account plays on until it logs out.
//
// The watcher LISTENs on a connection of its own and, for each announced account, reads the account's status through the existing
// account.status_of (migration 88: the status and nothing else; the game role may execute it, tools/db/roles.sql `v_server_account_optional`). Only an account whose
// status is banned or suspended is queued: a web login that trims old sessions, or a second launcher login that supersedes the first,
// announces the same way and must not kick anybody. The game thread asks `take_inactive()` from its reap and drops the connections
// whose ClientState::account is one of them.
// Every notice also revokes the session's admission tickets, even if the account is active or its status read fails.
// A nil-session notice revokes all of the account's tickets; existing world kicks still use the current account status.
//
// The same loop optionally LISTENs on an extra module-provided kick channel when linked: launcher stopped beating, and the account
// goes into the same queue, so the reap drops its connection. Nothing is revoked and nothing is read back: the account may log in again, and its next launcher says hello.
//
// A NOTIFY sent while the connection was down is not replayed; the account is caught at its next Play (resolve_game_token refuses a
// revoked session).
//
// The same thread carries the device sightings (docs/accounts.md "Devices (migration 114)"): the game thread queues "this account was seen on
// this device" (note_device) and the loop writes it through account.note_device on its own connection, so the game thread never waits for the
// database. The call may hold the account (suspend it), which the function announces on arise_session like any other suspension, so the watch
// drops the connection through the path above. The queue is bounded; a sighting that does not fit is dropped and logged.
//
// And two things of migration 116 (docs/accounts.md "Probation"), each off until the caller has checked its function's grant like the sightings:
//   - probation: the game thread asks `probation(account)` / `probation_refusal(account, activity)` and never waits; the answer is the last facts account.probation_of
//     gave, kept per account and read again every 5 minutes while the account is asked about, at once when a moderator or the administrator changes something
//     (NOTIFY arise_probation) and when the connection to the database was lost. No facts (not read yet, or older than 15 minutes) = pending = restricted: it
//     fails closed (probation_rules.h), except while probation is off (the hours in force are 0): then nothing is ever refused. `note_probation(account)` asks
//     for the facts ahead of the first question (the Login); the game server also calls it for every connected account once a minute, which keeps a
//     connected account's facts from being forgotten (an account nobody asks about for an hour is) and from going stale.
//   - suspects: the [Suspect] events counted per account (anticheat/suspect.h take_account_counts) are queued here by the game server about once a minute and
//     added up by account.note_suspects.
#include "features/accounts/data/device_id.h"
#include "features/accounts/data/probation_rules.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

struct pg_conn;   // libpq's PGconn, so this header does not include libpq-fe.h

namespace aoc::accounts {

struct SessionNotice {
    std::string session;
    std::string account;
};

/// '<session uuid>,<account uuid>' or nothing; both halves must be a canonical UUID. The session is the nil UUID in the announcement of a ban or
/// suspension that revoked no session (account.set_status, migration 88): it names none.
std::optional<SessionNotice> parse_session_notice(std::string_view payload);

/// The account to drop for an announcement whose account has `status`, in the form `ClientState::account` holds -- `canonical_account_id`, 32 lowercase hex
/// digits, what a ticket carries -- not the dashed UUID the NOTIFY has; nothing unless the status is banned or suspended.
std::optional<std::string> account_to_kick(const SessionNotice& notice, std::string_view status);

/// The account to drop for an announcement on the optional kick notify channel: the payload is the account's dashed UUID, the result
/// the form `ClientState::account` holds (`canonical_account_id`). Nothing for a payload that is not exactly a UUID. The guard names no status: the sweep has
/// already decided, so unlike arise_session's notices nothing is read back from the database.
std::optional<std::string> parse_guard_notice(std::string_view payload);

class SessionWatch {
public:
    explicit SessionWatch(std::string database_url, std::string extra_kick_channel = {}) : url_(std::move(database_url)), extra_kick_channel_(std::move(extra_kick_channel)) {}
    ~SessionWatch() { stop(); }
    SessionWatch(const SessionWatch&) = delete;
    SessionWatch& operator=(const SessionWatch&) = delete;

    void start();
    void stop();

    /// The accounts announced since the last call whose status is banned or suspended, each once.
    std::vector<std::string> take_inactive();

    /// Every session revocation announced since the last call, handed out once. A nil session names an account-wide revocation.
    std::vector<SessionNotice> take_revocations();

    /// Sightings are off until the caller has checked that the database role may execute account.note_device (GameServer::start): the
    /// function is optional, like status_of. Off, note_device() queues nothing.
    void enable_devices() { devices_enabled_ = true; }
    bool devices_enabled() const { return devices_enabled_; }

    /// Queues "`account` (canonical_account_id, 32 hex digits) was seen on the device whose `hash` is device_hash(kind, id)" for
    /// account.note_device. False when sightings are off or the queue is full (1024 entries): the sighting is dropped.
    bool note_device(std::string account, aoc::accounts::DeviceKind kind, std::string hash);

    // ---- probation (migration 116) ----

    /// Probation is off until the caller has checked that the database role may execute account.probation_of (GameServer::start); `defaults` are the process's
    /// AOC_PROBATION_* values, which the database merges with the settings row. Off, nothing is restricted and nothing is queued.
    void enable_probation(const ProbationSettings& defaults);
    bool probation_enabled() const { return probation_enabled_; }
    /// The clock the facts' ages are read from; steady_clock::now by default. For tests.
    using Clock = std::chrono::steady_clock;
    void set_clock(std::function<Clock::time_point()> clock) { clock_ = std::move(clock); }
    /// Keeps `facts` as what was just read for `account`, as the loop does with each row (public for tests). The hours they carry become the hours in force.
    void adopt_probation(const std::string& account, const ProbationFacts& facts);
    /// The upkeep the loop runs every 5 s, and at once on a NOTIFY (public for tests): the facts of an account asked about lately and read 5 minutes ago (or all of them
    /// after a NOTIFY or a lost connection) are queued to be read again; an account nobody asked about for an hour is forgotten.
    void maintain_probation(Clock::time_point now);
    /// Every known account's facts are read again at the next upkeep. The loop does this on a NOTIFY and after it reconnected (a NOTIFY sent while the connection was down is not replayed).
    void refresh_probation() { probation_refresh_all_ = true; }
    /// How many accounts' facts are held, and how many reads are queued.
    size_t probation_known() const;
    size_t probation_queued() const;

    /// Asks for the facts of `account` (32 hex digits, ClientState::account) unless they are known and fresh. Never blocks.
    void note_probation(const std::string& account);

    /// The facts of `account` and how long ago they were read; nullopt = pending (nothing known, or older than kProbationStale), and then a read is queued. Marks the account as
    /// in use, which keeps its facts fresh. Off: nullopt, and nothing is queued.
    struct ProbationLookup {
        ProbationFacts facts;
        std::chrono::seconds elapsed{0};
    };
    std::optional<ProbationLookup> probation(const std::string& account);

    /// What a refusal site asks: the text to tell the player when `account` may not do `activity` ("trade", "use the guild bank", ...), nothing when it may.
    /// Off, or an account that has none (a bot, the development account): nothing. `pending_restricts` false asks only whether the account is KNOWN to be restricted: with no
    /// facts (not read yet, or too old) the answer is nothing, and the read is queued all the same -- for a third party (the seller of a listing) whose first question should not
    /// be refused for want of a read.
    std::optional<std::string> probation_refusal(const std::string& account, std::string_view activity, bool pending_restricts = true);

    // ---- suspects (migration 116) ----

    /// One account's count of one [Suspect] kind (anticheat::kind_name) since the last report.
    struct SuspectCount {
        std::string account;   ///< 32 hex digits
        std::string kind;
        uint64_t events = 0;
    };
    /// Off until the caller has checked the grant on account.note_suspects. Off, note_suspects() queues nothing.
    void enable_suspects() { suspects_enabled_ = true; }
    bool suspects_enabled() const { return suspects_enabled_; }
    /// Queues counts for account.note_suspects; what does not fit (4096 entries) is dropped and logged. False when off or when something was dropped.
    bool note_suspects(std::vector<SuspectCount> counts);

private:
    struct Sighting {
        std::string account;
        DeviceKind kind;
        std::string hash;
    };
    static constexpr size_t kMaxQueuedSightings = 1024;

    // Probation's timing: facts are read again after 5 minutes while asked about, are no facts at all after 15, and an account nobody asked about for an hour is forgotten.
    static constexpr std::chrono::seconds kProbationRefresh{300}, kProbationStale{900}, kProbationForget{3600}, kProbationActive{600};
    static constexpr size_t kMaxQueuedLookups = 1024, kLookupBatch = 200, kMaxQueuedSuspects = 4096;
    struct ProbationEntry {
        ProbationFacts facts;
        Clock::time_point fetched, asked;
    };

    void run();
    void write_sightings(::pg_conn* conn, const std::function<void(const std::string&)>& log_error);
    void write_suspects(::pg_conn* conn, const std::function<void(const std::string&)>& log_error);
    void read_probation(::pg_conn* conn, const std::function<void(const std::string&)>& log_error);

    std::string url_;
    std::string extra_kick_channel_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    std::set<std::string> inactive_;
    std::vector<SessionNotice> revocations_;
    std::atomic<bool> devices_enabled_{false};
    std::deque<Sighting> sightings_;   // under mutex_

    std::atomic<bool> probation_enabled_{false};
    std::atomic<bool> suspects_enabled_{false};
    std::atomic<bool> probation_refresh_all_{false};
    ProbationSettings probation_defaults_;                            // set before the first lookup, then read-only
    std::atomic<int64_t> effective_hours_{10};                        // the hours in force: the defaults' until a row says otherwise; 0 = probation is off
    std::function<Clock::time_point()> clock_ = [] { return Clock::now(); };
    std::unordered_map<std::string, ProbationEntry> probation_;       // under mutex_
    std::set<std::string> probation_queue_;                           // under mutex_: accounts whose facts are to be read
    std::deque<SuspectCount> suspects_;                               // under mutex_
};

}  // namespace aoc::accounts
