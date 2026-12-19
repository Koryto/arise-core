#pragma once
// What a creature swings next, by its own StateTree's plan (docs/creature-ai.md,
// "Attacks"; hotfix 2, stage 2, R9-R10; `attacks.tree_plans`).
//
// A plan (world/creature_ai_records.h, design/creature-ai-records.json) is the
// fight state's own children in tree order, each an ability with the enter
// conditions every state above it puts on it. Retail's TrySelectChildrenInOrder
// tries them in that order every time the fight state reselects and takes the
// first whose conditions all hold; none, and it falls through to its
// MoveToTarget chase. So does this (`choose_option`):
//
//   within_cm / beyond_cm  AoCSTC_DistanceCheck, edge to edge in three
//                          dimensions (UCombatHelper::IsWithinReach,
//                          protocol-ref, SEEN; NpcAggro::edge_distance_3d)
//   angle_deg              AoCSTC_AngleCheck: the target within that
//                          half-angle of its facing (protocol-ref, SEEN);
//                          angle_beyond_deg, outside it
//   cooldown_checks        AoCSTC_CooldownCheck: no entry is ready
//                          (protocol-ref, SEEN), else ready at its time
//   min_combat_s           seconds since its fight began (CombatStartTime)
//   min_tree_s             seconds since it stood up (the tree's own clock)
//   health                 its own (or its target's) health fraction under
//                          the threshold, or over it when inverse (INFERRED
//                          direction)
//   random                 a fresh roll under the threshold
//   min_combat_roll        the fight's clock past a value its tree rolled
//                          once when the fight began (`roll_fight`): the
//                          raider's HeavySlash 65% after 6-9 s and at once
//                          otherwise, the berserker's EarthSplit after 4-8 s
//   effects                STC_HasEffect_C: an effect stands, or does not,
//                          on it or on its target (`effect_stands`)
//   season                 IsSeason, read once a fight: the world season
//                          (`NpcFight::season`, docs/seasons.md)
//   line_of_sight          STC_HasLineOfSight_C: the target in sight, out of
//                          it with los_inverse, on WorldStatic with
//                          los_world_static_only (`PlanContext::sees`)
//
// An option all of whose gates hold is still passed over when its ability
// may not be used at the target now (`PlanContext::usable`: the record's
// own line-of-sight check, `sight.at_use`).
//
// A follow-up option (`via` FollowUp) is never chosen this way: it is entered
// only by the transition out of the option whose swing just completed, its
// chance rolled once when that swing ends (`finish_swing`) and its own gates
// asked on the next tick (`choose_follow_up`) -- the skeleton's AxeSwing goes
// on into AxeSwing02 half the time, 0.60 s after it began.
//
// Cadence: an option's cooldowns are armed when its swing's state completes
// Succeeded -- the end of the swing, not the throw -- and only then
// (protocol-ref writes the entry's time and cooldown only on Succeeded, SEEN),
// so a swing dropped because its target left arms nothing. A goblin's swing
// is 0.4732 s of montage and 1.0 s of BasicMelee after it: one every 1.47 s,
// where the protocol observations' median is 1.50 s; a wolf's bite 0.9 + 0.5, a
// raider's strike 1.0125 + 1.0.
//
// Pure: the server builds the context (net/game_server/npc_attacks.inl,
// `fight_with_plan`) and `test_npc_attack_plan` runs the rules with none.
#include "abilities/npc_attack_catalog.h"
#include "world/creature_ai_records.h"
#include "world/npc_aggro.h"
#include "world/status_effects.h"

#include <cstddef>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace aoc::abilities {

/// A plan's options resolved into swings, by option index: what the server
/// throws for each, or nothing for one whose ability does not land a blow
/// this server can resolve (a roar, a buff) -- never chosen.
struct NpcPlannedRotation {
    std::vector<std::optional<NpcSwing>> swings;
    std::vector<std::string> unresolved;   // why each that did not, for the log
    bool any() const {
        for (const auto& swing : swings)
            if (swing) return true;
        return false;
    }
};

