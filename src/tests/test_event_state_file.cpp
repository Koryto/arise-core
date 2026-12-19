// world-events-state.json (features/dynamic_events/runtime/event_state_file.h), with no server and no database
// (DESIGN.md D8, 2.5): a state written and read back is the same state; world variables are named without case; a
// missing file is an empty state; a file that does not read is an empty state and an error naming it, and can be kept
// aside; the Firebrand lockout's saved run rides in a controller row unchanged. M4c review issue 2: an open run's level
// zone and a (quest, level zone)'s cooldown go and come back; a file without them reads as before. Harbinger H0 review
// (issue 2): a resumed run's row (the Master: its quests, its book, the AreaMapVariables it set) goes and comes back;
// a file without one reads as before, and a state with none writes no key. The Harbinger bar fix: P0_Bar's count (its
// `assault`) goes and comes back, and one an earlier build saved as 0 is put right at the next kill.
#undef NDEBUG
#include "features/dynamic_events/data/world_event_catalog.h"
#include "features/dynamic_events/runtime/event_state_file.h"
#include "features/dynamic_events/runtime/world_quest.h"
#include "tests/event_test_scratch.h"

#include <cassert>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

using namespace aoc::dynamic_events;
using Json = nlohmann::json;

namespace {

const std::string kRoot = AOC_REPO_ROOT;
constexpr uint64_t kLockoutQuest = 0x5429e932a70c04fcULL;
constexpr uint64_t kGoblinQuest = 0x5429e926d94e0000ULL;
constexpr uint64_t kLawlessQuest = 0x5429e89894685eabULL;
constexpr uint64_t kRiverlands = 0x5429e8dfc5d90000ULL;
constexpr double kWallMinusSync = 1781000000;

/// A file of this run's own folder (tests/event_test_scratch.h: copies running at once never share it, and a passing
/// run leaves nothing behind).
std::filesystem::path scratch(const char* name) {
    static const aoc::tests::EventTestScratch run("aoc_test_event_state_file");
    return run.path(name);
}

EventState sample(const WorldEventCatalog& catalog) {
    EventState state;
    state.world_variables["Event_Firebrand_Lockout"] = 1;
    state.world_variables["HarbingerLockout"] = 0;
    state.open_runs.push_back({3, kGoblinQuest, "GoblinGraverobbers", "Slay Gravehide Goblins 4/10", 1781000100.5, std::nullopt});
    state.open_runs.push_back({4, 0x700, "CooldownEvent", "Wait, 1200 s left", 1781000200, 1781003800.25});
    // M4c review issue 2: a run of an event that runs once per level zone carries its level zone (Lawless PvP in
    // Riverlands, in Combat), and its cooldown is kept for that level zone.
    state.open_runs.push_back(
        {7, kLawlessQuest, "NCS_Lawless_PvP_Event", "NCS_Lawless_PvP_Combat", 1781000300, 1781008400, kRiverlands});
    state.zone_not_before[{kLawlessQuest, kRiverlands}] = 1781008400;
    // The Firebrand lockout's run, 30 hours in.
    WorldQuestContext context;
    uint32_t guids = 0;
    context.new_guid = [&guids] { return EventGuid{1, 2, 3, ++guids}; };
    WorldQuestRun run(catalog, kLockoutQuest, context);
    WorldQuestEffects fx;
    run.start(100, fx);
    run.advance(100 + 30 * 3600 + 7, fx);
    state.controllers.push_back({5, "EVT_GBL_RVR_Firebrand_Lockout", "6B4CBB8F47C118A290203184F8AAA896",
                                 run.save(kWallMinusSync)});
    state.not_before[0x700] = 1781003800.25;
    // Harbinger H0 review (issue 2): the Master, resumed whole. Its quests' shape is a controller's (any saved run).
    EventStateResumed master;
    master.run = 6;
    master.event = "GBL_EVT_HAR_Master";
    master.slot = "0B8773AC4EEEB378A8D854B3BA5F9A17";
    master.state = run.save(kWallMinusSync);
    master.book = Json{{"owners", Json::array({Json::array({"0x5429e918d79d0003", "0x5429e918db480006"})})},
                       {"activations", Json{{"x", 1}}},
                       {"slots", Json::array()}};
    master.area_variables["Harbinger_Event_Active"] = 1;
    // Harbinger H3a: its actor state (harbinger::save), kept as the runtime wrote it.
    master.actors = Json{{"start", true}, {"door_closed", false}, {"build_up", 900}, {"build_up_at", 1781001000.5}};
    state.resumed_runs.push_back(master);
    state.next_run = 7;
    return state;
}

void round_trip(const WorldEventCatalog& catalog) {
    const auto state = sample(catalog);
    const auto json = state.to_json();
    assert(json.at("schema_version") == 1 && json.contains("_comment"));
    assert(json.at("open_runs").at(0).at("quest") == "0x5429e926d94e0000");
    assert(!json.at("open_runs").at(0).contains("cooldown_until_wall"));
    assert(json.at("not_before").at("0x0000000000000700") == 1781003800.25);
    // M4c review issue 2: the level zone only where there is one; the zone's cooldown under "<quest>@<level zone>".
    assert(!json.at("open_runs").at(0).contains("level_zone"));
    assert(json.at("open_runs").at(2).at("level_zone") == "0x5429e8dfc5d90000");
    assert(json.at("zone_not_before").at("0x5429e89894685eab@0x5429e8dfc5d90000") == 1781008400);
    // A file an earlier build wrote (no zone_not_before, no level_zone) reads as before.
    auto earlier = json;
    earlier.erase("zone_not_before");
    earlier.at("open_runs").at(2).erase("level_zone");
    earlier.erase("resumed_runs");
    const auto old = EventState::from_json(Json::parse(earlier.dump()));
    assert(old.zone_not_before.empty() && old.open_runs.at(2).level_zone == 0 && old.resumed_runs.empty());
    // Harbinger H0 review (issue 2): the resumed run's row; none, no key.
    assert(json.at("resumed_runs").at(0).at("area_variables").at("Harbinger_Event_Active") == 1);
    assert(json.at("resumed_runs").at(0).at("book").at("activations").at("x") == 1);
    assert(!EventState{}.to_json().contains("resumed_runs"));
    // Harbinger H3a: the row's actors, an optional key: a row with none (an earlier build's) reads null and writes none.
    assert(json.at("resumed_runs").at(0).at("actors").at("build_up_at") == 1781001000.5);
    auto no_actors = json;
    no_actors.at("resumed_runs").at(0).erase("actors");
    const auto before_h3a = EventState::from_json(Json::parse(no_actors.dump()));
    assert(before_h3a.resumed_runs.at(0).actors.is_null() &&
           !before_h3a.to_json().at("resumed_runs").at(0).contains("actors"));
    const auto back = EventState::from_json(Json::parse(json.dump()));
    assert(back == state);
    // Named without case: a criterion's spelling finds the stored one.
    assert(back.world_variables.at("event_firebrand_lockout") == 1);
    assert(back.world_variables.count("HARBINGERLOCKOUT") == 1);
    // The controller's run restores and goes on from hour 30.
    auto resumed = WorldQuestRun::restore(catalog, back.controllers.at(0).state, kWallMinusSync, {});
    assert(resumed.local("Firebrand_Hours") == 30 && !resumed.ended());
    WorldQuestEffects fx;
    resumed.advance(100 + 64 * 3600, fx);
    assert(resumed.ended() && resumed.root().ended_at == 100 + 64 * 3600);
}

void the_file(const WorldEventCatalog& catalog) {
    const auto path = scratch("deeper/world-events-state.json");
    std::error_code ec;
    std::filesystem::remove(path, ec);  // a run before this one may have left it
    EventStateFile file(path);
    assert(file.path() == path);
    // Missing: an empty state, and no error.
    std::string error;
    const auto empty = file.read(&error);
    assert(error.empty() && empty == EventState{} && empty.next_run == 1);
    // Written (its folder made) and read back.
    const auto state = sample(catalog);
    file.write(state);
    assert(std::filesystem::exists(path));
    assert(file.read(&error) == state && error.empty());
    // Written again over itself.
    auto changed = state;
    changed.world_variables["Event_Firebrand_Lockout"] = 0;
    changed.controllers.clear();
    file.write(changed);
    assert(file.read() == changed);
    std::filesystem::remove(path, ec);

    // A file that does not read: an empty state and an error that names it.
    const auto bad = scratch("bad-state.json");
    std::filesystem::create_directories(bad.parent_path(), ec);
    std::ofstream(bad, std::ios::binary) << "{\"schema_version\": 1, \"world_variables\": {";
    error.clear();
    assert(EventStateFile(bad).read(&error) == EventState{});
    assert(!error.empty() && error.find("bad-state.json") != std::string::npos);
    std::ofstream(bad, std::ios::binary) << R"({"schema_version": 2})";
    error.clear();
    assert(EventStateFile(bad).read(&error) == EventState{} && error.find("schema") != std::string::npos);
    std::filesystem::remove(bad, ec);

    // Kept aside: moved to <name>.unreadable-<n>, the first n free; nothing to keep is said so.
    const auto kept_1 = scratch("aside-state.json.unreadable-1"), kept_2 = scratch("aside-state.json.unreadable-2");
    const auto aside = scratch("aside-state.json");
    for (const auto& p : {aside, kept_1, kept_2}) std::filesystem::remove(p, ec);
    error.clear();
    assert(!EventStateFile(aside).set_aside(&error) && error.find("no file to keep") != std::string::npos);
    std::ofstream(aside, std::ios::binary) << "one";
    assert(EventStateFile(aside).set_aside() == kept_1 && !std::filesystem::exists(aside));
    std::ofstream(aside, std::ios::binary) << "two";
    assert(EventStateFile(aside).set_aside() == kept_2);
    std::string text;
    std::getline(std::ifstream(kept_1, std::ios::binary), text);
    assert(text == "one");
    for (const auto& p : {kept_1, kept_2}) std::filesystem::remove(p, ec);
    // A next_run of 0 reads as 1.
    assert(EventState::from_json(Json{{"schema_version", 1}, {"next_run", 0}}).next_run == 1);
}

// The Harbinger bar fix (2026-11-14): P0_Bar's count follows P0's `assault` (the tracker draws the bar from it), and a
// state written and read back keeps it. A file an earlier build wrote, with the count 0 beside assault 20, shows it at
// the next kill.
void p0_bar_count_kept(const WorldEventCatalog& catalog) {
    constexpr uint64_t kP0Quest = 0x5429e918d8650004ULL, kP0Kill = 0x5429e918db160005ULL, kP0Bar = 0x5429e91e2f210011ULL;
    WorldQuestContext context;
    uint32_t guids = 0;
    context.new_guid = [&guids] { return EventGuid{4, 5, 6, ++guids}; };
    WorldQuestRun run(catalog, kP0Quest, context);
    WorldQuestEffects fx;
    run.start(100, fx);
    const auto p0_kill = [](uint64_t objective) { return objective == kP0Kill; };
    for (int i = 1; i <= 100; ++i) assert(run.kill(100 + i, p0_kill, fx));
    assert(run.local("assault") == 20 && run.root().objective(kP0Bar)->count == 20);
    EventState state;
    state.controllers.push_back({8, "GBL_EVT_HAR_MSTR_CORE_P0", "0B8773AC4EEEB378A8D854B3BA5F9A17", run.save(kWallMinusSync)});
    const auto back = EventState::from_json(Json::parse(state.to_json().dump()));
    assert(back == state);
    auto resumed = WorldQuestRun::restore(catalog, back.controllers.at(0).state, kWallMinusSync, context);
    assert(resumed.local("assault") == 20 && resumed.root().objective(kP0Bar)->count == 20);
    assert(resumed.root().objective(kP0Bar)->counting());
    // As an earlier build saved it: P0_Bar's count 0. It stays so until the next kill, which puts it at assault.
    auto earlier = back.controllers.at(0).state;
    bool found = false;
    for (auto& o : earlier.at("quests").at(0).at("objectives"))
        if (o.at("id") == "0x5429e91e2f210011") {
            o["count"] = 0;
            found = true;
        }
    assert(found);
    auto old = WorldQuestRun::restore(catalog, earlier, kWallMinusSync, context);
    assert(old.local("assault") == 20 && old.root().objective(kP0Bar)->count == 0);
    WorldQuestEffects next;
    assert(old.kill(300, p0_kill, next));
    assert(old.local("assault") == 20 && old.root().objective(kP0Bar)->count == 20 && next.changed.count(kP0Quest));
}

}  // namespace

int run_all() {
    const auto catalog = WorldEventCatalog::load(kRoot + "/design");
    round_trip(catalog);
    the_file(catalog);
    p0_bar_count_kept(catalog);
    std::cout << "test_event_state_file: ok\n";
    return 0;
}

int main() {
    try {
        return run_all();
    } catch (const std::exception& e) {
        std::cerr << "test_event_state_file: " << e.what() << "\n";
        return 1;
    }
}
