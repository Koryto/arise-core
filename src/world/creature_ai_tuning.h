#pragma once
// This server's own switches for how a creature moves and gives up
// (config/creature-ai.json; docs/creature-ai.md): that it stays on ground
// somebody has stood on, follows where a player walked rather than a
// straight line through a wall, measures its reach in three dimensions,
// gives up on -- evades -- a player it cannot reach or never touches, walks
// back along its own footsteps, and is never left at partial health. Since
// creature AI hotfix 2, also each of the retail rules that replaced the
// server's shared numbers: who it notices and how (`notice`), whom it
// targets (`targeting`), friends joining a fight (`social`), its StateTree's
// own attacks (`attacks`), chase (`chase`) and leash (`leash`), NPC health
// regeneration (`heal.regeneration`), and that it is drawn gliding rather
// than jumping from one update to the next (`smoothing`).
//
// Every retail switch defaults ON and every one switched OFF puts back the
// code path the server had before it existed (net/game_server/npc_movement.inl,
// npc_attacks.inl); the server's own rules retail does not have -- the
// no-contact evade, the ignore after an evade, the 20 s give-up -- default
// OFF. A missing file is the defaults, a malformed one is the defaults with
// a warning, and a key the file leaves out keeps its default: the
// PlotsTuning::load shape (features/plots/data/plots_tuning.cpp).
//
// Where each number comes from is docs/creature-ai.md's; the short version
// is beside each field. Nothing here knows about the server: the loader
// reads JSON into plain numbers, and the rules that use them are handed
// their own small structs (`chase_rule`, `trail_rule`, `ground_rule`,
// `evade_rule`, `footstep_rule`), so a test builds a rule without a file.
#include "world/contender_ground.h"
#include "world/ground_trail.h"
#include "world/line_of_sight.h"
#include "world/npc_evade.h"
#include "world/npc_footsteps.h"
#include "world/npc_ground_chase.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace aoc::world {