/// What one tick knows about the creature and its target.
struct PlanContext {
    double edge_cm = 0;                 // edge to edge, 3D (NpcAggro::edge_distance_3d)
    double facing_off_deg = 0;          // 0..180 off the way it faces
    double combat_s = 0;                // since its fight began (NpcFight::began)
    double tree_s = 0;                  // since it stood up
    double phase_s = 0;                 // since its phase began (`NpcFight::phase_began`; W39): `min_phase_s`
    double health_fraction = 1.0;       // its own
    double target_health_fraction = 1.0;
    int elite_rank = 0;                 // its own elite rank (STC_EliteRankThreshold_C)
    bool facing_gate = true;            // attacks.facing_gate: off, no angle is asked
    world::NpcFight::Clock::time_point now{};
    // What stands on the creature and on its target, for an option's
    // STC_HasEffect_C gates; null is nothing on it.
    const std::vector<world::StatusEffect>* own_effects = nullptr;
    const std::vector<world::StatusEffect>* target_effects = nullptr;
    // The world season the fight began in (`NpcFight::season`); unset for
    // none, in which no IsSeason holds.
    std::optional<world::Season> season;
    // Whether the creature sees its target, on the WorldStatic channel when
    // asked with true (STC_HasLineOfSight_C; `sight.options`): asked only by
    // an option with that gate, through the creature's line-of-sight cache.
    // Null sees always -- the server before line of sight, where an inverted
    // gate never held.
    const std::function<bool(bool world_static_only)>* sees = nullptr;
    // Whether the option's ability is currently disabled by crowd control on
    // the creature (e.g. Status_Silenced disabling ability.special): asked by
    // `stands_at` so a silenced caster does not hold a ranged stand waiting
    // out a silence when every option before the stand is CC-disabled (#1895).
    // Null disables nothing.
    const std::function<bool(const world::NpcPlanOption&)>* cc_disabled = nullptr;
    // Whether the option's ability may be used at the target now -- its
    // record's bCheckTargetValidity and bPerformLoSCheck, an uncached test
    // (`sight.at_use`), plus `cc_disabled`: asked last, after the gates and
    // the roll, and an option it refuses is passed over this tick for the
    // next, or the chase. Null refuses nothing.
    const std::function<bool(const world::NpcPlanOption&)>* usable = nullptr;
    // Whether anybody it fights stands between the two distances, centre to centre on the ground: a commander kit's
    // Haunting Warp ring (STC_CircleAOETargetSelector, 2000-4000 cm; abilities/commander_kit.h). Null asks its
    // target's own `edge_cm`.
    const std::function<bool(double min_cm, double max_cm)>* someone_between = nullptr;
    // How many of the characters it hates stand within this many cm of it (an option's `hated_near`,
    // STC_TargetsInRangeCheck_C). Null: none, so such a gate never holds.
    const std::function<int(double within_cm)>* hated_within = nullptr;
    // How many of the adds it stood still live (`CreatureAdds::live_of`; an option's `adds_at_most`). Null: none.
    const std::function<int()>* adds_alive = nullptr;
    // Whether an option that aims by a selector (`NpcPlanOption::aim`) finds whom to throw it at, its own distance
    // gates asked of that pick rather than of the target. Null: the aim is the target, gated as any option.
    const std::function<bool(const world::NpcPlanOption&)>* aim_found = nullptr;
};

/// Writes an option's `sets` into the fight's flags (`NpcFight::flags`).
void apply_sets(world::NpcFight& fight, const world::NpcPlanOption& option);

/// Whether every gate of `option` but its random roll holds. A rolled clock
/// gate (`min_combat_roll`) whose roll the fight has not made yet
/// (`roll_fight`) does not hold.
bool option_open(const world::NpcPlanOption& option, const world::NpcFight& fight, const PlanContext& context);

