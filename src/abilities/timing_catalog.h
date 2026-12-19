#pragma once
// When an ability actually hits (docs/abilities.md).
//
// The design record says what an ability does and never says when. That is in
// the animation: every ability names an `FAbilityMontage` with a soft path to
// a montage asset, and the asset's AnimNotifies are the timeline the client
// plays. `Mage_ArcaneVolley`:
//
//     0.003 .. 0.998   AoCProgress / AoCProgressEnd   the cast bar
//     0.526 .. 0.834   7x AoCSpawnProjectile          the orbs appear
//     2.009 .. 2.282   7x AoCFireProjectile           the orbs launch
//     2.334            AoCAnimEnd
//
// So the first projectile leaves the staff two seconds after the key goes
// down and the seven leave 48-63 ms apart. A server that starts its clock at
// the trigger takes the health off before the caster has even finished
// casting, which is exactly what a player sees and complains about.
//
// The flight is then the distance over the projectile's own `Speed`, and each
// of Arcane Volley's seven records carries a different one -- 3200, 2900,
// 2600, 2500, 2600, 2900, 3200 -- which is why a volley spreads out as it
// travels rather than arriving as a block.
//
// `design generator --json design/ability-timing.json` writes them.
// Only montages the client had loaded can be read, so an ability that is not
// in the file falls back to landing at once.
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <utility>
#include <string>
#include <string_view>
#include <vector>
#include "abilities/projectile_path_catalog.h"

