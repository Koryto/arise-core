#ifdef NDEBUG
#undef NDEBUG
#endif
// PlaytimeStore (features/players/storage/playtime_store.h, migration 81): the heartbeat of the characters in the world. A beat within 120 seconds of
// a session's last_seen extends it, a later one starts a new session, an id that is no character is ignored (and an id with a quote and a
// backslash in it does not break the array literal), and the seconds an account has played add up over its characters (account.playtime_seconds,
// account.my_characters). Skipped without AOC_DATABASE_URL, the same as every other Postgres test, and runs in a database of its own.
#include "tests/pg_test_schema.h"
#include "features/players/storage/playtime_store.h"
#include "storage/postgres/schema.h"

#include <cassert>
#include <cstdlib>
#include <iostream>
#include <nlohmann/json.hpp>

using namespace aoc::storage::pg;

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_playtime_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }

    const aoc::test::OwnDatabase schema(url, "aoc_test_playtime_store");
    Database database(schema.url());
    assert(apply_schema(database) >= 81);
    PlaytimeStore store(database);
    const auto count = [&](const std::string& sql) { return database.session().exec(sql).integer(0, 0); };
    const auto sessions = [&](const char* id) { return count(std::string("select count(*) from player.play_sessions where character_id = '") + id + "'"); };

    assert(PlaytimeStore::array_literal({}) == "{}");
    assert(PlaytimeStore::array_literal({"a", "b"}) == "{\"a\",\"b\"}");
    assert(PlaytimeStore::array_literal({"we\"ird\\id"}) == "{\"we\\\"ird\\\\id\"}");
    std::cout << "  [ok] the array literal quotes and escapes\n";

    database.session().exec("insert into player.characters (id, name) values ('c1', 'One'), ('c2', 'Two')");
    store.touch({});
    assert(count("select count(*) from player.play_sessions") == 0);
    store.touch({"c1", "c2", "no-such-character", "we\"ird\\id"});
    assert(sessions("c1") == 1 && sessions("c2") == 1 && count("select count(*) from player.play_sessions") == 2);
    std::cout << "  [ok] a first beat opens a session per character, and ignores what is no character\n";

    // c1 has been in the world for 100 seconds and was last heard 30 seconds ago: the next beat extends the same session.
    database.session().exec("update player.play_sessions set started_at = now() - interval '100 seconds', last_seen = now() - interval '30 seconds' where character_id = 'c1'");
    store.touch({"c1"});
    assert(sessions("c1") == 1 && count("select floor(extract(epoch from last_seen - started_at))::bigint from player.play_sessions where character_id = 'c1'") >= 99);
    std::cout << "  [ok] a beat within 120 seconds extends the session\n";

    // c2 was last heard 500 seconds ago: that session is over, this beat is a new one.
    database.session().exec("update player.play_sessions set started_at = now() - interval '1000 seconds', last_seen = now() - interval '500 seconds' where character_id = 'c2'");
    store.touch({"c2"});
    assert(sessions("c2") == 2);
    std::cout << "  [ok] a beat after a longer silence starts a new session\n";

    // The dev account owns both characters (player.characters.account_id defaults to it): 100 + 500 seconds, give or take the beats' own.
    const auto played = count("select account.playtime_seconds('00000000-0000-0000-0000-000000000001')");
    assert(played >= 599 && played <= 602);
    const auto mine = nlohmann::json::parse(database.session().exec("select account.my_characters('00000000-0000-0000-0000-000000000001')::text").text(0, 0));
    assert(mine.at("characters").size() == 2 && mine.at("characters")[0].at("name") == "One" && mine.at("characters")[0].at("playtime_seconds").get<int>() >= 99 &&
           mine.at("characters")[1].at("playtime_seconds").get<int>() >= 499 && mine.at("playtime_seconds").get<int>() == played && mine.at("playtime_week_seconds").get<int>() == played);
    std::cout << "  [ok] the time adds up over an account's characters\n";

    database.session().exec("delete from player.characters where id = 'c2'");
    assert(sessions("c2") == 0);
    std::cout << "  [ok] a deleted character takes its sessions with it\n";
    return 0;
}
