// The device ban of migration 114 (docs/accounts.md "Devices (migration 114)", docs/anticheat.md entry 20), called as SQL:
// account.note_device (a sighting upserts; an account first seen on a banned device, or on one a BANNED account used, is HELD, once),
// account.mod_device_ban / mod_device_unban (the moderator's call), the check constraints of account.devices and account.device_bans, the devices
// the administrator's account view shows (never a hash), and the 180-day purge; and the pairing of migration 115 (account.note_launch_machine puts the
// launcher's machine hash on a session, note_device pairs the client's UE id with it, a pair whose half has another partner is flagged). The C++ side that calls them is tested in test_auth_api
// (the X-Arise-Machine header, the devices route) and test_session_watch (the queue).
//
// Needs the operator's database: set AOC_DATABASE_URL to run it (skipped without it). It works in a database of its own
// (aoc::test::OwnDatabase, pg_test_schema.h). Every check throws, so a failed one still drops the database.
#include "tests/pg_test_schema.h"
#include "storage/postgres/schema.h"

#include <libpq-fe.h>

#include <algorithm>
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

// A 32-byte device hash as the bytea text a parameter takes. `fill` is one byte repeated, `n` the last byte: unique per device, and a pattern the
// admin view can be searched for (it must not contain it).
std::string hash_of(int fill, int n = 0) {
    std::ostringstream out;
    out << "\\x" << std::hex << std::setfill('0');
    for (int i = 0; i < 31; ++i) out << std::setw(2) << fill;
    out << std::setw(2) << n;
    return out.str();
}

constexpr const char* kUe = "ue_machine_id";
constexpr const char* kWin = "win_machine_guid";

// A connection of its own that LISTENs on arise_session, as test_account_functions has it: to see what a commit announces.
class Listener {
public:
    explicit Listener(const std::string& url) : conn_(PQconnectdb(url.c_str()), &PQfinish) {
        if (PQstatus(conn_.get()) != CONNECTION_OK) throw std::runtime_error("the listener cannot connect");
        PQclear(PQexec(conn_.get(), "listen arise_session"));
    }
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

struct Db {
    Database& database;
    Result q(const std::string& sql, const Parameters& parameters = {}) { return database.session().exec(sql, parameters); }
    int64_t count(const std::string& sql, const Parameters& parameters = {}) { return q(sql, parameters).integer(0, 0); }
    std::string text(const std::string& sql, const Parameters& parameters = {}) { return q(sql, parameters).text(0, 0); }

    std::string reg(const std::string& name) {
        return text("select account.register($1, 'pwhash-marker', null::bytea, '203.0.113.7'::inet, 'open')", {name});
    }
    std::string note(const std::string& account, const char* kind, const std::string& hash) {
        return text("select account.note_device($1::uuid, $2, $3::bytea)", {account, kind, hash});
    }
    std::string status(const std::string& account) { return text("select status from account.accounts where id = $1::uuid", {account}); }
    void set_status(const std::string& account, const char* status) {
        q("select account.set_status($1::uuid, $2, null, 'test', 'test')", {account, status});
    }
    void ban_device(const char* kind, const std::string& hash, const char* until = nullptr) {
        q("insert into account.device_bans (kind, hash, reason, actor, until) values ($1, $2::bytea, 'test', 'test', $3::timestamptz)",
          {kind, hash, until ? Parameter{until} : Parameter{}});
    }
    // A launcher session with a game token that is still live (game_expires_at), noting `win` as its machine through the function; `kind` 'web' lets a
    // second live one exist beside it (the unique index is for launcher sessions). `win` empty: no machine noted.
    std::string session(const std::string& account, const std::string& win, const char* kind = "launcher", const char* game_ends = "12 hours") {
        const auto id = text("insert into account.sessions (id, account_id, kind, expires_at, game_expires_at) "
                             "values (gen_random_uuid(), $1::uuid, $2, now() + interval '1 day', now() + $3::interval) returning id::text",
                             {account, kind, game_ends});
        if (!win.empty()) q("select account.note_launch_machine($1::uuid, $2::bytea)", {id, win});
        return id;
    }
    int64_t pairs_of(const std::string& account) { return count("select count(*) from account.device_pairs where account_id = $1::uuid", {account}); }
    int64_t suspects_of(const std::string& account) { return count("select count(*) from account.device_pairs where account_id = $1::uuid and suspect", {account}); }
    int64_t pair_events(const std::string& account) { return count("select count(*) from account.events where account_id = $1::uuid and kind = 'device_pair_suspect'", {account}); }
    int64_t devices_of(const std::string& account) { return count("select count(*) from account.devices where account_id = $1::uuid", {account}); }
};

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_device_bans: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_device_bans");
        Database database(owned.url());
        apply_schema(database);
        Db db{database};
        const std::string held_reason_part = "held for review";