namespace aoc::abilities {

// One launch or one landing of an ability, and which record it names. An
// AnimNotify is an object, not just a time: `UAoCAnimNotify_FireProjectile`
// carries the `ProjectileKey` it throws and `UAoCAnimNotify_AbilityHit` the
// `HitKey` it applies, so the speed of a projectile and the coefficient of a
// hit are read off the animation rather than matched by position.
struct AbilityEvent {
    float at = 0;
    int key = 0;
    // The notify's own time, in montage seconds. `arrivals` hands back `at`
    // on the wall clock, and a caller that later has to place the landing
    // from a branch or a release -- both montage positions -- needs the
    // montage time to do it, not the wall time it had computed before.
    float montage = 0;
    // A launch that fires a projectile spawned earlier rather than one of
    // its own (`bFireExistingProjectile`). Which one it fires is then a
    // spawn's key, not this notify's -- `AbilityTiming::launches`.
    bool existing = false;
    // `UAoCAnimNotify_FireProjectile::SelectionOrder` (+0x68): which end of
    // the projectiles already standing such a launch reads.
    // `EProjectileSelectionOrder` is `Oldest` (0, the class default, and so
    // written nowhere) or `Newest` (1).
    bool newest = false;
    // For an arrival: the key of the projectile record that carried it, so
    // the landing is read off that projectile's own hits. Zero for a
    // landing nothing carried.
    int projectile = 0;
    // For a landing fired inside a held ability's loop: the wall seconds
    // after the start at which it leaves, so a release can tell a shot
    // already loosed from a pass the key never reached. Negative otherwise.
    float released = -1.0f;
    // For a hit: the other keys the same notify applies,
    // `UAoCAnimNotify_AbilityHit::AdditionalHitKeys` (design/ability-gates.json,
    // `additional_keys`). Magma Field's one notify fires 1, 2 and 3.
    std::vector<int> also;
    // For a hit: the notify's own `TargetingKey`, which entry of the
    // ability's `TargetingIds` (design/ability-hits.json "targeting") names
    // the volume it is dealt in. 0, the class default, where the export
    // writes none (design generator; round 2, stage 2.3).
    int targeting = 0;
    // A state notify's span; point notifies and older exports leave zero.
    // AoCAnimNotifyState_Effect removes its effect when this window closes.
    float duration = 0;
};

// A stretch of the animation during which a target in the volume is struck,
// rather than a moment one is. `UAoCAnimNotifyState_AbilityHit` carries a
// duration and, when `bEnableMultipleHits` is set, an interval; the export
// reads the first two (docs/cooldown-clock.md is the sibling finding about
// reading the client rather than guessing).
struct AbilityWindow {
    float at = 0;
    float duration = 0;
    int key = 0;             // AbilityHitKey: which hit record it applies
    bool multiple_hits = false;
    float interval = 0;      // HitIntervalInSeconds, when it repeats
    // TargetingKey: which entry of the ability's `TargetingIds` names the
    // volume a target has to stand in to be struck (design/ability-gates.json
    // `targeting_key`, round 2 stage 2.1). Twelve creature windows name 1 --
    // MagmaGolem_FireBreath, Warbeast_RunawayCharge, Withered_Ghoul_Lunge.
    int targeting_key = 0;
};

// A window cannot produce more landings than this. Nothing in the export
// comes near it -- the longest is Blizzard's thirteen -- and it exists so a
// nonsense interval cannot fill the pending queue.
inline constexpr int kWindowTicksMax = 64;

// A field the montage stands while a stretch of it plays:
// `UAoCAnimNotifyState_LingeringZone` (TargetingKey +0x50, LingeringEffectKey
// +0x54, client type layout).
// `key` selects an entry of the ability's own `LingeringEffectsIds`
// (design/ability-hits.json "lingering"), which nothing else indexes. Every
// Bard dance carries one from about 0.01 s for its whole montage; every Bard
// Music from 2.01 s for 40-46 s (design/ability-gates.json "lingering",
// design generator).
//
// `TargetingKey` is kept in the export ("targeting_key") and deliberately not
// read: for the four Bard dances it names no aim the server does not already
// use. Maddening's and Nimble's is 1 = `Default_Self`; Mesmerizing's and
// Shielding's is 0, which names nothing, and their 1 is `Bard_Dance_AOE`,
// which `stand_montage_fields` must not aim by (the field is attached to the
// Bard either way). Pinned by tests/test_montage_fields.cpp.
struct ZoneWindow {
    float at = 0;
    float duration = 0;
    int key = 0;
};

// A conditional branch is subscribed only while its own state notify runs.
// Reflect's montage names conditional key 2; key 1 is not registered by it.
struct ConditionalBranchWindow {
    float at = 0;
    float duration = 0;
    int key = 0;
};

// A stretch of the animation whose play rate is pinned at one.
// `UAoCAnimNotifyState_LockPlayRate` sets the montage to rate 1.0 when it
// begins and hands the derived rate back when it ends, so montage seconds
// inside it are wall-clock seconds -- the launches of a volley keep their
// authored spacing -- and the rest of the act is slowed further to make up
// for it (docs/montage-play-rate-formula.md).
struct LockWindow {
    float at = 0;
    float end = 0;
    float length() const { return end > at ? end - at : 0.0f; }
};

// A stretch of the animation during which the creature's own movement is
// overridden and it travels toward its target instead: the window
// `UAoCAnimNotifyState_VelocityToLocation` marks, and the `FOverrideVelocity`
// (`OverrideVelocityInfo`) that says where and how fast
// (docs/creature-lunges.md; client type layout
// classes.hpp:13693-13719, client type layout).
// `design generator`'s own comment above `OVERRIDE_VELOCITY_SCHEMA`
// is the reading of the whole struct. The remaining location/arrival controls
// stay in the export. Loop controls are also used by Tank Intercept's
// observed travel; MaxTime counts only for a looping notify.
//
// Only `location_type` `VEL_RelativeTarget` (2) with `affected` `TARGET_Self`
// (0) is driven by the server today -- a creature lunging at its own target,
// which is what every creature montage this was written for does
// (docs/creature-lunges.md). `NpcAttackCatalog::resolve` is where a window of
// another kind is counted and left out (`NpcSwing::unresolved_lunges`).
struct LungeWindow {
    float at = 0;
    float end = 0;
    // `EVelocityLocationType`: VEL_Absolute 0, VEL_Relative 1,
    // VEL_RelativeTarget 2, VEL_RelativeClicked 3.
    int location_type = 0;
    // `EOverrideVelocityTarget`: TARGET_Self 0, TARGET_Target 1.
    int affected = 0;
    std::array<float, 3> location{0.0f, 0.0f, 0.0f}; // authored relative offset (cm), used by VEL_Relative
    bool constant_time = false;   // bConstantTimeToLocation
    float speed = 0;              // as authored; recomputed every tick when constant_time
    bool force_look_at = false;   // bForceLookAt
    // Loop exit controls, from the same native notify. NPC movement keeps
    // its existing window handling; Tank Intercept observes arrival.
    std::optional<float> arrived_dist;
    bool looping = false;
    std::optional<float> max_time;
    std::string loop_complete_section;
    // Not a field of the notify: a row's own `stop_short_cm` in design/ability-gates.json's `lunges`,
    // which no client notify carries. A target-directed window with it set
    // stops once the creature is within this many cm of its target, centre to centre, never nearer
    // than the capsules touching, and a creature already within it does not move: this server's
    // stand-in for retail's held Loop and its Release gate (docs/creature-lunges.md, "A window's
    // own stop"; `world::lunge_window_stop`). 0 = absent: the capsules touching, as every row has.
    float stop_short_cm = 0;
    // Not a field of the notify either: a row's own `root_motion` in design/ability-gates.json's `lunges`.
    // No notify built such a row. design generator `root_motion_events()` wrote it from the root
    // translation in the montage's own AnimSequence (docs/creature-ai.md, "The leap is root motion
    // (#1876)"), and marks it so. false = absent: a row read off a
    // VelocityToLocation notify, as every other row is.
    bool root_motion = false;
};

// One montage of an ability that has several: a weapon combo's second swing
// is its own asset with its own hit times and its own end marker, and the
// client names which one it is playing in `ServerTriggerAbility`'s
// `AnimationIndex` -- observed cycling 0, 1, 2 and then 0, 1, 2, 3 across
// seven swings.
struct AbilityStep {
    std::string montage;
    float cast_end = 0, anim_end = 0;
    std::vector<AbilityEvent> fires, hits, spawns;
    std::vector<AbilityWindow> windows;
    std::vector<LockWindow> locks;
    // This step's own `AoCAnimNotifyState_VelocityToLocation` windows, read
    // the same way `locks` is (`design generator`'s `lunges` key).
    // Empty for a step whose montage carries none -- most of them; about
    // fifty creature montages carry one (docs/creature-lunges.md).
    std::vector<LungeWindow> lunges;
    // The montage's composite sections, by their start time, ascending. A
    // held ability's montage loops in one of these until the key comes up
    // and then leaves for the next; `section_of` is what turns a hit's
    // montage time into how far into its own section it is.
    std::vector<float> sections;
    // `UAoCAnimNotify_Effect`/`UAoCAnimNotifyState_Effect`, each one's
    // `EffectKey` in `event.key`: which entry of the ability's own
    // `EffectsIds` this step's montage turns on
    // (design/ability-gates.json's `effects`, design generator).
    // Empty for a step whose montages carry no such notify -- the three
    // current 2H combos, whose keys 1 and 2 are a snare nothing fires
    // (abilities/effect_lifetime.h).
    std::vector<AbilityEvent> effects;
    // `UAoCAnimNotifyState_LingeringZone`: the fields this step stands.
    std::vector<ZoneWindow> zones;
    std::vector<ConditionalBranchWindow> conditional_branches;
    std::vector<std::string> section_names;
    // Retail AnimSequence `bEnableRootMotion = true` on this step's montage
    // (design/ability-gates.json `root_motion_montage`, extracted from UE5 paks).
    bool root_motion_montage = false;
    // First `AoCAnimNotify_TargetSnapshot` timestamp in this step's montage,
    // when present (design/ability-gates.json `target_snapshot_at`).
    std::optional<float> target_snapshot_at;
};

struct AbilityTiming {
    std::string montage;                 // the asset, which is what a rate belongs to
    float length = 0;                    // the montage's own length, seconds
    float cast_end = 0;                  // AoCProgressEnd: when the cast bar fills
    float anim_end = 0;                  // AoCAnimEnd
    std::vector<float> sections;         // composite section starts, ascending

