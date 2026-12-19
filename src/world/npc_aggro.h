#pragma once
// Who a creature is angry at, and when it swings (docs/abilities.md).
//
// A mob in this game keeps a hate map. `UAIIntelligenceComponent` carries a
// `TMap<FGuid, FHateEntry>` and each entry is three numbers -- Damage,
// Healing, Threat -- with `GetMostHated()` picking the target out of it and
// `AddHate(guid, damage, healing, threat)` putting things in. That is the
// whole model, and it is the game's, not this file's invention.
//
// What goes in the Threat column is the design data's own `ThreatToTarget`
// formula (design/stat-formulas.json), whose equation is `base * mult + add`
// with
//
//     base   Max(-hpDelta, 0.0)                 what the hit took off
//     mult   1.0 for a weapon combo, otherwise GetStat(instigator, ThreatMod)
//     add    0.0
//
// so threat is the damage dealt, scaled by the attacker's own ThreatMod. The
// caller works that out -- it is the one holding the stat sheets -- and hands
// the number over, the way `AddHate` is handed one.
//
// Three numbers from the creature's own `AIIntelligenceComponent` decide the
// rest (world/monster_definition.h). `AggroRadius` is how close a player has
// to come before the creature *starts* a fight -- and it is only that: the
// Languid goblin sets it to zero and still has a hate map, so a player who
// hits one is on it and is fought. `ThreatCooldownPeriod` is read here as how
// often the creature may change its mind. A mob whose two attackers trade the
// lead every hit would face back and forth every hit; two seconds between
// reconsiderations is what the field is called and what it is used for here,
// and that reading is this server's.
//
// `LeashDistance` is not asked of a creature that fights. It used to be: a
// hate entry farther than it from wherever the creature stood was dropped,
// which read the number as a per-player question. It is not one -- retail's
// own LeashTransition asks it of the whole creature, its own distance from
// where its fight began or from its target (docs/creature-leash.md,
// `world/npc_leash.h`) -- and a hate entry on its own is pruned by a flat
// distance no class overrides (`within_hate_reach`, below). A creature that
// never fights has no whole-creature leash to give up on, so `let_go` holds
// its grudge to the class's own number, entry by entry, as it always did.
//
// Whom it may fight at all is not the component's to say but its
// relationship's, which the caller reads out of the design data
// (world/relationships.h) and hands over as a `Hostility`.
//
// Three limits of this server's could sit on top of the component's own
// numbers (`NpcAggro::limited`, `NpcAggro::give_up`): a creature noticing
// nobody past 15 m whatever its `AggroRadius` says, keeping nobody past 60 m
// of where its fight began whatever its `LeashDistance` says, and letting go
// of somebody it has neither reached nor been hit by for 20 s. They are the
// numbers the playtest branch's own creature brain was tuned to live
// (world/npc_brain.h there, `aggro_limit_cm`, `pursuit_limit_cm`,
// `give_up_seconds`; live, 2026-09-23), carried over when that brain was
// retired for this one (merge of develop into playtest, 2026-09-27). Since
// creature AI hotfix 2 none of them is on by default -- retail has none of
// the three (docs/creature-ai.md) -- and config/creature-ai.json's
// `notice.cap_cm` 1500, `leash.cap_cm` 6000 and `give_up.enabled` put them
// back. They are caps, not replacements: a creature whose own radius is zero
// still notices nobody, and one whose leash is shorter keeps its own.
//
// How a target is picked is retail's with `ChooseRule` (below): noticed by
// sight and hearing within a level-scaled radius (world/npc_perception.h),
// nobody new while the map holds somebody, threat in one column, and the
// first entry held as a soft claim.
//
// Nothing in here knows about the wire, about channels or about the design
// catalogs. It is the rules, so that `test_npc_aggro` can run them with no
// server at all.
#include "world/hate_reverse_index.h"
#include "world/monster_definition.h"
#include "world/npc_alert.h"
#include "world/season.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace aoc::world {

class GroundTrail;   // world/ground_trail.h

/// One row of the game's own hate map (`FHateEntry`: Damage, Healing,
/// Threat). The columns stay apart rather than summed on the way in, because
/// they are separate columns of `FHateEntry`.
struct HateEntry {
    float damage = 0;
    float threat = 0;
    /// What this player healed on players the creature is fighting
    /// (`NpcAggro::add_healing`). Shown by `!threat`; it ranks nothing --
    /// the threat a heal is worth is already in `threat`
    /// (world/threat_rules.h, `heal_threat`).
    float healing = 0;
    /// When this player last hit the creature, was last within its reach, or
    /// was first noticed: what `NpcAggro::give_up` measures its 20 s from.
    /// Not a column of `FHateEntry` -- it is this server's, the playtest
    /// brain's `quiet_seconds_` kept per entry -- and it sorts nothing. Zero
    /// is an entry nothing has stamped yet, which `give_up` starts counting
    /// from the first time it looks.
    std::chrono::steady_clock::time_point engaged{};
    /// What `GetMostHated` sorts on with `targeting.soft_claim` off. The
    /// client's own struct offers no weighting between its columns, so they
    /// are added, which is the simplest reading of several columns and one
    /// ordering and is this server's.
    float total() const { return damage + threat; }
    /// What it sorts on: the Threat column alone with `threat_only` -- retail's
    /// GetMostHated compares threat (protocol-ref, comiss at protocol-ref, SEEN)
    /// and its AddHate already takes max(damage, damage x ThreatMod) into
    /// that column (`maxss` at protocol-ref, SEEN) -- else `total`.
    float rank(bool threat_only) const { return threat_only ? threat : total(); }
};

/// `IsEnemy` (protocol-ref, protocol notes): Harm without Help,
/// `(permissions & 3) == 1`. `IsFriendly` (protocol-ref,
/// protocol notes): Help without Harm, `(permissions & 3) == 2`.
/// A relationship that permits both (Neutral, 3) is neither.
inline bool is_enemy(uint8_t permissions) { return (permissions & 3) == 1; }
inline bool is_friendly(uint8_t permissions) { return (permissions & 3) == 2; }

/// What a creature's relationship to players lets it do in a fight
/// (world/relationships.h; docs/abilities.md, "Whom a creature may harm").
///
/// Three questions, because retail asks three of the design data:
///
///  * `starts`: whether it puts a player who has done nothing to it on its hate map. Retail's proximity
///    hate-add skips every candidate that is not IsEnemy (client_routine.txt:1256-1258, the call at protocol-ref is
///    protocol-ref), and IsEnemy is Harm without Help. A Neutral relationship permits Harm and Help, so a Neutral
///    creature adds nobody it was not hit by.
///  * `finishes`: whether it may Harm a player on its hate map. The map's prune drops an entry only when IsFriendly
///    is true of it (protocol-ref, protocol notes), so the grudge a Neutral creature holds, Harm and
///    Help, stays and is fought; a villager's Help alone is let go.
///  * `harms_strangers`: whether Harm is among the permissions it holds toward a player with no grudge. It is what
///    lets a creature fight at all (`may_act_against_player`) and what its zones land on (`land_creature_zone_tick`),
///    and it is a wider question than `starts`: every creature that starts also harms strangers, and a Neutral one
///    harms them without starting anything. A guard's `Guard_GuardToPlayer` is Help, and Harm once the player is on its
///    map, so it does not.
///
/// So a zombie starts fights and finishes them, a chicken or an Elder Zinjala before her talk (Neutral) finishes the
/// ones a player starts and notices nobody, a guard finishes only the ones a player starts, and a villager, Friendly
/// either way, does none.
///
/// The default is all three, which is what a creature whose relationship to a
/// player is undefined is given: the behaviour this server had before it
/// could ask (`GameServer::player_relationship` says why).
struct Hostility {
    bool starts = true;            // IsEnemy of a player it holds no grudge against: puts one on its hate map
    bool finishes = true;          // may Harm a player on its hate map
    bool harms_strangers = true;   // may Harm a player it holds no grudge against

    /// From its `ECombatAction` permissions toward a player, without a grudge
    /// and with one (`RelationshipCatalog::permissions`). Harm is the bit
    /// `finishes` and `harms_strangers` ask about, IsEnemy `starts`; Help, Hunt
    /// and Fish start nothing.
    static Hostility from_permissions(uint8_t unprovoked, uint8_t provoked) {
        constexpr uint8_t kHarm = 1;   // ECombatAction::Harm (world/relationships.h)
        return {is_enemy(unprovoked), (provoked & kHarm) != 0, (unprovoked & kHarm) != 0};
    }

    /// Whether it looks at a stranger at all. Its temper has to start fights
    /// (`AggroRadius`) and its relationship has to let it harm one; either
    /// alone leaves it only finishing fights -- a Sickly Goblin by temper, a
    /// guard by relationship -- and its map filling only from blows.
    bool notices_strangers(const NpcIntelligence& temper) const { return starts && temper.aggressive(); }
};

/// Where somebody stands, for the proximity half of aggro.
///
/// The fields after `alive` are the grounded chase's (docs/creature-ai.md),
/// all defaulted so a contender built the old way -- every test of this file
/// -- is the old contender: no floor (reach on the ground, `within_reach`),
/// standing, on foot, noticeable, with no trail.
struct Contender {
    std::string key;               // the connection this player is on
    double x_cm = 0, y_cm = 0, z_cm = 0;
    bool alive = true;
    // The floor under them: the grounded one when it is known, their live z
    // less a player's standing height in the air (`floor_grounded` false).
    // Nothing is the old two-dimensional reach (`within_reach_3d`).
    std::optional<double> floor_cm;
    bool floor_grounded = true;
    bool mounted = false;
    // Not noticed unprovoked at all: in the air past a jump, or on a mount
    // flying, swimming or falling past the grace (world/contender_ground.h).
    // A blow still puts them on the map (`add_hate`).
    bool unnoticeable = false;
    // Where they have walked (world/ground_trail.h), for the chase.
    const GroundTrail* trail = nullptr;
};

/// One of a swing's `AoCAnimNotifyState_VelocityToLocation` windows, in
/// montage seconds, with the three `FOverrideVelocity` fields a walker in
/// flight asks of one: `speed_cm_s` as authored, whether it is recomputed
/// every tick (`bConstantTimeToLocation`) and whether the creature turns to
/// face where it moves (`bForceLookAt`) (docs/creature-lunges.md). Not
/// `abilities::LungeWindow` itself, so this file's own promise -- "Nothing
/// here knows about... the design catalogs" -- still holds;
/// `NpcAttackCatalog::resolve` is where the rest of the record, and which
/// windows are this kind at all, is read (`NpcSwing::lunges`).
struct NpcLungeWindow {
    double at = 0, end = 0;         // montage seconds, this swing's own
    double speed_cm_s = 0;
    bool constant_time = false;
    bool force_look_at = false;
    // A charge's travel through its hit window (`attacks.charge_travel`;
    // round 2, stage 2.7): toward the point its target stood on when the
    // swing began, not after the target as it moves.
    bool fixed = false;
    bool stop_at_point = false;     // VEL_Relative destination point: stop at the point itself, not two capsule radii short
    bool falling_mode = false;      // VEL_RelativeClicked leap: replicate MOVE_Falling | 8 (11) while active
    double toward_x = 0, toward_y = 0, toward_z = 0;
    // The row's own stop (`abilities::LungeWindow::stop_short_cm`; 0 = absent): a target-directed window stops once its
    // creature is within this many cm of its target, centre to centre (`world::lunge_window_stop`). Not a notify field.
    double stop_short_cm = 0;
};

