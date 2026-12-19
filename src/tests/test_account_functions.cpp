// The account functions of migration 64 (docs/accounts.md), called as SQL: registration in its three modes with the
// invite and the cap, the case-insensitive name, one launcher session per account and the NOTIFY that announces a
// revocation, the newest five web sessions, the refresh rotation (exactly one winner among 16 racing threads, a replay
// after 30 s revokes), suspension and ban, retention, and that no event holds a secret. The C++ side that calls them
// (AccountStore, arise_auth) is tested in test_auth_api.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It works in a database of its own
// (aoc::test::OwnDatabase, pg_test_schema.h). Every check throws rather than assert()s, so a failed one still leaves
// through OwnDatabase's destructor, which drops the database.
#include "tests/pg_test_schema.h"
#include "storage/postgres/schema.h"

#include <libpq-fe.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace aoc::storage::pg;

namespace {

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

template <class F>
std::string sqlstate_of(F&& action) {
    try {
        action();
    } catch (const DatabaseError& error) {
        return error.sqlstate().empty() ? "?" : error.sqlstate();
    }
    return "";
}

// A 32-byte "hash" written as the bytea text a parameter takes. n makes it unique; the marker lets a test look for it.
std::string hash_of(int n) {
    std::ostringstream out;
    out << "\\x5345435245544d41524b" << std::hex << std::setfill('0') << std::setw(8) << n  // "SECRETMARK" + n
        << std::string(36, '0');                                                         // 10 + 4 + 18 = 32 bytes, as issue_game_token demands
    return out.str();
}

// A session id as a uuid.
std::string uuid_of(int n) {
    std::ostringstream out;
    out << "00000000-0000-4000-8000-" << std::setfill('0') << std::setw(12) << n;
    return out.str();
}

struct Db {
    Database& database;
    Result q(const std::string& sql, const Parameters& parameters = {}) { return database.session().exec(sql, parameters); }
    int64_t count(const std::string& sql, const Parameters& parameters = {}) { return q(sql, parameters).integer(0, 0); }
    std::string text(const std::string& sql, const Parameters& parameters = {}) { return q(sql, parameters).text(0, 0); }

