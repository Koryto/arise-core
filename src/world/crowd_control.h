#pragma once
// What a standing effect forbids the combatant it stands on
// (docs/open-defects.md, "Crowd control is tagged and exported, and only the
// hard locks are acted on").
//
// The game says what an effect *is* in its tags, and a stun says so in one:
// fifteen records in design/effect-records.json carry `Debuff.Stunned`, from
// `General_Stun` and `Status_Stunned` to the players' own -- Bard_Marionette,
// Cleric_ChainsOfRestraint_Stun -- and the hits that put them on include
// Tank_Vengeance_3, Summoner_SoulFlare_Damage and
// Cleric_ChainsOfRestraint_EndHit_Binding. `EffectEngine::put_on` copies a
// record's tags onto the effect it holds (net/effect_engine.h), so what is
// standing on a combatant can be asked what it is without the catalog.
//
// The knockdowns and the sleeps are the same kind of thing, and the data
// files them with the stuns in two places. `CrowdControlConstraint.Hard` is
// on 20 records and on nothing but locks: 11 of the 15 stuns, all 5
// `Debuff.Incapacitated` (Status_Incapacitated, which Mage_Slumber_Aoe,
// Rogue_SleepDart, Fighter_KnockOut, Cleric_Condemn_Hit and the Bard's
// Mesmerizing dance put on; Ancient_One_Siren_Mesmerized; and the Summoner
// hunter pet's three) and 4 of the 5 `Debuff.Tripped` (Status_Tripped,
// General_Knockdown, General_Knockdown_3s, Bear_RavageTripped_Effect). And
// the game's diminishing returns treat the three as one family: every one of
// them that ticks ticks `DisableEvasion_Hard_T1/T2_Buildup` and `_Lockout`,
// and `DisableEvasion_Hard_T2_Lockout` takes Status_Stunned, Status_Tripped
// and Status_Incapacitated off together -- where the movement locks (snares,
// roots, chills, freezes) have their own `DisableEvasion_Movement_*` and the
// silences and the disarm theirs, `DisableEvasion_Activation_*`. So the
// constraint's three values read as what each family constrains: movement,
// ability activation, or -- Hard -- both. That last is this server's reading
// of the families; no record says it.
//
// The sleeps are held out of `standing_lock`/`locks` below on purpose, still: what
// wakes one early -- a fragile-effect record
// (`FEffectRecordBase::FragilityDefinitionsIds`, +0x5F0;
// `FFragileEffectDefRecordBase`: `ShouldBreakEffectImmediately`, an
// `EffectBreakThreshold`) -- is not exported or read here, and
// `Status_Incapacitated` has no end or removal hook of its own to say
// otherwise. `lock_refusing_use`, which asks `standing_lock` for a player's own
// ability trigger, stays tag-only for exactly that reason: refusing a
// player's use under a sleep nothing here can break is still a guess.
//
// But a sleep stops a creature from swinging and from chasing regardless,
// and the tag was never the only evidence of that -- a round-six live test
// (2026-09-25) found a goblin held in `Ranger_SleepTrap_Sleep` going on
// swinging and chasing for its whole ten seconds. That record carries no
// tag at all, not even `CrowdControlConstraint.Hard`
// (design/effect-records.json:29574), yet its own `crowd_control_id` names
// `General_Stun`, `AppliedStatus` 7 -- `DisableMovement | DisableRotation |
// DisableAbilities` -- the identical record `Status_Stunned` and
// `Status_Tripped`'s own trips carry (design/crowd-control-records.json:
// 126-132). `locks_abilities` and `locks_movement`, below, ask that record
// too, OR'd with the tag test; they are asked only by the creature's own
// gates (`GameServer::tick_npc_attacks`, `tick_npc_movement`), not by
// `lock_refusing_use`, so a player's own trigger is refused exactly as it
// was before this. Whether retail wakes `Ranger_SleepTrap_Sleep` early is
// not this server's finding to make: the fragile-effect table
// (`FEffectRecordBase::FragilityDefinitionsIds`, +0x5F0) is not exported
// here, so nothing citable says a hit breaks it, and it holds a creature
// for its ten seconds (times DisableDurationMod) whole, the same as a
// stun with no exported break of its own either.
//
// What is exported and read is the tag `Debuff.Incapacitated`
// (design/effect-records.json), which `Status_Incapacitated` -- what
// `Rogue_SleepDart`, `Fighter_KnockOut`, `Cleric_Condemn_Hit`,
// `Bard_Dance_Mesmerizing_Hit` and `Mage_Slumber_Aoe` put on
// (design/effect-records.json "hits") -- the Summoner hunter pet's two
// incaps and `Ancient_One_Siren_Mesmerized` all carry, and
// `Ranger_SleepTrap_Sleep` does not. Every one of them shares
// `General_Stun` too, and the record test locks them the same way.
// Develop held this family out of the record test (a carve-out on
// `Debuff.Incapacitated`), for fear of a fight-changing amount of free hits
// on a sleep nothing here wakes early (docs/open-defects.md, reading 3).
// The merge with playtest drops that carve-out for the creature's own
// gates: playtest's creature AI held a creature under anything carrying
// `CrowdControlConstraint.Hard` -- the sleeps included -- and stopped its
// swing, which was played and kept (ed23fcc0). So a slept creature neither
// swings nor chases for the sleep's clock, the same as under
// `Ranger_SleepTrap_Sleep`. The tag test (`locks`, `standing_lock`) and so
// a player's own trigger (`lock_refusing_use`) are unchanged: a sleep
// still refuses nothing a player does.
//
// The fifth trip is why the constraint is asked and not only the tag.
// `Status_Tripped_Recently` carries `Debuff.Tripped` and nothing else: a
// hidden two-second marker that Status_Tripped's end, expiry and removal
// hits put on, so that `Tank_GroundPound_Trip_Hit` -- which trips only when
// `GetEffectCountByTag(GetTarget(), "Debuff.Tripped") == 0` -- cannot trip
// the same target again straight away. It is an immunity window, not a lock,
// and counted as one it would add two seconds to every knockdown.
//
// That the tags are what stop a combatant acting is this server's reading,
// not the game's code, and `standing_lock`/`locks`/`lock_refusing_use` keep reading
// only them. Retail's own mechanism is a crowd-control record:
// `FEffectRecordBase::CrowdControlId` (+0x5A8) names one, and
// `FCrowdControlRecordBase::AppliedStatus` is a set of `ECrowdControlStatus`
// flags one of which is `DisableAbilities`, beside `AnimationRequest`, whose
// first value is `Stunned` (docs/client type layout, client type layout).
// Both are exported now (`design generator`,
// `design generator`, `design/crowd-control-records.json`,
// `abilities/crowd_control_record_catalog.h`), first for the wire state a
// lock or a snare sends (`protocol/emit/crowd_control_state_codec.h`,
// docs/abilities.md, "What makes a tripped creature fall") and now, through
// `locks_abilities`/`locks_movement`, for the question this file answers
// too: whether a lock stops a creature acting. The tags are still read
// first, and for the stun and the knockdown they agree with the record's
// own `AppliedStatus`.
//
// Not read even by the record test: the silences and the disarm, whose
// records say *that* they constrain ability activation and not *which*
// abilities -- `FCrowdControlRecordBase::AbilitiesToDisableId`, an
// ability-disable record whose `Filter` is an expression, not exported.
// `Status_Silence`/`Status_Disarm` carry `DisableAbilities` too (applied
// status 4), the same bit a stun sets, but their `AnimationRequest` is
// `None` where a stun's and a trip's is `Stunned`/`Tripped`
// (design/crowd-control-records.json) -- `relevant_crowd_control`, below,
// turns down a record on that alone, the same test
// `GameServer::triggering_crowd_control` applies to what the wire sends, so
// nothing here reads a silence or a disarm's bit as a blanket refusal.
//
// Petrified, Frozen and Feared are not all one answer any longer, now that
// the record is read: `Basilisk_Petrify`, `RockMonster_Petrify` and
// `Status__Petrified` (design/effect-records.json:5463, 30900, 34172),
// `ElderDragon_Ice_Frozen` (:16770) and `GraveyardGolem_Terrify` (:20974)
// each name `General_Stun` too, so `locks_abilities`/`locks_movement` lock
// a creature under any of them, the same evidence as the sleep above.
// Rooted is narrower, now: `General_Root`, `Tank_Grapple_Root`
// (`AppliedStatus` 1, `DisableMovement` alone) and `Status_Frozen_Root`
// (11, `DisableMovement` with `DisableRotation` and `Emplace`) carry
// `AnimationRequest` `None`, same as a silence's or a disarm's, but
// `locks_movement` reads their bit unfiltered (below), so `Status_Rooted`,
// `Ranger_AirStrike_Root`, `Tank_Grapple_Root`, `Status_Frozen` and
// `Rafflesia_SteadfastRoot_SelfRoot_Effect` -- a creature rooting itself --
// now lock a creature's chase and walk, though not its swing:
// `locks_abilities` still turns all three records down, the same
// `relevant_crowd_control` filter a silence's or a disarm's
// `DisableAbilities` meets, because none of the three sets that bit either
// (fixed 2026-09-25, docs/open-defects.md). A snare locks nothing:
// `General_Snare` and every other snare record carry the Snare bit (16) and
// no `DisableMovement`. It slows a creature's chase and walk instead, by the
// share of its speed the standing snares' `SnareValue` takes away
// (`movement_scale`, below; fixed 2026-09-25, docs/open-defects.md).
// Staggered is still open: `Status_Staggered` names no crowd-control record
// at all.
#include "abilities/crowd_control_record_catalog.h"
#include "abilities/effect_record_catalog.h"
#include "protocol/emit/crowd_control_state_codec.h"
#include "world/character.h"
#include "world/npc_effect_context.h"
#include "world/status_effects.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace aoc::world {