    /// Next hit of a repeated composite section after elapsed wall seconds. `montage` keeps the original
    /// notify position while `at` advances by the section's own duration, at the supplied play rate.
    std::optional<AbilityEvent> next_loop_hit(std::string_view section, int key, double elapsed, double rate) const;

    /// The span a held ability charges over: from the montage's start to
    /// where its cast bar fills (`cast_end`, AoCProgressEnd), which is what
    /// the client's `GetAbilityProgressRatio` counts and its bar shows --
    /// `Mage_LightningStrike`'s 0..2.0 (its loop starts at 2.0),
    /// `Cleric_Deliverance`'s 0..2.9576 with the hold beginning at 1.0109, so
    /// a tap there is 34 %, the bar's own number (#94: counted from the hold
    /// instead, 2026-10-18 and before, a tap healed for nothing while the
    /// bar showed a third). Only a montage with a hold (three composite
    /// sections) charges; nothing for the rest. `GameServer::charge_held_damage`
    /// scales a charged key's damage over exactly this, and the `[Timing]`
    /// requested line prints a charge window only where that would.
    std::optional<std::pair<float, float>> charge_span() const {
        if (sections.size() < 3 || !(sections[2] > sections[1]) || !(cast_end > 0)) return std::nullopt;
        return std::pair<float, float>{0.0f, cast_end};
    }
    /// Where the hold itself begins and the montage starts looping (the
    /// second and third composite sections): what a release before the
    /// first is, and what the `[Timing]` line names.
    std::optional<std::pair<float, float>> hold_span() const {
        if (sections.size() < 3 || !(sections[2] > sections[1])) return std::nullopt;
        return std::pair<float, float>{sections[1], sections[2]};
    }

    /// How far into its own section a montage time is.
    ///
    /// A held ability loops in one section until the key is released and
    /// then plays the one the strike is in, so the hit's distance from that
    /// section's start is what survives the hold -- and the whole montage
    /// time, which is what this server used to schedule against, does not.
    /// `Mage_LightningStrike` strikes at 3.0616 with `CastComplete` opening
    /// at 3.0: six hundredths of a second after the release, not three
    /// seconds after the trigger.
    float into_section(float montage_time) const;

    /// How long a use holds the character before the next one may start.
    ///
    /// `AoCAnimEnd`, not the montage's length: what follows that marker is
    /// follow-through, and a swing repeats before it is over. Measured from
    /// the captures, a retail mace combo repeats as fast as 506 ms while its
    /// montage runs 1233 and its anim_end is 532. The marker is observable
    /// rather than chosen -- in all 313 records that carry one it is also a
    /// branching point, which is the moment the client reports through
    /// `ServerRequestBranchVerification` -- and it is shorter than the length
    /// in 311 of them. The four records without one fall back to the length,
    /// which is the old behaviour and the safe direction: too slow, not too
    /// fast.
    float gate() const { return anim_end > 0 ? anim_end : length; }
    std::vector<AbilityEvent> fires;     // AoCFireProjectile, with its ProjectileKey
    std::vector<AbilityEvent> spawns;    // AoCSpawnProjectile, with its ProjectileKey
    // `UAoCAnimNotify_AbilityHit`, the point notify: a moment something is
    // struck. Not the state of the same name -- that is a window and is kept
    // apart, because scheduling a hit at a window's start is what made a
    // seven-second channel land all its damage 14 ms in.
    std::vector<AbilityEvent> hits;
    std::vector<AbilityWindow> windows;  // UAoCAnimNotifyState_AbilityHit
    std::vector<LockWindow> locks;       // UAoCAnimNotifyState_LockPlayRate, ascending
    std::vector<LungeWindow> lunges;     // UAoCAnimNotifyState_VelocityToLocation, ascending
    std::vector<AbilityEvent> effects;   // UAoCAnimNotify_Effect / UAoCAnimNotifyState_Effect
    bool root_motion_montage = false;    // AnimSequence bEnableRootMotion = true
    std::optional<float> target_snapshot_at; // First AoCAnimNotify_TargetSnapshot time
    std::vector<AbilityStep> steps;      // one per montage, in export order
    // Whether this row's own montages were actually read for an effect
    // notify at all: true only for a row the containers export wrote, which
    // always carries a `steps` array (design/ability-gates.json, 1996 of
    // 1996 records); false for one `fill_from` took from the client-memory
    // export (`ability-timing.json`), which never reads notify objects and
    // so never has a `steps` key at all (0 of 546). `nothing_puts_it_on`
    // asks this before trusting an empty `effect_keys()` as an answer rather
    // than silence.
    bool montages_read = false;