struct CreatureAiTuning {
    /// A creature's height changes only between floors somebody has stood
    /// on (world/npc_ground_chase.h).
    struct Grounding {
        bool enabled = true;
        // UE's own CharacterMovement MaxStepHeight is 45; NPCPawn's
        // AgentStepHeight of 200 is a navmesh-build number, too generous
        // with no navmesh behind it.
        double step_height_cm = 50;
        // How much a blind straight hop (ground nobody walked) may rise or
        // fall per cm it covers, and at most in all.
        double blind_grade = 0.25;
        double blind_rise_max_cm = 250;
        // A jump shorter than this keeps the floor it left.
        double airborne_grace_seconds = 1.5;
        // A live position farther than this from the last grounded move has
        // moved without one (a mount): its floor is not known.
        double standing_match_cm = 300;
        // A rider within this of a creature's own floor is ridden after.
        double mounted_band_cm = 250;
        // A rider off the heights file's ground is on a floor while the
        // mount's own moves walk, or for a jump's grace while they fall
        // (world/contender_ground.h; Discord bug #16). Off: only within
        // `mounted_band_cm` of the heights file's ground, as before -- no
        // rider noticed on a bridge, in a town or anywhere with no heights.
        bool rider_by_movement_mode = true;
    };
    /// The player's own grounded trail, and a chase along it
    /// (world/ground_trail.h, world/npc_ground_chase.h).
    struct TrailChase {
        bool enabled = true;
        double spacing_cm = 50;
        double rise_cm = 20;
        // UE's walkable floor is 44.765 degrees: a rise of about one per one.
        double walk_grade = 1.0;
        double break_drop_cm = 50;
        double break_gap_cm = 1500;
        std::size_t limit_points = 512;
        // Within this a creature with no walked way to a target goes up to
        // them with its height held (`Approach`), rather than standing.
        double direct_cm = 300;
        // The longest straight hop onto a player's trail: the old notice cap,
        // NpcAggro::kNoticeLimitCm.
        double blind_hop_cm = 1500;
        // A target whose floor a blind hop could step to is gone at straight
        // however far off they stand, when no walked ground of theirs joins
        // the creature's own (SERVER, hotfix 2 stage 3 M4, pulled forward:
        // with the notice reaching 20 m and an unreachable target leashing
        // the whole creature, a player noticed past `blind_hop_cm` who had
        // walked nowhere near it left it standing until it leashed).
        bool straight_without_walked_way = true;
        // A trail ahead more than this many times the straight line to the
        // target, and more than `blind_hop_cm` longer than it, is gone
        // straight on a floor a blind hop could step to (SERVER, stage 3 M4:
        // a goblin followed 187 m of a kiting player's loop to them 19.9 m
        // away). 0 is off.
        double max_detour_ratio = 2.0;
        // A player's capsule (22 cm) and a creature's default body (34),
        // rounded.
        double corridor_cm = 60;
        double waypoint_reached_cm = 60;
        std::size_t lookahead_points = 64;
    };
    /// Retail's NavAbuseCheck partial-path timer, and this server's own
    /// no-contact limit (world/npc_evade.h). Since hotfix 2 the unreachable
    /// clock leashes the whole creature (`leash.nav_abuse_leashes`) and the
    /// no-contact clock and the ignore after an evade are off: retail has
    /// neither.
    struct Evade {
        bool enabled = true;
        double unreachable_seconds = 5.0;
        double unreachable_decay_per_second = 0.25;
        bool no_contact_enabled = false;
        double no_contact_seconds = 15.0;
        double ignore_after_seconds = 0.0;
    };
    /// The leash walk and the walk home retrace the creature's own steps
    /// (world/npc_footsteps.h). NpcBrain::kTrailSpacingCm is 100 too. Its pace
    /// is the tree's own SpeedModifier x MaxRunSpeed (`tree_speed`; 1.0 for
    /// nearly every tree, 2.0 for the bear) or, off, the playtest brain's
    /// `legacy_speed_factor`.
    struct LeashWalk {
        bool along_footsteps = true;
        double footstep_spacing_cm = 100;
        std::size_t footstep_limit = 256;
        bool tree_speed = true;
        double legacy_speed_factor = 1.5;
    };
    /// Creatures that walk out of combat (world/ambient_walk.h, docs/creature-ambient-walk.md): a creature a connection has
    /// open and whose placement wanders walks from point to point round its spawn and stands between. "ambient_walk":
    /// {"enabled"}. Off, nothing of it runs at all: no catalog is read, no creature is registered, no walk is stepped.
    struct AmbientWalk {
        bool enabled = true;
    };
    /// Health is never left partial once a fight is over; and NPC
    /// HealthRegeneration ticks in and out of combat (`regeneration`).
    struct Heal {
        bool on_walk_home = true;
        bool on_let_go = true;
        bool regeneration = true;
    };
    /// Whom a creature notices unprovoked (world/npc_perception.h;
    /// docs/creature-ai.md, "Notice"). Its "ignore_airborne" key is the
    /// top-level `ignore_airborne` below.
    struct Notice {
        // Retail's sight cone and hearing (client_routine), 3D. Off: the flat
        // AggroRadius all round, with the old vertical rule.
        bool retail_senses = true;
        // The spawn's own AggroRadius where its population data overrides the
        // class's (design/population-placements.json aggro_radius_overrides:
        // the population asset's, else the instance's; ApplyPopulationRecordData
        // protocol-ref) -- 0 for most of the starting areas'
        // creatures, which then notice nobody and fight only when hit. Off:
        // the class's AggroRadius for every creature.
        bool spawn_override = true;
        // Optional server switch (off by default to keep retail verbatim): when
        // true, a spawn AggroRadius override of 0 falls back to the class's
        // AggroRadius while positive overrides (e.g. 250 cm, 800 cm) still apply.
        bool ignore_zero_spawn_override = false;
        // Optional server switch (off by default to keep retail verbatim, docs/creature-ai.md, "Notice"):
        // population regions (NpcPlacement::region) whose spawns ignore an override of 0
        // exactly as `ignore_zero_spawn_override` makes every spawn do, so
        // their creatures notice at their class's radius; a positive override
        // and every other region stay. Empty by default (owner decision 2026-12-11, #1905:
        // "es muss einfach wirklich retail sein"); formerly listed RVR_Aelan_Ruins_Upper.
        std::vector<std::string> ignore_zero_override_regions{};
        // AggroRadius x the class's level curve (L1 0.1, L2 0.631, L3+ 1.0).
        bool level_curve = true;
        // The level the curve is read at is the population set's own
        // override, rolled once per spawn, where the set has one.
        bool use_set_level = true;
        // Players gathered every PCDetectionInterval (2 s), only those tested.
        bool detection_interval = true;
        // A gather lists a player the creature does not know yet only if its
        // whole test -- senses, line of sight, stealth -- passes then, and
        // knows them from then on (KnownCharacters; detect_loop
        // protocol-ref): a first notice only on its 2 s beat,
        // never at the edge of its radius. Off: every player within reach is
        // listed and tested every scan (aggro calibration C1).
        bool gather_perceives = true;
        // Nobody new noticed while the hate map holds anybody.
        bool not_while_fighting = true;
        // A cap on the adjusted radius; 0 none. The old flat cap was 1500.
        double cap_cm = 0;
    };
    /// How the target is picked (world/npc_aggro.h, `ChooseRule`).
    struct Targeting {
        // Threat in one column (max(damage, damage x ThreatMod) per hit, 10
        // for a noticed player) and the soft claim; off: the summed columns
        // and the ThreatCooldownPeriod hold.
        bool soft_claim = true;
    };
    /// Idle friends within AggroProximityLinkRadius join a fight
    /// (docs/creature-ai.md, "Social").
    struct Social {
        bool enabled = true;
    };
    /// A creature whose tree looks before it fights (world/npc_alert.h, #1829: the bear's rear-up and creep, the
    /// spider's circling) does so when a notice began the fight; off, it fights at once, as before.
    struct Alert {
        bool enabled = true;
    };
    /// What a creature swings and when (abilities/npc_attack_plan.h).
    struct Attacks {
        // Its StateTree plan's options, gates and order; off: the legacy
        // rotation cycle.
        bool tree_plans = true;
        // An option's AoCSTC_AngleCheck is asked (it turns to face first).
        bool facing_gate = true;
        // Cooldowns armed when a swing ends, not when it is thrown.
        bool cooldown_after_swing = true;
        // A swing stops the creature's chase only where its tree's
        // UseAbility says bShouldStopMovement (the wolf's Bite, the raider's
        // Strike, the goblin's RockThrow); the goblin's swings walk on
        // (stage 3 M3). Off: every swing stops it, as the legacy rotation's do.
        bool stop_per_ability = true;
        // An option whose ability lands no blow, but one of whose follow-ups
        // does, plays its montage and goes on into it -- the bear's RearUp
        // into its Pound (abilities/npc_attack_catalog.h `resolve_motion`;
        // review of hotfix 2, finding 1). Off: never chosen, and its
        // follow-ups never run.
        bool motion_only = true;
        // An ability the plan dropped for a gate the generator does not read,
        // and that the class's legacy rotation throws under a timer, stays on
        // that timer, under what could be read of its gates
        // (abilities/npc_attack_plan.h `keep_legacy_timers`; finding 1). Off:
        // dropped.
        bool legacy_timers = true;
        // A plan whose option swings at any range on every free tick, or none
        // of whose options asks distance, is refused and the class keeps its
        // legacy rotation (`plan_unsound`; finding 4). Off: every plan whose
        // options swing is fought by.
        bool refuse_unsound = true;
        // An option that deals no damage and puts on its creature an effect
        // with no end, which only an ability its tree casts in a state a
        // transition enters takes off, is not chosen: the server does not run
        // that transition, so the effect would never come off (the scorpions'
        // Bury -> Scorpion_Buried, left by Unbury/UnburyLeap; #1545,
        // abilities/npc_attack_plan.h `build_class_plan`). Off: chosen, as
        // before, and the effect stays on.
        bool refuse_stuck_stances = true;
        // A cooldown its tree rolls each time (`NpcPlanArm::roll`; round 2,
        // W9: the Sickly Goblin's BasicMelee 1.5-2.0 s) is drawn from its
        // range when armed. Off: its mean, always.
        bool rolled_cooldowns = true;
        // A hit that moves no Health of its own lands the damage of the
        // first hit it fires in turn that does (`HitsIds` -> `recursive`, at
        // most three deep), and both are confirmed: the Clay Dunzenkell
        // mages' ChainShock -> ChainShockBounce (round 2, stage 1.3; retail
        // c024). Off: such a hit does not resolve, as before.
        bool recursive_damage = true;
        // A montage's hit windows (`UAoCAnimNotifyState_AbilityHit`) land
        // as blows: 67 creature abilities land only through one -- the
        // goblins' headbutts, the plant monsters' PollenSwipe, the ram's and
        // the beetle's charges (round 2, stage 2.2). A window strikes each
        // target once, on the first tick it stands in the window's volume,
        // and again after each reset its interval marks. Off: such an
        // ability does not resolve, as before.
        bool hit_windows = true;
        // A blow whose hit names a volume -- a box, sphere, capsule or cone
        // in the creature's own frame -- lands on a player standing in it
        // when it falls, at the creature's facing then, not by distance:
        // a step sideways out of the raider's HeavySlash box escapes it, its
        // LeapStrike's 3 m sphere does not (round 2, stage 2.3). A hit with no
        // volume (General_SingleTarget: Wolf_Bite, Bear_Bite) lands as its
        // record's bCheckValidity says (`lock_on_validity`), and one whose
        // option is allowed to start farther out than its volume reaches
        // (`volume_slack_cm`) lands by its distance as before:
        // root motion this server does not play carries it there. Off: the
        // centre or edge distance and the one struck target, as before.
        bool hit_volumes = true;
        // How much farther than its volume reaches an option may start a
        // swing and still be landed by the volume (centimetres, edge to edge).
        double volume_slack_cm = 100;
        // Abilities dealt by their volume where the creature stands whatever
        // their option's gate (`volume_slack_cm` notwithstanding): the gate
        // is reached by an earlier state of the same tree sequence that this
        // server does not play, or by the chase walking on through the swing,
        // not by the swing's own root motion. The
        // Arcane plants' Ring of Apnea: its "Special Attacks" gate of 1800 cm
        // is the one its Blink To Location (a VEL_RelativeClicked lunge, left
        // unmoved) goes by; the ring has no lunge of its own and falls in its
        // hit's volume, a 450 cm sphere centred 400 cm ahead (#1357). Empty:
        // each is landed by distance again, within its gate all round.
        // The Cultists' Rotten Eruption (#1463): its option's gate is the
        // 1500 cm its "Move Into Range" state arrives at, its hit's volume a
        // 200 cm sphere at the caster (design/ability-aim.json: mode self,
        // design/ability-targeting.json: RottenEruptionAoE_Targeting). By
        // distance it struck the aimed player alone anywhere within 1500 cm.
        // The Reapers' Guillotine and Slice (#1720): their options' gate is
        // 800 cm, their hits' volume a box 100 cm ahead reaching 250 cm
        // (SkeletonReaper_Guillotine/_Slice_Targeting), no lunge, and their
        // UseAbility does not stop movement: the chase walks on through the
        // ~2.1-2.25 s wind-up to its 200 cm arrival, so the box falls where the
        // Reaper has walked to. By distance they struck the aimed player
        // anywhere within 800 cm edge to edge, behind the Reaper included.
        std::vector<std::string> dealt_in_place{"PlantMonster_Arcane_RingofApnea", "BloodCultist_RottenEruption",
                                                "SkeletonReaper_Guillotine", "SkeletonReaper_Slice"};
        // A blow with a volume strikes every hostile living player in it who
        // can see the creature, not only the one it was aimed at, up to its
        // hit's caps (MaxTargetsPerHit, MaxHitsPerTarget, MaxHitsGlobally);
        // and each hit's own ApplicationRequirements is asked of each target
        // with the creature as instigator -- facing (GetAngleBetween), elite
        // rank, the effects on either (round 2, stage 2.4). A requirement this
        // server cannot evaluate lets the blow land, as it always did, and is
        // said once. Off: the one struck target and no requirement.
        bool multi_target = true;
        // A charge -- its name or its window's targeting record says Charge,
        // Rampage, Dash, Rush, Lunge or Rolling, and its montage has no lunge
        // window of its own -- moves the creature toward where its target
        // stood when the swing began, through each of its hit windows, at
        // what it takes to get there by the window's end, stopping at the
        // target's edge or a structure (round 2, stage 2.7; root motion
        // INFERRED). Off: it stands where it swung.
        bool charge_travel = true;
        // A held creature ability -- its record says `held`, and its montage
        // waits in a loop section for a jump to its resume section
        // (design/ability-cast-sections.json) -- is told to jump there when
        // this server's own clock reaches that point, the use's item again
        // with its montage, `MontagePosition` and `bMayJumpToPosition`, the
        // shape the server's jump of a player's held use has
        // (`aoc::net::branch_jump_item`). The raptor's Raptor_ChargeBite
        // then plays its Release and bite where its blow falls, rather than
        // looping its charge until the use ends (#1031). Off: no jump, the
        // client loops the section until the use's end.
        bool release_held = true;
        // A swing whose lunge rows carry the generator's root-motion mark
        // (`NpcSwing::root_motion()`) has the creature's movement updates
        // carry ACharacter::RepRootMotion while its montage plays
        // (net/npc/npc_root_motion_feed.h; docs/creature-lunges.md, "Root
        // motion on the wire"). Off: no update carries the block.
        bool root_motion_wire = true;
        // A StateTree plan's shot whose projectile's hit -- and every hit it
        // fires in turn -- moves no Health, but which spawns a zone that
        // does, resolves: its landing is bare and the zone it leaves deals
        // the damage (`NpcAttackCatalog::resolve_shot`, `NpcSwingLanding::
        // zone`). The goblin shamans' Oozing Bomb: the ten ST_GoblinShaman
        // classes, the Gravehide Druid among them, stand off and throw it
        // (bug 3, 2026-10-28). A legacy rotation's timers ask it too, so a plan
        // keeps such a timer for an ability it dropped (the Zombie Scholars'
        // PlagueVomit); on a creature the zone stands and its arrival hit is
        // the blow (`NpcAttackCatalog::zone_arrival`). Off: such a shot is
        // refused, and a plan with no other swing keeps its legacy rotation --
        // the druid's Bludgeon.
        bool zone_shots = true;
        // A blow with no volume -- a lock-on on the one it was aimed at
        // (General_SingleTarget: Wolf_Bite, Bear_Bite, Raven_Peck) -- lands
        // as its targeting record's bCheckValidity says, as a player's lock-on
        // does (`land_on_self`): a record that checks lands within its own
        // ValidDistance (Raven_Peck_Targeting 2000 cm), one that does not
        // (Wolf_Bite_Targeting) lands on its target wherever the swing's
        // wind-up let them go. A rider or a runner moving off at a mount's
        // pace was out of the swing's gate by the time it fell, and was never
        // struck at all (#1056). Off: within the option's own gate edge to
        // edge when the blow falls, as before.
        bool lock_on_validity = true;
        // Maximum extra distance beyond a lock-on swing's option gate (edge to
        // edge, plus both radii) that the blow may still land at when its
        // notify falls (#1385). Preserves #1056 wind-up hits on moving riders
        // (~300-350 cm of travel at 700 cm/s) while preventing 20 m
        // (`Raven_Peck_Targeting` ValidDistance 2000 cm) or infinite-range
        // (`check_validity: false`, e.g. `Raven_Blood_Peck`, `Wolf_Bite`) hits
        // after the target runs away. 0 disables the cap.
        double lock_on_max_grace_cm = 400;
        // A swing whose lunge homes on its target (VEL_RelativeTarget, not a
        // charge's fixed point) is cut when its window opens with the target
        // farther, centre to centre, than its option's gate plus both radii
        // and `lock_on_max_grace_cm` -- the cap #1385 put on lock-on blows
        // (`abilities::lock_on_max_distance_cm`). Raven_Raid's lunge is
        // constant-time, so it reached a target anywhere within 0.4 s and its
        // sphere struck one who had ridden 20 m off during the 2 s wind-up
        // (#1655). Off: the lunge follows its target any distance.
        bool lunge_within_reach = true;
        // A creature's PROJECTILE_HomingArcing shot whose DesiredAngularSpeed
        // is 0 (GoblinShaman_OozingBomb, _FireBomb, Zombie_PlagueVomit; 25 creature
        // abilities, design/projectile-records.json) is thrown at the spot its
        // target stands on as it leaves the hand, not at the target: it hits
        // only within its collision radius plus the capsule of that spot, and
        // a bomb that misses still leaves its ground there (#1788). INFERRED:
        // no dump says what a homing type with no steering does; the players'
        // retail account is that these land where they stood as the cast
        // ended. Off: they home onto the target, as they did.
        bool arcing_at_spot = true;
    };
    /// What a creature's hit does besides its damage (round 2, stages 2.5-2.7;
    /// net/effect_engine.h `land_from_creature`). Each switch on is retail's;
    /// off is this server's old blow, damage alone.
    struct CreatureEffects {
        // A blow that hits or is blocked -- not one that misses -- applies its
        // hit's effects to the struck player, modifies and removes theirs,
        // fires its recursive hits on them and puts its own
        // EffectsAppliedToSelf on the creature; a hit that only applies
        // effects (Mycellette's knock) lands them, confirmed bare.
        bool on_hit = true;
        // A hit for the creature alone (Minotaur_Berserker_BloodFury_Hit,
        // the rally's buff) lands on the creature, and a plan option made
        // only of such hits is thrown.
        bool self = true;
        // An effect a creature put on a player ticks: its tick hits deal the
        // creature's damage, unrolled, confirmed to the player (Bear_Bite's
        // bleed at +3 and +6 s).
        bool dots = true;
        // Crowd control -- a knockdown, a stun, a knockback, a snare -- goes
        // on a player as any other effect, the CurrentEffects item alone
        // (whether the client plays it from that is the live check). Off:
        // kept off players.
        bool cc_on_players = true;
        // A creature's own standing effect whose tick (a hit for the creature
        // alone) recurses into a hit for the enemy through an area -- an aura:
        // FireSkeleton_BlazingAura_Buff's 400 cm sphere every 2 s -- lands that
        // hit on every player standing in the area, as the creature's tick
        // (#1325). Off: the aura stands and deals nothing, as before.
        bool aura_ticks = true;
    };
    /// How it chases (world/npc_ground_chase.h).
    struct Chase {
        // Stop at the tree's own ArrivalDistance, edge to edge; off: 0.8 of
        // one centre reach.
        bool tree_arrival = true;
        // MaxRunSpeed x the tree's SpeedMultiplierExpression.
        bool tree_speed = true;
        // A chase that reaches its stop parks -- one stop, its walker kept --
        // rather than stopping, being erased and starting again the next
        // tick (retail's MoveToTarget runs on at its arrival; stage 3 M2).
        bool park_at_arrival = true;
        // How far past its stop its target must move before a parked chase
        // runs again (SERVER).
        double resume_beyond_cm = 25;
        // A chase whose target draws away keeps pace with it at its stop
        // rather than arriving, stopping and running again 25 cm later
        // (world/npc_walk.h `NpcWalk::follow`; review of hotfix 2, finding
        // 2); it stops once its target has held still `follow_settle_s`.
        // Off: it arrives and parks at every stop it reaches.
        bool follow = true;
        double follow_settle_s = 0.15;
        // How fast a creature standing in a fight turns to face its target,
        // degrees a second (world/npc_turn.h; aggro calibration C4): its tree
        // turns with AoC Rotate To (RotationSpeed x DeltaTime a frame at
        // most, protocol-ref), and its chase faces its movement at the
        // CharacterMovement's 360 deg/s (UE's default RotationRate, INFERRED;
        // here on the spot, SERVER). A swing begins only inside its option's
        // AngleCheck (`attacks.facing_gate`), a legacy rotation's inside 45
        // degrees. 0: it turns at once, the server before.
        double turn_rate_deg_s = 360;
        // While an option is chosen and its swing plays, it turns at that
        // option's own Rotate To speed (`turn_deg_s` in the plan: the goblin's
        // basic melee 1 deg/s -- the task's default -- the wolf's Bite and the
        // raider's Strike 360), and not at all where its state has none. Off:
        // every turn at `turn_rate_deg_s`.
        bool tree_turn_rate = true;
        // A chase's last stop turned round its target, clear of the other
        // creatures fighting the same one (world/chase_separation.h, #1492):
        // this server's stand-in for retail's RVO avoidance (NPCPawn
        // bUseRVOAvoidance, AgentRadius 50). Off: every chaser stops on the
        // one spot its approach leads to.
        bool separation = true;
    };
    /// The whole-creature leash (world/npc_leash.h; docs/creature-leash.md).
    struct Leash {
        // The class's own LeashDistance (held to `cap_cm` when that is set);
        // off: the playtest brain's 6000 cm cap, whatever `cap_cm` says.
        bool class_distance = true;
        // The population asset's own LeashRadius where CacheDB t229 sets
        // bOverrideLeashRadius (design/population-placements.json
        // leash_radius_overrides). Off: every creature uses its class's.
        bool spawn_override = true;
        // Minimum population-asset LeashRadius override honoured (cm); 0 honours
        // every override verbatim (strict retail). CacheDB t229 sets
        // bOverrideLeashRadius=true, LeashRadius=2500 on the four 2*/3* Goblin
        // Shaman assets (53 world.json spawns, including all 36 Gravehide Druids
        // in Oakenbane Keep), shorter than player ranged pull distances
        // (design/ability-aim.json: Longbow/Ranger 3500 cm, Shortbow/Wand/Book/
        // Orb/Spellstaff/Tank_Taunt/Bolas 3000 cm, top spells 4000 cm). With
        // ST_GoblinShaman's 0.0 s leash delay and PastTarget gate, any hit from
        // >25 m commits an instant 0.0 m leash reset in place (#2001). Overrides
        // below this floor fall back to the class's LeashDistance (14000 cm),
        // while larger overrides (8000, 10000, 20000 cm) still apply.
        double min_spawn_override_cm = 4000.0;
        double cap_cm = 0;
        // The tree's own LeashTransition delay; off: 0.1 s for every class.
        bool tree_delay = true;
        // The unreachable clock leashes the whole creature; off: it drops
        // the one target and ignores it (`evade.ignore_after_seconds`).
        bool nav_abuse_leashes = true;
        // A tree whose leash goes to its SpawnLocation (the bog brutes)
        // walks to its placement.
        bool tree_location = true;
        // The tree's own reset on arrival: full health and the hate map
        // forgotten unless the tree says otherwise.
        bool tree_reset = true;
    };
    /// The playtest brain's 20 s give-up (`NpcAggro::give_up`); off by
    /// default: retail has none.
    struct GiveUp {
        bool enabled = false;
        double seconds = 20.0;
    };
    /// What the client smooths a moving creature by. `server_time` stamps
    /// every update of a fight's own walks, stops and turns with handle 31,
    /// `ReplicatedServerLastTransformUpdateTimeStamp`, as retail stamps 6067
    /// of its 6124 NPC movement updates; without it the client's Linear
    /// smoothing has no time between two updates and draws each one where it
    /// lands (docs/creature-ai.md, "Smoothing").
    struct Smoothing {
        bool server_time = true;
    };
    /// How a creature's blow on a player is computed (abilities/npc_damage.h;
    /// docs/creatures-fight-back.md, "The damage formula"). Each switch on is
    /// retail's; off is this server's old blow.
    struct Damage {
        /// PowerMult -- for a creature its rank's damage boost at its level --
        /// and DamageMult, the school's PowerMult and the additive multipliers.
        bool power_mult = true;
        /// The hit's own Element tag picks the school, and an
        /// ability.Physical/MagicalScalingOverride the power's; off is the
        /// larger power, and that power's mitigation.
        bool school_by_element = true;
        /// Miss, critical and passive block, each rolled from the game's
        /// Universal*Chance formula.
        bool rolls = true;
        /// The blow as computed, fractions and all; off rounds it to a whole
        /// number of at least one.
        bool fractional = true;
    };
    /// The structures on the landscape (world/structure_collision.h): every
    /// spawn stands on a floor a creature can stand on, and every step of a
    /// creature's walks goes over the floors the landscape and the structures
    /// make and never into a solid (world/creature_ground.h;
    /// docs/structure-collision.md, "Wired in"). Off: the landscape's heights
    /// alone, as before.
    struct Collision {
        bool enabled = true;
        /// Stopped short, a step slides along what is in its way when that
        /// carries it on (SERVER).
        bool slide = true;
        /// A walk that goes nowhere -- stuck against a wall, or stalled in a
        /// corner -- is a target it cannot reach: retail's NavAbuse clock, the
        /// leash after `evade.unreachable_seconds`.
        bool stuck_unreachable = true;
        /// Only the rocks retail's own navmesh sees (`kNavRelevant`): its
        /// creatures walk through the 1,370 blocking cave rocks and
        /// stalagmites it does not. Off: never inside any of them.
        bool navmesh_only = false;
        /// How far across a spawn point looks for a floor to stand on.
        double spawn_search_cm = 1000;
        /// A walk home or a leash walk stuck this long stands the creature
        /// where it was going (SERVER: nothing else would bring it home).
        double stuck_home_seconds = 5.0;
        /// Non-aquatic Land spawns whose capsule centre lies more than this far beneath a
        /// WaterPPV_C swim or sea surface (outside AntiWaterVolume and caves) are excluded at
        /// population load (world/water_spawn_filter.h, #1855). 0: off.
        double exclude_submerged_cm = 50.0;
    };
    /// Which creatures the AI's notice scan looks at (SERVER, for the
    /// combat tick's budget). A creature with no player within its senses can
    /// notice nobody whatever else it is asked, so with `near_players_only`
    /// the scan asks only those within the farthest sense any creature has,
    /// plus `margin_cm`, of a player -- and every creature already in a fight
    /// or on a walk -- rather than every creature in the world: the same
    /// answers at a fraction of the cost. Retail runs a creature's AI only
    /// where its spawner is active near players. Off: every creature, every
    /// scan.
    struct Activity {
        bool near_players_only = true;
        double margin_cm = 2000;
    };
    /// Line of sight (world/line_of_sight.h; docs/creature-ai.md, "Round 2:
    /// line of sight"): retail's IsWithinLineOfSight over the heights file and
    /// the structure collision, asked where retail asks it. Each use is a
    /// switch; `enabled` off is none of them, the server before it, where a
    /// creature saw through everything. With neither file loaded it sees
    /// through everything anyway.
    struct Sight {
        bool enabled = true;
        /// A creature notices only a player it sees, heard or seen (retail
        /// ANDs the test after its senses, protocol-ref).
        bool notice = true;
        /// A friend joins a fight only if it sees the creature fighting
        /// (protocol-ref).
        bool social = true;
        /// An option's STC_HasLineOfSight_C gate is asked: its target in
        /// sight, or out of it (Inverse), on Visibility or WorldStatic.
        bool options = true;
        /// An ability whose record sets bCheckTargetValidity and
        /// bPerformLoSCheck is not used at a target its caster cannot see
        /// (design/ability-los.json; an uncached test, protocol-ref).
        bool at_use = true;
        /// A hit whose targeting record asks it -- a volume's bEnableLOSCheck,
        /// or a lock-on's validity and line of sight -- misses a player who
        /// does not see the creature when it lands (protocol-ref).
        bool on_hit = true;
        /// A chase with bCheckLOSAtArrival arrives only in sight; out of it,
        /// it closes on to its MinDistanceIfNoLoS (protocol-ref).
        bool chase_arrival = true;
        /// LineOfSightTimeTolerance and LineOfSightCleanupTime.
        double cache_s = 2.0;
        double cleanup_s = 30.0;
        /// The landscape sampled this often along a trace, and how far under
        /// its surface a point must be to be under it (SERVER).
        double terrain_step_cm = 100.0;
        double terrain_tolerance_cm = 25.0;
        /// BaseEyeHeight, and the capsule-top retry's reach to a pawn and to
        /// a capsule root.
        double eye_height_cm = 64.0;
        double pawn_retry_cm = 8000.0;
        double capsule_retry_cm = 2000.0;
        /// Visibility passes a BlockingVolume (INFERRED: its InvisibleWall
        /// profile ignores the channel).
        bool skip_blocking_volumes = true;

