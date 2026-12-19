#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <string_view>
#include <vector>

namespace aoc::world {
class StandingZone;
}

namespace aoc::combat {

// design/lingering-zones.json Tank_Wall zone_id.
inline constexpr uint64_t kTankWallRecord = 0x5429e45a7ea527d2ULL;
// Farthest point of Tank_Wall_Persistent's boxes from the placement:
// |y| 350+500, |x| 175+400 (design/targeting-volumes.json). hypot ≈ 1026.
inline constexpr double kTankWallQueryReachCm = 1100.0;

bool wall_projectile_contact_enabled(std::string_view type, bool hits_non_targets);
bool tank_wall_intercepts(const world::StandingZone& wall,
    const std::array<double, 3>& from, const std::array<double, 3>& to,
    double radius, std::chrono::steady_clock::time_point now);

// The collision cube cannot be stepped up on (BP CanStepUpOn false) and
// occupies the ground under the actor. A creature's path is blocked by that
// footprint even when a zero-radius ray at the actor origin misses the cube
// vertically (the cube bottom is 18.5 cm up).
bool tank_wall_blocks_ground(const world::StandingZone& wall,
    const std::array<double, 3>& from, const std::array<double, 3>& to,
    double radius, std::chrono::steady_clock::time_point now);

// Inserts a waypoint around the nearer end of a standing wall when a segment
// crosses its footprint. An expired wall leaves the path unchanged.
std::vector<std::array<double, 3>> route_around_tank_wall(const world::StandingZone& wall,
    const std::vector<std::array<double, 3>>& path, double radius,
    std::chrono::steady_clock::time_point now);

}  // namespace aoc::combat