/// Probability in [0, 1] that `gate` (STC_IncreasedRandomChanceForMissingHealth_C,
/// W41) passes at `health_fraction` (clamped to [0, 1]). Returns 1.0 when
/// `max_chance_threshold >= 1.0` or `health_fraction <= max_chance_threshold`,
/// else `stats::rich_curve_eval(gate.keys, 1.0f - health_fraction)` clamped to [0, 1].
double missing_health_probability(const world::NpcPlanMissingHealthChance& gate, double health_fraction);

/// Whether `option`'s direct StateTree `post_effect` transition (W41) fires now:
/// never when `interrupted`; when `when_effect_id != 0` (OnTick), as soon as
/// that effect stands on `own_effects` at `now`; when `when_effect_id == 0`
/// (OnStateCompleted/OnStateSucceeded), when `swing_over && !dropped`.
bool post_effect_ready(const world::NpcPlanOption& option, const std::vector<world::StatusEffect>* own_effects,
                       world::NpcFight::Clock::time_point now, bool swing_over, bool dropped, bool interrupted);

/// Whether `gate`'s effect stands in `on` at `now` -- by its record id, or by
/// name where the gate or the entry has no id -- and has not run out (an end
/// of zero is none). Null `on` holds nothing.
bool effect_stands(const std::vector<world::StatusEffect>* on, const world::NpcPlanEffectGate& gate,
                   world::NpcFight::Clock::time_point now);

/// Total standing stacks of `gate`'s effect in `on` at `now` (sum of `stacks`
/// over non-expired entries, matching retail `GetNumEffectStacksByGuid` protocol-ref).
int effect_stacks(const std::vector<world::StatusEffect>* on, const world::NpcPlanEffectGate& gate,
                  world::NpcFight::Clock::time_point now);

/// Whether `gate` (either presence or stack count comparison) holds on `on` at `now`.
bool effect_gate_holds(const std::vector<world::StatusEffect>* on, const world::NpcPlanEffectGate& gate,
                       world::NpcFight::Clock::time_point now);

/// One value of `roll`: a branch by its chance, then uniform in its range.
double roll_value(const world::NpcPlanRoll& roll, std::mt19937& rolls);
/// The same over bare branches (an arm's `roll`); zero for none.
double roll_branches(const std::vector<world::NpcPlanRollBranch>& branches, std::mt19937& rolls);

/// Rolls every initial cooldown `plan`'s options name that `fight` has not
/// rolled yet, once a fight (`NpcFight::rolls`, emptied when its clock starts
/// again), the way retail's Aggroed state rolls them on entry. The fight also
/// takes the world season `now` once (`NpcFight::season`), the one IsSeason
/// then compares against for the whole fight.
void roll_fight(world::NpcFight& fight, const world::NpcCombatPlan& plan, std::mt19937& rolls, world::Season now);

/// Why `plan` is not fit to fight by, or empty when it is (review of hotfix
/// 2, finding 4). Every option the fight state chooses that swings must be
/// held by a distance, a cooldown or the fight's clock -- one held by none of
/// them is thrown on every free tick at any range, and the creature never
/// chases (the AshenHaunt knights' EtherealShift, every 5.5 s at any range,
/// when the container was misread) -- and one of them must ask how near its
/// target is (`within_cm`), or nothing ever closes in to swing. Either keeps
/// the class on its legacy rotation.
std::string plan_unsound(const world::NpcCombatPlan& plan, const NpcPlannedRotation& planned);

/// A legacy timer kept for one of `plan.unmodelled` (review of hotfix 2,
/// finding 1): the class's legacy rotation throws that ability under the
/// timer `task`, every `threshold_s`, from `reach_edge_cm` edge to edge.
struct LegacyTimerSwing {
    size_t drop = 0;                // index into `plan.unmodelled`
    std::string task;
    double threshold_s = 0;
    double reach_edge_cm = 0;
};