        // ---- a sighting upserts ----
        {
            const auto ann = db.reg("Ann");
            const auto h = hash_of(0x11);
            check(db.note(ann, kUe, h) == "ok", "(sighting) a first sighting on a clean device is ok");
            check(db.devices_of(ann) == 1 && db.status(ann) == "active", "(sighting) one row, the account stays active");
            db.q("update account.devices set first_seen = now() - interval '3 days', last_seen = now() - interval '2 hours' where account_id = $1::uuid", {ann});
            const auto first_seen = db.text("select first_seen::text from account.devices where account_id = $1::uuid", {ann});
            check(db.note(ann, kUe, h) == "ok", "(sighting) a second sighting is ok");
            check(db.devices_of(ann) == 1, "(sighting) and no second row");
            check(db.text("select first_seen::text from account.devices where account_id = $1::uuid", {ann}) == first_seen, "(sighting) first_seen is kept");
            check(db.count("select count(*) from account.devices where account_id = $1::uuid and last_seen > now() - interval '1 minute'", {ann}) == 1,
                  "(sighting) last_seen moves to now");
            // last_seen moves at most once an hour.
            db.q("update account.devices set last_seen = now() - interval '30 minutes' where account_id = $1::uuid", {ann});
            db.note(ann, kUe, h);
            check(db.count("select count(*) from account.devices where account_id = $1::uuid and last_seen < now() - interval '29 minutes'", {ann}) == 1,
                  "(sighting) a sighting within the hour does not write");
            // The same hash under the other kind is another device.
            db.note(ann, kWin, h);
            check(db.devices_of(ann) == 2, "(sighting) the kind is part of the key");
            std::cout << "  [ok] a sighting upserts: first_seen kept, last_seen moves once an hour\n";
        }

        // ---- a new account on a banned device is held ----
        {
            const auto h = hash_of(0x22);
            db.ban_device(kUe, h);
            const auto cy = db.reg("Cyd");
            Listener listener(owned.url());
            check(db.note(cy, kUe, h) == "held", "(held) a first sighting on a banned device is held");
            check(db.status(cy) == "suspended", "(held) the account is suspended");
            check(db.text("select coalesce(status_until::text, 'none') from account.accounts where id = $1::uuid", {cy}) == "none", "(held) without an end");
            check(db.text("select status_reason from account.accounts where id = $1::uuid", {cy}).find(held_reason_part) != std::string::npos &&
                      db.text("select status_reason from account.accounts where id = $1::uuid", {cy}).find("support") != std::string::npos,
                  "(held) the reason names the review and the support team");
            check(db.count("select count(*) from account.events where account_id = $1::uuid and kind = 'suspended' and actor = 'device'", {cy}) == 1, "(held) an event says so");
            check(db.devices_of(cy) == 1, "(held) the sighting itself is kept");
            // set_status announces on arise_session: the game server's watch drops the connection through it.
            const auto notes = listener.take(std::chrono::milliseconds(1500));
            check(std::find(notes.begin(), notes.end(), "00000000-0000-0000-0000-000000000000," + cy) != notes.end(), "(held) the hold is announced on arise_session");

            // Released (active again): the same device does not hold it a second time.
            db.set_status(cy, "active");
            check(db.note(cy, kUe, h) == "ok" && db.status(cy) == "active", "(released) the same sighting right after the release holds nothing");
            db.q("update account.devices set last_seen = now() - interval '2 hours' where account_id = $1::uuid", {cy});
            check(db.note(cy, kUe, h) == "ok" && db.status(cy) == "active", "(released) nor an hour later, when last_seen moves");
            // A device it was never seen on does hold it, while the ban stands.
            const auto other = hash_of(0x23);
            db.ban_device(kWin, other);
            check(db.note(cy, kWin, other) == "held", "(released) another banned device is a new first sighting");
            db.set_status(cy, "active");

            // An ok sighting announces nothing.
            const auto quiet = db.reg("Quiet");
            Listener silent(owned.url());
            check(db.note(quiet, kUe, hash_of(0x24)) == "ok", "(notify) a clean sighting is ok");
            check(silent.take(std::chrono::milliseconds(400)).empty(), "(notify) and announces nothing");
            std::cout << "  [ok] a banned device holds a new account once, announced; a released account is not held again\n";
        }

        // ---- a device seen by a banned or suspended account ----
        {
            const auto h = hash_of(0x33);
            const auto bad = db.reg("Bad");
            db.note(bad, kUe, h);
            const auto dee = db.reg("Dee");
            check(db.note(dee, kUe, h) == "ok", "(shared) a device only an active account used holds nothing");
            const auto early = db.reg("Early");
            db.note(early, kUe, h);
            db.set_status(bad, "banned");
            const auto fay = db.reg("Fay");
            check(db.note(fay, kUe, h) == "held" && db.status(fay) == "suspended", "(shared) a device a banned account used holds the next one");
            check(db.status(dee) == "active" && db.status(early) == "active", "(shared) the sightings before the ban held nobody");

            const auto g = hash_of(0x34);
            const auto sus = db.reg("Sus");
            db.note(sus, kUe, g);
            db.q("select account.set_status($1::uuid, 'suspended', now() + interval '1 day', 'test', 'test')", {sus});
            const auto gil = db.reg("Gil");
            check(db.note(gil, kUe, g) == "ok" && db.status(gil) == "active", "(shared) a device a suspended account used holds nothing: no family-PC spread");
            // A held account is suspended without an end: its other device holds the next account (migration 195; a ring's held accounts had a second PC).
            const auto h35 = hash_of(0x35);
            db.ban_device(kUe, h35);
            const auto hold = db.reg("Hold");
            check(db.note(hold, kUe, h35) == "held", "(shared) a banned device holds");
            const auto hal = db.reg("Hal");
            const auto h36 = hash_of(0x36);
            db.note(hold, kUe, h36);
            check(db.note(hal, kUe, h36) == "held" && db.status(hal) == "suspended", "(shared) a held account's other device holds the next one");
            const auto reason = db.text("select status_reason from account.accounts where id = $1::uuid", {hal});
            check(reason.find("device") == std::string::npos && reason.find("banned") == std::string::npos && reason.find("support") != std::string::npos,
                  "(shared) the reason names the support team and no signal: " + reason);
            std::cout << "  [ok] a device seen by a banned or held account holds a new account; one seen by a suspended account does not\n";
        }