/// The tags a lock carries. A child of one counts too: `EffectContext::tagged`
/// matches a tag and everything under it, without regard to case, which is
/// how the game's own `GetEffectCountByTag` asks.
inline constexpr const char* kStunnedTag = "Debuff.Stunned";
inline constexpr const char* kTrippedTag = "Debuff.Tripped";
/// What the data puts on the stuns, the sleeps and the knockdowns and on
/// nothing else.
inline constexpr const char* kHardConstraintTag = "CrowdControlConstraint.Hard";
/// What the sleeps and the knock-outs carry and the stuns and the
/// knockdowns do not (design/effect-records.json): `Status_Incapacitated`,
/// the Summoner hunter pet's two incaps and `Ancient_One_Siren_Mesmerized`.
/// `locks` holds an effect with this tag out of the tag test below, so a
/// sleep refuses nothing a player does (`lock_refusing_use`); a creature's
/// own gates (`locks_abilities`/`locks_movement`) no longer hold it out of
/// their crowd-control-record test -- see the file comment above.
inline constexpr const char* kIncapacitatedTag = "Debuff.Incapacitated";

/// Whether an effect is a stun, whatever its clock says.
inline bool stuns(const StatusEffect& effect) {
    return EffectContext::tagged(effect.tags, kStunnedTag);
}

