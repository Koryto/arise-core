// FallTracker (src/features/players/net/fall_tracker.h, docs/fall-damage.md): retail's fall tick rebuilt from the
// owner's own moves. Synthetic falls under the pawn's gravity (980 x 2.5 cm/s^2, clamped at 4000 cm/s) sampled every
// 60 ms with float client timestamps, the way a ServerMovePacked carries them.
//
// CHECK aborts in every build.
#include "features/players/net/fall_tracker.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <vector>

using aoc::players::FallLanding;
using aoc::players::FallTracker;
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

constexpr uint8_t kWalking = 1, kFalling = 3, kSwimming = 4, kFlying = 5, kNone = 0;
constexpr double kG = FallTracker::kGravityCmS2;
constexpr double kTerminal = FallTracker::kTerminalVelocityCmS;
constexpr double kStep = 0.06;

PackedCharacterMove move_at(double seconds, double x, double z, uint8_t mode) {
    PackedCharacterMove move;
    const float stamp = static_cast<float>(seconds);
    std::memcpy(&move.timestamp_bits, &stamp, sizeof(stamp));
    move.location = {x, 0.0, z};
    move.movement_mode = mode;
    return move;
}

// Height t seconds after leaving z0 going up at `up` cm/s, under the pawn's gravity, the vertical speed clamped at
// terminal (UE's NewFallVelocity clamps the component along gravity).
double height(double z0, double up, double t, double g = kG, double terminal = kTerminal) {
    const double reach = (up + terminal) / g;   // when the downward speed reaches terminal
    if (t <= reach) return z0 + up * t - 0.5 * g * t * t;
    return z0 + up * reach - 0.5 * g * reach * reach - terminal * (t - reach);
}

struct Run {
    std::vector<FallLanding> landings;
    double t = 100.0;   // the client's move clock, seconds
    double x = 0.0;
};

void feed(FallTracker& tracker, Run& run, const PackedCharacterMove& move) {
    if (auto landing = tracker.observe(move)) run.landings.push_back(*landing);
}

void walk(FallTracker& tracker, Run& run, double z, int moves = 3) {
    for (int i = 0; i < moves; ++i) {
        feed(tracker, run, move_at(run.t, run.x, z, kWalking));
        run.t += kStep;
        run.x += 36.0;
    }
}

// Leaves z0 going up at `up`, falls to `ground`, and lands there on the move after the body passed it. The last
// walking move stands at the edge at the takeoff's instant. Falls in `mode` until then; ends in `end_mode`.
void fall(FallTracker& tracker, Run& run, double z0, double up, double ground, uint8_t end_mode = kWalking,
          double g = kG, double terminal = kTerminal) {
    feed(tracker, run, move_at(run.t, run.x, z0, kWalking));
    const double t0 = run.t;
    for (int i = 1;; ++i) {
        run.t = t0 + i * kStep;
        run.x += 36.0;
        const double z = height(z0, up, i * kStep, g, terminal);
        if (z <= ground) {
            feed(tracker, run, move_at(run.t, run.x, ground, end_mode));
            break;
        }
        feed(tracker, run, move_at(run.t, run.x, z, kFalling));
    }
    run.t += kStep;
}

bool near(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }

// The downward speed at the last falling move `fall` sends before the ground: what retail's fall tick holds as
// FallingVelocity when its landing tick comes (it writes it only while MOVE_Falling, protocol-ref).
double last_falling_speed(double z0, double up, double ground, double g = kG, double terminal = kTerminal) {
    int i = 1;
    while (height(z0, up, (i + 1) * kStep, g, terminal) > ground) ++i;
    return std::min(terminal, g * i * kStep - up);
}

}  // namespace

