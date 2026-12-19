#pragma once
// Aim-refresh policy for NPC non-homing projectile swings (`begin_npc_swing`).
//
// Drawn ranged abilities like `Bandit_Aerialist_KillShot` fire a
// `PROJECTILE_StraightToTarget` (`trajectory == 1`, `angular_speed <= 0`) arrow
// after a ~2.0 s draw/cast (`turn_for_s: 1.9`). The NPC visually tracks its
// target throughout the draw, so freezing `shot_origin`/`shot_aim` at cast
// start (`t = 0.0`) caused the server's 82 cm ray to fire at a stale position
// whenever the target strafed before release (~30% unexplained misses).
//
// `NpcProjectileAimPolicy` centralizes which projectile trajectories refresh
// their aim line at the release notify (`landing.at`): both arcing spot throws
// (`lands_at_spot()`, #1788) and straight-to-target non-homing shots.

#include "abilities/projectile_path_catalog.h"

namespace aoc::abilities {

/// Decides whether an NPC projectile swing refreshes its shot line at release time.
class NpcProjectileAimPolicy final {
public:
    /// Returns true iff `path` is a straight-to-target non-homing shot
    /// (`PROJECTILE_StraightToTarget`, `angular_speed <= 0`) that should refresh
    /// its aim line when leaving the bow/hand at `landing.at`.
    static bool refreshes_straight_shot_at_release(const ProjectilePath& path) noexcept;

    /// Returns true iff `path` should arm `fight.aim_owed` to refresh
    /// `shot_origin`/`shot_aim` when the projectile actually leaves at `landing.at`.
    static bool refreshes_aim_at_release(const ProjectilePath& path,
                                         bool arcing_at_spot_enabled) noexcept;
};

}  // namespace aoc::abilities