/// Whether an effect is a lock, whatever its clock says: a stun, or a
/// knockdown the data files among the hard crowd control. Not a sleep or a
/// knock-out (`Debuff.Incapacitated`), though it carries the same
/// constraint: held out until what breaks one is known (above).
///
/// A stun is a stun on its tag alone. Four of the fifteen carry no
/// constraint -- Cleric_ChainsOfRestraint_Stun and General_Stun_NoDR among
/// them, which is the point of the second name: no diminishing returns --
/// and nothing about them says they stop less. A trip is one only with
/// `CrowdControlConstraint.Hard` beside it, which leaves out
/// `Status_Tripped_Recently`, the re-trip immunity above.
bool locks(const StatusEffect& effect);

/// The lock that stands on a combatant now, or none: an effect that is a
/// lock and has an end, and that end is still to come. The first found; a
/// caller that says why a combatant cannot act names this one.
///
/// The end is not a formality. `put_on` leaves `expires` at zero when the
/// duration does not come to a positive number of seconds (net/effect_engine.h,
/// the `seconds && *seconds > 0` test) -- and `EffectHolder::reap` never takes
/// off an effect with no end while the creature lives. A lock's duration is
/// usually `N * EvalFormula(DisableDurationMod)`, and that formula reads both
/// sides (design/stat-formulas.json, DisableDurationMod; the equation
/// 0x5429e481f5c70556 in design/stat-equations.json): `1 +` the instigator's
/// DisableDuration, times `1 -` the target's DisableReduction. So a lock can
/// stand with no end two ways -- its expression did not evaluate, which is a
/// fault here, or it evaluated to nothing, which is the game's own answer for
/// a target whose DisableReduction has reached one: immune. One record has
/// no duration of its own at all -- Bear_RavageTripped_Effect, whose hits
/// give it 2.75 seconds -- and would stand the same way if put on without
/// one. None of the nineteen is meant to last forever -- not one of them
/// is `infinite_duration` -- and counting such a lock would keep the
/// combatant from acting until it died. So none locks; the creature tick
/// names it (`lock_without_end`) so that the fault, where it is one, is
/// seen. An effect whose end has come is not a lock either, though it is
/// still in the list until the next reap.
const StatusEffect* standing_lock(const std::vector<StatusEffect>& effects,
                                  std::chrono::steady_clock::time_point now);

