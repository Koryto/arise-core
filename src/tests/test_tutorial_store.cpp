#ifdef NDEBUG
#undef NDEBUG
#endif
#include "features/tutorials/storage/tutorial_store.h"
#include "features/tutorials/wire/tutorial_codec.h"
#include "storage/postgres/character_store.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"
#include <atomic>
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <numeric>
#include <set>
#include <stdexcept>
#include <thread>

using namespace aoc::storage::pg;
int main() {
    const auto* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) { std::cout << "SKIP: AOC_DATABASE_URL is not set\n"; return 0; }
    aoc::test::OwnDatabase owned(url, "aoc_test_tutorial_store");
    Database database(owned.url());
    assert(apply_schema(database) >= 125);
    CharacterStore characters(database);
    for (const auto* id : {"tutorial-a", "tutorial-b", "tutorial-full"}) {
        CharacterRecord record;
        record.id = id; record.name = id; record.world_id = "tutorial-test";
        record.class_name = "Bard"; record.race_name = "Kaelar"; record.gender_name = "Female";
        record.create_info_hex = "00"; record.level = 1;
        characters.save(record);
    }
    aoc::tutorials::TutorialStore store(database);
    assert(store.load("tutorial-a").empty());
    assert(store.complete("tutorial-a", {17, 9, 17, 0, -1}) == std::vector<int64_t>({17, 9}));
    assert(store.complete("tutorial-a", {9, 25, 18}) == std::vector<int64_t>({17, 9, 25, 18}));
    assert(store.load("tutorial-b").empty());
    {
        aoc::tutorials::TutorialStore restarted(database);
        assert(restarted.load("tutorial-a") == std::vector<int64_t>({17, 9, 25, 18}));
    }
    // Two writers merge their distinct ids and retain one copy of their shared id.
    std::atomic<int> errors{0};
    std::thread a([&] { try { store.complete("tutorial-b", {101, 103}); } catch (...) { ++errors; } });
    std::thread b([&] { try { store.complete("tutorial-b", {102, 103}); } catch (...) { ++errors; } });
    a.join(); b.join();
    const auto raced = store.load("tutorial-b");
    assert(errors == 0 && raced.size() == 3 && std::set<int64_t>(raced.begin(), raced.end()) == std::set<int64_t>({101, 102, 103}));
    std::vector<int64_t> almost(aoc::tutorials::kMaxCompleted - 1);
    std::iota(almost.begin(), almost.end(), int64_t{1});
    assert(store.complete("tutorial-full", almost) == almost);
    bool refused = false;
    try { store.complete("tutorial-full", {9000, 9001}); } catch (const std::length_error&) { refused = true; }
    assert(refused && store.load("tutorial-full") == almost);
    assert(store.complete("tutorial-full", {9000}).size() == aoc::tutorials::kMaxCompleted);
    // A later insert fails: the prefix in that same report must roll back as well.
    {
        auto session = database.session();
        session.exec_script("create function player.refuse_tutorial() returns trigger language plpgsql as $$ begin "
                            "if new.ftue_id = 9999 then raise exception 'test refusal'; end if; return new; end $$;"
                            "create trigger refuse_tutorial before insert on player.character_completed_ftues "
                            "for each row execute function player.refuse_tutorial();");
    }
    const auto before = store.load("tutorial-a");
    refused = false;
    try { store.complete("tutorial-a", {7777, 9999}); } catch (const DatabaseError&) { refused = true; }
    assert(refused && store.load("tutorial-a") == before);
    characters.remove("tutorial-a");
    assert(store.load("tutorial-a").empty()); // Character removal cascades, without touching another character.
    assert(store.load("tutorial-b") == raced);
    assert(apply_schema(database) >= 125);
}
