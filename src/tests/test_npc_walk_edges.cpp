// The four exact edges of world/npc_walk.h a whole-number or slack tolerance
// never reaches: a walk given no speed of its own, a walk aimed from a start
// that is not the origin, a step that leaves exactly 1e-6 cm of room, and an
// update schedule that lands on exactly zero.
#include "world/npc_walk.h"

#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <cmath>
#include <iostream>

using aoc::world::aim_walk;
using aoc::world::heading_deg;
using aoc::world::NpcWalk;
using aoc::world::NpcWalkStep;
using aoc::world::start_walk;
using aoc::world::step_walk;

int main() {
    {
        // The speed a walk is built with when nothing gives it one: 600, the
        // number the field's own comment cites as NPCPawn's MaxRunSpeed. A
        // 0.1 s tick is spent = dt * scale = 0.1 of it, so 60 cm of ground and
        // 60 cm/s reported; the room is 1000 cm, so this is not an arrival and
        // the step is a moving one.
        NpcWalk defaulted;              // the struct's own field defaults
        defaulted.goal_x = 1000;        // a goal, and time to walk to it
        defaulted.seconds_left = 10;
        assert(defaulted.speed_cm_s == 600);
        const NpcWalkStep step = step_walk(defaulted, 0.1);
        assert(step.send && !step.stopped);
        assert(std::abs(step.vx - 600) < 1e-9 && std::abs(step.vy) < 1e-9);
        assert(std::abs(defaulted.x - 60) < 1e-9 && defaulted.y == 0);
        std::cout << "A walk with no speed of its own runs at 600 cm/s: 60 cm per 0.1 s\n";
    }

    {
        // The bearing is taken from where the creature stands, not from the
        // origin: a creature at (100, 0) walking to (100, 100) walks due north,
        // heading 90, and one at (-1000, 0) walking to (-1000, -1000) due
        // south, 270. `aim_walk` subtracts walk.x and walk.y to get there.
        const NpcWalk north = start_walk(100, 0, 0, 100, 100, 600, 10, 0, 0);
        assert(std::abs(north.yaw_deg - 90) < 1e-9);
        const NpcWalk south = start_walk(-1000, 0, 0, -1000, -1000, 600, 10, 0, 0);
        assert(std::abs(south.yaw_deg - 270) < 1e-9);
        // And a chase re-aimed from where the creature has walked to: the
        // target now at (0, 1000) from (109.6, 0) bears 90 + atan(109.6/1000)
        // = 96.254653 degrees, not the 83.745347 an x added rather than
        // subtracted would give -- the same function, heading_deg, on the
        // difference the module itself is meant to take.
        auto chase = start_walk(109.6, 0, 0, 1e6, 0, 600, 10, 0, 0);
        aim_walk(chase, 0, 1000, 0);
        assert(std::abs(chase.yaw_deg - 96.254653) < 0.01);
        assert(std::abs(chase.yaw_deg - heading_deg(0 - chase.x, 1000 - chase.y)) < 1e-12);
        std::cout << "The yaw is the bearing from where the creature stands, not from the origin\n";
    }

    {
        // The step that stops on the arrival slack itself: a walk that ends
        // its step with exactly 1e-6 cm of room left, which is what
        // `arrived` at npc_walk.h:179 is written on -- `room - moved <= 1e-6`
        // and not `< 1e-6`, so a step that arrives on the slack to the bit
        // is an arrival and the walk ends.
        //
        // The fixture is built from the module's own arithmetic rather than
        // from numbers chosen to look right, so the equality is exact and not
        // a hair either side of it:
        //
        //   room  = distance - stop_short_cm = std::hypot(1.6e-6, 0) - 0,
        //           measured here with the same call on the same operands
        //           step_walk makes, so the two are the same double whatever
        //           the library's hypot rounds to. Nothing here depends on
        //           hypot being correctly rounded: 1.6e-6 lies in [2^-20,
        //           2^-19), so the room is a multiple of 2^-72; and 1e-6 is
        //           the double nearest it, 4722366482869645 * 2^-72, an odd
        //           mantissa at the bottom of a 53-bit field, hence also a
        //           multiple of 2^-72. Their difference lands in [2^-21,
        //           2^-20), whose step is 2^-73, so `room - 1e-6` is a
        //           representable double and is that difference exactly.
        //
        //   moved = min(speed_cm_s * min(spent, seconds_left), room). A step
        //           of the longest tick, NpcWalk::kLongestStep = 0.25 s, at
        //           a speed_scale of 4 spends 0.25 * 4 = 1 s of the 10 s it
        //           has -- 1.0, exactly -- so the inner minimum is that 1 s
        //           and the ground covered is speed_cm_s * 1.0, which is
        //           speed_cm_s unchanged. Building the walk at
        //           `room - 1e-6` cm/s makes the covered ground the slack
        //           less than the room, under it, so the outer minimum keeps
        //           it, and `room - moved` is 1e-6 to the bit.
        //
        // On that boundary the step is the stop: one update at rest, the
        // walk over, and the next step silent. Off it -- `room - moved`
        // below the slack, as the `< 1e-6` reading has it -- nothing
        // arrives here: the walk still has 9 of its 10 seconds and a
        // positive speed, so it keeps going and reports a velocity.
        const double goal_x = 1.6e-6, goal_y = 0.0;
        const double room = std::hypot(goal_x, goal_y);   // step_walk's own room
        assert(room > 1e-6);
        auto walk = start_walk(0, 0, 0, goal_x, goal_y, room - 1e-6, 10, 0, 0);
        walk.speed_scale = 4;
        const double moved = walk.speed_cm_s * 1.0;       // a second's worth
        assert((room - moved) == 1e-6);   // the fixture is on the edge, to the bit
        const NpcWalkStep step = step_walk(walk, NpcWalk::kLongestStep);
        assert(step.send && step.stopped);
        assert(step.vx == 0 && step.vy == 0);
        assert(walk.finished);
        // It stopped short of the goal, a slack's width short, on the step
        // that spent its second: 10 - 1 = 9 exactly.
        assert(walk.x > 0.0 && walk.x < room);
        assert(walk.y == 0.0);
        assert(walk.seconds_left == 9.0);
        assert(!step_walk(walk, 0.016).send);
        std::cout << "A step that leaves exactly 1e-6 cm of room is an arrival\n";
    }

    {
        // The schedule that lands on exactly zero. An update due now, with
        // until_update_s at 0 and a tick of one whole period, takes it to
        // 0 - 0.0625 and then back to 0.0625 - 0.0625 = 0 exactly: the
        // schedule starts afresh at NpcWalk::kUpdatePeriod rather than sitting
        // at zero, so the 16 ms tick after it is not due yet. A long way off
        // and plenty of time, so nothing else decides it.
        auto walk = start_walk(0, 0, 0, 1e6, 0, 600, 60, 0, 0);
        walk.until_update_s = 0;
        const NpcWalkStep first = step_walk(walk, NpcWalk::kUpdatePeriod);
        assert(first.send && !first.stopped);
        assert(walk.until_update_s == NpcWalk::kUpdatePeriod);
        const NpcWalkStep second = step_walk(walk, 0.016);
        assert(!second.send);
        assert(walk.until_update_s > 0);
        std::cout << "A schedule that lands on exactly zero starts afresh, and waits a period\n";
    }

    std::cout << "npc_walk edges: all checks passed\n";
    return 0;
}