/// The lock that refuses a character's ability trigger, or none -- the rule
/// `GameServer::handle_ability_trigger` applies to every trigger, catalogued
/// ability or not, before its cooldown or cost is looked at.
///
/// A locked character uses nothing. That is the game's rule without being
/// any record's: `EAbilityFailureType::CasterStunned` (4 of 53) is how the
/// client says so. The ability record has no `bUsableWhileStunned` beside
/// the `bUsableInAir` and `bUsableWhileMounted` it has for other states
/// (docs/client type layout, FAoCAbilityRecordBase), but two things that are not
/// exported may carry an exemption: the record's `CanBreakEffects` (an
/// expression, +0xB50) and `EffectsToBreak` (a tag container, +0xBA0) -- an
/// ability that breaks `Debuff.Stunned` would have to be usable under one --
/// and the `TestsToIgnore` set `UAoCAbilityComponent::CanUseAbility` takes,
/// which lets a call site skip the CasterStunned test. Neither is read, so
/// no ability is excused (docs/open-defects.md).
///
/// `continuing` is a trigger that only repeats a held ability already
/// running -- the client repeats a block's every frame while the key is down
/// (abilities/animation_gate.h, `renews_hold`). That is not a use, and a
/// lock landing mid-block does not end it here: whether retail cuts a use
/// short when a lock lands has not been seen, and refusing the repeats would
/// let the hold lapse and take the block away. Any other trigger is a use,
/// and is refused while a lock stands. `GameServer::interrupt_locked_uses`
/// does end a use still playing when a lock lands, on inference rather than
/// a capture (docs/open-defects.md, "A cast cancelled by a roll") -- but
/// never a drain, so a held block (`General_Guard`) is not cut short there
/// either.
inline const StatusEffect* lock_refusing_use(const CharacterSnapshot& state, bool continuing,
                                             std::chrono::steady_clock::time_point now) {
    if (continuing) return nullptr;
    return standing_lock(state.status_effects, now);
}

/// Whether an effect is a lock standing with no end -- one whose duration did
/// not evaluate, or came to nothing. It stops nobody (`standing_lock`); this
/// is so it can be said out loud rather than passed over in silence. It asks
/// one effect, not the holder, so that every such record on a creature is
/// named and not only the first.
inline bool lock_without_end(const StatusEffect& on) {
    return locks(on) && !on.expires.time_since_epoch().count();
}

