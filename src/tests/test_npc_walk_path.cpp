// A walk along several legs (world/npc_walk.h, `step_walk_path`): with no
// legs after the first it is `step_walk` to the bit; with more, a corner
// reached inside a step lands exactly on its point, height and all, turns
// and carries the rest of the step on -- no stop, no update of its own --
// and only the last leg stops short (docs/creature-ai.md).
#undef NDEBUG
#include "world/npc_walk.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <deque>
#include <vector>

using aoc::world::aim_walk;
using aoc::world::NpcWalk;
using aoc::world::NpcWalkStep;
using aoc::world::start_walk;
using aoc::world::step_walk;
using aoc::world::step_walk_path;
using aoc::world::WalkPoint;

namespace {

bool same(const NpcWalk& a, const NpcWalk& b) {
    return a.x == b.x && a.y == b.y && a.z == b.z && a.yaw_deg == b.yaw_deg && a.seconds_left == b.seconds_left &&
           a.until_update_s == b.until_update_s && a.finished == b.finished && a.stop_short_cm == b.stop_short_cm;
}

bool same(const NpcWalkStep& a, const NpcWalkStep& b) {
    return a.send == b.send && a.stopped == b.stopped && a.vx == b.vx && a.vy == b.vy;
}

NpcWalk sloping(double x, double y, double z, double gx, double gy, double gz, double speed, double seconds,
                double stop) {
    auto walk = start_walk(x, y, z, gx, gy, speed, seconds, stop, 0);
    walk.slope = true;
    aim_walk(walk, gx, gy, gz);
    return walk;
}

}  // namespace

