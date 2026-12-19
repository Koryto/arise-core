#ifdef NDEBUG
#undef NDEBUG
#endif
// Real disposable PostgreSQL: per-character ordering and reconnect reads, ASCII-only matching, atomic budget under
// concurrent adds, a deferred COMMIT failure, and character deletion. No database means an explicit CTest skip.
#include "features/chat_ignore/storage/chat_ignore_store.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"

#include <atomic>
#include <barrier>
#include <cassert>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <thread>
#include <vector>

using namespace aoc::storage::pg;

namespace {

const std::string kOwner = "00000000000000000000000000006501";
const std::string kOther = "00000000000000000000000000006502";
const std::string kBudget = "00000000000000000000000000006503";
const std::string kMissing = "000000000000000000000000000065ff";

bool has_sqlstate(const std::exception_ptr& error, const char* state) {
    try {
        if (error) std::rethrow_exception(error);
    } catch (const DatabaseError& failure) {
        return failure.is(state);
    }
    return false;
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_chat_ignore_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 77;
    }
    const aoc::test::OwnDatabase owned(url, "aoc_test_chat_ignore_store");
    Database database(owned.url());
    assert(apply_schema(database) > 0);
    for (const auto& id : {kOwner, kOther, kBudget})
        database.session().exec("insert into player.characters (id, name, class_name, level) values ($1,$2,'Fighter',10)", {id, id});

    ChatIgnoreStore store(database);
    assert(store.load(kOwner).empty() && store.load(kOther).empty() && store.load(kMissing).empty());
    assert(store.set_ignored(kOwner, "Elta", true) == (std::vector<std::string>{"Elta"}));
    assert(store.set_ignored(kOwner, "Other", true) == (std::vector<std::string>{"Elta", "Other"}));
    assert(store.set_ignored(kOwner, "ELTA", true) == (std::vector<std::string>{"Elta", "Other"}));
    assert(store.load(kOther).empty());
    assert(store.set_ignored(kOther, "Elta", true) == (std::vector<std::string>{"Elta"}));
    {
        Database independent_connection_pool(owned.url());
        ChatIgnoreStore reconnected(independent_connection_pool);
        assert(reconnected.load(kOwner) == (std::vector<std::string>{"Elta", "Other"}));
        assert(reconnected.load(kOther) == (std::vector<std::string>{"Elta"}));
    }
    assert(store.set_ignored(kOwner, "missing", false) == (std::vector<std::string>{"Elta", "Other"}));
    assert(store.set_ignored(kOwner, "eLtA", false) == (std::vector<std::string>{"Other"}));
    assert(store.set_ignored(kOwner, "Elta", true) == (std::vector<std::string>{"Other", "Elta"}));
    std::cout << "  [ok] names persist in insertion order per character; add/remove are ASCII-case idempotent\n";

    // UTF-8 is kept byte for byte. Only ASCII letters fold: accented uppercase/lowercase are distinct.
    const std::string upper_accent = "\xc3\x89lta", lower_accent = "\xc3\xa9lta";
    auto names = store.set_ignored(kOwner, upper_accent, true);
    names = store.set_ignored(kOwner, lower_accent, true);
    assert(names == (std::vector<std::string>{"Other", "Elta", upper_accent, lower_accent}));
    assert(store.set_ignored(kOwner, "\xc3\x89LTA", true) == names);
    assert(store.set_ignored(kOwner, "\xc3\x89LTA", false) == (std::vector<std::string>{"Other", "Elta", lower_accent}));
    const std::string quoted = "Name'\"\\,{}";
    names = store.set_ignored(kOwner, quoted, true);
    assert(names.back() == quoted && store.load(kOwner) == names);
    std::cout << "  [ok] non-ASCII spelling and parameterized text survive; non-ASCII case is not folded\n";