/// Whether a crowd-control record is one this server treats as a lock: it
/// snares, or its own request animates a stun, a trip or a Custom montage.
/// Stun and trip are the only two requests
/// `protocol/emit/crowd_control_state_codec.h`'s `end_lead` cites a captured
/// montage lead for. The same test `GameServer::triggering_crowd_control`
/// applies to what the wire sends (`net/game_server/game_server_combat.inl`,
/// "crowd-control state"), asked here too rather than repeated, so the two
/// cannot silently disagree about which records count.
/// A `Custom` request's montage comes from the record itself rather
/// than a creature's animation Blueprint, and the native client computes its end after playing it.
/// Left out on purpose: `AppliedStatus` 15 (four records,
/// none any capture's stream covers); and a silence or a disarm's `None`
/// request, whose own `DisableAbilities` is filtered by an ability-disable
/// record not exported (`FCrowdControlRecordBase::AbilitiesToDisableId`) and
/// so is not the blanket refusal a stun's is (see the file comment above).
bool relevant_crowd_control(const aoc::abilities::CrowdControlRecord& record);

/// Whether a non-displacing, non-animated crowd-control record still carries
/// `AppliedStatus` bits that retail's `CrowdControlState.StatusFlags` ORs onto
/// the actor (protocol notes, protocol-ref):
/// roots (`General_Root`, `Tank_Grapple_Root`, `Status_Frozen_Root`,
/// `Crocodile_Clench_Root`, `CyclopsShaman_RootFissure_Root`), `Status_OffBalance`,
/// silences, disarm, exhaust, and phase-out. Kept separate from
/// `relevant_crowd_control` so `locks_abilities` does not treat a silence or
/// disarm as a blanket lock.
bool wire_status_crowd_control(const aoc::abilities::CrowdControlRecord& record);

/// `effect`'s own crowd-control record, when it names one at all, or null
/// for an effect with no link. Resolved by name:
/// `EffectRecordCatalog::find_by_id` is an id-by-id walk not meant for a
/// per-tick path (abilities/effect_record_catalog.h, "A walk, not an
/// index"), where `find` by name is the map lookup, and `put_on` sets
/// `effect.name` and `effect.record` from the same record together
/// (net/effect_engine.h) so the two never name different rows.
///
/// Unfiltered by `relevant_crowd_control` -- `locks_movement`, below, asks
/// this one rather than `resolved_crowd_control`, because a movement lock
/// has no partial-filter record the way `DisableAbilities` has
/// `AbilitiesToDisableId` (abilities/crowd_control_record_catalog.h): there
/// is nothing for an `AnimationRequest` of `None` to be standing in for, so
/// the `DisableMovement` bit alone decides (fixed 2026-09-25: `General_Root`,
/// `Tank_Grapple_Root` and `Status_Frozen_Root` all carry that bit and
/// `AnimationRequest` `None`, and `Status_Rooted`, `Ranger_AirStrike_Root`,
/// `Tank_Grapple_Root`, `Status_Frozen` and
/// `Rafflesia_SteadfastRoot_SelfRoot_Effect` used to keep walking and
/// chasing under them, docs/open-defects.md).
const aoc::abilities::CrowdControlRecord* own_crowd_control(
        const StatusEffect& effect,
        const aoc::abilities::EffectRecordCatalog& effect_records,
        const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records);

/// `effect`'s own crowd-control record, when it names one
/// `relevant_crowd_control` accepts too, or null -- for an effect with no
/// link at all, or one this server does not act on: `own_crowd_control`'s
/// lookup, filtered.
///
/// This is also `GameServer::triggering_crowd_control`'s own answer
/// (net/game_server/game_server_combat.inl), which forwards to it rather
/// than keeping a second copy of the same lookup, so the wire state a lock
/// or a snare sends and what `locks_abilities` below resolves can never
/// silently disagree about which records count. It carries no tag test of
/// its own, so the wire path sends the crowd-control state a
/// `Status_Incapacitated` or a sleep's own record calls for, and a
/// creature's own gates now lock under the same record.
inline const aoc::abilities::CrowdControlRecord* resolved_crowd_control(
        const StatusEffect& effect,
        const aoc::abilities::EffectRecordCatalog& effect_records,
        const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records) {
    const auto* crowd_control = own_crowd_control(effect, effect_records, crowd_control_records);
    return crowd_control && relevant_crowd_control(*crowd_control) ? crowd_control : nullptr;
}