    std::string reg(const std::string& name, const std::string& mode, const Parameter& invite = {}) {
        return text("select account.register($1, 'pwhash-marker', $2::bytea, '203.0.113.7'::inet, $3)", {name, invite, mode});
    }
    // open_session; returns the revoked ids.
    std::vector<std::string> open(const std::string& account, const std::string& kind, int session, int secret) {
        // The hash the login verified the password against: the stored one, as a login that reads it just before.
        const auto seen = text("select password_hash from account.accounts where id = $1::uuid", {account});
        const auto rows = q("select account.open_session($1::uuid, $2, $3::uuid, $4::bytea, $5::bytea, interval '15 minutes',"
                            " interval '30 days', '203.0.113.7'::inet, $6)",
                            {account, kind, uuid_of(session), hash_of(secret),
                             kind == "launcher" ? Parameter{hash_of(secret + 1000)} : Parameter{}, seen});
        std::vector<std::string> revoked;
        for (int i = 0; i < rows.rows(); ++i) revoked.push_back(rows.text(i, 0));
        return revoked;
    }
    std::string refresh(int session, int old_secret, int new_secret) {
        return text("select account.refresh($1::uuid, $2::bytea, $3::bytea, $4::bytea, interval '15 minutes', interval '30 days')",
                    {uuid_of(session), hash_of(old_secret), hash_of(new_secret), hash_of(new_secret + 1000)});
    }
    bool authenticate(int session, int secret, const std::string& kind) {
        return !q("select * from account.authenticate($1::uuid, $2::bytea, $3, interval '30 days')",
                  {uuid_of(session), hash_of(secret), kind})
                    .empty();
    }
    int64_t live(const std::string& account, const std::string& kind) {
        return count("select count(*) from account.sessions where account_id = $1::uuid and kind = $2 and revoked_at is null",
                     {account, kind});
    }
    std::string reason(int session) { return text("select coalesce(revoke_reason, '') from account.sessions where id = $1::uuid", {uuid_of(session)}); }
};

// A connection of its own that LISTENs on arise_session, to see what a commit announces.
class Listener {
public:
    explicit Listener(const std::string& url) : conn_(PQconnectdb(url.c_str()), &PQfinish) {
        if (PQstatus(conn_.get()) != CONNECTION_OK) throw std::runtime_error("the listener cannot connect");
        PQclear(PQexec(conn_.get(), "listen arise_session"));
    }
    // Everything that arrives within `wait`, and for a further 200 ms once something has (one commit may announce several).
    std::vector<std::string> take(std::chrono::milliseconds wait) {
        std::vector<std::string> payloads;
        auto end = std::chrono::steady_clock::now() + wait;
        bool extended = false;
        for (;;) {
            PQconsumeInput(conn_.get());
            while (PGnotify* note = PQnotifies(conn_.get())) {
                payloads.emplace_back(note->extra);
                PQfreemem(note);
            }
            if (!payloads.empty() && !extended) {
                end = std::min(end, std::chrono::steady_clock::now() + std::chrono::milliseconds(200));
                extended = true;
            }
            if (std::chrono::steady_clock::now() >= end) return payloads;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

private:
    std::unique_ptr<PGconn, decltype(&PQfinish)> conn_;
};

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_account_functions: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_account_functions", aoc::test::OwnDatabase::Mode::Empty);
        Database database(owned.url(), 20);
        // Characters that predate migration 73, written before it runs: the backfill must really find rows. Migration 74 drops
        // the column these rows are written through, so the section stops at 73 and the full list is applied after it.
        std::vector<Migration> before_73, through_73;
        const Migration* migration_73 = nullptr;
        for (const auto& migration : migrations()) {
            if (migration_module_of(migration) != "core") continue;
            if (migration.version < 73) before_73.push_back(migration);
            if (migration.version <= 73) through_73.push_back(migration);
            if (migration.version == 73) migration_73 = &migration;
        }
        check(migration_73 != nullptr, "migration 73 exists");
        apply_schema(database, before_73);
        for (const auto& [id, owner] : {std::pair<const char*, const char*>{"bf_dev", "emu_player"}, {"bf_empty", ""}, {"bf_other", "somebody-else"}})
            database.session().exec("insert into player.characters (id, account) values ($1, $2)", {id, owner});
        apply_schema(database, through_73);
        Db db{database};
        const std::string dev_account = "00000000-0000-0000-0000-000000000001";
        const auto backfilled = [&] {
            return db.count("select count(*) from player.characters where id in ('bf_dev', 'bf_empty') and account_id = $1::uuid", {dev_account}) == 2 &&
                   db.count("select count(*) from player.characters where id = 'bf_other' and account_id is null") == 1;
        };
        check(backfilled(), "(0) 73 backfills the characters of 'emu_player' and '' with the development account and leaves another owner NULL");
        database.session().exec_script(migration_73->statements);  // a second run changes nothing and does not fail
        check(backfilled() && db.count("select count(*) from account.accounts where id = $1::uuid", {dev_account}) == 1,
              "(0) running migration 73 again is idempotent");
        // A clashing username is a loud unique violation, not a silent skip (on conflict (id) only).
        db.q("delete from player.characters where id like 'bf_%'");
        db.q("delete from account.accounts where id = $1::uuid", {dev_account});
        db.q("insert into account.accounts (id, username, password_hash) values ('00000000-0000-0000-0000-0000000000aa', 'emu_player', '!')");
        check(sqlstate_of([&] { database.session().exec_script(migration_73->statements); }) == "23505",
              "(0) a username clash on the development account is a unique violation");
        db.q("delete from account.accounts where id = '00000000-0000-0000-0000-0000000000aa'");
        database.session().exec_script(migration_73->statements);
        check(db.count("select count(*) from account.accounts where id = $1::uuid and username = 'emu_player'", {dev_account}) == 1,
              "(0) the development account is back");
        apply_schema(database);   // 74 and whatever follows (test_character_ownership tests 74 itself)

        // ---- (a) registration in its three modes ----
        check(sqlstate_of([&] { db.reg("Closed1", "closed"); }) == "AR101", "(a) closed refuses with AR101");
        check(sqlstate_of([&] { db.reg("Closed1", "garbage"); }) == "AR101", "(a) an unknown default mode is closed");
        check(sqlstate_of([&] { db.reg("Closed1", ""); }) == "AR101", "(a) an empty default mode is closed");
        check(db.count("select count(*) from account.accounts where username <> 'emu_player'") == 0, "(a) a refusal creates nothing (the development account of migration 73 stays)");
        const auto alice = db.reg("Alice", "open");
        check(alice.size() == 36, "(a) open registers");
        check(db.count("select count(*) from account.accounts where id = $1::uuid and status = 'active'", {alice}) == 1, "(a) the new account is active");
        check(db.text("select account.registration_mode('open')") == "open" && db.text("select account.registration_mode(null)") == "closed",
              "(a) the effective mode is the default while the row says NULL, and closed without either");
        check(sqlstate_of([&] { db.reg("Bad Name", "open"); }) == "23514", "(a) the table's own name check refuses a bad name (23514)");

        // The row overrides the default: invite mode.
        db.q("select account.set_registration('invite', null, 'test')");
        check(db.text("select account.registration_mode('open')") == "invite", "(a) the row overrides the default");
        check(sqlstate_of([&] { db.reg("Invitee", "open"); }) == "AR102", "(a) invite mode without a code is AR102");
        check(sqlstate_of([&] { db.reg("Invitee", "open", hash_of(1)); }) == "AR102", "(a) an unknown code is AR102");
        db.q("select account.create_invites(array[$1::bytea, $2::bytea, $3::bytea], now() + interval '1 day', 1, 'test')",
             {hash_of(1), hash_of(2), hash_of(3)});
        db.q("select account.create_invites(array[$1::bytea], now() - interval '1 minute', 1, 'test')", {hash_of(9)});
        check(sqlstate_of([&] { db.reg("Invitee", "open", hash_of(9)); }) == "AR102", "(a) an expired code is AR102");
        db.reg("Invitee", "open", hash_of(1));
        check(sqlstate_of([&] { db.reg("Second", "open", hash_of(1)); }) == "AR102", "(a) a code used up is AR102");
        check(db.count("select uses from account.invites where code_hash = $1::bytea", {hash_of(1)}) == 1, "(a) the code was used once");
        // A name that is taken rolls the invite back with it.
        check(sqlstate_of([&] { db.reg("INVITEE", "open", hash_of(2)); }) == "23505", "(a) a taken name, whatever its case, is 23505");
        check(db.count("select uses from account.invites where code_hash = $1::bytea", {hash_of(2)}) == 0, "(a) a failed registration does not use the code");
        check(db.count("select account_count from account.registration") == 2, "(a) nor does it count against the cap");
        // Open mode ignores the code.
        db.q("select account.set_registration('open', null, 'test')");
        db.reg("Opener", "closed", hash_of(2));
        check(db.count("select uses from account.invites where code_hash = $1::bytea", {hash_of(2)}) == 0, "(a) open mode leaves a code alone");
        std::cout << "  [ok] (a) registration: closed, invite (used up, unknown, expired) and open, a taken name rolls everything back\n";

        // ---- (b) the cap ----
        db.q("select account.set_registration(NULL, 4, 'test')");  // Alice, Invitee, Opener: 3 of 4
        check(db.text("select account.registration_mode('open')") == "open" && db.count("select count(*) from account.registration where mode is null") == 1,
              "(b) a NULL mode falls back to the default again");
        db.reg("Capped4", "open");
        check(sqlstate_of([&] { db.reg("Capped5", "open"); }) == "AR103", "(b) the 5th account is AR103");
        check(db.count("select count(*) from account.accounts where username <> 'emu_player'") == 4 && db.count("select account_count from account.registration") == 4,
              "(b) the refusal changed nothing");
        db.q("select account.set_registration(NULL, NULL, 'test')");
        db.reg("Capped5", "open");
        check(sqlstate_of([&] { db.q("select account.set_registration('maybe', null, 'test')"); }) == "22023", "(b) an unknown mode is refused (22023)");
        check(sqlstate_of([&] { db.q("select account.set_registration(null, -1, 'test')"); }) == "22023", "(b) a negative cap is refused (22023)");
        check(sqlstate_of([&] { db.q("select account.create_invites(array[$1::bytea], now(), 0, 'test')", {hash_of(5)}); }) == "22023",
              "(b) an invite with no use is refused");
        std::cout << "  [ok] (b) the account cap and the operator's argument checks\n";

        // ---- (c) credentials, case-insensitive names ----
        const auto creds = db.q("select id, password_hash, status, username from account.credentials('aLiCe')");
        check(creds.rows() == 1 && creds.text(0, 0) == alice && creds.text(0, 1) == "pwhash-marker" && creds.text(0, 2) == "active" &&
                  creds.text(0, 3) == "Alice",
              "(c) credentials finds a name in any case and returns it as registered");
        check(db.q("select * from account.credentials('nobody')").empty(), "(c) an unknown name has none");
        std::cout << "  [ok] (c) credentials\n";

        // ---- (d) one launcher session per account, and the NOTIFY ----
        Listener listener(owned.url());
        check(db.open(alice, "launcher", 1, 10).empty(), "(d) the first launcher login revokes nothing");
        check(listener.take(std::chrono::milliseconds(100)).empty(), "(d) and announces nothing");
        const auto revoked = db.open(alice, "launcher", 2, 20);
        check(revoked.size() == 1 && revoked[0] == uuid_of(1), "(d) the second launcher login revokes the first");
        const auto notes = listener.take(std::chrono::seconds(2));
        check(notes.size() == 1 && notes[0] == uuid_of(1) + "," + alice, "(d) the commit announces '<session>,<account>' on arise_session");
        check(db.live(alice, "launcher") == 1 && db.reason(1) == "superseded", "(d) one live launcher session; the old one says why");
        check(!db.authenticate(1, 1010, "launcher") && db.authenticate(2, 1020, "launcher"), "(d) the revoked session's access token is dead, the new one's works");
        // Two logins at once end with exactly one live session.
        {
            std::atomic<int> failures{0};
            std::vector<std::thread> threads;
            for (int i = 0; i < 6; ++i)
                threads.emplace_back([&, i] {
                    try { db.open(alice, "launcher", 100 + i, 200 + i); } catch (const DatabaseError&) { ++failures; }
                });
            for (auto& thread : threads) thread.join();
            check(failures == 0 && db.live(alice, "launcher") == 1, "(d) six concurrent launcher logins leave exactly one live session");
        }
        // The stale expired session does not block the index.
        db.q("update account.sessions set expires_at = now() - interval '1 day' where revoked_at is null and kind = 'launcher'");
        db.open(alice, "launcher", 3, 30);
        check(db.live(alice, "launcher") == 1, "(d) an expired launcher session is revoked by the next login");
        check(sqlstate_of([&] { db.open(alice, "bogus", 4, 40); }) == "22023", "(d) an unknown kind is refused");
        check(sqlstate_of([&] {
                  db.q("select account.open_session('00000000-0000-0000-0000-00000000dead'::uuid, 'web', $1::uuid, $2::bytea, null, interval '15 minutes', interval '30 days', null, 'x')",
                       {uuid_of(5), hash_of(50)});
              }) == "AR105",
              "(d) an unknown account is AR105");
        std::cout << "  [ok] (d) a launcher login revokes the previous session and announces it\n";

        // ---- (e) web sessions: the newest five ----
        for (int i = 0; i < 5; ++i) check(db.open(alice, "web", 300 + i, 300 + i).empty(), "(e) five web sessions fit");
        check(db.live(alice, "web") == 5, "(e) five live web sessions");
        const auto trimmed = db.open(alice, "web", 305, 305);
        check(trimmed.size() == 1 && trimmed[0] == uuid_of(300) && db.live(alice, "web") == 5 && db.reason(300) == "trimmed",
              "(e) the 6th web login revokes the oldest and leaves five");
        check(db.live(alice, "launcher") == 1, "(e) a web login leaves the launcher session alone");
        check(db.authenticate(305, 305, "web") && !db.authenticate(305, 305, "launcher") && !db.authenticate(300, 300, "web"),
              "(e) the cookie secret is checked for web sessions only, and a trimmed one is dead");
        std::cout << "  [ok] (e) the 6th web login trims to five\n";

        // ---- (f) refresh: sixteen racing threads, one winner ----
        db.open(alice, "launcher", 7, 70);
        check(db.refresh(7, 70, 71) == "ok", "(f) a refresh with the current token is ok");
        check(db.authenticate(7, 1071, "launcher") && !db.authenticate(7, 1070, "launcher"), "(f) the new access token works, the old one is gone");
        {
            std::atomic<int> ok{0}, retry{0}, other{0};
            std::vector<std::thread> threads;
            for (int i = 0; i < 16; ++i)
                threads.emplace_back([&, i] {
                    const auto result = db.refresh(7, 71, 500 + i);
                    (result == "ok" ? ok : result == "retry" ? retry : other)++;
                });
            for (auto& thread : threads) thread.join();
            check(ok == 1 && retry == 15 && other == 0,
                  "(f) 16 threads with one token: exactly one ok, 15 retry (got " + std::to_string(ok) + "/" + std::to_string(retry) + "/" + std::to_string(other) + ")");
        }
        check(db.live(alice, "launcher") == 1, "(f) a retry revokes nothing");
        // The winner's token is the one the table holds now.
        int winner = -1;
        for (int i = 500; i < 516; ++i)
            if (db.count("select count(*) from account.sessions where id = $1::uuid and refresh_hash = $2::bytea", {uuid_of(7), hash_of(i)}) == 1) winner = i;
        check(winner >= 500, "(f) the stored token is one of the racers'");
        check(db.refresh(7, 71, 600) == "retry" && db.refresh(7, 99999, 601) == "invalid", "(f) the previous token is a retry, a stranger is invalid");
        // The same previous token after 30 seconds is a replay: the session is revoked.
        db.q("update account.sessions set rotated_at = now() - interval '31 seconds' where id = $1::uuid", {uuid_of(7)});
        check(db.refresh(7, 71, 602) == "reused", "(f) the previous token after 30 s is reused");
        check(db.live(alice, "launcher") == 0 && db.reason(7) == "refresh_reuse", "(f) and the session is revoked for it");
        check(db.refresh(7, winner, 603) == "invalid", "(f) nothing refreshes a revoked session");
        check(db.count("select count(*) from account.events where kind = 'refresh_reuse'") == 1, "(f) the reuse is an event");
        // Expiry and kind.
        db.open(alice, "launcher", 8, 80);
        db.q("update account.sessions set expires_at = now() - interval '1 second' where id = $1::uuid", {uuid_of(8)});
        check(db.refresh(8, 80, 81) == "invalid", "(f) an expired session cannot refresh");
        db.open(alice, "web", 9, 90);
        check(db.refresh(9, 90, 91) == "invalid", "(f) a web session has no refresh");
        std::cout << "  [ok] (f) refresh: one winner among 16, retry, reuse after 30 s revokes\n";

        // ---- (g) authenticate: access expiry, sliding ----
        db.open(alice, "launcher", 10, 100);
        check(db.authenticate(10, 1100, "launcher") && !db.authenticate(10, 100, "launcher"), "(g) the access hash is checked, not the refresh hash");
        db.q("update account.sessions set access_expires_at = now() - interval '1 second' where id = $1::uuid", {uuid_of(10)});
        check(!db.authenticate(10, 1100, "launcher"), "(g) an expired access token is refused");
        db.q("update account.sessions set last_used_at = now() - interval '2 hours', expires_at = now() + interval '1 day', access_expires_at = now() + interval '5 minutes' where id = $1::uuid", {uuid_of(10)});
        check(db.text("select o_slid from account.authenticate($1::uuid, $2::bytea, 'launcher', interval '30 days')", {uuid_of(10), hash_of(1100)}) == "t",
              "(g) a stale session authenticates and says it slid");
        check(db.text("select o_slid from account.authenticate($1::uuid, $2::bytea, 'launcher', interval '30 days')", {uuid_of(10), hash_of(1100)}) == "f",
              "(g) a second use within the hour does not");
        check(db.count("select (expires_at > now() + interval '29 days' and last_used_at > now() - interval '1 minute')::int from account.sessions where id = $1::uuid", {uuid_of(10)}) == 1,
              "(g) and slides its expiry and last use");
        const auto before = db.text("select last_used_at::text from account.sessions where id = $1::uuid", {uuid_of(10)});
        db.authenticate(10, 1100, "launcher");
        check(db.text("select last_used_at::text from account.sessions where id = $1::uuid", {uuid_of(10)}) == before, "(g) a use within the hour writes nothing");
        const auto overview = db.q("select username, session_id from account.overview($1::uuid)", {alice});
        check(overview.rows() >= 2 && overview.text(0, 0) == "Alice", "(g) overview names the account and its live sessions");
        std::cout << "  [ok] (g) authenticate\n";

        // ---- (h) suspension, ban, reinstatement ----
        const auto bob = db.reg("Bobby", "open");
        db.open(bob, "launcher", 20, 200);
        db.open(bob, "web", 21, 210);
        listener.take(std::chrono::milliseconds(300));  // whatever the earlier steps announced
        db.q("select account.set_status($1::uuid, 'suspended', now() + interval '1 hour', 'spam', 'admin')", {bob});
        auto announced = listener.take(std::chrono::seconds(2));
        std::sort(announced.begin(), announced.end());
        const std::string nil_session = "00000000-0000-0000-0000-000000000000";   // set_status's own announcement (migration 88): it names no session
        check(announced == std::vector<std::string>({nil_session + "," + bob, uuid_of(20) + "," + bob, uuid_of(21) + "," + bob}) &&
                  db.live(bob, "launcher") + db.live(bob, "web") == 0,
              "(h) a suspension revokes every session and announces each, and the account once more with the nil session");
        check(db.text("select account.status_of($1::uuid)", {bob}) == "suspended", "(h) account.status_of says the status");
        check(db.q("select account.status_of('00000000-0000-0000-0000-00000000dead')").null(0, 0), "(h) and NULL for an account that is not there");
        check(sqlstate_of([&] { db.open(bob, "launcher", 22, 220); }) == "AR104", "(h) a suspended account cannot log in (AR104)");
        check(!db.authenticate(20, 1200, "launcher"), "(h) and its tokens are dead");
        const auto info = db.q("select status, status_reason from account.credentials('bobby')");
        check(info.text(0, 0) == "suspended" && info.text(0, 1) == "spam", "(h) credentials carries the status and the reason");
        db.q("update account.accounts set status_until = now() - interval '1 second' where id = $1::uuid", {bob});
        db.open(bob, "launcher", 22, 220);
        check(db.text("select status from account.accounts where id = $1::uuid", {bob}) == "active" &&
                  db.count("select count(*) from account.events where account_id = $1::uuid and kind = 'unsuspended'", {bob}) == 1,
              "(h) a suspension whose end has passed is lifted by the next login");
        db.q("select account.set_status($1::uuid, 'banned', null, 'cheating', 'admin')", {bob});
        check(db.live(bob, "launcher") == 0 && sqlstate_of([&] { db.open(bob, "web", 23, 230); }) == "AR104", "(h) a ban revokes everything and refuses logins");
        db.q("update account.accounts set status_until = now() - interval '1 second' where id = $1::uuid", {bob});
        check(sqlstate_of([&] { db.open(bob, "web", 23, 230); }) == "AR104", "(h) a ban does not end by itself");
        db.q("select account.set_status($1::uuid, 'active', null, null, 'admin')", {bob});
        db.open(bob, "web", 23, 230);
        check(db.count("select count(*) from account.events where account_id = $1::uuid and kind in ('suspended','banned','reinstated') and actor = 'admin'", {bob}) == 3,
              "(h) suspended, banned and reinstated are events with the actor");
        check(sqlstate_of([&] { db.q("select account.set_status($1::uuid, 'gone', null, null, 'admin')", {bob}); }) == "22023", "(h) an unknown status is refused");
        check(sqlstate_of([&] { db.q("select account.set_status('00000000-0000-0000-0000-00000000dead', 'banned', null, null, 'admin')"); }) == "AR105",
              "(h) so is an unknown account (AR105)");
        // A ban with no live session still announces itself (migration 88): the watch kicks a player on a spent ticket.
        const auto quiet = db.reg("Quiet", "open");
        listener.take(std::chrono::milliseconds(300));
        db.q("select account.set_status($1::uuid, 'banned', null, 'cheating', 'admin')", {quiet});
        check(listener.take(std::chrono::seconds(2)) == std::vector<std::string>({nil_session + "," + quiet}), "(h) a ban with no session announces the account alone");
        db.q("select account.set_status($1::uuid, 'active', null, null, 'admin')", {quiet});
        check(listener.take(std::chrono::milliseconds(500)).empty(), "(h) a reinstatement announces nothing");
        std::cout << "  [ok] (h) suspension, its end, ban and reinstatement\n";

        // ---- (i) logout, sign out everywhere, password change ----
        const auto carol = db.reg("Carol", "open");
        db.open(carol, "launcher", 30, 300);
        for (int i = 0; i < 3; ++i) db.open(carol, "web", 31 + i, 310 + i);
        check(db.text("select account.revoke_session($1::uuid, 'logout')", {uuid_of(31)}) == "t" &&
                  db.text("select account.revoke_session($1::uuid, 'logout')", {uuid_of(31)}) == "f" && db.reason(31) == "logout",
              "(i) logout revokes once and says whether it did");
        db.q("select account.change_password($1::uuid, 'new-hash', $2::uuid)", {carol, uuid_of(32)});
        check(db.live(carol, "launcher") == 0 && db.live(carol, "web") == 1 && db.authenticate(32, 311, "web") && db.reason(30) == "password_changed",
              "(i) a password change revokes every other session and keeps the asking one");
        check(db.text("select password_hash from account.credentials('carol')") == "new-hash", "(i) and stores the new hash");
        check(db.text("select account.set_password_hash($1::uuid, 'rehashed', 'new-hash')", {carol}) == "t", "(i) a rehash of the current hash replaces it");
        check(db.text("select password_hash from account.credentials('carol')") == "rehashed" && db.live(carol, "web") == 1 &&
                  db.text("select account.set_password_hash($1::uuid, 'other', 'new-hash')", {carol}) == "f" &&
                  db.text("select password_hash from account.credentials('carol')") == "rehashed",
              "(i) a rehash changes the hash and nothing else");
        check(db.count("select account.revoke_all($1::uuid, null, 'everywhere')", {carol}) == 1 && db.live(carol, "web") == 0,
              "(i) revoke_all with no exception ends every session and counts them");
        check(sqlstate_of([&] { db.q("select account.change_password('00000000-0000-0000-0000-00000000dead', 'x', null)"); }) == "AR105", "(i) change_password of nobody is AR105");
        std::cout << "  [ok] (i) logout, revoke_all, change_password, set_password_hash\n";

        // ---- (j) no event holds a secret ----
        db.q("select account.login_failed(null, '198.51.100.9'::inet)");
        db.q("select account.login_failed($1::uuid, '198.51.100.9'::inet)", {alice});
        const auto events = db.q("select row_to_json(e)::text from account.events e");
        check(events.rows() > 20, "(j) the events exist");
        for (int i = 0; i < events.rows(); ++i) {
            const auto row = events.text(i, 0);
            for (const char* secret : {"SECRETMARK", "5345435245544d41524b", "pwhash-marker", "new-hash", "rehashed", "Bobby", "Carol"})
                check(row.find(secret) == std::string::npos, std::string("(j) an event holds '") + secret + "': " + row);
        }
        check(db.count("select count(*) from account.events where kind = 'login_failed' and account_id is null") == 1, "(j) a login for no account is an event without one");
        std::cout << "  [ok] (j) no event holds a token, a hash, a password or a name\n";

        // ---- (k) purge ----
        db.q("update account.sessions set created_at = now() - interval '31 days' where id = $1::uuid", {uuid_of(2)});
        db.q("update account.sessions set revoked_at = now() - interval '8 days' where id = $1::uuid", {uuid_of(1)});
        db.q("update account.sessions set revoked_at = now() - interval '6 days' where id = $1::uuid", {uuid_of(2)});
        db.q("update account.sessions set expires_at = now() - interval '8 days' where id = $1::uuid", {uuid_of(8)});
        const auto live_before = db.count("select count(*) from account.sessions where revoked_at is null and expires_at > now()");
        db.q("update account.events set at = now() - interval '31 days' where kind = 'registered' and account_id = $1::uuid", {alice});
        db.q("update account.events set at = now() - interval '400 days' where kind = 'registered' and account_id = $1::uuid", {carol});
        const auto purged = db.q("select sessions_deleted, ips_cleared, events_deleted from account.purge()");
        check(purged.integer(0, 0) >= 2, "(k) revoked and expired sessions older than 7 days go");
        check(db.count("select count(*) from account.sessions where id in ($1::uuid, $2::uuid)", {uuid_of(1), uuid_of(8)}) == 0 &&
                  db.count("select count(*) from account.sessions where id = $1::uuid", {uuid_of(2)}) == 1,
              "(k) a session revoked 6 days ago stays");
        check(purged.integer(0, 1) >= 2 && db.count("select count(*) from account.events where account_id = $1::uuid and kind = 'registered' and ip is null", {alice}) == 1,
              "(k) an event's ip is nulled after 30 days");
        check(db.count("select count(*) from account.sessions where id = $1::uuid and created_ip is null", {uuid_of(2)}) == 1 &&
                  db.count("select count(*) from account.sessions where created_ip is not null") > 0,
              "(k) a session's created_ip is nulled after 30 days, a recent one keeps it");
        check(purged.integer(0, 2) == 1 && db.count("select count(*) from account.events where account_id = $1::uuid and kind = 'registered'", {carol}) == 0,
              "(k) an event is deleted after 365 days");
        check(db.count("select count(*) from account.sessions where revoked_at is null and expires_at > now()") == live_before, "(k) a live session is never purged");
        check(db.count("select count(*) from account.events where kind = 'login' and ip is not null") > 0, "(k) recent ips stay");
        std::cout << "  [ok] (k) purge\n";

        // ---- (m) a password change that commits between a login's check and its session ----
        {
            const auto dave = db.reg("Dave", "open");
            const auto stale = db.text("select password_hash from account.accounts where id = $1::uuid", {dave});  // what the login verified
            db.q("select account.change_password($1::uuid, 'dave-new-hash', null)", {dave});                      // the change commits first
            const auto stale_open = [&](int session) {
                db.q("select account.open_session($1::uuid, 'launcher', $2::uuid, $3::bytea, $4::bytea, interval '15 minutes', interval '30 days', null, $5)",
                     {dave, uuid_of(session), hash_of(session), hash_of(session + 1000), stale});
            };
            check(sqlstate_of([&] { stale_open(40); }) == "AR106", "(m) a login that verified the old password gets AR106");
            check(db.count("select count(*) from account.sessions where account_id = $1::uuid", {dave}) == 0, "(m) and no session exists");
            check(db.text("select account.set_password_hash($1::uuid, 'rehash-of-old', $2)", {dave, stale}) == "f" &&
                      db.text("select password_hash from account.accounts where id = $1::uuid", {dave}) == "dave-new-hash",
                  "(m) a rehash of the old hash leaves the new password alone");
            db.q("select account.open_session($1::uuid, 'launcher', $2::uuid, $3::bytea, $4::bytea, interval '15 minutes', interval '30 days', null, 'dave-new-hash')",
                 {dave, uuid_of(41), hash_of(41), hash_of(1041)});
            check(db.live(dave, "launcher") == 1, "(m) the login that verified the new hash opens");
            // Interleaved on the row lock: the login's transaction holds it while the change waits, so the session it opened is revoked by the change.
            {
                auto login = database.session();
                login.exec("begin");
                login.exec("select account.open_session($1::uuid, 'launcher', $2::uuid, $3::bytea, $4::bytea, interval '15 minutes', interval '30 days', null, 'dave-new-hash')",
                           {dave, uuid_of(42), hash_of(42), hash_of(1042)});
                std::atomic<bool> changed{false};
                std::thread change([&] {
                    db.q("select account.change_password($1::uuid, 'dave-newer-hash', null)", {dave});
                    changed = true;
                });
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
                check(!changed, "(m) the change waits for the login's row lock");
                login.exec("commit");
                change.join();
                check(db.live(dave, "launcher") == 0 && db.reason(42) == "password_changed", "(m) and then revokes the session that login opened");
            }
            // A NUL in a text parameter is refused by the wrapper, not cut short.
            check(sqlstate_of([&] { db.q("select * from account.credentials($1)", {std::string("dave\0x", 6)}); }) == "22021", "(m) a NUL in a text parameter is refused (22021)");
            check(sqlstate_of([&] { db.reg(std::string("Nul\0Name", 8), "open"); }) == "22021", "(m) so is a NUL in a registered name");
            // invite_usable reads what register would take.
            db.q("select account.create_invites(array[$1::bytea], now() + interval '1 day', 1, 'test')", {hash_of(70)});
            db.q("select account.create_invites(array[$1::bytea], now() - interval '1 day', 1, 'test')", {hash_of(71)});
            check(db.text("select account.invite_usable($1::bytea)", {hash_of(70)}) == "t" && db.text("select account.invite_usable($1::bytea)", {hash_of(71)}) == "f" &&
                      db.text("select account.invite_usable($1::bytea)", {hash_of(72)}) == "f",
                  "(m) invite_usable: fresh yes, expired and unknown no");
        }
        std::cout << "  [ok] (m) a stale login is refused, a rehash cannot undo a password change, NUL is refused, invite_usable\n";

        // ---- (n) the game token (migration 73): issued with the access token, replaced by the next, ended with the session ----
        {
            const auto gina = db.reg("Gina_Gt", "open");
            db.open(gina, "launcher", 80, 80);  // refresh secret 80, access secret 1080
            const auto issue = [&](int session, int access, int game, const std::string& ttl = "12 hours") {
                return db.q("select o_account::text, o_username from account.issue_game_token($1::uuid, $2::bytea, $3::bytea, $4::interval)",
                            {uuid_of(session), hash_of(access), hash_of(game), ttl});
            };
            const auto resolve = [&](int session, int game) {
                return db.q("select o_account::text, o_username from account.resolve_game_token($1::uuid, $2::bytea)", {uuid_of(session), hash_of(game)});
            };
            check(issue(80, 1079, 5000).empty() && issue(80, 80, 5000).empty(), "(n) a wrong access hash, or the refresh hash, issues nothing");
            check(issue(99, 1080, 5000).empty(), "(n) an unknown session issues nothing");
            check(resolve(80, 5000).empty(), "(n) nothing resolves before a token was issued");
            const auto first = issue(80, 1080, 5000);
            check(first.rows() == 1 && first.text(0, 0) == gina && first.text(0, 1) == "Gina_Gt", "(n) the access token issues, and names the account");
            check(resolve(80, 5000).rows() == 1 && resolve(80, 5000).text(0, 0) == gina && resolve(80, 5000).text(0, 1) == "Gina_Gt", "(n) the game token resolves to the account");
            check(resolve(80, 5001).empty() && resolve(80, 1080).empty() && resolve(80, 80).empty() && resolve(81, 5000).empty(),
                  "(n) another hash, the access or refresh hash, or another session does not resolve");
            check(db.count("select count(*) from account.sessions where id = $1::uuid and game_hash = $2::bytea and game_expires_at > now() + interval '11 hours 59 minutes'",
                           {uuid_of(80), hash_of(5000)}) == 1, "(n) the hash is stored with its end");
            issue(80, 1080, 5002);
            check(resolve(80, 5002).rows() == 1 && resolve(80, 5000).empty(), "(n) a second issue replaces the first");
            db.q("update account.sessions set game_expires_at = now() - interval '1 second' where id = $1::uuid", {uuid_of(80)});
            check(resolve(80, 5002).empty(), "(n) an expired game token does not resolve");
            check(sqlstate_of([&] { issue(80, 1080, 5003, "0 seconds"); }) == "22023" && sqlstate_of([&] { issue(80, 1080, 5003, "8 days"); }) == "22023" &&
                      sqlstate_of([&] { db.q("select * from account.issue_game_token($1::uuid, $2::bytea, null, interval '1 hour')", {uuid_of(80), hash_of(1080)}); }) == "22023",
                  "(n) a lifetime of nothing or beyond 7 days, or no hash, is refused (22023)");
            check(sqlstate_of([&] { db.q("select * from account.issue_game_token($1::uuid, $2::bytea, '\\x00'::bytea, interval '1 hour')", {uuid_of(80), hash_of(1080)}); }) == "22023" &&
                      sqlstate_of([&] { db.q("select * from account.issue_game_token($1::uuid, $2::bytea, $3::bytea, interval '1 hour')", {uuid_of(80), hash_of(1080), hash_of(5003) + "00"}); }) == "22023" &&
                      sqlstate_of([&] { db.q("select * from account.issue_game_token($1::uuid, $2::bytea, $3::bytea, interval '1 hour')", {uuid_of(80), hash_of(1080), hash_of(5003).substr(0, 2 + 2 * 31)}); }) == "22023",
                  "(n) a game hash that is not exactly 32 bytes is refused (22023)");
            issue(80, 1080, 5004);
            check(resolve(80, 5004).rows() == 1, "(n) a new launch gives a live token again");
            db.q("select account.set_status($1::uuid, 'suspended', now() + interval '1 hour', 'test', 'admin')", {gina});
            check(resolve(80, 5004).empty() && issue(80, 1080, 5005).empty(), "(n) a suspended account neither resolves nor issues");
            db.q("select account.set_status($1::uuid, 'active', null, null, 'admin')", {gina});
            check(resolve(80, 5004).empty() && issue(80, 1080, 5005).empty(), "(n) a suspension revoked the session: lifting it brings neither back");
            // A fresh login: the session replaces the revoked one; its token dies with a revoke_all.
            db.open(gina, "launcher", 81, 81);
            issue(81, 1081, 5006);
            check(resolve(81, 5006).rows() == 1, "(n) a new session, a new token");
            db.q("select account.revoke_all($1::uuid, null, 'test')", {gina});
            check(resolve(81, 5006).empty() && issue(81, 1081, 5007).empty(), "(n) a revoked session: no resolve, no issue");
            // The web session has no access hash: it cannot issue.
            db.open(gina, "web", 82, 82);
            check(issue(82, 82, 5008).empty() && issue(82, 1082, 5008).empty(), "(n) a website session cannot issue a game token");
            // Each clause on its own, not only through revoked_at: an account of its own, a fresh launcher session per case.
            {
                const auto hank = db.reg("Hank_Gt", "open");
                int session = 600;
                const auto launch = [&] {
                    ++session;
                    db.open(hank, "launcher", session, session);   // access secret session + 1000; replaces the previous session
                    issue(session, session + 1000, 5100 + session);
                    check(resolve(session, 5100 + session).rows() == 1, "(n) a fresh launch resolves");
                };
                launch();
                db.q("update account.sessions set access_expires_at = now() - interval '1 second' where id = $1::uuid", {uuid_of(session)});
                check(issue(session, session + 1000, 5900).empty() && resolve(session, 5100 + session).rows() == 1,
                      "(n) an expired access token cannot issue; the game token it issued still resolves");
                launch();
                db.q("update account.sessions set expires_at = now() - interval '1 second' where id = $1::uuid", {uuid_of(session)});
                check(issue(session, session + 1000, 5900).empty() && resolve(session, 5100 + session).empty(),
                      "(n) an expired session neither issues nor resolves");
                launch();
                db.q("update account.accounts set status = 'suspended' where id = $1::uuid", {hank});
                check(db.count("select count(*) from account.sessions where id = $1::uuid and revoked_at is null", {uuid_of(session)}) == 1,
                      "(n) a direct status update leaves the session unrevoked");
                check(issue(session, session + 1000, 5900).empty() && resolve(session, 5100 + session).empty(),
                      "(n) a suspended account (status alone) neither issues nor resolves");
                db.q("update account.accounts set status = 'active' where id = $1::uuid", {hank});
                check(issue(session, session + 1000, 5901).rows() == 1 && resolve(session, 5901).rows() == 1,
                      "(n) active again: the live session issues and resolves");
            }
            // The development account exists, can never log in, and owns the characters that predate owners (test_character_ownership tests migration 74).
            check(db.text("select password_hash from account.accounts where id = '00000000-0000-0000-0000-000000000001'") == "!" && db.count("select count(*) from account.credentials('emu_player')") == 1,
                  "(n) the development account holds the hash '!'");
            check(db.count("select count(*) from player.characters where account_id is null") == 0,
                  "(n) no character is without an owner (migration 74: NOT NULL; the rows that predate owners are the development account's)");
        }
        std::cout << "  [ok] (n) the game token: issue, resolve, replace, expiry, suspension, revocation, web sessions; the development account\n";

        // ---- (l) every account function refuses PUBLIC ----
        check(db.count("select count(*) from pg_proc p join pg_namespace n on n.oid = p.pronamespace,"
                       " aclexplode(coalesce(p.proacl, acldefault('f', p.proowner))) a"
                       " where n.nspname = 'account' and a.grantee = 0") == 0,
              "(l) no account function is executable by PUBLIC");
    } catch (const std::exception& error) {
        std::cerr << "test_account_functions: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_account_functions: ok\n";
    return 0;
}