/// `plan` with an option for each of `keep` -- an ability its tree gates on
/// something the generator does not read, kept on its legacy timer -- in tree
/// order (by state index, before the first chosen option that comes after
/// it), each gated by what could be read of its way (`NpcPlanDrop::partial`),
/// within `reach_edge_cm` where that asks no distance, and on its own timer:
/// `legacy:<task>` checked and armed for `threshold_s`, and not before
/// `threshold_s` into the fight, as the legacy timer first comes ready. It
/// stops the creature, as every legacy swing does. `source[i]` is the index
/// of the original option the result's option `i` is, or -1 - k for the one
/// made for `keep[k]`; follow-ups are renumbered to match.
struct PlanWithLegacyTimers {
    world::NpcCombatPlan plan;
    std::vector<long> source;
};
PlanWithLegacyTimers keep_legacy_timers(const world::NpcCombatPlan& plan, const std::vector<LegacyTimerSwing>& keep);

/// What `build_class_plan` asks of whoever builds a class's plan: the server
/// (net/game_server/npc_attacks.inl, `npc_class_plan`), or a test over the
/// real design data with the same catalogs.
struct ClassPlanInputs {
    /// An option's swing -- the class's own legacy swing of that ability,
    /// else resolved on its own, else a shot -- or nothing, with why, for one
    /// that lands no blow (a roar, a buff).
    std::function<std::optional<NpcSwing>(const world::NpcPlanOption&, std::string& why)> resolve;
    /// A swing of `ability` that only plays (`NpcAttackCatalog::
    /// resolve_motion`), or nothing where that is refused.
    std::function<std::optional<NpcSwing>(const std::string& ability)> motion;
    /// Why an option's resolved `swing` would leave its creature in a stance
    /// `plan` never leaves (`stuck_stance`), or empty. Unset, nothing is
    /// refused for it (`attacks.refuse_stuck_stances` off).
    std::function<std::string(const NpcSwing& swing, const world::NpcCombatPlan& plan)> stuck;
    /// The class's legacy rotation, whose timers a dropped ability keeps.
    const NpcRotation* legacy = nullptr;
    /// Its capsule's radius and a player's: a legacy swing's centre reach,
    /// less these, is how near edge to edge it swings from.
    double radii_cm = 0;
    bool motion_only = true;     // `attacks.motion_only`
    bool legacy_timers = true;   // `attacks.legacy_timers`
};

/// A class's plan as it is fought by.
struct ClassPlan {
    world::NpcCombatPlan plan;                  // the tree's, with any legacy timer kept
    NpcPlannedRotation planned;                 // its swings, by option of `plan`
    std::vector<std::string> motions;           // the options that only play their montage
    std::vector<LegacyTimerSwing> kept;         // the legacy timers kept, by the tree plan's `unmodelled`
    std::string unsound;                        // `plan_unsound`'s answer; empty when sound

    /// Whether the server fights the class by this plan (`npc_class_plan`,
    /// net/game_server/npc_attacks.inl): some option swings, and the plan is
    /// sound or `refuse_unsound` (`attacks.refuse_unsound`) is off. Otherwise
    /// the class keeps its legacy rotation, chase and leash -- the Corrupted
    /// Ramkin Healer, whose plan keeps no option, among them (bug #2).
    bool fought_by(bool refuse_unsound) const { return planned.any() && (unsound.empty() || !refuse_unsound); }
};