        // ---- an expired ban holds nothing; staff and non-active accounts are not held ----
        {
            const auto old = hash_of(0x44);
            db.ban_device(kUe, old, "2000-01-01T00:00:00Z");
            const auto gus = db.reg("Gus");
            check(db.note(gus, kUe, old) == "ok" && db.status(gus) == "active", "(expired) a ban whose until is past holds nothing");
            const auto future = hash_of(0x45);
            db.ban_device(kUe, future, "2099-01-01T00:00:00Z");
            const auto ida = db.reg("Ida");
            check(db.note(ida, kUe, future) == "held", "(expired) a ban whose until is ahead still holds");

            // A suspension that has run out counts as active: the sign-in notes the device before it reactivates the account.
            const auto h4 = hash_of(0x47);
            db.ban_device(kUe, h4);
            const auto lapsed = db.reg("Lapsed");
            db.q("select account.set_status($1::uuid, 'suspended', now() + interval '1 day', 'test', 'test')", {lapsed});
            db.q("update account.accounts set status_until = now() - interval '1 second' where id = $1::uuid", {lapsed});
            check(db.note(lapsed, kUe, h4) == "held" && db.status(lapsed) == "suspended" &&
                      db.count("select count(*) from account.accounts where id = $1::uuid and status_until is null", {lapsed}) == 1,
                  "(lapsed) a suspension that has ended does not escape the hold, and the hold has no end");

            const auto h = hash_of(0x46);
            db.ban_device(kUe, h);
            const auto keeper = db.reg("Keeper");
            db.q("update account.accounts set is_moderator = true where id = $1::uuid", {keeper});
            check(db.note(keeper, kUe, h) == "ok" && db.status(keeper) == "active", "(staff) a moderator is never held");
            const auto banned = db.reg("Banned");
            db.set_status(banned, "banned");
            check(db.note(banned, kUe, h) == "ok" && db.status(banned) == "banned", "(staff) a banned account stays banned, not turned into a suspension");
            std::cout << "  [ok] an expired ban holds nothing, a running one does; staff and banned accounts keep their status\n";
        }