    /// Every `EffectsIds` key a notify of any of this ability's own steps
    /// names -- the union, because a swing gates on the whole combo's
    /// effects and not on whichever step happens to be playing when it is
    /// checked (`apply_ability_effects` does not know the step).
    /// `Bard_Music_Epic` has {1}; the three current 2H combos, whose
    /// montages carry no effect notify at all, have none
    /// (abilities/effect_lifetime.h).
    std::vector<int> effect_keys() const;

    /// This ability as the client's `AnimationIndex` names it.
    ///
    /// The index is a position in the ability's montage list, not a combo
    /// number. Measured: seven axe swings arrived as 0, 1, 2, 4, 0, 1, 2 --
    /// the 3 skipped because position 3 holds `WeaponCombo_04+` and position
    /// 4 holds `WeaponCombo_04`, and the client played the latter. So the
    /// `+` variants occupy indices of their own and position is what the
    /// client counts.
    ///
    /// `numbered` says whether the montage's own combo number agrees with the
    /// index, which it does for the first three and parts ways after. It is
    /// reported rather than enforced: requiring it would throw away exactly
    /// the steps that are hardest to get right.
    AbilityTiming for_step(int index) const;

    /// The fields step `index` stands (`ZoneWindow`), chosen the way
    /// `for_step` chooses its step: an index past the end is the first.
    const std::vector<ZoneWindow>& zones_for_step(int index) const {
        static const std::vector<ZoneWindow> none;
        if (steps.empty()) return none;
        const auto at = index <= 0 || static_cast<size_t>(index) >= steps.size()
            ? size_t{0} : static_cast<size_t>(index);
        return steps[at].zones;
    }

    /// How much of the montage before `until` is inside a lock window.
    float locked_before(float until) const;

    /// The rate this montage will actually play at, for a character whose
    /// speed stat reads `speed`.
    ///
    /// Derived, not measured, and not a constant of the ability. The client
    /// logs both numbers every time it plays a montage -- `InPlayRate`, the
    /// speed stat, and `FinalPlayRate`, what the animation runs at -- and
    /// the second follows from the montage's own notifies:
    ///
    ///     M = anim_end                       the act
    ///     L = lock windows inside [0, M]     played at rate one
    ///     X = M - L                          played at this rate
    ///
    ///     FinalPlayRate = X / (M / speed - L)
    ///
    /// The act has to take `M / speed` on the wall clock, the whole animation
    /// stretched by the stat; a lock window will not stretch, so the rest is
    /// slowed further until the sum comes out. At a speed of one the rate is
    /// one, and with no lock window it is the stat itself, which is what
    /// `Mage_Blink` and `General_Dodge` log.
    ///
    /// Checked against every pair in the client's logs -- 34 over 23
    /// montages: casts, instants, Frostbolt with two windows and a gap
    /// between them, three Firebolt steps, eleven weapon-combo swings --
    /// the worst miss is 0.010%, the rounding of the notify times
    /// (docs/montage-play-rate-formula.md, design generator
    /// --check). The earlier derivation from `cast_end` was the special case
    /// of a lock that begins exactly at the cast bar's end, true for twelve
    /// montages and 4.5% wrong for Frostbolt.
    ///
    /// A montage with no `AoCAnimEnd` has no act to measure and is handed
    /// back the stat. So is a stat so high that the act would have to end
    /// before its lock windows do: the client clamps that with
    /// `FGameAnimationSettings::MaxPlayRateMult`, whose value is not known,
    /// and the stat is the honest answer rather than an invented cap.
    double play_rate(double speed) const;

    /// Wall-clock seconds the montage takes from `from` to `to`, having been
    /// started or jumped to `from`.
    ///
    /// Montage time inside a lock window passes one to one; the rest passes
    /// at `rate`. A window engages when the montage plays through its
    /// beginning, so only a window that begins at or after `from` counts: a
    /// jump into the middle of one leaves the rate where it was. Measured
    /// both ways -- `Mage_Frostbolt` resumes at 2.3334 and its second window
    /// at 2.4883 runs at one (the montage ends 3.059 s after the trigger,
    /// 3.057 predicted); `Mage_MagmaField` resumes at 2.9327 inside a window
    /// that began at 1.9338, and it does not (5.132 s measured, 5.131
    /// predicted, 4.376 had it engaged).
    double wall_from(double from, double to, double rate) const;