/// A class's plan out of its tree's (review of hotfix 2, findings 1 and 4):
///  1. every option resolved by `inputs.resolve`, and refused where
///     `inputs.stuck` says its swing would strand its creature;
///  2. an option that lands no blow, one of whose follow-ups does, plays its
///     montage (`inputs.motion_only`, `inputs.motion`): the bear's RearUp,
///     into the Pound its state goes on into every time;
///  3. every ability the tree's plan dropped for a gate the generator does
///     not read, and that the class's legacy rotation throws under a timer,
///     kept on that timer under what could be read of its gates
///     (`inputs.legacy_timers`, `keep_legacy_timers`), once per ability and
///     never one an option already swings;
///  4. `plan_unsound` asked of the result.
ClassPlan build_class_plan(const world::NpcCombatPlan& tree_plan, const ClassPlanInputs& inputs);

/// The rules a creature's swing is resolved by, out of the server's switches
/// (`world::CreatureAiTuning`, config/creature-ai.json): hit windows land
/// (`attacks.hit_windows`), a hit that only applies effects or lands on the
/// creature is a landing (`creature_effects.on_hit`, `.self`). A swing that
/// deals no damage at all -- a roar, a buff -- only for a StateTree plan's
/// option (`for_options`), whose tree holds it back (`build_class_plan`): a
/// legacy rotation cycles its swings and would throw a roar every other
/// swing. The one builder of them for the server (`GameServer::
/// npc_resolve_rules`), tools/audit_creature_abilities and tools/
/// audit_creature_fight_back; a template so that this library needs nothing
/// of the server's tuning type.
template <class Tuning>
NpcResolveRules npc_resolve_rules(const Tuning& ai, bool for_options) {
    NpcResolveRules rules(ai.attacks.recursive_damage);
    rules.hit_windows = ai.attacks.hit_windows;
    rules.effect_landings = ai.creature_effects.on_hit;
    rules.self_landings = ai.creature_effects.self;
    rules.effect_swings = for_options && (ai.creature_effects.on_hit || ai.creature_effects.self);
    return rules;
}

/// The design data a class's plan options are resolved against: the
/// server's catalogs, or the same ones read by a tool.
struct ClassPlanData {
    const NpcAttackCatalog& attacks;   // its `default_reach`
    const AbilityCatalog& abilities;
    const EffectRecordCatalog& records;
    const TimingCatalog& timing;
    const CastSectionCatalog& sections;
    const TargetingCatalog& targeting;
    const AbilityHitCatalog& hits;
    // The zones a shot's hits spawn (`attacks.zone_shots`): given, an
    // option's shot whose damage is only the ground it leaves resolves
    // (`NpcAttackCatalog::resolve_shot`; the goblin shamans' Oozing Bomb).
    // Null refuses it, as before.
    const LingeringZoneCatalog* zones = nullptr;
};

/// One shot of an attack (`NpcAttackCatalog::resolve_shot`'s arguments and
/// answer); the server's keeps the projectile's speed (`npc_shot`).
using NpcShotResolver =
    std::function<std::optional<NpcSwing>(const NpcAttack& attack, const std::string& name, std::string& why)>;

/// `build_class_plan`'s inputs for one class, the one place they are made
/// (the server's `GameServer::build_class_plan`, tools/
/// audit_creature_abilities, tools/audit_creature_fight_back). An option
/// resolves to the class's own legacy swing of that ability, else on its own
/// (`option_rules`) in this order: a swing that deals damage, a shot (`shot`,
/// or `resolve_shot` where none is given) before one that only lands effects
/// (round 2, stage 2.6: the AnimatedArmor's ArcaneBlast goes into blast mode
/// on itself at 0.0 s and fires its bolt at 1.6451), then the effects-only
/// swing. `data`, `legacy` and what `shot` holds must outlive the inputs.
ClassPlanInputs class_plan_inputs(const std::string& class_path, const NpcRotation* legacy, double radii_cm,
                                  const ClassPlanData& data, const NpcResolveRules& option_rules,
                                  bool motion_only, bool legacy_timers, NpcShotResolver shot = {});