        // ---- the moderator's ban ----
        const auto mod = db.reg("Mod");
        db.q("update account.accounts set is_moderator = true where id = $1::uuid", {mod});
        const auto root = db.reg("Root");
        db.q("update account.accounts set is_admin = true where id = $1::uuid", {root});
        const auto ban = [&](const std::string& caller, const std::string& name, const std::string& reason, const Parameter& until) {
            return db.q("select x->>'result', (x->>'devices')::int, (x->>'held')::int from (select account.mod_device_ban($1::uuid, $2, $3, $4::timestamptz) as x) t",
                        {caller, name, reason, until});
        };
        const auto unban = [&](const std::string& caller, const std::string& name) {
            return db.q("select x->>'result', (x->>'devices')::int from (select account.mod_device_unban($1::uuid, $2) as x) t", {caller, name});
        };
        {
            const auto h6 = hash_of(0x66), h7 = hash_of(0x67);
            const auto tom = db.reg("Tom"), uma = db.reg("Uma"), vic = db.reg("Vic"), ned = db.reg("Ned"), lone = db.reg("Lone"), admin_on_it = db.reg("AdminOnIt");
            db.q("update account.accounts set is_admin = true where id = $1::uuid", {admin_on_it});
            db.note(tom, kUe, h6);
            db.note(tom, kWin, h7);
            db.note(uma, kUe, h6);
            db.note(vic, kWin, h7);
            db.note(ned, kUe, h6);
            db.set_status(ned, "suspended");   // already out: not counted as held
            db.note(admin_on_it, kUe, h6);
            db.note(lone, kUe, hash_of(0x68));   // another device of nobody's: untouched

            // Refusals first: a player, a suspended moderator.
            check(sqlstate_of([&] { ban(uma, "Tom", "", Parameter{}); }) == "42501", "(ban) a player may not ban devices");
            check(sqlstate_of([&] { unban(uma, "Tom"); }) == "42501", "(unban) a player may not unban devices");
            const auto nina = db.reg("Nina");
            db.q("update account.accounts set is_moderator = true where id = $1::uuid", {nina});
            db.set_status(nina, "suspended");
            check(sqlstate_of([&] { ban(nina, "Tom", "", Parameter{}); }) == "42501", "(ban) a suspended moderator may not");
            check(db.status(tom) == "active" && db.count("select count(*) from account.device_bans where actor like 'mod:%'") == 0, "(ban) the refusals changed nothing");

            const auto result = ban(mod, "tOm", "cheating", Parameter{});
            check(result.text(0, 0) == "ok" && result.integer(0, 1) == 2 && result.integer(0, 2) == 2,
                  "(ban) the counts: ok, 2 devices, 2 held: " + result.text(0, 0) + " " + std::to_string(result.integer(0, 1)) + " " + std::to_string(result.integer(0, 2)));
            check(db.status(tom) == "banned", "(ban) the named account is banned (no until: permanent)");
            check(db.status(uma) == "suspended" && db.status(vic) == "suspended", "(ban) the accounts sharing its devices are held");
            check(db.text("select coalesce(status_until::text, 'none') from account.accounts where id = $1::uuid", {uma}) == "none" &&
                      db.text("select status_reason from account.accounts where id = $1::uuid", {uma}).find(held_reason_part) != std::string::npos,
                  "(ban) held without an end, with the review reason");
            check(db.status(ned) == "suspended" && db.count("select count(*) from account.events where account_id = $1::uuid and actor = 'mod:Mod'", {ned}) == 0, "(ban) an account that was already suspended is not counted again");
            check(db.status(admin_on_it) == "active", "(ban) an administrator on the device is not held");
            check(db.status(lone) == "active", "(ban) an account on another device is untouched");
            const auto bans = db.q("select kind, reason, actor, until is null from account.device_bans where hash in ($1::bytea, $2::bytea) order by kind", {h6, h7});
            check(bans.rows() == 2 && bans.text(0, 0) == kUe && bans.text(1, 0) == kWin && bans.text(0, 1) == "cheating" && bans.text(0, 2) == "mod:Mod" && bans.boolean(0, 3),
                  "(ban) both devices banned with the reason, the moderator and no end");
            check(db.count("select count(*) from account.events where account_id = $1::uuid and kind = 'banned' and actor = 'mod:Mod'", {tom}) == 1, "(ban) an event names the moderator");

            // A fresh account on the banned device is held at once (the device ban in note_device).
            const auto newcomer = db.reg("Newcomer");
            check(db.note(newcomer, kUe, h6) == "held", "(ban) and a newcomer on the device is held");

            // Unban: the bans go, nobody is reinstated.
            const auto lifted = unban(mod, "TOM");
            check(lifted.text(0, 0) == "ok" && lifted.integer(0, 1) == 2, "(unban) ok, 2 devices");
            check(db.count("select count(*) from account.device_bans where hash in ($1::bytea, $2::bytea)", {h6, h7}) == 0, "(unban) the device bans are gone");
            check(db.status(tom) == "banned" && db.status(uma) == "suspended" && db.status(vic) == "suspended" && db.status(newcomer) == "suspended",
                  "(unban) nobody is reinstated");
            check(db.count("select count(*) from account.events where account_id = $1::uuid and kind = 'device_unban' and actor = 'mod:Mod' and detail = '2'", {tom}) == 1,
                  "(unban) an event names the moderator and the count");
            check(unban(mod, "Tom").integer(0, 1) == 0, "(unban) a second unban removes nothing");

            // none / protected
            const auto none = ban(mod, "nobody-here", "", Parameter{});
            check(none.text(0, 0) == "none" && none.integer(0, 1) == 0 && none.integer(0, 2) == 0, "(ban) no such account: none");
            check(unban(mod, "nobody-here").text(0, 0) == "none", "(unban) no such account: none");
            check(ban(mod, "Root", "", Parameter{}).text(0, 0) == "protected" && ban(mod, "Mod", "", Parameter{}).text(0, 0) == "protected" &&
                      ban(mod, "Keeper", "", Parameter{}).text(0, 0) == "protected",
                  "(ban) an administrator, oneself and another moderator are protected");
            check(db.status(root) == "active" && db.status(mod) == "active", "(ban) and stay as they were");
            check(ban(root, "Lone", "", Parameter{}).text(0, 0) == "ok", "(ban) an administrator may ban devices too");

            // An end: the account and the device bans end then; an empty reason gets the default one; no devices is a count of 0.
            const auto tim = db.reg("Tim");
            db.note(tim, kUe, hash_of(0x69));
            const auto timed = ban(mod, "Tim", "  ", Parameter{"2099-01-01T00:00:00Z"});
            check(timed.text(0, 0) == "ok" && timed.integer(0, 1) == 1, "(ban) a timed ban: ok, 1 device");
            check(db.status(tim) == "suspended" && db.count("select count(*) from account.accounts where id = $1::uuid and status_until > now()", {tim}) == 1,
                  "(ban) with an until the account is suspended to then");
            check(db.count("select count(*) from account.device_bans where reason = 'device ban' and until > now()") == 1, "(ban) the device ban ends then too, with the default reason");
            // A second ban never shortens the first: an earlier end leaves the later one, a permanent one makes it permanent.
            ban(mod, "Tim", "again", Parameter{"2050-01-01T00:00:00Z"});
            check(db.count("select count(*) from account.device_bans where hash = $1::bytea and until >= '2099-01-01T00:00:00Z'::timestamptz", {hash_of(0x69)}) == 1,
                  "(ban) a second, shorter ban leaves the later end");
            ban(mod, "Tim", "forever", Parameter{});
            check(db.count("select count(*) from account.device_bans where hash = $1::bytea and until is null", {hash_of(0x69)}) == 1, "(ban) a permanent one makes it permanent");
            const auto zed = db.reg("Zed");
            const auto none_seen = ban(mod, "Zed", "no devices", Parameter{});
            check(none_seen.text(0, 0) == "ok" && none_seen.integer(0, 1) == 0 && none_seen.integer(0, 2) == 0 && db.status(zed) == "banned",
                  "(ban) an account seen on no device is still banned, with counts of 0");
            std::cout << "  [ok] mod_device_ban / mod_device_unban: counts, the account banned, sharers held, nobody reinstated, refusals\n";
        }

