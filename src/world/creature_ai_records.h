#pragma once
// Each creature class's StateTree combat plan, and the aggro level curves,
// as design generator reads them out of the retail trees into
// design/creature-ai-records.json (docs/creature-ai.md, "Per-creature
// plans").
//
// A plan is what the class's tree does once it fights: the state the fight
// loops in, the chase it falls through to (how close it runs, edge to edge,
// and how fast), the attacks it tries in order and what gates each one --
// how near or far the target must be, how wide of its facing, which
// cooldown it waits on, how long into the fight -- the cooldowns each arms
// when its swing ends, its follow-ups, the leash gate with its delay and the
// walk home, and what the arrival resets. Nothing in this header acts on a
// plan: stage 2 of the creature AI hotfix does, and until then a plan is
// read, counted and logged.
//
// A class with no plan -- not in the file, its tree has no fight in it, or
// the file is missing or unreadable -- keeps the server's legacy rotation,
// chase and leash. `load` never throws: a missing or malformed file is an
// empty catalog and a `problem()`.
#include "stats/rich_curve.h"
#include "world/npc_alert.h"
#include "world/season.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

/// The tree's main chase: the AoCSTT_MoveToTarget the fight falls through to.
struct NpcPlanChase {
    std::string state;
    double arrival_cm = 0;          // ArrivalDistance, edge to edge (UCombatHelper::IsWithinReach)
    double speed_multiplier = 1.0;  // SpeedMultiplierExpression, x MaxRunSpeed
    // bCheckLOSAtArrival (true where the export leaves it out): it arrives
    // only where it sees its target, and closes on to MinDistanceIfNoLoS
    // (0 unless the tree sets one) where it does not (`sight.chase_arrival`).
    bool check_los_at_arrival = true;
    double min_distance_if_no_los_cm = 0;
};

/// The leash gate and the walk home it leads into.
struct NpcPlanLeash {
    std::string state;
    double delay_s = 0.1;           // the gate state's Delay Task
    double walk_speed_modifier = 1.0;  // AoCSTT_Movement SpeedModifier, x MaxRunSpeed
    double arrival_cm = 25;         // AoCSTT_Movement ArrivalDistance
    bool spawn_location = false;    // LeashLocationType SpawnLocation; CombatStart otherwise
    std::vector<std::string> gates; // NoTarget, PastPoint, PastTarget, NavAbuse
};

/// What AoCSTT_NpcBehaviorStateIdle resets on arrival home.
struct NpcPlanReset {
    bool full_health = true;        // bSetHealthToFull
    bool clear_hate = true;         // bClearHateAndAgro
};

/// One branch of a rolled value: a chance and a uniform range (low == high
/// for a constant).
struct NpcPlanRollBranch {
    double p = 1.0, low = 0, high = 0;
};

/// A cooldown an option arms when its state completes Succeeded. `seconds`
/// is its length, or for a rolled one its mean; `roll`, where the tree rolls
/// it again each time (design generator, W9: a Cooldown bound
/// to STT_GenerateRandomFloatInRange_C.Output -- the Sickly Goblin's
/// BasicMelee 1.5-2.0 s; W7: an accumulator whose TargetValue is a rolled
/// expression), is what it is drawn from (`attacks.rolled_cooldowns`).
struct NpcPlanArm {
    std::string task;
    double seconds = 0;
    std::vector<NpcPlanRollBranch> roll;   // empty: `seconds` always
};

/// A transition out of an option's state into another option. One
/// `transition` is one group: its chance is rolled once and the first of its
/// options whose own gates pass is started.
struct NpcPlanFollowUp {
    size_t option = 0;
    double p = 1.0;
    int transition = 0;
    // The transition leaves the Rotate To that `option` turns by running: it
    // sits on a state above the transition's target that holds this option's
    // state too, and a StateTree does not enter such a state again
    // (FStateTreeExecutionContext::EnterState, protocol-ref). So
    // the follow-up's `turn_for_s` goes on counting from the swing the combo
    // began with (the Dunir tank's HammerCrashCombo2 and 3 turn only in the
    // first second of the first hammer).
    bool keeps_turn = false;
};

/// AoCSTC_HealthPercentageCheck: the health fraction of the creature itself
/// or of its target against `threshold`, `inverse` flipping it.
struct NpcPlanHealthGate {
    double threshold = 0;
    bool inverse = false;
    bool of_target = false;
};

