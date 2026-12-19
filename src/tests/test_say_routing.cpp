// say_listeners (src/features/players/net/say_routing.h, docs/remote-players.md "Chat"): who hears a SAY line.
// The sender, bots, connections still in their world entry, connections with no position and another key of the
// speaker's own character are excluded; the radius is three-dimensional and inclusive at the boundary.
//
// The suite builds with -DNDEBUG, so CHECK aborts in every build.
#include "features/players/net/say_routing.h"
#include "net/connection/client_state.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

using ::ClientState;
using ::ClientTable;
using aoc::net::say_listeners;

static int g_checks = 0;
#define CHECK(condition, message)                                             \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(condition)) {                                                   \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, message); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

namespace {

ClientState& add(ClientTable& clients, const std::string& key, const std::string& char_id, double x, double y = 0,
                 double z = 0) {
    auto& cs = clients.open(key);
    cs.phase = ClientState::CONNECTED;
    cs.world_bootstrap_complete = true;
    cs.char_id = char_id;
    cs.position_current = aoc::net::CharacterPosition{x, y, z};
    return cs;
}

bool heard(const std::vector<std::string>& who, const std::string& key) {
    return std::find(who.begin(), who.end(), key) != who.end();
}

}  // namespace

int main() {
    constexpr double kRadius = 5000;
    {
        ClientTable clients;
        add(clients, "a", "A", 0);
        add(clients, "near", "N", 4000);
        add(clients, "far", "F", 6000);
        auto& bot = add(clients, "bot:Buddy", "B", 100);
        bot.bot = true;   // entered the world like any connection: only `bot` keeps it out
        auto& loading = add(clients, "loading", "L", 100);
        loading.world_bootstrap_complete = false;
        auto& handshake = add(clients, "handshake", "H", 100);
        handshake.phase = ClientState::HANDSHAKE_COMPLETE;
        add(clients, "nopos", "P", 0).position_current.reset();
        add(clients, "a-old", "A", 100);   // a stale key of the speaker's own character

        const auto who = say_listeners(clients, "a", kRadius);
        CHECK(who.size() == 1 && heard(who, "near"), "only the real, entered, positioned player within range hears");
        CHECK(!heard(who, "a"), "not the sender (the echo stays the sender's own)");
        CHECK(!heard(who, "far"), "not beyond the radius");
        CHECK(!heard(who, "bot:Buddy"), "not a bot, even one that finished its world entry");
        CHECK(!heard(who, "loading") && !heard(who, "handshake"), "not a connection that has not finished its world entry");
        CHECK(!heard(who, "nopos"), "not one the server has no position for");
        CHECK(!heard(who, "a-old"), "not a stale key of the speaker's own character");
        std::printf("  [ok] the sender, bots, unentered, unpositioned and stale keys are not listeners\n");
    }

    {
        // The boundary: a listener exactly at the radius hears (inclusive), one centimetre past does not; the
        // distance is three-dimensional.
        ClientTable clients;
        add(clients, "a", "A", 1000, 2000, 300);
        add(clients, "edge", "E", 1000 + kRadius, 2000, 300);
        add(clients, "past", "P", 1000 + kRadius + 1, 2000, 300);
        add(clients, "above", "U", 1000, 2000, 300 + kRadius);
        add(clients, "diagonal", "D", 1000 + 3000, 2000 + 4000, 300);   // 5000 exactly, 3-4-5
        add(clients, "diagonal-past", "G", 1000 + 3001, 2000 + 4000, 300);
        const auto who = say_listeners(clients, "a", kRadius);
        CHECK(heard(who, "edge") && heard(who, "above") && heard(who, "diagonal"), "exactly at the radius is heard, straight up too");
        CHECK(!heard(who, "past") && !heard(who, "diagonal-past"), "one centimetre past is not");
        std::printf("  [ok] the radius is three-dimensional and inclusive\n");
    }

    {
        // A speaker the server has no position for, or no connection at all, is heard by nobody.
        ClientTable clients;
        add(clients, "a", "A", 0).position_current.reset();
        add(clients, "b", "B", 0);
        CHECK(say_listeners(clients, "a", kRadius).empty(), "no position: nobody hears");
        CHECK(say_listeners(clients, "gone", kRadius).empty(), "no such connection: nobody hears");
        std::printf("  [ok] a speaker with no position is heard by nobody\n");
    }

    {
        // The line a listener gets carries the name of the character the server seated, not the client's own
        // say-so: a client that names itself "Spoofed" is still its own character to the others.
        aoc::world::CharacterSnapshot snapshot;
        snapshot.identity.id = "id";
        snapshot.identity.name = "Alice";
        aoc::protocol::emit::ChatMessage message;
        message.subject_name = "Spoofed";
        message.quote = "hello";
        message.category = static_cast<uint8_t>(aoc::protocol::emit::ChatCategory::Say);
        const auto line = aoc::net::say_line(snapshot, message);
        CHECK(line && line->from == "Alice", "the sender's name is the seated character's, not subject_name");
        CHECK(line->message == "hello" && line->category == message.category && !line->gm && line->decoration.empty(),
              "the text and the category are as typed, no GM flag, no decoration");
        CHECK(!aoc::net::say_line(std::nullopt, message), "no character session: nothing to fan out");
        snapshot.identity.name.clear();
        CHECK(!aoc::net::say_line(snapshot, message), "a character with no name: nothing to fan out");
        std::printf("  [ok] a say line is the speaker's seated name, not the client's\n");
    }

    std::printf("test_say_routing: %d checks\n", g_checks);
    return 0;
}