        /// Whether the use `use` is asked at all.
        bool asks(bool use) const { return enabled && use; }
        /// The numbers a trace is made with.
        LosOptions los() const {
            LosOptions o;
            o.eye_height_cm = eye_height_cm;
            o.pawn_retry_cm = pawn_retry_cm;
            o.capsule_retry_cm = capsule_retry_cm;
            o.terrain_step_cm = terrain_step_cm;
            o.terrain_tolerance_cm = terrain_tolerance_cm;
            o.skip_blocking_volumes = skip_blocking_volumes;
            return o;
        }
    };

    /// A population creature's respawn (round 2, stage 4; world/population_slots.h,
    /// docs/creature-ai.md "Round 2: respawn"). Retail's respawn is a new
    /// actor, on a channel and a NetGUID block of its own, standing up its
    /// respawn time after the death while the corpse still lies; the corpse
    /// keeps its own clock and closes Destroyed (SEEN, the Feb 7 guard
    /// capture). Off: the server before, one actor per point, standing back
    /// up in place once its corpse has gone.
    struct Respawn {
        bool independent_of_corpse = true;
        /// A placement the population tags a boss keeps its corpse a boss's
        /// times: 20 s after it is emptied, public at 120 s, gone at 240 s
        /// (GameConstants [154]/[192]/[193], SEEN; that the population's tag
        /// is what retail's boss test reads is INFERRED). Off: every corpse
        /// keeps the ordinary 4/60/120 s.
        bool boss_corpse_times = true;
        /// Whether a respawn may change a slot's kind, huntable or not (docs/monster-population.md, "A slot keeps
        /// its kind"). Off: the kind is the one the load's roll gave the slot, under the hunt_share live rate now,
        /// and only which creature of that kind stands is drawn again -- a slot whose huntable is never harvested
        /// no longer drifts to huntable while its combat creatures are killed. On (the default since 2026-11-25, the
        /// operator's "alles muss dynamisch gewürfelt werden", "Hunting mix"): drawn anew over all of them, so a slot
        /// whose huntables are harvested turns ordinary and one whose ordinary creatures are killed turns huntable
        /// again. Retail's respawn draw is not captured either way.
        bool redraw_kind = true;
        /// How far apart two population points on one floor stand at least, cm: a point closer to one placed before
        /// it moves onto a ring round itself, on its own floor (world::space_population, at load; every respawn
        /// stands on its point). 0: off. Our tuning, not retail's: its points stand where the design put them.
        double spacing_cm = 200;
    };