/// STC_IncreasedRandomChanceForMissingHealth_C (W41, #1654): when
/// `max_chance_threshold >= 1.0` or the subject's health fraction is at or
/// below `max_chance_threshold` (CDO 0.2), passes unconditionally; otherwise
/// passes with probability `stats::rich_curve_eval(keys, 1.0f - hp_frac)`.
struct NpcPlanMissingHealthChance {
    std::string curve;                      // CurveFloat package path in `curves`
    double max_chance_threshold = 0.2;      // HealthThresholdForMaxChance (CDO 0.2)
    bool of_target = false;                 // false: self; true: target
    std::vector<stats::RichKey> keys;       // resolved from `curves` at load time
};

/// Direct StateTree post-ability AoCSTT_ApplyEffect -> AoCSTT_NpcDeath
/// transition (W41, #1654): when `when_effect_id` stands on the creature
/// (OnTick, or on normal swing completion when `when_effect_id == 0`), the
/// server applies `apply_effect_id` directly to self (standing any SpawnNPC add
/// in design/spawn-npcs.json) and, when `npc_death` is true, ends the caster via
/// AoCSTT_NpcDeath without double kill credit.
struct NpcPlanPostEffect {
    uint64_t when_effect_id = 0;
    std::string when_effect;
    uint64_t apply_effect_id = 0;
    std::string apply_effect;
    bool npc_death = false;
};

/// A special attack's initial cooldown: a value its tree rolls once when the
/// fight begins and holds the attack until the fight's own clock passes
/// (design generator, ROLL_TASKS) -- ST_Bandit_Raider's
/// Aggroed STT_SetBBFloat, 65% RandDoubleRange(6, 9) and 0 otherwise;
/// ST_Minotaur_Berserker's RandDoubleRange(4, 8). Its distribution: each
/// branch a chance and a uniform range (low == high for a constant).
struct NpcPlanRoll {
    using Branch = NpcPlanRollBranch;
    std::string key;                // the task that rolls it: options naming one key share one roll
    std::vector<Branch> branches;   // chances that add up to one
};

/// STC_HasEffect_C (op == Present) or STC_EffectCount_C (stack comparison, W31):
/// an effect stands, does not stand, or satisfies a stack count comparison on
/// the creature itself or on its target -- the archers' special attacks wait on
/// their own Celerity buff NOT being on (Invert), the berserker's RageStrike on
/// its BloodFury, FleshGolem_BloodPurge on >= 20 stacks.
struct NpcPlanEffectGate {
    enum class CountOp : uint8_t { Present, Eq, Neq, Lt, Lte, Gt, Gte };
    uint64_t effect_id = 0;
    std::string effect;             // its record's name, where the effect records carry it
    bool of_target = false;
    bool present = true;            // for CountOp::Present: holds when on (false: when absent)
    CountOp count_op = CountOp::Present;
    int count = 0;                  // for CountOp != Present: compared against stack sum
    // GetEffectRemainingDuration(GetSource(), <effect>) < x (the generator's W39): holds while the effect's longest
    // standing entry has under this many seconds left -- none standing is 0 (INFERRED) -- in place of `present` and
    // `count_op`. ST_GiantCyclops's FixateSmash waits on its Fixate buff under 2 s.
    std::optional<double> remaining_below_s;
};

/// STC_EliteRankThreshold_C (W31): the creature's own elite rank compared
/// against `threshold` (`>=` when `gte`, `<=` otherwise).
struct NpcPlanEliteRankGate {
    int threshold = 0;
    bool gte = true;
};

/// IsSeason(ESeason::X), stored when the fight began (ST_Minotaur_Streamweaver's
/// `Set Winter`): the gate holds when the season is X (`is`) or is not.
struct NpcPlanSeasonGate {
    Season season = Season::Winter;
    bool is = true;
};

/// STC_TargetsInRangeCheck_C (the generator's W42; bytecode SEEN): at least
/// `at_least` of the creature's hated characters stand within `within_cm` of
/// it (VSize of GetDistanceBetweenActors, read centre to centre: INFERRED).
struct NpcPlanHatedNear {
    double within_cm = 0;
    int at_least = 1;
};

