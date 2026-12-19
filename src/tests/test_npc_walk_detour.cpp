// A walk that a Tank Wall detours after it was planned (world/npc_walk_detour.h):
// it faces its new goal and has the time for the longer way.
#undef NDEBUG
#include "world/npc_walk_detour.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

using aoc::world::NpcWalk;
using aoc::world::WalkPoint;

int main() {
    {
        // 1000 cm at 100 cm/s: 11 s as walk_to_place sizes it. A detour of
        // 1200 cm to the same place needs 2 s more, and turns to the first
        // waypoint instead of the old goal.
        NpcWalk walk = aoc::world::start_walk(-500, 0, 0, 500, 0, 100, 11, 0, 0);
        std::deque<WalkPoint> path;
        assert(walk.yaw_deg == 0);
        const std::vector<WalkPoint> detoured{{-500, 300, 0}, {500, 300, 0}, {500, 0, 0}};
        aoc::world::take_detour(walk, path, detoured, false);
        assert(walk.goal_x == -500 && walk.goal_y == 300);
        assert(std::abs(walk.yaw_deg - 90) < 1e-9);
        assert(path.size() == 2 && path.back().x == 500 && path.back().y == 0);
        assert(std::abs(walk.seconds_left - (11 + 6.0)) < 1e-9);   // 300 + 1000 + 300 - 1000 = 600 cm more
        std::printf("  [ok] a detoured walk faces its first waypoint and gains the time of the longer way\n");
    }
    {
        // The route it had: untouched, nothing turned, no time added.
        NpcWalk walk = aoc::world::start_walk(0, 0, 0, 100, 0, 100, 2, 0, 0);
        std::deque<WalkPoint> path{{100, 100, 0}};
        const std::vector<WalkPoint> same{{100, 0, 0}, {100, 100, 0}};
        walk.yaw_deg = 33;
        aoc::world::take_detour(walk, path, same, false);
        assert(walk.yaw_deg == 33 && walk.seconds_left == 2 && path.size() == 1);
        std::printf("  [ok] the route it had changes nothing\n");
    }
    {
        // A lunge ends on its window and is re-aimed at its target every
        // pass, so the same detour comes back each step: 0.47 s at 2500 cm/s
        // stays 0.47 s however often. Its yaw stays too, as does a step
        // back's, which faces its target and not its way.
        NpcWalk walk = aoc::world::start_walk(-500, 0, 0, 500, 0, 2500, 0.47, 0, 0);
        std::deque<WalkPoint> path;
        walk.yaw_deg = 33;
        const std::vector<WalkPoint> detoured{{-500, 300, 0}, {500, 300, 0}, {500, 0, 0}};
        for (int pass = 0; pass < 5; ++pass) {
            aoc::world::take_detour(walk, path, detoured, true);
            assert(walk.yaw_deg == 33);
            aoc::world::aim_walk(walk, 500, 0, 0);
            walk.yaw_deg = 33;
            path.clear();
        }
        aoc::world::take_detour(walk, path, detoured, true);
        assert(walk.goal_x == -500 && walk.goal_y == 300 && path.size() == 2);
        assert(walk.seconds_left == 0.47);
        std::printf("  [ok] a lunge or a step back takes the detour and keeps its window and its yaw\n");
    }
    {
        std::ifstream file(std::string(AOC_REPO_ROOT) + "/src/net/game_server/npc_movement.cpp");
        std::stringstream text;
        text << file.rdbuf();
        assert(text.str().find("aoc::world::take_detour(walker.walk, walker.path, ahead, walker.lunge || walker.back);") !=
               std::string::npos);
        std::printf("  [ok] pin: the walker step passes a lunge and a step back as timed moves\n");
    }
    std::printf("npc walk detour passed\n");
}