    /// Guards and creatures fighting each other (docs/creature-ai.md,
    /// "Guards"; the guard brief). Retail runs one component for both: an
    /// NPC gather every NPCDetectionInterval (10 s; 2 s while fighting or
    /// for 10 s after spotting a hostile), IsEnemy through the alignment
    /// context walk and the ordinary notice test put a creature on a guard's
    /// hate map, as does an enemy hit on a friendly player the guard protects
    /// (bProtectFriendlyPlayers); the guard fights it with its own tree, and
    /// its blow is the retail formula on its Overtuned stat list (x10 on 39
    /// combat ratings) with NPC_LevelPenalty_Dmg -- -2361.573 on a 72.99 HP
    /// Sickly Goblin in the Feb 7 capture. Off (`enabled`): no creature
    /// fights another, as before.
    struct Guards {
        bool enabled = true;
        /// Who fights creatures: "guards" -- a class whose lineage detects
        /// NPCs, is an enemy of some creature and is a Guard_* relationship
        /// to a plain player, computed from the data -- or "all", retail's
        /// rule for every NPC (the cows and the friendly goblins too, never
        /// seen fighting in a capture: INFERRED, off).
        std::string scope = "guards";
        /// The relationship lookup walks the source's alignment context
        /// first (protocol-ref; world/relationships.h). Off: container order,
        /// and a guard is Agnostic to every creature.
        bool context_walk = true;
        /// A fighter's NPC gather and notice (brief 4.2-4.3).
        bool notice_creatures = true;
        /// NPCDetectionInterval / Heightened / DetectedHostileCooldown. Off:
        /// a gather on every scanning pass.
        bool npc_detection_intervals = true;
        /// bProtectFriendlyPlayers (brief 4.4).
        bool protect_players = true;
        /// A *player* who hits a protected player angers the guard too, as
        /// retail does -- guard PvP enforcement, which needs flagging this
        /// server does not model (INFERRED: off).
        bool protect_from_players = true;
        /// A creature that detects NPCs and starts fights notices the
        /// fighters near it through its own senses (brief 7).
        bool creatures_notice_guards = true;
        /// A creature a fighter hit and left standing hates it and fights it,
        /// and its friends within its link radius join (brief 7).
        bool fight_back = true;
        /// A fighter chases another NPC at its MaxRunSpeed (600 cm/s, matching
        /// the Feb 7 guard-vs-goblin capture); chasing a hostile/flagged player
        /// keeps its tree's SpeedMultiplierExpression (3.0x = 1800 cm/s, Feb 5
        /// capture), while walking home stays at 1.0x (600 cm/s). Off: x3 vs NPCs too.
        bool chase_run_speed = true;
        /// Every fighter's blow on a creature deals at least what it has
        /// left. Not retail's: retail's numbers already one-shot every
        /// creature that stands near its guards, and the stage asks for the
        /// numbers, not a hard-coded kill (INFERRED: off).
        bool lethal = false;
        /// Who gets the kill's experience when no player landed it: "none",
        /// "top_damager" (the player with most damage on its hate map, SEEN
        /// once in the capture) or "damagers" (every one with damage).
        std::string kill_credit = "top_damager";
        /// The credited player also rolls the creature's loot -- retail
        /// shows no loot on any Sickly Goblin, its own kills included
        /// (INFERRED: off).
        bool credit_loot = false;
        /// The credited player's quests and commissions count the kill.
        /// Only a player's own kill does (the stage's rule: off).
        bool credit_quests = false;
        /// ClientHitConfirmations to every player within
        /// `third_party_radius_cm` of the fighter (DefaultCombat.ini
        /// ThirdPartyHitDistance 1500), on controller field
        /// `third_party_field`: 171, ClientHitConfirmationsReliable, the one
        /// every confirmation this server sends goes on and the client is
        /// known to take in a reliable bunch; 170 is retail's for a third
        /// party, ClientHitConfirmations, an unreliable function this
        /// server's controller path would send reliably (INFERRED: the same
        /// blob and handler; 171 until 170 is seen live).
        bool third_party_hits = true;
        double third_party_radius_cm = 1500;
        double third_party_field = 171;
        /// NPCCombatInfo's bInCombat (handle 16) on a fighter and its
        /// victim. The handle is SEEN on creatures in the capture, the
        /// client's reaction to this server's timing is not (off).
        bool combat_info = false;
        /// The same bInCombat on a creature whose hate list holds a player
        /// (#385): retail sets it at the aggro or the first blow, either way,
        /// on 89 of the 117 creatures fought in the Lance Feb 7 captures, and
        /// clears it at the death (docs/creature-ai.md, "bInCombat").
        bool combat_info_players = true;
        /// Which fighters run: "open" -- open on some connection -- or
        /// "senses", only those the notice scan already visits.
        std::string active = "open";
    };