/// What a tree puts on, or takes off, the creature itself outside an attack's
/// hit (the generator's W42): an AoCSTT_ApplyEffect of `stacks` stacks, or with
/// `remove` an STT_RemoveEffect_C of the whole effect.
struct NpcPlanSelfEffect {
    uint64_t effect_id = 0;
    std::string effect;             // its record's name, where the effect records carry it
    int stacks = 1;
    bool remove = false;
};

/// A fight-scoped flag the tree keeps on its blackboard (the generator's W42): a bool as 0/1 or an int, compared
/// (ST_Sklarisha's IsSubmerged == 1, PhaseCycleCount >= 2; ST_CyclopsShamanTotemTree's parent:IsEnraged == 0/1).
/// A flag never set is 0, the blackboard key's default.
struct NpcPlanFlagGate {
    enum class Op : uint8_t { Eq, Neq, Lt, Lte, Gt, Gte };
    std::string name;
    Op op = Op::Eq;
    int value = 0;
};

/// A flag an option's state writes as it is entered (STT_SetBBBool_C, STT_SetBBInt_C): `value`, or with `add`
/// the flag's own value plus `value` (`GetBlackboardInt(GetSource(), "X") + 1`).
struct NpcPlanFlagSet {
    std::string name;
    int value = 0;
    bool add = false;
};

/// Whom an option is thrown at when its tree picks by a utility selector over the hated characters (W42):
/// - Filter: within `within_cm` (centre to centre) and without `without_effect`.
/// - Score: distance over `distance_scale_cm` where set (else 1), times `most_hated_score` for the most hated one,
///   or a preferred distance band `[prefer_beyond_cm, prefer_within_cm]` with random tie-breaking (`random_score`:
///   ST_GiantCyclops ChargeTarget), or picking/using the fight's fixate target (`fixate`: ST_GiantCyclops
///   SetFixateTarget / FixateSmash / TreelessStomp). Considerations are read as multiplied (INFERRED).
struct NpcPlanAim {
    std::optional<double> within_cm;
    uint64_t without_effect = 0;
    std::optional<double> distance_scale_cm;
    double most_hated_score = 1.0;
    std::optional<double> prefer_beyond_cm;
    std::optional<double> prefer_within_cm;
    bool random_score = false;
    bool fixate = false;
};

