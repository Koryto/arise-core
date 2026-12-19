// The two flat distances in world/npc_aggro.h -- a swing's reach on the
// ground and the hate map's straight-line prune -- subtract the creature's own
// y from the contender's. Held here with y on the far side of the origin, on
// both sides of the sign, where adding the two instead would fold the plane.
#include "world/npc_aggro.h"

#undef NDEBUG
#include <cassert>
#include <chrono>
#include <iostream>
#include <string>
#include <vector>

using aoc::world::Blow;
using aoc::world::Contender;
using aoc::world::NpcAggro;
using aoc::world::NpcIntelligence;
using Clock = std::chrono::steady_clock;

namespace {

NpcIntelligence goblin() {
    NpcIntelligence temper;
    temper.read = true;
    temper.aggro_radius_cm = 2000;
    temper.sight_vertical_cm = 650;
    temper.leash_distance_cm = 14000;
    temper.threat_cooldown_seconds = 2;
    return temper;
}

}  // namespace

int main() {
    // A fixed moment, not the wall clock: every answer below is the same on
    // every run.
    const auto t0 = Clock::time_point{};
    constexpr uint64_t kGoblin = 0x1000;
    const auto temper = goblin();

    {
        // `within_reach(npc_x, npc_y, reach_cm, who)` answers
        // hypot(who.x_cm - npc_x, who.y_cm - npc_y) <= reach_cm: a distance,
        // and `npc_y` is a place on the ground, not a sign.
        //
        // The edge itself, with the creature north of the origin: the player
        // is 200 cm further north than the creature is, which is exactly a
        // 200 cm swing's reach -- and a right angle off that same creature,
        // 300 cm east and 200 cm north, is hypot(300, 200) = 360.5551... cm,
        // in a 361 cm swing and not in a 360 cm one.
        assert(NpcAggro::within_reach(0, 300, 200, {"edge", 0, 500, 0}));
        assert(NpcAggro::within_reach(1000, 500, 361, {"right angle", 1300, 700, 0}));
        assert(!NpcAggro::within_reach(1000, 500, 360, {"right angle", 1300, 700, 0}));
        // The mirror of it, a creature south of the origin: the player is
        // 200 cm further south than the creature, the same 200 cm reach.
        assert(NpcAggro::within_reach(0, -300, 200, {"edge", 0, -500, 0}));
        // And the other side of the sign, where the two answers part company
        // the other way: a player 100 cm south of the origin is 400 cm from a
        // creature 300 cm north of it, so a 300 cm swing misses them; the sum
        // reads hypot(0, -100 + 300) = 200 and calls it a hit.
        assert(!NpcAggro::within_reach(0, 300, 300, {"south", 0, -100, 0}));
        assert(!NpcAggro::within_reach(0, -300, 300, {"north", 0, 100, 0}));
        // A creature on the far side of the origin is still a radius, not a
        // reflection: its own y cancels nothing but the separation.
        assert(NpcAggro::within_reach(0, 15000, 200, {"edge", 0, 15200, 0}));
        assert(!NpcAggro::within_reach(0, 15000, 200, {"edge", 0, 15201, 0}));
    }

    {
        // The same subtraction where a landing falls: `strike` asks reach
        // again, of wherever the player stands now, so a creature that has
        // walked to the other side of the origin strikes or misses on that
        // distance. Both swings start beside a player inside the radius and
        // land against a player standing at a y the sum would move.
        NpcAggro south;
        const std::vector<Contender> behind{{"runner", 0, -100, 0}};
        assert(south.begin_swing(kGoblin, "runner", {0.3336}, 0.4696, t0));
        // 400 cm from the creature at (0, 300) in a 300 cm swing: missed, and
        // the landing is spent either way.
        const auto missed =
            south.strike(kGoblin, t0 + std::chrono::milliseconds(340), 0, 300, 300, behind);
        assert(missed && missed->blow == Blow::Misses && missed->landing == 0);
        assert(!south.strike(kGoblin, t0 + std::chrono::milliseconds(360), 0, 300, 300, behind));
        assert(south.swing_over(kGoblin, t0 + std::chrono::milliseconds(470)));

        NpcAggro north;
        const std::vector<Contender> ahead{{"runner", 0, 500, 0}};
        assert(north.begin_swing(kGoblin, "runner", {0.3336}, 0.4696, t0));
        // Exactly 200 cm from the creature at (0, 300) in a 200 cm swing: the
        // landing reaches, and the same landing the sum puts 800 cm out.
        const auto landed =
            north.strike(kGoblin, t0 + std::chrono::milliseconds(340), 0, 300, 200, ahead);
        assert(landed && landed->blow == Blow::Lands && landed->landing == 0);
        assert(!north.strike(kGoblin, t0 + std::chrono::milliseconds(360), 0, 300, 200, ahead));
        assert(north.swing_over(kGoblin, t0 + std::chrono::milliseconds(470)));
    }

    {
        // `within_hate_reach(npc_x, npc_y, npc_z, who, limit_cm)` is the
        // straight line from wherever the creature stands now, and the retail
        // constant it reads is a squared distance: "squared distance > 256e6
        // (16000 cm; constant protocol-ref)"
        // (protocol notes). The edges, again with a
        // creature off the origin on the ground:
        //   creature 1000 north, player 2000 north -- 1000 cm apart, the
        //   1000 cm limit exactly, so held;
        assert(NpcAggro::within_hate_reach(0, 1000, 0, {"runner", 0, 2000, 0}, 1000));
        //   creature 1000 north, player 100 north -- 900 cm apart, held;
        assert(NpcAggro::within_hate_reach(0, 1000, 0, {"runner", 0, 100, 0}, 1000));
        //   creature 1000 north, player 1000 south -- 2000 cm apart, past
        //   1000 cm, so dropped, and the same pair folded onto itself reads 0.
        assert(!NpcAggro::within_hate_reach(0, 1000, 0, {"runner", 0, -1000, 0}, 1000));
        //   the other side of the sign: creature 1000 south, player 2000
        //   south is 1000 cm away and held; player 1000 north of it is not.
        assert(NpcAggro::within_hate_reach(0, -1000, 0, {"runner", 0, -2000, 0}, 1000));
        assert(!NpcAggro::within_hate_reach(0, -1000, 0, {"runner", 0, 1000, 0}, 1000));
        // The vertical is its own term and the y never touches it: 300 cm up
        // and 2000 cm north of a creature at (0, 1000) is
        // sqrt(2000^2 + 300^2) = 2022.374... cm, out of a 2000 cm limit.
        assert(!NpcAggro::within_hate_reach(0, 1000, 0, {"ledge", 0, 3000, 300}, 2000));
        assert(NpcAggro::within_hate_reach(0, 1000, 0, {"ledge", 0, 2800, 300}, 2000));
    }

    {
        // And the same subtraction in `choose`, which is the only caller that
        // drops an entry: a creature standing 15000 cm north of the origin
        // holds a grudge on a player 1500 cm south of it -- inside its own
        // 2000 cm `AggroRadius`, so the player is noticed as well -- while
        // the flat 16000 cm prune (`within_hate_reach`, whose own default
        // `kHateEntryPruneCm` is 16000.0) is read from that same separation.
        NpcAggro aggro;
        std::vector<Contender> world{{"runner", 0, 13500, 0}};
        aggro.add_hate(kGoblin, "runner", 0, 0);
        assert(aggro.choose(kGoblin, temper, 0, 15000, 0, world, t0) == "runner");
        assert(aggro.find(kGoblin) && aggro.find(kGoblin)->hate.count("runner"));
        // 16001 cm away -- a centimetre past the flat prune -- and off the
        // map, with the entry's numbers gone with it; the sum would read
        // 13999 and hold it.
        world[0].y_cm = -1001;
        assert(aggro.choose(kGoblin, temper, 0, 15000, 0, world, t0).empty());
        assert(aggro.find(kGoblin)->hate.empty());
    }

    std::cout << "npc aggro edges: a swing's reach and the 16000 cm hate prune both subtract the"
                 " creature's own y, with the creature off the origin on either side of the sign\n";
    return 0;
}