        // ---- a GM's ban follows the machine too (migration 154) ----
        {
            const auto h = hash_of(0x6a);
            const auto gma = db.reg("GmAcct"), cheat = db.reg("Cheat"), alt = db.reg("CheatAlt");
            const auto character = [&](const std::string& id, const std::string& account, bool gm) {
                db.q("insert into player.characters (id, name, account_id, game_master) values ($1, $1, $2, $3::boolean)", {id, account, gm ? "true" : "false"});
            };
            character("gm_char", gma, true);
            character("cheat_char", cheat, false);
            db.note(cheat, kUe, h);
            db.note(alt, kUe, h);   // seen before the ban: note_device alone never holds it again
            const auto gm = [&](const char* status) {
                return db.text("select account.gm_moderate_character('gm_char', 'cheat_char', $1, 0, 'speed hack')", {status});
            };
            db.note(gma, kUe, h);   // the GM's own account seen on the same PC (a test alt): never held
            check(gm("banned") == "ok" && db.status(cheat) == "banned", "(gm) the GM bans the account");
            check(db.status(gma) == "active", "(gm) the GM's own account on the device is not held");
            check(db.count("select count(*) from account.device_bans where hash = $1::bytea and actor = 'gm:gm_char' and until is null", {h}) == 1,
                  "(gm) and its device, permanently, naming the GM");
            check(db.status(alt) == "suspended" && db.text("select status_reason from account.accounts where id = $1::uuid", {alt}).find(held_reason_part) != std::string::npos,
                  "(gm) the alt already on the device is held");
            // Releasing the held alt lifts nothing: the device's ban is its banned sharer's.
            character("alt_char", alt, false);
            check(db.text("select account.gm_moderate_character('gm_char', 'alt_char', 'active', 0, 'released')", {}) == "ok" && db.status(alt) == "active",
                  "(gm) the GM releases the held alt");
            check(db.count("select count(*) from account.device_bans where hash = $1::bytea", {h}) == 1, "(gm) and the device stays banned");
            check(gm("active") == "ok" && db.status(cheat) == "active", "(gm) the GM's unban");
            check(db.count("select count(*) from account.device_bans where hash = $1::bytea", {h}) == 0 &&
                      db.count("select count(*) from account.events where account_id = $1::uuid and kind = 'device_unban' and actor = 'gm:gm_char'", {cheat}) == 1,
                  "(gm) lifts the device ban, with an event");
            check(db.status(alt) == "active" && db.status(gma) == "active", "(gm) and touches nobody else");
            db.set_status(cheat, "active");
            check(db.text("select account.gm_moderate_character('gm_char', 'cheat_char', 'suspended', 60, 'cool down')", {}) == "ok" &&
                      db.count("select count(*) from account.device_bans where hash = $1::bytea", {h}) == 0,
                  "(gm) a suspension bans no device");
            std::cout << "  [ok] a GM's ban bans the devices and holds the alt on them; the GM's unban lifts them; a suspension does not\n";
        }

        // ---- the check constraints ----
        {
            const auto cat = db.reg("Cat");
            const auto short_hash = std::string("\\x") + std::string(62, 'a');   // 31 bytes
            const auto long_hash = std::string("\\x") + std::string(66, 'a');    // 33 bytes
            for (const auto& bad : {short_hash, long_hash}) {
                check(sqlstate_of([&] { db.q("insert into account.devices (account_id, kind, hash) values ($1::uuid, 'ue_machine_id', $2::bytea)", {cat, bad}); }) == "23514",
                      "(constraint) a hash that is not 32 bytes is refused by account.devices");
                check(sqlstate_of([&] { db.q("insert into account.device_bans (kind, hash, reason, actor) values ('ue_machine_id', $1::bytea, 'x', 'x')", {bad}); }) == "23514",
                      "(constraint) and by account.device_bans");
                check(sqlstate_of([&] { db.note(cat, kUe, bad); }) == "22023", "(constraint) note_device refuses it with its own error");
            }
            check(sqlstate_of([&] { db.q("insert into account.devices (account_id, kind, hash) values ($1::uuid, 'imei', $2::bytea)", {cat, hash_of(0x77)}); }) == "23514",
                  "(constraint) an unknown kind is refused");
            check(sqlstate_of([&] { db.note(cat, "imei", hash_of(0x77)); }) == "22023", "(constraint) note_device refuses an unknown kind");
            check(db.devices_of(cat) == 0, "(constraint) nothing was written");
            std::cout << "  [ok] a hash of 31 or 33 bytes and an unknown kind are refused\n";
        }

        // ---- the administrator's view: devices, never a hash ----
        {
            const auto h8 = hash_of(0x5a, 1), h9 = hash_of(0x5a, 2);
            const auto pat = db.reg("Pat"), quin = db.reg("Quin");
            db.note(pat, kUe, h8);
            db.note(pat, kWin, h9);
            db.note(quin, kUe, h8);
            db.ban_device(kUe, h8);
            const auto devices = db.q("select e->>'kind', (e->>'banned')::boolean, (e->'shared')::text, e ? 'first_seen' and e ? 'last_seen' "
                                      "from jsonb_array_elements(account.admin_account_detail($1::uuid, 'pat')->'devices') e order by e->>'kind'", {root});
            check(devices.rows() == 2, "(view) one entry per device");
            check(devices.text(0, 0) == kUe && devices.boolean(0, 1) && devices.text(0, 2) == R"([{"status": "active", "username": "Quin"}])" && devices.boolean(0, 3),
                  "(view) the banned one names Quin: " + devices.text(0, 2));
            check(devices.text(1, 0) == kWin && !devices.boolean(1, 1) && devices.text(1, 2) == "[]", "(view) the other is not banned and shared with nobody");
            const auto whole = db.text("select account.admin_account_detail($1::uuid, 'pat')::text || account.admin_accounts($1::uuid, '')::text", {root});
            check(whole.find("5a5a5a") == std::string::npos && whole.find("\"hash\"") == std::string::npos && whole.find("\\x") == std::string::npos, "(view) no hash reaches the page");
            // An expired ban is not shown as a ban.
            db.q("update account.device_bans set until = now() - interval '1 day' where hash = $1::bytea", {h8});
            check(!db.q("select (e->>'banned')::boolean from jsonb_array_elements(account.admin_account_detail($1::uuid, 'pat')->'devices') e where e->>'kind' = 'ue_machine_id'", {root}).boolean(0, 0),
                  "(view) an expired ban is not banned");
            // The list counts the other accounts on a device.
            const auto shared = [&](const std::string& name) {
                return db.q("select (e->>'shared_device')::bigint from jsonb_array_elements(account.admin_accounts($1::uuid, '')) e where e->>'username' = $2", {root, name}).integer(0, 0);
            };
            check(shared("Pat") == 1 && shared("Quin") == 1 && shared("Cat") == 0, "(view) shared_device counts the other accounts on a device");
            // Administrators only.
            const auto pla = db.reg("Pla");
            check(!sqlstate_of([&] { db.q("select account.admin_account_detail($1::uuid, 'pat')", {pla}); }).empty(), "(view) a player cannot read the view");
            std::cout << "  [ok] admin_account_detail shows devices (kind, times, banned, shared), no hash\n";
        }