    std::map<int, float> speeds;         // projectile speed by the key the record has
    // The montage's branching points. The client sends
    // ServerRequestBranchVerification when it reaches one, which makes them
    // the only moment of an animation the server can actually observe: the
    // gap between a trigger and that call, against these, is the offset
    // between the two clocks.
    std::vector<float> branch_times;
    std::vector<std::string> section_names;

    // How many times one use lands. The count is the number of launches the
    // animation makes, not the number of projectile records the ability
    // names: `Mage_Frostbolt` carries two records and fires once, and a wand
    // combo carries eight and fires once.
    size_t shots() const;

    // The events of one use, launches first, each with the record key it
    // names. A launch's key selects a projectile; a landing's selects a hit.
    const std::vector<AbilityEvent>& landings() const { return fires.empty() ? hits : fires; }
    bool throws() const { return !fires.empty(); }

    // When each of those lands, measured from the moment the ability was
    // triggered. A projectile is its launch plus the flight; anything else
    // lands when the animation says it does.
    std::vector<double> impacts(double distance_cm) const;

    // Where a montage time falls on the wall clock.
    //
    // Each landing, with the hit key the animation names for it. A launch
    // uses the speed of the projectile its notify names; the hit record a
    // projectile applies is the projectile's own, which is a layer this does
    // not read yet, so a launch reports key 0 -- the ability's first hit.
    // A landing that throws nothing carries the `HitKey` of its notify.
    /// `rate` is the speed the montage runs at, and everything a notify says
    /// is in montage seconds -- a flight is not. Mixing the two is what put
    /// `Mage_Firebolt`'s impact 90 ms ahead of its own projectile: the launch
    /// notify is at 0.22, the montage was running at 0.71, so the client fired
    /// at 0.31 s and the server had already landed the hit. On a target that
    /// died to it the client had nothing left to draw the impact on.
    /// `resume` is the montage time the client jumps to when the cast
    /// completes, and it is why a notify's own time is not where it happens.
    ///
    /// `Mage_Frostbolt` is the case. Its montage runs
    /// Default 0.0, CastLoopStart 1.3338, CastComplete 2.3334; the cast bar
    /// fills at 1.3251, the client branches there and jumps straight to
    /// CastComplete, and the projectile notify sits at 2.4984 -- a sixth of a
    /// second after the jump, not a second and a sixth after the cast. Played
    /// through linearly instead, as this did, the server fired 1.0 s of
    /// montage late and, at a play rate of 0.631, 1.58 s late on the wall. On
    /// a goblin that died to the bolt the death arrived a second and a half
    /// after the client had already drawn the impact.
    ///
    /// So a notify at or after the resume is reached by the jump: its
    /// distance from the branch is what counts, not its distance from zero.
    /// A montage that does not branch passes `resume` of zero and is
    /// unchanged.
    /// Where one montage time falls on the wall clock, the branch counted in.
    ///
    /// The one place that rule lives: `arrivals` uses it for every notify, and
    /// anything else that needs to know when a notify happens -- a projectile
    /// leaving, say -- must get the same answer or it will disagree with the
    /// hits beside it.
    ///
    /// The clock is `wall_from`: lock windows at one, the rest at `rate`. A
    /// notify behind the branch is the cast on the wall clock plus the way
    /// from the resume position to the notify, with only the windows that
    /// begin after the resume engaging.
    double at_wall(double montage_seconds, double rate, double resume) const;

    /// Whether a use of this record ends on the montage's own `length`
    /// rather than on `animation_free_at`, the per-step gate
    /// `begin_animation` already measured at the trigger
    /// (`GameServer::animation_seconds`, `game_server_abilities.inl`).
    ///
    /// True only on the base step -- `animation` non-positive, or past the
    /// steps this ability has, the same rule `for_step` itself uses -- and
    /// only when the client-memory export gave this montage a `length`.
    /// `AoCAnimEnd` (`gate()`) still decides when the *next* use may start;
    /// this says when *this* one's `ClientEndAbility` waits for the
    /// animation instead, which is what `length` gives it and `gate()`
    /// alone does not: through `at_wall`, Magma Field's `gate()` (3.2661)
    /// and `length` (4.3333) land about 1.6 s apart on the wall clock at a
    /// speed of 0.757937 (`test_ability_timing.cpp`). A later step has no
    /// `length` in either export, so it is left to end on its own gate via
    /// `animation_free_at`, never on step 0's.
    bool ends_at_length(int32_t animation) const;

    /// Which projectile record each launch of this montage throws, one
    /// entry per `fires` and in the same order.
    ///
    /// A launch that spawns its own throws its own key. One that fires an
    /// existing projectile takes one the montage has already put up -- and
    /// takes it *away*. `AoCAbilityComponent::SpawnedProjectiles` is a
    /// `TArray`, not a map, and `UAoCAnimNotify_FireProjectile::
    /// SelectionOrder` says which end of it a launch reads: `Oldest`, the
    /// class default, or `Newest` (`EProjectileSelectionOrder`, docs/client type layout).
    ///
    /// So several launches after several spawns are one projectile each, not
    /// the same one over and over. The counts say so on their own: Scatter
    /// Shot puts up nine in its first sixty milliseconds and fires nine
    /// without naming a key, Piercing Shot puts up two and fires twice, and
    /// the book's fourth step puts up 8 and 9 and fires twice -- one
    /// `Weapon_Book_Projectile` and one `Weapon_Book_Projectile_4`, which is
    /// what makes that step throw two different bolts rather than two of the
    /// same. Reading the newest for every launch, as this did, threw the
    /// fourth bolt twice and gave Scatter Shot nine homing arrows.
    ///
    /// A launch that names a key takes that projectile where it is standing
    /// -- Arcane Volley puts up seven and names each of them (7, 2, 1, 3, 4,
    /// 5, 6 in launch order) -- and where nothing of its own is standing it
    /// keeps its own key, which is all an ability with one projectile and
    /// several launches ever meant. Quick Wit's two montages both fire
    /// "key 1" and what flies is the one each put up a moment before: key 1
    /// on the Harm step, key 2 on the Help (docs/abilities.md).
    std::vector<int> launches() const;

