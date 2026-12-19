#include "features/combat/data/tank_wall_interception.h"
#include "world/lingering_zones.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace aoc::combat {
namespace {
// Installed BP_Tank_Wall Cube_GEN_VARIABLE: Engine/BasicShapes/Cube,
// relative location(-4,-19,106), scale(.8,10.2,1.75), Projectile=Block.
// Probe: artifacts/tank-audit/assets/blueprints/BP_Tank_Wall.json:615;
// artifacts/tank-defense/wall/Cube.json BodySetup_1.AggGeom.BoxElems is
// 100x100x100cm. The scaled half extents below are that actual collision
// Cube, not the four visible WALL meshes (which have NoCollision).
constexpr std::array<double, 3> kCubeOffset{-4, -19, 106};
constexpr std::array<double, 3> kCubeHalfExtents{40, 510, 87.5};
// Chosen so a body that clears the corner does not graze the cube. Not a
// retail length.
constexpr double kPathClearanceCm = 25.0;
// A walker is clear of the Cube only on another floor. Its z is its feet plus
// its standing height (world/standing_height.h standing_height_cm: 1.5 x 96 +
// 2 = 146 for a goblin, 290 for the tall classes) and the wall's z is the
// ground or the caster's pawn z, ground + kPlayerStandingHeightCm 98
// (world/monster_definition.h; game_server_combat.cpp stands_on_caster).
// 290 + 98 + the Cube's own 106 offset is under 500, and a floor over the
// ground is metres higher (kGmOnLandscapeBandCm's comment). Chosen, not read:
// a false detour under a bridge is cheap, a walk through the wall is the bug.
constexpr double kSameFloorBandCm = 500.0;

struct Frame {
    double c;
    double s;
};

// Only called for a standing wall, whose yaw `standing_wall` has checked.
Frame frame_of(const world::StandingZone& wall) {
    const double angle = wall.owner_yaw() * std::numbers::pi / 180.0;
    return {std::cos(angle), std::sin(angle)};
}

std::array<double, 3> to_local(const Frame& frame, const world::StandingZone& wall,
                               const std::array<double, 3>& point) {
    const double x = point[0] - wall.x();
    const double y = point[1] - wall.y();
    return {frame.c * x + frame.s * y - kCubeOffset[0],
            -frame.s * x + frame.c * y - kCubeOffset[1],
            point[2] - wall.z() - kCubeOffset[2]};
}

std::array<double, 3> to_world(const Frame& frame, const world::StandingZone& wall,
                               double local_x, double local_y, double z) {
    const double lx = local_x + kCubeOffset[0];
    const double ly = local_y + kCubeOffset[1];
    return {wall.x() + frame.c * lx - frame.s * ly,
            wall.y() + frame.s * lx + frame.c * ly, z};
}

bool standing_wall(const world::StandingZone& wall, double radius,
                   std::chrono::steady_clock::time_point now) {
    return wall.record().id == kTankWallRecord && wall.visible(now) && !wall.expired(now)
        && std::isfinite(radius) && radius >= 0 && std::isfinite(wall.owner_yaw());
}

bool slab_hits(const std::array<double, 3>& a, const std::array<double, 3>& b,
               const std::array<double, 3>& half, size_t axes) {
    double enters = 0, leaves = 1;
    for (size_t axis = 0; axis < axes; ++axis) {
        if (!std::isfinite(a[axis]) || !std::isfinite(b[axis])) return false;
        const double step = b[axis] - a[axis];
        if (std::abs(step) < 1e-12) {
            if (a[axis] < -half[axis] || a[axis] > half[axis]) return false;
            continue;
        }
        double first = (-half[axis] - a[axis]) / step, last = (half[axis] - a[axis]) / step;
        if (first > last) std::swap(first, last);
        enters = std::max(enters, first);
        leaves = std::min(leaves, last);
        if (enters > leaves) return false;
    }
    return true;
}

// The point on the outer clearance box, on the face nearest to a local point
// that lies inside the inflated footprint.
std::array<double, 3> nearest_edge(const Frame& frame, const world::StandingZone& wall,
    std::array<double, 3> local, const double limits[2], double z) {
    const double gap_x = limits[0] - std::abs(local[0]);
    const double gap_y = limits[1] - std::abs(local[1]);
    const int axis = gap_x <= gap_y ? 0 : 1;
    local[axis] = (local[axis] < 0 ? -1.0 : 1.0) * limits[axis];
    return to_world(frame, wall, local[0], local[1], z);
}

bool inside_footprint(const std::array<double, 3>& local, double radius) {
    return std::abs(local[0]) < kCubeHalfExtents[0] + radius
        && std::abs(local[1]) < kCubeHalfExtents[1] + radius;
}

// Whether a leg crosses the footprint, judged by XY alone: a detour's own
// legs carry a made-up z, so only the original leg's height decides whether
// a detour is needed (`tank_wall_blocks_ground`).
bool footprint_hit_xy(const world::StandingZone& wall, const std::array<double, 3>& from,
                      const std::array<double, 3>& to, double radius) {
    const Frame frame = frame_of(wall);
    const auto a = to_local(frame, wall, from), b = to_local(frame, wall, to);
    const std::array<double, 3> half{kCubeHalfExtents[0] + radius, kCubeHalfExtents[1] + radius, 0};
    return slab_hits(a, b, half, 2);
}

std::vector<std::array<double, 3>> candidate_points(const world::StandingZone& wall,
    const std::array<double, 3>& from, const std::array<double, 3>& to, double radius) {
    if (!footprint_hit_xy(wall, from, to, radius)) return {};
    const Frame frame = frame_of(wall);
    const double limits[2] = {kCubeHalfExtents[0] + radius + kPathClearanceCm,
                              kCubeHalfExtents[1] + radius + kPathClearanceCm};
    const auto start = to_local(frame, wall, from);
    const auto dest = to_local(frame, wall, to);
    // A corner cut from a point already past one end still clips the long
    // footprint. Each candidate stays on one outside edge: the start and the
    // destination projected onto that edge, pushed out of the slab if they
    // would sit on it.
    std::vector<std::array<double, 3>> best;
    double best_len = 1e300;
    for (int axis = 0; axis < 2; ++axis) {
        for (const double sign : {1.0, -1.0}) {
            const int other = 1 - axis;
            auto project = [&](const std::array<double, 3>& point) {
                std::array<double, 3> out{0, 0, from[2]};
                out[axis] = sign * limits[axis];
                double along = point[other];
                if (std::abs(along) < limits[other]) along = along >= 0 ? limits[other] : -limits[other];
                out[other] = along;
                return out;
            };
            const auto near = project(start);
            const auto far = project(dest);
            std::vector<std::array<double, 3>> worlds{to_world(frame, wall, near[0], near[1], from[2])};
            if (near[0] != far[0] || near[1] != far[1])
                worlds.push_back(to_world(frame, wall, far[0], far[1], from[2]));
            bool clipped = footprint_hit_xy(wall, from, worlds.front(), radius)
                        || footprint_hit_xy(wall, worlds.back(), to, radius);
            for (size_t i = 1; i < worlds.size() && !clipped; ++i)
                clipped = footprint_hit_xy(wall, worlds[i - 1], worlds[i], radius);
            if (clipped) continue;
            double len = std::hypot(worlds.front()[0] - from[0], worlds.front()[1] - from[1])
                       + std::hypot(to[0] - worlds.back()[0], to[1] - worlds.back()[1]);
            for (size_t i = 1; i < worlds.size(); ++i)
                len += std::hypot(worlds[i][0] - worlds[i - 1][0], worlds[i][1] - worlds[i - 1][1]);
            if (len < best_len) {
                best_len = len;
                best = std::move(worlds);
            }
        }
    }
    return best;
}

// The points a leg walks: nothing but `to` when it crosses no wall. A start
// inside the footprint leaves by the nearest edge; a destination inside it is
// replaced by the edge point on its side, so no leg ends in or crosses the
// Cube. The last point is the leg's finish: `to`, or its replacement.
std::vector<std::array<double, 3>> clearance_points(const world::StandingZone& wall,
    const std::array<double, 3>& from, const std::array<double, 3>& to, double radius,
    std::chrono::steady_clock::time_point now) {
    if (!tank_wall_blocks_ground(wall, from, to, radius, now)) return {to};
    const Frame frame = frame_of(wall);
    const double limits[2] = {kCubeHalfExtents[0] + radius + kPathClearanceCm,
                              kCubeHalfExtents[1] + radius + kPathClearanceCm};
    std::vector<std::array<double, 3>> out;
    auto leg_from = from;
    auto leg_to = to;
    if (const auto local = to_local(frame, wall, from); inside_footprint(local, radius)) {
        leg_from = nearest_edge(frame, wall, local, limits, from[2]);
        out.push_back(leg_from);
    }
    if (const auto local = to_local(frame, wall, to); inside_footprint(local, radius))
        leg_to = nearest_edge(frame, wall, local, limits, to[2]);
    const auto around = candidate_points(wall, leg_from, leg_to, radius);
    out.insert(out.end(), around.begin(), around.end());
    out.push_back(leg_to);
    return out;
}
} // namespace

