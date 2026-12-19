#pragma once
// The Harbinger's three Ancient Commanders, each fought by its own kit (Harbinger H5b1;
// docs/harbinger/commander-kits.md).
//
// Retail runs all three -- Ancient_One_Pall_C (Xiryth), Ancient_One_Siren_C (Yshara) and Ancient_One_Oracle_C
// (Qluud) -- on one StateTree, ST_Ancient_One, which picks each commander's own ability with an Integer Compare
// (Pall 0, Siren 1, Oracle 2). Its plan in design/creature-ai-records.json (ST_Ancient_One#1e93e8d306ce) keeps none
// of its 29 abilities: every gate on them is a blackboard expression the generator does not read. So the server fought
// all three by one stand-in rotation -- the tree's abilities cycled under its three "Global Cooldown" timers, the
// Pall throwing the Siren's Wave Smite and the Oracle's Storm alike.
//
// A kit is that tree written out (config/monsters/npc-attacks.json `commander_kits`): each commander's own eleven
// roles and the tree's numbers (`world::NpcKitRules`), fought by `kit_choose` over a plan whose options are the roles
// in `KitRole` order (`kit_plan`). State numbers are the tree's: its States array index, read off an export of
// ST_Ancient_One.uasset (not in the repository; docs/harbinger/commander-kits.md says what was read):
//
//   #3  Combat Initialization  Phase 1, sequence 0, the special cooldown set, 20 Abundant Essence taken off; the
//                              Teleport (the opener).
//   #56 Normal Phase (odd)     1. #57 Ultimate: Phase >= 5 and Rotation Count >= 3, or its own Abundant Essence at 20
//                                 stacks or more; Post Ult Wait (special cooldown 6, then 1.5 s).
//                              2. #62 Summon Warden: under 65% at Phase 1, under 30% at Phase 3, and no Warden of its
//                                 standing: it stops, 0.5 s, the Teleport; #65 Summon: its Void Wardens owed to the
//                                 server (2, then 3: `NpcKitState::summon_owed`, H5b2), Phase + 1, special cooldown 12.
//                              3. #66 Special Abilities, the special cooldown out and the GCD ready, by sequence index:
//                                   0, 5  #67 AOE: Mass Dominion (Phase >= 3), its own AOE; Haunting Warp (Phase >= 5)
//                                   2     #73 Tank Buster within 1500 cm and 30 deg; Haunting Warp (Phase >= 3)
//                                   3, 6  #79 Void Pulse (MassRepulsion), Rain of Void (Phase >= 3), Rotation Count + 1
//                                         (Phase >= 5)
//                                   any   #83 Void Barrage, its own Whispers (Phase >= 5)
//                                 then #96: the special cooldown (9 s at index 0, 1 and 4, else 6: its GenerateFloat,
//                                 bound to its SetSpecialAbilityCooldowns' Cooldown, PropertyBindings CopyBatches[128],
//                                 over the task's literal 10), the index + 1 (past 6 to 1), and the GCD (1 s).
//                              4. #93 Basic Attacks: Void Arc within 500 cm and 30 deg, the GCD (1 s).
//                              5. #95 MoveTo, arriving at 500 cm.
//   #36 Warden Phase (even)    #37 Combat Actions on the GCD, in order: #38 Ultimate when no Warden stands (none does
//                              with `harbinger_wardens` off, so on the next GCD) or at 20 Abundant Essence, then 1.5 s
//                              and #44 Proceed Phase: Phase + 1, sequence 6, special cooldown 6; [#45 AOE: only with
//                              Ancient_One_CanUseAoEInWardenPhase on it, which the Warden's Blueprint grants: not built];
//                              #49 Void Arc within 500 cm; #51 White Noise, the special cooldown out: Void Barrage,
//                              then #54's 5 s. Else #53 Stationary: it stands still (`NpcKitState::stationary`).
//   #98 Move to Leash Location 20 Abundant Essence taken off (the server, as the leash begins).
//
// Pure: the server (net/game_server/npc_attacks.inl, `build_class_plan`, `fight_with_plan`) builds the plan and asks
// these; test_commander_kit runs them, and resolves the three kits over the real design data.
#include "abilities/npc_attack_plan.h"
#include "world/creature_ai_records.h"
#include "world/npc_aggro.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::abilities {

