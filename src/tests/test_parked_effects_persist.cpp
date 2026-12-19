// What a server restart keeps of the effects parked for a relog (world/parked_effects.h, features/effects_persist; docs/persistence.md
// "Effects across a relog"). steady_clock means nothing in the next process, so a row holds every time as milliseconds from the moment
// of writing and the way back rebuilds it on the new clock. Proven here, with no database:
//   1. a parked entry written and read back through JSON text (what the jsonb column holds) is the same entry: record (a 64-bit id),
//      stacks, moved stat amounts, tick state, instigator, with the time it had left;
//   2. `Runs`: the time the server was down is taken off, an entry that ran out meanwhile is dropped; `Paused`: the time left is what it
//      was at the stop, however long the server was down and however long the character then waits to log in;
//   3. an offline entry parked long before the stop is written as what it has left at the stop (paused or running);
//   4. a custom item's toggle with no end survives and comes out once; a character with only that still counts as waiting;
//   5. the toggle's login check: only a character that still holds a marked copy of a listed custom item gets it back, at the CURRENT
//      factor (a copy handed on, an item no longer listed or at 1: nothing);
//   6. GameServer's hooks, pinned at their call sites (GameServer needs a live database): the stop parks the connected characters and writes
//      before the position writer stops, the start reads, the departure parks the toggle, the login puts it back.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

#include "features/effects_persist/net/held_custom_item.h"
#include "features/effects_persist/storage/parked_effects_json.h"
#include "world/parked_effects.h"

#define CHECK(condition, message)                                                                    \
    do {                                                                                             \
        if (!(condition)) {                                                                          \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, std::string(message).c_str());   \
            std::abort();                                                                            \
        }                                                                                            \
    } while (0)