/// One `NpcLungeWindow`, scheduled onto the wall clock `begin_swing` already
/// put the swing's own landings on -- its own comment says why a creature's
/// swing plays at rate one, so a notify's own montage seconds are wall
/// seconds already. `NpcAggro::begin_lunges` fills these in;
/// `NpcAggro::lunge_now` pops one off once its own end has passed, the way
/// `blow_falls` pops a landing.
struct NpcLunge {
    std::chrono::steady_clock::time_point starts_at{};
    std::chrono::steady_clock::time_point ends_at{};
    double speed_cm_s = 0;
    bool constant_time = false;
    bool force_look_at = false;
    // The walk that ran this window has reached its stop point
    // (`NpcAggro::lunge_arrived`): the window is used, and `lunge_now` does
    // not offer it again for the rest of its time.
    bool spent = false;
    // `NpcLungeWindow::fixed`: a charge or VEL_Relative move, toward a point.
    bool fixed = false;
    bool stop_at_point = false;
    bool falling_mode = false;
    double toward_x = 0, toward_y = 0, toward_z = 0;
    double stop_short_cm = 0;       // `NpcLungeWindow::stop_short_cm`
};

/// One of a swing's hit windows (`abilities::NpcSwingLanding::window`;
/// round 2, stages 2.2-2.3), in montage seconds: open from `opens` to
/// `closes`, its HitHistory cleared on every reset mark `interval` apart
/// (zero: never), landing `landing` of the swing. Not the catalog's own
/// record, so this file's promise -- nothing here knows the design
/// catalogs -- holds; the caller reduces a landing to this.
struct NpcHitWindow {
    double opens = 0, closes = 0;
    double interval = 0;
    size_t landing = 0;
    /// Optional hit record ID whose per-use hit caps (`use_hits`) reset when this window first opens
    /// (multi-slam looping swings like `CyclopsShaman_HammerfistQuake` where `max_per_target: 1` applies per slam).
    uint64_t reset_hit_id = 0;
};

/// One `NpcHitWindow` of the swing in flight, on the wall clock
/// `begin_swing` put the swing's landings on. Retail's own window
/// (protocol-ref NotifyStateBegin, protocol-ref NotifyStateTick, SEEN; round 2,
/// angle 2): every tick inside it dispatches the hit to every target in its
/// volume not already in its HitHistory, and adds them; the HitHistory is
/// cleared once the next reset mark -- start + k x interval, only with
/// bEnableMultipleHits and an interval above zero, only before the end -- is
/// passed. NotifyStateEnd dispatches nothing.
struct NpcOpenWindow {
    std::chrono::steady_clock::time_point opens{}, closes{}, next_reset{};
    double interval = 0;
    size_t landing = 0;
    uint64_t reset_hit_id = 0;
    bool use_hits_reset = false;
    std::set<std::string> struck;   // HitHistory since the last reset
};

/// A commander kit's place in its fight (abilities/commander_kit.h): ST_Ancient_One's blackboard -- Phase, Special
/// Ability Sequence Index, Rotation Count -- the special cooldown's end, and what the state in progress casts next.
/// A new fight starts it afresh (`NpcAggro::claim`); a leash forgets the fight and it with it.
struct NpcKitState {
    using Clock = std::chrono::steady_clock;
    // WhiteNoise: the Warden phase's #51 (Void Barrage, then #54's special cooldown; Harbinger H5b2).
    enum class Doing : uint8_t { Nothing, Opener, Special, Ultimate, Step, Basic, WhiteNoise };
    bool begun = false;            // its first tick read: the special clock set
    bool opened = false;           // Combat Initialization's Teleport thrown, or passed
    int phase = 1;
    int sequence = 0;              // Special Ability Sequence Index
    int rotations = 0;             // Rotation Count
    Clock::time_point special_ready{};   // SpecialAbilityTimeStamp + SpecialAbilityCooldown
    Doing doing = Doing::Nothing;  // the state in progress
    int special_at = 0;            // the sequence index the special in progress was chosen at
    bool counts_rotation = false;  // its chain ends in Increase Rotation Count
    std::vector<size_t> chain;     // the options it casts next, in order (kit roles)
    // Combat Initialization's RemoveEffect of 20 Abundant Essence, owed: the server takes it off the commander
    // (`NpcKitRules::essence_clear_hit`) and clears this.
    bool clear_essence = false;
    // A Void Warden of its stands, or is on its way (STC_Ancient_One_HasWarden: inverted on the Warden phase's Ultimate
    // #38 and on Summon Warden #62). The server sets it each tick from its run's spawn book (Harbinger H5b2,
    // `harbinger_wardens`); with the switch off nothing does, and that Ultimate comes on the next GCD.
    bool warden_stands = false;
    // Harbinger H5b2: the Void Wardens a Summon (#65) owes the server (`NpcKitRules::warden_counts` of its step); the
    // server stands them, or says why not, and clears this.
    int summon_owed = 0;
    // The Warden phase stands where it is: its #53 Stationary, where the Normal phase has its MoveTo (#95). Set by
    // `kit_choose` each tick; the server keeps the commander still when nothing is chosen.
    bool stationary = false;
};

/// Firebrand's place in its fight (features/world_bosses/data/firebrand_kit.h): ST_ElderDragon_Fire's blackboard --
/// Phase, the T1 and T2 accumulators, the four leverages, Breath Left, Phase 1 T1 Threshold, Global Cooldown and its
/// time stamp -- the Tail Swipe cooldown, flight takeoff coordinates, and what the state in progress does next (`chain`).
/// A new fight starts it afresh (`NpcAggro::claim`).
struct NpcDragonState {
    using Clock = std::chrono::steady_clock;
    /// One step of the state in progress: a cast (`step` < 64, the kit's role) or what the tree does around one, and
    /// its number where it has one (a wait's seconds).
    struct Link {
        int step = 0;
        double value = 0;
    };
    bool begun = false;            // Combat Initialization read
    int phase = 1;
    int t1 = 0, t2 = 0;            // "T1 Accumulator", "T2 Accumulator"
    int p1_threshold = 2;          // "Phase 1 T1 Threshold"
    int aoe_leverage = 0, pounce_leverage = 0, basic_leverage = 0, white_noise_leverage = 0;
    bool breath_left = false;
    double gcd_s = 0;              // "Global Cooldown"
    Clock::time_point gcd_stamp{}; // "Global Cooldown Time Stamp"
    Clock::time_point tail_ready{};// the "Tail Swipe" AoCSTT_Base cooldown
    int strategy = 0;              // "Air Breath Strategy": 0 breath only, 2 minions, 3 rain of fire
    int air_count = 0, air_max = 0;
    std::vector<Link> chain;
    /// The hated character the next cast aims at, where a target selector picked one other than its target; empty: its target.
    std::string aim;
    /// The server's part, owed by a cast just thrown: stand Flame Minions on its flame patches (MinionSummon), absorb
    /// them (FlameAbsorption), or return to takeoff coordinates after an air gambit finishes.
    bool summon_owed = false, absorb_owed = false;
    /// Saved takeoff position for `AirMobileStraightBreath` return-to-takeoff and flight targetability tracking.
    double takeoff_x = 0.0, takeoff_y = 0.0, takeoff_z = 0.0;
    bool has_takeoff = false;
    bool in_flight = false;
    bool return_to_takeoff_owed = false;
};

/// One creature's standing in a fight: who it hates, who it is swinging at,
/// and where its current swing has got to.
struct NpcFight {
    using Clock = std::chrono::steady_clock;

    std::map<std::string, HateEntry> hate;   // by connection key
    std::string target;                      // who it is swinging at now
    Clock::time_point reconsidered{};        // when `target` was last chosen
    // The swing in flight, and every landing its montage still owes: the
    // moments its hit notifies fire, in time order, popped one at a time as
    // each falls (`blow_falls`). `landed` counts how many have, which is the
    // index of the last one to fall and what keeps a landing from falling
    // twice when two ticks land inside the same millisecond of its montage.
    bool swinging = false;
    std::vector<Clock::time_point> lands_at;
    size_t landed = 0;
    // Which of the swing's landings each of `lands_at` is, where the caller
    // said (`begin_swing`'s `landing_of`); empty, `lands_at` is the
    // landings in order, as it always was. `last_fallen` is the one that
    // fell last (`blow_falls`).
    std::vector<size_t> lands_index;
    size_t last_fallen = 0;
    // The swing in flight's hit windows, still to open or open now
    // (`NpcHitWindow`; `windows_open`, `window_strikes`). A swing is not over
    // until the last of them has closed.
    std::vector<NpcOpenWindow> windows;
    // What this use has struck, by hit record and target, and by hit record
    // alone: what a hit's MaxHitsPerTarget and MaxHitsGlobally count
    // (round 2, stage 2.4). Emptied at every swing's start.
    std::map<std::pair<uint64_t, std::string>, int> use_hits;
    std::map<uint64_t, int> use_hits_global;
    // When the Rotate To the swing in flight turns by was last entered,
    // which a turn that lasts only part of its state is counted from
    // (`NpcPlanOption::turn_for_s`, world/npc_turn.h): the swing's own
    // start, or -- for a follow-up whose transition leaves that task
    // running on a state above it (`NpcPlanFollowUp::keeps_turn`) -- the
    // start of the swing the combo began with (`begin_swing`).
    Clock::time_point turn_began{};
    Clock::time_point ends_at{};
    Clock::time_point free_at{};             // when the next swing may start
    std::string struck;                      // who this swing was aimed at
    // `NpcAggro::calm` asked mid-swing: nobody is noticed until the combat
    // tick forgets the fight, once the swing is over.
    bool calming = false;
    // A taunt (`NpcAggro::taunt`): whom the creature fights until
    // `forced_until` whatever its hate map says, so long as they stay on it.
    std::string forced;
    Clock::time_point forced_until{};
    // The swing in flight's own lunge windows, still to run or running now,
    // ascending by start (`NpcAggro::begin_lunges`, `NpcAggro::lunge_now`).
    // `drop_swing` and the end of a swing (`swing_over`) drop any not yet
    // started, the same moment they drop a landing not yet fallen.
    std::vector<NpcLunge> lunges;
    // The swing in flight's release (`abilities::NpcSwing::releases_at`,
    // `attacks.release_held`): when the jump out of its held montage's loop
    // is owed, whether it is still owed, and whether it went out -- the
    // update that ends the use then counts one further (`end_npc_attack`).
    // Set at every swing's start (`GameServer::begin_npc_swing`).
    Clock::time_point release_at{};
    bool release_owed = false;
    bool released = false;
    double release_x = 0, release_y = 0, release_z = 0;   // the start's TargetTransform, said again
    // Post-AoCAnimEnd conditional montage branch (#1872, e.g. FlameElemental_FlameRush's Erupt):
    // `tail_effect_id` stacks on the caster at `tail_effect_at`; if the conditional branch triggered
    // at swing start, `branch_jump_owed` jumps the client montage to `branch_jump_pos` at `branch_jump_at`
    // so the client plays the branch animation and VFX before its landings fall.
    Clock::time_point tail_effect_at{};
    bool tail_effect_owed = false;
    uint64_t tail_effect_id = 0;
    Clock::time_point branch_jump_at{};
    bool branch_jump_owed = false;
    bool branch_jumped = false;
    int branch_jumps = 0;
    double branch_jump_pos = 0;
    /// Additional scheduled montage loop jumps (e.g. `CyclopsShaman_HammerfistQuake` multi-slam loops).
    struct PendingBranchJump {
        Clock::time_point at{};
        double pos = 0.0;
        uint64_t reset_hit_id = 0;
    };
    std::vector<PendingBranchJump> extra_branch_jumps;
    // Wall clock when the swing in flight started and how many entries of
    // `NpcSwing::montage_effects` have already been applied to the creature.
    Clock::time_point swing_started_at{};
    size_t montage_effects_applied = 0;
    // `AoCAnimNotify_TargetSnapshot` target position freeze (client protocol-ref,
    // docs/creature-lunges.md) and `EShapeOriginOffset::OFFSET_AoE` ground center
    // (Toad_GreatLeap, Dunir_Fighter_AnvilSlam, Hawk_Raid, ChainsOfSilence,
    // ChainsofSuffocation, BloodCultist_RottenEruption).
    bool snapshot_owed = false;
    bool snapshot_taken = false;
    Clock::time_point snapshot_at{};
    double snapshot_x = 0, snapshot_y = 0, snapshot_z = 0;
    // Launch origin and aimed point of the swing in flight, recorded when
    // `begin_npc_swing` schedules a shot: non-homing projectiles check live
    // target intersection against this launch line rather than locking on (#1389).
    bool has_shot_line = false;
    double shot_origin_x = 0, shot_origin_y = 0, shot_origin_z = 0;
    double shot_aim_x = 0, shot_aim_y = 0, shot_aim_z = 0;
    // A shot thrown at a spot (`attacks.arcing_at_spot`, #1788) takes its aim
    // again when it leaves the hand -- the launch in its montage -- at where
    // its target stands then (`GameServer::aim_npc_shot`).
    Clock::time_point aim_at{};
    bool aim_owed = false;
    // How many of the rotation's *plain* cycle it has thrown -- a timer's own
    // throw must not advance it, or it would skip an entry of it every time
    // one fired (docs/abilities.md, "What the StateTrees say";
    // docs/open-defects.md, "A creature's special ability came round every
    // fourth swing"). Read by `NpcRotation::at`, through `abilities::
    // next_swing` and `swing_in_flight` (abilities/npc_swing_cycle.h), which
    // are also what moves it: `begin_swing` touches none of these counters.
    size_t plain_swings = 0;
    // Each of the rotation's own timer groups, by its `task_identifier`
    // (`NpcRotation::timers`, `NpcAttackCatalog::NpcTimerGate`): the fight's
    // own clock it last threw one of that group's abilities on, and how many
    // it has thrown, for that group's own cycle. Unset until first asked, so
    // a fresh fight's own clock is what a first use waits out -- the way
    // `UAoCSTT_Base::TaskStartTime` defaults to the tree's own zero rather
    // than making a group available at once
    // (client type layout) -- and
    // reset to now the moment that group's own swing is thrown, whichever of
    // its abilities it was: one `AoCSTT_Base` task arms the cooldown for the
    // whole group, not each ability under it on its own.
    std::map<std::string, Clock::time_point> timer_since;
    std::map<std::string, size_t> timer_uses;
    // The timer group the swing in flight came from, empty for the plain
    // cycle: what a caller reads back while it is playing
    // (`abilities::swing_in_flight`).
    std::string current_timer;

