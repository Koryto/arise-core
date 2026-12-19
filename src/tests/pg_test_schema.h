#pragma once
// A database test's own database.
//
// The CI runners' databases outlive a pipeline, and every branch's pipeline
// migrates them (.gitlab-ci.yml). A test that ran apply_schema on the shared
// database met whatever migrations other branches had applied there, and a
// build refuses a database holding a migration it does not know
// (storage/postgres/migration_plan.h): branch 37's three database tests
// aborted on a runner database another branch had taken to version 8.
//
// Tests used to work in a schema of their own (a search_path option on the
// connection). Migration 28 moved the tables into the fixed schemas player,
// item, economy, node, craft, quest and world and sets the search_path of the
// database, so a per-test schema no longer isolates anything: two tests under
// `ctest -j4` would migrate and write the same player.characters. Each test
// instead gets a database of its own on the server AOC_DATABASE_URL names,
// dropped first in case a crashed run left it behind, and dropped again (with
// force, in case a connection is still open) when the test ends. The role needs
// CREATEDB.
//
// By default (`Mode::Migrated`) the database is cloned from a content-addressed
// pre-migrated template (`aoc_test_tpl_<hash>_<base>`) built once per schema
// hash and base database, so hundreds of tests do not each replay every SQL
// migration from scratch. Tests that exercise partial or empty-database
// migrations pass `Mode::Empty` to clone directly from `template0`.
#include "storage/postgres/connection.h"
#include "storage/postgres/money_tag.h"
#include "storage/postgres/schema.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <regex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace aoc::test {

// The ledger row of a test's own money: funding a wallet, a fixture's price. economy.adjust refuses a change without a reason (migration 131),
// and a gm_* one needs its actor.
inline const storage::pg::MoneyTag kSeedMoney{storage::pg::MoneyReason::GmGive, storage::pg::PartyKind::System, {}, "test"};

class OwnDatabase {
public:
    enum class Mode { Migrated, Empty };

    // `name` is the test's name (aoc_test_<subject>). The database is that,
    // lowercased, plus "_" and the name of the database AOC_DATABASE_URL
    // connects to (reduced to [a-z0-9_], cut so the whole is at most 63 bytes,
    // Postgres' limit). Database names are server-global, and the two CI jobs
    // share one server with a base database each (.gitlab-ci.yml): a name from
    // the test alone would have each job drop the other's. Only a name starting
    // with aoc_test_ is ever dropped, so a typo cannot reach a real database.
    OwnDatabase(std::string url, const std::string& name, Mode mode = Mode::Migrated) : base_url_(std::move(url)) {
        const std::string subject = lowered(name);
        if (subject.rfind("aoc_test_", 0) != 0 || subject.size() > 55)
            throw std::invalid_argument("not a test database name: " + name);
        storage::pg::Database admin(base_url_);
        auto session = admin.session();
        const std::string base_slug = slug(current_database(session));
        name_ = subject + "_" + base_slug.substr(0, 63 - subject.size() - 1);
        if (mode == Mode::Empty) {
            drop(session, name_);
            session.exec("create database " + name_ + " template template0");
        } else {
            create_from_migrated_template(session, base_slug);
        }
        url_ = with_database(base_url_, name_);
        // A URL the swap did not reach (a `?dbname=` query parameter, an
        // unencoded `?` in the password) would run the test, and its
        // apply_schema, on the operator's database: refuse before it does.
        try {
            storage::pg::Database check(url_);
            auto probe = check.session();
            if (current_database(probe) != name_)
                throw std::runtime_error("the URL did not switch to " + name_ + "; refusing to touch " +
                                         current_database(probe));
        } catch (...) {
            drop(session, name_);
            throw;
        }
    }
    ~OwnDatabase() {
        try {
            storage::pg::Database admin(base_url_);
            auto session = admin.session();
            drop(session, name_);
        } catch (...) {
            // Left behind, it is dropped at the start of the next run.
        }
    }
    OwnDatabase(const OwnDatabase&) = delete;
    OwnDatabase& operator=(const OwnDatabase&) = delete;

