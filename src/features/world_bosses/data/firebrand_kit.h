#pragma once
// Firebrand, the Devouring Flame (ElderDragon_Fire_C; the world event zLegacy_WorldBoss_Firebrand_Red_Dragon), fought by
// its own StateTree written out: docs/world-bosses.md, "Firebrand".
//
// Its tree, ST_ElderDragon_Fire, keeps every ability behind blackboard integers -- Phase, two accumulators, four
// "leverages" -- and linked subtrees, none of which design generator reads: its plan in
// design/creature-ai-records.json (ST_ElderDragon_Fire#eab7087e0aaa) has no option, so the server fought it by the
// legacy rotation's three abilities (Fury Flame and the two Bursting Pounces). This kit is the tree, state by state
// (indices are its Properties.States, read off the Population export with the class's own parameter bag:
// Elder Dragon's numbers below; docs/world-bosses.md has the walk):
//
//   #4  Combat Initialization  Global Cooldown = InitialCooldown 10, Phase 1 T1 Threshold = RandIntRange(2,3),
//                              Breath Left = RandBool, T2 = 1; then #5: Phase Transition Roar, turn, Ground Breath
//                              L or R by Breath Left, the time stamp.
//   #12 Combat, reselected after every child: #38 Phase 4, #56 Phase 3, #79 Phase 2, #102 Phase 1, first that holds.
//   Phase n:  Go To Phase n+1 under 85% / 40% / 5% health (#103 #80 #57): Phase + 1, T1 = T2 = 0, Global Cooldown 5,
//                 then a Roar and its follow-ups (Fury Flame + Ground Breath; Rain of Fire air gambit; Final Phase
//                 Roar, which lands 5 stacks of ElderDragon_Fire_Enrage_Buff on itself);
//             Air Gambits on T2 (#107 #83 #59 #39), the Global Cooldown out (not Phase 4);
//             AOE on T1, someone it hates within 2500 cm, the Global Cooldown out (not Phase 4): Flame Barrage,
//                 Bursting Pounce, Ground Breath, Fury Flame, by the leverages (#109 #85 #61 #41);
//             White Noise (#183: Heat Wave or Heavy Stomp, T1 + 1) when someone is within 2500 cm;
//             else Basic Attacks (#170: the claws within 425 / 950 cm and 20 deg, then the Tail Swipe on two
//                 behind it) -- Phase 4 has none and chases.
//
// What the server does that the tree's Blueprint scripts do (Flame Barrage living bombs, flame patches, Flame Minions,
// Rain of Fire, Flame Absorption, flight travel & return-to-takeoff) is driven by FirebrandEncounterService
// (features/world_bosses/net/firebrand_encounter.h) alongside `NpcDragonState`.
//
// Pure: the server builds the plan and the sense (net/game_server/npc_attacks.cpp, `fight_with_plan`); test_firebrand_kit
// runs the rules with none.
#include "abilities/npc_attack_plan.h"
#include "world/creature_ai_records.h"
#include "world/npc_aggro.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace aoc::world_bosses {

/// The kit's roles, in the order its plan's options stand (`firebrand_plan`).
enum class FirebrandRole : uint8_t {
    PhaseRoar, FinalRoar, BreathLeft, BreathRight, JumpBack, Pounce, PounceJumpBack, FuryFlame, FlameBarrage,
    HeatWave, HeavyStomp, ClawLeft, ClawRight, ClawFarLeft, ClawFarRight, TailLeft, TailRight, AirBreath,
    MinionSummon, RainOfFire, FlameAbsorption, Count
};
inline constexpr size_t kFirebrandRoles = static_cast<size_t>(FirebrandRole::Count);
inline constexpr size_t firebrand_option(FirebrandRole role) { return static_cast<size_t>(role); }
/// The ability a role casts, by its name in design/ability-definitions.json (the tree's UseAbility AbilityId).
const char* firebrand_ability(FirebrandRole role);

/// Firebrand's class.
inline constexpr const char* kFirebrandClass =
    "/Game/DesignAssets/Population/NPC/Beast/ElderDragon/ElderDragon_Flame/ElderDragon_Fire.ElderDragon_Fire_C";

/// Static metadata helpers for Firebrand's encounter kit.
struct FirebrandKit {
    /// Blueprint-only `FAbilityHitRecord` IDs whose Niagara FX are never referenced by any `FAbilityRecord::HitsIds`
    /// and therefore must be preloaded in `ReplicatedRecordsToLoad` (`TypeId = kAbilityHitTypeId`) at actor open so
    /// `SpawnParticleFX(..., bLoadIfNotLoaded = false)` spawns their particles (e.g. `NS_FlameBarrage`).
    static std::vector<uint64_t> preload_hit_records();
};