int main() {
    {
        // Nothing after the first leg: `step_walk` itself, step for step, over
        // a 3 s walk at the combat loop's own uneven ticks.
        auto one = sloping(0, 0, 5000, 1500, 400, 5066, 600, 30, 160);
        auto two = one;
        std::deque<WalkPoint> rest;
        const double ticks[] = {0.016, 0.017, 0.021, 0.016, 0.033};
        double t = 0;
        for (int i = 0; t < 3.0; ++i) {
            const double dt = ticks[i % 5];
            t += dt;
            const auto a = step_walk(one, dt);
            const auto b = step_walk_path(two, rest, 160, dt);
            assert(same(a, b));
            assert(same(one, two));
            if (a.stopped) break;
        }
        assert(one.finished && two.finished);
        std::printf("  [ok] an empty rest is step_walk to the bit\n");
    }
    {
        // An empty rest keeps the walk's own stop, whatever the final stop
        // says: a GM's `!walk` starts with two metres and never set a final
        // stop, and walked onto the GM when the final stop (0) replaced it.
        auto walk = start_walk(0, 0, 0, 1000, 0, 600, 30, 200, 0);
        std::deque<WalkPoint> rest;
        NpcWalkStep step;
        for (int i = 0; i < 1000 && !step.stopped; ++i) step = step_walk_path(walk, rest, 0, 0.016);
        assert(step.stopped && std::abs(walk.x - 800) < 1e-6);
        std::printf("  [ok] an empty rest keeps the walk's own stop short\n");
    }
    {
        // Three points at 600 cm/s, 250 ms a step: a corner is passed inside
        // a step, and the step carries on along the next leg by what is left.
        auto walk = sloping(0, 0, 5000, 100, 0, 5010, 600, 30, 0);
        std::deque<WalkPoint> rest{{100, 300, 5040}, {400, 300, 5040}};
        auto step = step_walk_path(walk, rest, 50, 0.25);   // 150 cm: 100 to the corner, 50 up the next leg
        assert(!step.stopped);
        assert(rest.size() == 1);
        assert(std::abs(walk.x - 100) < 1e-9 && std::abs(walk.y - 50) < 1e-9);
        // z: exactly 5010 at the corner, then 50 of 300 cm toward 5040.
        assert(std::abs(walk.z - (5010 + 30.0 * 50 / 300)) < 1e-9);
        // Facing and velocity are the leg it ends the step on: +y.
        assert(std::abs(walk.yaw_deg - 90) < 1e-9);
        assert(std::abs(step.vx) < 1e-9 && std::abs(step.vy - 600) < 1e-9);
        // The next step reaches the second corner (250 cm left on this leg,
        // 150 a step) only on the second step after; neither is a stop.
        step = step_walk_path(walk, rest, 50, 0.25);
        assert(!step.stopped && rest.size() == 1 && std::abs(walk.y - 200) < 1e-9);
        step = step_walk_path(walk, rest, 50, 0.25);
        assert(!step.stopped && rest.empty());
        assert(std::abs(walk.x - 150) < 1e-9 && std::abs(walk.y - 300) < 1e-9);
        assert(walk.z == 5040);   // landed on the corner's own height, and the last leg is level
        assert(std::abs(walk.yaw_deg - 0) < 1e-9);
        // Only the last leg stops short: 400 - 50 = 350, then the stop.
        step = step_walk_path(walk, rest, 50, 0.25);
        assert(!step.stopped && std::abs(walk.x - 300) < 1e-9);
        step = step_walk_path(walk, rest, 50, 0.25);
        assert(step.stopped && step.send && step.vx == 0 && step.vy == 0);
        assert(std::abs(walk.x - 350) < 1e-9 && walk.y == 300);
        std::printf("  [ok] corners land exactly, carry the step on, and only the last leg stops short\n");
    }
    {
        // Every update is on the 62.5 ms cadence, with no stop in between:
        // a route of many short legs walked at 16 ms ticks sends exactly the
        // updates a single straight walk of the same time would.
        auto walk = sloping(0, 0, 0, 50, 0, 0, 600, 30, 0);
        std::deque<WalkPoint> rest;
        for (int i = 2; i <= 40; ++i) rest.push_back({50.0 * i, (i % 2) * 20.0, 0});
        auto line = start_walk(0, 0, 0, 100000, 0, 600, 30, 0, 0);
        int sends = 0, line_sends = 0, stops = 0;
        for (int i = 0; i < 150; ++i) {
            const auto a = step_walk_path(walk, rest, 0, 0.016);
            const auto b = step_walk(line, 0.016);
            sends += a.send && !a.stopped;
            line_sends += b.send && !b.stopped;
            stops += a.stopped;
        }
        assert(stops == 0 && sends == line_sends);
        std::printf("  [ok] no stop and no extra update at intermediate points\n");
    }
    {
        // seconds_left is honoured across legs: 0.3 s at 600 cm/s is 180 cm
        // of a 400 cm route, then the stop.
        auto walk = sloping(0, 0, 0, 100, 0, 0, 600, 0.3, 0);
        std::deque<WalkPoint> rest{{200, 0, 0}, {400, 0, 0}};
        NpcWalkStep step;
        for (int i = 0; i < 100 && !step.stopped; ++i) step = step_walk_path(walk, rest, 0, 0.05);
        assert(step.stopped);
        assert(std::abs(walk.x - 180) < 1e-6);
        std::printf("  [ok] seconds_left holds across legs\n");
    }
    {
        // A parked walk with legs still ahead (a trail chase parked by its
        // planner, hotfix 2 stage 3 M2): a step sends nothing, moves nothing,
        // spends none of its time and leaves its legs alone. Walking again,
        // it goes on along the leg it was on and through the rest, with its
        // first step sent at once.
        auto walk = sloping(0, 0, 0, 100, 0, 0, 600, 30, 0);
        std::deque<WalkPoint> rest{{100, 300, 0}, {400, 300, 0}};
        auto step = step_walk_path(walk, rest, 50, 0.05);   // 30 cm along the first leg
        assert(!step.stopped && std::abs(walk.x - 30) < 1e-9);
        aoc::world::park_walk(walk, 25);
        const double seconds = walk.seconds_left;
        for (int i = 0; i < 50; ++i) {
            step = step_walk_path(walk, rest, 50, 0.05);
            assert(!step.send && !step.stopped);
        }
        assert(walk.seconds_left == seconds && std::abs(walk.x - 30) < 1e-9 && rest.size() == 2);
        aoc::world::unpark_walk(walk);
        assert(!walk.parked && !walk.finished && walk.until_update_s == 0);
        step = step_walk_path(walk, rest, 50, 0.05);
        assert(step.send && !step.stopped && std::abs(walk.x - 60) < 1e-9 && walk.y == 0 && rest.size() == 2);
        NpcWalkStep last;
        for (int i = 0; i < 200 && !walk.finished; ++i) last = step_walk_path(walk, rest, 50, 0.05);
        assert(last.stopped && last.arrived && rest.empty());
        assert(std::abs(walk.x - 350) < 1e-9 && walk.y == 300);
        std::printf("  [ok] a parked path walk spends nothing, and walks on along its leg when it resumes\n");
    }
    std::printf("test_npc_walk_path: ok\n");
    return 0;
}