        // ---- the launcher's machine meets the client's (migration 115) ----
        {
            const auto w1 = hash_of(0xa1), w2 = hash_of(0xa2), w3 = hash_of(0xa3);
            const auto u1 = hash_of(0xb1), u2 = hash_of(0xb2), u3 = hash_of(0xb3);

            // note_launch_machine stores the hash on a live session only, and refuses a hash that is not 32 bytes.
            const auto ann = db.reg("PairAnn");
            const auto s1 = db.session(ann, w1);
            check(db.count("select count(*) from account.sessions where id = $1::uuid and machine_hash = $2::bytea", {s1, w1}) == 1, "(pair) the session carries the machine hash");
            check(sqlstate_of([&] { db.q("select account.note_launch_machine($1::uuid, '\\x01'::bytea)", {s1}); }) == "22023", "(pair) a short hash is refused");
            check(sqlstate_of([&] { db.q("update account.sessions set machine_hash = '\\x01'::bytea where id = $1::uuid", {s1}); }) == "23514", "(pair) and by the column's check");
            const auto gone = db.session(db.reg("PairGone"), "");
            db.q("update account.sessions set revoked_at = now() where id = $1::uuid", {gone});
            db.q("select account.note_launch_machine($1::uuid, $2::bytea)", {gone, w2});
            check(db.count("select count(*) from account.sessions where id = $1::uuid and machine_hash is not null", {gone}) == 0, "(pair) a revoked session is left as it was");

            // A UE sighting makes a pair; the win-kind sighting alone makes none.
            db.note(ann, kWin, w1);
            check(db.pairs_of(ann) == 0, "(pair) the win sighting alone makes no pair");
            check(db.note(ann, kUe, u1) == "ok" && db.pairs_of(ann) == 1 && db.suspects_of(ann) == 0 && db.pair_events(ann) == 0, "(pair) a UE sighting pairs with the session's machine");
            check(db.count("select count(*) from account.device_pairs where account_id = $1::uuid and win_hash = $2::bytea and ue_hash = $3::bytea", {ann, w1, u1}) == 1, "(pair) as (win, ue)");
            // Repeat: no new row, no event, last_seen moves once an hour.
            db.q("update account.device_pairs set last_seen = now() - interval '2 hours' where account_id = $1::uuid", {ann});
            check(db.note(ann, kUe, u1) == "ok" && db.pairs_of(ann) == 1 && db.pair_events(ann) == 0, "(pair) a repeat adds no pair and no event");
            check(db.count("select count(*) from account.device_pairs where account_id = $1::uuid and last_seen > now() - interval '1 minute'", {ann}) == 1, "(pair) the repeat moves last_seen");

            // The same pair on another account (a shared PC) is no suspect.
            const auto bob = db.reg("PairBob");
            db.session(bob, w1);
            check(db.note(bob, kUe, u1) == "ok" && db.pairs_of(bob) == 1 && db.suspects_of(bob) == 0, "(pair) the same pair on another account is not suspect");

            // A new UE id for a known win hash: suspect, an event, and the status unchanged.
            const auto cy = db.reg("PairCyd");
            db.session(cy, w1);
            check(db.note(cy, kUe, u2) == "ok", "(pair) the sighting itself is ok");
            check(db.suspects_of(cy) == 1 && db.pair_events(cy) == 1 && db.status(cy) == "active", "(pair) a new UE id for a known win hash is suspect, the status is not touched");
            check(db.note(cy, kUe, u2) == "ok" && db.pair_events(cy) == 1, "(pair) and the repeat writes no second event");
            // A new win hash for a known UE id: the same.
            const auto dee = db.reg("PairDee");
            db.session(dee, w3);
            check(db.note(dee, kUe, u1) == "ok" && db.suspects_of(dee) == 1 && db.pair_events(dee) == 1 && db.status(dee) == "active", "(pair) a new win hash for a known UE id is suspect");
            check(db.pairs_of(ann) == 1 && db.suspects_of(ann) == 0, "(pair) the earlier owner of the pair is not flagged retroactively");
            // Pairs of a pair older than 180 days are not partners any more.
            const auto eve = db.reg("PairEve");
            db.q("insert into account.device_pairs (account_id, win_hash, ue_hash, last_seen) values ($1::uuid, $2::bytea, $3::bytea, now() - interval '181 days')",
                 {bob, hash_of(0xa8), hash_of(0xb9)});
            db.session(eve, hash_of(0xa8));
            check(db.note(eve, kUe, hash_of(0xb4)) == "ok" && db.suspects_of(eve) == 0, "(pair) a partner last seen 181 days ago does not count");

            // No machine on the session: no pair. A revoked or expired game token: ignored. The newest live one wins.
            const auto fay = db.reg("PairFay");
            const auto bare = db.session(fay, "");
            check(db.note(fay, kUe, hash_of(0xb5)) == "ok" && db.pairs_of(fay) == 0, "(pair) a session without a machine makes no pair");
            db.q("update account.sessions set revoked_at = now() where id = $1::uuid", {bare});
            const auto old = db.session(fay, w2, "launcher", "1 hour");
            db.q("update account.sessions set revoked_at = now() where id = $1::uuid", {old});
            check(db.note(fay, kUe, hash_of(0xb6)) == "ok" && db.pairs_of(fay) == 0, "(pair) a revoked session is ignored");
            const auto lapsed = db.session(fay, w2, "launcher", "-1 second");
            check(db.note(fay, kUe, hash_of(0xb7)) == "ok" && db.pairs_of(fay) == 0, "(pair) a session whose game token ended is ignored");
            db.q("update account.sessions set revoked_at = now() where id = $1::uuid", {lapsed});
            db.session(fay, hash_of(0xa6), "launcher", "2 hours");
            db.session(fay, hash_of(0xa7), "web", "10 hours");
            check(db.note(fay, kUe, hash_of(0xb8)) == "ok" && db.count("select count(*) from account.device_pairs where account_id = $1::uuid and win_hash = $2::bytea", {fay, hash_of(0xa7)}) == 1,
                  "(pair) the live session with the latest game token end is the one");

            // The administrator's views: a flag, never a hash.
            const auto flagged = db.q("select (e->>'suspect_device')::boolean from jsonb_array_elements(account.admin_accounts($1::uuid, '')) e where e->>'username' = 'PairCyd'", {root});
            check(flagged.boolean(0, 0), "(pair) admin_accounts flags the account");
            check(!db.q("select (e->>'suspect_device')::boolean from jsonb_array_elements(account.admin_accounts($1::uuid, '')) e where e->>'username' = 'PairAnn'", {root}).boolean(0, 0),
                  "(pair) and not a clean one");
            const auto detail = db.text("select account.admin_account_detail($1::uuid, 'paircyd')->'device_pairs'::text", {root});
            check(db.count("select jsonb_array_length(account.admin_account_detail($1::uuid, 'paircyd')->'device_pairs')", {root}) == 1 &&
                      db.q("select (account.admin_account_detail($1::uuid, 'paircyd')->'device_pairs'->0->>'suspect')::boolean", {root}).boolean(0, 0),
                  "(pair) admin_account_detail lists the pair with its flag: " + detail);
            const auto whole = db.text("select account.admin_account_detail($1::uuid, 'paircyd')::text || account.admin_accounts($1::uuid, '')::text", {root});
            check(whole.find("a1a1a1") == std::string::npos && whole.find("b2b2b2") == std::string::npos, "(pair) no hash reaches the page");

            // Purge removes the old ones.
            db.q("update account.device_pairs set last_seen = now() - interval '181 days' where account_id = $1::uuid", {cy});
            db.q("select * from account.purge()");
            check(db.pairs_of(cy) == 0 && db.pairs_of(ann) == 1, "(pair) purge removes the pairs 181 days after their last_seen, keeps the live ones");
            std::cout << "  [ok] pairing: machine on the session, UE id pairs with it, a half with another partner is flagged (event, no status change), purge\n";
        }