    // The table's generated key enforces the same ASCII-only uniqueness, including callers outside this store.
    std::exception_ptr duplicate_error;
    try {
        database.session().exec("insert into player.chat_ignored_characters (character_id, position, name) values ($1,999,'ELTA')", {kOwner});
    } catch (...) { duplicate_error = std::current_exception(); }
    assert(has_sqlstate(duplicate_error, "23505"));
    assert(store.load(kOwner) == names);

    std::exception_ptr missing_error;
    try { store.set_ignored(kMissing, "Elta", true); }
    catch (...) { missing_error = std::current_exception(); }
    assert(missing_error && store.load(kMissing).empty());

    // A deferred database failure happens at COMMIT, after the store has assembled the proposed reply. It must throw,
    // return no authoritative replacement, and retain every row of the old list.
    database.session().exec(
        "create function public.chat_ignore_test_commit_failure() returns trigger language plpgsql as $$"
        " begin if new.name = 'FailCommit' then raise exception 'test commit failure' using errcode = '23514'; end if;"
        " return new; end $$");
    database.session().exec(
        "create constraint trigger chat_ignore_test_commit_failure after insert on player.chat_ignored_characters"
        " deferrable initially deferred for each row execute function public.chat_ignore_test_commit_failure()");
    std::exception_ptr commit_error;
    bool returned = false;
    try {
        store.set_ignored(kOwner, "FailCommit", true);
        returned = true;
    } catch (...) { commit_error = std::current_exception(); }
    assert(!returned && has_sqlstate(commit_error, "23514") && store.load(kOwner) == names);
    database.session().exec("drop trigger chat_ignore_test_commit_failure on player.chat_ignored_characters");
    database.session().exec("drop function public.chat_ignore_test_commit_failure()");
    std::cout << "  [ok] a COMMIT refusal returns no list and leaves the stored list unchanged\n";

    database.session().exec(
        "insert into player.chat_ignored_characters (character_id, position, name) select $1, n, 'Budget' || n::text"
        " from generate_series(1,$2::integer) as n", {kBudget, std::to_string(ChatIgnoreStore::kMaxNames - 1)});
    constexpr int kRacers = 8;
    std::barrier start(kRacers);
    std::atomic<int> accepted{0}, refused{0};
    std::vector<std::exception_ptr> failures(kRacers);
    std::vector<std::thread> threads;
    for (int i = 0; i < kRacers; ++i) {
        threads.emplace_back([&, i] {
            start.arrive_and_wait();
            try {
                const auto committed = store.set_ignored(kBudget, "Racer" + std::to_string(i), true);
                assert(committed.size() == ChatIgnoreStore::kMaxNames);
                ++accepted;
            } catch (const ChatIgnoreLimitReached&) { ++refused; }
            catch (...) { failures[i] = std::current_exception(); }
        });
    }
    for (auto& thread : threads) thread.join();
    for (const auto& failure : failures) if (failure) std::rethrow_exception(failure);
    assert(accepted == 1 && refused == kRacers - 1);
    auto full = store.load(kBudget);
    assert(full.size() == ChatIgnoreStore::kMaxNames);
    assert(store.set_ignored(kBudget, "BUDGET1", true) == full);  // idempotent even at the budget
    const auto removed = full.front();
    full = store.set_ignored(kBudget, removed, false);
    assert(full.size() == ChatIgnoreStore::kMaxNames - 1);
    full = store.set_ignored(kBudget, "Replacement", true);
    assert(full.size() == ChatIgnoreStore::kMaxNames && full.back() == "Replacement");
    std::cout << "  [ok] racing adds serialize at the last place; a duplicate is free and remove permits a new last name\n";

    database.session().exec("delete from player.characters where id = $1", {kOwner});
    assert(store.load(kOwner).empty() && store.load(kOther) == (std::vector<std::string>{"Elta"}));
    assert(database.session().exec("select count(*) from player.chat_ignored_characters where character_id = $1", {kOwner}).integer(0, 0) == 0);
    std::cout << "  [ok] deleting a character cascades only its ignore list\n";
    std::cout << "test_chat_ignore_store: ok (real disposable database)\n";
}