/// Why `swing`, one of `plan`'s options, would leave its creature in a stance
/// it never leaves, or empty (#1545): a swing that deals no damage and puts on
/// the creature an effect with no end (`EffectRecord::infinite_duration`) that
/// no option of `plan` takes off, but an ability the tree casts only in a
/// state a transition enters does (`world::NpcCombatPlan::by_transition`;
/// the server runs no transition). The scorpions' Bury puts Scorpion_Buried
/// on, and only their Unbury and UnburyLeap take it off. `class_plan_inputs`
/// sets it as `ClassPlanInputs::stuck`.
std::string stuck_stance(const NpcSwing& swing, const world::NpcCombatPlan& plan, const EffectRecordCatalog& records,
                         const AbilityHitCatalog& hits);

/// What a creature casts when it dies (`world::NpcCombatPlan::death`; the Mycellette's SporeRelease, the
/// Scorpion's DeathExplosion, the Hoarder's ToxicExplosion): each death ability of `plan` resolved against the
/// design data like an option, and kept when it strikes someone -- a swing with a Damage or an Effects landing.
/// A Resurrect (a landing on its caster alone) is not a burst and is not kept, nor is an ability that does not
/// resolve (`why`, one line each, names it). Abilities of the same state differing only in a trailing
/// `(Poison)` / `(Blind)` / `(Paralyze)` are variants of one death: the tree picks one by something it does
/// not name, so the first (the base ability) stands for it and the others are said in `why`.
struct NpcDeathSwings {
    std::vector<NpcSwing> swings;
    std::vector<std::string> why;
};
/// Whether the design shows `ability`, cast in a tree's `Root/Dead` state, to fire on every death of its
/// creature (see the list in npc_attack_plan.cpp).
bool is_unconditional_death(const std::string& ability);
NpcDeathSwings death_swings(const world::NpcCombatPlan& plan, const std::string& class_path,
                            const ClassPlanData& data, const NpcResolveRules& rules);

/// The first option of `plan`, in tree order, whose swing resolved and whose
/// gates all hold, a random one rolled last; nothing, and the creature
/// chases. Follow-up options are skipped. Nothing while the swing that just
/// ended holds (`NpcPlanOption::hold_s`, `fight.hold_until`). Abilities kept
/// on one legacy timer (`keep_legacy_timers`) take turns, as the legacy
/// rotation cycles them: of those that are open, the one whose last turn is
/// oldest, never cast first (#1329).
std::optional<size_t> choose_option(const world::NpcCombatPlan& plan, const NpcPlannedRotation& planned,
                                    const world::NpcFight& fight, const PlanContext& context, std::mt19937& rolls);

/// The options the follow-ups of option `finished` offer the next tick: each
/// transition's chance rolled once, and every option of a transition that
/// came up, in the order the transitions are tried.
std::vector<size_t> roll_follow_ups(const world::NpcCombatPlan& plan, size_t finished, std::mt19937& rolls);

/// The first of `candidates` whose swing resolved and whose own gates hold,
/// or nothing.
std::optional<size_t> choose_follow_up(const world::NpcCombatPlan& plan, const NpcPlannedRotation& planned,
                                       const std::vector<size_t>& candidates, const world::NpcFight& fight,
                                       const PlanContext& context, std::mt19937& rolls);

/// Whether option `next`, chosen from `fight.follow_up`, goes on with the
/// turn clock of the swing it follows (`world::NpcPlanFollowUp::keeps_turn`,
/// `NpcFight::turn_began`): the first transition into it of the option that
/// just finished (`fight.follow_up_of`), in the order they are tried, says.
/// False where that option has no transition into `next`, and with no
/// follow-up owed.
bool follow_up_keeps_turn(const world::NpcCombatPlan& plan, const world::NpcFight& fight, size_t next);