/// One attack of a plan, with every gate the tree puts on it.
struct NpcPlanOption {
    enum class Via : uint8_t { Child, FollowUp, Sequence };
    std::string state;
    size_t state_index = 0;         // its state's index in the tree: tree order
    uint64_t ability_id = 0;
    std::string ability;            // its name in ability-definitions.json; empty when it has none
    bool at_self = false;           // aimed at the creature itself, not its target
    std::optional<double> within_cm, beyond_cm;         // AoCSTC_DistanceCheck, edge to edge
    std::optional<double> angle_deg, angle_beyond_deg;  // AoCSTC_AngleCheck half-angles
    std::optional<double> min_combat_s, min_tree_s;     // Float Compare on the fight's / tree's clock
    std::optional<double> min_phase_s;                  // ... on its phase's own clock (W39, `NpcFight::phase_began`)
    std::optional<NpcPlanRoll> min_combat_roll;         // Float Compare on the fight's clock against a roll
    std::optional<double> random;                       // Random Threshold
    std::optional<NpcPlanHealthGate> health;
    std::optional<NpcPlanMissingHealthChance> missing_health_chance;  // W41: curve-evaluated missing-health roll
    std::optional<NpcPlanPostEffect> post_effect;                     // W41: direct AoCSTT_ApplyEffect -> AoCSTT_NpcDeath
    std::vector<NpcPlanEffectGate> effects;             // STC_HasEffect_C / STC_EffectCount_C, every one must hold
    std::optional<NpcPlanEliteRankGate> elite_rank;     // STC_EliteRankThreshold_C (W31)
    std::optional<NpcPlanSeasonGate> season;
    std::optional<NpcPlanHatedNear> hated_near;         // STC_TargetsInRangeCheck_C (W42)
    std::vector<NpcPlanFlagGate> flags;                 // the tree's blackboard flags, every one must hold (W42)
    // GetArraySize(GetSpawnedNpcsFromInstigator()) <= this: its live adds (W42, Skla'Risha SubmergePhase, TotemTree).
    std::optional<int> adds_at_most;
    std::vector<NpcPlanFlagSet> sets;                   // flags its state writes as it is entered (W42)
    std::optional<NpcPlanAim> aim;                      // whom it is thrown at, where not the target (W42)
    // A state that uses no ability (W42, `action`): what it does is its `self_effects`, `sets`, `aim`, and `arms`,
    // then it stands for `wait_s` (its DelayTask) where it waits -- ST_Sklarisha's SubmergeCountdownStart and
    // SubmergedWait, ST_GiantCyclops's SetFixateTarget, ST_CyclopsShamanTotemTree's SpawnMushroom1..8.
    bool action = false;
    std::optional<double> wait_s;
    // The AoCSTT_ApplyEffect / STT_RemoveEffect_C tasks beside its UseAbility (or in an action state) that change
    // effects on the creature itself as its state is entered (W42): Skla'Risha's SplitTailPhaseChange, Tumok's
    // SetFixateTarget, TotemTree's SpawnMushroom1..8.
    std::vector<NpcPlanSelfEffect> self_effects;
    // STC_HasLineOfSight_C (`sight.options`): the target in sight -- out of
    // it with `los_inverse` -- on the Visibility channel, or WorldStatic with
    // `los_world_static_only` (the generator's W13).
    bool line_of_sight = false;
    bool los_inverse = false;
    bool los_world_static_only = false;
    // How fast its state turns the creature to its target while it runs:
    // the RotationSpeed of the AoC Rotate To on its state or one above it,
    // degrees a second (the generator's W14; 1.0 where the tree leaves the
    // task at its default). None: nothing on its way turns it
    // (`chase.tree_turn_rate`, world/npc_turn.h).
    std::optional<double> turn_deg_s;
    // ... and for how long after its state is entered: that Rotate To's
    // RotationDuration, seconds, where the tree sets one above zero (the
    // minotaur's Earth Split, 0.5 of its 1.7 s wind-up). None: for as long
    // as the state runs (`aoc::world::state_turn_rate`).
    std::optional<double> turn_for_s;
    // The generator's W16: after this option's swing the creature picks
    // nothing for this many seconds unless a follow-up takes it first -- the
    // StateTree falls back, unconditioned and last, into a state that only
    // waits (the tank's Combo3 -> HammerCrashComboEarlyFinishWait, 1.0 s).
    std::optional<double> hold_s;
    // ... and the wait, or a state above it, stops the creature
    // (STT_StopMovement_C): it stands where it is for `hold_s`, facing its
    // target, instead of chasing.
    bool hold_stands = false;
    std::vector<std::string> cooldown_checks;
    std::vector<NpcPlanArm> arms;   // in StateCompleted order: a later one for the same task stands
    // Retail's UseAbility tick (protocol-ref) ends an ability that is over Succeeded when (bSucceedIfInterrupted --
    // the constructor's default, protocol-ref -- or not bCurrentAbilityWasInterrupted) and the creature is under no
    // override velocity whose origin is not valid (protocol-ref), and Failed otherwise. A swing a lock cuts short is
    // an interrupted one: it arms and follows up as any other, unless the tree says false here (the generator's
    // W21, `fails_if_interrupted`); then it ends Failed and its StateCompleted (protocol-ref) arms `failure_arm`
    // alone: its own TaskIdentifier, empty for none, FailureCooldown seconds from then. The override-velocity term
    // is not modelled (abilities/npc_attack_plan.cpp `finish_swing`).
    bool succeed_if_interrupted = true;
    NpcPlanArm failure_arm;
    bool stop_movement = false;     // bShouldStopMovement, or an STT_StopMovement_C beside it
    std::vector<NpcPlanFollowUp> follow_ups;
    // The generator's W39, for a plan with `phases`: the phase (an index into them) whose options this is one of --
    // only the fight's current phase is chosen from -- and the phase its swing's end moves the fight into, where its
    // state's completion leads into another (ST_GiantCyclops's TreePlacement into TreePhase). Unset, it is open in
    // every phase: W38's blackboard phase is a gate an option may ask or not (Zammer's Shockwave asks PhaseCounter 2,
    // 3 or 4, his HammerSwings none).
    std::optional<size_t> phase;
    std::optional<size_t> enters_phase;
    Via via = Via::Child;
    // Which of its ability's montages it plays: its place in a chain of
    // follow-ups of that one ability (the tank's HammerCrashCombo1 0, Combo2
    // 1, Combo3 2), counted by the reader from the follow-up edges. 0 for
    // every option no follow-up of the same ability leads into.
    int step = 0;
    // Not from the tree's own reading: a server-made option that keeps an
    // ability the plan dropped on its legacy timer (`NpcPlanDrop`).
    bool legacy_timer = false;
};