/// Whether `effects` forbids using an ability right now -- the swing gate's
/// own question (`GameServer::tick_npc_attacks`, before `begin_swing`): the
/// tag test above (`standing_lock`), OR'd with a standing effect's own
/// crowd-control record carrying `DisableAbilities`
/// (`CrowdControlRecord::disables_abilities`). `Ranger_SleepTrap_Sleep`
/// carries no tag at all -- only its record does (`General_Stun`, flags 7,
/// see the file comment) -- which is why the tag test alone let a slept
/// creature go on swinging (round 6, 2026-09-25).
///
/// An effect tagged `Debuff.Incapacitated` (`kIncapacitatedTag`) --
/// `Status_Incapacitated` and kin -- is NOT held out of the record test, though
/// `standing_lock` holds it out of the tag test above: a slept creature does
/// not swing, as playtest's creature AI had it (file comment). Its
/// break-on-damage is still not read, so it sleeps its whole clock. The body
/// is in crowd_control.cpp.
bool locks_abilities(const std::vector<StatusEffect>& effects,
                            std::chrono::steady_clock::time_point now,
                            const aoc::abilities::EffectRecordCatalog& effect_records,
                            const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records);
inline bool locks_abilities(const EffectHolder& held, std::chrono::steady_clock::time_point now,
                            const aoc::abilities::EffectRecordCatalog& effect_records,
                            const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records) {
    return locks_abilities(held.effects, now, effect_records, crowd_control_records);
}

/// Whether `effects` forbids moving right now -- the chase and the walk
/// hold's own question (`GameServer::tick_npc_attacks`,
/// `tick_npc_movement`): the tag test (`standing_lock`) OR'd with a standing
/// effect's own crowd-control record carrying `DisableMovement`
/// (`CrowdControlRecord::disables_movement`), `Debuff.Incapacitated` not
/// held out, the same as in `locks_abilities`. Asked of
/// `own_crowd_control`, unfiltered, not the filtered `resolved_crowd_control`
/// `locks_abilities` still asks: a movement lock has no partial-filter
/// record the way `DisableAbilities` has `AbilitiesToDisableId`
/// (abilities/crowd_control_record_catalog.h), so there is nothing for an
/// `AnimationRequest` of `None` to be standing in for, and the bit alone
/// decides.
///
/// `General_Root`, `Tank_Grapple_Root` (`DisableMovement` alone) and
/// `Status_Frozen_Root` (`DisableMovement` with `DisableRotation` and
/// `Emplace`) all carry `AnimationRequest` `None` and all reach this test
/// now: `Status_Rooted`, `Ranger_AirStrike_Root`, `Tank_Grapple_Root`,
/// `Status_Frozen` and `Rafflesia_SteadfastRoot_SelfRoot_Effect` -- a
/// creature rooting itself -- used to keep walking and chasing under them
/// (fixed 2026-09-25, docs/open-defects.md). None of the three sets
/// `DisableAbilities`, so `locks_abilities` is unaffected and a
/// movement-only lock still lets a swing already in reach begin
/// (`tick_npc_attacks`). `Status_Silence`, `Status_Disarm`,
/// `Status_Exhaust` and `Summoner_PhaseOut` -- the `DisableAbilities`-alone
/// records -- stay refused by `locks_abilities` exactly as before: unlike a
/// movement lock, `DisableAbilities` does have a partial-filter record
/// (`AbilitiesToDisableId`, not exported), so their own `AnimationRequest`
/// of `None` still keeps them out rather than becoming a blanket refusal.
/// `General_Stun`/`General_Trip`, `AppliedStatus` 7 and animated, still lock
/// both through the filtered test too, so the two agree wherever the wire
/// itself locks something.
bool locks_movement(const std::vector<StatusEffect>& effects,
                           std::chrono::steady_clock::time_point now,
                           const aoc::abilities::EffectRecordCatalog& effect_records,
                           const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records);