    // Retail's soft claim (`targeting.soft_claim`, docs/creature-ai.md
    // "Target"): the first entry the map ever took, held as the target until
    // the creature drops under 80% health or somebody else's threat passes
    // five times the claimant's (AddHate protocol-ref,
    // SoftClaimSwitchTargetThreshold protocol-ref, SEEN). Empty once it has
    // ended; set again only when an emptied map takes a first entry again.
    std::string claimed;
    // When the map last went from empty to holding somebody: the fight's
    // own clock, what a plan's `min_combat_s` gate reads (retail's
    // CombatStartTime task, abilities/npc_attack_plan.h). Zero before.
    Clock::time_point began{};
    // A plan's cooldowns by TaskIdentifier: when each is ready again. Armed
    // when a swing's state completes Succeeded (protocol-ref, SEEN), which
    // is the swing's end; no entry is ready (AoCSTC_CooldownCheck answers
    // true with none, protocol-ref, SEEN).
    std::map<std::string, Clock::time_point> cooldown_ready;
    // Its look before the fight (world/npc_alert.h, #1829) while it runs, shared by a copy of the fight; `alert_done`
    // once it is over -- or was never to be -- for this fight; the ability it threw, while that plays.
    std::shared_ptr<NpcAlertRun> alert;
    bool alert_done = false;
    std::optional<uint64_t> alert_ability;
    // A plan's initial cooldowns, rolled once a fight (`min_combat_roll`,
    // abilities/npc_attack_plan.h `roll_fight`): seconds into the fight, by
    // the key of the task that rolls each. Emptied when the fight's clock
    // starts again (`claim`).
    std::map<std::string, double> rolls;
    // The world season the fight began in, read once a fight (`roll_fight`): what IsSeason compares against
    // (ST_Minotaur_Streamweaver's `Set Winter`, docs/seasons.md). Unset until the fight's first tick; emptied
    // with `rolls` when the fight's clock starts again (`claim`).
    std::optional<Season> season;
    // The plan option the swing in flight was thrown for; empty for a
    // legacy rotation's swing (abilities/npc_attack_plan.h).
    std::optional<size_t> current_option;
    // The options a completed swing's follow-ups may start on the next tick,
    // in the order its transitions are tried, each transition's chance
    // already rolled; empty for none.
    std::vector<size_t> follow_up;
    // The option whose transitions those are (`abilities::finish_swing`),
    // read only while `follow_up` holds any: what says whether the one
    // taken keeps the turn's clock (`abilities::follow_up_keeps_turn`).
    std::optional<size_t> follow_up_of;
    // Until when it picks nothing after a swing whose option holds
    // (`NpcPlanOption::hold_s`): set when the swing ends, cleared when a
    // follow-up is taken; unset (epoch) for none.
    Clock::time_point hold_until{};
    bool hold_stands = false;   // ... and it stands where it is meanwhile (`NpcPlanOption::hold_stands`)
    // The tree's blackboard flags its options write and ask (`NpcPlanOption::sets`, `flags`; the generator's W37):
    // ST_Sklarisha's IsSubmerged and PhaseCycleCount. A flag never written is 0. Kept for the whole fight; a fight
    // forgotten (a leash, a reset) forgets them, as her leash's ResetState sets PhaseCycleCount to 0.
    std::unordered_map<std::string, int> flags;
    // Tumok's `SetFixateTarget` blackboard target key (ST_GiantCyclops TreePhase): empty when not fixated.
    std::string fixate_target;
    // A commander kit's own state (`NpcKitState`, abilities/commander_kit.h); untouched by every other plan.
    NpcKitState kit;
    // Firebrand's own state (`NpcDragonState`, features/world_bosses/data/firebrand_kit.h); untouched by every other plan.
    NpcDragonState dragon;
    // A plan with phases (`NpcCombatPlan::phases`, the generator's W39): the phase it fights in, and since when --
    // its `min_phase_s` clock; unset (epoch) is the fight's own start, the main phase's first entry. A swing whose
    // option `enters_phase` moves both at its end (`abilities::finish_swing`).
    size_t phase = 0;
    Clock::time_point phase_began{};
    // Entries new to the map that this creature's idle friends nearby have
    // not been told of yet (`social.enabled`, retail's SpreadHate queue,
    // protocol-ref, SEEN), and when it last told them.
    struct Spread {
        std::string key;
        float damage = 0, threat = 0;
    };
    std::vector<Spread> pending_spread;
    Clock::time_point last_link{};

    bool fighting() const { return !target.empty(); }
};

/// How `NpcAggro::choose` picks, beyond the component's own numbers: the
/// switches of config/creature-ai.json that make it retail's
/// (docs/creature-ai.md, "Notice" and "Target"). Every default is the rule
/// this server had before them, so a caller that hands none -- every test
/// written before them -- keeps it.
struct ChooseRule {
    /// Who a pass notices: retail's sight and hearing test with the adjusted
    /// radius (world/npc_perception.h), restricted to the players its last
    /// gather found. Null asks `NpcAggro::notices`, the flat test.
    const std::function<bool(const Contender&)>* noticer = nullptr;
    /// `notice.not_while_fighting`: nobody new is noticed while anybody is on
    /// the map -- retail rejects an enemy candidate once bIsOwnerInCombat
    /// (protocol-ref, SEEN). A blow still adds them.
    bool notice_only_when_idle = false;
    /// `targeting.soft_claim`: the Threat column sorts alone, a noticed
    /// player starts with `noticed_threat` of it, the first entry is held as
    /// the target while the soft claim lasts, and ThreatCooldownPeriod is
    /// not read (retail's component reads +0x274 only in its constructor,
    /// SEEN).
    bool soft_claim = false;
    float noticed_threat = 0;                // 10.0 (initial threat, protocol-ref)
    double claim_switch_ratio = 5.0;         // SoftClaimSwitchTargetThreshold
    double claim_end_health = 0.8;           // SoftClaimEndAtHealthPercentage
    /// The creature's own health over its maximum, for the soft claim.
    double health_fraction = 1.0;
    /// Out: every key this call put on the map by noticing it, in order.
    std::vector<std::string>* noticed = nullptr;
};

/// What a swing's landing does, once it has fallen (`NpcAggro::strike`).
enum class Blow {
    None,     // its target is gone or dead
    Lands,
    Misses,   // its target was no longer within reach
};

/// One landing of a swing falling, and which of the montage's several it was
/// -- `CyclopsShaman_StompFrenzy`'s six, at 1.4, 2.5, 3.9667, 5.2333, 6.3667
/// and 7.7667 s into its montage, each its own key and its own blow
/// (design/ability-gates.json; h03).
struct Strike {
    Blow blow = Blow::None;
    size_t landing = 0;   // which of the swing's landings this is, 0-based
};

class NpcAggro {
public:
    using Clock = std::chrono::steady_clock;

    /// The legacy notice cap, `notice.cap_cm` 1500 (0, none, by default since
    /// hotfix 2): how close a player had to come before a creature noticed
    /// them unprovoked, at most. The Blueprints say 20 m for nearly everything
    /// and up to 100 m for some; the smaller of the two won, so a creature
    /// whose radius is zero still never notices anyone.
    ///
    /// Carried over from the playtest brain (`aggro_limit_cm`), where it was
    /// five metres first -- barely more than the two a mob needs to swing.
    /// Every aggro in a twenty-minute session fired between 275 and 500 cm,
    /// and from the player's seat nothing ever came for them (live,
    /// 2026-09-23). Fifteen metres is far enough to read as a charge and near
    /// enough not to pull a whole camp across a clearing, which is what the
    /// cap is here for.
    static constexpr double kNoticeLimitCm = 1500;
    /// The legacy leash cap, `leash.cap_cm` 6000 (0, none, by default since
    /// hotfix 2): how far from where its fight began a creature kept anybody,
    /// at most. The Blueprints' `LeashDistance` is 140 m for nearly everything, and a
    /// mob that runs as fast as the player followed them the whole way; this
    /// is the reset range players expect, and the smaller of the two wins.
    /// It has to stay well clear of the notice radius, or a mob that noticed
    /// someone at the edge of its sight leashes before it can arrive (the
    /// playtest brain's `pursuit_limit_cm`).
    static constexpr double kLeashLimitCm = 6000;
    /// A player the creature has neither reached nor been hit by for this
    /// long is let go (`give_up`), with config/creature-ai.json's
    /// `give_up.enabled` -- off by default since hotfix 2: retail has no such
    /// rule, only its leash's four gates.
    ///
    /// Eight seconds was tuned when a chase started five metres out. A mob
    /// that notices someone at fifteen takes about eleven to get there --
    /// measured live, 2026-09-23: one Bandit_Raider gave up 2458 cm from home
    /// without arriving, went home, noticed the same player again and that
    /// time landed a blow eleven seconds after starting. Most chases were
    /// being cut off just short of contact (the playtest brain's
    /// `give_up_seconds`).
    static constexpr double kGiveUpSeconds = 20;