/// An ability a tree casts when its creature dies, with the state that casts it.
struct NpcDeathAbility {
    std::string ability;
    uint64_t ability_id = 0;
    std::string state;   // `Root/Dead/Predeath/Spore Explosion (Blind)`
};

/// A tree ability the plan left out because a gate on its way is one the
/// generator does not read (its `kind` "unmodelled": a utility score, an
/// accumulator, an expression), with what could be read of that way: the
/// distance, angle, cooldown, clock and effect gates an And puts on it, and
/// the cooldowns its state arms (`partial`, as an option's gates). The server
/// keeps such an ability on its legacy timer under these (review of hotfix 2,
/// finding 1). Drops of every other kind -- closed by the class's own
/// parameters, outside the fight, entered only by a transition, aimed at
/// something else -- are counted only.
struct NpcPlanDrop {
    std::string state;
    size_t state_index = 0;
    uint64_t ability_id = 0;
    std::string ability;
    std::string why;
    std::optional<NpcPlanOption> partial;
};

/// The numbers a commander kit is fought by (abilities/commander_kit.h, the Harbinger's three Ancient Commanders):
/// ST_Ancient_One's own, read off its states (docs/harbinger/commander-kits.md). A plan that carries them is fought by
/// `abilities::kit_choose`, not `choose_option`, and its options are the kit's roles in `abilities::KitRole` order.
struct NpcKitRules {
    std::string commander;                   // Pall, Siren or Oracle, for the log
    double global_cooldown_s = 1.0;          // "Global Cooldown", armed by Basic Attacks and Special Abilities
    double basic_within_cm = 500, basic_angle_deg = 30;               // Basic Attacks (#93)
    double tank_buster_within_cm = 1500, tank_buster_angle_deg = 30;  // Tank Buster (#73)
    // Complete Special Abilities (#96): the special cooldown, by the sequence index the special was chosen at.
    std::vector<double> special_cooldown_s{9, 9, 6, 6, 9, 6, 6};
    double first_special_s = 0;              // Combat Initialization's SetSpecialAbilityCooldowns (INFERRED 0)
    double after_ultimate_s = 6;             // Post Ult Wait's SetSpecialAbilityCooldowns
    double ultimate_wait_s = 1.5;            // Post Ult Wait's STT Wait
    std::vector<double> health_steps{0.65, 0.30};   // Summon Warden (#62): under these, at phase 1 and 3
    double step_wait_s = 0.5;                // Summon Warden's Wait before its Teleport
    double after_step_s = 12;                // Summon's SetSpecialAbilityCooldowns
    int ultimate_rotations = 3;              // the Normal phase's Ultimate: Rotation Count >= 3 ...
    int rotation_phase = 5;                  // ... at Phase >= 5, where Rain of Void's chain counts one
    int mass_dominion_phase = 3, rain_phase = 3, whispers_phase = 5;
    int warp_after_aoe_phase = 5, warp_after_tank_buster_phase = 3;
    int sequence_max = 6;                    // Special Ability Sequence Index wraps past this to 1
    int sequence_after_phase = 6;            // Proceed Phase sets it to 6
    double warp_min_cm = 2000, warp_max_cm = 4000;   // Haunting Warp's STC_CircleAOETargetSelector ring
    double arrival_cm = 500, arrival_no_los_cm = 300; // MoveTo (#95): ArrivalDistance, MinDistanceIfNoLoS
    // Abundant Essence: what a commander's own Tank Buster and AOE stack on it (Ancient_One_GetAbundantEssence_1_Hit;
    // DamageAddMult 0.05 a stack, at most 20, no end). Both Ultimate states enter at `ultimate_essence_stacks` or
    // more of it (#57 and #38, STC_EffectCount >= 20, OR'd with their other condition); Combat Initialization (#3)
    // and the Leash's Move to Leash Location (#98) take 20 of it off (STT_RemoveEffect NumStacks 20), which the server
    // does by landing `essence_clear_hit` (removes it, max_removed 20) on the commander. The ids are resolved from the
    // effect records by `abilities::build_kit_plan`; 0 counts and takes off nothing.
    std::string essence_effect = "Ancient_One_AbundantEssence";
    uint64_t essence_effect_id = 0;
    int ultimate_essence_stacks = 20;
    std::string essence_clear_hit = "Ancient_One_RemoveAllAbundantEssence_Hit";
    uint64_t essence_clear_hit_id = 0;
    // Harbinger H5b2, the Void Wardens a health step's Summon (#65) calls up. `warden_counts`, by step: the tree's
    // "Warden Spawn Number" -- 2 from Combat Initialization (#3), 3 from Proceed Phase (#44) at Phase >= 3 -- read as
    // how many stand (INFERRED: Ancient_One_VoidWarden_SpawnWardens_Hit carries nothing exported). `warden_distance_cm`:
    // Ancient_One_Base's MaxWardenDistance (GetWardenSpawnLocation steps it down by WardenSpawnQueryStep 100 to
    // MinWardenDistance 1000 until the navmesh takes the spot). `warden_health_scale`: the Warden's StatInitializerList3,
    // Ancient_One_Warden_Health (GetStatInitRunningTotal() * 0.06). `white_noise_cooldown_s`: the Warden phase's
    // Complete White Noise (#54), its GenerateFloat 5, bound over the task's literal 10.
    std::vector<int> warden_counts{2, 3};
    double warden_distance_cm = 2500;
    double warden_health_scale = 0.06;
    double white_noise_cooldown_s = 5;
    // The class its Summon stands (the kit's `warden`, `abilities::CommanderKit::warden`), and whether its Wardens stand
    // at all: config/world-events.json `harbinger_wardens`, set by the server as it builds the plan
    // (`abilities::build_kit_plan`). Off, no health step owes a Warden and the Warden phase is H5b1's.
    std::string warden_class;
    bool wardens = false;
};