    /// The navmesh (world/nav_mesh.h; docs/navmesh.md): where it covers both
    /// ends, a chase, a leash walk and a walk home go round what stands in
    /// the way along its corners, and a chase it finds no way for is
    /// unreachable (the evade clock). Not retail's data: built offline from
    /// the client's own collision the way retail's server builds its own at
    /// run time. Off, or with no navmesh beside the runtime: every walk as
    /// before.
    struct Navmesh {
        bool enabled = true;
        /// Preloads the optional margin beyond the actor close band (world/nav_read_ahead.h).
        /// Required player/query chunks always use the worker; off skips only that extra margin.
        bool read_ahead = true;
        /// Streamed tile memory, including queued and staged chunks (world/nav_mesh.h
        /// `NavMesh::kDefaultRegionByteBudget`, the same 512 MB here). Unused
        /// chunks go first; excess demand waits, with the normal movement
        /// fallback. No region-count cap. One oversized chunk can stay alone;
        /// cancellation can leave one old read in flight beyond the budget.
        /// "navmesh": {"region_byte_budget_mb"}.
        std::size_t region_byte_budget_mb = 512;
        /// A creature standing in water deeper than a wade starts its chase from the nearest walking floor this
        /// near (world/nav_chase.h `nav_wade_out`, #1828); 0: it finds no way from there, as before.
        double wade_out_cm = 1000;
    };