    /// A creature's own temper held to the caps the caller gives: its radius
    /// to `notice_cap_cm` and its leash to `leash_cap_cm`, each only when
    /// that cap is above zero, and nothing else touched. An unread component
    /// stays unread, and a radius of zero stays zero -- the Languid goblin
    /// still only finishes fights.
    ///
    /// The caps are config/creature-ai.json's `notice.cap_cm` and
    /// `leash.cap_cm`, 0 (none) by default since hotfix 2: retail notices
    /// out to the class's own radius times its level curve and leashes at
    /// its own LeashDistance (docs/creature-ai.md). The playtest brain's old
    /// numbers are `kNoticeLimitCm` and `kLeashLimitCm`, which are what to
    /// pass to have them back.
    ///
    /// A copy the caller hands in wherever it would hand the definition's
    /// own (`GameServer::tick_npc_attacks`), rather than a cap written into
    /// `notices` and `within_leash`: the rules below stay the game's, and
    /// `test_npc_aggro` goes on pinning them with `NPCPawn`'s own 20 m and
    /// 140 m.
    static NpcIntelligence limited(NpcIntelligence temper, double notice_cap_cm, double leash_cap_cm) {
        if (notice_cap_cm > 0) temper.aggro_radius_cm = std::min(temper.aggro_radius_cm, notice_cap_cm);
        if (temper.leash_distance_cm > 0 && leash_cap_cm > 0)
            temper.leash_distance_cm = std::min(temper.leash_distance_cm, leash_cap_cm);
        return temper;
    }

    /// A hit on the creature, as `AddHate` takes one.
    ///
    /// Zero in both is still an entry: being noticed is what puts a player
    /// on the map, and a player on the map with no hate is who a creature
    /// falls back to when the one that hurt it has gone.
    ///
    /// `now`, when given, is when the blow landed: a hit keeps the one who
    /// dealt it from being given up on (`give_up`).
    ///
    /// The first entry an empty map takes is its soft claim, and the fight's
    /// clock starts there (`NpcFight::claimed`, `NpcFight::began`). An entry
    /// new to the map is queued for this creature's idle friends nearby
    /// (`NpcFight::pending_spread`, `social.enabled`) unless `link` says it
    /// came from one of them -- retail's AddHate with SpreadHate false, so a
    /// pull never chains (protocol-ref, SEEN).
    void add_hate(uint64_t actor, const std::string& key, float damage, float threat,
                  Clock::time_point now = {}, bool link = false) {
        if (key.empty()) return;
        auto& fight = fights_[actor];
        fight.calming = false;   // a blow is a fight again, whatever `calm` was settling
        const bool first = fight.hate.empty();
        const auto [it, fresh] = fight.hate.try_emplace(key);
        if (fresh) hate_index_.add(actor, key);
        auto& entry = it->second;
        entry.damage += std::max(0.0f, damage);
        // A hit may take threat away (Bard_Misdirection_Recursive,
        // world/threat_rules.h `whole_override`), never below none.
        entry.threat = std::max(0.0f, entry.threat + threat);
        if (now.time_since_epoch().count()) entry.engaged = now;
        if (first) claim(fight, key, now);
        if (fresh && !link) fight.pending_spread.push_back({key, std::max(0.0f, damage), std::max(0.0f, threat)});
    }

    /// Every creature with `key` on its hate map: who a heal on `key` is
    /// seen by (`add_healing`).
    std::vector<uint64_t> holding(const std::string& key) const {
        return hate_index_.actors_hating(key);
    }

    /// A taunt whose effect has run out ends now, not at the next scanning
    /// `choose`: the lock is let go and the map decides from the next pass
    /// (`GameServer::tick_npc_attacks` asks every tick). True if one ended.
    bool expire_taunt(uint64_t actor, Clock::time_point now) {
        const auto it = fights_.find(actor);
        if (it == fights_.end() || it->second.forced.empty() || now < it->second.forced_until) return false;
        it->second.forced.clear();
        return true;
    }

    /// `amount` threat taken off `key`'s Threat column on this creature,
    /// never below none: the threat-drop path (a hit whose threat comes to
    /// less than nothing, e.g. Bard_Misdirection_Recursive, world/threat_rules.h
    /// `whole_override`). The Damage column is untouched, and an entry the
    /// creature does not hold is not made. Retail has no feign-death or
    /// threat-wipe ability (docs/game/threat.md 5).
    void reduce_threat(uint64_t actor, const std::string& key, float amount) {
        const auto fight = fights_.find(actor);
        if (fight == fights_.end()) return;
        const auto entry = fight->second.hate.find(key);
        if (entry == fight->second.hate.end()) return;
        entry->second.threat = std::max(0.0f, entry->second.threat - std::max(0.0f, amount));
    }

    /// `healer` healed `healed` health on a player this creature is
    /// fighting: the Healing column takes the health, the Threat column the
    /// heal's `ObservedThreat` (world/threat_rules.h `heal_threat`), and a
    /// healer it did not know of joins its map. Which creatures see a heal
    /// is an INFERENCE (docs/game/threat.md): retail's field is named
    /// ObservedThreat and its AddHate carries a Healing column, so every
    /// creature fighting the healed player is credited, as the caller does
    /// through `holding`. A healer new to the map is not spread to the
    /// creature's friends -- only a blow starts a pull (`add_hate`).
    void add_healing(uint64_t actor, const std::string& healer, float healed, float threat,
                     Clock::time_point now = {}) {
        if (healer.empty()) return;
        auto& fight = fights_[actor];
        const bool first = fight.hate.empty();
        const auto [it, fresh] = fight.hate.try_emplace(healer);
        if (fresh) hate_index_.add(actor, healer);
        auto& entry = it->second;
        entry.healing += std::max(0.0f, healed);
        entry.threat = std::max(0.0f, entry.threat + threat);
        if (now.time_since_epoch().count()) entry.engaged = now;
        if (first) claim(fight, healer, now);
    }

    /// The threat a hit puts in the Threat column: retail's AddHate takes
    /// max(damage, damage x ThreatMod) (`maxss` at protocol-ref,
    /// SEEN) with `soft_claim`; this server's older reading put damage and
    /// damage x ThreatMod in two columns and summed them (`HateEntry::total`).
    static float hit_threat(float damage, double threat_mod, bool soft_claim) {
        const double scaled = static_cast<double>(damage) * threat_mod;
        return static_cast<float>(soft_claim ? std::max(static_cast<double>(damage), scaled) : scaled);
    }

    /// Whoever it is swinging at came within its reach: the chase is not a
    /// lost one, whatever the clock says (`give_up`).
    void engage(uint64_t actor, const std::string& key, Clock::time_point now) {
        const auto it = fights_.find(actor);
        if (it == fights_.end()) return;
        if (const auto entry = it->second.hate.find(key); entry != it->second.hate.end())
            entry->second.engaged = now;
    }

    /// Everybody on the creature's map it has neither reached nor been hit by
    /// for `seconds`, taken off it; the keys taken off, for the caller to say.
    ///
    /// This is the playtest brain's give-up (`quiet_seconds_` against
    /// `give_up_seconds`, reset by reaching the target and by a hit from it),
    /// kept per entry on this map rather than on one chase: a creature that
    /// cannot close on somebody -- a player who outruns it, or stands where
    /// it will not reach -- stops wanting to. Whatever empties the map sends
    /// the creature home, as a leash does. Nothing here ends a swing: an
    /// entry's clock is stamped when a swing begins, and no swing lasts 20 s.
    ///
    /// Only the server calls it, on its scanning passes; `choose` never
    /// does, so the rules `test_npc_aggro` pins are untouched by it.
    std::vector<std::string> give_up(uint64_t actor, Clock::time_point now, double seconds = kGiveUpSeconds) {
        std::vector<std::string> dropped;
        const auto it = fights_.find(actor);
        if (it == fights_.end() || !(seconds > 0)) return dropped;
        auto& fight = it->second;
        const auto limit = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
        for (auto entry = fight.hate.begin(); entry != fight.hate.end();) {
            if (!entry->second.engaged.time_since_epoch().count()) entry->second.engaged = now;
            if (now - entry->second.engaged <= limit || entry->first == fight.struck) { ++entry; continue; }
            dropped.push_back(entry->first);
            if (fight.target == entry->first) fight.target.clear();
            if (fight.forced == entry->first) fight.forced.clear();
            if (fight.claimed == entry->first) fight.claimed.clear();
            if (fight.fixate_target == entry->first) fight.fixate_target.clear();
            hate_index_.remove(actor, entry->first);
            entry = fight.hate.erase(entry);
        }
        return dropped;
    }

    /// A taunt: `key` is who the creature fights now, and for as long as
    /// `until` -- the taunting effect's own end -- whatever else its map says.
    /// The previous target, empty for none, for the caller to say.
    ///
    /// The threat a taunt is worth is its hit's, not this: `Tank_Taunt_Hit`
    /// adds 2 x MaxHealth to the Threat equation's Base (`InputTerms`,
    /// Merge_Add; design/effect-records.json) and the tank's ThreatGeneration
    /// multiplies it, through `GameServer::blame` like any other hit
    /// (world/threat_rules.h). This takes no threat and gives none.
    ///
    /// The lock is this server's (SERVER): retail's data has no
    /// forced-target field; what it does say is that `Tank_Taunt_Hit`
    /// applies `Status_Humiliated` -- `Debuff.Humiliated`, eight seconds
    /// (archive DD/Effect.json Status_Humiliated_6064631204670997279) -- so
    /// that effect standing is the taunt (`GameServer::taunt_npc`). A hit
    /// only adds hate, and waits out `ThreatCooldownPeriod` before the
    /// creature changes its mind; a taunt changes it at once, and when it
    /// runs out the map decides again. The soft claim, if one stands, passes
    /// to the taunter (SERVER: whom a taunt leaves claimed is not seen in
    /// retail).
    std::string taunt(uint64_t actor, const std::string& key, Clock::time_point now, Clock::time_point until) {
        auto& fight = fights_[actor];
        const auto before = fight.target;
        if (key.empty()) return before;
        fight.calming = false;   // taunted is a fight again, whatever `calm` was settling
        const bool first = fight.hate.empty();
        const auto [it, fresh] = fight.hate.try_emplace(key);
        if (fresh) hate_index_.add(actor, key);
        auto& mine = it->second;
        mine.engaged = now;
        if (first) claim(fight, key, now);
        if (!fight.claimed.empty()) fight.claimed = key;
        fight.target = key;
        fight.reconsidered = now;
        fight.forced = key;
        fight.forced_until = until;
        return before;
    }

    /// Whether `who` is inside a swing's reach, on the ground.
    ///
    /// The ability's own hurt box is a box standing in front of a character,
    /// and this server does not turn a creature to face what it is hitting,
    /// so it is asked as a radius -- read as a box, a goblin would reach only
    /// whichever way it was spawned facing. `reach_cm` is the swing's reach
    /// with any operator scale already applied.
    static bool within_reach(double npc_x, double npc_y, double reach_cm, const Contender& who) {
        return std::hypot(who.x_cm - npc_x, who.y_cm - npc_y) <= reach_cm;
    }