/// A kit's roles, in the order its plan's options stand (`kit_plan`). The JSON keys are `kit_role_key`'s.
enum class KitRole : uint8_t {
    Opener,        // Ancient_One_Teleport: Combat Initialization, and Summon Warden's before the step
    Basic,         // Ancient_One_VoidArc
    TankBuster,    // its own: Ray of Vanish, Oceanic Smite (WaveSmite), Foreseen End
    Aoe,           // its own: Horror of the Pall, Tide of the Siren, Storm of the Oracle
    Ultimate,      // its own: Loss of Speech, Vigor from the Ocean, Doomed Eruption
    Whispers,      // its own Whispers from the One
    MassDominion,  // Ancient_One_MassDominion
    Pulse,         // Void Pulse: Ancient_One_MassRepulsion
    Rain,          // Ancient_One_RainOfVoid
    Barrage,       // Ancient_One_VoidBarrage
    Warp,          // Ancient_One_HauntingWarp
};
inline constexpr size_t kKitRoles = 11;
inline constexpr size_t kit_option(KitRole role) { return static_cast<size_t>(role); }
const char* kit_role_key(KitRole role);
/// The task name a kit arms its global cooldown under (ST_Ancient_One's AoCSTT_Base "Global Cooldown").
inline constexpr const char* kKitGlobalCooldown = "Global Cooldown";

/// One commander's kit.
struct CommanderKit {
    std::string class_path;   // its class, as MonsterDefinition::inheritance names it
    std::string warden;       // the class its Summon calls up: its Blueprint's WardenClass, as a class path (H5b2)
    world::NpcKitRules rules; // the file's numbers, `commander` its own name
    std::array<std::string, kKitRoles> abilities;   // by `KitRole`
    const std::string& ability(KitRole role) const { return abilities[kit_option(role)]; }
};

/// config/monsters/npc-attacks.json's `commander_kits`: the tree they are read off, the numbers they share, and one
/// kit per commander. Read apart from the file's `attacks`, so a kit never stands in a legacy rotation: only a plan
/// made by `kit_plan`, behind the operator's switch (config/world-events.json `harbinger_commander_kits`), fights by
/// one.
class CommanderKitCatalog {
public:
    /// Never throws: a missing file or block is an empty catalog; a malformed one an empty catalog and `problem()`.
    static CommanderKitCatalog load(const std::filesystem::path& file);
    static CommanderKitCatalog from_json(const nlohmann::json& document);

    /// The kit of the most derived class of `lineage` (most derived last) the file names, or null.
    const CommanderKit* for_lineage(const std::vector<std::string>& lineage) const;
    const std::vector<CommanderKit>& kits() const { return kits_; }
    const std::string& tree() const { return tree_; }
    const std::string& problem() const { return problem_; }
    bool empty() const { return kits_.empty(); }

    /// The abilities `kit` names that another kit of the file names as that commander's own (its Tank Buster, AOE,
    /// Ultimate or Whispers): empty for a kit that is its own alone.
    std::vector<std::string> foreign(const CommanderKit& kit) const;

private:
    std::vector<CommanderKit> kits_;
    std::string tree_;
    std::string problem_;
};

/// The plan `kit` is fought by: its options the kit's roles in `KitRole` order, each its ability by name and id
/// (null where `abilities` has no record of that name), stopping the creature (every UseAbility of the tree says
/// bShouldStopMovement); Basic Attacks within 500 cm and 30 deg, the Tank Buster within 1500 cm and 30 deg; the
/// tree's MoveTo (arrival 500 cm, 300 cm out of sight); the leash and reset of `tree_plan` where given (the records'
/// ST_Ancient_One plan); `kit` its rules. No option has a gate of its own beyond those: `kit_choose` asks the rest.
world::NpcCombatPlan kit_plan(const CommanderKit& kit, const AbilityCatalog& abilities,
                              const world::NpcCombatPlan* tree_plan);

