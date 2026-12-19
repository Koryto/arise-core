// `ChatCommandTable::add_dev_command`: a command registered through it runs its
// action only when the instance gate is on, and answers the one refusal otherwise.
// This drives the wrapper with counting actions of its own, not GameServer, which
// cannot be built without a database. That the seven test commands (`!bot`,
// `!party`, `!playertrade`, `!arena`, `!worldfeed`, `!reset`, `!clear`) are registered
// through it, and that the console inbox's server request re-checks the gate before it
// seats a bot, is what tools/test_dev_tools_gate.py reads out of game_server_console.inl.
#undef NDEBUG
#include "net/chat_commands.h"

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

int main() {
    const auto arena_file = std::filesystem::temp_directory_path() /
        ("aoc-gated-arena-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    for (const bool enabled : {false, true}) {
        aoc::net::ChatCommandTable table;
        int seated = 0;
        int party = 0;
        int playertrade = 0;
        int feed = 0;
        int reset = 0;
        int cleared = 0;
        table.add_dev_command({"!bot", "", "", [&](const auto&, const auto&) { ++seated; }}, enabled);
        table.add_dev_command({"!party", "", "", [&](const auto&, const auto&) { ++party; }}, enabled);
        table.add_dev_command({"!playertrade", "", "", [&](const auto&, const auto&) { ++playertrade; }}, enabled);
        table.add_dev_command({"!arena", "", "", [&](const auto&, const auto&) {
            std::ofstream out(arena_file);
            out << "arena";
        }}, enabled);
        table.add_dev_command({"!worldfeed", "", "", [&](const auto&, const auto&) { ++feed; }}, enabled);
        table.add_dev_command({"!reset", "", "", [&](const auto&, const auto&) { ++reset; }}, enabled);
        table.add_dev_command({"!clear", "", "", [&](const auto&, const auto&) { ++cleared; }}, enabled);

        std::vector<std::string> replies;
        const auto reply = [&](std::string line) { replies.push_back(std::move(line)); };
        for (const char* line : {"!bot login Cleric 50 X", "!party add X", "!playertrade info",
                                 "!arena set 1 2 3", "!worldfeed on 4", "!reset", "!clear"})
            assert(table.run(line, reply));

        assert(seated == static_cast<int>(enabled));
        assert(party == static_cast<int>(enabled));
        assert(playertrade == static_cast<int>(enabled));
        assert(feed == static_cast<int>(enabled));
        assert(reset == static_cast<int>(enabled));
        assert(cleared == static_cast<int>(enabled));
        assert(std::filesystem::exists(arena_file) == enabled);
        if (enabled) {
            assert(replies.empty());
            std::filesystem::remove(arena_file);
        } else {
            assert(replies.size() == 7);
            for (const auto& line : replies)
                assert(line == "Dev tools are off (start the server with AOC_DEV_TOOLS=1).");
        }
    }
}