    /// `within_reach`, with the floors between them counted: retail's own
    /// `UCombatHelper::IsWithinReach` measures the flat distance and the
    /// height between the two capsule bases, squared and summed
    /// (protocol notes), so a player on a ledge four metres
    /// over a goblin is not inside its two-metre swing however close they
    /// stand on the flat. Radii are not taken off, as `within_reach` takes
    /// none, so on one floor the two agree to the centimetre.
    ///
    /// `dz_slack_cm` of the height between them is not counted: the floors
    /// are estimates -- a player's is their z less a standing height, a
    /// creature's its own z less its own, from a placement whose height over
    /// the ground varies by class (docs/open-defects.md, "A GM goblin stands
    /// lower than the world's own") -- and a step's worth of either is not a
    /// floor the swing cannot reach. With either floor unknown it is the
    /// flat test.
    ///
    /// `dz_slack_up_cm` more is not counted for a player above the
    /// creature's floor only: a creature still on its placement, whose real
    /// floor may be that much higher than its z says, but never lower -- so
    /// it brings a player on a floor over it no nearer than that floor could
    /// be, and a player below it no nearer at all.
    static bool within_reach_3d(double npc_x, double npc_y, std::optional<double> npc_floor_cm, double reach_cm,
                                const Contender& who, double dz_slack_cm = 0, double dz_slack_up_cm = 0) {
        if (!npc_floor_cm || !who.floor_cm) return within_reach(npc_x, npc_y, reach_cm, who);
        const double rise = *who.floor_cm - *npc_floor_cm;
        const double slack = std::max(0.0, dz_slack_cm) + (rise > 0 ? std::max(0.0, dz_slack_up_cm) : 0.0);
        const double dz = std::max(0.0, std::abs(rise) - slack);
        return std::hypot(std::hypot(who.x_cm - npc_x, who.y_cm - npc_y), dz) <= reach_cm;
    }

    /// The height between the two floors that a reach counts, with the same
    /// slack `within_reach_3d` takes off: none with either floor unknown.
    static double reach_dz_cm(std::optional<double> npc_floor_cm, const Contender& who, double dz_slack_cm = 0,
                              double dz_slack_up_cm = 0) {
        if (!npc_floor_cm || !who.floor_cm) return 0.0;
        const double rise = *who.floor_cm - *npc_floor_cm;
        const double slack = std::max(0.0, dz_slack_cm) + (rise > 0 ? std::max(0.0, dz_slack_up_cm) : 0.0);
        return std::max(0.0, std::abs(rise) - slack);
    }

    /// The distance between the two capsules' edges, in three dimensions:
    /// retail's UCombatHelper::IsWithinReach (protocol-ref, SEEN) takes the
    /// flat distance less both capsule radii, never under zero, and the
    /// height between the two capsule bases, squared and summed. What a
    /// StateTree's AoCSTC_DistanceCheck and a MoveToTarget's ArrivalDistance
    /// measure (docs/creature-ai.md, "Attacks"). The floors and their slack
    /// are `within_reach_3d`'s; with either floor unknown, the flat edge.
    static double edge_distance_3d(double npc_x, double npc_y, std::optional<double> npc_floor_cm,
                                   double npc_radius_cm, const Contender& who, double player_radius_cm,
                                   double dz_slack_cm = 0, double dz_slack_up_cm = 0) {
        const double flat = std::hypot(who.x_cm - npc_x, who.y_cm - npc_y);
        const double edge = std::max(0.0, flat - std::max(0.0, npc_radius_cm) - std::max(0.0, player_radius_cm));
        return std::hypot(edge, reach_dz_cm(npc_floor_cm, who, dz_slack_cm, dz_slack_up_cm));
    }

    /// A player came close enough to be noticed.
    ///
    /// `AggroRadius` is measured on the ground and the vertical is asked
    /// separately, because the component keeps them separate:
    /// `SightVerticalTolerance` is 650 cm on `NPCPawn` and a player on a
    /// ledge six metres up is out of a goblin's world even when they are
    /// standing right over it. A creature whose component was never read
    /// notices nobody (`NpcIntelligence::aggressive`).
    ///
    /// Nor is a contender the caller marks `unnoticeable`: in the air past a
    /// jump's grace, or on a mount flying, swimming or falling past the grace
    /// (world/contender_ground.h; docs/creature-ai.md) -- a gryphon's rider
    /// passing over a camp is not something it can walk up to, and a
    /// creature that noticed one used to rise to meet it. A rider whose
    /// mount walks is noticed, as retail's are (Discord bug #16).
    bool notices(const NpcIntelligence& temper, double npc_x, double npc_y, double npc_z,
                 const Contender& who) const {
        if (!temper.aggressive() || !who.alive || who.unnoticeable) return false;
        const double flat = std::hypot(who.x_cm - npc_x, who.y_cm - npc_y);
        if (flat > temper.aggro_radius_cm) return false;
        // A tolerance the export does not carry is not a tolerance of zero,
        // which would make the creature notice only a player standing at
        // exactly its own height.
        if (temper.sight_vertical_cm > 0 && std::abs(who.z_cm - npc_z) > temper.sight_vertical_cm)
            return false;
        return true;
    }

    /// The distance past which retail's own native tick drops a hate entry:
    /// squared, 256e6 (protocol notes, "constant
    /// protocol-ref").
    static constexpr double kHateEntryPruneCm = 16000.0;

    /// Whether a player the creature already hates is still worth tracking
    /// at all -- not the class's own `LeashDistance` (that decides whether
    /// the *whole* creature gives up and walks home, `world/npc_leash.h`),
    /// but a flat 16000 cm no class overrides: retail's own native tick
    /// drops any hate entry farther than that from the creature, leashing or
    /// not (protocol notes, "squared distance >
    /// 256e6 (16000 cm; constant protocol-ref)"). Straight-line, not on the
    /// ground, actor to actor, from wherever the creature stands *now* -- a
    /// native component tick, not the StateTree's own leash walk, so a chase
    /// does not move this distance's own origin.
    ///
    /// `limit_cm` is that 16000 unless the caller holds the entry to less:
    /// a creature that never fights (`let_go`).
    static bool within_hate_reach(double npc_x, double npc_y, double npc_z, const Contender& who,
                                  double limit_cm = kHateEntryPruneCm) {
        const double dx = who.x_cm - npc_x, dy = who.y_cm - npc_y, dz = who.z_cm - npc_z;
        return std::sqrt(dx * dx + dy * dy + dz * dz) <= limit_cm;
    }

    /// Retail's native hate-map prune alone: every entry dead, gone, or out
    /// of `within_hate_reach` comes off, and an emptied map holds no target.
    /// `choose` runs it first; a leashing creature, which picks nobody, runs
    /// only this -- the native tick prunes leashing or not
    /// (docs/creature-leash.md, "whether the creature is leashing or not";
    /// the tick's only `bIsLeashing` test, client_routine.txt:608, comes after
    /// the prune at :11-13). Without it a player who outran a creature stayed
    /// on its map, in combat with General_Rest refused, for its whole walk
    /// back however far away they were (#1815).
    /// Member overload of `prune` that also keeps `HateReverseIndex` synchronized.
    void prune(uint64_t actor, const NpcIntelligence& temper, double npc_x, double npc_y, double npc_z,
               const std::vector<Contender>& world, double hold_within_cm = kHateEntryPruneCm) {
        const auto it = fights_.find(actor);
        if (it == fights_.end()) return;
        prune_actor(actor, it->second, temper, npc_x, npc_y, npc_z, world, hold_within_cm);
    }

    static void prune(NpcFight& fight, const NpcIntelligence& temper, double npc_x, double npc_y, double npc_z,
                      const std::vector<Contender>& world, double hold_within_cm = kHateEntryPruneCm) {
        for (auto it = fight.hate.begin(); it != fight.hate.end();) {
            const auto who = std::find_if(world.begin(), world.end(),
                                          [&](const Contender& one) { return one.key == it->first; });
            const bool keep = temper.read && who != world.end() && who->alive &&
                              within_hate_reach(npc_x, npc_y, npc_z, *who, hold_within_cm);
            if (keep) ++it; else it = fight.hate.erase(it);
        }
        if (fight.hate.empty()) {
            fight.target.clear();
            fight.forced.clear();
            fight.claimed.clear();
            fight.fixate_target.clear();
        }
    }