    /// `excludes_enemy`, when given, answers whether a HitKey's own record
    /// rules the enemy out (abilities/notify_hits.h, `key_excludes_enemy`).
    /// Asked here because a montage with point hits used to be read off
    /// `hits` alone, and `Mage_PrismaticBeam`'s four -- keys 12-15, every one
    /// `..._AUDIOONLY` at `ApplicableTargets` 1, Self alone -- are excluded
    /// under that rule with nothing else in `hits` to land in their place.
    /// The beam's real damage is its `hit_windows`: key 11
    /// `Mage_PrismaticBeam_Recurse`, ticking every ~0.34 s. It lands bare,
    /// under its own record (`abilities/notify_hits.h`,
    /// `key_recurses_into_own_damage`), and deals through `_Dmg`, key 10, per
    /// tick of its own recursion (`game_server_combat.inl`, `walk_recursion`)
    /// -- not through a fallback to the ability's first Health hit. Key 1
    /// beside it, `Mage_PrismaticBeam_Arcane_Mana` (`ApplicableTargets` 3 too,
    /// so not excluded here, but a Mana hit -- `DamageMath::ability_damage`
    /// lands it for zero Health, not a swing).
    /// So a montage whose point hits can none of them land on an enemy is
    /// read as if it had none, and its windows are taken instead -- what
    /// already happens for a montage that never had a point hit at all,
    /// `Tank_Slam`'s.
    ///
    /// A montage's point hits and its window can also be two different
    /// records at once, neither excluded: `Mage_Blizzard` fires four key-2
    /// `Chilled_Hit` notifies, `ApplicableTargets` 2 the same as everything
    /// else here, so `lands_on_enemy` is true and the montage takes this
    /// branch outright -- and used to leave its key-1 `hit_windows` entry,
    /// `Shard_Damage`'s own fourteen ticks, unread beside them.
    /// `DamageCatalog::base_for` made that worse: key 2 is in no
    /// `ability-damage.json` row for this ability at all, so `read(id, 2)`
    /// is false and `base_for` fell through to the ability's only *known*
    /// key's coefficient -- key 1's 0.5, Shard Damage's own number, landed
    /// on the Chilled blow instead. `deals_damage`, below, is what reads the
    /// window in beside the hits rather than never at all.
    ///
    /// A montage may have neither: `Tank_TremoringBellow`'s one notify, key
    /// 1 `Tank_TremoringBellow_StompPackage`, is `ApplicableTargets` 1 --
    /// Self alone -- and opens no window at all. Falling to an empty windows
    /// loop there left the caller with nothing timed, and both
    /// `strike_volume` and `strike_active_target` read an empty list as "no
    /// animation timing for this record" and invented a landing under key 0
    /// at once -- undoing the exclusion for the ability's first Health hit
    /// and eleven others shaped the same way (`Cleric_DivineFlare`,
    /// `_ChainsOfRestraint`, `Ranger_VineField`, `Summoner_Void`,
    /// `Tank_IntimidatingAura`, `Mage_Elemental_Empowerment`,
    /// `Cleric_BlessWeapon`, `Cleric_WingsOfSalvation`, `Cleric_Judgment`'s
    /// step 1, `Bard_Saga`'s steps 0/2/5 -- docs/open-defects.md). So a
    /// montage with no window either keeps its own excluded hits, at their
    /// own notify time: still excluded from the enemy at landing
    /// (`key_excludes_enemy`), but timed for whatever reads a caster-only
    /// key in its own right -- `self_recursions`, which is how
    /// `Tank_TremoringBellow_StompPackage`'s recursion onto `_Stomp` and
    /// `_Shout` is timed at all.
    ///
    /// A caller with no notion of "excludes the enemy" -- `self_impacts`,
    /// whose landing is not on one -- passes nothing and keeps the old
    /// reading.
    ///
    /// `deals_damage`, when given, answers whether a HitKey's own record is
    /// one `DamageCatalog` read a coefficient for -- the same test
    /// `NotifyHit::damages` uses (abilities/notify_hits.h): the key was read
    /// at all, and read moving Health with a positive coefficient. Asked
    /// only in the point-hit branch, to add a window's ticks *beside* the
    /// point hits already read there rather than in their place -- a montage
    /// can fire a point hit under one key and open a window under a
    /// different one, each its own record, `Mage_Blizzard`'s `Chilled_Hit`
    /// and `Shard_Damage` among them.
    ///
    /// `lands_beside_launches`, when given, answers whether a montage that
    /// throws lands one of its own point hits as well, under that hit's own
    /// key and at its own notify time, beside its launches. A throwing
    /// montage otherwise lands its launches alone and none of its point
    /// hits, as it always has. `Tank_Grapple` is why the question exists: it
    /// fires its projectile at 0.4352 s and strikes key 3,
    /// `Tank_Grapple_Teleport_Hit`, at 1.0489 s (design/ability-gates.json),
    /// and retail lands both -- the capture confirms `Tank_Grapple_Hit` off
    /// the projectile and then the key-3 hit, whose teleport is the pull
    /// (docs/grapple-pull.md, "What the wire shows"). Asked per key, so which
    /// point hits come back is the caller's choice, and the caller chooses
    /// only that teleport today (`GameServer::strike_active_target`): the
    /// other throwing montages' point hits, `Ranger_Headshot`'s
    /// `Ranger_Headshot_Check_Target` among them, still land nothing, and
    /// that is a question of their own (docs/open-defects.md).
    std::vector<AbilityEvent> arrivals(double distance_cm, double rate = 1.0,
                                       double resume = 0.0,
                                       const std::function<bool(int)>& excludes_enemy = {},
                                       const std::function<bool(int)>& deals_damage = {},
                                       const std::function<bool(int)>& lands_beside_launches = {}) const;

