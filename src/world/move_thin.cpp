// Holds the bodies of world/move_thin.h; its file comment explains the thing.
#include "world/move_thin.h"

#include <algorithm>
#include <cmath>

namespace aoc::world {

bool move_update_needed(const MoveSent& sent, double x, double y, double vx, double vy, double now_s) {
    if (!sent.any) return true;
    const double since = now_s - sent.at_s;
    if (since < 0 || since >= kThinKeepSeconds) return true;
    const double speed = std::hypot(sent.vx, sent.vy);
    if (std::hypot(vx - sent.vx, vy - sent.vy) > kThinTurnShare * std::max(speed, 1.0)) return true;
    return std::hypot(sent.x + sent.vx * since - x, sent.y + sent.vy * since - y) > kThinDriftCm;
}

}  // namespace aoc::world