inline bool locks_movement(const EffectHolder& held, std::chrono::steady_clock::time_point now,
                           const aoc::abilities::EffectRecordCatalog& effect_records,
                           const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records) {
    return locks_movement(held.effects, now, effect_records, crowd_control_records);
}

/// Whether a standing effect forbids turning. Read DisableRotation from
/// its own record, including AnimationRequest None (Off Balance and Frozen),
/// with the same finite-expiry and legacy hard-lock rules as locks_movement.
/// A movement-only root keeps turning. Callers apply boss immunity separately.
bool locks_rotation(const std::vector<StatusEffect>& effects,
                           std::chrono::steady_clock::time_point now,
                           const aoc::abilities::EffectRecordCatalog& effect_records,
                           const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records);
inline bool locks_rotation(const EffectHolder& held, std::chrono::steady_clock::time_point now,
                           const aoc::abilities::EffectRecordCatalog& effect_records,
                           const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records) {
    return locks_rotation(held.effects, now, effect_records, crowd_control_records);
}

/// Every crowd-control lock or snare standing on `effects` right now, each
/// resolved to its own record (`resolved_crowd_control`), for
/// `CrowdControlStateCodec::combined` -- the state a creature's stats
/// component sends (`GameServer::send_crowd_control_state`). An effect with
/// no end, or whose end has come, does not stand (`standing_lock`); one
/// `resolved_crowd_control` turns down contributes nothing.
///
/// A snare stands at its record's `SnareStrength` times the effect's own
/// stack count. Retail keeps one crowd-control instance per effect, whose
/// `EffectStacks` is the effect's stack count: `InitNewEffect` hands the add
/// its own `InitialStackCount` (protocol notes; the argument
/// is named by its exec thunk, client_routine.txt), the add writes it into the
/// new instance (client_routine.txt), and the in-place stacking path copies
/// the entry's new `CurrentStacks` over it whenever an in-place stack
/// changes (protocol notes, the write at protocol-ref).
/// Retail's server-side rebuild of the state then weighs every snare by the
/// two multiplied (protocol notes, protocol-ref):
/// `Generic_Snared_Effect` (StackInPlace, up to three) is `General_Snare`'s
/// 0.25 at one stack and 0.75 at three. Every snare record exported today
/// carries its strength as a plain number (design/crowd-control-records.json);
/// retail evaluates it as an expression, and one left empty would count
/// 0.25 there (protocol notes), but `snares()` keeps a record
/// without one out before this ever reads it.
///
/// `start_of` places an effect's own StartTime on the clock the wire states
/// times on (`GameServer::effect_start_time`); nothing about a snare reads it.
template <typename StartOf>
std::vector<aoc::protocol::emit::CrowdControlStateCodec::StandingLock> standing_crowd_control(
        const std::vector<StatusEffect>& effects, std::chrono::steady_clock::time_point now,
        const aoc::abilities::EffectRecordCatalog& effect_records,
        const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records, StartOf&& start_of) {
    std::vector<aoc::protocol::emit::CrowdControlStateCodec::StandingLock> out;
    for (const auto& effect : effects) {
        if (!effect.expires.time_since_epoch().count() || effect.expires <= now) continue;
        const auto* crowd_control = resolved_crowd_control(effect, effect_records, crowd_control_records);
        if (!crowd_control) continue;
        aoc::protocol::emit::CrowdControlStateCodec::StandingLock lock;
        lock.record_id = crowd_control->id;
        lock.applied_status = crowd_control->applied_status;
        lock.animation_request = static_cast<uint8_t>(crowd_control->request());
        lock.priority = crowd_control->priority;
        lock.snares = crowd_control->snares();
        if (lock.snares)
            lock.snare_value = std::stof(crowd_control->snare_strength) * static_cast<float>(std::max(1, effect.stacks));
        lock.start = start_of(effect);
        lock.duration = std::chrono::duration<float>(effect.expires - effect.applied).count();
        out.push_back(lock);
    }
    return out;
}