    // The speed of the projectile a launch names. A notify that names none
    // falls back to the ability's first record, which is what an ability
    // with a single projectile and several launches means.
    float speed_of(int projectile_key) const;
};

/// The step a press plays for the instrument the character owns: the one
/// whose montage ends with "_<Instrument>" for an owned
/// "Bard_Passive_Instrument_<Instrument>" (a Bard Music's steps are
/// `..._Fiddle`, `..._Flute`, `..._Drum`, then `ABLT_Bard_Music_Off`).
/// The client picks it for its own press -- every Music on 2026-09-26, Flute
/// bought, played `..._Flute` -- by conditions the export does not carry
/// (`ConditionalBranchesIds`), so a server-made press (`!cast`) sent step 0,
/// `..._Fiddle`, from 2026-09-27 00:39 on. Nothing for an ability with no
/// such step or a character with no instrument.
inline std::optional<int> instrument_step(const AbilityTiming& timing, const std::vector<std::string>& owned_skills) {
    constexpr std::string_view kInstrument = "Bard_Passive_Instrument_";
    for (const auto& skill : owned_skills) {
        if (skill.rfind(kInstrument, 0) != 0) continue;
        const auto tail = "_" + skill.substr(kInstrument.size());
        for (size_t i = 0; i < timing.steps.size(); ++i) {
            const auto& montage = timing.steps[i].montage;
            if (montage.size() >= tail.size() && montage.compare(montage.size() - tail.size(), tail.size(), tail) == 0)
                return static_cast<int>(i);
        }
    }
    return std::nullopt;
}

/// The step press `press` (from 0) of a series plays for a weapon combo: the
/// chain's own steps in turn, skipping the `+`, `_Proc` and `_Alt` variants
/// the client picks by conditions the export does not carry (`_Alt`: the
/// 2H mace, halberd and martial staff's step 3 and 4 proc montages, so their
/// plain chain is [0,1,3,5], not all six). Keith's rapier
/// swings on 2026-09-28 arrived as 0, 1, 2, 3, 5 (`WeaponCombo_1H_SWD_STB_05+`
/// is step 4); a server-made press (`!cast`) sent 0 every time, so a bot
/// never swung past the first hit. Nothing for a montage with one step.
/// With `proc` the chain plays the variant instead of its plain twin
/// (`..._05+` for `..._05`), the step whose hit carries `ComboStep.ProcHit`,
/// the only one a finisher pick (Wounded, Heartseeker, Bullseye) reacts to.
inline std::optional<int> combo_step(const AbilityTiming& timing, int press, bool proc = false,
                                       bool extended = true) {
    const auto is_variant = [](const std::string& montage) {
        return montage.find('+') != std::string::npos || montage.find("_Proc") != std::string::npos ||
               montage.find("_Alt") != std::string::npos;
    };
    const auto base_of = [](std::string montage) {
        if (const auto at = montage.find("_Proc"); at != std::string::npos) montage.erase(at, 5);
        if (const auto at = montage.find("_Alt"); at != std::string::npos) montage.erase(at, 4);
        std::erase(montage, '+');
        return montage;
    };
    // The Daggers' plain last step is `..._07__Montage` under `..._07+_Montage`.
    const auto plain_of = [](std::string montage) {
        for (auto at = montage.find("__"); at != std::string::npos; at = montage.find("__")) montage.erase(at, 1);
        return montage;
    };
    std::vector<int> chain;
    std::vector<int> beams;
    for (size_t i = 0; i < timing.steps.size(); ++i) {
        const auto& montage = timing.steps[i].montage;
        // The wand's beam montages are conditional shots beside its six plain ones.
        if (montage.find("_Beam") != std::string::npos) {
            const bool again = std::any_of(beams.begin(), beams.end(), [&](int seen) {
                return timing.steps[static_cast<size_t>(seen)].montage == montage;
            });
            if (!again) beams.push_back(static_cast<int>(i));
            continue;
        }
        if (!proc) {
            if (!is_variant(montage)) chain.push_back(static_cast<int>(i));
            continue;
        }
        if (is_variant(montage)) {
            chain.push_back(static_cast<int>(i));
            continue;
        }
        bool has_variant = false;
        for (const auto& other : timing.steps)
            if (is_variant(other.montage) && base_of(other.montage) == plain_of(montage)) has_variant = true;
        if (!has_variant) chain.push_back(static_cast<int>(i));
    }
    // The wand's Deadly finisher is a beam, and its Deadly extended finisher a second one: they stand in
    // place of the chain's last two plain shots (weapon-combos.txt, the Wand's branches).
    if (proc && !beams.empty() && chain.size() > beams.size())
        for (size_t k = 0; k < beams.size(); ++k) chain[chain.size() - beams.size() + k] = beams[k];
    // Without an extended-finisher pick the chain ends on the plain finisher, one hit short of what
    // it plays with one (`WeaponCombo_ExtendedFinisherProcEligible` in the entries' conditions).
    if (!extended && chain.size() > 2) chain.pop_back();
    if (chain.size() < 2 || press < 0) return std::nullopt;
    return chain[static_cast<size_t>(press) % chain.size()];
}

class TimingCatalog {
public:
    static TimingCatalog load(const std::filesystem::path& path);