    /// Who the creature is fighting now, after looking at everyone in the
    /// world and at what it already hates.
    ///
    /// The order is the game's: the hate map decides, and proximity only
    /// puts somebody on it. A player who walks up is noticed with no hate at
    /// all, so a creature with nothing else on its map swings at them; one
    /// point of damage from anyone else takes the lead, which is what a hate
    /// map is for.
    ///
    /// The creature keeps the target it has until `ThreatCooldownPeriod` has
    /// passed, unless that target is gone -- logged out, dead, or out of
    /// `within_hate_reach`. Losing a target is immediate; changing one's mind
    /// waits.
    ///
    /// `notice` false is a creature that has nothing to swing: it only lets
    /// go. Whoever walks past is not put on its map, because it could never
    /// swing at them, and a map that kept refilling from passers-by would
    /// keep a grudge a blow gave it alive for as long as anybody stood near.
    /// It is also a creature whose relationship does not let it harm a
    /// stranger (`Hostility::starts`): a guard keeps the player who hit it on
    /// its map and swings at them, and puts nobody else on it.
    ///
    /// `perceives`, when given, is asked of a hate-map key before it is
    /// noticed or picked: a stealthed player the creature cannot see through
    /// (protocol notes, `UCombatHelper::
    /// StealthPerceptionCheck` > 1, Detected or Hidden) answers false. Every
    /// target picker on `UAIIntelligenceComponent` applies the same skip
    /// (protocol notes and its siblings), so it is
    /// asked here rather than in `notices` alone: never noticed while
    /// unperceived, never picked while unperceived, kept on the map all the
    /// same -- no source drops the hate entry, and `AddHate`/`TryAddHate`
    /// carry no stealth test of their own -- and reconsidered at once when
    /// the held target stops being perceived, rather than waiting out
    /// `ThreatCooldownPeriod`: `AoCSTE_UpdateMostHated` sets its target to
    /// `GetMostHated()` on every update (protocol notes
    /// 28,36), which returns nullptr with nothing eligible left
    /// (client_routine.txt:196). Null decides retail's rule here; whether it
    /// is our reading or the client's is the caller's to say
    /// (`GameServer::tick_npc_attacks`).
    ///
    /// `hold_within_cm` is how far from the creature an entry is kept: the
    /// hate map's own 16000 cm unless the caller says otherwise (`let_go`).
    ///
    /// `rule` makes it retail's (`ChooseRule`): who is noticed and by what
    /// test, not while the map holds anybody, with what threat, and the soft
    /// claim in place of the ThreatCooldownPeriod hold. Its default is the
    /// rule described above.
    const std::string& choose(uint64_t actor, const NpcIntelligence& temper,
                              double npc_x, double npc_y, double npc_z,
                              const std::vector<Contender>& world, Clock::time_point now,
                              bool notice = true,
                              const std::function<bool(const std::string&)>* perceives = nullptr,
                              double hold_within_cm = kHateEntryPruneCm, const ChooseRule& rule = {}) {
        auto& fight = fights_[actor];
        // Starting a fight: whoever the creature notices goes on the map,
        // with nothing in any column yet. A creature that does not start
        // fights notices nobody, and its map fills only from `add_hate`;
        // nor does one `calm` is settling; nor does one this creature cannot
        // perceive through their stealth.
        // Nor one it evaded and still ignores (`ignore_noticing`).
        // Nor anybody, under `rule.notice_only_when_idle`, while the map
        // holds somebody already: the gate is read once, before the pass, so
        // two players walking up together are both noticed.
        if (notice && !fight.calming && !(rule.notice_only_when_idle && !fight.hate.empty()))
            for (const auto& who : world) {
                const bool noticed = rule.noticer ? (*rule.noticer)(who) : notices(temper, npc_x, npc_y, npc_z, who);
                if (!noticed || (perceives && !(*perceives)(who.key)) || noticing_ignored(actor, who.key, now))
                    continue;
                const bool first = fight.hate.empty();
                const auto added = fight.hate.try_emplace(who.key);
                if (!added.second) continue;
                hate_index_.add(actor, who.key);
                added.first->second.engaged = now;   // noticed: `give_up`'s clock starts here
                added.first->second.threat = std::max(0.0f, rule.noticed_threat);
                if (first) claim(fight, who.key, now);
                fight.pending_spread.push_back({who.key, 0.0f, added.first->second.threat});
                if (rule.noticed) rule.noticed->push_back(who.key);
            }
        // Keeping one: whoever is on the map -- noticed, or put there by a
        // blow -- stays until they are out of `within_hate_reach`, dead, or
        // gone. Stealth is not among these: the entry stays, only unpicked
        // (`perceived_entry`, below).
        //
        // This used to be the aggro radius, on the reasoning that a creature
        // which cannot walk has no use for a longer reach. It is wrong twice
        // over: a passive creature has a radius of zero and would forget a
        // player the instant it was hit, which is what left a Sickly Goblin
        // standing still while it was beaten (reported live 2026-09-22); and
        // a player who stepped back out of twenty metres was forgiven at once
        // where the game keeps the grudge for a hundred and sixty
        // (`within_hate_reach`'s own flat 16000 cm, not a class's own
        // `LeashDistance` -- docs/creature-leash.md).
        //
        // `temper.read` is asked here, not inside `within_hate_reach` itself:
        // retail's own native prune (`within_hate_reach`) does not care what
        // this server does or does not know about a class, but a creature
        // this server has no Blueprint data for is not one retail's own
        // component runs at all, so nothing here can say it is still close
        // enough -- no leash is not an endless one.
        prune_actor(actor, fight, temper, npc_x, npc_y, npc_z, world, hold_within_cm);
        if (fight.hate.empty()) return fight.target;
        const auto perceived_entry = [&](const std::string& key) { return !perceives || (*perceives)(key); };
        // A taunt holds the creature on its taunter until the taunting effect
        // runs out (`taunt`), so long as they are still on the map -- not past
        // the leash, dead or gone, which the pass above already asked -- and
        // still perceived. Otherwise it is over, and the map decides again.
        if (!fight.forced.empty()) {
            if (now < fight.forced_until && fight.hate.count(fight.forced) && perceived_entry(fight.forced)) {
                if (fight.target != fight.forced) {
                    fight.target = fight.forced;
                    fight.reconsidered = now;
                }
                return fight.target;
            }
            fight.forced.clear();
        }
        if (rule.soft_claim) {
            // The soft claim (`NpcFight::claimed`): kept while the claimant is
            // on the map and perceived, the creature is at 80% of its health
            // or more, and nobody else's threat is over five times the
            // claimant's (protocol-ref, comiss at protocol-ref, SEEN). Once it
            // ends it is gone, and the map's threat decides from then on.
            if (!fight.claimed.empty()) {
                const auto claimant = fight.hate.find(fight.claimed);
                bool keep = claimant != fight.hate.end() && perceived_entry(fight.claimed) &&
                            rule.health_fraction >= rule.claim_end_health;
                if (keep)
                    for (const auto& [key, entry] : fight.hate)
                        if (key != fight.claimed &&
                            static_cast<double>(entry.threat) >
                                rule.claim_switch_ratio * static_cast<double>(claimant->second.threat)) {
                            keep = false;
                            break;
                        }
                if (keep) {
                    if (fight.target != fight.claimed) {
                        fight.target = fight.claimed;
                        fight.reconsidered = now;
                    }
                    return fight.target;
                }
                fight.claimed.clear();
            }
        } else {
            const bool held = fight.hate.count(fight.target) != 0 && perceived_entry(fight.target);
            const auto since = now - fight.reconsidered;
            const auto wait = std::chrono::duration<double>(temper.threat_cooldown_seconds);
            if (held && since < std::chrono::duration_cast<Clock::duration>(wait)) return fight.target;
        }
        // The most hated entry the creature can still perceive; a stealthed
        // one is skipped, not counted -- `GetMostHated`'s own read-only walk
        // (protocol notes).
        const bool threat_only = rule.soft_claim;
        const auto& current = fight.target;
        const auto beats = [&](const auto& candidate, const auto& best) {
            const float l = best->second.rank(threat_only);
            const float r = candidate->second.rank(threat_only);
            if (l != r) return l < r;
            // A tie goes to whoever was already there under the soft claim's
            // rule; then, and under the old one, to the lower key, which at
            // least does not alternate between two ties.
            if (threat_only && (best->first == current) != (candidate->first == current))
                return candidate->first == current;
            return best->first > candidate->first;
        };
        auto top = fight.hate.end();
        for (auto it = fight.hate.begin(); it != fight.hate.end(); ++it) {
            if (!perceived_entry(it->first)) continue;
            if (top == fight.hate.end() || beats(it, top)) top = it;
        }
        if (top == fight.hate.end()) {
            // Nobody perceived is left to fight: `GetMostHated` returns
            // nullptr and `AoCSTE_UpdateMostHated` sets the target to it at
            // once, no `ThreatCooldownPeriod` wait
            // (protocol notes,36).
            fight.target.clear();
            return fight.target;
        }
        if (top->first != fight.target || fight.reconsidered.time_since_epoch().count() == 0) {
            fight.target = top->first;
            fight.reconsidered = now;
        }
        return fight.target;
    }

    /// Everything the creature knows, forgotten: what a death and a respawn
    /// both do. Retail's `ClearHateAndAggro`. What it ignores
    /// (`ignore_noticing`) is not part of that: an evade's ignore outlives
    /// the leash reset it leads to, and only `forget_ignores` clears it.
    void forget(uint64_t actor) {
        hate_index_.remove_actor(actor);
        fights_.erase(actor);
    }

    /// Removes hate entries for `actor` that fail `keep_key(key)` while keeping the reverse index in sync.
    template <typename KeepKey>
    void prune_hate(uint64_t actor, KeepKey&& keep_key) {
        const auto it = fights_.find(actor);
        if (it == fights_.end()) return;
        auto& fight = it->second;
        for (auto entry = fight.hate.begin(); entry != fight.hate.end();) {
            if (keep_key(entry->first)) {
                ++entry;
            } else {
                hate_index_.remove(actor, entry->first);
                entry = fight.hate.erase(entry);
            }
        }
    }

    /// One player off the creature's map, whatever they did to it: who it
    /// evaded (docs/creature-ai.md, "Evade"). Its target and a taunt's hold
    /// on it are cleared if they were this player, and a swing aimed at them
    /// lands on nobody (`drop_swing`). Everybody else stays, and the next pick
    /// is from them (`choose`).
    void drop_target(uint64_t actor, const std::string& key) {
        const auto it = fights_.find(actor);
        if (it == fights_.end()) return;
        auto& fight = it->second;
        if (fight.hate.erase(key) > 0) hate_index_.remove(actor, key);
        if (fight.target == key) fight.target.clear();
        if (fight.forced == key) fight.forced.clear();
        if (fight.claimed == key) fight.claimed.clear();
        if (fight.fixate_target == key) fight.fixate_target.clear();
        if (fight.struck == key) drop_swing(actor);
    }

    /// Phase Out's drop-aggro house rule (Keith, 2026-10-14: "phase out
    /// needs to make any mob aggroed reset to next aggro") -- retail's own
    /// data has no threat wipe or feign death (`reduce_threat`'s own
    /// comment, above), so this is SERVER, same as a taunt's forced target.
    ///
    /// `key` comes off this creature's hate map the same way an evade does
    /// (`drop_target`), and is not noticed again before `until` -- the
    /// effect's own end -- the same way an evade ignores
    /// (`ignore_noticing`): a blow from `key` puts it back on at once, as
    /// any ignore does.
    ///
    /// Returns the creature's own best guess of who it fights next: the
    /// taunt lock if one still holds and is still on the map, else the
    /// highest ranked entry left (`HateEntry::rank`, `threat_only` read the
    /// same as `choose`'s own `rule.soft_claim`), empty for nobody. `choose`
    /// still decides for real on this creature's own next scanning pass --
    /// at once, because losing a target is never waited on (`choose`'s own
    /// comment) -- so this is a prediction for the caller to log, not a
    /// second targeting rule: it reads the hate map alone, with no world to
    /// filter it by the way `choose` does.
    std::string drop_aggro(uint64_t actor, const std::string& key, Clock::time_point now, Clock::time_point until,
                           bool threat_only = false) {
        drop_target(actor, key);
        ignore_noticing(actor, key, until);
        const auto it = fights_.find(actor);
        if (it == fights_.end()) return {};
        auto& fight = it->second;
        if (!fight.forced.empty() && now < fight.forced_until && fight.hate.count(fight.forced)) return fight.forced;
        if (fight.hate.empty()) return {};
        const auto top = std::max_element(fight.hate.begin(), fight.hate.end(),
                                          [&](const auto& left, const auto& right) {
                                              return left.second.rank(threat_only) < right.second.rank(threat_only);
                                          });
        return top->first;
    }

    /// `key` is not noticed by this creature again until `until`: walking
    /// into its radius puts them on nobody's map. A blow still does
    /// (`add_hate`), as retail re-aggroes on a hit.
    /// One entry per player a creature ever evaded, overwritten by the next
    /// evade of the same player, and all of them gone at its death or
    /// respawn (`forget_ignores`).
    void ignore_noticing(uint64_t actor, const std::string& key, Clock::time_point until) {
        unnoticed_[actor][key] = until;
    }

    /// Whether `ignore_noticing` still holds `key` off at `now`.
    bool noticing_ignored(uint64_t actor, const std::string& key, Clock::time_point now) const {
        const auto it = unnoticed_.find(actor);
        if (it == unnoticed_.end()) return false;
        const auto one = it->second.find(key);
        return one != it->second.end() && now < one->second;
    }

    /// Every ignore of this creature's gone: it died, or stood back up.
    void forget_ignores(uint64_t actor) { unnoticed_.erase(actor); }

    /// A GM's `!calm`: the creature's fight forgotten. True when it is
    /// forgotten now. Mid-swing it cannot be, because forgetting it would
    /// drop the update that closes the use. So its map is emptied, the blow
    /// dropped (`drop_swing`), and nobody is noticed meanwhile (`calming`).
    /// Once the swing is over, the combat tick forgets it and walks it home,
    /// as it does any fight whose map has emptied. It used to be refused
    /// mid-swing, and a goblin that swings every half second nearly always
    /// was (live test, 2026-09-24).
    bool calm(uint64_t actor) {
        const auto it = fights_.find(actor);
        if (it == fights_.end()) return true;
        if (!it->second.swinging) {
            hate_index_.remove_actor(actor);
            fights_.erase(it);
            return true;
        }
        auto& fight = it->second;
        hate_index_.remove_actor(actor);
        fight.hate.clear();
        fight.target.clear();
        fight.forced.clear();
        fight.claimed.clear();
        fight.fixate_target.clear();
        fight.pending_spread.clear();
        fight.calming = true;
        drop_swing(actor);
        return false;
    }

    /// One player forgotten everywhere: a logout, and what
    /// `RemoveCharacterFromHateMap` is for.
    void forget_player(const std::string& key) {
        hate_index_.remove_target(key);
        for (auto& [actor, fight] : fights_) {
            if (fight.hate.erase(key) > 0) hate_index_.remove(actor, key);
            if (fight.target == key) fight.target.clear();
            if (fight.forced == key) fight.forced.clear();
            if (fight.claimed == key) fight.claimed.clear();
            if (fight.fixate_target == key) fight.fixate_target.clear();
            // A spread queued for them goes too: the creature no longer
            // fights them, and `spread_links` would pull an idle friend onto
            // a player who may well be alive (`!unnoticed`).
            std::erase_if(fight.pending_spread, [&](const NpcFight::Spread& spread) { return spread.key == key; });
            // Dropped, not cancelled: the animation is still playing for
            // whoever else is watching, and the use is closed by its update
            // when `swing_over` comes round (`drop_swing`).
            if (fight.struck == key) drop_swing(actor);
        }
    }

