// A creature's own footsteps (world/npc_footsteps.h): kept every 100 cm,
// cut back to where a path crosses itself, the oldest dropped past the
// limit, and walked back newest first (docs/creature-ai.md, "The way back").
#undef NDEBUG
#include "world/npc_footsteps.h"

#include <cassert>
#include <cmath>
#include <cstdio>

using aoc::world::FootstepRule;
using aoc::world::NpcFootsteps;
using aoc::world::WalkPoint;

int main() {
    const FootstepRule rule;
    {
        // A step every 100 cm of a walk stepped 10 cm at a time.
        NpcFootsteps steps;
        for (double x = 0; x <= 1000 + 1e-9; x += 10) steps.record(x, 0, 5000, rule);
        assert(steps.size() == 11);
        const auto back = steps.way_back({-500, 0, 4990});
        assert(back.size() == 12);
        assert(back.front().x == 1000 && back[1].x == 900 && back[10].x == 0);
        assert(back.back().x == -500 && back.back().z == 4990);
        std::printf("  [ok] a footstep every 100 cm, walked back newest first, then the destination\n");
    }
    {
        // A path that comes back within 100 cm of an older step is cut back
        // to it: out 1000 cm, round and back along y = 50.
        NpcFootsteps steps;
        for (double x = 0; x <= 1000 + 1e-9; x += 10) steps.record(x, 0, 0, rule);
        for (double y = 0; y <= 300 + 1e-9; y += 10) steps.record(1000, y, 0, rule);
        for (double x = 1000; x >= 300 - 1e-9; x -= 10) steps.record(x, 300, 0, rule);
        for (double y = 300; y >= 50 - 1e-9; y -= 10) steps.record(300, y, 0, rule);
        // Back at (300, 50): within 100 cm of the step at (300, 0), so the
        // whole loop after it is gone.
        const auto back = steps.way_back({0, 0, 0});
        assert(back.front().x == 300 && back.front().y == 0);
        assert(back.size() == 5);   // 300, 200, 100, 0, then the destination
        std::printf("  [ok] a path crossing itself is cut back to the crossing\n");
    }
    {
        // Past the limit the oldest go.
        NpcFootsteps steps;
        for (int i = 0; i < 300; ++i) steps.record(100.0 * i, 0, 0, rule);
        assert(steps.size() == rule.limit);
        const auto back = steps.way_back({0, 0, 0});
        assert(back[back.size() - 2].x == 100.0 * (300 - rule.limit));
        std::printf("  [ok] 256 kept, the oldest dropped\n");
    }
    {
        // Nothing recorded: just the destination. And a step it stands on is
        // not walked back to.
        NpcFootsteps none;
        const auto only = none.way_back({7, 8, 9});
        assert(only.size() == 1 && only[0].x == 7 && only[0].y == 8 && only[0].z == 9);
        NpcFootsteps steps;
        for (double x = 0; x <= 500 + 1e-9; x += 10) steps.record(x, 0, 0, rule);
        const auto from_here = steps.way_back({-100, 0, 0}, 530, 0, 100);
        assert(from_here.front().x == 400);
        steps.clear();
        assert(steps.empty());
        std::printf("  [ok] an empty set is the destination alone; a step it stands on is skipped\n");
    }
    std::printf("test_npc_footsteps: ok\n");
    return 0;
}
