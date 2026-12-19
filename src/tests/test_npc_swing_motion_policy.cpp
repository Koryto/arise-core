// Unit tests for aoc::abilities::NpcSwingMotionPolicy.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "abilities/npc_swing_motion_policy.h"

#include <cassert>
#include <cstdio>

int main() {
    using namespace aoc::abilities;
    using namespace aoc::world;

    // 1. Gap-closing motion names include charges, spins, barrages, ravages, divebombs,
    //    pounces, mushroom missiles, slashing swirls, ethereal shifts, spincharges, and
    //    non-stationary headbutts, while excluding stationary headbutts and stationary bashes.
    assert(NpcSwingMotionPolicy::has_gap_closing_motion_name("GraveyardGolem_BoundingCharge"));
    assert(NpcSwingMotionPolicy::has_gap_closing_motion_name("BanditPirateCaptain_CutlassBarrage"));
    assert(NpcSwingMotionPolicy::has_gap_closing_motion_name("Bear_Ravage"));
    assert(!NpcSwingMotionPolicy::has_gap_closing_motion_name("GoblinFlayer_SeveringSpin"));
    assert(NpcSwingMotionPolicy::has_gap_closing_motion_name("Hawk_Divebomb"));
    assert(NpcSwingMotionPolicy::has_gap_closing_motion_name("Spider_Giant_Pounce"));
    assert(NpcSwingMotionPolicy::has_gap_closing_motion_name("Mycellion_MushroomMissile"));
    assert(NpcSwingMotionPolicy::has_gap_closing_motion_name("LivingGeode_SlashingSwirl"));
    assert(NpcSwingMotionPolicy::has_gap_closing_motion_name("AshenHaunt_EtherealShift"));
    assert(NpcSwingMotionPolicy::has_gap_closing_motion_name("Hoarder_SpinCharge"));
    assert(NpcSwingMotionPolicy::has_gap_closing_motion_name("Ram_Headbutt"));
    assert(NpcSwingMotionPolicy::has_gap_closing_motion_name("Goblin_Headbutt"));
    assert(!NpcSwingMotionPolicy::has_gap_closing_motion_name("Goblin_StationaryHeadbutt"));
    assert(!NpcSwingMotionPolicy::has_gap_closing_motion_name("BanditCaptain_Bash"));
    assert(!NpcSwingMotionPolicy::has_gap_closing_motion_name("SkeletonReaper_Slice"));

    // 2. is_gap_closing_travel catches within_cm-only charge/ravage options whose gate exceeds volume reach.
    {
        NpcPlanOption opt;
        opt.within_cm = 1800.0;
        NpcSwing ravage;
        ravage.ability = "Bear_Ravage";
        ravage.reach_from_record = true;
        ravage.reach_cm = 300.0;
        assert(NpcSwingMotionPolicy::is_gap_closing_travel(&opt, ravage, 0.0, 100.0));

        // Stationary bash with within_cm = 900 is NOT gap-closing travel.
        NpcPlanOption bash_opt;
        bash_opt.within_cm = 900.0;
        NpcSwing bash;
        bash.ability = "BanditCaptain_Bash";
        bash.reach_from_record = true;
        bash.reach_cm = 250.0;
        assert(!NpcSwingMotionPolicy::is_gap_closing_travel(&bash_opt, bash, 0.0, 100.0));

        // Projectile shots (flight > 0) are never gap-closing travel.
        assert(!NpcSwingMotionPolicy::is_gap_closing_travel(&opt, ravage, 0.5, 100.0));

        // #1970: GoblinFlayer_SeveringSpin is a walk-while-spinning follow-up (stop_movement=false),
        // NOT a gap-closing teleport lunge; it closes via normal chase walker instead.
        NpcPlanOption follow_up_opt;
        follow_up_opt.within_cm = std::nullopt;
        NpcSwing spin;
        spin.ability = "GoblinFlayer_SeveringSpin";
        spin.reach_from_record = true;
        spin.reach_cm = 160.0;
        assert(!NpcSwingMotionPolicy::is_gap_closing_travel(&follow_up_opt, spin, 0.0, 34.0));

        // Stationary follow-up bash without within_cm is still NOT gap-closing travel.
        assert(!NpcSwingMotionPolicy::is_gap_closing_travel(&follow_up_opt, bash, 0.0, 34.0));

        // Root-motion rush bash (BanditCaptain_Bash with within_cm = 900 > 250 + 100) DOES close gap.
        NpcSwing rm_bash = bash;
        rm_bash.root_motion_montage = true;
        assert(NpcSwingMotionPolicy::is_gap_closing_travel(&bash_opt, rm_bash, 0.0, 100.0));

        // Same root-motion bash within melee range (within_cm = 350 <= 250 + 100) does NOT travel.
        NpcPlanOption melee_bash_opt;
        melee_bash_opt.within_cm = 350.0;
        assert(!NpcSwingMotionPolicy::is_gap_closing_travel(&melee_bash_opt, rm_bash, 0.0, 100.0));

        // Banded root-motion gap-closer (Firebrand ClawStrike_RM_L/R: within_cm = 950, beyond_cm = 425,
        // threshold = 510.555 + 100 = 610.555 < 950) DOES drive gap-closing travel across 425..950 cm.
        NpcPlanOption claw_far_opt;
        claw_far_opt.within_cm = 950.0;
        claw_far_opt.beyond_cm = 425.0;
        NpcSwing claw_rm;
        claw_rm.ability = "ElderDragon_Fire_ClawStrike_RM_L";
        claw_rm.reach_from_record = true;
        claw_rm.reach_cm = 510.555;
        claw_rm.root_motion_montage = true;
        assert(NpcSwingMotionPolicy::is_gap_closing_travel(&claw_far_opt, claw_rm, 0.0, 100.0));
        claw_rm.ability = "ElderDragon_Fire_ClawStrike_RM_R";
        assert(NpcSwingMotionPolicy::is_gap_closing_travel(&claw_far_opt, claw_rm, 0.0, 100.0));

        // Normal close claws (!beyond_cm) stay false even with root_motion_montage.
        NpcPlanOption claw_close_opt;
        claw_close_opt.within_cm = 950.0;
        assert(!NpcSwingMotionPolicy::is_gap_closing_travel(&claw_close_opt, claw_rm, 0.0, 100.0));

        // Non-root-motion banded swing whose threshold >= beyond_cm stays false.
        NpcSwing claw_static = claw_rm;
        claw_static.root_motion_montage = false;
        assert(!NpcSwingMotionPolicy::is_gap_closing_travel(&claw_far_opt, claw_static, 0.0, 100.0));
    }

    // 2b. charge_travel_span closes multi-hit point-hit swings by their first damaging hit
    //     (starting after cast_duration windup when non-held) while keeping long hit-window
    //     charges opening at earliest_window and held Raptor_ChargeBite starting at 0.0.
    {
        // Bear_Ravage: cast=1.1827, hits at 3.0 and 4.0 -> travel 1.1827..3.0.
        NpcSwing ravage;
        ravage.ability = "Bear_Ravage";
        ravage.cast_duration = 1.1827;
        NpcSwingLanding h1; h1.at = 3.0; h1.kind = NpcLandingKind::Damage;
        NpcSwingLanding h2; h2.at = 4.0; h2.kind = NpcLandingKind::Damage;
        ravage.landings = {h1, h2};
        const auto span = NpcSwingMotionPolicy::charge_travel_span(ravage);
        assert(span.valid() && span.start_at == 1.1827 && span.until == 3.0);

        // BanditPirateCaptain_CutlassBarrage: Self hit at 0.02, first damage at 0.55, last at 5.83 -> 0.0..0.55.
        NpcSwing barrage;
        barrage.ability = "BanditPirateCaptain_CutlassBarrage";
        barrage.cast_duration = 5.82;
        NpcSwingLanding s0; s0.at = 0.0211; s0.kind = NpcLandingKind::Self;
        NpcSwingLanding d1; d1.at = 0.5493; d1.kind = NpcLandingKind::Damage;
        NpcSwingLanding d2; d2.at = 5.833; d2.kind = NpcLandingKind::Damage;
        barrage.landings = {s0, d1, d2};
        const auto bspan = NpcSwingMotionPolicy::charge_travel_span(barrage);
        assert(bspan.valid() && bspan.start_at == 0.0 && bspan.until == 0.5493);

        // Held Raptor_ChargeBite: releases_at = 1.7, cast = 1.7, bite at 2.31 -> starts at 0.0..2.31.
        NpcSwing raptor;
        raptor.ability = "Raptor_ChargeBite";
        raptor.cast_duration = 1.7;
        raptor.releases_at = 1.7;
        NpcSwingLanding bite; bite.at = 2.3084; bite.kind = NpcLandingKind::Damage;
        raptor.landings = {bite};
        const auto rspan = NpcSwingMotionPolicy::charge_travel_span(raptor);
        assert(rspan.valid() && rspan.start_at == 0.0 && rspan.until == 2.3084);

        // Ram_Charge: pure long hit window 1.48..2.78 -> starts at 1.48..2.78.
        NpcSwing ram;
        ram.ability = "Ram_Charge";
        ram.cast_duration = 1.5;
        NpcSwingLanding win; win.window = true; win.at = 1.48; win.until = 2.78;
        ram.landings = {win};
        const auto ram_span = NpcSwingMotionPolicy::charge_travel_span(ram);
        assert(ram_span.valid() && ram_span.start_at == 1.48 && ram_span.until == 2.78);
    }

    // 3. wants_target_primitive_on_jump preserves Targets[0] on held charge/spin releases.
    {
        NpcSwing held_charge;
        held_charge.ability = "GraveyardGolem_BoundingCharge";
        held_charge.charges = true;
        held_charge.releases_at = 1.2;
        assert(NpcSwingMotionPolicy::wants_target_primitive_on_jump(0x1234, held_charge));
        assert(!NpcSwingMotionPolicy::wants_target_primitive_on_jump(0, held_charge));
    }

    // 4. Lunge walker preemption allows back/chase/ambient/home while respecting GM walk/push/leash.
    assert(NpcSwingMotionPolicy::can_lunge_override_walker(true, false, false, false));
    assert(NpcSwingMotionPolicy::can_lunge_override_walker(false, true, false, false));
    assert(NpcSwingMotionPolicy::can_lunge_override_walker(false, false, true, false));
    assert(NpcSwingMotionPolicy::can_lunge_override_walker(false, false, false, true));
    assert(!NpcSwingMotionPolicy::can_lunge_override_walker(false, false, false, false));

    std::puts("test_npc_swing_motion_policy: ok");
    return 0;
}