/// A state selection can stop at that only turns to the target and waits (W35, `stands` in the file):
/// ST_AshenHauntMage's `Combat/RangedAttacks/NoRangeAttackAvailable`, entered where its group's gates pass and
/// none of the ranged attacks before it can start. Where `gates` pass and no option before `after_option` is
/// open, the creature stands, faces its target and picks again; it does not chase (`abilities::stands_at`).
struct NpcPlanStand {
    std::string state;
    size_t after_option = 0;   // the options selection tries before the state
    double wait_s = 0;         // its STT_Wait_C's Duration
    NpcPlanOption gates;       // its own and its parents' gates, and the turn's speed (`turn_deg_s`)
};

/// One phase of a fight (the generator's W39): a loop of the tree that only a transition enters, whose options are
/// the plan's with its index as `NpcPlanOption::phase`. The first is the one the fight state selects every time
/// (ST_GiantCyclops's MainPhase); its chase is the plan's own. Or (W38) one value of the blackboard int a tree keeps
/// its phase in, the value every fight starts at first (ST_DunirFighter_Forgelord_Zammer's PhaseCounter 1..4).
struct NpcPlanPhase {
    std::string name, state;
    std::optional<NpcPlanChase> chase;
};

/// One roll of a spawn grant group (`spawn_grants`, W43): an ApplyEffect task the tree runs behind a Random.
struct NpcSpawnRoll {
    uint64_t effect_id = 0;
    uint32_t stacks = 1;
    double chance = 1.0;         // the Random's threshold at this class's parameter bag
};

/// A group of spawn ApplyEffect rolls under one state (docs/creature-ai.md, W43; world/npc_spawn_grants.h): the
/// skeleton trackers (Black Lung, Spirit of the Undying, Shield Equipped). `ambusher` names a group under the
/// ambusher branch; `min_level` is the GetCharacterLevel gate, 0 where it has none. `follow_on` is the Enable Black
/// Lung state: its effect goes on where `follow_needs` stands and `follow_unless` does not.
struct NpcSpawnGrant {
    bool ambusher = false;
    int min_level = 0;
    std::vector<NpcSpawnRoll> rolls;      // in tree order
    uint64_t follow_effect = 0, follow_needs = 0, follow_unless = 0;
};

