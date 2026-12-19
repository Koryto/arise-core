// Unit tests for aoc::abilities::NpcHitVolumePolicy (degenerate 0-radius volume guard, Blob Catapult).
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "abilities/npc_hit_volume_policy.h"

#include <cassert>
#include <cmath>
#include <cstdio>

int main() {
    using namespace aoc::abilities;

    // 1. Degenerate 0-radius sphere (Ooze_Magma_BlobCatapult_Targeting) is rejected even with lunge or in_place!
    {
        AbilityReach zero_sphere;
        zero_sphere.has_volume = true;
        zero_sphere.shape = 2;  // sphere
        zero_sphere.radius = 0.0f;
        const std::vector<AbilityReach> vols{zero_sphere};

        assert(!NpcHitVolumePolicy::has_usable_volume(vols));
        assert(!NpcHitVolumePolicy::should_evaluate_by_volume(
            /*hit_volumes_enabled=*/true, vols, /*in_place=*/true, /*has_lunge=*/true,
            /*swing_reaches=*/true, 100.0, 50.0, 100.0));
    }

    // 2. Empty volume list is rejected.
    {
        const std::vector<AbilityReach> empty;
        assert(!NpcHitVolumePolicy::has_usable_volume(empty));
        assert(!NpcHitVolumePolicy::should_evaluate_by_volume(true, empty, true, true, true, 100.0, 50.0, 100.0));
    }

    // 3. Valid positive-radius sphere or frontal box evaluates by volume on lunge or within start_edge.
    {
        AbilityReach box;
        box.has_volume = true;
        box.shape = 1;  // box
        box.offset_x = 125.0f;
        box.extent_x = 125.0f;
        box.extent_y = 80.0f;
        box.extent_z = 100.0f;
        const std::vector<AbilityReach> vols{box};

        assert(NpcHitVolumePolicy::has_usable_volume(vols));
        assert(NpcHitVolumePolicy::should_evaluate_by_volume(
            true, vols, false, /*has_lunge=*/true, false, 900.0, 50.0, 100.0));
        assert(NpcHitVolumePolicy::should_evaluate_by_volume(
            true, vols, false, false, false, 200.0, 50.0, 100.0));
        assert(!NpcHitVolumePolicy::should_evaluate_by_volume(
            /*hit_volumes_enabled=*/false, vols, true, true, true, 200.0, 50.0, 100.0));
    }

    // 4. OFFSET_AoE volumes (e.g. ChainsOfSilence, ChainsofSuffocation 350 cm sphere at 2500 cm gate)
    //    always evaluate by volume rather than falling back to 25 m lock-on reach.
    {
        AbilityReach aoe_sphere;
        aoe_sphere.has_volume = true;
        aoe_sphere.shape = 2;
        aoe_sphere.radius = 350.0f;
        aoe_sphere.origin = 1;  // OFFSET_AoE
        const std::vector<AbilityReach> vols{aoe_sphere};

        assert(NpcHitVolumePolicy::has_aoe_origin(vols));
        assert(NpcHitVolumePolicy::should_evaluate_by_volume(
            true, vols, false, false, false, 2500.0, 50.0, 100.0));
    }

    // 5. Animated expanding capsules (`ElderDragon_Fire_HeavyStomp_Targeting` 0x5429e633a5440085 and
    //    `ElderDragon_Fire_HeatWave_Targeting` 0x5429e638ed8001fd: radius 0 at t=0 -> 2500 at t=1.0)
    //    report their peak animated reach across `animation_keys` so `has_usable_volume` accepts them.
    {
        for (int variant = 0; variant < 2; ++variant) {
            AbilityReach wave;
            wave.has_volume = true;
            wave.shape = 3;  // SHAPE_Capsule
            wave.capsule_half_height = 100.0f;
            wave.radius = 0.0f;
            AbilityReach::AnimationKey expand;
            expand.t = 1.0f;
            expand.capsule_radius = 2500.0f;
            wave.animation_keys.push_back(expand);
            if (variant == 1) {
                wave.extent_x = 2000.0f;
                wave.extent_y = 1000.0f;
                wave.extent_z = 700.0f;
            }
            const std::vector<AbilityReach> vols{wave};
            assert(std::abs(volume_forward_reach_cm(wave, 1.0) - 2500.0) < 1e-6);
            assert(std::abs(volume_forward_reach_cm(wave, 2.25) - 2500.0 * 2.25) < 1e-6);
            assert(NpcHitVolumePolicy::has_usable_volume(vols, 1.0));
            assert(NpcHitVolumePolicy::has_usable_volume(vols, 2.25));
            assert(NpcHitVolumePolicy::should_evaluate_by_volume(
                true, vols, false, false, false, 1900.0, 562.5, 100.0, 2.25));
        }
    }

    // 6. Sweeping jaw yaw offset for Firebrand GroundBreath_L/R (-60..+60 and +60..-60 deg across norm_t).
    {
        constexpr uint64_t kGroundBreathL = 0x5429e6339ba60002ULL;
        constexpr uint64_t kGroundBreathR = 0x5429e69159500000ULL;
        assert(std::abs(sweeping_breath_yaw_offset_deg(kGroundBreathL, 0.0) - (-60.0)) < 1e-6);
        assert(std::abs(sweeping_breath_yaw_offset_deg(kGroundBreathL, 0.5) - 0.0) < 1e-6);
        assert(std::abs(sweeping_breath_yaw_offset_deg(kGroundBreathL, 1.0) - 60.0) < 1e-6);
        assert(std::abs(sweeping_breath_yaw_offset_deg(kGroundBreathR, 0.0) - 60.0) < 1e-6);
        assert(std::abs(sweeping_breath_yaw_offset_deg(kGroundBreathR, 0.5) - 0.0) < 1e-6);
        assert(std::abs(sweeping_breath_yaw_offset_deg(kGroundBreathR, 1.0) - (-60.0)) < 1e-6);
        assert(std::abs(sweeping_breath_yaw_offset_deg(0x12345ULL, 0.25)) < 1e-6);
    }

    std::puts("test_npc_hit_volume_policy: ok");
    return 0;
}
