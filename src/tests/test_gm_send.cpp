// `!send <player> <shrine | x y z [yaw] | here>`: a quoted name is one word for the command table, and the console's side is pinned at its call
// sites by reading the source (GameServer cannot be built without a database): !send is registered with table.add (it must exist on prod) behind
// run_gm_line's game master refusal, finds the player through party_relay_.player_by_name, and shares !goto's destination parsing.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "net/chat_commands.h"

#define CHECK(condition, message)                                                                    \
    do {                                                                                             \
        if (!(condition)) {                                                                          \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, std::string(message).c_str());   \
            std::abort();                                                                            \
        }                                                                                            \
    } while (0)

namespace {

bool has(const std::string& text, const std::string& what) { return text.find(what) != std::string::npos; }

size_t count(const std::string& text, const std::string& what) {
    size_t n = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) ++n;
    return n;
}

}  // namespace

int main() {
    const std::vector<std::string> quoted = {"!send", "Ann Lee", "here"};
    CHECK((aoc::net::ChatCommandTable::split("!send \"Ann Lee\" here") == quoted), "a quoted name is one word");

    std::ifstream file(std::string(AOC_REPO_ROOT) + "/src/net/game_server/game_server_console.cpp", std::ios::binary);
    CHECK(file.good(), "cannot read game_server_console.cpp");
    const std::string console(std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{});

    const auto gm = console.find("ChatCommandTable GameServer::gm_commands(");
    const auto send = console.find("table.add({\"!send\"");
    CHECK(gm != std::string::npos && send != std::string::npos && send > gm, "!send is not registered with table.add inside gm_commands");
    CHECK(!has(console, "add_dev_command({\"!send\""), "!send must not be gated as a dev command");
    const auto send_end = console.find("table.add(", send + 1);
    const auto send_body = console.substr(send, send_end - send);
    CHECK(has(send_body, "party_relay_.player_by_name("), "!send does not find the player by name");
    CHECK(has(send_body, "goto_destination("), "!send does not use goto_destination");
    const auto go = console.find("table.add({\"!goto\"");
    CHECK(go != std::string::npos && has(console.substr(go, send - go), "goto_destination("), "!goto does not use goto_destination");
    CHECK(count(console, "goto_shrines().matching(") == 1, "the shrine lookup must exist once");
    CHECK(has(send_body, "spdlog::info(\"[GM] {} sends {} to {}\""), "the [GM] log line is missing");
    CHECK(has(console, "GM commands need a game master character") &&
              console.find("GM commands need a game master character") < gm,
          "run_gm_line's game master refusal is gone");
    std::puts("test_gm_send: all passed");
    return 0;
}