    Grounding grounding;
    TrailChase trail_chase;
    bool reach_3d = true;          // "reach_3d": {"enabled"}
    Notice notice;
    Targeting targeting;
    Social social;
    Alert alert;
    Attacks attacks;
    CreatureEffects creature_effects;
    /// The adds an effect stands (features/creature_adds): how many live adds one chain may hold, and which roots
    /// hold any number. Neither number is retail's: no record caps an instigator's adds.
    struct Adds {
        // At most this many live adds per chain, counted from its root (CreatureAdds; 8 before this was a setting).
        double max_per_chain = 8;
        // A root of this elite rank or more, or a world-boss placement (`NpcPlacement::world_boss`), is not capped:
        // the world bosses' EliteLevelRanks are 5 and no other blueprint's is (Ancient_One_Base, CyclopsShaman,
        // ElderDragon_Fire, SklaRisha_MotherOfPain). 0 caps every root.
        double uncapped_elite_rank = 5;
    };
    Adds adds;
    Chase chase;
    Leash leash;
    Evade evade;
    GiveUp give_up;
    LeashWalk leash_walk;
    AmbientWalk ambient_walk;
    Heal heal;
    Smoothing smoothing;
    Damage damage;
    Collision collision;
    Activity activity;
    Sight sight;
    Respawn respawn;
    Guards guards;
    Navmesh navmesh;
    // "notice": {"ignore_airborne"}: this server's own -- a player in the air
    // past a jump, or on a mount flying, swimming or falling past the grace
    // (world/contender_ground.h), is not noticed.
    bool ignore_airborne = true;