    /// A creature with nothing to swing, on a scanning pass: its grudge kept
    /// to the leash, nobody added for walking past (`choose`, `notice`
    /// false), and the creature forgotten once nobody is left on its map. A
    /// creature that holds none is not given one; whether one is still held
    /// is `find`'s to say.
    ///
    /// What a blow on a deer comes to. `blame` puts the striker on the map
    /// of whatever they hit, and a class may have no attack at all -- no
    /// entry and no StateTree ability that lands a blow; this is what takes
    /// the striker off again, and the deer off the list the combat tick
    /// visits every tick, where before nothing did until the deer died
    /// (review of !23).
    ///
    /// The grudge is kept to the class's own `LeashDistance` here, not to the
    /// hate map's flat 16000 cm: this creature has no fight for `NpcLeash`
    /// to take home, because that is only asked of one that swings
    /// (`GameServer::tick_npc_attacks`), so nothing else would let a player
    /// go who walked off. A guard's 3500 cm is thirty-five metres; without
    /// it the entry stood at a hundred and sixty, and for as long as it did
    /// the player was in combat by `hated_by_any` -- no out-of-combat regen,
    /// `General_Rest` refused, Sprint at the in-combat rate -- with the
    /// guard forty metres away and doing nothing (review of the merge
    /// request that took the per-class prune off `choose`). One entry at a
    /// time, as it always was, since there is no whole creature to give up.
    /// A class with no `LeashDistance` holds nobody, as an unread component
    /// always did.
    void let_go(uint64_t actor, const NpcIntelligence& temper, double npc_x, double npc_y, double npc_z,
                const std::vector<Contender>& world, Clock::time_point now) {
        const auto it = fights_.find(actor);
        if (it == fights_.end()) return;
        choose(actor, temper, npc_x, npc_y, npc_z, world, now, false, nullptr,
               std::min(kHateEntryPruneCm, temper.leash_distance_cm));
        if (it->second.hate.empty() && !it->second.swinging) {
            hate_index_.remove_actor(actor);
            fights_.erase(it);
        }
    }

    NpcFight& fight(uint64_t actor) { return fights_[actor]; }
    const NpcFight* find(uint64_t actor) const {
        const auto it = fights_.find(actor);
        return it == fights_.end() ? nullptr : &it->second;
    }
    /// Every creature that holds a grudge, for the chat command that prints them.
    const std::map<uint64_t, NpcFight>& all() const { return fights_; }
    size_t size() const { return fights_.size(); }

    /// Whether any creature has this player on its hate map, with hate or
    /// without: struck by them, or only noticed.
    ///
    /// This is what `IsInCombat` is answered from for a character, and it is
    /// this server's reading, not the game's -- the design data has no
    /// definition of a combat timer to read instead, and none of the
    /// captures says when retail's flag drops. What it rests on is that a
    /// creature fights whoever is on its map: a noticed player goes on with
    /// nothing in any column (`choose`) and is swung at all the same, so a
    /// player a goblin is walking up to swing at is in a fight. A player
    /// comes off by the same rules everything else uses -- past the leash,
    /// dead, gone, or the creature dead (`forget`).
    bool hated_by_any(const std::string& key) const {
        return hate_index_.hated_by_any(key);
    }