        // ---- the launcher gate's stored mode (migration 115) ----
        {
            const auto admin = root;
            check(db.text("select account.device_gate_mode('require')") == "require" && db.text("select account.device_gate_mode('log')") == "log" &&
                      db.text("select account.device_gate_mode('off')") == "off",
                  "(gate) without an override the caller's default stands");
            check(db.text("select account.device_gate_mode('bogus')") == "off" && db.text("select account.device_gate_mode(null)") == "off", "(gate) an unreadable default is off");
            db.q("select account.admin_device_gate_set($1::uuid, 'require')", {admin});
            check(db.text("select account.device_gate_mode('off')") == "require" && db.text("select account.admin_device_gate($1::uuid)->>'mode'", {admin}) == "require",
                  "(gate) the override beats the default");
            check(db.count("select count(*) from account.events where kind = 'device_gate_changed' and detail = 'mode=require'") == 1, "(gate) and is an event");
            check(sqlstate_of([&] { db.q("select account.admin_device_gate_set($1::uuid, 'always')", {admin}); }) == "22023", "(gate) an unknown mode is refused");
            check(sqlstate_of([&] { db.q("select account.admin_device_gate_set($1::uuid, 'off')", {mod}); }) == "42501" &&
                      sqlstate_of([&] { db.q("select account.admin_device_gate($1::uuid)", {mod}); }) == "42501",
                  "(gate) a moderator is not an administrator");
            db.q("select account.admin_device_gate_set($1::uuid, null)", {admin});
            check(db.text("select account.device_gate_mode('log')") == "log" && db.count("select count(*) from account.device_gate where mode is null") == 1,
                  "(gate) NULL removes the override");
            std::cout << "  [ok] the launcher gate's stored mode overrides the default, is an event, admin only\n";
        }