bool wall_projectile_contact_enabled(std::string_view type, bool hits_non_targets) {
    return hits_non_targets && (type == "PROJECTILE_Straight" || type == "PROJECTILE_Homing"
        || type == "PROJECTILE_HomingArcing");
}

bool tank_wall_intercepts(const world::StandingZone& wall,
    const std::array<double, 3>& from, const std::array<double, 3>& to,
    double radius, std::chrono::steady_clock::time_point now) {
    if (!standing_wall(wall, radius, now)) return false;
    const Frame frame = frame_of(wall);
    const auto a = to_local(frame, wall, from), b = to_local(frame, wall, to);
    const std::array<double, 3> half{kCubeHalfExtents[0] + radius, kCubeHalfExtents[1] + radius,
                                     kCubeHalfExtents[2] + radius};
    return slab_hits(a, b, half, 3);
}

bool tank_wall_blocks_ground(const world::StandingZone& wall,
    const std::array<double, 3>& from, const std::array<double, 3>& to,
    double radius, std::chrono::steady_clock::time_point now) {
    if (!standing_wall(wall, radius, now)) return false;
    const Frame frame = frame_of(wall);
    const auto a = to_local(frame, wall, from), b = to_local(frame, wall, to);
    // The Cube stands on the ground only for a walker at its height: a leg
    // wholly above or below its vertical extent (a bridge over the wall, or
    // the ground under one) is not blocked.
    const double reach = kCubeHalfExtents[2] + radius + kSameFloorBandCm;
    if ((a[2] > reach && b[2] > reach) || (a[2] < -reach && b[2] < -reach)) return false;
    return footprint_hit_xy(wall, from, to, radius);
}

std::vector<std::array<double, 3>> route_around_tank_wall(const world::StandingZone& wall,
    const std::vector<std::array<double, 3>>& path, double radius,
    std::chrono::steady_clock::time_point now) {
    if (path.size() < 2) return path;
    std::vector<std::array<double, 3>> out;
    out.reserve(path.size() + 2);
    out.push_back(path.front());
    for (size_t i = 1; i < path.size(); ++i) {
        const auto leg = clearance_points(wall, out.back(), path[i], radius, now);
        out.insert(out.end(), leg.begin(), leg.end());
    }
    return out;
}

} // namespace aoc::combat
