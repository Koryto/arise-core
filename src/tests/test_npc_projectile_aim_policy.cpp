// Unit tests for aoc::abilities::NpcProjectileAimPolicy.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "abilities/npc_projectile_aim_policy.h"

#include <cassert>
#include <cstdio>

int main() {
    using namespace aoc::abilities;

    // 1. PROJECTILE_StraightToTarget (trajectory 1, Kill Shot) refreshes aim at release.
    {
        ProjectilePath kill_shot;
        kill_shot.trajectory = ProjectilePath::trajectory_of("PROJECTILE_StraightToTarget");
        kill_shot.angular_speed = 0.0;
        kill_shot.speed = 4500.0;
        kill_shot.radius = 48.0;
        assert(NpcProjectileAimPolicy::refreshes_straight_shot_at_release(kill_shot));
        assert(NpcProjectileAimPolicy::refreshes_aim_at_release(kill_shot, false));
        assert(NpcProjectileAimPolicy::refreshes_aim_at_release(kill_shot, true));
    }

    // 2. PROJECTILE_Straight (trajectory 0, orb/ball) and PROJECTILE_Homing (trajectory 2) do NOT.
    {
        ProjectilePath orb;
        orb.trajectory = ProjectilePath::trajectory_of("PROJECTILE_Straight");
        orb.angular_speed = 0.0;
        assert(!NpcProjectileAimPolicy::refreshes_straight_shot_at_release(orb));
        assert(!NpcProjectileAimPolicy::refreshes_aim_at_release(orb, true));

        ProjectilePath homing;
        homing.trajectory = ProjectilePath::trajectory_of("PROJECTILE_Homing");
        homing.angular_speed = 135.0;
        assert(!NpcProjectileAimPolicy::refreshes_straight_shot_at_release(homing));
        assert(!NpcProjectileAimPolicy::refreshes_aim_at_release(homing, true));
    }

    // 3. PROJECTILE_HomingArcing ground bombs (hits_non_targets=true, angular_speed=0, e.g. OozingBomb/FireBomb)
    //    refresh at release when arcing_at_spot is on; single-target homing throws (hits_non_targets=false, e.g.
    //    Birdperson_ThrowMuck, #1967) stay homing instead of landing at a static ground spot.
    {
        ProjectilePath bomb;
        bomb.trajectory = ProjectilePath::trajectory_of("PROJECTILE_HomingArcing");
        bomb.angular_speed = 0.0;
        bomb.hits_non_targets = true;
        assert(!NpcProjectileAimPolicy::refreshes_straight_shot_at_release(bomb));
        assert(!NpcProjectileAimPolicy::refreshes_aim_at_release(bomb, false));
        assert(NpcProjectileAimPolicy::refreshes_aim_at_release(bomb, true));

        ProjectilePath muck_throw;
        muck_throw.trajectory = ProjectilePath::trajectory_of("PROJECTILE_HomingArcing");
        muck_throw.angular_speed = 0.0;
        muck_throw.hits_non_targets = false;
        assert(!NpcProjectileAimPolicy::refreshes_straight_shot_at_release(muck_throw));
        assert(!NpcProjectileAimPolicy::refreshes_aim_at_release(muck_throw, false));
        assert(!NpcProjectileAimPolicy::refreshes_aim_at_release(muck_throw, true));
    }

    std::puts("test_npc_projectile_aim_policy: ok");
    return 0;
}