/// Every cooldown `option` arms, ready `seconds` from `now`; a later one for
/// the same task stands (StateCompleted order). With `rolls`, a cooldown its
/// tree rolls each time (`NpcPlanArm::roll`: the Sickly Goblin's BasicMelee
/// 1.5-2.0 s) is drawn from its range (`attacks.rolled_cooldowns`); without,
/// its mean.
void arm_cooldowns(world::NpcFight& fight, const world::NpcPlanOption& option,
                   world::NpcFight::Clock::time_point now, std::mt19937* rolls = nullptr);

/// The end of option `option`'s swing (`NpcAggro::swing_over`): its
/// cooldowns armed (when `arm`, `attacks.cooldown_after_swing`; a rolled one
/// drawn when `rolled_cooldowns`) and its follow-ups rolled into
/// `fight.follow_up`, with `fight.follow_up_of` naming `option` where there
/// are any -- neither for a swing that was `dropped`, whose state
/// did not complete Succeeded. An option with a `hold_s` also sets
/// `fight.hold_until` (and `hold_stands`); a follow-up that takes the
/// transition first does not clear it, the next `finish_swing` does.
///
/// An `interrupted` swing -- a lock cut it short (`NpcAggro::cut_swing`),
/// which leaves it `dropped` as well -- ends as its option's
/// `succeed_if_interrupted` says: Succeeded, as above, or Failed, arming only
/// its `failure_arm` (#1233).
void finish_swing(world::NpcFight& fight, const world::NpcCombatPlan& plan, size_t option,
                  world::NpcFight::Clock::time_point now, bool dropped, bool arm, std::mt19937& rolls,
                  bool rolled_cooldowns = true, bool interrupted = false);

/// Whether the creature is held where it stands at `now`: the swing that
/// just ended waits (`NpcPlanOption::hold_s`) under a state that stops it
/// (`hold_stands`). It still faces its target; it does not chase.
bool holds_still(const world::NpcFight& fight, world::NpcFight::Clock::time_point now);

/// Whether a creature whose plan has a stand (`NpcCombatPlan::stands`, W35)
/// waits out a swing's hold (`hold_until`) where it is. Its tree is in that
/// swing's wait and selects nothing, Combat/MoveTo neither, and no move of
/// its own stands: it came to rest in its stand, or at its arrival. SERVER,
/// narrowed to plans with a stand (Board MR 24's round, 2026-12-08): the
/// Ashen Haunt Mage ran back to 75 cm in the 0.5 s after each swing, at
/// 800 cm/s, so a player walking away never got beyond the 360 cm its
/// ranged attacks ask for. Every other plan chases through a hold as before.
bool waits_out_hold(const world::NpcCombatPlan& plan, const world::NpcFight& fight,
                    world::NpcFight::Clock::time_point now);

/// The state selection stops at instead of option `chosen` (none: nothing
/// was chosen), where it is one that only turns to the target and waits
/// (`NpcCombatPlan::stands`, W35): the first stand whose gates all hold
/// whose options before it (`after_option`) did not give `chosen`. There
/// the creature stands where it is, faces its target and picks again; it
/// does not chase and does not swing `chosen`. ST_AshenHauntMage's
/// NoRangeAttackAvailable: 360-2600 cm off its target and seeing it, with
/// every ranged attack cooling down, the mage waits for the next one.
/// Skipped when `context.cc_disabled` says every non-follow-up option before
/// the stand is disabled by crowd control (such as Status_Silenced), so a
/// silenced caster closes into melee to swing instead of standing idle until
/// the silence ends (#1895).
/// Null while a swing's hold runs (`hold_until`): the tree is in that
/// swing's wait, not at selection.
const world::NpcPlanStand* stands_at(const world::NpcCombatPlan& plan, std::optional<size_t> chosen,
                                     const world::NpcFight& fight, const PlanContext& context);

/// The chase the fight's current phase falls through to (`NpcPlanPhase::chase`, W39): the phase's own, else the
/// plan's. ST_GiantCyclops's EnragePhaseMoveTo arrives at 280 cm, its MainPhase/MoveTo at 100.
const world::NpcPlanChase* phase_chase(const world::NpcCombatPlan& plan, const world::NpcFight* fight);

