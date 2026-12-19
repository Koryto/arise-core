// Handle 31 (ReplicatedServerLastTransformUpdateTimeStamp) of a server-made movement update is stamped on the
// connection's own clock (`ClientState::movement_stamp`), never on the server's uptime (`GameServer::world_seconds`).
//
// The client smooths a simulated proxy over the difference between two stamps and rounds its own smoothing clock to a
// float every frame (docs/replicated-movement.md, "Handle 31 is how the client smooths a creature"). A float past 2^18
// steps in 31.25 ms and past 2^19 in 62.5 ms, more than a frame: stamped on uptime, a pet stuttered from the server's
// third day and stood running in place from its sixth, far from where friends saw it (#1749, #1795; release 6f1df8bbd
// ran from 2026-11-27 09:51 UTC, past 2^18 s on 11-30 10:40 and 2^19 s on 12-03 11:26, the reports came 11-30 15:41,
// 12-03, 12-04 and 12-05).
//
//   * the arithmetic: a 60 fps frame moves a float clock at an uptime of 6.5 days not at all, at 3.5 days by a whole
//     31.25 ms step, and on a connection two hours old by the frame;
//   * movement_stamp counts from movement_clock_began;
//   * the pet's and the mount's movement sends (owner and viewers) state handle 31 on movement_stamp, and no
//     world_seconds() is left there.
//
// The suite builds with -DNDEBUG, so CHECK aborts in every build.
#include "net/connection/client_state.h"
#include "source_pins.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

int g_checks = 0;

#define CHECK(condition, message)                                             \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(condition)) {                                                   \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, message); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

// How far a client's float smoothing clock moves in `frames` frames of `dt` seconds, starting at `stamp`.
double smoothing_clock_advance(double stamp, double dt, int frames) {
    float clock = static_cast<float>(stamp);
    const float start = clock;
    for (int i = 0; i < frames; ++i) clock = static_cast<float>(clock + static_cast<float>(dt));
    return static_cast<double>(clock) - static_cast<double>(start);
}

std::string source(const char* relative) {
    return source_pins::without_comments(source_pins::read_source(std::string(AOC_REPO_ROOT) + "/" + relative));
}

bool has(std::string_view text, std::string_view needle) { return text.find(needle) != std::string_view::npos; }

}  // namespace

int main() {
    constexpr double kDay = 86400.0, kFrame = 1.0 / 60.0;
    constexpr int kFrames = 60;   // one second of frames
    // Past 2^19 s the clock stands: the proxy never reaches the update, wherever the server has it.
    CHECK(smoothing_clock_advance(6.5 * kDay, kFrame, kFrames) == 0.0, "an uptime stamp past 2^19 s moves the clock");
    // Past 2^18 s each frame is a whole 31.25 ms step, nearly twice the time that passed: it jerks.
    CHECK(std::abs(smoothing_clock_advance(3.5 * kDay, kFrame, kFrames) - kFrames * 0.03125) < 1e-9,
          "an uptime stamp past 2^18 s steps the clock by other than 31.25 ms a frame");
    // A connection two hours old: the frame's own time, within a percent.
    CHECK(std::abs(smoothing_clock_advance(2 * 3600.0, kFrame, kFrames) - 1.0) < 1e-2,
          "a stamp on the connection's clock does not follow the frames");

    {   // movement_stamp counts from movement_clock_began
        ClientState cs;
        const auto now = std::chrono::steady_clock::now();
        cs.movement_clock_began = now - std::chrono::hours(2);
        CHECK(std::abs(cs.movement_stamp(now) - 7200.0f) < 1e-3f, "movement_stamp is not the connection's age");
        const float step = cs.movement_stamp(now + std::chrono::milliseconds(200)) - cs.movement_stamp(now);
        CHECK(std::abs(step - 0.2f) < 1e-3f, "two stamps 200 ms apart are not 200 ms apart");
    }

    {   // every pet and mount movement send states handle 31 on the connection's clock
        const auto inventory = source("src/features/inventory/net/game_server_inventory.cpp");
        const auto pet_views = source("src/features/combat/net/game_server_pet_effects.cpp");
        const auto pet_hits = source("src/features/combat/net/game_server_pet_hits.cpp");
        const auto ships = source("src/net/game_server/ship_views.cpp");
        const auto creatures = source("src/net/game_server/npc_movement.cpp");
        const std::string uptime = "static_cast<float>(world_seconds())";
        CHECK(!has(inventory, uptime), "a pet or mount update in game_server_inventory.cpp is stamped on uptime");
        CHECK(!has(pet_views, uptime), "a viewer's pet update is stamped on uptime");
        CHECK(!has(pet_hits, uptime), "a grappled pet's update is stamped on uptime");
        for (const char* sender : {"void GameServer::tell_pet_base(", "void GameServer::tell_mount_base("}) {
            const auto body = source_pins::between(ships, sender, "\n}\n", sender);
            CHECK(!has(body, "world_seconds()") && has(body, "cs.movement_stamp()"), sender);
        }
        const auto step = source_pins::between(inventory, "void GameServer::step_pet(", "\n}\n", "step_pet");
        CHECK(has(step, "cs.movement_stamp()"), "step_pet does not stamp its walk on the connection's clock");
        CHECK(has(pet_views, "viewer.movement_stamp()"), "a viewer's pet update is not on the viewer's clock");
        const auto npc = source_pins::between(creatures, "bool GameServer::send_npc_movement(", "\n}\n", "npc");
        CHECK(has(npc, "cs.movement_stamp()"), "a creature's update is not on the connection's clock");
    }

    std::printf("test_movement_stamp: %d checks pass\n", g_checks);
    return 0;
}
