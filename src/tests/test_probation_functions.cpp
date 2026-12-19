// Probation of migration 116 (docs/accounts.md "Probation"), called as SQL: account.probation_of (the facts the game server's rule reads: played, age, exempt,
// linked, the moderator's override, the settings in force), account.mod_probation (clear / hold / auto, announced on arise_probation),
// account.admin_probation / admin_probation_set (the stored settings, announced), account.note_suspects (the per-account counts) and what
// admin_account_detail shows of them. The rule itself is tested in test_probation_rules.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it (skipped without it). It works in a database of its own
// (aoc::test::OwnDatabase, pg_test_schema.h). Every check throws, so a failed one still drops the database.
#include "tests/pg_test_schema.h"
#include "storage/postgres/schema.h"

#include <libpq-fe.h>

#include <algorithm>
#include <chrono>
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

std::string hash_of(int fill) {   // a 32-byte hash as the bytea text a parameter takes
    std::ostringstream out;
    out << "\\x" << std::hex << std::setfill('0');
    for (int i = 0; i < 32; ++i) out << std::setw(2) << fill;
    return out.str();
}

constexpr const char* kUe = "ue_machine_id";

// A connection of its own that LISTENs on a channel: to see what a commit announces.
class Listener {
public:
    Listener(const std::string& url, const char* channel) : conn_(PQconnectdb(url.c_str()), &PQfinish) {
        if (PQstatus(conn_.get()) != CONNECTION_OK) throw std::runtime_error("the listener cannot connect");
        PQclear(PQexec(conn_.get(), (std::string("listen ") + channel).c_str()));
    }
    std::vector<std::string> take(std::chrono::milliseconds wait) {
        std::vector<std::string> payloads;
        const auto end = std::chrono::steady_clock::now() + wait;
        while (std::chrono::steady_clock::now() < end) {
            PQconsumeInput(conn_.get());
            while (PGnotify* note = PQnotifies(conn_.get())) {
                payloads.emplace_back(note->extra);
                PQfreemem(note);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return payloads;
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
    std::string hex32(const std::string& uuid) { return text("select replace($1::uuid::text, '-', '')", {uuid}); }
    // probation_of for one account with the caller's defaults; the result row as one column per field.
    Result facts(const std::string& account, int hours = 10, int age = 72, int device = 0) {
        return q("select played_seconds, age_seconds, exempt, linked, untrusted, coalesce(override, '-'), hours, age_hours, device_hours, link_age_seconds, clear_age_seconds "
                 "from account.probation_of(array[$1::uuid], $2::integer, $3::integer, $4::integer)",
                 {account, std::to_string(hours), std::to_string(age), std::to_string(device)});
    }
    void ban_device(const char* kind, const std::string& hash, const char* until = nullptr) {
        q("insert into account.device_bans (kind, hash, reason, actor, until) values ($1, $2::bytea, 'test', 'test', $3::timestamptz)",
          {kind, hash, until ? Parameter{until} : Parameter{}});
    }
    void play(const std::string& account, const std::string& character, int seconds) {
        q("insert into player.characters (id, name, class_name, level, account_id) values ($1, $1, 'Cleric', 7, $2::uuid)", {character, account});
        q("insert into player.play_sessions (character_id, started_at, last_seen) values ($1, now() - $2::interval, now())", {character, std::to_string(seconds) + " seconds"});
    }
    int64_t suspect_events(const std::string& account, const char* kind) {
        return count("select coalesce(sum(events), 0) from account.suspect_counts where account_id = $1::uuid and kind = $2", {account, kind});
    }
};

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_probation_functions: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_probation_functions");
        Database database(owned.url());
        apply_schema(database);
        Db db{database};
        const auto root = db.reg("Root");
        db.q("update account.accounts set is_admin = true where id = $1::uuid", {root});
        const auto mod = db.reg("Mod");
        db.q("update account.accounts set is_moderator = true where id = $1::uuid", {mod});

        // ---- the facts of a fresh account, and the settings in force ----
        {
            const auto ann = db.reg("Ann");
            const auto facts = db.facts(ann);
            check(facts.rows() == 1, "(facts) one row for one account");
            check(facts.integer(0, 0) == 0, "(facts) nothing played");
            check(facts.integer(0, 1) >= 0 && facts.integer(0, 1) < 60, "(facts) an account of a second or two");
            check(!facts.boolean(0, 2) && !facts.boolean(0, 3) && !facts.boolean(0, 4), "(facts) not exempt, not linked, not untrusted");
            check(facts.text(0, 5) == "-" && facts.integer(0, 6) == 10 && facts.integer(0, 7) == 72 && facts.integer(0, 8) == 0,
                  "(facts) no override; the caller's defaults are in force");
            const auto other = db.facts(ann, 3, 5, 7);
            check(other.integer(0, 6) == 3 && other.integer(0, 7) == 5 && other.integer(0, 8) == 7, "(facts) another caller, other defaults");
            check(db.q("select 1 from account.probation_of(array[]::uuid[], 10, 72, 0)").rows() == 0, "(facts) no account, no row");
            check(db.q("select 1 from account.probation_of(array['00000000-0000-0000-0000-0000000000ff'::uuid], 10, 72, 0)").rows() == 0, "(facts) an unknown account has no row");
            check(db.q("select 1 from account.probation_of(array[$1::uuid, $2::uuid], 10, 72, 0)", {ann, mod}).rows() == 2, "(facts) a batch answers every account it finds");
            std::cout << "  [ok] probation_of: a fresh account's facts and the defaults of the caller\n";
        }

        // ---- played time is the play sessions' ----
        {
            const auto bea = db.reg("Bea");
            db.play(bea, "prob-bea", 7200);
            const auto played = db.facts(bea).integer(0, 0);
            check(played >= 7199 && played <= 7201, "(played) two hours of heartbeats are 7200 seconds: " + std::to_string(played));
            // In hours: a timestamptz minus '5 days' is calendar days in the session's time zone, 121 hours across a clock change.
            db.q("update account.accounts set created_at = now() - interval '120 hours' where id = $1::uuid", {bea});
            const auto age = db.facts(bea).integer(0, 1);
            check(age >= 5 * 86400 - 2 && age <= 5 * 86400 + 5, "(played) the age is seconds since created_at: " + std::to_string(age));
            std::cout << "  [ok] played is the account's play sessions, age is since created_at\n";
        }

        // ---- accounts registered before probation went live (migration 120) are not on trial ----
        {
            const auto old = db.reg("Veteran");
            db.q("update account.accounts set created_at = '2026-10-28 12:00:00+00' where id = $1::uuid", {old});
            const auto facts = db.facts(old, 10, 72, 0);
            check(facts.integer(0, 0) >= 10 * 3600 && facts.integer(0, 1) >= 72 * 3600, "(grandfather) nothing played, but the numbers reach the trial's thresholds");
            check(!facts.boolean(0, 3), "(grandfather) and it is not linked");
            const auto other = db.facts(old, 3, 5, 7);
            check(other.integer(0, 0) >= 3 * 3600 && other.integer(0, 1) >= 5 * 3600, "(grandfather) the thresholds are the ones in force");
            db.q("select account.admin_probation_set($1::uuid, 4, 8, null)", {root});
            const auto stored = db.facts(old, 10, 72, 0);
            check(stored.integer(0, 0) >= 4 * 3600 && stored.integer(0, 0) < 5 * 3600 && stored.integer(0, 1) >= 8 * 3600,
                  "(grandfather) and the settings row's");
            db.q("select account.admin_probation_set($1::uuid, null, null, null)", {root});
            db.play(old, "prob-veteran", 40000);
            check(db.facts(old).integer(0, 0) >= 40000 - 1, "(grandfather) more played than the threshold: the real number");

            // Linked: the real numbers, so the rule keeps it on review (and the hours of a device_hours rule are really played).
            const auto linked = db.reg("VeteranLinked");
            db.q("update account.accounts set created_at = '2026-10-28 12:00:00+00' where id = $1::uuid", {linked});
            db.q("select account.note_device($1::uuid, $2, $3::bytea)", {linked, kUe, hash_of(0x41)});
            db.ban_device(kUe, hash_of(0x41));
            const auto link = db.facts(linked);
            check(link.boolean(0, 3) && link.integer(0, 0) == 0, "(grandfather) linked: real played seconds (0)");
            check(link.integer(0, 1) >= 86400, "(grandfather) linked: the real age (at least the day since it registered)");

            // Held stays held: the override is reported as before; the rule puts Held first.
            const auto held = db.reg("VeteranHeld");
            db.q("update account.accounts set created_at = '2026-10-28 12:00:00+00' where id = $1::uuid", {held});
            db.q("select account.mod_probation($1::uuid, 'VeteranHeld', 'hold')", {mod});
            check(db.facts(held).text(0, 5) == "held", "(grandfather) a held account still reads held");

            // After the cutoff: unchanged.
            const auto fresh = db.reg("Newcomer");
            const auto now_facts = db.facts(fresh);
            check(now_facts.integer(0, 0) == 0 && now_facts.integer(0, 1) < 60, "(grandfather) an account registered now is on the trial's real numbers");
            std::cout << "  [ok] accounts registered before probation went live report the trial's thresholds, unless linked\n";
        }

        // ---- untrusted: the TPM gate on enforce and the newest check not verified (migration 121) ----
        {
            const auto uma = db.reg("Uma");
            const auto old = db.reg("VeteranTpm");
            db.q("update account.accounts set created_at = '2026-10-28 12:00:00+00' where id = $1::uuid", {old});
            const auto check_as = [&](const std::string& account, const char* outcome) {
                db.q("select account.note_tpm_check($1::uuid, $2, null, null, null, null)", {account, outcome});
            };
            // Off (nothing stored) and log: never untrusted, whatever the checks say; and a veteran is raised as before.
            check(!db.facts(uma).boolean(0, 4), "(untrusted) with the gate off an account with no check is not untrusted");
            check_as(uma, "unverified");
            check(!db.facts(uma).boolean(0, 4), "(untrusted) nor with a check that did not verify");
            db.q("select account.admin_tpm_gate_set($1::uuid, 'log')", {root});
            check(!db.facts(uma).boolean(0, 4) && !db.facts(old).boolean(0, 4), "(untrusted) under log nobody is untrusted");
            check(db.facts(old).integer(0, 0) >= 10 * 3600, "(untrusted) and a veteran is still raised under log");

            // Enforce: no row at all counts as not verified; the newest row decides.
            db.q("select account.admin_tpm_gate_set($1::uuid, 'enforce')", {root});
            check(db.facts(uma).boolean(0, 4), "(untrusted) under enforce an account whose newest check is unverified is untrusted");
            check(db.facts(db.reg("NoRow")).boolean(0, 4), "(untrusted) and one with no check at all");
            check_as(uma, "verified");
            check(!db.facts(uma).boolean(0, 4), "(untrusted) a newer verified check clears it");
            check_as(uma, "error");
            check(db.facts(uma).boolean(0, 4), "(untrusted) and a newer one that did not verify brings it back");
            check_as(uma, "verified");
            db.q("update account.tpm_checks set at = now() - interval '1 hour' where account_id = $1::uuid and outcome <> 'verified'", {uma});
            check(!db.facts(uma).boolean(0, 4), "(untrusted) the order is the time of the checks, not of their insertion");

            // A veteran that is untrusted is not raised by 120: it is on the real numbers again, like a linked one.
            // The age is compared with the real one, not a fixed bound: created_at is a fixed date, so its age grows every day.
            const auto raised = db.facts(old);
            const auto real_age = db.count("select extract(epoch from now() - created_at)::bigint from account.accounts where id = $1::uuid", {old});
            check(raised.boolean(0, 4) && raised.integer(0, 0) == 0 && std::abs(raised.integer(0, 1) - real_age) < 60,
                  "(untrusted) a pre-release account that is untrusted keeps its real played seconds and age (no raise)");
            check_as(old, "verified");
            const auto verified = db.facts(old);
            check(!verified.boolean(0, 4) && verified.integer(0, 0) >= 10 * 3600 && verified.integer(0, 1) >= 72 * 3600, "(untrusted) once it verifies the raise applies again");

            // Setting the mode is announced, and back to off ends the untrusted state.
            Listener listener(owned.url(), "arise_probation");
            db.q("select account.admin_tpm_gate_set($1::uuid, null)", {root});
            const auto notes = listener.take(std::chrono::milliseconds(500));
            check(notes.size() == 1 && notes[0].empty(), "(untrusted) setting the TPM gate is announced on arise_probation");
            check(db.text("select account.tpm_gate_mode()") == "off" && db.count("select count(*) from account.events where kind = 'tpm_gate_changed' and detail = 'mode=off'") == 1,
                  "(untrusted) NULL is off, and the change is an event");
            check(!db.facts(db.reg("StillNoRow")).boolean(0, 4), "(untrusted) back off, nobody is untrusted");
            check(sqlstate_of([&] { db.q("select account.admin_tpm_gate_set($1::uuid, 'always')", {root}); }) == "22023", "(untrusted) an unknown mode is refused");
            check(sqlstate_of([&] { db.q("select account.admin_tpm_gate_set($1::uuid, 'log')", {mod}); }) == "42501" &&
                      sqlstate_of([&] { db.q("select account.admin_tpm_gate($1::uuid)", {mod}); }) == "42501",
                  "(untrusted) a moderator is not an administrator");

            // The administrator's views: the week's statistics (no key anywhere) and the account's last ten checks.
            db.q("select account.admin_tpm_gate_set($1::uuid, 'log')", {root});
            db.q("select account.note_tpm_check($1::uuid, 'verified', null, '414D4400', 'nv', '100')", {uma});
            db.q("select account.note_tpm_check($1::uuid, 'verified', null, '414D4400', 'nv', '300')", {uma});
            const auto week = db.text("select account.admin_tpm_gate($1::uuid)::text", {root});
            check(week.find("\"mode\": \"log\"") != std::string::npos && week.find("414D4400") != std::string::npos && week.find("\"median_ms\": 200") != std::string::npos,
                  "(untrusted) the week lists the mode, the manufacturer and the median of the milliseconds");
            for (int i = 0; i < 12; ++i) check_as(uma, "none");
            check(db.count("select jsonb_array_length(account.admin_account_detail($1::uuid, 'Uma')->'tpm_checks')", {root}) == 10, "(untrusted) the account view lists the last ten checks");
            db.q("select account.admin_tpm_gate_set($1::uuid, null)", {root});
            std::cout << "  [ok] untrusted: only under enforce, the newest check decides, a veteran is not raised, the mode is announced, admin only\n";
        }

        // ---- exempt: staff and GMs ----
        {
            check(db.facts(root).boolean(0, 2) && db.facts(mod).boolean(0, 2), "(exempt) an administrator and a moderator are exempt");
            const auto sup = db.reg("Sup");
            db.q("update account.accounts set is_support = true where id = $1::uuid", {sup});
            check(db.facts(sup).boolean(0, 2), "(exempt) support is exempt");
            const auto gm = db.reg("Gmx");
            check(!db.facts(gm).boolean(0, 2), "(exempt) a player is not");
            db.q("insert into account.gm_permissions (account_id, role) values ($1::uuid, 'viewer')", {gm});
            check(!db.facts(gm).boolean(0, 2), "(exempt) a 'viewer' policy is what a missing row reads as: not exempt");
            db.q("update account.gm_permissions set role = 'gm' where account_id = $1::uuid", {gm});
            check(db.facts(gm).boolean(0, 2), "(exempt) an account with a GM policy above viewer is exempt");
            const auto dev = db.reg("Dev");
            db.q("update account.accounts set devtool_role = 'viewer' where id = $1::uuid", {dev});
            check(!db.facts(dev).boolean(0, 2), "(exempt) a devtool viewer is not");
            db.q("update account.accounts set devtool_role = 'gm' where id = $1::uuid", {dev});
            check(db.facts(dev).boolean(0, 2), "(exempt) a devtool gm is");
            std::cout << "  [ok] staff, GM policy and devtool gm/admin are exempt\n";
        }

        // ---- linked: a device under an active ban, or shared with a banned account ----
        {
            const auto cal = db.reg("Cal");
            db.q("select account.note_device($1::uuid, $2, $3::bytea)", {cal, kUe, hash_of(0x31)});
            check(!db.facts(cal).boolean(0, 3), "(linked) a clean device links nothing");
            db.ban_device(kUe, hash_of(0x31), "2000-01-01T00:00:00Z");
            check(!db.facts(cal).boolean(0, 3), "(linked) a ban that has ended links nothing");
            db.q("update account.device_bans set until = now() + interval '1 day' where hash = $1::bytea", {hash_of(0x31)});
            check(db.facts(cal).boolean(0, 3), "(linked) a ban that stands links");
            db.q("update account.device_bans set until = null where hash = $1::bytea", {hash_of(0x31)});
            check(db.facts(cal).boolean(0, 3), "(linked) a permanent ban links");
            db.q("delete from account.device_bans where hash = $1::bytea", {hash_of(0x31)});
            check(!db.facts(cal).boolean(0, 3), "(linked) lifting the ban unlinks");

            const auto dan = db.reg("Dan"), eve = db.reg("Eve");
            db.q("select account.note_device($1::uuid, $2, $3::bytea)", {dan, kUe, hash_of(0x32)});
            db.q("select account.note_device($1::uuid, $2, $3::bytea)", {eve, kUe, hash_of(0x32)});
            check(!db.facts(eve).boolean(0, 3), "(linked) a device an active account shares links nothing");
            db.q("select account.set_status($1::uuid, 'suspended', now() + interval '1 day', 'test', 'test')", {dan});
            check(!db.facts(eve).boolean(0, 3), "(linked) nor one a suspended account shares");
            db.q("select account.set_status($1::uuid, 'banned', null, 'test', 'test')", {dan});
            check(db.facts(eve).boolean(0, 3), "(linked) one a banned account shares links");
            check(db.facts(dan).boolean(0, 3) == false, "(linked) the banned account's own device is not a ban on it");
            // How long ago the link was made, and a clear that is older or newer than it.
            check(db.facts(eve).integer(0, 9) >= 0 && db.facts(eve).integer(0, 9) < 60, "(linked) link_age_seconds: the banned account's ban was just now");
            check(db.facts(cal).integer(0, 9) == -1 && db.facts(cal).integer(0, 10) == -1, "(linked) not linked, no override: both ages are -1");
            db.q("select account.mod_probation($1::uuid, 'Eve', 'clear')", {mod});
            check(db.facts(eve).integer(0, 10) >= 0 && db.facts(eve).integer(0, 10) < 60 && db.facts(eve).text(0, 5) == "cleared", "(linked) clear_age_seconds: the clear was just now");
            db.q("update account.accounts set probation_at = now() - interval '2 days' where id = $1::uuid", {eve});
            db.q("update account.events set at = now() - interval '1 day' where account_id = $1::uuid and kind = 'banned'", {dan});
            check(db.facts(eve).integer(0, 9) < db.facts(eve).integer(0, 10) && db.facts(eve).integer(0, 9) >= 86400 - 60 && db.facts(eve).integer(0, 10) >= 2 * 86400 - 60,
                  "(linked) a clear of two days ago and a ban of one day ago: the ban is the newer, the rule lets the link win");
            const auto fin = db.reg("Fin");
            db.q("select account.note_device($1::uuid, $2, $3::bytea)", {fin, kUe, hash_of(0x33)});
            db.q("select account.mod_probation($1::uuid, 'Fin', 'clear')", {mod});
            db.ban_device(kUe, hash_of(0x33));
            check(db.facts(fin).boolean(0, 3) && db.facts(fin).integer(0, 9) >= 0 && db.facts(fin).integer(0, 9) < 60 && db.facts(fin).text(0, 5) == "cleared",
                  "(linked) a device banned after the clear: linked, with the ban's age (the rule decides which is newer)");
            db.q("select account.mod_probation($1::uuid, 'Fin', 'auto')", {mod});
            check(db.facts(fin).integer(0, 10) == -1, "(linked) auto: no override, clear_age_seconds -1");
            // A banned account whose 'banned' event is gone (purged after 365 days, or banned by direct SQL): the link is OLD, not brand new, so a moderator's clear covers it.
            const auto gus = db.reg("OldBan"), hal = db.reg("OldBanSharer");
            db.q("select account.note_device($1::uuid, $2, $3::bytea)", {gus, kUe, hash_of(0x34)});
            db.q("select account.note_device($1::uuid, $2, $3::bytea)", {hal, kUe, hash_of(0x34)});
            db.q("update account.accounts set status = 'banned', created_at = now() - interval '400 days' where id = $1::uuid", {gus});   // no event at all
            check(db.count("select count(*) from account.events where account_id = $1::uuid and kind = 'banned'", {gus}) == 0, "(linked) the ban left no event");
            check(db.facts(hal).boolean(0, 3) && db.facts(hal).integer(0, 9) >= 399LL * 86400, "(linked) shared with a banned account that has no ban event: linked, the link as old as that account");
            db.q("select account.mod_probation($1::uuid, 'OldBanSharer', 'clear')", {mod});
            check(db.facts(hal).integer(0, 9) > db.facts(hal).integer(0, 10), "(linked) and a clear given now is newer than that link: the rule lets it cover");
            db.q("update account.accounts set created_at = now() where id = $1::uuid", {gus});
            db.q("insert into account.device_bans (kind, hash, reason, actor, created_at) values ('ue_machine_id', $1::bytea, 'test', 'test', now() - interval '30 days') on conflict do nothing", {hash_of(0x34)});
            check(db.facts(hal).integer(0, 9) >= 29LL * 86400 && db.facts(hal).integer(0, 9) <= 31LL * 86400, "(linked) the ban on the shared device dates the link when there is no event");
            std::cout << "  [ok] linked = a device under an active ban, or shared with a banned account; the ages of the link and of the override\n";
        }

        // ---- the settings row overrides the caller's defaults ----
        {
            const auto fay = db.reg("Fay");
            Listener listener(owned.url(), "arise_probation");
            check(db.q("select account.admin_probation($1::uuid)::text", {root}).rows() == 1, "(settings) the administrator reads the stored settings");
            db.q("select account.admin_probation_set($1::uuid, 4, null, 0)", {root});
            const auto facts = db.facts(fay, 10, 72, 5);
            check(facts.integer(0, 6) == 4 && facts.integer(0, 7) == 72 && facts.integer(0, 8) == 0,
                  "(settings) a stored column wins (hours 4, device_hours 0 even against the caller's 5), a NULL falls back to the caller's");
            const auto stored = db.q("select (s->>'hours')::int, s->>'age_hours' is null, (s->>'device_hours')::int, s->>'updated_by', s->>'updated_at' is not null from account.admin_probation($1::uuid) s", {root});
            check(stored.integer(0, 0) == 4 && stored.boolean(0, 1) && stored.integer(0, 2) == 0 && stored.text(0, 3) == "web:Root" && stored.boolean(0, 4),
                  "(settings) admin_probation reads them back with who and when");
            check(db.count("select count(*) from account.events where kind = 'probation_changed' and actor = 'web:Root' and detail = 'hours=4 age_hours=default device_hours=0'") == 1,
                  "(settings) the change is an event");
            const auto notes = listener.take(std::chrono::milliseconds(600));
            check(notes.size() == 1 && notes[0].empty(), "(settings) and is announced on arise_probation");
            db.q("select account.admin_probation_set($1::uuid, null, null, null)", {root});
            check(db.facts(fay, 10, 72, 5).integer(0, 6) == 10, "(settings) all NULL: the caller's defaults again");
            db.q("select account.admin_probation_set($1::uuid, 0, 0, 0)", {root});
            check(db.facts(fay).integer(0, 6) == 0, "(settings) 0 is a value, not 'default' (hours 0 = probation off)");
            for (const char* bad : {"select account.admin_probation_set($1::uuid, 1001, 72, 0)", "select account.admin_probation_set($1::uuid, 10, 8761, 0)",
                                    "select account.admin_probation_set($1::uuid, 10, 72, -1)"})
                check(sqlstate_of([&] { db.q(bad, {root}); }) == "22023", std::string("(settings) out of range is refused: ") + bad);
            db.q("select account.admin_probation_set($1::uuid, null, null, null)", {root});
            check(!sqlstate_of([&] { db.q("select account.admin_probation($1::uuid)", {mod}); }).empty(), "(settings) a moderator may not read the switches");
            check(!sqlstate_of([&] { db.q("select account.admin_probation_set($1::uuid, 1, 1, 1)", {mod}); }).empty(), "(settings) nor set them");
            check(db.count("select count(*) from account.probation") == 1, "(settings) the table keeps one row");
            std::cout << "  [ok] the settings row overrides the defaults per column, is validated, audited and announced\n";
        }

        // ---- the moderator's override ----
        {
            const auto gus = db.reg("Gus");
            Listener listener(owned.url(), "arise_probation");
            check(db.text("select account.mod_probation($1::uuid, 'gus', 'clear')", {mod}) == "ok", "(mod) clear: ok, the name matches without case");
            check(db.facts(gus).text(0, 5) == "cleared", "(mod) the override reads cleared");
            check(db.text("select account.mod_probation($1::uuid, 'Gus', 'hold')", {mod}) == "ok" && db.facts(gus).text(0, 5) == "held", "(mod) hold");
            check(db.text("select account.mod_probation($1::uuid, 'Gus', 'auto')", {root}) == "ok" && db.facts(gus).text(0, 5) == "-", "(mod) auto, by an administrator too");
            check(db.count("select count(*) from account.events where account_id = $1::uuid and kind in ('probation_clear', 'probation_hold', 'probation_auto') and actor like 'mod:%'", {gus}) == 3,
                  "(mod) each is an event with the moderator named");
            const auto notes = listener.take(std::chrono::milliseconds(600));
            check(notes.size() == 3 && std::count(notes.begin(), notes.end(), gus) == 3, "(mod) each is announced with the account");
            check(db.text("select account.mod_probation($1::uuid, 'nobody-here', 'clear')", {mod}) == "none", "(mod) no such account: none");
            check(db.text("select account.mod_probation($1::uuid, 'Root', 'clear')", {mod}) == "protected" && db.text("select account.mod_probation($1::uuid, 'Mod', 'hold')", {mod}) == "protected",
                  "(mod) an administrator and oneself are protected");
            check(sqlstate_of([&] { db.q("select account.mod_probation($1::uuid, 'Gus', 'free')", {mod}); }) == "22023", "(mod) an unknown action is refused");
            check(sqlstate_of([&] { db.q("select account.mod_probation($1::uuid, 'Mod', 'clear')", {gus}); }) == "42501", "(mod) a player may not");
            check(sqlstate_of([&] { db.q("update account.accounts set probation = 'maybe' where id = $1::uuid", {gus}); }) == "23514", "(mod) the column only holds cleared or held");
            std::cout << "  [ok] mod_probation: clear / hold / auto, audited, announced, staff protected\n";
        }

        // ---- the suspect counts ----
        {
            const auto hal = db.reg("Hal"), ivy = db.reg("Ivy");
            const auto h = db.hex32(hal), i = db.hex32(ivy);
            const auto call = [&](const std::string& accounts, const std::string& kinds, const std::string& counts) {
                return db.count("select account.note_suspects(" + accounts + ", " + kinds + ", " + counts + ")");
            };
            check(call("array['" + h + "', '" + i + "']", "array['flood', 'reach']", "array[3::bigint, 5::bigint]") == 2, "(suspects) two entries, two rows");
            check(db.suspect_events(hal, "flood") == 3 && db.suspect_events(ivy, "reach") == 5, "(suspects) the counts are stored");
            check(call("array['" + h + "']", "array['flood']", "array[4::bigint]") == 1 && db.suspect_events(hal, "flood") == 7, "(suspects) a second call adds");
            check(call("array['" + h + "', '" + h + "']", "array['flood', 'flood']", "array[1::bigint, 2::bigint]") == 1 && db.suspect_events(hal, "flood") == 10,
                  "(suspects) the same pair twice in one call is added up, not an error");
            // Skipped, not an error: unknown account, malformed id, malformed kind, a count of 0 or less.
            check(call("array['" + std::string(32, 'e') + "']", "array['flood']", "array[1::bigint]") == 0, "(suspects) an unknown account is skipped");
            check(call("array['not-an-account', 'DROP']", "array['flood', 'flood']", "array[1::bigint, 1::bigint]") == 0, "(suspects) a malformed id is skipped");
            check(call("array['" + h + "', '" + h + "', '" + h + "']", "array['Flood', 'a b', 'x;drop']", "array[1::bigint, 1::bigint, 1::bigint]") == 0, "(suspects) a malformed kind is skipped");
            check(call("array['" + h + "', '" + h + "']", "array['flood', 'reach']", "array[0::bigint, -4::bigint]") == 0 && db.suspect_events(hal, "flood") == 10, "(suspects) a count of 0 or less is skipped");
            // The arrays must match.
            check(sqlstate_of([&] { call("array['" + h + "']", "array['flood', 'reach']", "array[1::bigint]"); }) == "22023", "(suspects) arrays of different lengths are refused");
            check(sqlstate_of([&] { db.q("select account.note_suspects(null, null, null)"); }) == "22023", "(suspects) null arrays are refused");
            check(sqlstate_of([&] { db.q("select account.note_suspects(array_fill('" + h + "'::text, array[1001]), array_fill('flood'::text, array[1001]), array_fill(1::bigint, array[1001]))"); }) == "22023",
                  "(suspects) more than 1000 entries are refused");
            // The cascade, and the view.
            db.q("update account.suspect_counts set last_at = now() - interval '1 hour' where account_id = $1::uuid and kind = 'flood'", {hal});
            const auto view = db.q("select e->>'kind', (e->>'events')::bigint, e->>'last_at' from jsonb_array_elements(account.admin_account_detail($1::uuid, 'hal')->'suspects') e order by e->>'kind'", {root});
            check(view.rows() == 1 && view.text(0, 0) == "flood" && view.integer(0, 1) == 10 && view.text(0, 2).size() == 20, "(suspects) admin_account_detail lists the kind, the count and the time");
            const auto probation = db.q("select account.admin_account_detail($1::uuid, 'ivy')->'probation'", {root});
            check(probation.rows() == 1, "(suspects) and the probation facts");
            const auto facts = db.q("select p->>'linked', p->>'exempt', p->>'override' is null, p ? 'played_seconds', p ? 'age_seconds', p ? 'hours' from "
                                    "(select account.admin_account_detail($1::uuid, 'ivy')->'probation' p) q", {root});
            check(facts.text(0, 0) == "false" && facts.text(0, 1) == "false" && facts.boolean(0, 2) && facts.boolean(0, 3) && facts.boolean(0, 4) && !facts.boolean(0, 5),
                  "(suspects) the probation facts carry the account's own state and no settings (the settings are the switches')");
            db.q("delete from account.accounts where id = $1::uuid", {ivy});
            check(db.count("select count(*) from account.suspect_counts where account_id = $1::uuid", {ivy}) == 0, "(suspects) a deleted account takes its counts");
            std::cout << "  [ok] note_suspects adds per (account, kind), skips what is malformed, and the account view shows the counts\n";
        }

        // ---- migration 115's body survived in the redefined views ----
        {
            const auto detail = db.text("select account.admin_account_detail($1::uuid, 'hal')::text", {root});
            for (const char* key : {"\"device_pairs\"", "\"devices\"", "\"shared_address\"", "\"playtime_seconds\"", "\"suspects\"", "\"probation\""})
                check(detail.find(key) != std::string::npos, std::string("(view) admin_account_detail still has ") + key);
            std::cout << "  [ok] admin_account_detail keeps every field of migration 115\n";
        }
        std::cout << "test_probation_functions: all passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "test_probation_functions: FAILED: " << error.what() << "\n";
        return 1;
    }
}