    /// Starts a swing that lands once for every one of `lands_at`'s montage
    /// seconds, in the order given, and frees the creature `frees_at`
    /// seconds in -- a montage that fires several `AoCAnimNotify_AbilityHit`,
    /// `CyclopsShaman_StompFrenzy`'s six among them, lands every one of them
    /// rather than only the first (h03). False when one is already running,
    /// the creature is not free yet, or there is nothing to land, which is
    /// what keeps a creature to one swing, and one montage's worth of
    /// landings, at a time.
    ///
    /// `frees_at` is the montage's `AoCAnimEnd`, the end of its act
    /// (docs/montage-play-rate-formula.md: "was danach kommt ist Nachlauf"),
    /// and a montage plays on past it: a hit notify in the tail still fires
    /// (docs/abilities.md, "The gate is `anim_end`"; and
    /// `AshenHaunt_Rebuke`'s only hit, at 4.7718 s of a montage whose
    /// `AoCAnimEnd` is at 3.957, would otherwise never land). So the swing is
    /// not over until its last landing has fallen: the creature is held, and
    /// the update that closes the use goes out, at `frees_at` or at the last
    /// landing, whichever is later. A landing scheduled past the end used to
    /// be scheduled all the same and never fall -- `swing_over` ended the
    /// swing first, and `blow_falls` and `strike` answer for a swing that is
    /// still running alone -- with nothing said (review of the merge request
    /// that carried the multi-hit swings). Retail lets a creature act from
    /// `AoCAnimEnd` while the tail plays; holding it to the last blow costs
    /// the tail (0.01 to 1.8 s, on the nine steps of the export that have
    /// one) and spares carrying a landing across two swings.
    ///
    /// `motion_only` starts one with nothing to land at all -- a montage that
    /// only plays (`abilities::NpcSwing::motion_only`, the bear's RearUp) --
    /// which runs to `frees_at` and ends like any other.
    ///
    /// `landing_of`, when given beside `lands_at`, says which of the swing's
    /// landings each moment is, and the moments are then put in time order
    /// with them: a landing that only applies effects may fall before the
    /// swing's anchor (round 2, stage 2.6). `windows` are the swing's hit
    /// windows (`NpcHitWindow`; `windows_open`): a swing with only windows
    /// starts too, and is not over until the last of them closes.
    ///
    /// `keeps_turn` leaves the fight's `turn_began` where an earlier swing
    /// put it: a follow-up whose transition does not enter the Rotate To it
    /// turns by again (`NpcPlanFollowUp::keeps_turn`). Every other swing
    /// starts that clock.
    bool begin_swing(uint64_t actor, const std::string& at, const std::vector<double>& lands_at,
                     double frees_at, Clock::time_point now, bool motion_only = false,
                     const std::vector<size_t>& landing_of = {}, const std::vector<NpcHitWindow>& windows = {},
                     bool keeps_turn = false) {
        auto& fight = fights_[actor];
        if (fight.swinging || at.empty() || (lands_at.empty() && windows.empty() && !motion_only) ||
            !(frees_at > 0))
            return false;
        if (fight.free_at.time_since_epoch().count() && now < fight.free_at) return false;
        const auto seconds = [](double value) {
            return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(value));
        };
        fight.swinging = true;
        if (!keeps_turn) fight.turn_began = now;
        fight.landed = 0;
        fight.lands_at.clear();
        fight.lands_index.clear();
        fight.lands_at.reserve(lands_at.size());
        if (landing_of.size() == lands_at.size() && !landing_of.empty()) {
            std::vector<std::pair<double, size_t>> order;
            order.reserve(lands_at.size());
            for (size_t i = 0; i < lands_at.size(); ++i) order.emplace_back(lands_at[i], landing_of[i]);
            std::stable_sort(order.begin(), order.end(),
                             [](const auto& left, const auto& right) { return left.first < right.first; });
            for (const auto& [when, landing] : order) {
                fight.lands_at.push_back(now + seconds(when));
                fight.lands_index.push_back(landing);
            }
        } else {
            for (const double one : lands_at) fight.lands_at.push_back(now + seconds(one));
        }
        fight.windows.clear();
        for (const auto& window : windows) {
            if (!(window.closes > window.opens)) continue;
            NpcOpenWindow open;
            open.opens = now + seconds(window.opens);
            open.closes = now + seconds(window.closes);
            open.interval = window.interval > 0 ? window.interval : 0.0;
            open.next_reset = open.interval > 0 ? open.opens + seconds(open.interval) : open.closes;
            open.landing = window.landing;
            open.reset_hit_id = window.reset_hit_id;
            fight.windows.push_back(std::move(open));
        }
        fight.use_hits.clear();
        fight.use_hits_global.clear();
        fight.struck = at;
        fight.ends_at = now + seconds(frees_at);
        for (const auto landing : fight.lands_at) fight.ends_at = std::max(fight.ends_at, landing);
        for (const auto& window : fight.windows) fight.ends_at = std::max(fight.ends_at, window.closes);
        fight.free_at = fight.ends_at;
        return true;
    }

    /// The swing in flight's hit windows open at `now`, by their index in
    /// `NpcFight::windows`: each one's HitHistory cleared first if a reset
    /// mark has passed while it is still open, and one past its close let go
    /// of (`NpcOpenWindow`). Empty for a creature not swinging.
    std::vector<size_t> windows_open(uint64_t actor, Clock::time_point now) {
        std::vector<size_t> open;
        const auto it = fights_.find(actor);
        if (it == fights_.end() || !it->second.swinging) return open;
        auto& windows = it->second.windows;
        const auto seconds = [](double value) {
            return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(value));
        };
        for (size_t index = 0; index < windows.size(); ++index) {
            auto& window = windows[index];
            if (now < window.opens || now >= window.closes) continue;
            if (window.reset_hit_id != 0 && !window.use_hits_reset) {
                window.use_hits_reset = true;
                clear_use_hits(actor, window.reset_hit_id);
            }
            if (window.interval > 0 && now >= window.next_reset && window.next_reset < window.closes) {
                window.struck.clear();
                while (window.next_reset <= now) window.next_reset += seconds(window.interval);
            }
            open.push_back(index);
        }
        return open;
    }

    /// The window `index` of the swing in flight, or null.
    const NpcOpenWindow* window(uint64_t actor, size_t index) const {
        const auto it = fights_.find(actor);
        if (it == fights_.end() || index >= it->second.windows.size()) return nullptr;
        return &it->second.windows[index];
    }

    /// Whether window `index` strikes `key` now: false if it struck them
    /// since its last reset, else true -- and they are in its HitHistory
    /// from here on.
    bool window_strikes(uint64_t actor, size_t index, const std::string& key) {
        const auto it = fights_.find(actor);
        if (it == fights_.end() || index >= it->second.windows.size() || key.empty()) return false;
        return it->second.windows[index].struck.insert(key).second;
    }

    /// How many times this use has landed hit `hit` on `key` (`key` empty:
    /// on anyone), for its MaxHitsPerTarget and MaxHitsGlobally.
    int use_hits(uint64_t actor, uint64_t hit, const std::string& key = {}) const {
        const auto it = fights_.find(actor);
        if (it == fights_.end()) return 0;
        if (key.empty()) {
            const auto total = it->second.use_hits_global.find(hit);
            return total == it->second.use_hits_global.end() ? 0 : total->second;
        }
        const auto one = it->second.use_hits.find({hit, key});
        return one == it->second.use_hits.end() ? 0 : one->second;
    }
    void count_use_hit(uint64_t actor, uint64_t hit, const std::string& key) {
        auto& fight = fights_[actor];
        ++fight.use_hits[{hit, key}];
        ++fight.use_hits_global[hit];
    }
    /// Clears per-target and global hit counters for `hit_id` on `actor`'s current use
    /// (used between slams of looping multi-hit montages like `CyclopsShaman_HammerfistQuake`).
    void clear_use_hits(uint64_t actor, uint64_t hit_id) {
        const auto it = fights_.find(actor);
        if (it == fights_.end()) return;
        for (auto entry = it->second.use_hits.begin(); entry != it->second.use_hits.end();) {
            if (entry->first.first == hit_id) entry = it->second.use_hits.erase(entry);
            else ++entry;
        }
        it->second.use_hits_global.erase(hit_id);
    }

    /// Schedules the swing in flight's own lunge windows onto the wall clock,
    /// the same way `begin_swing` schedules its landings -- called right
    /// after it succeeds, with the swing's own windows
    /// (`abilities::NpcSwing::lunges`) reduced to `NpcLungeWindow`. Replaces
    /// whatever the previous swing left, so nothing of an old swing's ever
    /// survives into a new one; a no-op, other than that clearing, for a
    /// creature not mid-swing or a swing with nothing to schedule.
    void begin_lunges(uint64_t actor, const std::vector<NpcLungeWindow>& windows, Clock::time_point now) {
        auto& fight = fights_[actor];
        fight.lunges.clear();
        if (!fight.swinging) return;
        const auto seconds = [](double value) {
            return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(value));
        };
        for (const auto& window : windows) {
            if (!(window.end > window.at)) continue;
            NpcLunge lunge{now + seconds(window.at), now + seconds(window.end),
                           window.speed_cm_s, window.constant_time, window.force_look_at};
            lunge.fixed = window.fixed;
            lunge.stop_at_point = window.stop_at_point;
            lunge.falling_mode = window.falling_mode;
            lunge.stop_short_cm = window.stop_short_cm;
            lunge.toward_x = window.toward_x;
            lunge.toward_y = window.toward_y;
            lunge.toward_z = window.toward_z;
            fight.lunges.push_back(lunge);
        }
    }

    /// Whether another of this swing's landings falls now, in the order its
    /// montage fires them. True once per landing: called again for the same
    /// moment, it says whether a second is already due too -- two landings
    /// due in one tick both fall, in order -- and false once the swing has
    /// no landing left to fall.
    bool blow_falls(uint64_t actor, Clock::time_point now) {
        auto& fight = fights_[actor];
        if (!fight.swinging || fight.lands_at.empty() || now < fight.lands_at.front()) return false;
        fight.lands_at.erase(fight.lands_at.begin());
        ++fight.landed;
        if (!fight.lands_index.empty()) {
            fight.last_fallen = fight.lands_index.front();
            fight.lands_index.erase(fight.lands_index.begin());
        } else {
            fight.last_fallen = fight.landed - 1;
        }
        return true;
    }

    /// Which of the swing in flight's landings falls now, and whether it
    /// reaches whoever it was aimed at, where they stand *now*; `std::nullopt`
    /// when none of them is due yet. Called again for the same moment, it
    /// says whether a second landing is due too, so two due in one tick both
    /// fall rather than the second waiting for the tick after
    /// (`blow_falls`).
    ///
    /// Reach is asked again for every landing, not only the swing's first.
    /// The creature starts a swing only at someone inside it, and the
    /// game's own hit is the hurt box the montage sweeps at its hit notify,
    /// which is this moment -- so a player who sprints out between two
    /// landings is missed on the second, rather than struck from three and a
    /// half metres by a two-metre swing because they were close when it
    /// began (review of !23). A miss is only that: the swing's other
    /// landings still fall, and the animation plays to its own end.
    ///
    /// Someone no longer in the world, or dead, is struck by nothing and
    /// missed by nothing either -- there is nobody to tell, and the
    /// landing's `Blow` is `None` all the same.
    ///
    /// `npc_floor_cm`, when given, is the creature's own floor, and reach is
    /// asked in three dimensions against the struck player's
    /// (`within_reach_3d`, with `dz_slack_cm` of the height between them not
    /// counted, and `dz_slack_up_cm` more for a player above it); without
    /// it, on the ground, as before.
    std::optional<Strike> strike(uint64_t actor, Clock::time_point now, double npc_x, double npc_y,
                                 double reach_cm, const std::vector<Contender>& world,
                                 std::optional<double> npc_floor_cm = std::nullopt, double dz_slack_cm = 0,
                                 double dz_slack_up_cm = 0) {
        if (!blow_falls(actor, now)) return std::nullopt;
        auto& fight = fights_[actor];
        const size_t landing = fight.last_fallen;
        const auto& struck = fight.struck;
        const auto who = std::find_if(world.begin(), world.end(),
                                      [&](const Contender& one) { return one.key == struck; });
        if (struck.empty() || who == world.end() || !who->alive) return Strike{Blow::None, landing};
        return Strike{within_reach_3d(npc_x, npc_y, npc_floor_cm, reach_cm, *who, dz_slack_cm, dz_slack_up_cm)
                          ? Blow::Lands
                          : Blow::Misses,
                      landing};
    }

    /// The landing of the swing in flight that falls now, if one does, by
    /// its index among the swing's landings, with no reach asked: the
    /// caller asks the landing's own volume instead (round 2, stage 2.3).
    std::optional<size_t> landing_falls(uint64_t actor, Clock::time_point now) {
        if (!blow_falls(actor, now)) return std::nullopt;
        return fights_[actor].last_fallen;
    }

    /// `strike` for a swing a StateTree plan threw (abilities/npc_attack_plan.h):
    /// the blow lands when the two capsules' edges are within
    /// `landing_edge_cm` of each other where the struck player stands when it
    /// falls (`edge_distance_3d`), rather than one centre-to-centre reach.
    std::optional<Strike> strike_edge(uint64_t actor, Clock::time_point now, double npc_x, double npc_y,
                                      double npc_radius_cm, double player_radius_cm, double landing_edge_cm,
                                      const std::vector<Contender>& world,
                                      std::optional<double> npc_floor_cm = std::nullopt, double dz_slack_cm = 0,
                                      double dz_slack_up_cm = 0) {
        if (!blow_falls(actor, now)) return std::nullopt;
        auto& fight = fights_[actor];
        const size_t landing = fight.last_fallen;
        const auto& struck = fight.struck;
        const auto who = std::find_if(world.begin(), world.end(),
                                      [&](const Contender& one) { return one.key == struck; });
        if (struck.empty() || who == world.end() || !who->alive) return Strike{Blow::None, landing};
        const double edge = edge_distance_3d(npc_x, npc_y, npc_floor_cm, npc_radius_cm, *who, player_radius_cm,
                                             dz_slack_cm, dz_slack_up_cm);
        return Strike{edge <= landing_edge_cm ? Blow::Lands : Blow::Misses, landing};
    }

    /// The lunge window running right now, if the swing in flight has
    /// reached one -- popped off the moment `now` reaches its own end, the
    /// way a landing is popped off once it falls (`blow_falls`), so asking
    /// again after that returns the next window, or none. `std::nullopt`
    /// before the first one opens and after the last one closes, and while
    /// the one that is open has been used (`lunge_arrived`).
    std::optional<NpcLunge> lunge_now(uint64_t actor, Clock::time_point now) {
        auto& fight = fights_[actor];
        while (!fight.lunges.empty() && now >= fight.lunges.front().ends_at)
            fight.lunges.erase(fight.lunges.begin());
        if (fight.lunges.empty() || now < fight.lunges.front().starts_at || fight.lunges.front().spent)
            return std::nullopt;
        return fight.lunges.front();
    }

    /// The walk that ran the window ending at `window_ends_at` has stopped --
    /// at the capsules touching, or out of time -- so the window is used. A
    /// lunge that reaches its target before its window is over used to be
    /// started again every tick until the window closed: each start sent
    /// every watcher a reliable stop and logged a lunge, and a target who
    /// shuffled a few centimetres had it alternate a 2500 cm/s step with a
    /// stop, which the client draws as a slide (review of the merge request
    /// that carried the lunge). Retail's window ends at the notify's end and
    /// the override with it (docs/creature-lunges.md, "How fast, and where
    /// it stops"); this server's walker stops when the capsules touch, and
    /// does not follow a target that steps back out afterwards -- the swing
    /// still lands if the target is inside its reach (`strike`).
    void lunge_arrived(uint64_t actor, Clock::time_point window_ends_at) {
        const auto it = fights_.find(actor);
        if (it == fights_.end()) return;
        for (auto& lunge : it->second.lunges)
            if (lunge.ends_at == window_ends_at) lunge.spent = true;
    }

    /// Whether the animation is over, which is the update that ends the use.
    /// True once per swing.
    bool swing_over(uint64_t actor, Clock::time_point now) {
        auto& fight = fights_[actor];
        if (!fight.swinging || now < fight.ends_at) return false;
        fight.swinging = false;
        fight.struck.clear();
        fight.lunges.clear();
        fight.windows.clear();
        fight.lands_index.clear();
        fight.tail_effect_owed = false;
        fight.branch_jump_owed = false;
        fight.extra_branch_jumps.clear();
        return true;
    }

    /// A swing whose target is gone: nothing more of it lands, and the
    /// animation runs to its end all the same.
    ///
    /// The use is not cancelled, because the client is playing it and every
    /// use retail sends is closed by an update rather than dropped -- so
    /// `swing_over` still comes round and still reports it. What changes is
    /// only that no landing still to come falls: every one of them is
    /// dropped, not only the next.
    void drop_swing(uint64_t actor) {
        auto& fight = fights_[actor];
        if (!fight.swinging) return;
        fight.lands_at.clear();
        fight.lands_index.clear();
        fight.struck.clear();
        fight.lunges.clear();
        fight.windows.clear();
        fight.tail_effect_owed = false;
        fight.branch_jump_owed = false;
        fight.extra_branch_jumps.clear();
    }

    /// A swing a hard lock (a stun, a trip) cut short (#834): nothing more of
    /// it lands and it is over now, so the use's end goes out this tick. Retail
    /// ends a locked creature's use in the very packet its CrowdControlState
    /// arrives, and a blow not yet fallen never falls (17 of 17 locks in the
    /// protocol observations; docs/creature-ai.md, "A lock cuts a swing short").
    void cut_swing(uint64_t actor, Clock::time_point now) {
        auto& fight = fights_[actor];
        if (!fight.swinging) return;
        drop_swing(actor);
        fight.ends_at = now;
        fight.free_at = std::min(fight.free_at, now);
    }

private:
    /// An emptied map's first entry: the soft claim, and the fight's clock.
    static void claim(NpcFight& fight, const std::string& key, Clock::time_point now) {
        fight.claimed = key;
        fight.began = now.time_since_epoch().count() ? now : Clock::now();
        // A new fight rolls its initial cooldowns afresh, as retail's
        // Aggroed state rolls them on entry.
        fight.rolls.clear();
        fight.season.reset();
        // A commander starts its kit afresh: Phase 1, sequence 0, its Teleport owed (ST_Ancient_One's Combat
        // Initialization).
        fight.flags.clear();
        fight.fixate_target.clear();
        fight.kit = {};
        fight.dragon = {};   // Firebrand: Idle's and Combat Initialization's blackboard, read on its first tick
        // ... and a plan with phases its main phase (ST_GiantCyclops's MainPhase, selected when Combat is entered).
        fight.phase = 0;
        fight.phase_began = {};
    }

    void prune_actor(uint64_t actor, NpcFight& fight, const NpcIntelligence& temper,
                     double npc_x, double npc_y, double npc_z,
                     const std::vector<Contender>& world, double hold_within_cm) {
        for (auto it = fight.hate.begin(); it != fight.hate.end();) {
            const auto who = std::find_if(world.begin(), world.end(),
                                          [&](const Contender& one) { return one.key == it->first; });
            const bool keep = temper.read && who != world.end() && who->alive &&
                              within_hate_reach(npc_x, npc_y, npc_z, *who, hold_within_cm);
            if (keep) {
                ++it;
            } else {
                hate_index_.remove(actor, it->first);
                it = fight.hate.erase(it);
            }
        }
        if (fight.hate.empty()) {
            fight.target.clear();
            fight.forced.clear();
            fight.claimed.clear();
            fight.fixate_target.clear();
        }
    }

    std::map<uint64_t, NpcFight> fights_;
    HateReverseIndex hate_index_;
    // Who each creature does not notice, and until when (`ignore_noticing`).
    // Kept apart from `fights_` so the leash reset that forgets a fight
    // (`forget`) does not forget an evade with it.
    std::map<uint64_t, std::map<std::string, Clock::time_point>> unnoticed_;
};
}