/// The numbers the tree and ElderDragon_Fire_C's own parameter bag give (docs/world-bosses.md cites each).
struct FirebrandRules {
    double initial_cooldown_s = 10;            // InitialCooldown
    double cooldown_after_significance_s = 5;  // CooldownafterSignificance
    double white_noise_cooldown_s = 7;         // WhiteNoiseCooldown
    double basic_range_cm = 425, basic_far_range_cm = 950, basic_angle_deg = 20;  // BasicAttackRange, _RM; #171 #174
    double basic_wait_s = 0.25;                // #178 Basic Attack Post Wait
    double tail_cooldown_s = 15, tail_within_cm = 1100, tail_behind_deg = 120;  // #179
    int tail_behind_count = 2;
    double near_cm = 2500;                     // "GetDistanceBetween(GetSource(),@) < 2500." on AOE and White Noise
    double point_blank_cm = 3500;              // #42 #62 #86
    double point_blank_share = 0.25;
    double pounce_max_cm = 3300, pounce_min_cm = 1800;   // BurstingPounceMaxRange, BurstingPounceMinRange
    double breath_max_cm = 4000, breath_min_cm = 700;    // GroundBreathMaxRange, GroundBreathMinRange
    double breath_optimal_min_cm = 1500, breath_optimal_max_cm = 3000;  // GroundBreathOptimalDis*
    double air_breath_reach_cm = 12300;        // the line selector's Box.X 10000 + Offset 2300 (#126, #138)
    double air_release_s = 2.75, air_repeat_release_s = 3.0, air_post_wait_s = 0.5;  // #129, #141, #143
    double absorb_delay_s = 1.0;               // #149
    double flame_patch_radius_cm = 4000;       // FlamePatchCounterRadius (STC_ElderDragon_Fire_FlameBarrageChance)
    int flame_patch_min = 8, flame_patch_max = 16;   // FlamePatchMinNumber, FlamePatchMaxNumber
    double minion_patches_range_cm = 4500;     // #84 STC_ElderDragon_CheckFlamePatchesInProximity
    int minion_patches_min = 10;
    double absorb_patches_range_cm = 4500;     // #150
    int absorb_patches_min = 5;
    double rotation_rate_deg_s = 180.0;        // ElderDragon_Fire.json CharMoveComp.RotationRate.Yaw
    double breath_turn_for_s = 2.0;            // Windup before GroundBreath_L/R hit window opens at 2.0667 s
    double white_noise_turn_for_s = 1.4;       // Windup before HeatWave/HeavyStomp hit window opens at 1.4 s
    double air_breath_turn_for_s = 2.2;        // Windup before AirMobileStraightBreath sweep starts at 2.2333 s
    double default_scale = 2.25;               // ElderDragon_Fire.json DefaultScale (CapsuleRadius 250.0)
    std::vector<double> phase_steps{0.85, 0.40, 0.05};   // #103, #80, #57 AoCSTC_HealthPercentageCheck
};

/// Somebody the dragon hates, where the server knows where they stand.
struct HatedSpot {
    std::string key;
    double centre_cm = 0;   // centre to centre, as the tree's selectors and expressions measure (Vector_Distance)
    double edge_cm = 0;     // edge to edge, as an AoCSTC_DistanceCheck measures
    double off_deg = 0;     // off the dragon's facing, 0..180 (GetAngleBetween(GetSource(), @))
};

/// What a tick knows beyond `abilities::PlanContext`.
struct FirebrandSense {
    std::string target;                 // the key it fights (`NpcFight::target`)
    std::vector<HatedSpot> hated;       // every hated character with a known place, its target among them
    /// Its own lingering zones within a distance (GetOwnedLingeringZones): every one, and its flame patches alone
    /// (ElderDragon_Fire_FlamePatch). Null: none.
    const std::function<int(double range_cm, bool flame_patches_only)>* owned_zones = nullptr;
};

/// The plan the kit is fought by: its options the roles in `FirebrandRole` order, each its ability by name and id,
/// stopping it (every UseAbility of the tree says bShouldStopMovement); the tree's MoveTo (#55, #177: arrival 50 cm);
/// the leash and reset of `tree_plan` where given.
world::NpcCombatPlan firebrand_plan(const abilities::AbilityCatalog& abilities, const world::NpcCombatPlan* tree_plan);

/// The kit's plan resolved, as the commander kits' is (`abilities::build_kit_plan`): each role by `inputs.resolve`,
/// else a swing that only plays (`inputs.motion`, else `abilities::resolve_scripted_motion`), said in `motions`;
/// anything else left out (never cast: its link is passed), said in `planned.unresolved`.
struct FirebrandPlan {
    world::NpcCombatPlan plan;
    abilities::NpcPlannedRotation planned;
    std::vector<std::string> motions;
    bool fought_by() const { return planned.any(); }
};
FirebrandPlan build_firebrand_plan(const world::NpcCombatPlan* tree_plan, const abilities::ClassPlanInputs& inputs,
                                   const abilities::ClassPlanData& data);

/// What Firebrand casts next, or nothing (it chases, or waits). Moves `fight.dragon`: its first tick is Combat
/// Initialization; a state in progress goes on (`chain`); with none, the Combat state reselects by phase as the header
/// says. A cast that cannot be thrown (no swing, `context.usable` refuses it, no one in its selector's window) is passed,
/// as a UseAbility that fails completes its state. A wait sets `fight.hold_until`. Sets `fight.dragon.aim` where a
/// target selector picked a hated character other than its target.
std::optional<size_t> firebrand_choose(const world::NpcCombatPlan& plan, const abilities::NpcPlannedRotation& planned,
                                       world::NpcFight& fight, const abilities::PlanContext& context,
                                       const FirebrandSense& sense, std::mt19937& rolls,
                                       const FirebrandRules& rules = {});

/// "Phase 2, T1 1, T2 0, global cooldown 3.2 s" -- for the log.
std::string describe_firebrand(const world::NpcDragonState& dragon, world::NpcFight::Clock::time_point now);

}  // namespace aoc::world_bosses
