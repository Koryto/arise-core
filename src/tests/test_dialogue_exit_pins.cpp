// A dialogue's end runs the OnExit of the nodes it showed, as far as GameServer has a part in it. GameServer needs a
// live database, so its part is pinned at the call sites by reading the source, as test_story_offer_pins and
// test_class_pass_pins do; the decision of which actions run is not GameServer's (world/dialogue_exit.h, driven by
// test_dialogue_exit), and test_quest_chains plays the chains with it.
//
// The rule is ours and the user approved it on 2026-10-17 (#46 round 4): no capture shows when retail runs an
// OnExit. What GameServer does for it:
//
//   * `story_node_shown` records every node a dialogue shows in the dialogue's own state (ClientState::
//     DialogueReplication::Active::visited), BEFORE it returns for a node with no OnEnter -- the nodes that carry an
//     OnExit (Villager03_4, Villager02_4) have no OnEnter -- and whether or not the actions that led to the node were
//     held for a QuestComplete window or refused: the node was shown all the same. Every place that shows a node asks
//     it, and none asks only when the Automatic hops of the walk ran;
//   * `close_dialogue`, which every close of a dialogue goes through, takes the visited list out of the dialogue before
//     the dialogue's reset and runs the exits after it, so a completion has no QuestComplete window to hold it
//     (run_story_dialogue_actions asks for an open dialogue) and the reset is on its way to the client first.
#include <cassert>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

// The text from the first occurrence of `first` to the next of `last` after it.
std::string_view between(std::string_view source, std::string_view first, std::string_view last) {
    const auto begin = source.find(first);
    assert(begin != std::string_view::npos);
    const auto end = source.find(last, begin);
    assert(end != std::string_view::npos);
    return source.substr(begin, end - begin);
}

std::string_view trimmed(std::string_view line) {
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
    return line;
}

// Every line of `source` that calls story_node_shown, trimmed (the definition and the comments left out).
std::vector<std::string> calls_of(std::string_view source) {
    std::vector<std::string> out;
    std::istringstream lines{std::string(source)};
    std::string line;
    while (std::getline(lines, line)) {
        const auto text = trimmed(line);
        if (text.find("story_node_shown(") == std::string_view::npos) continue;
        if (text.rfind("//", 0) == 0 || text.rfind("bool GameServer::story_node_shown(", 0) == 0) continue;
        out.emplace_back(text);
    }
    return out;
}

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto quests = read_source(root / "src/net/game_server/story_quests.cpp");
    const auto dialogue = read_source(root / "src/net/game_server/dialogue.cpp");
    const auto state = read_source(root / "src/net/connection/client_state.h");

    // The dialogue's own state keeps the nodes it showed, once each.
    assert(state.find("std::vector<uint64_t> visited;") != std::string::npos);
    assert(state.find("void visit(uint64_t node)") != std::string::npos);

    // The node is visited BEFORE story_node_shown returns for a node with no OnEnter, and before the OnEnter runs.
    const auto shown = between(quests, "bool GameServer::story_node_shown(", "/// Pays a completed quest's reward");
    const auto visit = shown.find("cs.dialogue.active->visit(node_id)");
    const auto early = shown.find("node->on_enter.empty()");
    const auto run = shown.find("run_story_dialogue_actions(");
    assert(visit != std::string_view::npos && early != std::string_view::npos && run != std::string_view::npos);
    assert(visit < early && early < run);

    // Every place that shows a node asks it, and none only when the hops ran: a call that stood under an `if (` was
    // skipped when the Automatic nodes' choices were held or refused, and the node it shows was never visited. The one
    // call under an `if` is the held choice's node, answered after its completion window (visited when it was sent).
    std::vector<std::string> calls = calls_of(quests);
    const auto from_dialogue = calls_of(dialogue);
    calls.insert(calls.end(), from_dialogue.begin(), from_dialogue.end());
    assert(calls.size() == 6);
    size_t plain = 0, under_if = 0;
    for (const auto& call : calls) {
        if (call.rfind("story_node_shown(", 0) == 0) ++plain;
        else if (call.rfind("if (accept && !held && pending.then_node) story_node_shown(", 0) == 0) ++under_if;
    }
    assert(plain == 5 && under_if == 1);
    // The walk's hops are an argument (whether the OnEnter runs), not a condition.
    assert(quests.find("story_node_shown(cs, client_key, instance->response_node,") != std::string::npos);
    assert(quests.find("story_node_shown(cs, client_key, next.response_node, !story_hops_taken(cs, client_key, *landing, npc))") !=
           std::string::npos);
    assert(dialogue.find("story_node_shown(cs, client_key, greeting->response_node,") != std::string::npos);
    assert(dialogue.find("story_node_shown(cs, client_key, step.next.response_node, !held)") != std::string::npos);

    // A closing dialogue: the visited list is taken out of it, the dialogue is reset, and only then do the exits run.
    const auto close = between(dialogue, "bool GameServer::close_dialogue(", "/// Opens dialogue `root` on this connection");
    const auto taken = close.find("std::move(cs.dialogue.active->visited)");
    const auto sent = close.find("send_dialogue(cs, client_key, {}, bits, then)");
    const auto reset = close.find("cs.dialogue.active.reset();");
    const auto exits = close.find("story_dialogue_exited(cs, client_key, visited)");
    assert(taken != std::string_view::npos && sent != std::string_view::npos && reset != std::string_view::npos &&
           exits != std::string_view::npos);
    assert(taken < reset && reset < exits);
    // One reset, so the exits cannot sit between two.
    assert(close.find("cs.dialogue.active.reset();", reset + 1) == std::string_view::npos);

    // What the exits are: the dialogue_exit component's actions, through the handler a node's OnEnter goes through.
    const auto exited = between(quests, "void GameServer::story_dialogue_exited(", "/// Pays a completed quest's reward");
    assert(exited.find("aoc::world::exit_actions(dialogue_catalog(), visited)") != std::string_view::npos);
    assert(exited.find("run_story_dialogue_actions(cs, client_key, actions,") != std::string_view::npos);
    return 0;
}