        // ---- the TPM's endorsement key (migration 121) ----
        {
            constexpr const char* kTpm = "tpm_ek";
            const auto dan = db.reg("TpmDan");
            check(db.note(dan, kTpm, hash_of(0x91)) == "ok" && db.devices_of(dan) == 1, "(tpm) tpm_ek is a device kind");
            check(sqlstate_of([&] { db.note(dan, "tpm", hash_of(0x91)); }) == "22023" && sqlstate_of([&] { db.note(dan, "imei", hash_of(0x91)); }) == "22023",
                  "(tpm) a kind that is not one of the three is still refused");
            check(sqlstate_of([&] { db.q("insert into account.devices (account_id, kind, hash) values ($1::uuid, 'tpm', $2::bytea)", {dan, hash_of(0x94)}); }) == "23514",
                  "(tpm) and by the table's check");
            // A ban on it holds a new account on the same key, and mod_device_ban bans the key with the account's other devices.
            db.ban_device(kTpm, hash_of(0x92));
            const auto eve = db.reg("TpmEve");
            check(db.note(eve, kTpm, hash_of(0x92)) == "held" && db.status(eve) == "suspended", "(tpm) a first sighting on a banned tpm_ek is held");
            // A banned account that is deleted leaves its tpm_ek as a device ban (account.erase, migration 118), and that holds the next account on the key.
            const auto fay = db.reg("TpmFay");
            db.note(fay, kTpm, hash_of(0x93));
            db.set_status(fay, "banned");
            db.q("select account.erase($1::uuid, 'test')", {fay});
            check(db.count("select count(*) from account.device_bans where kind = 'tpm_ek' and hash = $1::bytea and actor = 'erase' and until is null", {hash_of(0x93)}) == 1,
                  "(tpm) erase copies a banned account's tpm_ek to a device ban");
            const auto gil = db.reg("TpmGil");
            check(db.note(gil, kTpm, hash_of(0x93)) == "held", "(tpm) and a new account on that key is held");

            // The checks: the columns are the validation, and the purge keeps 90 days.
            const auto hal = db.reg("TpmHal");
            const auto note = [&](const char* outcome, const char* reason, const char* manufacturer, const char* source, const char* ms) {
                db.q("select account.note_tpm_check($1::uuid, $2, $3, $4, $5, $6::integer)",
                     {hal, outcome, reason ? Parameter{reason} : Parameter{}, manufacturer ? Parameter{manufacturer} : Parameter{}, source ? Parameter{source} : Parameter{}, ms ? Parameter{ms} : Parameter{}});
            };
            note("verified", nullptr, "414D4400", "nv", "812");
            note("unverified", "untrusted_chain", "414D4400", "aia", "0");
            note("none", nullptr, nullptr, nullptr, nullptr);
            check(db.count("select count(*) from account.tpm_checks where account_id = $1::uuid", {hal}) == 3, "(tpm) three checks are three rows");
            for (const auto& bad : std::vector<std::vector<const char*>>{{"maybe", nullptr, nullptr, nullptr, nullptr}, {"error", "Bad Reason", nullptr, nullptr, nullptr},
                                                                          {"error", nullptr, "414d4400", nullptr, nullptr}, {"error", nullptr, "414D44", nullptr, nullptr},
                                                                          {"error", nullptr, nullptr, "usb", nullptr}, {"error", nullptr, nullptr, nullptr, "60001"},
                                                                          {"error", nullptr, nullptr, nullptr, "-1"}})
                check(sqlstate_of([&] { note(bad[0], bad[1], bad[2], bad[3], bad[4]); }) == "23514", std::string("(tpm) a malformed check is refused: ") + bad[0]);
            check(db.count("select count(*) from account.tpm_checks where account_id = $1::uuid", {hal}) == 3, "(tpm) and writes nothing");
            db.q("update account.tpm_checks set at = now() - interval '91 days' where account_id = $1::uuid and outcome = 'verified'", {hal});
            db.q("update account.tpm_checks set at = now() - interval '89 days' where account_id = $1::uuid and outcome = 'unverified'", {hal});
            db.q("select * from account.purge()");
            check(db.count("select count(*) from account.tpm_checks where account_id = $1::uuid", {hal}) == 2 &&
                      db.count("select count(*) from account.tpm_checks where account_id = $1::uuid and outcome = 'verified'", {hal}) == 0,
                  "(tpm) the purge deletes a check 91 days old and keeps one 89 days old");
            std::cout << "  [ok] tpm_ek: a device kind that holds, survives an erase as a ban; the checks' columns and the 90-day purge\n";
        }

        // ---- purge ----
        {
            const auto old = db.reg("Olga");
            db.note(old, kUe, hash_of(0x81));
            db.note(old, kWin, hash_of(0x82));
            db.q("update account.devices set last_seen = now() - interval '181 days' where hash = $1::bytea", {hash_of(0x81)});
            db.q("update account.devices set last_seen = now() - interval '179 days' where hash = $1::bytea", {hash_of(0x82)});
            db.ban_device(kUe, hash_of(0x83), "2000-01-01T00:00:00Z");
            db.ban_device(kUe, hash_of(0x84), "2099-01-01T00:00:00Z");
            db.ban_device(kUe, hash_of(0x85));
            // A banned account keeps its old sightings, so the unban still finds its devices.
            const auto banned_old = db.reg("BannedOld");
            db.note(banned_old, kUe, hash_of(0x86));
            db.q("update account.devices set last_seen = now() - interval '400 days' where hash = $1::bytea", {hash_of(0x86)});
            db.set_status(banned_old, "banned");
            db.q("select * from account.purge()");
            check(db.devices_of(banned_old) == 1, "(purge) a banned account's sighting stays however old");
            check(db.devices_of(old) == 1 && db.count("select count(*) from account.devices where hash = $1::bytea", {hash_of(0x82)}) == 1,
                  "(purge) a sighting 181 days old goes, one 179 days old stays");
            check(db.count("select count(*) from account.device_bans where hash = $1::bytea", {hash_of(0x83)}) == 0 &&
                      db.count("select count(*) from account.device_bans where hash in ($1::bytea, $2::bytea)", {hash_of(0x84), hash_of(0x85)}) == 2,
                  "(purge) a ban that ran out goes, a running and a permanent one stay");
            std::cout << "  [ok] purge: sightings after 180 days, ended bans\n";
        }
    } catch (const std::exception& error) {
        std::cerr << "test_device_bans: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_device_bans: ok\n";
    return 0;
}