/// A swing of `ability` that only plays its montage -- `NpcAttackCatalog::resolve_motion`'s, with its held release
/// (`releases_at`) -- where every hit its montage fires names a hit record that lands nothing this reads (a script's
/// hit, Mass Dominion's CallScript, Rain of Void's SpawnLingeringEffect: the zone that one stands is not read here, and
/// a motion has no landing to leave it at, `kit_approximations`), or lands on its caster alone (ApplicableTargets
/// Self, and every hit it fires in turn too: the Siren's Vigor from the Ocean heal), the latter left out and named
/// in `left_out`. Of such a hit for its caster alone, each part that only takes effects off the caster -- the hit
/// itself, or a hit it fires in turn: Vigor's Ancient_One_RemoveAllAbundantEssence_Hit -- is landed on it all the same,
/// a `Self` landing at the hit's own moment (the swing is then no longer `motion_only`). Refused, with why, for any
/// other -- a magnitude, effect, hit in turn or projectile for anyone else: a blow is not made harmless.
NpcSwing resolve_scripted_motion(const std::string& ability, double reach_cm, const AbilityCatalog& abilities,
                                 const TimingCatalog& timing, const CastSectionCatalog& sections,
                                 const EffectRecordCatalog& records, const AbilityHitCatalog& hits,
                                 std::vector<std::string>* left_out = nullptr);

/// A kit's plan as it is fought by.
struct KitPlan {
    world::NpcCombatPlan plan;
    NpcPlannedRotation planned;
    /// The options that only play (`resolve_scripted_motion` or `inputs.motion`), by ability.
    std::vector<std::string> motions;
    /// Every "Approximation: ..." line its build makes, for the server to say once each.
    std::vector<std::string> approximations;
    /// Why it is not fought by -- its Void Arc does not resolve, or it names another commander's ability -- empty
    /// when it is.
    std::string refused;
    bool fought_by() const { return refused.empty() && planned.any(); }
};

/// `kit`'s plan resolved: each option by `inputs.resolve` (a swing that deals damage, a shot, an effects-only
/// swing); any that does not resolve as a swing that only plays (`inputs.motion`, else `resolve_scripted_motion`
/// over `data`), said as an approximation, else left out (never cast: `kit_choose` passes it), said as one too --
/// Void Barrage, whose bolts a hit spawns (Ancient_One_VoidBarrage_SpawnProjectile_Hit); Haunting Warp only plays
/// (`warp_lands` false: the server does not move the commander to the player it warps to, so its blows would land
/// where it stands). `foreign` (`CommanderKitCatalog::foreign`) refuses it. The rules' Abundant Essence effect and
/// removal hit are resolved by name from `data.records` (`NpcKitRules::essence_effect_id`, `essence_clear_hit_id`);
/// one the records lack is said as an approximation, and that part of the essence is not fought. `wardens`
/// (config/world-events.json `harbinger_wardens`) is the plan's `NpcKitRules::wardens`, for a kit that names its
/// `warden`; one that names none is said as an approximation and stands none.
KitPlan build_kit_plan(const CommanderKit& kit, const world::NpcCombatPlan* tree_plan, const ClassPlanInputs& inputs,
                       const ClassPlanData& data, const std::vector<std::string>& foreign, bool warp_lands = false,
                       bool wardens = false);

/// What a kit casts next, or nothing (it chases, or waits out a hold): the state in progress's next link, else
/// Combat Initialization's Teleport, else by phase as the header says. A link that cannot be cast (`planned` has no
/// swing for it, `context.usable` refuses it, or Haunting Warp finds nobody in its ring) is passed, as a UseAbility
/// that fails completes its state all the same. Moves `fight.kit` (a state begun, a health step taken, Combat
/// Initialization's essence removal owed in `clear_essence`; with `NpcKitRules::wardens`, `stationary` when the Warden
/// phase picks nothing) and may set `fight.hold_until`; a link stays owed until
/// `kit_finished` says its swing is over. Its own Abundant Essence is `kit_essence` over `context.own_effects`.
std::optional<size_t> kit_choose(const world::NpcCombatPlan& plan, const NpcPlannedRotation& planned,
                                 world::NpcFight& fight, const PlanContext& context);

/// How many stacks of the kit's Abundant Essence (`NpcKitRules::essence_effect_id`) stand on `effects` at `now`, as
/// STC_EffectCount and GetEffectCount count them: every entry of the record not taken off and not run out, its
/// stacks summed. 0 with no id or no effects.
int kit_essence(const world::NpcKitRules& rules, const std::vector<world::StatusEffect>* effects,
                world::NpcFight::Clock::time_point now);

