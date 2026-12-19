// Unit tests for aoc::abilities::NpcVolumeScalePolicy and AbilityReach::contains geometry.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "abilities/npc_volume_scale_policy.h"
#include "abilities/targeting_catalog.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>

int main() {
    using namespace aoc::abilities;

    // 1. NpcVolumeScalePolicy combines melee_reach_scale with actor DefaultScale safely.
    assert(std::abs(NpcVolumeScalePolicy::effective_volume_scale(1.0, 4.0) - 4.0) < 1e-6);
    assert(std::abs(NpcVolumeScalePolicy::effective_volume_scale(1.2, 2.0) - 2.4) < 1e-6);
    assert(std::abs(NpcVolumeScalePolicy::effective_volume_scale(1.0, 1.25) - 1.25) < 1e-6);
    assert(std::abs(NpcVolumeScalePolicy::effective_volume_scale(1.0, 0.0) - 1.0) < 1e-6);
    assert(std::abs(NpcVolumeScalePolicy::effective_volume_scale(-2.0, 2.0) - 2.0) < 1e-6);
    assert(std::abs(NpcVolumeScalePolicy::effective_volume_scale(
               std::numeric_limits<double>::quiet_NaN(), 3.0) - 3.0) < 1e-6);

    // 2. Scaled CrawlerAutomata_Chop (240-degree cone, max_reach=150, scale=4.0 -> 600 cm)
    //    must hit targets at 110 deg off forward (behind x=0!) up to 600 cm, and miss directly behind (180 deg).
    {
        AbilityReach chop;
        chop.has_volume = true;
        chop.shape = 4;
        chop.angle = 240.0f;
        chop.min_reach = 0.0f;
        chop.max_reach = 150.0f;

        const double scale = NpcVolumeScalePolicy::effective_volume_scale(1.0, 4.0);
        // Directly ahead at 500 cm -> HIT
        assert(chop.contains(500.0, 0.0, 0.0, 22.0, scale));
        // 110 degrees off forward (ahead < 0, across > 0) at 400 cm -> HIT (within 120 deg half-angle)
        const double rad110 = 110.0 * 3.14159265358979323846 / 180.0;
        assert(chop.contains(400.0 * std::cos(rad110), 400.0 * std::sin(rad110), 0.0, 22.0, scale));
        // Directly behind (180 degrees) at 300 cm -> MISS
        assert(!chop.contains(-300.0, 0.0, 0.0, 22.0, scale));
        // Beyond 600 + 22 cm -> MISS
        assert(!chop.contains(650.0, 0.0, 0.0, 22.0, scale));
    }

    // 3. Rotated cone (rotation_yaw = 180 deg, e.g. Beetle_RearWing_Targeting) hits behind caster, misses ahead.
    {
        AbilityReach rear_cone;
        rear_cone.has_volume = true;
        rear_cone.shape = 4;
        rear_cone.angle = 90.0f;
        rear_cone.max_reach = 300.0f;
        rear_cone.rotation_yaw = 180.0f;

        assert(rear_cone.contains(-200.0, 0.0, 0.0, 22.0, 1.0));
        assert(!rear_cone.contains(200.0, 0.0, 0.0, 22.0, 1.0));
    }

    // 4. Rotated box (rotation_yaw = 90 deg, e.g. Crocodile_ScaleBreak) swaps local X/Y extents cleanly.
    {
        AbilityReach rot_box;
        rot_box.has_volume = true;
        rot_box.shape = 1;
        rot_box.extent_x = 300.0f;
        rot_box.extent_y = 50.0f;
        rot_box.rotation_yaw = 90.0f;

        // With 90 deg local yaw, long 300 cm axis lies along +Y/-Y, narrow 50 cm axis along +X/-X.
        assert(rot_box.contains(0.0, 250.0, 0.0, 22.0, 1.0));
        assert(!rot_box.contains(250.0, 0.0, 0.0, 22.0, 1.0));
    }

    std::puts("test_npc_volume_scale_policy: ok");
    return 0;
}
