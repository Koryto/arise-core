// Unit tests for aoc::abilities::NpcLandingRangePolicy.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "abilities/npc_landing_range_policy.h"

#include <cassert>
#include <cmath>
#include <cstdio>

int main() {
    using namespace aoc::abilities;
    using namespace aoc::world;

    // 1. SkeletonReaper_Slice / Guillotine: authored 250 cm frontal box with usage_range_cm == 0
    //    and StateTree within_cm = 800 cm -> clamped to volume reach so dealt_by_volume uses the box!
    {
        NpcPlanOption opt;
        opt.ability = "SkeletonReaper_Slice";
        opt.within_cm = 800.0;

        NpcSwing swing;
        swing.ability = "SkeletonReaper_Slice";
        swing.reach_from_record = true;
        swing.reach_cm = 250.0;
        swing.usage_range_cm = 0.0;
        swing.charges = false;

        const double radii = 40.0 + 22.0;
        const double start_edge = NpcLandingRangePolicy::effective_volume_start_edge_cm(opt, swing, radii);
        assert(std::abs(start_edge - (250.0 - radii)) < 1e-6);
    }

    // 2. Far-gate root-motion leap (CrawlerAutomata_Vault 1600 cm, usage_range 400 cm) stays unclamped.
    {
        NpcPlanOption opt;
        opt.ability = "CrawlerAutomata_Vault";
        opt.within_cm = 1600.0;

        NpcSwing swing;
        swing.ability = "CrawlerAutomata_Vault";
        swing.reach_from_record = true;
        swing.reach_cm = 100.0;
        swing.usage_range_cm = 400.0;

        const double start_edge = NpcLandingRangePolicy::effective_volume_start_edge_cm(opt, swing, 62.0);
        assert(std::abs(start_edge - 1600.0) < 1e-6);
    }

    // 3. Deer_Melee_Targeting: check_validity=false, valid_distance=280, within_cm=300 -> bounded to
    //    470 cm (300 + 70 + 100 unchecked grace, instead of 770 cm) with StateTree option, and 380 cm
    //    (instead of infinite) when option == nullptr.
    {
        NpcPlanOption deer_opt;
        deer_opt.within_cm = 300.0;

        const auto with_opt = NpcLandingRangePolicy::bounded_lock_on_cap_cm(
            &deer_opt, 300.0, 70.0, 400.0, false, 280.0, 280.0);
        assert(with_opt && std::abs(*with_opt - 470.0) < 1e-6);

        const auto legacy = NpcLandingRangePolicy::bounded_lock_on_cap_cm(
            nullptr, 0.0, 70.0, 400.0, false, 280.0, 280.0);
        assert(legacy && std::abs(*legacy - 380.0) < 1e-6);
    }

    // 3b. #1963: unchecked valid_distance smaller than the StateTree gate never shrinks the cap
    //     below landing_edge + radii + unchecked grace.
    {
        // Bull Alligator / Crocodile_Bite: chase.arrival_cm=360, within_cm=500, body=64*1.2=76.8,
        // player=22 (radii=98.8), check_validity=false, valid_distance=100.
        NpcPlanOption croc_bite;
        croc_bite.within_cm = 500.0;
        const auto croc_cap = NpcLandingRangePolicy::bounded_lock_on_cap_cm(
            &croc_bite, 500.0, 76.8 + 22.0, 400.0, false, 100.0, 100.0);
        assert(croc_cap && std::abs(*croc_cap - 698.8) < 1e-6);
        assert(458.8 <= *croc_cap);   // chase arrival (360 + 98.8) lands cleanly
        assert(598.8 <= *croc_cap);   // within_cm start gate (500 + 98.8) lands cleanly
        assert(1000.0 > *croc_cap);   // target fleeing 10 m still misses

        // Zero grace still preserves the start-gate envelope (no clamping below start distance).
        const auto croc_no_grace = NpcLandingRangePolicy::bounded_lock_on_cap_cm(
            &croc_bite, 500.0, 76.8 + 22.0, 0.0, false, 100.0, 100.0);
        assert(croc_no_grace && std::abs(*croc_no_grace - 598.8) < 1e-6);

        // Dunir_Mage_ForgeBurst: chase=1100, within_cm=1500, valid_distance=200 (check_validity=false).
        NpcPlanOption forge_burst;
        forge_burst.within_cm = 1500.0;
        const auto forge_cap = NpcLandingRangePolicy::bounded_lock_on_cap_cm(
            &forge_burst, 1500.0, 44.0, 400.0, false, 200.0, 200.0);
        assert(forge_cap && std::abs(*forge_cap - 1644.0) < 1e-6);
        assert(1144.0 <= *forge_cap);  // chase arrival (1100 + 44) lands cleanly

        // Najash_Hunter_SpearThrust: chase=250, within_cm=425, valid_distance=300 (check_validity=false).
        NpcPlanOption spear_thrust;
        spear_thrust.within_cm = 425.0;
        const auto spear_cap = NpcLandingRangePolicy::bounded_lock_on_cap_cm(
            &spear_thrust, 425.0, 55.0, 400.0, false, 300.0, 300.0);
        assert(spear_cap && std::abs(*spear_cap - 580.0) < 1e-6);
    }

    // 4. Legacy General_SingleTarget (nullptr option, check_validity=false, valid_distance=0)
    //    falls back to swing_reach_cm + grace rather than unlimited range.
    {
        const auto legacy_unbounded = NpcLandingRangePolicy::bounded_lock_on_cap_cm(
            nullptr, 0.0, 70.0, 400.0, false, 0.0, 250.0);
        assert(legacy_unbounded && std::abs(*legacy_unbounded - 650.0) < 1e-6);
    }

    // 5. Existing #1385 Raven_Peck & Wolf_Bite behavior preserved verbatim.
    {
        NpcPlanOption raven_peck;
        raven_peck.within_cm = 250.0;
        const auto peck_cap = NpcLandingRangePolicy::bounded_lock_on_cap_cm(
            &raven_peck, 250.0, 70.0, 400.0, true, 2000.0, 250.0);
        assert(peck_cap && std::abs(*peck_cap - 720.0) < 1e-6);

        NpcPlanOption wolf_bite;
        wolf_bite.within_cm = 270.0;
        const auto wolf_cap = NpcLandingRangePolicy::bounded_lock_on_cap_cm(
            &wolf_bite, 270.0, 118.0, 400.0, false, 0.0, 270.0);
        assert(wolf_cap && std::abs(*wolf_cap - 788.0) < 1e-6);
    }

    std::puts("test_npc_landing_range_policy: ok");
    return 0;
}
