#include "world/npc_walk_detour.h"

#include <cmath>

namespace aoc::world {

double walk_route_length_cm(double x, double y, const std::vector<WalkPoint>& route) {
    double length = 0;
    for (const auto& point : route) {
        length += std::hypot(point.x - x, point.y - y);
        x = point.x;
        y = point.y;
    }
    return length;
}

void take_detour(NpcWalk& walk, std::deque<WalkPoint>& path, const std::vector<WalkPoint>& detoured, bool timed_move) {
    std::vector<WalkPoint> before{{walk.goal_x, walk.goal_y, walk.goal_z}};
    before.insert(before.end(), path.begin(), path.end());
    bool same = before.size() == detoured.size();
    for (size_t i = 0; same && i < before.size(); ++i)
        same = before[i].x == detoured[i].x && before[i].y == detoured[i].y && before[i].z == detoured[i].z;
    if (same) return;
    path.assign(detoured.begin() + 1, detoured.end());
    if (timed_move) {
        walk.goal_x = detoured.front().x;
        walk.goal_y = detoured.front().y;
        walk.goal_z = detoured.front().z;
        return;
    }
    const double added = walk_route_length_cm(walk.x, walk.y, detoured) - walk_route_length_cm(walk.x, walk.y, before);
    if (added > 0 && walk.speed_cm_s > 0) walk.seconds_left += added / walk.speed_cm_s;
    aim_walk(walk, detoured.front().x, detoured.front().y, detoured.front().z);
}

}  // namespace aoc::world