int main() {
    // A walk off a 25 m ledge: one landing, 2500 cm, none of it at terminal. The ground is reached at 3500 cm/s
    // (sqrt(2 * 2450 * 2500)), but the speed priced is the last falling move's, 1.38 s in: 3381 cm/s.
    {
        FallTracker tracker;
        Run run;
        walk(tracker, run, 2500.0);
        fall(tracker, run, 2500.0, 0.0, 0.0);
        walk(tracker, run, 0.0);
        CHECK(run.landings.size() == 1, "a 25 m walk-off lands once");
        const auto& l = run.landings[0];
        CHECK(near(l.distance_cm, 2500.0, 3.0), "a 25 m walk-off falls 2500 cm");
        CHECK(near(last_falling_speed(2500.0, 0.0, 0.0), 3381.0, 0.5), "the last falling move of 25 m, at 1.38 s");
        CHECK(near(-l.velocity_cm_s[2], 3381.0, 3.0), "a 25 m walk-off is priced at its last falling move's 3381 cm/s");
        CHECK(-l.velocity_cm_s[2] < 3500.0, "not at the speed it reaches the ground with");
        CHECK(l.terminal_seconds == 0.0, "a 25 m fall never reaches terminal velocity");
        CHECK(near(l.start_z, 2500.0, 3.0) && l.end_z == 0.0, "it starts at the edge and ends on the ground");
        CHECK(!tracker.falling(), "and is over");
    }
    // A jump of 1 m (700 cm/s up) off a 12 m ledge: the fall starts at the apex, 1300 cm above the landing.
    {
        FallTracker tracker;
        Run run;
        walk(tracker, run, 1200.0);
        fall(tracker, run, 1200.0, std::sqrt(2.0 * kG * 100.0), 0.0);
        CHECK(run.landings.size() == 1, "a jump lands once");
        CHECK(near(run.landings[0].start_z, 1300.0, 3.0), "a jump's fall starts at its apex");
        CHECK(near(run.landings[0].distance_cm, 1300.0, 3.0), "a 1 m jump off 12 m falls 13 m");
        const double last = last_falling_speed(1200.0, std::sqrt(2.0 * kG * 100.0), 0.0);
        CHECK(near(-run.landings[0].velocity_cm_s[2], last, 0.01 * last),
              "and is priced at its last falling move's speed");
        CHECK(-run.landings[0].velocity_cm_s[2] < std::sqrt(2.0 * kG * 1300.0), "which is below the ground's");
    }
    // 60 m: terminal after 1.633 s and 32.65 m, the last 27.35 m at 4000 cm/s, 0.684 s.
    {
        FallTracker tracker;
        Run run;
        walk(tracker, run, 6000.0);
        fall(tracker, run, 6000.0, 0.0, 0.0);
        CHECK(run.landings.size() == 1, "a 60 m fall lands once");
        const auto& l = run.landings[0];
        const double expected = (6000.0 - kTerminal * kTerminal / (2.0 * kG)) / kTerminal;
        CHECK(near(expected, 0.684, 0.001), "the 60 m fall's own arithmetic");
        CHECK(near(l.terminal_seconds, expected, 0.02), "a 60 m fall spends 0.684 s at terminal");
        CHECK(l.terminal_seconds <= expected + 0.06, "and is never far over it");
        CHECK(-l.velocity_cm_s[2] == kTerminal, "and lands at terminal velocity");
        CHECK(near(l.distance_cm, 6000.0, 3.0), "falls 60 m");
    }
    // Into water, or into flight: no landing, and the next landing measures its own fall, not the old start.
    for (const uint8_t end : {kSwimming, kFlying}) {
        FallTracker tracker;
        Run run;
        walk(tracker, run, 3000.0);
        fall(tracker, run, 3000.0, 0.0, 500.0, end);
        CHECK(run.landings.empty(), "a fall into water or flight is no landing");
        CHECK(!tracker.falling(), "and no fall is left under way");
        feed(tracker, run, move_at(run.t, run.x, 500.0, kWalking));
        run.t += kStep;
        fall(tracker, run, 500.0, 0.0, 0.0);
        CHECK(run.landings.size() == 1 && near(run.landings[0].distance_cm, 500.0, 3.0),
              "the next landing is its own 5 m, not the 30 m before the water");
    }
    // Into MOVE_None (only a server placement puts a client there): no landing. Nor after a reset mid-fall.
    {
        FallTracker tracker;
        Run run;
        walk(tracker, run, 3000.0);
        fall(tracker, run, 3000.0, 0.0, 0.0, kNone);
        CHECK(run.landings.empty(), "a fall into MOVE_None is no landing");
        walk(tracker, run, 0.0);
        CHECK(run.landings.empty(), "nor is the walk after it");
    }
    {
        FallTracker tracker;
        Run run;
        walk(tracker, run, 3000.0);
        feed(tracker, run, move_at(run.t, run.x, 3000.0, kWalking));
        const double t0 = run.t;
        for (int i = 1; i <= 15; ++i) feed(tracker, run, move_at(t0 + i * kStep, run.x, height(3000.0, 0.0, i * kStep), kFalling));
        CHECK(tracker.falling(), "falling before the reset");
        tracker.reset();
        CHECK(!tracker.falling(), "a reset ends the fall");
        run.t = t0 + 16 * kStep;
        feed(tracker, run, move_at(run.t, run.x, height(3000.0, 0.0, 16 * kStep), kWalking));
        CHECK(run.landings.empty(), "a reset mid-fall lands nothing");
    }
    // The client's move clock resets mid-fall (its timestamps start again near zero): still one landing, all of it.
    {
        FallTracker tracker;
        Run run;
        walk(tracker, run, 2500.0);
        feed(tracker, run, move_at(run.t, run.x, 2500.0, kWalking));
        const double t0 = run.t;
        double clock = run.t;
        for (int i = 1;; ++i) {
            clock = i == 20 ? 0.5 : clock + kStep;
            const double z = height(2500.0, 0.0, i * kStep);
            if (z <= 0.0) {
                feed(tracker, run, move_at(clock, run.x, 0.0, kWalking));
                break;
            }
            feed(tracker, run, move_at(clock, run.x, z, kFalling));
        }
        (void)t0;
        CHECK(run.landings.size() == 1, "a fall across a clock reset lands once");
        CHECK(near(run.landings[0].distance_cm, 2500.0, 3.0), "with the whole 25 m");
    }
    // A 0.4 m hop: a landing of 40 cm, which the formula prices at nothing.
    {
        FallTracker tracker;
        Run run;
        walk(tracker, run, 100.0);
        fall(tracker, run, 100.0, std::sqrt(2.0 * kG * 40.0), 100.0);
        CHECK(run.landings.size() == 1 && near(run.landings[0].distance_cm, 40.0, 3.0), "a 0.4 m hop lands 40 cm");
    }
    // A step of 1500 cm between two moves 60 ms apart (a Blink, a placement nobody named): the fall before it is
    // forgotten, and the fall after it starts where the step put the body.
    {
        FallTracker tracker;
        Run run;
        walk(tracker, run, 2500.0);
        feed(tracker, run, move_at(run.t, run.x, 2500.0, kWalking));
        const double t0 = run.t;
        double z = 0;
        int i = 1;
        for (; i <= 10; ++i) feed(tracker, run, move_at(t0 + i * kStep, run.x, z = height(2500.0, 0.0, i * kStep), kFalling));
        run.x += 1500.0;
        for (;; ++i) {
            z = height(2500.0, 0.0, i * kStep);
            if (z <= 0.0) {
                feed(tracker, run, move_at(t0 + i * kStep, run.x, 0.0, kWalking));
                break;
            }
            feed(tracker, run, move_at(t0 + i * kStep, run.x, z, kFalling));
        }
        CHECK(run.landings.size() == 1, "the fall after the step lands");
        CHECK(run.landings[0].distance_cm < height(2500.0, 0.0, 10 * kStep) + 1.0, "from where the step put it");
    }
    // A gap of more than a second between two moves: not one fall.
    {
        FallTracker tracker;
        Run run;
        walk(tracker, run, 3000.0);
        feed(tracker, run, move_at(run.t, run.x, 3000.0, kWalking));
        const double t0 = run.t;
        for (int i = 1; i <= 5; ++i) feed(tracker, run, move_at(t0 + i * kStep, run.x, height(3000.0, 0.0, i * kStep), kFalling));
        feed(tracker, run, move_at(t0 + 5 * kStep + 1.5, run.x, 0.0, kWalking));
        CHECK(run.landings.empty(), "a move 1.5 s after the last one ends no fall");
    }
    // A slowed fall: 30 m at a steady 100 cm/s (the Slowfall settings' TerminalVelocityZ). It lands 30 m lower at
    // 100 cm/s, which the formula's speed check reads as a 2 cm fall.
    {
        FallTracker tracker;
        Run run;
        walk(tracker, run, 3000.0);
        fall(tracker, run, 3000.0, 0.0, 0.0, kWalking, kG, 100.0);
        CHECK(run.landings.size() == 1, "a slowed fall lands once");
        CHECK(near(run.landings[0].distance_cm, 3000.0, 3.0), "30 m lower");
        CHECK(near(-run.landings[0].velocity_cm_s[2], 100.0, 2.0), "at the slowed speed");
        CHECK(run.landings[0].terminal_seconds == 0.0, "never at the volume's terminal velocity");
    }
    // The packed modes: Falling with NavWalking ground (3 | 8) falls and NavWalking (1 | 8) lands, as does a custom
    // mode (16 and over).
    for (const uint8_t lands : {uint8_t{9}, uint8_t{2}, uint8_t{16}, uint8_t{18}}) {
        FallTracker tracker;
        Run run;
        walk(tracker, run, 1500.0);
        feed(tracker, run, move_at(run.t, run.x, 1500.0, kWalking));
        const double t0 = run.t;
        for (int i = 1;; ++i) {
            const double z = height(1500.0, 0.0, i * kStep);
            if (z <= 0.0) {
                feed(tracker, run, move_at(t0 + i * kStep, run.x, 0.0, lands));
                break;
            }
            feed(tracker, run, move_at(t0 + i * kStep, run.x, z, uint8_t{11}));
        }
        CHECK(run.landings.size() == 1 && near(run.landings[0].distance_cm, 1500.0, 3.0), "every grounded mode lands");
    }
    // A walk down a slope to the edge: the walk's last move was 30 cm above the edge, so the start is the first
    // falling move plus at most one move's free-fall drop, not the walk's height.
    {
        FallTracker tracker;
        Run run;
        walk(tracker, run, 2030.0, 1);
        const double t0 = run.t;   // the edge, 2000 cm, is reached at t0 - 0.03
        const double first = height(2000.0, 0.0, kStep - 0.03);
        feed(tracker, run, move_at(t0, run.x, first, kFalling));
        for (int i = 1;; ++i) {
            const double z = height(2000.0, 0.0, kStep - 0.03 + i * kStep);
            if (z <= 0.0) {
                feed(tracker, run, move_at(t0 + i * kStep, run.x, 0.0, kWalking));
                break;
            }
            feed(tracker, run, move_at(t0 + i * kStep, run.x, z, kFalling));
        }
        CHECK(run.landings.size() == 1, "a slope's walk-off lands once");
        CHECK(run.landings[0].start_z <= first + 0.5 * kG * kStep * kStep + 0.01, "the start is not the slope above it");
        CHECK(run.landings[0].start_z >= 2000.0 - 1.0, "nor below the edge");
    }
    // Walking and standing are no fall at all.
    {
        FallTracker tracker;
        Run run;
        walk(tracker, run, 500.0, 20);
        CHECK(run.landings.empty() && !tracker.falling(), "a walk is no fall");
    }
    std::printf("test_fall_tracker: %d checks ok\n", g_checks);
    return 0;
}