    // Connects to the new database; apply_schema sets its search_path.
    const std::string& url() const { return url_; }
    // The database's name (aoc_test_<test>_<base>), for a test that derives names of its own from it.
    const std::string& name() const { return name_; }
    // The content-addressed template database name when created in `Mode::Migrated` (empty for `Mode::Empty`).
    const std::string& template_name() const { return template_name_; }

    // The same database, every connection running as `role` through SET ROLE at connection start (the startup option
    // -c role=...), so the test's own login is the only one used: a CI server admits no other. The login must be able
    // to SET ROLE to it (a superuser can). Privileges, 42501 and SECURITY DEFINER behave as for a login of that role.
    // `role` is a name of [a-z0-9_] and needs no escaping.
    std::string url_with_role(const std::string& role) const {
        const bool uri = url_.rfind("postgresql://", 0) == 0 || url_.rfind("postgres://", 0) == 0;
        if (!uri) return url_ + " options='-c role=" + role + "'";
        return url_ + (url_.find('?') == std::string::npos ? "?" : "&") + "options=-c%20role%3D" + role;
    }

private:
    static uint64_t fnv1a_step(uint64_t hash, const void* data, size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < size; ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ULL;
        }
        return hash;
    }

    static uint64_t fnv1a64(const std::string& text) {
        return fnv1a_step(14695981039346656037ULL, text.data(), text.size());
    }

    static std::string migrations_digest12() {
        uint64_t hash = 14695981039346656037ULL;
        const unsigned char sep = 0xff;
        const unsigned char end = 0x00;
        for (const auto& migration : storage::pg::migrations()) {
            const std::string mod = storage::pg::migration_module_of(migration);
            hash = fnv1a_step(hash, mod.data(), mod.size());
            hash = fnv1a_step(hash, &sep, 1);
            const int32_t ver = migration.version;
            hash = fnv1a_step(hash, &ver, sizeof(ver));
            hash = fnv1a_step(hash, &sep, 1);
            if (migration.statements)
                hash = fnv1a_step(hash, migration.statements, std::strlen(migration.statements));
            hash = fnv1a_step(hash, &end, 1);
        }
        char buf[17];
        std::snprintf(buf, sizeof(buf), "%012llx", static_cast<unsigned long long>(hash & 0xffffffffffffULL));
        return std::string(buf, 12);
    }

    static bool ends_with(const std::string& text, const std::string& suffix) {
        return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
    }

    void create_from_migrated_template(storage::pg::Session& session, const std::string& base_slug) {
        constexpr size_t kPrefixLen = 13;  // "aoc_test_tpl_" / "aoc_test_tmp_"
        constexpr size_t kDigestLen = 12;
        const std::string digest = migrations_digest12();
        const std::string suffix = "_" + base_slug.substr(0, std::min<size_t>(base_slug.size(), 63 - kPrefixLen - kDigestLen - 1));
        const std::string tpl = "aoc_test_tpl_" + digest + suffix;
        const std::string tpl_tmp = "aoc_test_tmp_" + digest + suffix;
        template_name_ = tpl;

        // Serialize template creation and `CREATE DATABASE ... TEMPLATE` per base database so
        // concurrent `ctest` jobs neither race to migrate the template nor collide with SQLSTATE 55006.
        const int64_t lock_key = static_cast<int64_t>(fnv1a64("aoc_test_tpl_lock:" + base_slug));
        session.exec("select pg_advisory_lock(" + std::to_string(lock_key) + ")");
        struct UnlockGuard {
            storage::pg::Session& session;
            int64_t key;
            ~UnlockGuard() {
                try { session.exec("select pg_advisory_unlock(" + std::to_string(key) + ")"); }
                catch (const std::exception&) {}
            }
        } unlock_guard{session, lock_key};

        const bool exists = session.exec("select exists(select 1 from pg_database where datname = $1)", {tpl}).boolean(0, 0);
        if (!exists) {
            // Drop older schema templates for this base database so stale templates never pile up in tmpfs.
            const auto stale = session.exec(
                "select datname from pg_database where datname like 'aoc_test_tpl_%' or datname like 'aoc_test_tmp_%'");
            for (int row = 0; row < stale.rows(); ++row) {
                const std::string old = stale.text(row, 0);
                if (old != tpl && old.size() == kPrefixLen + kDigestLen + suffix.size() && ends_with(old, suffix))
                    drop(session, old);
            }
            drop(session, tpl_tmp);
            session.exec("create database " + tpl_tmp + " template template0");
            try {
                {
                    storage::pg::Database tmp_db(with_database(base_url_, tpl_tmp));
                    storage::pg::apply_schema(tmp_db);
                }
                for (int attempt = 1;; ++attempt) {
                    try {
                        session.exec("alter database " + tpl_tmp + " rename to " + tpl);
                        break;
                    } catch (const storage::pg::DatabaseError& error) {
                        if (!error.is("55006") || attempt == 20) throw;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                }
            } catch (...) {
                try { drop(session, tpl_tmp); } catch (...) {}
                throw;
            }
        }

        drop(session, name_);
        for (int attempt = 1;; ++attempt) {
            try {
                session.exec("create database " + name_ + " template " + tpl);
                break;
            } catch (const storage::pg::DatabaseError& error) {
                if (!error.is("55006") || attempt == 20) throw;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        // `CREATE DATABASE ... TEMPLATE` does not copy `pg_db_role_setting` entries (such as migration 28's
        // `ALTER DATABASE ... SET search_path`). Copy them dynamically so the clone matches a fresh migration.
        const auto settings = session.exec(
            "select unnest(s.setconfig) from pg_db_role_setting s "
            "join pg_database d on d.oid = s.setdatabase "
            "where d.datname = $1 and s.setrole = 0",
            {tpl});
        for (int row = 0; row < settings.rows(); ++row) {
            const std::string entry = settings.text(row, 0);
            const size_t eq = entry.find('=');
            if (eq == std::string::npos || eq == 0) continue;
            const std::string key = entry.substr(0, eq);
            const std::string val = entry.substr(eq + 1);
            try {
                session.exec("alter database " + name_ + " set " + key + " = " + val);
            } catch (const storage::pg::DatabaseError&) {
                // Connection::use_default_search_path sets search_path per session too.
            }
        }
    }

    // `with (force)` refuses (42501) when a backend on the database belongs to a role this login cannot signal: an
    // autovacuum worker still busy with the previous run's database has none (Windows pipeline 1460,
    // test_combat_delivery_fighter and _mystic). It is gone within moments, so the drop is tried again for up to
    // five seconds before the error stands.
    static void drop(storage::pg::Session& session, const std::string& name) {
        for (int attempt = 1;; ++attempt) {
            try {
                session.exec("drop database if exists " + name + " with (force)");
                return;
            } catch (const storage::pg::DatabaseError& error) {
                if (!error.is("42501") || attempt == 20) throw;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }

    static std::string current_database(storage::pg::Session& session) {
        const auto rows = session.exec("select current_database()");
        return rows.text(0, 0);
    }

    static std::string lowered(std::string text) {
        for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return text;
    }
    static std::string slug(std::string text) {
        text = lowered(std::move(text));
        for (char& c : text)
            if (!std::isdigit(static_cast<unsigned char>(c)) && !(c >= 'a' && c <= 'z')) c = '_';
        return text;
    }

    // AOC_DATABASE_URL is "a libpq connection string or URI"
    // (storage/postgres/connection.h): in a postgresql:// URI the database is
    // the first path segment after the authority, in a keyword/value string
    // the `dbname` keyword (a later one wins, so it is appended when absent).
    static std::string with_database(const std::string& url, const std::string& database) {
        const bool uri = url.rfind("postgresql://", 0) == 0 || url.rfind("postgres://", 0) == 0;
        if (!uri) {
            static const std::regex dbname(R"(\bdbname\s*=\s*('([^'\\]|\\.)*'|\S+))");
            if (std::regex_search(url, dbname)) return std::regex_replace(url, dbname, "dbname=" + database);
            return url + " dbname=" + database;
        }
        const size_t authority = url.find("://") + 3;
        const size_t query = url.find('?', authority);
        const size_t path = url.find('/', authority);
        const size_t end = query == std::string::npos ? url.size() : query;
        if (path == std::string::npos || path > end) return url.substr(0, end) + "/" + database + url.substr(end);
        return url.substr(0, path + 1) + database + url.substr(end);
    }

    std::string base_url_;
    std::string name_;
    std::string template_name_;
    std::string url_;
};

}  // namespace aoc::test