    /// What `load` was told, for the log: each key it could not use, and
    /// why. Empty for a file read whole, or for none at all.
    std::vector<std::string> problems;

    /// The file at `path`: the defaults where it is missing, malformed, or
    /// leaves a key out. Never throws.
    static CreatureAiTuning load(const std::filesystem::path& path);

    /// One line for the log, every switch and the numbers that matter.
    std::string describe() const;
    /// The `sight` block's switches and numbers, for its own line.
    std::string describe_sight() const;
    /// The `respawn` block's switches, for its own line.
    std::string describe_respawn() const;
    /// The `guards` block's switches and numbers, for its own line.
    std::string describe_guards() const;
    /// The `navmesh` block's switches, for its own line.
    std::string describe_navmesh() const;

    /// The grounded chase's own rule (world/npc_ground_chase.h).
    GroundChaseRule chase_rule() const {
        GroundChaseRule rule;
        rule.step_cm = grounding.step_height_cm;
        rule.blind_grade = grounding.blind_grade;
        rule.blind_rise_max_cm = grounding.blind_rise_max_cm;
        rule.mounted_band_cm = grounding.mounted_band_cm;
        rule.direct_cm = trail_chase.direct_cm;
        rule.blind_hop_cm = trail_chase.blind_hop_cm;
        rule.corridor_cm = trail_chase.corridor_cm;
        rule.waypoint_cm = trail_chase.waypoint_reached_cm;
        rule.walk_grade = trail_chase.walk_grade;
        rule.lookahead = trail_chase.lookahead_points;
        rule.follow_trail = trail_chase.enabled;
        rule.straight_without_walked_way = trail_chase.straight_without_walked_way;
        rule.max_detour_ratio = trail_chase.max_detour_ratio;
        return rule;
    }

