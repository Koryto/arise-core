// MoveStream (src/features/players/net/move_stream.h, docs/remote-players.md "Movement"): the velocity between the
// owner's neighbouring moves, from the client's own timestamps. Synthetic move sequences with a fake clock -- there is
// no arrival time in `take`, which is the point: a steady 600 cm/s stays 600 however unevenly the packets arrived.
//
// The suite builds with -DNDEBUG, so CHECK aborts in every build.
#include "features/players/net/move_stream.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using aoc::players::MoveStream;
using aoc::wire::PackedCharacterMove;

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

PackedCharacterMove move_at(double seconds, double x, double y = 0, double z = 100, uint8_t mode = 1, uint8_t input = 1) {
    PackedCharacterMove move;
    const float stamp = static_cast<float>(seconds);
    std::memcpy(&move.timestamp_bits, &stamp, sizeof(stamp));
    move.location = {x, y, z};
    move.movement_mode = mode;
    move.input = input;
    if (input) move.acceleration = {8192.0, 0, 0};
    return move;
}

bool near(double a, double b, double tolerance = 1e-3) { return std::abs(a - b) <= tolerance; }

}  // namespace

int main() {
    {
        MoveStream stream;
        auto first = move_at(100, 0, 0, 100, 18);
        first.on_deck = true;
        first.base_object = 0x5024;
        first.deck_location = {0, 0, 0};
        first.deck_ship_yaw_deg = 90;
        first.deck_base_pitch_deg = 90;
        stream.take(first);
        auto next = first;
        const float stamp = 100.0625f;
        std::memcpy(&next.timestamp_bits, &stamp, sizeof(stamp));
        next.deck_location[0] = 37.5;
        next.location = {1000, 2000, 3000}; // the sailing ship's world movement must not become walking velocity
        stream.take(next);
        const auto velocity = stream.current_velocity();
        CHECK(near(velocity[0], 0) && near(velocity[1], 0) && near(velocity[2], 600),
              "a step along a vertical ladder reports upward velocity, not horizontal velocity or ship movement");
    }
    {
        // The first move has no neighbour: no velocity, and the dirty counter says one move arrived.
        MoveStream stream;
        CHECK(stream.seq == 0, "nothing taken yet");
        stream.take(move_at(100.0, 0));
        CHECK(stream.seq == 1 && !stream.velocity_fresh && stream.velocity[0] == 0, "one move: no velocity");
        CHECK(stream.wants_move() && !stream.airborne(), "input and acceleration: asking to move, on the ground");
        std::printf("  [ok] the first move has no velocity\n");
    }
    {
        // 600 cm/s walked in client time, 0.0625 s apart (exact in a float): 37.5 cm a move, 600 cm/s every time.
        MoveStream stream;
        double x = 0;
        for (int i = 0; i < 200; ++i) {
            stream.take(move_at(100.0 + i * 0.0625, x));
            x += 37.5;
            if (i > 0) CHECK(stream.velocity_fresh && near(stream.velocity[0], 600.0, 1e-6) && stream.velocity[1] == 0,
                             "a steady walk is 600 cm/s in every move");
        }
        CHECK(stream.seq == 200, "one count per move");
        CHECK(near(stream.clock, 100.0 + 199 * 0.0625, 1e-9), "the clock follows the client's timestamps");
        std::printf("  [ok] a steady walk is a steady velocity\n");
    }
    {
        // Not neighbours: no velocity is derived across a gap longer than 0.25 s, a timestamp that did not advance (or by
        // under 8 ms), or a step of more than the client's NoSmoothUpdateDistance -- and the old velocity is then NOT kept:
        // after a stall, a reset or a jump it is not the body's. A pure change of movement mode (a takeoff, a landing) keeps
        // it, the vertical part dropped when the body is on the ground again.
        MoveStream stream;
        stream.take(move_at(100.0, 0));
        stream.take(move_at(100.0625, 37.5));
        CHECK(stream.velocity_fresh && near(stream.velocity[0], 600.0), "a neighbour pair");

        stream.take(move_at(100.0625 + 0.5, 337.5));   // 0.5 s: a stall, not a neighbour
        CHECK(!stream.velocity_fresh && stream.velocity[0] == 0 && stream.seq == 3, "over 0.25 s: no velocity, the old one dropped");
        stream.take(move_at(100.0625 + 0.5 + 0.0625, 375.0));
        stream.take(move_at(stream.timestamp + 0.0625, 412.5));
        CHECK(stream.velocity_fresh && near(stream.velocity[0], 600.0), "the next neighbour pairs derive again");

        const double before = stream.timestamp;
        stream.take(move_at(before, 450.0));   // the same timestamp
        CHECK(!stream.velocity_fresh && stream.velocity[0] == 0, "Delta ts == 0: no velocity");
        stream.take(move_at(before - 50.0, 460.0));   // the client's move clock was reset
        stream.take(move_at(before - 50.0 + 0.0625, 497.5));
        CHECK(stream.velocity_fresh && near(stream.velocity[0], 600.0), "after a reset the pairs derive again");
        stream.take(move_at(stream.timestamp - 1.0, 510.0));
        CHECK(!stream.velocity_fresh && stream.velocity[0] == 0, "Delta ts < 0: no velocity");

        // A takeoff: walking -> falling keeps the horizontal speed; falling -> walking drops the vertical part.
        stream.take(move_at(stream.timestamp + 0.0625, 547.5));
        stream.take(move_at(stream.timestamp + 0.0625, 585.0));
        CHECK(near(stream.velocity[0], 600.0), "walking again");
        stream.take(move_at(stream.timestamp + 0.0625, 622.5, 0, 100, /*mode=*/3));   // walking -> falling
        CHECK(!stream.velocity_fresh && near(stream.velocity[0], 600.0), "a change of movement mode keeps the velocity");
        CHECK(stream.airborne(), "mode 3 is off the ground");
        stream.take(move_at(stream.timestamp + 0.0625, 660.0, 0, 125, 3));   // falling: 25 cm up in 0.0625 s
        CHECK(stream.velocity_fresh && near(stream.velocity[2], 400.0), "the same mode again: derived, vertical too");
        stream.take(move_at(stream.timestamp + 0.0625, 697.5, 0, 125, 1));   // landed
        CHECK(!stream.velocity_fresh && near(stream.velocity[0], 600.0) && stream.velocity[2] == 0, "landing: the vertical speed is dropped");

        stream.take(move_at(stream.timestamp + 0.0625, 697.5 + 1500.0, 0, 100, 1));   // a 15 m step in one move: a teleport
        CHECK(!stream.velocity_fresh && stream.velocity[0] == 0, "a step over 1000 cm is a jump, not a velocity");
        std::printf("  [ok] gaps, resets and jumps leave no velocity; a mode change keeps it, landing drops the vertical part\n");
    }
    {
        // Up a 30 deg slope, walking: the body climbs 21.65 cm a move, but a walking velocity is flat (UE's PhysWalking,
        // MaintainHorizontalGroundVelocity). A climb rate here launched a viewer's falling copy of it every update: the hop
        // players saw running up hill (2026-11-09).
        for (const uint8_t mode : {1, 2, 9, 10}) {
            for (const double rise : {-21.65, 21.65}) {
                MoveStream stream;
                for (int i = 0; i < 6; ++i)
                    stream.take(move_at(100.0 + i * 0.0625, 37.5 * i, 0, 74.7 + rise * i, mode));
                CHECK(stream.velocity_fresh && near(stream.velocity[0], 600.0) && stream.velocity[2] == 0 &&
                      stream.current_velocity()[2] == 0, "every packed walking mode states flat velocity on a slope");
                stream.take(move_at(100.375, 187.5, 0, 74.7 + rise * 5, mode, /*input=*/0));
                CHECK(!stream.wants_move() && !stream.airborne(), "every packed walking mode stops when input stops");

                stream.take(move_at(100.4375, 225, 0, 100, /*mode=*/3));
                stream.take(move_at(100.5, 262.5, 0, 75, /*mode=*/3));
                CHECK(stream.airborne() && near(stream.current_velocity()[2], -400.0), "a real fall keeps vertical velocity");
                stream.take(move_at(100.5625, 300, 0, 74.7, mode));
                CHECK(!stream.airborne() && near(stream.current_velocity()[0], 600.0) && stream.current_velocity()[2] == 0,
                      "landing in every packed walking mode clears the fall's vertical velocity");
            }
        }
        for (const uint8_t mode : {0, 3, 4, 5, 6, 11, 13, 16, 17, 18, 25, 26, 129, 255}) {
            MoveStream stream;
            stream.take(move_at(100.0, 0, 0, 100, mode, /*input=*/0));
            CHECK(stream.airborne(), "non-grounded and custom modes remain airborne, even with walking low bits");
        }
        std::printf("  [ok] every packed walking mode stays flat on slopes and stops; real falls keep vertical velocity\n");
    }
    {
        // A walk, a long gap (a mount ride, five minutes), a walk the other way: the old eastward velocity is not stated.
        MoveStream stream;
        for (int i = 0; i < 5; ++i) stream.take(move_at(100.0 + i * 0.0625, 37.5 * i));
        CHECK(near(stream.velocity[0], 600.0), "walking east");
        stream.take(move_at(100.0 + 300.0, -5000.0));
        CHECK(stream.velocity[0] == 0 && stream.current_velocity()[0] == 0, "after five minutes the first move states no velocity");
        stream.take(move_at(100.0 + 300.0 + 0.0625, -5037.5));
        CHECK(near(stream.velocity[0], -600.0), "and the next pair derives the walk west");
        std::printf("  [ok] a long gap does not carry the old direction\n");
    }
    {
        // Forged or odd timestamps cannot make a velocity the codec refuses or a proxy runs away with.
        MoveStream stream;
        stream.take(move_at(1.0, 0));
        float next = 1.0f;
        std::uint32_t bits;
        std::memcpy(&bits, &next, sizeof(bits));
        ++bits;                                              // one float ulp later
        aoc::wire::PackedCharacterMove forged = move_at(1.0, 999.0);
        forged.timestamp_bits = bits;
        stream.take(forged);
        CHECK(!stream.velocity_fresh && stream.velocity[0] == 0, "a gap of one ulp (1e-7 s) derives nothing: 999 cm over it would be 8e9 cm/s");
        // Just over the minimum gap, a step of 900 cm: 112500 cm/s derived, stated at the cap.
        MoveStream fast;
        fast.take(move_at(10.0, 0));
        fast.take(move_at(10.0 + MoveStream::kMinSpanSeconds * 1.0001, 900.0));
        const auto v = fast.current_velocity();
        CHECK(fast.velocity_fresh && near(std::hypot(v[0], v[1]), MoveStream::kMaxSpeedCmS, 1e-6), "the speed is capped");
        CHECK(MoveStream::kMaxSpeedCmS < 1e7, "and below the codec's limit");
        // Decreasing timestamps: every pair is unusable, and the last velocity does not live on.
        MoveStream falling;
        falling.take(move_at(50.0, 0));
        falling.take(move_at(50.0625, 37.5));
        CHECK(near(falling.current_velocity()[0], 600.0), "a velocity");
        for (int i = 1; i <= 8; ++i) falling.take(move_at(50.0625 - i * 0.01, 37.5));
        CHECK(falling.current_velocity()[0] == 0, "decreasing timestamps leave none");
        // Alternating airborne modes 3 and 4 at one spot: no pair is ever the same mode, so nothing is refreshed, and what
        // was kept expires after kStaleSeconds of the clock.
        MoveStream flap;
        flap.take(move_at(70.0, 0, 0, 100, 3));
        flap.take(move_at(70.0625, 37.5, 0, 100, 3));
        CHECK(near(flap.current_velocity()[0], 600.0), "falling east");
        double stamp = 70.0625;
        int stated = 0;
        for (int i = 0; i < 20; ++i) {
            flap.take(move_at(stamp += 0.0625, 37.5, 0, 100, i % 2 ? 3 : 4));
            stated += flap.current_velocity()[0] != 0;
        }
        CHECK(stated <= 4 && flap.current_velocity()[0] == 0, "alternating modes: the kept velocity expires within the stale window");
        std::printf("  [ok] a one-ulp gap, the speed cap, decreasing timestamps and alternating modes derive nothing lasting\n");
    }
    {
        // The clock never runs backwards: a reset of the client's timestamp advances it by a move's spacing, a stall by the
        // time that passed.
        MoveStream stream;
        stream.take(move_at(1000.0, 0));
        stream.take(move_at(1000.0625, 10));
        const double c = stream.clock;
        stream.take(move_at(3.0, 20));   // reset
        CHECK(near(stream.clock, c + MoveStream::kBackwardStepSeconds, 1e-9), "a reset advances the clock by a move's spacing");
        stream.take(move_at(3.0 + 2.0, 30));   // two seconds of nothing
        CHECK(near(stream.clock, c + MoveStream::kBackwardStepSeconds + 2.0, 1e-9), "a stall advances it by what passed");
        std::printf("  [ok] the proxy clock runs forward through a reset\n");
    }
    {
        // Letting go: acceleration and input arrive as zero together.
        MoveStream stream;
        stream.take(move_at(100.0, 0));
        stream.take(move_at(100.0625, 37.5, 0, 100, 1, /*input=*/0));
        CHECK(!stream.wants_move() && !stream.airborne(), "no input, no acceleration: not asking to move");
        std::printf("  [ok] zero input and acceleration is a player who let go\n");
    }
    {
        // A ship's deck (GameServer::deck_move, docs/boats.md 4.12 "On the deck"): a move the server put in the world from a
        // deck carries the deck, a move in the world clears it; between two moves on the same deck the velocity is the walk on
        // it -- the relative step turned by the ship's facing -- and not the world step, which holds the ship's own motion.
        const auto on_deck = [](double seconds, double rel_x, double rel_y, double world_x, double world_y, double yaw) {
            auto move = move_at(seconds, world_x, world_y);
            move.on_deck = true;
            move.base_object = 0x5000 + 64 + 16;
            move.base_server = 60;
            move.base_randomizer = 0x1234;
            move.base_bone_root = true;
            move.deck_location = {rel_x, rel_y, 441.0};
            move.deck_ship_yaw_deg = yaw;
            return move;
        };
        MoveStream stream;
        stream.take(move_at(100.0, 0));
        CHECK(!stream.deck, "a move in the world stands on no deck");
        // The ship sails +x at 1000 cm/s facing 90 degrees; the walker steps 37.5 cm along the deck's x in 62.5 ms.
        stream.take(on_deck(100.0625, 940.7, -153.6, 50000.0, 0.0, 90.0));
        CHECK(stream.deck && stream.deck->object == 0x5000 + 64 + 16 && stream.deck->server == 60 &&
                  stream.deck->randomizer == 0x1234 && stream.deck->root_bone,
              "the deck's part, as the move named it");
        CHECK(near(stream.deck->relative[0], 940.7) && near(stream.deck->relative[1], -153.6) && near(stream.deck->relative[2], 441.0) &&
                  near(stream.deck->ship_yaw_deg, 90.0),
              "the place on it the client sent, and the ship's facing");
        stream.take(on_deck(100.125, 978.2, -153.6, 50062.5, 37.5, 90.0));
        const auto v = stream.current_velocity();
        CHECK(near(v[0], 0.0, 1e-6) && near(v[1], 600.0) && near(v[2], 0.0, 1e-6),
              "600 cm/s along the deck, turned by the ship's 90 degrees: not the world step's 1000 + 600");
        // Off the deck: the next move in the world clears it, and its step is the world's again.
        stream.take(move_at(100.1875, 50100.0, 37.5));
        CHECK(!stream.deck, "a move in the world clears the deck");
        // A move on another ship's deck is no neighbour of the last one's place on the first.
        stream.take(on_deck(100.25, 0.0, 0.0, 50100.0, 37.5, 0.0));
        stream.deck->object = 0x9000;   // as if it had stood on another ship
        stream.take(on_deck(100.3125, 37.5, 0.0, 50137.5, 37.5, 0.0));
        CHECK(near(stream.current_velocity()[0], 600.0) && stream.deck->object == 0x5000 + 64 + 16,
              "another deck's last place is not a step: the world step is used");
        std::printf("  [ok] a deck move carries its deck, and its velocity is the walk on the deck\n");
    }
    std::printf("test_move_stream: %d checks\n", g_checks);
    return 0;
}
