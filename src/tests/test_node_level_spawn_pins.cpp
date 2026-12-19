// The node level's way to the spawn worker runs through GameServer, which
// needs a live database, so its three call sites are pinned by reading the
// source (as test_class_pass_pins.cpp does), and the shipped tuning file is
// read for what it turns on. What the worker does with a level is
// test_gatherable_spawns.cpp's (docs/gathering-wire.md "Node level and T2/T3
// spawns").
#include "world/gathering/gathering_tuning.h"
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace {

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    // A Windows checkout holds CRLF; the pins below are written against LF.
    auto text = contents.str();
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
}

std::string_view between(std::string_view source, std::string_view first, std::string_view last) {
    const auto begin = source.find(first);
    assert(begin != std::string_view::npos);
    const auto end = source.find(last, begin);
    assert(end != std::string_view::npos);
    return source.substr(begin, end - begin);
}

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto server = read_source(root / "src/net/game_server/game_server.cpp");

    // A node's new level goes on to the worker.
    const auto relay = between(server, "void GameServer::NodeLevelRelay::level_changed(", "\n}\n");
    assert(relay.find("service().node_level_changed(node_guid, new_level)") != std::string_view::npos);

    // The worker is seeded with the stored levels before its thread starts, so a restored world re-rolls nothing.
    const auto init = between(server, "void GameServer::initialize_gatherable_spawns() {", "\n}\n");
    const auto seed = init.find("service().seed_node_levels(node_levels_.levels())");
    const auto start = init.find("gatherable_spawn_runtime_->start(");
    assert(seed != std::string_view::npos && start != std::string_view::npos && seed < start);
    // And reads a gatherable's tier through the leveling catalog's certifications.
    assert(init.find("leveling.tier_of(certification_id)") != std::string_view::npos);
    // And follows the settlements' levels only: the Open Ocean's zone is a box round the whole world.
    const auto follow = init.find("service().follow_settlements(");
    const auto settlements =
        init.find("city_node_catalog().settlements_on_map(aoc::net::world_state::NodeLevelService::kMap)");
    assert(follow != std::string_view::npos && settlements != std::string_view::npos);
    assert(follow < settlements && settlements < start);

    // ... and only once the minimum level has raised the nodes below it.
    const auto raise = server.find("node_levels_.raise_to_minimum(");
    const auto call = server.find("\n    initialize_gatherable_spawns();");
    assert(raise != std::string::npos && call != std::string::npos && raise < call);

    // A queued level wakes the worker; without it the change waits out the sleep.
    const auto service = read_source(root / "src/net/gathering/gatherable_spawns.cpp");
    const auto wait = between(service, "void GatherableSpawnService::run(", "\n}\n");
    assert(wait.find("!pending_node_levels_.empty()") != std::string_view::npos);

    // The shipped file turns the rule on for T2 and T3, and for nothing else.
    const auto shipped = aoc::world::GatheringTuning::load(root / "config/gathering-tuning.json");
    const auto& bonus = shipped.node_level_spawn_bonus;
    assert(bonus.applies_to(2) && bonus.applies_to(3));
    assert(!bonus.applies_to(1) && !bonus.applies_to(4) && !bonus.applies_to(5));
    assert(bonus.multipliers(2)[0] == 1.0 && bonus.multipliers(3)[0] == 1.0);  // Wilderness stays retail
    // The size docs/gathering-wire.md gives: half as much again under a Village, twice under a Metropolis.
    assert(bonus.multipliers(2)[3] == 1.5 && bonus.multipliers(3)[3] == 1.5);
    assert(bonus.multipliers(2)[6] == 2.0 && bonus.multipliers(3)[6] == 2.0);
    assert(!shipped.rarity_quality_floor.enabled && !shipped.rare_spawn_quota_scale.enabled);

    std::cout << "node level spawn pins passed\n";
    return 0;
}