    /// What a creature can tell of a player's floor, and whether it may
    /// notice them (world/contender_ground.h).
    ContenderGroundRule ground_rule() const {
        ContenderGroundRule rule;
        rule.step_height_cm = grounding.step_height_cm;
        rule.airborne_grace_seconds = grounding.airborne_grace_seconds;
        rule.standing_match_cm = grounding.standing_match_cm;
        rule.mounted_band_cm = grounding.mounted_band_cm;
        rule.rider_by_movement_mode = grounding.rider_by_movement_mode;
        rule.ignore_airborne = ignore_airborne;
        return rule;
    }

    /// The player's trail's own rule (world/ground_trail.h).
    GroundTrailRule trail_rule() const {
        GroundTrailRule rule;
        rule.spacing_cm = trail_chase.spacing_cm;
        rule.rise_cm = trail_chase.rise_cm;
        rule.walk_grade = trail_chase.walk_grade;
        rule.break_drop_cm = trail_chase.break_drop_cm;
        rule.break_gap_cm = trail_chase.break_gap_cm;
        rule.limit = trail_chase.limit_points;
        return rule;
    }

    /// The evade clocks' rule (world/npc_evade.h); `evade.enabled` off is
    /// the server's, which does not tick them at all.
    EvadeRule evade_rule() const {
        EvadeRule rule;
        rule.unreachable = evade.enabled;
        rule.unreachable_seconds = evade.unreachable_seconds;
        rule.decay_per_second = evade.unreachable_decay_per_second;
        rule.no_contact = evade.enabled && evade.no_contact_enabled;
        rule.no_contact_seconds = evade.no_contact_seconds;
        rule.ignore_seconds = evade.ignore_after_seconds;
        return rule;
    }

    /// The footsteps' rule (world/npc_footsteps.h).
    FootstepRule footstep_rule() const {
        FootstepRule rule;
        rule.spacing_cm = leash_walk.footstep_spacing_cm;
        rule.limit = leash_walk.footstep_limit;
        return rule;
    }
};

}  // namespace aoc::world
