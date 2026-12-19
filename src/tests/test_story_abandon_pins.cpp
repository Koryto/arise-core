// A story quest's abandon, as far as GameServer has a part in it. GameServer needs a live database, so its part is
// pinned at its call site by reading the source, as test_class_pass_pins does for the class passes.
//
// The decision is not GameServer's: StoryQuestBook::abandoned_with says which quests an abandon takes -- a sub quest
// and the running quest whose objective waits for it go together, since that objective starts it only once -- and
// test_story_quests drives it. What is left (docs/starter-quests.md, "Abandon"):
//
//   * 374's abandon asks the book which quests go with the one it names, and refuses them all -- the named one goes
//     back into the journal -- when one of them cannot be abandoned (bCanAbandon 0);
//   * each one is then abandoned as a single quest always was: out of the book and the store, its quest items taken,
//     its journal deletes and the Abandoned toast sent.
//
// Before, the abandon of a sub quest that a running quest waits for was refused ("cannot be abandoned while ...
// waits for it"), which kept Duty Patrol in the journal for as long as Welcome to the Larder ran.
#include <cassert>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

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

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto quests = read_source(root / "src/net/game_server/story_quests.cpp");
    const auto abandon = between(quests, "bool GameServer::abandon_story_quest(", "// ---- GM commands");

    // The book says which quests go together, the one asked for first.
    const auto together = abandon.find("const auto together = book->abandoned_with(story_catalog(), asked);");
    assert(together != std::string_view::npos);
    // All of them are refused when one cannot be abandoned, before any of them is touched.
    const auto refused = abandon.find("if (!kept || kept->can_abandon) continue;", together);
    const auto back = abandon.find("send_story_items(cs, client_key, {found}, bits);", refused);
    const auto first_gone = abandon.find("book->abandon(id)");
    assert(refused != std::string_view::npos && back != std::string_view::npos && first_gone != std::string_view::npos);
    assert(refused < first_gone && back < first_gone);
    // Each is abandoned as one quest is: store, quest items, journal deletes and the toast, in the loop over them all.
    const auto each = abandon.substr(abandon.find("for (const auto id : together)", refused + 1));
    for (const auto* step : {"const auto gone = book->abandon(id);", "story_store().remove(state->identity.id, gone->quest);",
                             "aoc::world::story_quest_items_leave(*def, \"is abandoned\", fx);",
                             "send_story_removed(cs, client_key, *gone, bits);", "\"Quest_Toast_Abandoned\""})
        assert(each.find(step) != std::string_view::npos);
    // The guard that refused a sub quest's abandon is gone, from the server and from the book.
    assert(abandon.find("waits for it") == std::string_view::npos);
    assert(read_source(root / "src/world/story_quest_state.h").find("waiting_on(") == std::string::npos);

    // Beside abandon in the same !quest: step's count comes only before a name, so `!quest step 0071` names the
    // quest (ChatCommandInvocation::count_before_name, test_chat_commands; #46 round 7).
    const auto step = between(quests, "if (verb == \"step\" || verb == \"done\")", "const auto* quest = pick(");
    assert(step.find("in.count_before_name(1)") != std::string_view::npos);
    assert(step.find("in.number(1)") == std::string_view::npos);
    return 0;
}