namespace {

using aoc::effects_persist::ParkedEffectsJson;
using aoc::world::OfflineClock;
using aoc::world::ParkedEffects;
using aoc::world::StatusEffect;
using Clock = ParkedEffects::Clock;
using std::chrono::minutes;
using std::chrono::seconds;

const Clock::time_point kStart = Clock::time_point(std::chrono::hours(500));
constexpr uint64_t kRecord = 0x5429e8877f8d045fULL;   // above 2^62: the digits must survive the JSON text

StatusEffect meal(Clock::time_point now, std::chrono::seconds left, const std::string& instigator = "10.0.0.1:5000") {
    StatusEffect on;
    on.name = "Consumable_Food_Springroll_Effect";
    on.record = kRecord;
    on.instigator = instigator;
    on.applied = now - minutes(20);
    on.expires = now + left;
    on.stacks = 2;
    on.moved = {{"MagicalMitigationRating", 155.25f}, {"Health", -3.5f}};
    on.tick_seconds = 5;
    on.next_tick = now + seconds(2);
    on.last_tick = now - seconds(3);
    on.ticks = 7;
    on.source_ability = 0x1234;
    on.tags = {"Buff.Food"};
    on.category = "Buff";
    on.pvp_force = true;
    return on;
}

auto always = [](uint64_t) { return true; };

// A character with one meal parked, written at `stop` and read back as a JSON text, `away_ms` later by the database's clock, at `load`.
ParkedEffects::Waiting through_the_table(ParkedEffects& parked, const std::string& character, Clock::time_point stop,
                                         Clock::time_point load, int64_t away_ms) {
    const auto text = ParkedEffectsJson::write(parked, parked.all(stop).at(character), stop).dump();
    return ParkedEffectsJson::read(ParkedEffectsJson::Json::parse(text), load, away_ms);
}

void test_round_trip() {
    ParkedEffects parked;
    parked.park("hero", "10.0.0.1:5000", {meal(kStart, minutes(60))}, always, kStart);
    // A different process: its clock starts elsewhere.
    const auto load = Clock::time_point(std::chrono::hours(3));
    const auto waiting = through_the_table(parked, "hero", kStart, load, 0);
    CHECK(waiting.effects.size() == 1, "the meal is read back");
    const auto& back = waiting.effects[0].effect;
    CHECK(back.record == kRecord, "the 64-bit record id keeps all its digits");
    CHECK(back.name == "Consumable_Food_Springroll_Effect" && back.stacks == 2 && back.ticks == 7 && back.source_ability == 0x1234, "its fields");
    CHECK(back.moved.size() == 2 && back.moved[0].first == "MagicalMitigationRating" && back.moved[0].second == 155.25f &&
              back.moved[1].second == -3.5f,
          "the stat amounts it moved are what it holds down");
    CHECK(back.expires - load == minutes(60) && load - back.applied == minutes(20), "the hour left, the twenty minutes eaten");
    CHECK(back.next_tick - load == seconds(2) && load - back.last_tick == seconds(3), "its tick clock");
    CHECK(back.pvp_force && *back.pvp_force && back.tags == std::vector<std::string>{"Buff.Food"} && back.category == "Buff", "flags and tags");
    CHECK(waiting.effects[0].leaving_key == "10.0.0.1:5000" && back.instigator == "10.0.0.1:5000", "the key it left under");
    // Put back, it is the login's own: the instigator moves to the new connection and the buff has its hour.
    ParkedEffects next;
    next.put("hero", waiting);
    const auto taken = next.take("hero", "10.0.0.9:6000", load);
    CHECK(taken.size() == 1 && taken[0].instigator == "10.0.0.9:6000" && taken[0].expires - load == minutes(60), "taken once with the new key");
    CHECK(!next.waiting("hero"), "and nothing is left waiting");
}

void test_runs_clock() {
    ParkedEffects parked;
    parked.park("hero", "k", {meal(kStart, minutes(60)), [&] { auto on = meal(kStart, minutes(10)); on.record = 7; return on; }()}, always, kStart);
    const auto load = Clock::time_point(std::chrono::hours(1));
    // Down for 30 minutes (the database's clock): the hour has half left, the ten minutes ran out.
    const auto waiting = through_the_table(parked, "hero", kStart, load, 30 * 60 * 1000);
    CHECK(waiting.effects.size() == 1 && waiting.effects[0].effect.record == kRecord, "what ran out while the server was down is dropped");
    CHECK(waiting.effects[0].effect.expires - load == minutes(30), "30 of the 60 minutes are left");
    // Down for two hours: nothing is left, and the character is no longer waiting.
    ParkedEffects next;
    next.put("hero", through_the_table(parked, "hero", kStart, load, 120 * 60 * 1000));
    CHECK(!next.waiting("hero"), "an hour-long buff does not outlive two hours down");
    // A negative away (a clock set back) takes nothing off.
    CHECK(through_the_table(parked, "hero", kStart, load, -5000).effects[0].effect.expires - load == minutes(60), "no negative downtime");
}

void test_paused_clock() {
    ParkedEffects parked;
    parked.set_offline_clock(OfflineClock::Paused);
    parked.park("hero", "k", {meal(kStart, minutes(60))}, always, kStart);
    const auto load = Clock::time_point(std::chrono::hours(1));
    // Down for 5 hours: the time left stays.
    auto waiting = through_the_table(parked, "hero", kStart, load, 5 * 3600 * 1000);
    CHECK(waiting.effects.size() == 1, "a paused entry does not run out while the server is down");
    ParkedEffects next;
    next.set_offline_clock(OfflineClock::Paused);
    next.put("hero", waiting);
    // And not while the character takes its time to log in either: 40 minutes after the start it still has its hour.
    const auto taken = next.take("hero", "k2", load + minutes(40));
    CHECK(taken.size() == 1 && taken[0].expires - (load + minutes(40)) == minutes(60), "the hour left at the stop is the hour at the login");
}

void test_offline_entry_parked_long_ago() {
    // Parked at the character's logout, 20 minutes before the stop: running, it has 40 of its 60 minutes left at the stop.
    {
        ParkedEffects parked;
        parked.park("hero", "k", {meal(kStart, minutes(60))}, always, kStart);
        const auto waiting = through_the_table(parked, "hero", kStart + minutes(20), kStart + minutes(500), 0);
        CHECK(waiting.effects[0].effect.expires - (kStart + minutes(500)) == minutes(40), "running: 40 minutes left at the stop");
    }
    // Paused: it keeps its 60 minutes.
    {
        ParkedEffects parked;
        parked.set_offline_clock(OfflineClock::Paused);
        parked.park("hero", "k", {meal(kStart, minutes(60))}, always, kStart);
        const auto waiting = through_the_table(parked, "hero", kStart + minutes(20), kStart + minutes(500), 0);
        CHECK(waiting.effects[0].effect.expires - (kStart + minutes(500)) == minutes(60), "paused: 60 minutes, as at the logout");
    }
    // Running and already over at the stop: not written, so not read.
    {
        ParkedEffects parked;
        parked.park("hero", "k", {meal(kStart, minutes(10))}, always, kStart);
        CHECK(parked.all(kStart + minutes(20)).empty(), "an entry that ran out before the stop is not written");
    }
}

void test_custom_toggle() {
    ParkedEffects parked;
    const ParkedEffects::CustomXp scroll{0xAB12, 0x5429e8877f8d045fULL};
    parked.park_custom("hero", scroll);
    CHECK(parked.waiting("hero"), "a character with only the toggle is waiting");
    const auto load = Clock::time_point(std::chrono::hours(2));
    const auto waiting = through_the_table(parked, "hero", kStart, load, 9999999);
    CHECK(waiting.effects.empty() && waiting.custom && *waiting.custom == scroll, "it has no end, so the downtime takes nothing of it");
    ParkedEffects next;
    next.put("hero", waiting);
    CHECK(next.waiting("hero") && next.take("hero", "k", load).empty(), "taking the effects leaves it");
    const auto custom = next.take_custom("hero");
    CHECK(custom && *custom == scroll, "taken once");
    CHECK(!next.take_custom("hero") && !next.waiting("hero"), "and then it is gone");
    // Beside a meal: both go through, and the sweep that lets go of a run-out meal keeps the toggle.
    ParkedEffects both;
    both.park("hero", "k", {meal(kStart, minutes(1))}, always, kStart);
    both.park_custom("hero", scroll);
    CHECK(both.all(kStart + minutes(5)).count("hero") == 1 && both.all(kStart + minutes(5)).at("hero").effects.empty(), "the toggle outlives the meal");
    both.forget("hero");
    CHECK(!both.waiting("hero") && both.size() == 0, "forget drops both");
}

std::string read_source(const std::filesystem::path& path) {
    std::ifstream in(path);
    CHECK(in, "cannot read " + path.string());
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

size_t at(std::string_view where, std::string_view what) {
    const auto found = where.find(what);
    if (found == std::string_view::npos) std::fprintf(stderr, "missing: %.*s\n", int(what.size()), what.data());
    CHECK(found != std::string_view::npos, "a call site is missing");
    return found;
}

std::string_view between(std::string_view source, std::string_view first, std::string_view last) {
    const auto begin = at(source, first);
    const auto end = source.find(last, begin);
    CHECK(end != std::string_view::npos, "the end of a function is missing");
    return source.substr(begin, end - begin);
}

void test_held_custom_item() {
    using aoc::effects_persist::held_custom_item;
    constexpr uint64_t kScroll = 0x5429e8877f8d045fULL;
    const std::vector<aoc::items::CustomItem> listed{{"Project Arise", "Scroll of Ascension", kScroll, 10.0}};
    const auto marked = [&](uint64_t base, const std::string& label) {
        aoc::items::ItemInstance item;
        item.id = "i1";
        item.variant.item_id = base;
        item.custom_data.emplace_back(aoc::items::kCustomItemMarker, label);
        return item;
    };
    aoc::items::InventorySnapshot bag;
    bag.backpack[3] = marked(kScroll, "Project Arise");
    const auto* held = held_custom_item(listed, bag, kScroll);
    CHECK(held && held->xp_multiplier == 10.0, "a marked copy in the backpack: the CURRENT entry, so the file's factor, not the one parked");
    CHECK(!held_custom_item(listed, bag, kScroll + 1), "another base item is not it");
    aoc::items::InventorySnapshot gone;
    CHECK(!held_custom_item(listed, gone, kScroll), "a scroll handed on: nothing to put back");
    aoc::items::InventorySnapshot plain;
    plain.backpack[0].variant.item_id = kScroll;   // the retail copy has no marker
    CHECK(!held_custom_item(listed, plain, kScroll), "an unmarked copy does not count");
    aoc::items::InventorySnapshot other;
    other.backpack[0] = marked(kScroll, "Someone Else");
    CHECK(!held_custom_item(listed, other, kScroll), "a marker of another label does not count");
    CHECK(!held_custom_item({}, bag, kScroll), "no longer listed: nothing");
    const std::vector<aoc::items::CustomItem> at_one{{"Project Arise", "Scroll of Ascension", kScroll, 1.0}};
    CHECK(!held_custom_item(at_one, bag, kScroll), "a factor of 1 is no toggle");
}

void test_game_server_glue() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto server = read_source(root / "src/net/game_server/game_server.cpp");
    // The stop parks whoever is connected and writes before the writers stop.
    const auto stop = between(server, "void GameServer::stop() {", "\n}\n");
    const auto native = at(stop, "if (config_.native_mode && !is_relay_mode()) {\n            for (auto& [key, cs] : clients_)");
    const auto parks = at(stop, "park_relog_effects(cs.char_id, key);");
    CHECK(native < parks, "only a native, non-relay process parks and writes");
    CHECK(parks < at(stop, "save_parked_effects();") && at(stop, "save_parked_effects();") < at(stop, "position_writer_.stop();"),
          "the stop parks, writes, then stops the writers");
    at(stop, "!cs.char_id.empty() && !cs.bot");
    // The start reads it back after the crates, once.
    at(server, "restore_dropped_crates();\n    // The buffs parked at the last stop");
    at(server, "if (config_.native_mode && !is_relay_mode()) load_parked_effects();");
    // The departure parks the toggle from the seated character's own consumed items; the login puts it back after the entries.
    const auto park = between(server, "void GameServer::park_relog_effects(", "\n}\n");
    at(park, "parked_effects_.park_custom(character_id, {consumed.ability_id, consumed.item_id});");
    const auto restore = between(server, "void GameServer::restore_parked_effects(", "\n}\n");
    CHECK(at(restore, "put_back(client_key, actor, std::move(entry), now)") < at(restore, "take_custom(cs.char_id)"), "the toggle after the entries");
    // The login's landing is endless, as the use's is.
    const auto persist = read_source(root / "src/net/game_server/parked_effects_persist.cpp");
    at(persist, "landing.endless = true;");
    // The login judges the marker by what the character holds and the config lists now; the rows are taken, not read and cleared.
    CHECK(at(persist, "held_custom_item(custom_items_, *inventory, custom.item_id)") < at(persist, "consumed.xp_multiplier = item->xp_multiplier;"),
          "the factor is the config's");
    at(persist, "parked_effects_store_.take_all()");
    // The migration: the table and its three functions, each granted to the server (roles.sql v_callable, schema.h server_callable_functions).
    const auto schema = read_source(root / "src/storage/postgres/schema.h");
    const auto roles = read_source(root / "tools/db/roles.sql");
    for (const char* function : {"player.parked_effects_replace(jsonb)", "player.parked_effects_take_all()"}) {
        at(schema, std::string("\"") + function + "\"");
        at(roles, std::string("'") + function + "'");
    }
    at(roles, "'player.parked_effects',");
}

}  // namespace

int main() {
    test_round_trip();
    test_runs_clock();
    test_paused_clock();
    test_offline_entry_parked_long_ago();
    test_custom_toggle();
    test_held_custom_item();
    test_game_server_glue();
    std::puts("test_parked_effects_persist: all passed");
    return 0;
}
