#pragma once
// What a creature swings, and what that swing is made of (docs/abilities.md).
//
// A mob's attack is not one record. The creature's StateTree picks an
// ability, the ability's montage says when the blow lands and by which key,
// the ability's `HitsIds` say which hit record that key names and the hit's
// `StatModsIds` name the magnitude whose coefficient is the damage. All of
// it is exported:
//
//     ability     design/ability-definitions.json   2130 records
//     montage     design/ability-gates.json         1987 abilities, hit times and keys
//     key -> hit  design/ability-hits.json          2130 abilities, 2611 keys
//     hit         design/effect-records.json        3575 hits
//     magnitude   design/effect-records.json        3101 magnitudes
//
// The key-to-hit join was the one link missing until 2026-09-23:
// `design/ability-damage.json` carries it for the 380 abilities a live Bard's
// and Mage's client had loaded, and for no goblin's swing, so
// `config/monsters/npc-attacks.json` named every creature's hit record by
// hand. `design generator` reads it out of CacheDB for every
// ability (abilities/ability_hit_catalog.h), and a swing whose entry names no
// hit now takes the one its ability's `HitsIds` names for the key its
// montage lands on -- key 2 for the skeleton's axe, 0 for a goblin's swing.
// An entry may still name one, and then the file's is used and a
// disagreement with the join is said once. Everything downstream -- the hit's
// id, the magnitude, its coefficient, the montage and the moment the blow
// lands -- is read from the design data, and an attack whose parts do not all
// resolve is refused rather than half-built.
//
// Which abilities a creature swings is its StateTree's choice. The file names
// them for seven classes, per Blueprint class, and a creature takes the entry
// of the most derived class in its own lineage: one entry for `Goblin_C`
// covers Gravehide, Bonebinder and Dreadtide, and `Goblin_Flayer_C` may have
// its own. That is the same shape the Blueprint inheritance already has
// (`MonsterDefinition::inheritance`), so nothing new decides what a creature
// is. Every other lineage takes what its StateTree uses, read out of the
// Drive's Population export into design/npc-rotations.json
// (design generator, `add_rotations`): 501 classes whose tree
// names an ability, 411 of which land a blow. A tree's ability bound to a
// per-class parameter -- the wolves' Bite -- is the value the class's own
// parameter bag holds, which the export leaves out and the file reads out of
// the retail packages (tools/pak --raw). An ability the class's own gate
// values close -- the plain Wolf's Pounce, MagmaGolem_C's Bursting Charge --
// or one closed to every class on its tree regardless of them -- the bear's
// Enraged Roar, one of two conditions the export forces false outright -- is
// left out of its rotation before any of that is asked: `closed` in the file
// already says which (not why -- a forced closure carries no reason there,
// only the id and the name) (`add_rotations`). A class is armed by what it
// lands, a shot included (`lands_a_blow`): a projectile's montage fires no
// hit notify, and a class whose every blow is one -- the Highwayman Arsonist,
// the Highwayman Healer -- stood idle while it was hit until shots counted
// (bug #2, 2026-10-09). Closing can still leave a class with nothing this
// server can land at all -- its own gates close the one ability that ever
// struck, a self-buff or a heal this server does not model left standing in
// its place -- and then its whole, ungated rotation is kept instead of
// leaving it mute, and the class counted (`closed_out`).
#include "abilities/ability_catalog.h"
#include "abilities/ability_hit_catalog.h"
#include "abilities/cast_section_catalog.h"
#include "abilities/damage_mod_coefficient.h"
#include "abilities/effect_record_catalog.h"
#include "abilities/targeting_catalog.h"
#include "abilities/timing_catalog.h"
#include "stats/stat_expression.h"
#include "world/status_effects.h"

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::abilities {

class LingeringZoneCatalog;   // abilities/lingering_zone_catalog.h: a shot's ground (`resolve_shot`)

/// One state a StateTree's `AoCSTC_CooldownCheck` holds shut until a named
/// cooldown clears (design/npc-rotations.json's `timers`,
/// design generator, "Timers"): the cooldown's own name and
/// length, and the abilities under that state, none of which are also in
/// `NpcAttack::abilities` -- a timer's abilities do not cycle with the plain
/// ones, and are thrown only once their own cooldown allows
/// (`NpcRotation::timers`, `NpcRotation::NpcTimerRotation`).
struct NpcTimerGate {
    std::string task_identifier;
    double threshold_seconds = 0;
    std::vector<std::string> abilities;   // this group's own, in tree order
};

/// One Blueprint class's attack, as the file states it.
struct NpcAttack {
    std::string class_path;               // the Blueprint this belongs to
    std::vector<std::string> abilities;   // cycled: a goblin alternates its two swings
    // The hit record every one of the entry's abilities lands, where the
    // file names one. Empty takes each ability's own, out of the join: the
    // hit its `HitsIds` names for the key its montage lands on
    // (design/ability-hits.json). Named, the file's wins, and where the join
    // says otherwise that is said once (`NpcRotation::disagreements`).
    std::string hit;
    // How close the target has to be, for an ability whose own targeting
    // record says nothing. `GoblinWarlord_BasicMelee` carries a 250 cm box
    // and `GoblinFlayer_OverheadSlash` a 200 cm one, and those are used
    // instead of this; `Goblin_RightSwing` carries no `HurtBoxInfo` at all,
    // so its reach is the file's and is the line to change when a play test
    // disagrees. Zero means the file did not say and the record does not
    // either, and then the creature does not swing rather than swinging
    // from anywhere.
    double reach_cm = 0;
    // Read out of the class's StateTree (design/npc-rotations.json) rather
    // than stated in the file. A tree lists everything its creature may use,
    // a roar and a rearing-up among the swings, so an ability of it that
    // does not resolve into a blow is expected, not a fault in the data.
    bool from_tree = false;
    // Every named cooldown this class's tree gates a state by
    // (`add_rotations`, from `npc-rotations.json`'s own `timers`). Read only
    // for a tree-derived entry -- the file's seven hand-authored ones name
    // none -- and empty for a tree with no `AoCSTC_CooldownCheck` this could
    // resolve a cooldown for.
    std::vector<NpcTimerGate> timers;
};

/// What a landing does when it falls (round 2, stage 2.6).
enum class NpcLandingKind {
    // The blow: damage on whom it strikes, and its hit's effects with it.
    Damage,
    // A hit for an enemy that moves no Health but applies effects, modifies
    // or removes them, or moves another stat: Mycellette_Launch_Knock_Hit's
    // half-second stun, Ancient_Lord_DarkGlare_Hit's incapacitation
    // (`creature_effects.on_hit`). Confirmed bare, no stat mod. Also a shot
    // whose damage is the ground it leaves (`NpcSwingLanding::zone`,
    // `attacks.zone_shots`): the goblin shamans' Oozing Bomb.
    Effects,
    // A hit for its own caster alone (ApplicableTargets Self, not Enemy):
    // Minotaur_Berserker_BloodFury_Hit, Goblin_Rally's buff. It lands on the
    // creature (`creature_effects.self`).
    Self,
};

/// What `NpcAttackCatalog::resolve` reads beside a montage's point notifies
/// that move Health: each a switch of config/creature-ai.json, off unless
/// the caller turns it on, except `recursive_damage`. Built from a bool --
/// that bool is `recursive_damage` -- for the callers written before the
/// rest existed.
struct NpcResolveRules {
    // `attacks.recursive_damage`: a hit that moves no Health lands the
    // damage of the first hit it fires in turn that does (round 2, stage 1.3).
    bool recursive_damage = true;
    // `attacks.hit_windows`: a montage's `UAoCAnimNotifyState_AbilityHit`
    // windows are notifies too, landing in their volume on the first tick a
    // target is inside (stage 2.2). 67 creature abilities land only this way.
    bool hit_windows = false;
    // `creature_effects.on_hit`: a notify whose hit applies effects to an
    // enemy but moves no Health lands as `NpcLandingKind::Effects`.
    bool effect_landings = false;
    // `creature_effects.self`: a notify whose hit is for its caster alone
    // lands as `NpcLandingKind::Self`.
    bool self_landings = false;
    // A swing none of whose notifies deals damage still resolves when one of
    // them lands effects or lands on the creature: a roar, a buff. For a
    // StateTree plan's option only, whose tree gates when it is thrown; a
    // legacy rotation cycles its swings and would throw a roar every other
    // swing.
    bool effect_swings = false;

    NpcResolveRules() = default;
    NpcResolveRules(bool recursive) : recursive_damage(recursive) {}   // NOLINT: the old bool
};

/// What stands on a creature and on the one its blow strikes, for a damage
/// magnitude that asks `GetEffectCount` (`NpcAttackCatalog::coefficient_at`):
/// `own` answers `GetInstigator()`/`GetSource()`, `target` `GetTarget()`.
/// Null is nothing standing, which is how a swing is resolved and logged.
struct CreatureEffects {
    const std::vector<world::StatusEffect>* own = nullptr;
    const std::vector<world::StatusEffect>* target = nullptr;
    std::chrono::steady_clock::time_point now{};
};

/// One landing of a swing: what its montage's hit notify at one moment
/// lands, and what answers its damage. `NpcSwing::landings` carries every one
/// its montage fires, in time order -- `CyclopsShaman_StompFrenzy`
/// (`_LongRange`)'s six among them, at 1.4, 2.5, 3.9667, 5.2333, 6.3667 and
/// 7.7667 s into an 8.1545 s montage (design/ability-gates.json) -- so a
/// montage that fires only one still carries exactly one, and this is where
/// everything about a blow is: when it falls, which hit it lands, the
/// magnitude that answers its damage and what that comes to
/// (`NpcAttackCatalog::coefficient_at`) (h03).
///
/// The first is the anchor (`NpcSwing`); the rest are in time order. With
/// effect or self landings read (`NpcResolveRules`), one may fall before the
/// anchor: the server schedules them by `at`, not by position.
struct NpcSwingLanding {
    double at = 0;                // montage seconds, this landing's own hit notify
    int hit_key = 0;              // the key this landing's notify names
    uint64_t hit_id = 0;          // `RecordGuid` on the confirmation
    bool hit_from_file = false;   // the entry's own hit, rather than the join's
    uint64_t damage_id = 0;       // `StatMod.Guid`, what the client draws the number off
    // The magnitude's own number, times the creature's power -- at elite rank
    // zero and in the middle of any roll, for a magnitude that asks either
    // (`NpcAttackCatalog::coefficient_at` is what a blow is dealt by).
    double coefficient = 0;
    // The magnitude itself, and what its number is the creature's to answer:
    // `GetNpcEliteRank` of the one swinging, and `RandDoubleRange`'s roll.
    // `Bandit_Raider_Strike_Damage` is 1.0 of power, and 0.95 from rank one
    // up; `CyclopsShaman_TreeSlam_Damage` anything from 3.9 to 4.2.
    EffectMagnitude damage;
    bool asks_rank = false;
    bool rolls = false;
    // `GetAngleBetween(GetTarget(), GetSource())`: how far off the struck
    // player's own facing the creature stands -- a backstab multiplier,
    // `AshenHaunt_CuttingStrike_Damage_Single` 0.6 from the front and 0.9
    // from behind (> 90 degrees), `SkeletonPirate_Stab_Damage`'s
    // SelectFloat the same. `coefficient` is the front's.
    bool asks_angle = false;
    // `GetEffectCount` of the struck player or of the creature itself: the
    // Gremjaw Flangler's Bite x1.5 on a Blinded target
    // (`Flangler_Bite_Damage`, design/effect-records.json). `coefficient` is
    // with nothing standing (#1242).
    bool asks_effects = false;
    // The hit `hit_id` fires in turn whose magnitude is `damage`, where
    // `hit_id` moves no Health of its own (`NpcAttackCatalog::resolve`,
    // `recursive_damage`); zero where `hit_id` carries the damage itself.
    // ClayDunzenkell_Mage_ChainShock_Hit -> ChainShockBounce_Hit: retail
    // confirms both, the bounce with the damage and the struck player as its
    // Source (Lance Feb 7, Cinderclay Animyst, packet 278).
    uint64_t recursive_hit_id = 0;
    /// The hit whose magnitude the blow is dealt by.
    uint64_t damage_hit() const { return recursive_hit_id ? recursive_hit_id : hit_id; }

    /// What it does when it falls; a `Damage` landing is every landing there
    /// was before round 2's stage 2.6.
    NpcLandingKind kind = NpcLandingKind::Damage;
    bool deals_damage() const { return kind == NpcLandingKind::Damage; }
    /// A shot whose damage is the ground it leaves (`NpcAttackCatalog::
    /// resolve_shot` with a zone catalog; `attacks.zone_shots`): the zone
    /// its projectile's hit spawns, itself or through the hits it fires in
    /// turn, whose own hits deal what this landing does not. The landing is
    /// then `Effects`, bare, `damage_id` 0; the server stands the zone where
    /// it falls (`leave_creature_zones`) and the zone's ticks strike
    /// (`land_creature_zone_tick`); on a creature, which those ticks do not
    /// strike, its arrival hit is the blow (`zone_arrival`). GoblinShaman_OozingBomb's is
    /// GoblinShaman_OozingBomb_LingeringEffect. Empty for every other
    /// landing, whose zones, if any, stand all the same.
    std::string zone;

    /// A window's landing (`UAoCAnimNotifyState_AbilityHit`, round 2 stage
    /// 2.2): open from `at` to `until`, montage seconds, striking each target
    /// once on the first tick it stands in the volume. `interval` is the
    /// period its HitHistory is cleared on -- only with bEnableMultipleHits
    /// and an interval above zero, the client's own NotifyStateBegin
    /// (protocol-ref, protocol-ref; round 2, angle 2): MagmaGolem_FireBreath
    /// every 0.33 s for 7 s. Zero is once: SkeletonPirate_Stab is
    /// bEnableMultipleHits with an interval of 0.
    bool window = false;
    double until = 0;
    double interval = 0;
    /// Where it is dealt: the notify's `TargetingKey`, the ability's
    /// `TargetingIds` record it names (the ability's only one, where the key
    /// names none), and that record's volumes -- a box, sphere, capsule or
    /// cone in the creature's own frame (`AbilityReach::contains`). Empty
    /// for a record with no volume -- General_SingleTarget, Wolf_Bite's and
    /// Bear_Bite's -- a lock-on that lands as the record's bCheckValidity
    /// says (`attacks.lock_on_validity`; by distance with it off).
    int targeting_key = 0;
    std::string targeting_record;
    std::vector<AbilityReach> volumes;
    /// Whether that record asks the struck player to see the creature when
    /// it lands (`AbilityTargeting::asks_sight_on_hit`: a volume's
    /// bEnableLOSCheck, or a lock-on's validity and line of sight;
    /// `sight.on_hit`). False with no record: the landing is struck as it
    /// always was.
    bool line_of_sight = false;
    /// The hit's caps (`HitCaps`), numbers where the record writes one, 0
    /// for none: targets per landing, landings per target per use, landings
    /// per use. SkeletonPirate_Stab_Hit and Beetle_RhinoCharge_Hit are
    /// max_per_target 1; ChainShockBounce max_targets 3.
    int max_targets = 0, max_per_target = 0, max_global = 0;
};

/// A self-applied effect notify authored directly on an NPC montage
/// (`UAoCAnimNotify_Effect` / `UAoCAnimNotifyState_Effect`, resolved through
/// `design/ability-hits.json`'s `EffectsIds` map).
struct NpcMontageEffect {
    double at = 0;          // montage seconds when the notify fires
    double duration = 0;    // AoCAnimNotifyState_Effect window span (0 for point notifies)
    uint64_t effect_id = 0; // EffectRecord id
    std::string effect_name;
};

/// One use of that attack with every record resolved: what the server needs
/// to play it, land it and report it. Nothing in here is invented -- a part
/// that could not be read leaves `complete()` false and the swing does not
/// happen.
///
/// Everything about a blow is on its landing (`landings`), and a swing's
/// first is its *anchor*: the montage's first notify that resolves to real
/// Health damage, which is not always its chronologically first -- a self
/// effect, a mark or a web can fire before the blow that actually deals it,
/// and the anchor is the first one that does (docs/open-defects.md,
/// "Forty-three creature montages were read from a same-named asset...").
/// Most of the game's swings, and every one config/monsters/npc-attacks.json
/// names by hand, only ever have the one that matters. `ability`, `frees_at`,
/// the reach and the montage are the swing's own, shared by every landing.
struct NpcSwing {
    std::string ability;         // the record's own name, for the log
    uint64_t ability_id = 0;
    bool hit_from_file = false;  // the entry's own hit, rather than the join's
    // Its `AoCAnimEnd`: when the creature may swing again -- unless a landing
    // falls later, in the montage's tail, which holds it to that landing
    // (`NpcAggro::begin_swing`).
    double frees_at = 0;
    // Its `AoCProgressEnd` (`cast_end`, montage seconds; protocol notes:543),
    // replicated in `FReplicatedAbilityInfo::ReplicatedProgressInfo.CastDuration` (#1288).
    double cast_duration = 0;
    double reach_cm = 0;
    bool reach_from_record = false;  // whether the reach is the ability's own or the file's
    // The record's own `valid_distance` when the reach was read from it, else 0: the farthest
    // the record itself lets the swing be started from (`volume_start_edge_cm`).
    double usage_range_cm = 0;
    // The montage the client is told to play, by name and package path. A
    // swing without one is refused: a null `Montage` stops the client at the
    // first gate of `ApplyReplicatedAbilityAnimationState`, and a blow that
    // lands with nothing drawn is what the first live test had.
    CastSectionCatalog::Montage montage;
    /// Why it could not be built, empty when it could.
    std::string refused;
    /// Where the file names a hit the ability's own `HitsIds` do not name for
    /// that key: what each says. The file's is the one used; this is only
    /// said, once, by whoever resolved the swing.
    std::string disagreement;
    /// Every landing this swing's montage fires, in time order, its first the
    /// anchor (above). A montage with one hit notify carries exactly one entry
    /// here; `CyclopsShaman_StompFrenzy`'s carries six (h03). Never empty in a
    /// swing that `complete()`.
    std::vector<NpcSwingLanding> landings;
    /// A notify whose own key did not resolve -- the join names it no hit,
    /// or that hit moves no readable Health damage -- said once and left out
    /// of `landings`, whether it fired before the anchor was found or after
    /// it. Refusing the whole swing is what happens only when *no* notify
    /// resolves at all; one that fires before the anchor but does not
    /// resolve costs the swing nothing but its own mention here (h03;
    /// docs/open-defects.md, "Forty-three creature montages were read from a
    /// same-named asset...", the FleshGolem and Spider pairs that fire a
    /// mark, a web or a self effect before their real blow).
    std::vector<std::string> unresolved_landings;
    /// This swing's own `AoCAnimNotifyState_VelocityToLocation` windows
    /// (`abilities::LungeWindow`, montage seconds), filtered to the kinds the
    /// server drives -- `VEL_Relative` (1), `VEL_RelativeTarget` (2), and
    /// `VEL_RelativeClicked` (3) affecting `TARGET_Self` (0)
    /// (docs/creature-lunges.md). Empty for a swing whose montage carries
    /// none. `Wolf_Pounce` carries one, 0.1667 to 0.6334 s.
    std::vector<LungeWindow> lunges;
    /// A lunge window this swing's montage carries but leaves unmoved,
    /// because its `location_type`/`affected` is not the one kind the server
    /// drives -- said once here, the way a later landing that does not
    /// resolve is (`unresolved_landings`).
    std::vector<std::string> unresolved_lunges;
    /// It plays its montage and lands nothing (`NpcAttackCatalog::
    /// resolve_motion`): `landings` is empty, and only such a swing's is.
    bool motion_only = false;
    /// A montage-less instant self ability (`NpcAttackCatalog::resolve`,
    /// e.g. `CyclopsShamanTree_RootFissures`, 0x5429e3e260690001): no montage in
    /// `design/ability-gates.json`, `frees_at == 0`, landing its self hit(s) at
    /// `at == 0.0` (spawning a placeable lingering zone or applying self effects)
    /// with no animation to play.
    bool instant_self = false;
    /// A charge: its name or one of its windows' targeting records says so
    /// (`charge_marked`), and its montage carries no lunge window of its
    /// own -- Hippo_Charge, Ram_Charge, Beetle_RhinoCharge and their kin
    /// travel by root motion the server does not play (round 2, stage 2.7,
    /// INFERRED). `attacks.charge_travel` moves the creature through its
    /// windows instead.
    bool charges = false;
    /// A held ability's montage (its record says `held`) waits in its loop
    /// section until it is told to jump to its resume section -- the
    /// raptor's Raptor_ChargeBite loops `Loop` until `Release` at 1.7 s,
    /// where its bite falls (design/ability-cast-sections.json). The resume
    /// point in montage seconds (`CastSectionCatalog::resume_at`), which this
    /// server's clock already plays straight through to; 0 for a swing that
    /// is not held or has none (`attacks.release_held`, #1031).
    double releases_at = 0;
    /// True when the montage's retail AnimSequence carries `bEnableRootMotion = true`
    /// (`design/ability-gates.json` `root_motion_montage`, extracted from UE5 paks).
    /// Retail `ACharacter::OnRep_ReplicatedMovement` drops plain `ReplicatedMovement`
    /// while any root-motion montage plays unless `RepRootMotion` (`handles 40..51`)
    /// rides beside it (`docs/creature-lunges.md`).
    bool root_motion_montage = false;
    /// First `AoCAnimNotify_TargetSnapshot` timestamp in the montage, if authored
    /// (`design/ability-gates.json` `target_snapshot_at`). Freezes target-directed
    /// lunges and `OFFSET_AoE` ground volumes at the snapshotted target position.
    std::optional<double> target_snapshot_at;
    /// Self-applied montage effect notifies (`UAoCAnimNotify_Effect` /
    /// `UAoCAnimNotifyState_Effect`), sorted ascending by `at`.
    std::vector<NpcMontageEffect> montage_effects;

    bool complete() const { return refused.empty(); }
    /// Whether any of its landings deals damage, as against one that only
    /// applies effects or lands on the creature (`NpcResolveRules::effect_swings`).
    bool lands_damage() const {
        for (const auto& landing : landings)
            if (landing.deals_damage()) return true;
        return false;
    }
    /// Whether the swing plays a root-motion montage (`root_motion_montage`) or
    /// carries a root-motion lunge row (`LungeWindow::root_motion`).
    bool root_motion() const {
        if (root_motion_montage) return true;
        for (const auto& window : lunges)
            if (window.root_motion) return true;
        return false;
    }
};

/// Every swing of one entry, resolved once.
///
/// The data does not change between ticks, so neither does what resolves
/// out of it -- and a swing that does not resolve must not stand in the way
/// of the ones that do. It used to: the creature's next swing was picked by
/// counting the swings it had thrown, a swing that failed to resolve was
/// never thrown, and so the count never moved past it. A goblin whose left
/// swing lost its `AoCAnimEnd` in a re-export would have swung its right
/// once and then stood still for good, holding its grudge (review of !23).
/// Here the cycle is over what resolved, and what did not is said once.
struct NpcRotation {
    /// One `NpcTimerGate`'s own abilities, each already resolved -- cycled
    /// the same way the plain rotation is, but only once the caller's own
    /// clock says the cooldown has cleared (`NpcFight`-side bookkeeping,
    /// `next_swing`/`count_throw`, abilities/npc_swing_cycle.h; this only holds
    /// what to throw).
    struct NpcTimerRotation {
        std::string task_identifier;
        double threshold_seconds = 0;
        std::vector<NpcSwing> swings;   // what resolved, in the gate's own order

        bool empty() const { return swings.empty(); }
        const NpcSwing& at(size_t use) const { return swings[use % swings.size()]; }
    };

    std::vector<NpcSwing> swings;        // what resolved, in the file's order, less any timer's own
    std::vector<std::string> refused;    // why each of the others did not
    std::vector<std::string> disagreements;   // each hit the file names and the join does not
    // A later landing left out of a swing that otherwise resolved
    // (`NpcSwing::unresolved_landings`), gathered the same way `disagreements` is.
    std::vector<std::string> unresolved_landings;
    // A lunge window left out of a swing that otherwise resolved
    // (`NpcSwing::unresolved_lunges`), gathered the same way `unresolved_landings` is.
    std::vector<std::string> unresolved_lunges;
    // One entry per `NpcAttack::timers` whose own abilities resolved at
    // least one swing; a gate none of whose abilities land a blow is left
    // out; the tree's own order, so the caller trying them in turn tries
    // them the way `TrySelectChildrenInOrder` tries the special states
    // ahead of the plain ones.
    std::vector<NpcTimerRotation> timers;

    bool empty() const { return swings.empty() && timers.empty(); }
    /// The swing a creature's `use`-th throw of the *plain* cycle is -- not
    /// one of `timers`', which the caller reads through its own rotation
    /// (`timers[i].at`). Not to be asked of a rotation whose `swings` alone
    /// is empty.
    const NpcSwing& at(size_t use) const { return swings[use % swings.size()]; }
    /// The timer group named `task_identifier`, or null for one this rotation
    /// does not carry.
    const NpcTimerRotation* timer_named(const std::string& task_identifier) const {
        for (const auto& built : timers)
            if (built.task_identifier == task_identifier) return &built;
        return nullptr;
    }
};

class NpcAttackCatalog {
public:
    /// The one version of the file this reads.
    static constexpr int kSchemaVersion = 1;

    /// Reads the file; a missing one leaves the catalog empty, which means no
    /// creature attacks. That is the state this server was in until now, and
    /// it is a safe one to fall back to -- for a file that does not parse
    /// too. This is read from the combat tick, so a truncated or hand-edited
    /// file says what is wrong with it in `problem()` rather than throwing
    /// out of the tick (review of !23); an entry of the wrong shape is
    /// skipped the same way, and the rest still load.
    ///
    /// `reach_cm` at the top is every entry's unless the entry says
    /// otherwise, so the server's one reach number is one line to change.
    ///
    /// `hit` is optional: an entry without one lands, for each of its
    /// abilities, the hit that ability's own `HitsIds` name for the key its
    /// montage lands on (`resolve`). An entry needs a class and at least one
    /// ability, and nothing more.
    static NpcAttackCatalog load(const std::filesystem::path& file);

    /// What was wrong with the file, when something was; empty otherwise,
    /// and for a file that is simply absent.
    const std::string& problem() const { return problem_; }

    /// Adds what each class's StateTree uses (design/npc-rotations.json,
    /// design generator): per class, its tree's abilities in
    /// the order the tree names them, cycled like the file's, with the file's
    /// reach for an ability whose targeting record has no hurt box. A
    /// parameter-bound ability -- the wolves' Bite -- is the value the
    /// class's `bound` holds, read out of the retail packages; one the file
    /// has no value for is not swung.
    ///
    /// An ability the class's own `closed` names is left out first: the file
    /// has already walked the tree's enter conditions against the class's
    /// own `gates` (`statetree_rotations.py`'s `shut_states`) and named, by
    /// id, every ability that sits where none of them can run -- `CanPounce:
    /// false` closes the plain Wolf's `Wolf_Pounce`, and `ST_MagmaGolem_All`'s
    /// `Bursting Charge` state opens only when `CanBurstingCharge` is false,
    /// so `MagmaGolem_C`'s own `true` closes `MagmaGolem_BurstingCharge`
    /// though its gate reads the opposite of what a name match would guess.
    /// This does not re-derive any of that -- it only removes what the file
    /// already says is shut.
    ///
    /// A class is armed by what it lands (`lands_a_blow`): a swing
    /// `rotation()` resolves, or a shot (`resolve_shot`) -- a projectile
    /// whose montage fires no hit notify -- spliced back in by
    /// `rotation_with_shots`, the rotation the server's creatures swing.
    /// Asked of `rotation()` alone,
    /// every class whose blows are all shots -- the Highwayman Arsonist's
    /// Firebolt, the Highwayman and Corrupted Ramkin Healers' Divine Shot --
    /// was left unarmed and stood idle while it was hit (bug #2, 2026-10-09).
    ///
    /// Removing them can still leave a class with nothing it can land at
    /// all -- its gates close the only ability that ever struck, and what is
    /// left is a self-buff or a heal this server does not model -- and
    /// standing still is worse than swinging by gates that do not hold: this
    /// then keeps the class's whole, ungated rotation instead, so it fights
    /// the way it did before `closed` was read at all. Counted either way --
    /// `closed_out`, with the class names in `closed_out_classes`. A class
    /// left with nothing at all, gated or not, swing or shot, is not armed
    /// (`tree_unarmed_`, `for_lineage`).
    ///
    /// An ability under one of the tree's own `timers` is left out of the
    /// cycle above and put on `NpcAttack::timers` instead, by the cooldown
    /// that gates it: the Cyclops's own tree carries StompFrenzy this way,
    /// under a 10 s cooldown its plain cycle no longer counts against
    /// (docs/open-defects.md, "A creature's special ability came round every
    /// fourth swing"). A class whose whole tree is timers this way -- 77 of
    /// the 232 the reading finds one in -- is left with an empty plain cycle
    /// and one or more of these instead; `rotation()`'s own `empty()` reads
    /// both.
    ///
    /// A missing file adds nothing; one that does not parse, or is of another
    /// version, says so in `problem()` and adds nothing either. Returns how
    /// many classes it added. `rules` are `resolve`'s.
    size_t add_rotations(const std::filesystem::path& file, const AbilityCatalog& abilities,
                         const EffectRecordCatalog& records, const TimingCatalog& timing,
                         const CastSectionCatalog& sections, const TargetingCatalog* targeting,
                         const AbilityHitCatalog* joined = nullptr, const NpcResolveRules& rules = {});

    /// How many classes `add_rotations` kept the ungated rotation for: their
    /// own gates would close the only ability they land, by a swing or a
    /// shot (`lands_a_blow`), so closing them is worse than the alternative
    /// -- swinging by gates that do not hold -- until this server can
    /// resolve what is left (a self-buff, a heal). Worth a line at startup
    /// and nothing more: which classes, `closed_out_classes`.
    size_t closed_out() const { return closed_out_; }

    /// The class paths `closed_out` counts, in the order `add_rotations`
    /// found them.
    const std::vector<std::string>& closed_out_classes() const { return closed_out_classes_; }

    /// The attack of the most derived class in a creature's lineage that has
    /// one. `MonsterDefinition::inheritance` is base first, so the walk is
    /// backwards. The file comes first, across the whole lineage: a class the
    /// file arms swings as the file says even where a subclass's StateTree
    /// is read, and only a lineage the file does not name takes a tree's
    /// rotation -- unless the file keeps a class in it `unarmed`.
    const NpcAttack* for_lineage(const std::vector<std::string>& lineage) const;

    /// Whether the file keeps a class of this lineage `unarmed`: what keeps
    /// the guards without a plan reviewed against a capture -- the captain,
    /// the healer, the ranger, the Phoenix Sentinel -- from fighting
    /// creatures by their trees' plans too (docs/creature-ai.md, "Guards").
    bool unarmed(const std::vector<std::string>& lineage) const {
        for (const auto& step : lineage)
            if (unarmed_.count(step)) return true;
        return false;
    }

    bool empty() const { return attacks_.empty() && rotations_.empty(); }
    size_t size() const { return attacks_.size(); }
    /// The file's own `reach_cm`, every entry's unless it says otherwise:
    /// what an ability whose record has no hurt box reaches (200 cm in the
    /// shipped file; 200 when the file gives none).
    double default_reach() const { return default_reach_ > 0 ? default_reach_ : 200.0; }
    size_t tree_classes() const { return rotations_.size(); }
    const std::map<std::string, NpcAttack>& all() const { return attacks_; }

    /// One swing of `attack`, with every record looked up. `use` counts the
    /// creature's swings and picks which of the listed abilities this one is,
    /// so a goblin alternates its left and its right the way its two records
    /// say it should.
    ///
    /// *When* the blow falls is the montage's own `AoCAnimNotify_AbilityHit`,
    /// and the first one it fires is the one taken: `Goblin_Pummel` fires
    /// three and the first is the swing the others follow. *What* falls is
    /// what that notify's key names in the ability's own `HitsIds`, out of
    /// `joined` (design/ability-hits.json): every goblin melee's notify
    /// carries key 0, `SkeletonWarrior_AxeSwing`'s carries 2 and its map has
    /// no key 0 at all, and the retail guard's `Bandit_Raider_BrutalCleave`
    /// lands on key 1 -- 0x5429e6c4e3dd065b, packet 328's `RecordGuid`.
    ///
    /// An entry that names a hit lands that one instead, for every one of its
    /// abilities, and the join is only asked whether it agrees:
    /// `disagreement` says what each names where they differ, and it is the
    /// caller's to say. An entry that names none, with no join to read or an
    /// ability the join cannot answer for, is refused and says why.
    ///
    /// A montage with no hit notify at all is an ability that does not
    /// strike -- a howl, a rally, `Goblin_StationaryHeadbutt` -- and it is
    /// refused here rather than landing at time zero. So is one the client
    /// cannot be told to play: `sections` is where its package path comes
    /// from, and a swing whose montage has none would land with nothing
    /// drawn.
    ///
    /// A notify whose hit moves no Health of its own lands, with
    /// `recursive_damage` (`attacks.recursive_damage`), the damage of the
    /// first hit it fires in turn that does -- depth first through its
    /// `recursive` links, at most three deep, and only a hit that may strike
    /// an enemy -- and says which in `NpcSwingLanding::recursive_hit_id`:
    /// the Clay Dunzenkell mages' ChainShock lands its ChainShockBounce's
    /// damage, 0.65 of power at elite rank zero (round 2, stage 1.3).
    /// Without it, such a notify does not resolve, as before.
    ///
    /// With `rules.hit_windows`, every hit window the montage opens is a
    /// notify too, at the moment it opens, resolved the same way and landing
    /// through its window (`NpcSwingLanding::window`; round 2, stage 2.2):
    /// 57 of the 67 creature abilities that land only through one move
    /// Health. A window whose key names a HitScanStub -- a hit that moves,
    /// applies and fires nothing -- lands the ability's key-1 hit as its
    /// damage and its key-3 hit 0.267 s later (`kLaunchKnockAfterSeconds`):
    /// Mycellette_Launch and Mycellion_Kid_Launch, retail's Launch_Hit then
    /// Launch_Knock_Hit with its half-second stun (Lance Feb 7, c070 packets
    /// 383 and 402; the offset SEEN, the branch it rides INFERRED).
    ///
    /// With `rules.effect_landings` and `rules.self_landings`, a notify that
    /// deals no damage but applies effects to an enemy, or lands on the
    /// creature alone, is a landing of its own kind (`NpcLandingKind`) rather
    /// than one left out; with `rules.effect_swings` a swing made only of
    /// those resolves too, its first such landing the anchor.
    ///
    /// Every landing names its targeting record and that record's volumes,
    /// and its hit's caps (`NpcSwingLanding::volumes`, `max_targets`).
    static NpcSwing resolve(const NpcAttack& attack, size_t use,
                            const AbilityCatalog& abilities, const EffectRecordCatalog& records,
                            const TimingCatalog& timing, const CastSectionCatalog& sections,
                            const TargetingCatalog* targeting, const AbilityHitCatalog* joined = nullptr,
                            const NpcResolveRules& rules = {}, int step = 0,
                            const LingeringZoneCatalog* zones = nullptr);

    /// How long after a Launch's damage its knock lands: retail's
    /// Mycellette_Launch_Hit at 5.498 s and Mycellette_Launch_Knock_Hit at
    /// 5.765 s (Lance Feb 7, c070 packets 383 and 402).
    static constexpr double kLaunchKnockAfterSeconds = 0.267;

    /// Whether an ability's or a targeting record's name marks a charge --
    /// one that travels to its target by root motion through its window:
    /// Charge, Rampage, Dash, Rush, Lunge or Rolling in it, any case
    /// (`NpcSwing::charges`; INFERRED from the names of the window abilities
    /// that close 10-20 m in retail, round 2 stage 2.7).
    static bool charge_marked(std::string_view name);

    /// A swing that only plays: `ability`'s montage, its `AoCAnimEnd` and its
    /// lunge windows, and no landing at all (`NpcSwing::motion_only`) -- the
    /// bear's RearUp, whose montage fires no hit, and whose state's 100%
    /// follow-up is the Pound that does (review of hotfix 2, finding 1).
    /// Refused, with why, for an ability with no record, no montage timing, no
    /// AoCAnimEnd, or no montage path the client can be told -- and for one
    /// whose montage fires a hit at all: that is a blow, and one whose damage
    /// does not read is left unresolved rather than made harmless. With
    /// `records` and `hits`, a hit notify whose hit is for the creature's
    /// friends alone (ApplicableTargets with neither Enemy nor Self) is no
    /// blow: Goblin_Rally's Goblin_Rally_Hit marks the goblins round it with
    /// Goblin_Rally_Effect, which this server does not put on creatures, and
    /// the rally plays before the headbutts it leads into (W33, #1770).
    static NpcSwing resolve_motion(const std::string& ability, double reach_cm, const AbilityCatalog& abilities,
                                   const TimingCatalog& timing, const CastSectionCatalog& sections,
                                   const EffectRecordCatalog* records = nullptr,
                                   const AbilityHitCatalog* hits = nullptr);

    /// One shot of `attack`, resolved the way `resolve` resolves a swing,
    /// with the projectile standing in for the hit notify (the server's
    /// `npc_shot`, net/game_server/npc_attacks.inl, which keeps `speed_cm_s`
    /// for the flight; test_npc_attack_catalog asks the same of a class plan,
    /// so its refusals are the server's). Nothing, and `why` left empty, for
    /// an ability that launches nothing -- the catalog's own refusal stands
    /// for it; nothing with `why` said for one that launches something that
    /// cannot be a shot.
    ///
    /// A projectile hit that moves no Health follows its `recursive` links
    /// like a swing's (`recursive_damage`, which is `attacks.recursive_damage`):
    /// the landing's `recursive_hit_id` names the linked hit that carries the
    /// damage. A linked hit with ApplicableTargets 0 counts as striking an
    /// enemy when the hit linking it does -- an INFERENCE
    /// (docs/creatures-fight-back/shot-recursive-damage.md).
    ///
    /// With `zones` (`attacks.zone_shots`), a projectile none of whose hits,
    /// its own or those they fire in turn, moves Health still resolves when
    /// one of them spawns a zone that does: the first `complete()` zone
    /// `LingeringZoneCatalog::spawned_through` finds whose initial, tick,
    /// entering or ending hit deals Health damage, not a heal, that may
    /// strike an enemy. Its one landing is `NpcLandingKind::Effects` -- no
    /// roll and no damage of its own, `damage_id` 0 -- and names that zone
    /// (`NpcSwingLanding::zone`): the server stands the zone where the shot
    /// falls and the zone's hits deal the damage, once. The goblin shamans'
    /// GoblinShaman_OozingBomb is the case: its projectile hit and the ground
    /// trace that hit fires carry no stat_mods, and the 1.6x-then-0.6x-a-
    /// second ooze is GoblinShaman_OozingBomb_LingeringEffect
    /// (design/lingering-zones.json). Without `zones` -- a legacy rotation's
    /// plain cycle (`rotation_with_shots`, which gives them to its timers'
    /// shots only) -- such a shot is refused, as before. A shot whose own
    /// chain deals damage never asks the zones.
    ///
    /// Its reach is its record's `ValidDistance`, which for a ranged ability
    /// is how far it is loosed from -- the archer's 37.5 m, say -- held to
    /// `kShotLimitCm`. A chase stops `kChaseIntoReach` of the way into that,
    /// so an archer stands off and shoots rather than walking up to loose its
    /// bow point-blank, which is what the playtest brain fixed with its trees'
    /// engage distances (8cc4a236).
    static std::optional<NpcSwing> resolve_shot(const NpcAttack& attack, const std::string& name,
                                                const AbilityCatalog& abilities, const EffectRecordCatalog& records,
                                                const TimingCatalog& timing, const CastSectionCatalog& sections,
                                                const TargetingCatalog& targeting, const AbilityHitCatalog& hits,
                                                std::string& why, double* speed_cm_s = nullptr,
                                                bool recursive_damage = true,
                                                const LingeringZoneCatalog* zones = nullptr);
    /// A zone shot's landing (`NpcSwingLanding::zone`) as the blow its ground
    /// deals as it arrives: `landing` made a `Damage` landing by the zone's
    /// first initial hit -- else its first tick -- whose Health damage this
    /// creature reads (`survey`), the damage riding that hit
    /// (`recursive_hit_id`) as a recursive shot's does. For a creature struck
    /// by a creature's zone shot (the server's `land_npc_on_npc`): a
    /// creature's zone ticks strike players, pets and mounts only, so without
    /// this a guard a goblin shaman bombs would take nothing, where the
    /// shaman's legacy Bludgeon used to strike it. GoblinShaman_OozingBomb's
    /// is GoblinShaman_OozingBombLingering_Hit_Initial ->
    /// GoblinShaman_OozingBomb_Damage, 1.6x power. Nothing for a landing
    /// that names no zone, or a zone none of whose hits reads.
    static std::optional<NpcSwingLanding> zone_arrival(const NpcSwingLanding& landing,
                                                       const LingeringZoneCatalog& zones,
                                                       const EffectRecordCatalog& records);
    // None shoots from further than this: the archer's record says 37.5 m,
    // and with nothing to test a shot's line against, the further out the
    // likelier it is loosed through a hill (the playtest brain's
    // `kRangedLimitCm`, 8cc4a236).
    static constexpr double kShotLimitCm = 3000.0;
    // A projectile whose speed the data does not give flies at this.
    static constexpr double kShotFallbackCmS = 4000.0;
    // How long a shot whose record gives neither an `AoCAnimEnd` nor a
    // montage length holds its creature: the playtest brain's
    // `MonsterSwing::seconds` default.
    static constexpr float kShotFallbackSeconds = 1.5f;

    /// Every swing of `attack`, each resolved once: the rotation a creature
    /// with that entry cycles through, plus one `NpcRotation::NpcTimerRotation`
    /// per `NpcTimerGate` of `attack.timers` whose abilities resolve at least
    /// one -- each built the same way, over that gate's own abilities alone.
    /// Where the entry's own hit and the join's differ, the rotation carries
    /// what each says, once per swing, for whoever resolved it to say.
    /// `rules` are `resolve`'s, but for the plain cycle's hit windows: a
    /// swing that lands only through one is never in the plain cycle, where
    /// nothing holds its turn back, only in a timer's (round 2, stage 2.2).
    static NpcRotation rotation(const NpcAttack& attack, const AbilityCatalog& abilities,
                                const EffectRecordCatalog& records, const TimingCatalog& timing,
                                const CastSectionCatalog& sections, const TargetingCatalog* targeting,
                                const AbilityHitCatalog* joined = nullptr, const NpcResolveRules& rules = {},
                                const LingeringZoneCatalog* zones = nullptr);

    /// `rotation()` with the class's shots spliced back in: what a creature
    /// of that entry swings on the server (`npc_rotation`,
    /// net/game_server/npc_attacks.inl), and what `add_rotations` arms a
    /// class by (`lands_a_blow`), so the two cannot disagree. Each shot's
    /// projectile speed goes into `shot_speeds`, by ability id, where one is
    /// given: the server adds the flight to each blow from it. Without
    /// `targeting` or `joined`, which a shot is resolved against, it is
    /// `rotation()` alone.
    ///
    /// The shots: every ability of the entry `rotation()` refused only
    /// because its montage fires no hit notify, but which launches a
    /// projectile whose own hit deals damage (`resolve_shot`) -- the archer's
    /// `Bandit_Aerialist_LongbowShot`, the arsonist's
    /// `Bandit_Arsonist_Firebolt`, the frost-hand's bolt: on the merge's data
    /// (2026-09-27), 89 abilities with a launch, a projectile speed and an
    /// `AoCAnimEnd` across 114 classes' StateTrees. Spliced back in where the
    /// entry names them, so the cycle keeps the entry's order, and taken off
    /// the refusals (or the refusal reworded, for one that launches
    /// something that is still not a shot). The healer's
    /// `Bandit_Healer_DivineShot` is one too, though its row in
    /// design/ability-gates.json carries no launch and no `AoCAnimEnd` --
    /// only a projectile speed (4000 cm/s, key 0): it is loosed at the start
    /// of its montage and frees the creature after the montage's own length,
    /// or 1.5 s where the data gives none, which is how the playtest brain
    /// threw it (`look_up_swing`, dc9f607c: a launch time of 0, the swing's
    /// 1.5 s default). Develop's first port refused it, so the healer had no
    /// ranged attack; merge of develop, 2026-09-27.
    ///
    /// `resolve` times a blow on the montage's `AoCAnimNotify_AbilityHit`,
    /// and a shot has none: what it strikes with is the projectile, whose
    /// hit is the projectile record's own `HitsIds`
    /// (design/ability-hits.json, `projectiles[].hits`), and the moment is
    /// the launch plus the flight. So every archer and caster stood and did
    /// nothing, or swung only the melee half of its tree. The playtest
    /// branch's creature brain had them shoot (dc9f607c, 8cc4a236): from its
    /// own range, and with the blow landing when the projectile arrives --
    /// the montage's launch plus the flight at the projectile's own speed,
    /// not when the bow is drawn. This is that, on this engine's clock: the
    /// shot's one landing is at the launch, and the server adds the flight
    /// per shot from how far away its target stands (`tick_npc_attacks`), so
    /// one swing is still one blow (`NpcAggro::strike`).
    ///
    /// Into the plain cycle and into each timer's own (`NpcRotation::
    /// timers`), each in the order its own list names them; a timer none of
    /// whose abilities resolved as a swing gets its cycle here if a shot
    /// does, in its tree's place among the others (`NpcRotation::timers` is
    /// tried in the tree's own order). On the merge's data (2026-10-01) that
    /// is most of them: of the 286 attack entries the standing catalog's
    /// classes take (`for_lineage`), 105 shoot only under a timer -- the
    /// Gorilla's RockThrow, the frost spider's FrostDart, the Brood Tyrant's
    /// FireSilkShot -- and 58 shot abilities are in no plain cycle at all.
    /// Until 2026-10-10 the server spliced the shots in itself
    /// (`add_npc_shots`), and `lands_a_blow` asked its own copy of the same
    /// question; review of bug #2's fix, finding 1.
    ///
    /// With `timer_zones` (`attacks.zone_shots`), a timer's shot whose damage
    /// is only the ground it leaves resolves too (`resolve_shot`'s `zones`),
    /// so a StateTree plan that dropped it for a gate the generator does not
    /// read keeps its legacy timer (`keep_legacy_timers`), as it keeps every
    /// other: the Zombie Scholar line's Zombie_Disease_PlagueVomit, its
    /// damage only Zombie_Disease_PlagueVomit_LingeringZone, on its 12 s
    /// Vomit timer (bug 3's review, finding 1). The plain cycle never asks
    /// them: only a class with no plan swings it, and that stays as it was.
    static NpcRotation rotation_with_shots(const NpcAttack& attack, const AbilityCatalog& abilities,
                                           const EffectRecordCatalog& records, const TimingCatalog& timing,
                                           const CastSectionCatalog& sections, const TargetingCatalog* targeting,
                                           const AbilityHitCatalog* joined = nullptr,
                                           const NpcResolveRules& rules = {},
                                           std::map<uint64_t, double>* shot_speeds = nullptr,
                                           const LingeringZoneCatalog* timer_zones = nullptr);

    /// Whether `attack` lands a blow at all: whether `rotation_with_shots`,
    /// what the server's creature swings, is not empty -- a swing `rotation()`
    /// resolves, or a shot. What `add_rotations` arms a class by -- asked of
    /// `rotation()` alone, every class whose blows are all projectiles (the
    /// Highwayman Arsonist's Firebolt, the Highwayman and Ramkin Healers'
    /// Divine Shot) was left unarmed and stood idle while it was hit (bug #2,
    /// 2026-10-09; docs/open-defects.md).
    static bool lands_a_blow(const NpcAttack& attack, const AbilityCatalog& abilities,
                             const EffectRecordCatalog& records, const TimingCatalog& timing,
                             const CastSectionCatalog& sections, const TargetingCatalog* targeting,
                             const AbilityHitCatalog* joined = nullptr, const NpcResolveRules& rules = {});

    /// What a damaging magnitude multiplies the creature's power by.
    ///
    /// `Goblin_Swing_Damage` reads `0.75 * EvalFormula($#...DamageMod$)`,
    /// and nearly every damaging magnitude in the game is written that way
    /// (`EffectMagnitude::damages`). The coefficient is not the text in
    /// front of the `*`. It is what the expression comes to with `DamageMod`
    /// standing at one, times the `Base` it binds -- one reading shared with
    /// a player's own landing now, rather than the two disagreeing readers
    /// this used to be (`abilities/damage_mod_coefficient.h`,
    /// `EffectEngine::damage_coefficient`; docs/open-defects.md, "Settled:
    /// one reader of DamageMod"). So `EvalFormula(DamageMod) * 0.75`,
    /// `(0.75 + 0.1) * EvalFormula(DamageMod)` and a script that sets a
    /// multiplier and ends in one all read, where a parser of the literal in
    /// front of a `*` refused them (review of !23).
    ///
    /// It is not `EffectEngine::amount_of`, which evaluates the magnitude
    /// against an actor and would follow `EvalFormula(DamageMod)` into
    /// `CalculateDamage()`, the native code the evaluator has no answer for
    /// (`EffectMagnitude::scaled`). What stands in for it here is one.
    ///
    /// Two questions it may ask are the creature's own, and are answered by
    /// `CreatureAsks` below: its elite rank and a roll. `GetNpcEliteRank` --
    /// or `GetNPCEliteRank`, 4 of the 13 magnitudes spell it so -- of
    /// `GetInstigator()` or `GetSource()`, which for a creature's own swing
    /// are both the one swinging (packet 328: `Instigator = Source = the
    /// guard`), comes to `elite_rank`: `Bandit_Raider_Strike_Damage` is 1.0
    /// at rank zero and 0.95 from rank one, `BanditCaptain_BasicSwordAttack_Damage`
    /// 1.3 and 1.0 from rank two. `RandDoubleRange(low, high)` comes to where
    /// `roll` falls between the two, 0 at the low end and 1 at the high: the
    /// cyclops shaman's ten are all a range times the formula,
    /// `CyclopsShaman_TreeSlam_Damage` 3.9 to 4.2. Anything else that asks
    /// after a combatant -- a stat, the target, a backstab's angle -- still
    /// needs a moment of the blow this does not model, and a magnitude this
    /// server cannot read is a hit it must not invent a number for.
    ///
    /// A magnitude that binds terms of its own reads them through `GetTerm`,
    /// asked or not by its own text; `Base` is `DamageMod`'s own, and scales
    /// the value at one rather than standing for it (`damage_mod_coefficient`):
    /// `Fighter_Leapstrike_Damage` is the formula alone with Base 2.25, so
    /// its coefficient is 2.25, and `PitchfireRaider_PitchfireCleave_Damage`
    /// is `1.1 *` the formula with Base 1.0, so its coefficient is 1.1 -- a
    /// swing this refused until the two readers of DamageMod became one. A
    /// term bound to any other input of `DamageMod` is one this does not
    /// model and refuses the whole magnitude: `Hippo_Charge_Damage` is
    /// `3.0 *` the formula with a penetration of 0.2 bound in, and reading
    /// that as the number would have made a charge that hits for three a
    /// charge that hits for a fifth.
    static std::optional<double> coefficient_of(const EffectMagnitude& magnitude, int elite_rank = 0,
                                                double roll = kMiddleRoll, double target_angle_deg = 0,
                                                const CreatureEffects& effects = {});

    /// A magnitude's coefficient, and what it asks of the creature, over
    /// every elite rank a creature is stood up at and at both ends and the
    /// middle of any roll: `value` is the number at rank zero in the middle
    /// of the roll, and nothing if any of those does not read. A number that
    /// read at rank zero and not at rank three would be a blow of some
    /// creatures and not others, which is not a swing to start.
    struct Coefficient {
        std::optional<double> value;
        bool asks_rank = false;   // `GetNpcEliteRank` of the one swinging
        bool rolls = false;       // `RandDoubleRange`
        bool asks_angle = false;  // `GetAngleBetween(GetTarget(), GetSource())`; `value` from the front (0)
        /// M4b: the Pen share it binds (`damage_mod_coefficient`'s `reads_penetration`). Read, so the magnitude
        /// swings; the blow does not contest the target's mitigation with it yet (`npc_blow`; approximated).
        std::optional<double> penetration;
        bool asks_effects = false;  // `GetEffectCount`; `value` with nothing standing
    };
    static Coefficient survey(const EffectMagnitude& magnitude);
    /// Whether a magnitude reads for every creature that could swing it.
    static bool readable(const EffectMagnitude& magnitude) { return survey(magnitude).value.has_value(); }

    /// What one blow -- one landing of a swing -- multiplies the creature's
    /// power by: its magnitude at the elite rank of the creature swinging it,
    /// where the blow's own roll fell, and how far off the struck player's
    /// facing the creature stands (`target_angle_deg`, 0..180: 0 is in front
    /// of them). A landing whose number asks none of these is its
    /// `coefficient`, as it always was; one that does is asked again, and
    /// could come to nothing only for a rank past the ones `survey` read.
    /// What `GameServer::npc_damage` deals every landing of every swing by.
    static std::optional<double> coefficient_at(const NpcSwingLanding& landing, int elite_rank, double roll,
                                                double target_angle_deg = 0, const CreatureEffects& effects = {});

    /// The elite-rank gate of one landing of a swing with several (#1762):
    /// Bandit_Arsonist_FlameThrow's rank-0 and rank >= 1 landings are each
    /// `GetNpcEliteRank(GetInstigator()) <op> N` (`resolve_shot` builds the pair),
    /// and the swinger's rank keeps one of them. Whether `landing` falls for a
    /// creature at `elite_rank`; nothing for a one-landing swing, a hit
    /// without a requirement, or a requirement `rank_requirement_holds`
    /// cannot answer. The server asks it of every landing as it falls,
    /// whether or not `attacks.multi_target` asks the rest of the hit's
    /// requirement (`GameServer::creature_hit_admits`), so a swing never
    /// deals both.
    static std::optional<bool> landing_rank_gate(const EffectRecordCatalog& records, int elite_rank,
                                                 const NpcSwing& swing, const NpcSwingLanding& landing);

    /// A hit's requirement asked of the creature swinging it, with no target
    /// to ask: `CreatureAsks`' own reading, so every form the data writes
    /// answers alike -- `GetNpcEliteRank` or `GetNPCEliteRank` of
    /// `GetInstigator()` or `GetSource()` (`< 2`, `>= 2`, `== 0`), inside any
    /// expression the evaluator reads. Nothing when the answer is not the
    /// rank's alone, which is how a creature-only requirement is told from
    /// one that needs the struck player: the expression did not ask the rank
    /// (`false`), asked a roll, the struck player's angle or effects
    /// (`CreatureAsks::rolled`, `asked_angle`, `asked_effects`), or asked
    /// anything `CreatureAsks` refuses -- the rank of the target, a stat, an
    /// alignment -- which throws. Those are left to the requirement's own
    /// evaluation against the player (`GameServer::creature_hit_admits`).
    static std::optional<bool> rank_requirement_holds(std::string_view requirement, int elite_rank);

    /// The highest elite rank a creature is stood up at: a placement's rank
    /// is read as 0 to 5 (world/monster_population.h). The world population
    /// runs 0 to 4 and two event placements carry 5
    /// (config/monsters/populations/events.json).
    static constexpr int kMaxEliteRank = 5;
    /// Where a roll is taken when no blow has made one -- for the number a
    /// swing is logged and tested by: the middle of the range.
    static constexpr double kMiddleRoll = 0.5;

private:
    /// A record id the way the log and a refusal spell one.
    static std::string hex(uint64_t id);

    /// The handles an expression can name the one swinging by, and the one it
    /// strikes. The struck player is asked after only by `GetAngleBetween`
    /// (below); anything else asked of it is refused on the spot.
    static constexpr float kInstigator = 1, kSource = 2, kTarget = 3;

    /// What a creature's own swing answers that `damage_mod_coefficient`
    /// does not: its elite rank (`GetNpcEliteRank`/`GetNPCEliteRank` of
    /// `GetInstigator()` or `GetSource()`, both the one swinging for its own
    /// hit), a roll (`RandDoubleRange`, `roll` from 0 at the low end to 1 at
    /// the high), and `GetAngleBetween(GetTarget(), GetSource())` -- how far
    /// off the struck player's own facing the creature stands, the client's
    /// own GetAngleBetween (protocol-ref: arg0's bearing to arg1 less arg0's
    /// yaw, folded into 0..180), `target_angle_deg` -- with the pure helpers
    /// the backstab multipliers are written with (SelectFloat/SelectInt,
    /// Float, Max, Min, as the stat sheet answers them, case-insensitive),
    /// and `GetEffectCount` of either, out of `effects`.
    /// Anything else asked after a combatant is refused: a creature's swing
    /// has no other moment to answer from.
    struct CreatureAsks final : aoc::stats::ExpressionContext {
        int elite_rank = 0;
        double roll = kMiddleRoll;
        double target_angle_deg = 0;
        CreatureEffects effects;
        bool asked_rank = false, rolled = false, asked_angle = false, asked_effects = false;
        static bool plain(const aoc::stats::Argument& argument) { return !argument.record && !argument.text; }
        static bool same_name(std::string_view function, std::string_view name) {
            if (function.size() != name.size()) return false;
            for (size_t i = 0; i < name.size(); ++i)
                if (std::tolower(static_cast<unsigned char>(function[i])) !=
                    std::tolower(static_cast<unsigned char>(name[i])))
                    return false;
            return true;
        }
        static float plain_number(const std::vector<aoc::stats::Argument>& arguments, size_t index,
                                  std::string_view function) {
            if (index >= arguments.size() || !plain(arguments[index]))
                throw aoc::stats::ExpressionError(std::string(function) + " of something not a number");
            return arguments[index].number;
        }
        float call(std::string_view function, const std::vector<aoc::stats::Argument>& arguments) override {
            if (function == "GetInstigator" && arguments.empty()) return kInstigator;
            if (function == "GetSource" && arguments.empty()) return kSource;
            if (function == "GetTarget" && arguments.empty()) return kTarget;
            if ((function == "GetNpcEliteRank" || function == "GetNPCEliteRank") && arguments.size() == 1 &&
                plain(arguments.front()) &&
                (arguments.front().number == kInstigator || arguments.front().number == kSource)) {
                asked_rank = true;
                return static_cast<float>(elite_rank);
            }
            if (function == "RandDoubleRange" && arguments.size() == 2 && plain(arguments[0]) &&
                plain(arguments[1])) {
                rolled = true;
                const double low = arguments[0].number, high = arguments[1].number;
                return static_cast<float>(low + (high - low) * roll);
            }
            if (function == "GetAngleBetween" && arguments.size() == 2 && plain(arguments[0]) &&
                plain(arguments[1]) && arguments[0].number == kTarget &&
                (arguments[1].number == kSource || arguments[1].number == kInstigator)) {
                asked_angle = true;
                return static_cast<float>(target_angle_deg);
            }
            // `GetEffectCount(<handle>, <effect>)`, the stacks of it standing
            // (`world::effect_count`): the Flangler's Bite asks it of its
            // target's Status_Blinded. Refused, it left the Bite with no
            // number and the Flangler with nothing to swing (#1242).
            if (function == "GetEffectCount" && arguments.size() == 2 && plain(arguments[0]) &&
                arguments[1].record &&
                (arguments[0].number == kTarget || arguments[0].number == kInstigator ||
                 arguments[0].number == kSource)) {
                asked_effects = true;
                const auto* on = arguments[0].number == kTarget ? effects.target : effects.own;
                return on ? static_cast<float>(world::effect_count(*on, arguments[1].record->guid, effects.now))
                          : 0.0f;
            }
            if (same_name(function, "SelectFloat") || same_name(function, "SelectInt"))
                return plain_number(arguments, 0, function) != 0 ? plain_number(arguments, 1, function)
                                                                 : plain_number(arguments, 2, function);
            if (same_name(function, "Float") && arguments.size() == 1) return plain_number(arguments, 0, function);
            if (same_name(function, "Max") && arguments.size() == 2)
                return std::max(plain_number(arguments, 0, function), plain_number(arguments, 1, function));
            if (same_name(function, "Min") && arguments.size() == 2)
                return std::min(plain_number(arguments, 0, function), plain_number(arguments, 1, function));
            throw aoc::stats::ExpressionError("a coefficient cannot ask " + std::string(function));
        }
    };

    /// `coefficient_of`, with what it asked along the way. `damage_mod_coefficient`
    /// (abilities/damage_mod_coefficient.h) is the one reading, shared with a
    /// player's landing; both readings of the formula -- at one and at two --
    /// see the same rank, the same roll and the same angle, so none of them
    /// can make an expression look other than linear.
    static Coefficient evaluate_coefficient(const EffectMagnitude& magnitude, int elite_rank, double roll,
                                            double target_angle_deg = 0, const CreatureEffects& effects = {});

    std::map<std::string, NpcAttack> attacks_;     // the file's
    std::map<std::string, NpcAttack> rotations_;   // the StateTrees', asked after the file
    std::set<std::string> unarmed_;                // the file's, no tree arms them
    // A class whose own StateTree the export named, but which arms nothing:
    // the tree is not one `trees` carries at all (none in today's file,
    // `unexported_trees`), it names no ability, or neither its gated nor its
    // ungated rotation lands a blow, by a swing or a shot (`lands_a_blow`).
    // `for_lineage` has to stop its tree walk
    // here rather than climb to an ancestor's rotation -- that ancestor's
    // StateTree is not the one this class runs (`add_rotations`,
    // `for_lineage`).
    std::set<std::string> tree_unarmed_;
    bool unarmed_read_ = false;                    // the file read whole, `unarmed` with it
    double default_reach_ = 0;                     // the file's reach_cm, every entry's unless it says otherwise
    size_t closed_out_ = 0;                        // classes kept on their ungated rotation (`add_rotations`)
    std::vector<std::string> closed_out_classes_;  // their class paths, in the order they were found
    std::string problem_;
};
}