/// Every push this server sends standing on `effects` right now (a record
/// `displaces_from_source`, abilities/crowd_control_record_catalog.h), which
/// `resolved_crowd_control` turns down because it animates nothing: its flags stand in the creature's StatusFlags beside
/// the rest all the same (Mage_ConeOfCold_Push, 36, frame 162,
/// docs/abilities.md "Displacement crowd-control state"). Flags only: no
/// request, no snare, so `CrowdControlStateCodec::combined` ORs them in and
/// picks nothing else from them.
std::vector<aoc::protocol::emit::CrowdControlStateCodec::StandingLock> standing_displacements(
        const std::vector<StatusEffect>& effects, std::chrono::steady_clock::time_point now,
        const aoc::abilities::EffectRecordCatalog& effect_records,
        const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records);

/// Non-displacing, non-animated crowd-control records carrying `AppliedStatus`
/// bits (`wire_status_crowd_control`: roots, frozen, off-balance, silences,
/// disarm, exhaust, phase-out), emitted flags-only alongside
/// `standing_crowd_control` so `CrowdControlStateCodec::combined` ORs their
/// `StatusFlags` without selecting an animation (client_routine.txt:147-148).
std::vector<aoc::protocol::emit::CrowdControlStateCodec::StandingLock> standing_status_locks(
        const std::vector<StatusEffect>& effects, std::chrono::steady_clock::time_point now,
        const aoc::abilities::EffectRecordCatalog& effect_records,
        const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records);

/// How much of its own speed a creature may move at right now, from 0 (held
/// where it stands) to 1 (free): the chase and the walk home's one question
/// (`GameServer::tick_npc_movement`).
///
/// Nothing under a movement lock (`locks_movement`: a stun, a knockdown, a
/// root, a freeze, a sleep's own record), whatever else stands -- a root over
/// a snare is still a full stop. Otherwise what the snares standing on it
/// leave, `1 - SnareValue` held to [0, 1], where `SnareValue` is exactly what
/// the wire sends for the same effects (`standing_crowd_control`,
/// `CrowdControlStateCodec::combined`), so the speed a creature moves at and
/// the state a client is told about it cannot disagree. That is the
/// game's own rule: `ABaseCharacter::GetAdditionalMovementModifier` -- the
/// virtual its exec thunk calls (protocol notes), the same
/// vtable entry in `ANPCCharacter`'s -- returns
/// `clamp(1 - StatsComponent->CrowdControlState.SnareValue, 0, 1)` times the
/// character's other factors (protocol notes,
/// protocol-ref), and `UAoCCharacterMovement::GetMaxSpeed`
/// multiplies it into every max speed, whatever the movement mode
/// (protocol notes, protocol-ref). So `SnareValue` is the
/// share of speed a snare takes away: `General_Snare`'s 0.25 leaves three
/// quarters, three stacks of it (`Generic_Snared_Effect`, 0.75) leave a
/// quarter, and anything from 1 up leaves nothing -- which holds a creature
/// the way a lock does.
///
/// The other factors of that product -- `AIMovementModifier`, a crate's
/// penalty, the ground's `PhysicalMaterialSpeedMult` -- are not a
/// crowd-control effect's and are not modelled for a creature here: its run
/// speed (`run_speed`, net/game_server/npc_movement.inl) is taken as its
/// speed before a snare. The MoveSpeedMult stat is modelled, but not here:
/// it is not crowd control (`tick_npc_movement` folds `move_speed_mult_scale`
/// in beside this, world/move_speed_mult.h).
float movement_scale(const std::vector<StatusEffect>& effects, std::chrono::steady_clock::time_point now,
                            const aoc::abilities::EffectRecordCatalog& effect_records,
                            const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records);

}  // namespace aoc::world