/// Whether Combat Initialization's or the Leash's RemoveEffect (Abundant Essence, 20 stacks) has anything to take
/// off `effects` at `now`, so the server lands `NpcKitRules::essence_clear_hit` on the commander: the stacks it would
/// take, up to 20, or 0 for none standing, or no hit to land.
int kit_essence_to_clear(const world::NpcKitRules& rules, const std::vector<world::StatusEffect>* effects,
                         world::NpcFight::Clock::time_point now);

/// The end of option `option`'s swing: the link taken off the state in progress, and that state completed when it
/// was its last (`kit_complete`). Called after `finish_swing`, whose clearing of a hold it follows.
void kit_finished(world::NpcFight& fight, const world::NpcCombatPlan& plan, size_t option,
                  world::NpcFight::Clock::time_point now);

/// The state in progress completed at `now`: a special's cooldown and sequence (and Rotation Count), an Ultimate's
/// Post Ult Wait (and in the Warden phase, Proceed Phase), a health step's phase and cooldown (and with
/// `NpcKitRules::wardens` its Wardens owed, `NpcKitState::summon_owed`), White Noise's cooldown, the GCD.
void kit_complete(world::NpcFight& fight, const world::NpcKitRules& rules, world::NpcFight::Clock::time_point now);

/// "Phase 3, sequence 6, 2 rotations, special in 4.0 s" -- for `!npcinfo`-style lines and the log.
std::string describe_kit(const world::NpcKitState& kit, world::NpcFight::Clock::time_point now);

/// The "Approximation: ..." lines a kit's fight says whatever its roles resolved to (docs/harbinger/commander-kits.md,
/// "Approximations"): what the server leaves out of ST_Ancient_One -- the Void Warden's part of Abundant Essence, the
/// Teleport's move, the Horror sweep, the Ultimates' Blueprint blow, the Tide's adds, Rain of Void's ground -- and the
/// first special's wait, which the tree's data does not give (`first_special_s`). `wardens` (config/world-events.json
/// `harbinger_wardens`): off, that no Warden stands at the steps; on, how the Wardens stand and what of them is not
/// built (H5b2). Numbers are `rules`' own where the file carries them. The server says each once a run
/// (`build_kit_class_plan`).
std::vector<std::string> kit_approximations(const world::NpcKitRules& rules, bool wardens = false);
/// `kit_approximations`' lines for `harbinger_wardens` on: what of the Wardens the server makes its own way (their
/// stand, their spots), and what of them is not built. The run says them once more as a commander first summons
/// (`EventRuntime::summon`), so each is in every run's log.
std::vector<std::string> warden_approximations(const world::NpcKitRules& rules);

/// Where a Summon's Void Wardens stand (Harbinger H5b2): `count` spots `NpcKitRules::warden_distance_cm` from the
/// commander at (`x_cm`, `y_cm`), evenly round it from the way it faces (`facing_deg`), each at its height and facing
/// it. Retail's GetWardenSpawnLocation (Ancient_One_Base) takes a direction from its caller and steps the distance in
/// from MaxWardenDistance until the navmesh takes the spot; the directions are in no export (INFERRED: even).
struct KitWardenSpot {
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double yaw_deg = 0;
};
std::vector<KitWardenSpot> warden_spots(const world::NpcKitRules& rules, int count, double x_cm, double y_cm,
                                        double z_cm, double facing_deg);

/// Whether a kit is fought by at all: config/world-events.json `harbinger_commander_kits` (`kits_on`), and
/// config/creature-ai.json `attacks.tree_plans`, without which the server asks no creature's plan (`npc_plan`), so a
/// kit's plan is built but never fought by.
inline constexpr bool kits_fought(bool kits_on, bool tree_plans) { return kits_on && tree_plans; }

/// What the server's start-up line says of the switch: "true: they fight by them", "false: unused", or, with
/// `attacks.tree_plans` off, that the switch is on and nothing fights by a kit.
std::string kit_switch_note(bool kits_on, bool tree_plans);

}  // namespace aoc::abilities
