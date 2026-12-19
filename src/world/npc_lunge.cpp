#include "world/npc_lunge.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace aoc::world {

namespace {

// `Speed` as authored, or -- `constant_time` -- the remaining 3D distance
// over what is left of the window (docs/creature-lunges.md, "How fast";
// protocol-ref).
double lunge_speed_cm_s(double authored_speed_cm_s, bool constant_time,
                        double remaining_distance_cm, double remaining_seconds) {
    if (!constant_time) return std::max(0.0, authored_speed_cm_s);
    if (!(remaining_seconds > 0)) return 0.0;
    return std::max(0.0, remaining_distance_cm) / remaining_seconds;
}

}  // namespace

void aim_lunge(NpcWalk& walk, const LungeRule& rule, double goal_x, double goal_y, double goal_z,
              double remaining_seconds) {
    const double yaw_before = walk.yaw_deg;
    const double distance = std::hypot(std::hypot(goal_x - walk.x, goal_y - walk.y), goal_z - walk.z);
    aim_walk(walk, goal_x, goal_y, goal_z);
    if (!rule.force_look_at) walk.yaw_deg = yaw_before;
    walk.speed_cm_s = lunge_speed_cm_s(rule.speed_cm_s, rule.constant_time, distance, remaining_seconds);
}

double lunge_stop_short_cm(double creature_body_radius_cm, double target_body_radius_cm) {
    return std::max(0.0, creature_body_radius_cm) + std::max(0.0, target_body_radius_cm);
}

LungeStop lunge_window_stop(double creature_body_radius_cm, double target_body_radius_cm, bool fixed,
                            bool stop_at_point, double window_stop_short_cm, double distance_cm) {
    LungeStop stop;
    if (stop_at_point) {
        stop.stop_short_cm = 0.0;
        return stop;
    }
    stop.stop_short_cm = lunge_stop_short_cm(creature_body_radius_cm, target_body_radius_cm);
    if (fixed || !std::isfinite(window_stop_short_cm) || !(window_stop_short_cm > 0.0)) return stop;
    stop.stop_short_cm = std::max(stop.stop_short_cm, window_stop_short_cm);
    stop.moves = !(distance_cm <= stop.stop_short_cm);
    return stop;
}

LungeInFlight lunge_in_flight(std::chrono::steady_clock::time_point walker_window_ends_at,
                              std::chrono::steady_clock::time_point window_ends_at) {
    return walker_window_ends_at == window_ends_at ? LungeInFlight::ReAim : LungeInFlight::Replace;
}

std::array<double, 3> relative_lunge_goal(double x, double y, double z, double yaw_deg,
                                          const std::array<float, 3>& local_offset) {
    const double rad = yaw_deg * std::numbers::pi / 180.0;
    const double c = std::cos(rad), s = std::sin(rad);
    const double lx = local_offset[0], ly = local_offset[1], lz = local_offset[2];
    return {x + lx * c - ly * s, y + lx * s + ly * c, z + lz};
}

}  // namespace aoc::world
