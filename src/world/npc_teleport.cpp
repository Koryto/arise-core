#include "world/npc_teleport.h"

#include "world/npc_walk.h"
#include "world/standing_height.h"

#include <cmath>

namespace aoc::world {

NpcTeleport in_front_of_instigator(const TeleportAnchor& instigator, double creature_radius_cm,
                                   double creature_standing_height_cm, const TerrainHeights& terrain) {
    constexpr double kRadiansPerDegree = 3.14159265358979323846 / 180.0;
    // `Direction` (1, 0, 0) turned by a yaw-only rotation is the anchor's
    // own facing; the length is `radius(target) + radius(anchor) + Padding`
    // (docs/re/teleport-scripts.txt, `CalculateDesiredLocation`, :108-131).
    const double yaw = instigator.yaw_deg * kRadiansPerDegree;
    const double ahead = creature_radius_cm + instigator.radius_cm + kInFrontOfInstigatorPaddingCm;
    NpcTeleport to;
    to.x_cm = instigator.x_cm + std::cos(yaw) * ahead;
    to.y_cm = instigator.y_cm + std::sin(yaw) * ahead;
    to.z_cm = gm_spawn_height_cm(instigator.z_cm, terrain.ground(instigator.x_cm, instigator.y_cm),
                                 terrain.ground(to.x_cm, to.y_cm), creature_standing_height_cm);
    // `MakeRotFromZX(up, Normal(anchor - location))`: the yaw toward the
    // anchor from where it now stands (:197).
    to.yaw_deg = heading_deg(instigator.x_cm - to.x_cm, instigator.y_cm - to.y_cm);
    return to;
}

bool pull_keeps_height(const SpawnGround& placed) {
    return !placed.known || (placed.far_out && !placed.was_inside && !placed.buried && !placed.cramped);
}

bool pull_floor_too_far(const SpawnGround& placed, double anchor_feet_cm, double standing_cm) {
    return placed.known && !pull_keeps_height(placed) &&
           std::abs(placed.z - standing_cm - anchor_feet_cm) > kInFrontOfInstigatorVerticalToleranceCm;
}

NpcTeleport pull_destination(const NpcTeleport& to, const SpawnGround& placed) {
    if (pull_keeps_height(placed)) return to;
    NpcTeleport out = to;
    out.x_cm = placed.x;
    out.y_cm = placed.y;
    out.z_cm = placed.z;
    return out;
}

}  // namespace aoc::world