/// Where its chase stops, edge to edge: the tree's own MoveToTarget
/// ArrivalDistance, or -- a plan with no chase read, SERVER -- 0.8 of the
/// farthest an option without a minimum distance swings from; nothing for a
/// plan with neither.
std::optional<double> chase_arrival_edge_cm(const world::NpcCombatPlan& plan,
                                            const world::NpcFight* fight = nullptr);

/// The farther of the chase's arrival and the farthest an option without a
/// minimum distance swings from, edge to edge: the reach the legacy chase
/// stop (no `chase.tree_arrival`) and the chase planner work from. Not what
/// counts as in reach for the unreachable clock (world/npc_evade.h,
/// `plan_in_reach`).
double plan_reach_edge_cm(const world::NpcCombatPlan& plan, const world::NpcFight* fight = nullptr);

/// How close, edge to edge, a blow of `option` lands: its own distance gate,
/// or -- one with none, a follow-up -- its swing's reach less both radii.
double landing_edge_cm(const world::NpcPlanOption& option, const NpcSwing& swing, double radii_cm);

/// Maximum centre-to-centre landing distance for a non-projectile lock-on blow
/// (`attacks.lock_on_validity`, `attacks.lock_on_max_grace_cm`; #1385).
/// When `option` carries an explicit upper distance gate (`within_cm > 0`) and
/// `max_grace_cm > 0`, the blow may not land beyond
/// `landing_edge + radii_cm + max_grace_cm`, capped further by the targeting
/// record's `valid_distance_cm` when `check_validity && valid_distance_cm > 0`.
/// Returns `std::nullopt` when neither the targeting record nor the grace cap
/// bounds the distance.
std::optional<double> lock_on_max_distance_cm(const world::NpcPlanOption* option, double landing_edge,
                                              double radii_cm, double max_grace_cm, bool check_validity,
                                              double valid_distance_cm);

/// How far out, edge to edge, a blow of `option` may start for the question "does its hit volume deal it, or
/// does root motion carry the creature there first" (`dealt_by_volume`). Its gate (`landing_edge_cm`), except
/// that a gate the ability record itself allows (at or inside its `valid_distance`,
/// `NpcSwing::usage_range_cm`) is capped at the record's reach: BanditCaptain_Bash starts at 900 cm of a
/// 1000 cm usage range and lands in a 250 cm box. Without the cap such a blow fell by distance, on whoever
/// stood within 900 cm in any direction. A gate past the record's usage range (CrawlerAutomata_Vault 1600,
/// Bear_Ravage 1800-2400) is not capped: root motion carries those, and they land by distance.
double volume_start_edge_cm(const world::NpcPlanOption& option, const NpcSwing& swing, double radii_cm);

/// The option's cooldowns in words, for the log: "BasicMelee 1.0 s", a
/// rolled one "BasicMelee 1.5-2.0 s".
std::string describe_arms(const world::NpcPlanOption& option);

/// Whether throwing `option` stops the creature's chase where it stands
/// (creature AI hotfix 2, stage 3 M3; `attacks.stop_per_ability`): only where
/// its tree's UseAbility says bShouldStopMovement -- or an STT_StopMovement_C
/// beside it -- (`NpcPlanOption::stop_movement`: the wolf's Bite, the
/// raider's Strike and LeapStrike, the goblin's RockThrow, the bear's
/// RearUp). The goblin's Left/RightSwing and the bear's bites and swings
/// say false, and their chase walks on through the swing to its arrival,
/// where it parks. With the switch off every swing stops it, as every
/// legacy rotation's swing does.
inline bool stops_for_swing(const world::NpcPlanOption& option, bool stop_per_ability) {
    return !stop_per_ability || option.stop_movement;
}

}  // namespace aoc::abilities