    /// Take from `other` only the abilities this catalog has no animation for.
    ///
    /// Two exports cover this, and neither covers it alone. The client-memory
    /// one carries the projectile and hit keys a landing names, but only for
    /// the montages a session had loaded -- 314 of 2130, and five of the
    /// twenty-two weapon combos. The container one is read off disk and
    /// covers every ability, but the keys live in the notify objects, which
    /// it does not read. So the richer file wins wherever it has an entry and
    /// the other fills the silence, which is what an unarmed combo needs:
    /// with no record at all `begin_animation` frees the character at once,
    /// and a dagger swung as fast as the key repeats.
    size_t fill_from(const TimingCatalog& other);

    /// Take the hit and projectile keys `other` has, onto the times this
    /// catalog already holds.
    ///
    /// Which of the two exports is right about *when* changed: the containers
    /// tell a point notify from a state and the client-memory one does not,
    /// so the times come from the containers now. The containers read the
    /// notify objects themselves these days too ("A weapon combo's steps
    /// fire their own hits", docs/open-defects.md), so a container event may
    /// already carry the real key -- adopting is then only confirming it,
    /// never overwriting it with a different moment's key. A key already
    /// read is left alone once the client's own reading of the same asset
    /// names that same key at the same moment; only a key the container has
    /// none of, or one that disagrees with every client event at that
    /// moment, is replaced ("Adopting keys pasted the first client event
    /// onto every container event at a moment", docs/open-defects.md).
    /// A projectile's speed, from the records, where this catalog has none.
    ///
    /// The containers cannot carry one: a speed is design data and not an
    /// animation notify. The client-memory export carries one only for the
    /// montages that client had loaded -- 20 of the 182 abilities whose
    /// montage launches something. The other 162 read as zero, and
    /// `arrivals` reads a zero speed as no flight at all, so their damage
    /// landed the instant the throw notify fired: `Tank_Tomahawk` killed
    /// what it was thrown at before the axe left the hand, reported live
    /// 2026-09-17 (docs/open-defects.md).
    ///
    /// `design/projectile-trajectories.json` holds the records a live session
    /// did read, and `ProjectilePathCatalog` already loads it for the
    /// sweeping projectiles. This takes a speed from there for any ability
    /// that has none of its own -- never over one it has, because the
    /// client's own reading of a montage it had loaded is the better of the
    /// two.
    ///
    /// It does not close the hole. The records the other export never saw
    /// have no speed anywhere, and reading `FProjectileRecordBase::Speed`
    /// out of CacheDB is what would (docs/open-defects.md).
    size_t adopt_speeds_from(const ProjectilePathCatalog& paths);

    /// A projectile's speed from `design/projectile-speeds.json`, the join of
    /// the ability records' `ProjectilesIds` with the speeds read out of
    /// CacheDB (`design generator`).
    ///
    /// This is the one that reaches the abilities no live session ever
    /// played -- 158 of the 161 that had no speed anywhere once
    /// `adopt_speeds_from` was done. The three left, RockElemental's own test
    /// abilities, name no `ProjectilesIds` at all
    /// (docs/open-defects.md). The other sources come first and are never
    /// overwritten: a speed the client itself read off a loaded montage is
    /// the closest to what the client will do with it.
    size_t adopt_speeds(const std::filesystem::path& path);

    size_t adopt_keys_from(const TimingCatalog& other);

    bool empty() const { return records_.empty(); }
    size_t size() const { return records_.size(); }
    /// Every animation, for a caller checking a rule across the whole export
    /// rather than one ability at a time.
    const std::map<std::string, AbilityTiming>& all() const { return records_; }

    /// An ability's timing record by its id, through the catalog that names
    /// it (`AbilityCatalog`); nothing for an ability either does not know.
    template <typename Abilities>
    const AbilityTiming* timing_of(const Abilities& abilities, uint64_t ability_id) const {
        const auto* definition = abilities.find(ability_id);
        return definition ? find(definition->name) : nullptr;
    }

    const AbilityTiming* find(std::string_view ability) const;

private:
    std::map<std::string, AbilityTiming> records_;
};
}