struct NpcCombatPlan {
    std::string id, tree, container;
    /// A commander kit's numbers (`NpcKitRules`): set only on a plan `abilities::kit_plan` made.
    std::optional<NpcKitRules> kit;
    /// Fought by Firebrand's kit (features/world_bosses/data/firebrand_kit.h): set only on a plan `firebrand_plan` made,
    /// whose options are the kit's roles in `FirebrandRole` order.
    bool firebrand = false;
    std::optional<NpcPlanChase> chase;
    std::optional<NpcPlanLeash> leash;
    std::optional<NpcPlanReset> reset;
    std::vector<NpcPlanOption> options;
    std::vector<NpcPlanStand> stands;   // in selection order
    size_t dropped = 0;             // the tree's abilities the plan could not read, with their reasons in the file
    std::vector<NpcPlanDrop> unmodelled;   // the dropped abilities of kind "unmodelled"
    /// The dropped abilities of kind "transition": cast only in a state a transition enters, which the server does
    /// not run (the scorpion's Scorpion_Unbury and _UnburyLeap after its Bury, #1545). By id, in file order.
    std::vector<uint64_t> by_transition;
    /// What the tree casts when its creature dies: the dropped abilities whose state sits under `Root/Dead`
    /// (the Mycellette's `Spore Explosion`, the scorpion's `Death Explosion`). They lie outside the combat
    /// container, so no option is built for them -- a death, not a fight, casts them (`NpcDeathAbility`).
    std::vector<NpcDeathAbility> death;
    /// Its tree's look before the fight (`alerted`, W34; world/npc_alert.h, #1829), where it has one the file could
    /// read. A malformed one is left out, not the plan.
    std::optional<NpcAlertProgram> alert;
    /// Its phases (W39), the main one first; empty for a plan that has none, which fights in phase 0 throughout.
    std::vector<NpcPlanPhase> phases;
    /// What the tree puts on the creature as it stands up (W42: the self AoCSTT_ApplyEffect tasks of its spawn
    /// states, e.g. Skla'Risha's 9 stacks of SklaRisha_CalicheCarapace_Effect, Tumok's CyclopsShaman_IsACyclops_Buff,
    /// TotemTree's CyclopsShaman_TotemTreeBarkSkin_Buff), and what its leash takes off and puts back before the walk
    /// home, in that order.
    std::vector<NpcPlanSelfEffect> spawn_effects;
    std::vector<NpcPlanSelfEffect> leash_effects;
    /// Its tree's spawn ApplyEffect rolls (`spawn_grants`, W43). A malformed block is left out, not the plan.
    std::vector<NpcSpawnGrant> spawn_grants;
};

/// The retail constants beside the plans that the server reads.
struct CreatureAiConstants {
    double initial_threat = 10.0;
    double soft_claim_switch_threshold = 5.0;
    double soft_claim_end_at_health = 0.8;
};

class CreatureAiRecords {
public:
    /// Reads `path`; never throws. A missing or malformed file gives an
    /// empty catalog and says why in `problem()`; a plan that does not keep
    /// to the file's contract is left out, and its classes have no plan.
    static CreatureAiRecords load(const std::filesystem::path& path);

    /// The plan of the most derived class of `lineage` (most derived last,
    /// as MonsterDefinition::inheritance keeps it) the file names; nullptr
    /// when none names one, or when the nearest one it names has no plan.
    const NpcCombatPlan* plan_for(const std::vector<std::string>& lineage) const;

    /// A level curve's keys by its object path, or nullptr.
    const std::vector<stats::RichKey>* curve(const std::string& path) const;

    const CreatureAiConstants& constants() const { return constants_; }
    bool empty() const { return classes_.empty(); }
    size_t classes() const { return classes_.size(); }
    size_t classes_with_plan() const;
    size_t plans() const { return plans_.size(); }
    size_t options() const;
    size_t dropped() const;
    const std::string& problem() const { return problem_; }

private:
    std::map<std::string, std::string> classes_;   // class path -> plan id; empty when it has none
    std::map<std::string, NpcCombatPlan> plans_;
    std::map<std::string, std::vector<stats::RichKey>> curves_;
    CreatureAiConstants constants_;
    std::string problem_;
};

} // namespace aoc::world
