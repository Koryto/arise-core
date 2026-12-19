// Who reaches a corpse's loot (world/corpse_reach.h): within the reach of where the server has the corpse, except
// the one whose corpse it is when the corpse says so -- a landed sport fish's fisher. Live 2026-10-08 a landed Tuna
// could not be taken: the client let the fisher press F from about 21 m off, as retail's fishers took corpses up to
// 20.6 m from them, and all six presses were refused ("tries Tuna (Small)'s corpse from 2057 cm, past 800").
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/corpse_reach.h"

#include <cassert>
#include <limits>
#include <cstdio>
#include <initializer_list>

using aoc::world::corpse_in_reach;
using aoc::world::corpse_window_closes;

int main() {
    const double reach = 800.0;   // mob_loot.inl kCorpseReachCm

    // A creature's corpse: anyone within the reach, nobody past it -- the killer included.
    assert(corpse_in_reach(0.0, reach, false, false));
    assert(corpse_in_reach(800.0, reach, false, false));
    assert(!corpse_in_reach(800.5, reach, false, false));
    assert(corpse_in_reach(799.0, reach, true, false));
    assert(!corpse_in_reach(2057.0, reach, true, false));

    // A corpse with no body in the combat world, or a player with no place, is infinitely far (mob_loot.inl corpse_distance, fail closed,
    // docs/anticheat.md "Reach"): out of reach for everyone but a fisher who reaches from anywhere.
    constexpr double nowhere = std::numeric_limits<double>::infinity();
    assert(!corpse_in_reach(nowhere, reach, false, false));
    assert(!corpse_in_reach(nowhere, reach, true, false));
    assert(corpse_in_reach(nowhere, reach, true, true));
    assert(!corpse_in_reach(nowhere, reach, false, true));

    // A landed sport fish: its fisher from wherever the client let them press F -- the six distances of the live
    // round, each refused then.
    for (const double seen : {2057.0, 2057.0, 2167.0, 2167.0, 2215.0, 2152.0}) assert(corpse_in_reach(seen, reach, true, true));
    assert(corpse_in_reach(30000.0, reach, true, true));
    // ... and nobody else from past the reach: the exception is the fisher's alone.
    assert(!corpse_in_reach(2057.0, reach, false, true));
    assert(corpse_in_reach(500.0, reach, false, true));

    // The open loot window of a corpse still there (issue #207, docs/mob-drops.md "Walked or taken away"): the same reach decides
    // when it shuts. A creature's window: open at the reach, shut past it.
    assert(!corpse_window_closes(true, 800.0, reach, true, false));
    assert(corpse_window_closes(true, 800.5, reach, true, false));
    assert(corpse_window_closes(true, 800.5, reach, false, false));
    // A place not known leaves it open (the take is measured on its own).
    assert(!corpse_window_closes(false, nowhere, reach, false, false));
    // The fisher whose catch it is keeps the window from anywhere the corpse says; anyone else on a fish corpse does not.
    assert(!corpse_window_closes(true, 30000.0, reach, true, true));
    assert(corpse_window_closes(true, 2057.0, reach, false, true));

    std::puts("test_corpse_reach: all passed");
    return 0;
}
