// A server bot sees population creatures, and its quest Collect counts move.
// On develop the population tick required world_bootstrap_complete, so a
// seated bot was never scanned, and settle_story_quests returned at once
// for the same reason. These are the rules that replace that.
#include "net/connection/bot_world_view.h"

#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace {

void test_a_seated_bot_is_scanned_for_population_views() {
    using aoc::net::SeatedConnection;
    using aoc::net::population_views_due;
    // The gap: handshake never finishes, but the bot is standing there.
    const SeatedConnection bot{true, false, true, true};
    assert(population_views_due(bot));
    // A real player at the same point still waits for the handshake.
    const SeatedConnection player{true, false, false, true};
    assert(!population_views_due(player));
    const SeatedConnection player_ready{true, true, false, true};
    assert(population_views_due(player_ready));
    // No position, or not seated: nothing to open a view from.
    const SeatedConnection unplaced{true, false, true, false};
    assert(!population_views_due(unplaced));
    const SeatedConnection not_seated{false, false, true, true};
    assert(!population_views_due(not_seated));
}

void test_a_bots_story_recount_runs_without_the_handshake() {
    using aoc::net::story_recount_due;
    assert(story_recount_due(false, true));
    assert(!story_recount_due(false, false));
    assert(story_recount_due(true, false));
}

std::string file_text(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    assert(in.good());
    return std::string(std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{});
}

// The rules are only a fix if the tick, the heartbeat and the grants call them.
// These pins fail on develop's source, where the skip is still the handshake flag.
void test_the_server_calls_the_rules() {
    const std::string root = AOC_REPO_ROOT;
    const auto population = file_text(root + "/src/net/game_server/monster_population.cpp");
    assert(population.find("population_views_due") != std::string::npos);
    // A bot has no client whose ack history can overflow, so its actor opens are not held for acknowledgements: `room` is true for it whatever the window says; a real
    // player's opens still wait on the window.
    const auto room = population.find("const bool room = cs.bot || cs.world_traffic_ready(client_key);");
    assert(room != std::string::npos);
    assert(population.find("if (!room) continue;", room) != std::string::npos);
    assert(population.find("!cs.world_bootstrap_complete || !cs.position_current") == std::string::npos);

    const auto quests = file_text(root + "/src/net/game_server/story_quests.cpp");
    const auto settle = quests.find("void GameServer::settle_story_quests(");
    assert(settle != std::string::npos);
    const auto settle_body = quests.substr(settle, quests.find("\n}\n", settle) - settle);
    assert(settle_body.find("story_recount_due") != std::string::npos);
    assert(settle_body.find("if (!cs.world_bootstrap_complete) return;") == std::string::npos);

    const auto console = file_text(root + "/src/net/game_server/game_server_console.cpp");
    const auto grant = console.find("nlohmann::json GameServer::grant_item_stacks(");
    assert(grant != std::string::npos);
    const auto grant_body = console.substr(grant, console.find("\n}\n", grant) - grant);
    assert(grant_body.find("notify_gm_item_grant") != std::string::npos);
    // The client's GM item window grants through its own function, not grant_item_stacks.
    const auto window = console.find("std::string GameServer::give_item_to_player(");
    assert(window != std::string::npos);
    const auto window_body = console.substr(window, console.find("\n}\n", window) - window);
    assert(window_body.find("notify_gm_item_grant") != std::string::npos);

    const auto server = file_text(root + "/src/net/game_server/game_server.cpp");
    const auto upkeep = server.find("void GameServer::TestPlayerRelay::upkeep");
    assert(upkeep != std::string::npos);
    const auto upkeep_body = server.substr(upkeep, server.find("\n}\n", upkeep) - upkeep);
    assert(upkeep_body.find("out_ack_seq") != std::string::npos);
    assert(upkeep_body.find("if (cs->bot_watches)") == std::string::npos);

    const auto help = file_text(root + "/src/net/test_player.cpp");
    assert(help.find("Quests and the item store need login stored") != std::string::npos);
}

}  // namespace

int main() {
    test_a_seated_bot_is_scanned_for_population_views();
    test_a_bots_story_recount_runs_without_the_handshake();
    test_the_server_calls_the_rules();
    std::cout << "test_bot_world_view: all passed\n";
    return 0;
}
