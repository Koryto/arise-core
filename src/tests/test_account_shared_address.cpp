// The shared-address mark of migration 94 (docs/accounts.md "Shared addresses"), called as SQL: account.admin_accounts counts
// the other accounts that used one of an account's addresses, account.admin_account_detail names them. An address is a host as
// the rate limits key it, an IPv4 address or an IPv6 /64, from account.events and account.sessions; once purge() nulls the
// addresses the mark is gone. Migration 96's hold: a new account is suspended for review at its first confirmation when it is the
// third on one address or shares one with a banned or suspended account; one or two on an address stay active, and an
// administrator's confirmation holds nothing.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It works in a database of its own
// (aoc::test::OwnDatabase, pg_test_schema.h). Every check throws, so a failed one still drops the database.
#include "tests/pg_test_schema.h"
#include "storage/postgres/schema.h"

#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace aoc::storage::pg;

namespace {

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_account_shared_address: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_account_shared_address");
        Database database(owned.url());
        apply_schema(database);
        auto session = database.session();
        const auto reg = [&](const std::string& name, const char* ip) {
            return session.exec("select account.register($1, 'pwhash-marker', null::bytea, $2::inet, 'open')", {name, ip ? Parameter{ip} : Parameter{}}).text(0, 0);
        };
        const std::string root = reg("Root", nullptr);
        session.exec("update account.accounts set is_admin = true where id = $1::uuid", {root});
        reg("Ann", "198.51.100.1");
        reg("Ben", "198.51.100.1");
        reg("Cat", "198.51.100.2");  // the same /24, another host: not shared
        reg("Dan", "2001:db8:1:2::1");
        const std::string eve = reg("Eve", nullptr);
        // Eve signs in from Dan's /64: a session's address counts as a registration's does.
        session.exec("insert into account.sessions (id, account_id, kind, expires_at, created_ip)"
                     " values (gen_random_uuid(), $1::uuid, 'web', now() + interval '1 day', '2001:db8:1:2::ffff'::inet)", {eve});
        reg("Fay", "2001:db8:1:3::1");  // another /64

        const auto shared = [&](const std::string& name) {
            return session.exec("select (e->>'shared_address')::bigint from jsonb_array_elements(account.admin_accounts($1::uuid, '')) e where e->>'username' = $2",
                                {root, name}).integer(0, 0);
        };
        for (const char* name : {"Ann", "Ben", "Dan", "Eve"}) check(shared(name) == 1, std::string("one other account shares an address with ") + name);
        for (const char* name : {"Cat", "Fay", "Root"}) check(shared(name) == 0, std::string("no mark on ") + name);
        std::cout << "  [ok] the list counts per IPv4 host and IPv6 /64\n";

        const auto detail = [&](const std::string& name) {
            return session.exec("select (account.admin_account_detail($1::uuid, $2)->'shared_address')::text", {root, name}).text(0, 0);
        };
        check(detail("ann") == R"([{"status": "active", "username": "Ben"}])", "Ann's view names Ben, got " + detail("ann"));
        check(detail("Eve") == R"([{"status": "active", "username": "Dan"}])", "Eve's view names Dan, got " + detail("Eve"));
        check(detail("Cat") == "[]", "Cat's view names nobody");
        std::cout << "  [ok] the view names the other accounts\n";

        check(session.exec("select account.admin_accounts($1::uuid, '')::text || account.admin_account_detail($1::uuid, 'Ann')::text", {root}).text(0, 0).find("198.51.100") ==
                  std::string::npos,
              "no address reaches the page");
        session.exec("update account.events set ip = null");
        session.exec("update account.sessions set created_ip = null");
        for (const char* name : {"Ann", "Ben", "Dan", "Eve"}) check(shared(name) == 0, std::string("the mark fades with the addresses: ") + name);
        std::cout << "  [ok] no address on the page, and the mark fades\n";

        // A registration with an address from `ip`, confirmed by its link; the status it ends in.
        const auto confirmed = [&](const std::string& name, const char* ip) {
            session.exec("select account.register($1, 'pwhash-marker', null::bytea, $2::inet, 'open', $3, $4)", {name, ip, name + "@example.com", "tok-" + name});
            session.exec("select * from account.email_verify(sha256(convert_to($1, 'UTF8')))", {"tok-" + name});
            return session.exec("select status from account.accounts where username = $1", {name}).text(0, 0);
        };
        const auto reason = [&](const std::string& name) {
            return session.exec("select coalesce(status_reason, '') || '|' || coalesce(status_until::text, '') from account.accounts where username = $1", {name}).text(0, 0);
        };
        check(confirmed("Hal", "192.0.2.10") == "active" && confirmed("Hal2", "192.0.2.10") == "active", "two accounts on one address stay active");
        check(confirmed("Hal3", "192.0.2.10") == "suspended", "the third is held");
        check(reason("Hal3").find("support") != std::string::npos && reason("Hal3").find("address") == std::string::npos && reason("Hal3").back() == '|',
              "with a reason that names the support team, no signal and no end: " + reason("Hal3"));
        check(session.exec("select count(*) from account.events e join account.accounts a on a.id = e.account_id where a.username = 'Hal3' and e.kind = 'held'").integer(0, 0) == 1,
              "and an event says so");
        // Failed sign-ins tie nothing: two wrong passwords for Hal and Hal2 from Kai's future address do not make Kai the third there.
        for (const char* name : {"Hal", "Hal2"})
            session.exec("select account.login_failed(a.id, '192.0.2.11'::inet) from account.accounts a where a.username = $1", {name});
        check(confirmed("Kai", "192.0.2.11") == "active", "an address of its own is not held");
        session.exec("update account.accounts set status = 'banned' where id = $1::uuid", {reg("Bad", "192.0.2.20")});
        check(confirmed("Bad2", "192.0.2.20") == "suspended" && reason("Bad2").find("held for review") != std::string::npos, "an address a banned account used holds the next one");
        session.exec("select account.register('Hal4', 'pwhash-marker', null::bytea, '192.0.2.10'::inet, 'open', 'hal4@example.com', 'tok-Hal4')");
        session.exec("select account.admin_account_verify($1::uuid, 'Hal4')", {root});
        check(session.exec("select status from account.accounts where username = 'Hal4'").text(0, 0) == "active", "an administrator's confirmation vouches: no hold");
        std::cout << "  [ok] held for review: the third on an address, and a banned account's address\n";
    } catch (const std::exception& error) {
        std::cerr << "test_account_shared_address: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_account_shared_address: ok\n";
    return 0;
}
