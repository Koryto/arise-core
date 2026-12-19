// How fast a creature standing in a fight turns to face its target
// (world/npc_turn.h; docs/creature-ai.md, "Aggro gates: turning"; aggro
// calibration C4): retail's AoC Rotate To, RotationSpeed x DeltaTime a tick at
// most, the short way round, for as long as that task's RotationDuration lets
// it ("Turning: for how long") -- with no server.
#undef NDEBUG
#include "world/npc_turn.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <optional>

using namespace aoc::world;

namespace {

bool near(double a, double b) { return std::abs(std::remainder(a - b, 360.0)) < 1e-9; }

}  // namespace

int main() {
    {
        // 360 deg/s: 22.5 degrees in one walk update (62.5 ms), no more.
        assert(near(turn_toward(0, 90, 360, 0.0625), 22.5));
        assert(near(turn_toward(0, 10, 360, 0.0625), 10));   // nearer than a step: all the way
        assert(near(turn_toward(0, -90, 360, 0.0625), 360 - 22.5));
        // Four updates bring it round 90 degrees; a fifth does not overshoot.
        double yaw = 0;
        for (int i = 0; i < 4; ++i) yaw = turn_toward(yaw, 90, 360, 0.0625);
        assert(near(yaw, 90));
        assert(near(turn_toward(yaw, 90, 360, 0.0625), 90));
        std::printf("  [ok] 360 deg/s turns 22.5 degrees a 62.5 ms update and stops on its target\n");
    }
    {
        // The short way across 0/360: from 350 to 10 is 20 degrees through 0,
        // never 340 the other way.
        assert(near(turn_toward(350, 10, 360, 0.025), 359));
        assert(near(turn_toward(10, 350, 360, 0.025), 1));
        assert(near(turn_toward(350, 10, 360, 1.0), 10));
        // Results stay in [0, 360).
        for (double from = -720; from <= 720; from += 37.5)
            for (double to = -720; to <= 720; to += 41.25) {
                const double got = turn_toward(from, to, 270, 0.05);
                assert(got >= 0 && got < 360);
            }
        std::printf("  [ok] the short way round, across 0 and 360, in [0, 360)\n");
    }
    {
        // A rate of 0 (or less) is no limit: there at once, the server before.
        assert(near(turn_toward(0, 170, 0, 0.016), 170));
        assert(near(turn_toward(0, 170, -5, 0.016), 170));
        // ST_Goblin's basic melee, its Rotate To left at the task's default:
        // one degree a second -- a sixteenth of a degree a walk update.
        assert(near(turn_toward(0, 90, 1.0, 0.0625), 0.0625));
        assert(near(turn_toward(0, 90, 1.0, 2.0), 2.0));
        // No time, no turn.
        assert(near(turn_toward(40, 90, 360, 0), 40));
        std::printf("  [ok] a rate of 0 turns at once; the goblin's 1 deg/s barely turns at all\n");
    }
    {
        // A Rotate To that turns its creature for only part of its state
        // (`state_turn_rate`; docs/creature-ai.md, "Turning: for how long"):
        // the minotaur's Earth Split follows at 90 deg/s for the first 0.5 s
        // of its 1.7 s wind-up, then holds. Retail skips the turn once the
        // duration is less than the state's clock (protocol-ref),
        // so the tick that reaches the duration exactly still turns.
        assert(state_turn_rate(90, 0.5, 0.0) == 90);
        assert(state_turn_rate(90, 0.5, 0.5) == 90);
        assert(state_turn_rate(90, 0.5, 0.5001) == 0);
        assert(state_turn_rate(90, 0.5, 1.7) == 0);
        // No duration, the task's own default (-1, protocol-ref) and 0 never
        // end the turn (protocol-ref).
        assert(state_turn_rate(90, std::nullopt, 60.0) == 90);
        assert(state_turn_rate(90, -1.0, 60.0) == 90);
        assert(state_turn_rate(90, 0.0, 60.0) == 90);
        // A state with no Rotate To has no rate, whatever its clock says.
        assert(state_turn_rate(0, 0.5, 0.1) == 0 && state_turn_rate(0, std::nullopt, 0.1) == 0);
        std::printf("  [ok] a Rotate To's duration ends its turn; none, -1 and 0 never do\n");
    }
    {
        // Earth Split at a player who stands 90 degrees aside, in walk updates
        // of 62.5 ms: eight of them turn it 5.625 degrees each -- 45 in all --
        // and the rest of the wind-up it faces where it faced then. A held
        // rate is 0, and `turn_toward` reads 0 as "at once": the caller holds
        // the facing itself (GameServer's `face_target`, pinned by
        // test_npc_turn_pins), as this loop does.
        double yaw = 0;
        for (int tick = 1; tick * 0.0625 <= 1.7; ++tick) {
            const double rate = state_turn_rate(90, 0.5, tick * 0.0625);
            if (rate > 0) yaw = turn_toward(yaw, 90, rate, 0.0625);
            if (tick == 8) assert(near(yaw, 45));
        }
        assert(near(yaw, 45));
        assert(near(turn_toward(45, 90, state_turn_rate(90, 0.5, 1.0), 0.0625), 90));   // the trap: 0 is "at once"
        // With no duration it comes all the way round: 90 degrees in a second.
        yaw = 0;
        for (int tick = 1; tick * 0.0625 <= 1.7; ++tick)
            yaw = turn_toward(yaw, 90, state_turn_rate(90, std::nullopt, tick * 0.0625), 0.0625);
        assert(near(yaw, 90));
        std::printf("  [ok] Earth Split turns 45 degrees in its first half second and holds; undated, it comes round\n");
    }
    {
        assert(kLegacySwingAngleDeg == 45.0);
        std::printf("  [ok] a legacy swing waits for 45 degrees\n");
    }
    std::printf("test_npc_turn: ok\n");
    return 0;
}
