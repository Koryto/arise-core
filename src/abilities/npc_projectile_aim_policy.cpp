#include "abilities/npc_projectile_aim_policy.h"

namespace aoc::abilities {

bool NpcProjectileAimPolicy::refreshes_straight_shot_at_release(const ProjectilePath& path) noexcept {
    return path.trajectory == 1 && path.angular_speed <= 0.0;
}

bool NpcProjectileAimPolicy::refreshes_aim_at_release(const ProjectilePath& path,
                                                      bool arcing_at_spot_enabled) noexcept {
    return (arcing_at_spot_enabled && path.lands_at_spot()) || refreshes_straight_shot_at_release(path);
}

}  // namespace aoc::abilities
