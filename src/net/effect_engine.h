#pragma once
// The status effects a hit puts on a mob, and what those effects do while they
// are on (docs/abilities.md, design/effect-records.json).
//
// A hit deals damage and it applies effects, and for a long time this server
// only did the first -- so `Mage_MagmaField_LingeringHitBurning`, which deals
// nothing at all, read as a hit that does nothing, and Magma Field's own
// description promised a burn that never happened. This is the second half.
//
// What happens is what the records say happens, in their order:
//
//   * the hit's own magnitudes move the target's stats. Half a stack of
//     `Status_Burning` and a `Status_BurningDur` beside it, for the lava.
//     Health is not among them -- that is the damage path, and doing it
//     here as well would land every tick twice.
//   * the effects it applies go on, for as long as their own record says,
//     and hold whatever their `StatModsIds` say down while they last.
//   * that effect's `apply` hits fire at once; its `tick` hits fire on its
//     own clock; its `expire` and `end` hits fire when it runs out.
//     `Status_BurningStat` does not tick, it deals its damage as it is put
//     on and is put on again by whatever applied it.
//   * an effect put on again lands by its record's stacking rule, as the
//     client's own stacking function lands it (protocol-ref): replaced,
//     stacked in place, stood beside the last, or refused
//     (`world::EffectHolder::hold`, docs/abilities.md "Stacking").
//   * and what the hit modifies of effects already standing -- its
//     `ModifyEffectsIds` -- is changed after what it applies.
//
// Every amount is an expression evaluated against the target as it stands.
// Nothing is defaulted: an expression this server cannot evaluate drops that
// one magnitude and says so, because answering it with zero would turn "not
// implemented" into "the game says nothing" (docs/code-conventions.md).
//
// WHERE THE LINE IS
// -----------------
// This class owns the rules and nothing on the wire. It moves stats in an
// `IEffectWorld` -- the mobs, the characters, or both behind one door; it
// never asks which -- puts effects on and takes them off, and evaluates the
// records' expressions; what it cannot do is send a packet, and it does not
// know what a client is. Everything a client has to be told goes out through
// `IEffectSink`, which `GameServer` implements: a visible effect went on or
// came off a mob, a chain dealt damage that has to be landed and confirmed,
// and -- the one question it asks back -- who the caster behind an owner key
// is right now, because the caster's sheet and purchases are what the
// effects' expressions read.
//
// Damage is handed back as coefficients, never as numbers. The record's
// magnitude is a coefficient everywhere else in this server too
// (`GameServer::ability_damage`), and the arithmetic that turns it into a hit
// -- power, mitigation, level penalty -- belongs to whoever lands it. A heal
// and a shield are scaled here instead (`scaled_amount`): `HealingMod` reads
// nothing of the target but its `HealingReceivedAddMult`, everything else is
// the caster's sheet, and the use carries that sheet. So Quick Wit's Jest
// restores health and the Mage's Shell holds `TempHealth` up for the caster's
// HealingPower times 1.5 and 5.0, not for 1.5 and 5.0.
//
// It came out of `game_server.h` as a move (docs/code-conventions.md,
// "Splitting src/net/game_server/game_server.h"): the functions here are the ones that
// were there, with the same names, the same order of operations and the same
// log lines, so that a live test that was green before the move is green
// after it. What was `GameServer::apply_hit_effects`, `put_on`, `fire`,
// `move_stats`, `stat_bounds`, `amount_of`, `number_of`, `passes`, `use_of`,
// `skill_purchased`, `expire_effects` and `tick_effects` is here; what was
// `show_npc_effect`, `hide_npc_effect` and `land_effect_damage` stayed, and
// is reached through the sink.
#include "abilities/ability_catalog.h"
#include "abilities/ability_hit_catalog.h"
#include "abilities/damage_mod_coefficient.h"
#include "abilities/effect_record_catalog.h"
#include "abilities/reaction_catalog.h"
#include "abilities/recursion_caps.h"
#include "abilities/skill_tree_catalog.h"
#include "features/combat/data/healing_critical.h"
#include "features/combat/net/prepared_hit.h"
#include "stats/stat_design_data.h"
#include "stats/stat_expression.h"
#include "util/random_hex.h"
#include "world/effect_clock.h"
#include "world/character.h"
#include "world/npc_combat.h"
#include "world/npc_effect_context.h"
#include "world/threat_rules.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace aoc::abilities { class CrowdControlRecordCatalog; }

namespace aoc::net {

/// What an effect chain dealt, and which records dealt it.
///
/// The records are the point. A field's burn is dealt by
/// `Status_BurningStatTick_Dmg` through `Status_BurningStatTick_DealDmg`,
/// not by the lava hit that applied the effect -- and the lava hit has no
/// magnitude at all. Confirming the burn under the lava hit's records sent
/// the client a number with nothing to read it off, so it drew nothing: the
/// damage landed and was invisible.
struct EffectHitSource {
    uint64_t type = 0, record = 0;
    bool predicted_autonomous = false, predicted_simulated = false;
};

struct EffectDamage {
    std::string hit;          // the hit record that dealt it, by name
    uint64_t hit_id = 0;      // and by id, for the confirmation
    uint64_t damage_id = 0;   // the magnitude the client reads the number off
    double coefficient = 0;   // what the magnitude evaluated to; not yet a number
    // `coefficient` is already a number of health, to land as it is: no
    // power, no level scaling (a plain number like `Ranger_Thorns_Damage`, or
    // a magnitude whose `Base` is bound to 0 and only `BaseAdd` carries it).
    bool flat = false;
    std::string stat;
    // A native heal's scaled Value, separately from the actual pool
    // restoration passed to effect_restored. Coefficient and flat amounts
    // keep their own meanings.
    std::optional<float> requested_health;
    // Effect ticks name the effect record and predict on both proxies; an
    // effect's ApplyHits name it with (0,0). Unknown source metadata stays absent.
    std::optional<EffectHitSource> confirmation_source;
    // Native healing's critical flags. Kept apart from source/prediction
    // metadata and the requested/effective amounts.
    uint8_t heal_flags = 0;
    // Native DamageMod is already evaluated against this exact recipient.
    // Keep its native roll and do not multiply/mitigate it again.
    bool native_damage = false;
    std::optional<bool> pvp_force;
    // Only the single-target Tank_Deflect_Reflect_Hit route supplies these.
    // Incoming requested/effective values are distinct from its fresh hit.
    std::shared_ptr<const aoc::world::ReactionEvent> causal_hit;
    std::shared_ptr<const aoc::world::ReactionEvent> current_hit;
    // Internal reaction cause for later effect ticks; source metadata above
    // still identifies the actual effect/hit on the wire.
    uint64_t origin_reaction = 0;
};

/// What `one` takes off a player's health when an effect deals it to one
/// (`GameServer::land_effect_damage`): a flat amount as it is, nothing else.
/// A coefficient is a share of a DamageMod formula that the struck player's
/// own mitigation would scale, which no path computes for a player; and a
/// positive Health magnitude that is not a HealingMod heal reaches `dealt` as
/// a coefficient too. Landing either as health would hurt the player (found
/// in review). A regen meal's `GetConsumedItemStat(Health)` tick no longer
/// comes here: `fire` restores it flat (#728).
std::optional<float> player_health_loss(const EffectDamage& one);

/// The side of the engine that faces the clients, implemented by whoever
/// owns the connections. Three events and one question.
///
/// The events are told at the moment they happen, not collected and handed
/// back afterwards, and the order matters: an expiry's damage is landed
/// before the next expiry is looked at, so an effect that kills its target
/// on the way out leaves the target's other effects to be reaped as a
/// corpse's, not fired as a living target's. Batching the landings would
/// change that.
class IEffectSink {
public:
    virtual ~IEffectSink() = default;

    /// The caster behind an owner key, as they stand now. Nothing for a
    /// character who is no longer here: their effects keep running, the
    /// expressions just cannot ask about them any more.
    virtual std::optional<aoc::world::CharacterSnapshot> caster(const std::string& owner_key) = 0;
    /// The caster's class alone, for a hit that only asks which class cast it (`native_hit_critical`, on every
    /// critical): without a whole snapshot's copy where the owner can read it more cheaply.
    virtual std::optional<std::string> caster_class(const std::string& owner_key) {
        const auto state = caster(owner_key);
        if (!state) return std::nullopt;
        return state->identity.class_name;
    }
    // Status effects retain the connection's owner key, not its character
    // GUID. Snapshot-only formula reads need the same authoritative binding.
    virtual std::optional<std::string> owner_key_for_character(const std::string&) { return std::nullopt; }
    virtual std::optional<bool> caster_in_combat(const std::string&) { return std::nullopt; }
    virtual uint64_t pet_of(const std::string&) { return 0; }
    virtual uint64_t pet_owner_actor(uint64_t) { return 0; }

    virtual std::optional<std::vector<std::string>> item_gameplay_tags(
        const aoc::world::CharacterSnapshot& caster) {
        (void)caster;
        return std::nullopt;
    }

    /// A held effect went on, or its entry changed: its stacks, its
    /// clock or who it is from. `seconds` is the entry's whole length from
    /// `effect.applied` -- its StartTime -- which is not always now: a
    /// `STACK_NeverRefresh` stack keeps the clock it had. Zero: no end.
    /// Hidden gameplay entries reach the sink too; the sink controls their
    /// owner, observer and UI visibility.
    virtual void effect_shown(uint64_t actor, const aoc::world::NpcEffect& effect,
                              double seconds) = 0;

    /// Told just before `effect_shown` when the entry was a standing one
    /// whose clock was extended: the seconds added and the seconds it had left.
    virtual void effect_extended(uint64_t actor, double extended_by, double remaining_before) {
        (void)actor; (void)extended_by; (void)remaining_before;
    }

    /// Told before `effect_shown` on an extension or a visible entry's clock restart: the client UI bar
    /// keeps an icon's initial timer unless the display entry is retired and re-added without ending the
    /// standing effect. Hidden gameplay trackers stay single in-place `CurrentEffects` updates on refresh.
    virtual void effect_redrawn(uint64_t actor, const aoc::world::NpcEffect& effect) {
        (void)actor; (void)effect;
    }

    /// Told right before `effect_hidden` when a single visible standing entry is immediately replaced
    /// 1-for-1 by a fresh item of the same record, stacks, and duration (for example a single-stack
    /// `STACK_AlwaysRefresh` or `STACK_OverrideAlways` aura pulse). Lets remote observers rekey their
    /// `CurrentEffects` item so the refresh lands as an in-place update without tearing down/respawning VFX.
    virtual void effect_replaced(uint64_t actor, uint32_t old_item, uint32_t new_item) {
        (void)actor; (void)old_item; (void)new_item;
    }

    /// Told once when `record` landed on `actor` for `owner_key`, after the `effect_shown` of every entry it added or changed: what
    /// the effects that stand creatures listen for (features/creature_adds).
    virtual void effect_landed(const std::string& owner_key, uint64_t actor, const aoc::abilities::EffectRecord& record) {
        (void)owner_key; (void)actor; (void)record;
    }

    /// Why an incoming effect application was turned away (`UAoCAbilityComponent::ClientOnEffectImmune` /
    /// `ClientOnEffectResisted`, fields 17 and 18; `PreparedEffectApplication::flags` 2 and 1).
    enum class Refusal : uint8_t { Resisted = 1, Immune = 2 };
    virtual void effect_refused(const std::string& owner_key, uint64_t actor, uint64_t effect_id, Refusal refusal) {
        (void)owner_key; (void)actor; (void)effect_id; (void)refusal;
    }

    /// A held entry came off its actor, including a Hidden gameplay entry.
    virtual void effect_hidden(uint64_t actor, const aoc::world::NpcEffect& effect) = 0;

    /// Who else a hit for its owner's allies or party (`targets`, an
    /// `EAffectedTarget` mask) reaches in its own area, `targeting`, around
    /// `actor` -- a Bard Music's `_Self_Recurse_AoE`, Self + Party, fired by
    /// the effect's own tick. Nobody by default: a sink with no world to
    /// look in answers the caster alone, as the engine always did.
    virtual std::vector<uint64_t> also_reached(uint64_t actor, const std::string& owner_key,
                                               const std::string& targeting, uint8_t targets) {
        (void)actor; (void)owner_key; (void)targeting; (void)targets;
        return {};
    }

    /// Order the complete friendly list, including Self, by its targeting record before a launch's cap.
    /// Standalone sinks without targeting data retain their supplied order; false refuses the launch.
    virtual bool sort_friendly_targets(uint64_t actor, const std::string& owner_key,
        const std::string& targeting, std::vector<uint64_t>& targets, const aoc::world::EffectUse* use) {
        (void)actor; (void)owner_key; (void)targeting; (void)targets; (void)use;
        return true;
    }

    /// The creatures a hit that bounces may land on next: the attackable
    /// ones standing in `targeting` (by name and id,
    /// design/targeting-volumes.json) around the creature `from`, nearest
    /// first, `from` itself among them. Enchant Weapon's Lightning Bounce
    /// leaves this way from each enemy it struck (`EffectEngine::react`).
    /// Nobody by default: a sink with no world answers none.
    virtual std::vector<uint64_t> creatures_around(uint64_t from, const std::string& targeting,
                                                   uint64_t targeting_id, const std::string& owner_key = {}) {
        (void)from; (void)targeting; (void)targeting_id; (void)owner_key;
        return {};
    }

    /// The enemies a creature's own standing effect reaches around it: the
    /// players standing in `targeting` (by name and id) around `actor`, when
    /// `owner_key` is that creature's own ("npc:<actor>"). An aura's tick:
    /// `FireSkeleton_BlazingAura_Buff` ticks `_BlazingAuraTick_Hit` (Self),
    /// which recurses into `_BlazingAuraRecursiveTick_Hit` (Enemy) through a
    /// 400 cm sphere (#1325). Nobody by default: a sink with no world answers
    /// none, as the engine always did.
    virtual std::vector<uint64_t> enemies_around(uint64_t actor, const std::string& owner_key,
                                                 const std::string& targeting, uint64_t targeting_id) {
        (void)actor; (void)owner_key; (void)targeting; (void)targeting_id;
        return {};
    }

    /// The world's actor for an owner key: where a standing effect's hit puts
    /// what it gives its instigator (`EffectEngine::fire_removed`). Zero: none.
    virtual uint64_t actor_of(const std::string& owner_key) {
        (void)owner_key;
        return 0;
    }
    /// The current authoritative owner key of a player, NPC, pet or mount actor.
    virtual std::optional<std::string> key_of(uint64_t actor) {
        (void)actor;
        return std::nullopt;
    }

    /// The active pet / vessel of an owner actor or owner key. Zero: none.
    virtual uint64_t pet_of(uint64_t owner_actor) {
        (void)owner_actor;
        return 0;
    }

    /// Where an actor stands now. Standing effects ask again on each tick;
    /// a missing actor has no position rather than the world's origin.
    virtual std::optional<std::array<double, 3>> position_of(uint64_t actor) {
        (void)actor;
        return std::nullopt;
    }

    /// The use of an owner who is not a character -- a creature, owner key
    /// "npc:<actor>" (world/npc_effect_owner.h; round 2, stage 2.5): its own
    /// stat sheet, level, rank, effects, where it stands and faces, built by
    /// whoever knows the creature (`EffectUse::creature_caster`). Asked where
    /// `caster` answers nothing, so an effect a creature put on a player
    /// ticks, scales and asks its expressions as the creature's. Nothing by
    /// default: a sink with no creatures answers none, as before.
    virtual std::optional<aoc::world::EffectUse> use_for(const std::string& owner_key) {
        (void)owner_key;
        return std::nullopt;
    }

    // Whether `pair_permissions` answers. The engine then hands it to a Cleric's or a Tank's `EffectUse::permissions_for`
    // (effect_engine.cpp `use_of`), which only `IsNeutral` reads (world/npc_effect_context.cpp).
    virtual bool provides_pair_permissions() const { return false; }
    // Full Cleric damage must use current tier alignments rather than the
    // character effect world's bootstrap Player/NonCombatant snapshot.
    virtual std::optional<std::vector<uint64_t>> native_damage_alignments(uint64_t actor) {
        (void)actor; return std::nullopt;
    }
    virtual std::optional<aoc::world::EffectUse> native_damage_target_use(uint64_t actor) {
        (void)actor; return std::nullopt;
    }
    /// True when `actor` is a player character (used to distinguish PlayerDamagePvp vs PlayerDamagePve).
    virtual bool is_player_actor(uint64_t actor) const {
        (void)actor; return false;
    }
    /// Whether a crowd-control effect from `owner_key` is turned away from `actor` by retail's NonCombatant immunity: the
    /// alignment branch of protocol-ref (`aoc::net::definite_noncombatant_cc_immunity`). Asked only for a record whose
    /// crowd-control record does not set bIgnoreNonCombatantImmunity. Unset, nothing is immune.
    virtual bool noncombatant_cc_immune(const std::string& owner_key, uint64_t actor) {
        (void)owner_key; (void)actor; return false;
    }

    // The pair rule (retail's combat permissions of one source/target pair of actors,
    // features/pvp/data/combat_permissions.h; the same for every class) asked of the sink. An unset sink keeps every
    // existing context unchanged.
    virtual std::optional<uint8_t> pair_permissions(const std::string& caster_character_id,
                                                    uint64_t target_actor, bool reverse,
                                                    std::optional<bool> force_override = {}) {
        (void)caster_character_id; (void)target_actor; (void)reverse; (void)force_override;
        return std::nullopt;
    }
    // The PvP force flag of the player an owner key stands for (a pet's or a mount's owner too), as it stands now;
    // none when no such player is connected.
    virtual std::optional<bool> pvp_force_flag_of(const std::string& owner_key) {
        (void)owner_key;
        return std::nullopt;
    }
    /// `IsCombatant(GetOwner())` and `IsCorrupted(GetOwner())`, as they stand
    /// now. Unset, the question is refused: a requirement that asks it then
    /// fails closed rather than treating an unknown flag as safe.
    virtual std::optional<bool> pvp_combatant_of(const std::string& owner_key) {
        (void)owner_key;
        return std::nullopt;
    }
    virtual std::optional<bool> pvp_corrupted_of(const std::string& owner_key) {
        (void)owner_key;
        return std::nullopt;
    }

    /// A chain dealt damage on a mob; land it on the owner's behalf under
    /// the records that produced it, and confirm it to them. `source` is the
    /// ability the effect came from, which is what the confirmation names.
    /// `effect_record` is the standing effect's own id when `dealt` is all
    /// one effect's ticking (`fire_list`, below) -- zero when it is not
    /// known to be, as from an ability's own landing (`land`) or a
    /// reaction's fired hit (`react`). A reaction trigger that asks
    /// `GetHitSourceRecord()` against a `$#<effect type>:<guid>$` literal
    /// (`Mage_Status_Shocked_Reaction`'s `sourceRecord ==
    /// $#3377240744094973029:...$`, design/effect-reactions.json) means the
    /// effect that is ticking, not the ability that put it on -- `source`
    /// alone cannot answer that (found in review, 2026-09-25).
    virtual void effect_dealt(const std::string& owner_key, uint64_t actor,
                              const std::vector<EffectDamage>& dealt, uint64_t source,
                              uint64_t effect_record = 0) = 0;

    /// A chain healed an actor: `heal` -- the hit and the magnitude that
    /// did it, its coefficient -- restored `amount` of its health, already
    /// scaled and already applied, from the ability `source`. Whoever shows
    /// health bars and floating numbers shows this one: the retail server
    /// confirms a heal exactly like damage, with a positive value.
    virtual void effect_restored(const std::string& owner_key, uint64_t actor,
                                 const EffectDamage& heal, float amount, uint64_t source) = 0;

    /// A reaction's hit moved `actor`'s Mana or Stamina by a magnitude the
    /// client draws a number for (`shows_text`): Refreshing Followthrough's
    /// Mana on a finisher, the dodge's Recuperation Stamina. A class
    /// resource is never told, shown or not (Divine Power on every Cleric
    /// hit; `confirms_move` in effect_engine.cpp). `moved` names the hit and the
    /// magnitude, its `coefficient` the amount the magnitude asked for;
    /// `gained` is how far the stat really moved, which a full pool holds to
    /// nothing. `reaction` is the reaction whose hit it is. Retail confirms
    /// such a move to its owner as a hit on themselves sourced from the
    /// reaction (Refreshing Followtrough.pcap t=14.988: SourceRecordType the
    /// reaction type, SourceRecordGuid 0x5429e5d52f250532, 24.84 asked and
    /// 24.84 gained; t=21.0, the bar full, 17.42 asked and 0 gained); a move
    /// that is only a log line is one the player cannot see (bug #14).
    /// Nothing by default.
    virtual void effect_moved(const std::string& owner_key, uint64_t actor, const EffectDamage& moved,
                              float gained, uint64_t reaction) {
        (void)owner_key; (void)actor; (void)moved; (void)gained; (void)reaction;
    }

    /// An ability's own hit raised an actor's Mana or Stamina by a magnitude
    /// the client draws a number for (`shows_text`): Hymn of the Mind's Mana
    /// on the Bard and on an ally. `moved` names the hit and the magnitude,
    /// its `coefficient` the amount asked; `gained` is how far the pool really
    /// moved (zero on a full bar, still told); `source_type`/`source` are what
    /// the landing is confirmed under: the projectile that carried it, else the
    /// ability (type 0). Told once per recipient and hit, after the pool moved,
    /// as `effect_restored` tells a heal. A class resource is never told
    /// (`confirms_move`). Nothing by default.
    virtual void effect_gained(const std::string& owner_key, uint64_t actor, const EffectDamage& moved,
                               float gained, uint64_t source_type, uint64_t source) {
        (void)owner_key; (void)actor; (void)moved; (void)gained; (void)source_type; (void)source;
    }

    /// The whole cooldown `ability` starts at for the character behind
    /// `actor` -- its cooldown expression evaluated for them, as a use of it
    /// opens its window -- for `GetInitialAbilityCooldown` (R3-5: Hex's two
    /// resets take that much off Hex). Nothing for an actor that is no
    /// character here, or an ability with no cooldown; nothing by default.
    virtual std::optional<double> initial_cooldown(uint64_t actor, uint64_t ability) {
        (void)actor; (void)ability;
        return std::nullopt;
    }

    /// Seconds left until the recipient's next charge refill, even when
    /// another charge is spendable; zero without an entry or after its end.
    /// Nothing when this sink cannot read that actor's cooldowns.
    virtual std::optional<double> remaining_cooldown(uint64_t actor, uint64_t ability) {
        (void)actor; (void)ability;
        return std::nullopt;
    }

    /// Charges the recipient can spend of `ability` right now: the pool's
    /// size while it has no entry (a full pool owes nothing). Nothing when
    /// this sink cannot read that actor's cooldowns.
    virtual std::optional<int32_t> remaining_charges(uint64_t actor, uint64_t ability) {
        (void)actor; (void)ability;
        return std::nullopt;
    }

    /// A landed hit's `DeltaCharges` (`EffectEngine::modify_cooldowns`):
    /// `delta` charges -- positive -- given back to `ability` of the
    /// character behind `actor`, for the modify-cooldown record `record`.
    /// Whoever keeps the cooldowns refills them and tells the client; a
    /// pool that is full has nothing to give back. Nothing by default.
    virtual void charges_modified(uint64_t actor, uint64_t ability, int32_t delta, const std::string& record) {
        (void)actor; (void)ability; (void)delta; (void)record;
    }

    /// A landed hit's `ModifyCooldownsIds` (`EffectEngine::modify_cooldowns`):
    /// `delta_seconds` -- negative, sooner -- on the running cooldown of
    /// `ability` of the character behind `actor`, for the modify-cooldown
    /// record `record`. Whoever keeps the cooldowns moves the clock and tells
    /// the client; a cooldown that is not running has nothing to move.
    /// Nothing by default.
    virtual void cooldown_modified(uint64_t actor, uint64_t ability, double delta_seconds,
                                   const std::string& record) {
        (void)actor; (void)ability; (void)delta_seconds; (void)record;
    }

    /// A landed hit's `ModifyCooldownsIds` with `bUseAbilityCost`
    /// (`UAoCAbilityComponent::ApplyModifyCooldownRecord`, protocol-ref):
    /// starts or restarts `ability`'s cooldown window on `actor` and deducts
    /// its first enabled positive `ChargeCost` without spending stat/effect costs.
    virtual void cooldown_ability_cost(uint64_t actor, uint64_t ability, const std::string& record) {
        (void)actor; (void)ability; (void)record;
    }

    /// A hit fired through `EffectEngine::fire` (effect apply/tick/expire/end or
    /// recursive hit) that passed its requirement. The server checks whether
    /// `hit_name` spawns any lingering zones (`LingeringZoneCatalog::spawned_by`)
    /// and places them at `target_actor` (e.g. Firebrand's
    /// `ElderDragon_Fire_LivingBomb_TriggerExplosion_Hit` -> `FlamePatch_LingeringEffect`,
    /// Skla'Risha's `Sklarisha_LiquefactionChasmApply_Hit` / `GyreApply_Hit`).
    /// No-op by default.
    virtual void spawn_lingering_zone(const std::string& hit_name, uint64_t target_actor,
                                      const std::string& owner_key, uint64_t from_ability) {
        (void)hit_name; (void)target_actor; (void)owner_key; (void)from_ability;
    }
};

class EffectEngine : public aoc::stats::INamedRecords {
public:
    using Clock = std::chrono::steady_clock;

    struct AppliedReactionHit {
        uint64_t hit_record = 0, reaction_record = 0;
        uint64_t instigator_actor = 0, source_actor = 0, target_actor = 0;
        std::shared_ptr<const aoc::combat::NativeHitEvent> causal_hit;
    };
    using AppliedHitObserver = std::function<void(const AppliedReactionHit&)>;
    // Observe actual admitted reaction applications within this synchronous
    // scope only. Bare-hit wire adapters can retain real receipts; flags
    // alone never manufacture a reaction. Nested scopes restore on throw.
    void with_applied_hit_observer(AppliedHitObserver observer, const std::function<void()>& apply);
    // Explicit composition for a private runtime collector. The existing
    // replacement observer API above keeps its original semantics.
    void with_additional_applied_hit_observer(AppliedHitObserver observer, const std::function<void()>& apply);
    // Explicit reviewed whole-child-hit scope. The caller supplies the
    // actual complete current/causal context and admitted native phases.
    // Own callbacks drain before finish; parent reaction/queue is restored.
    void with_native_hit_phase(const std::function<void()>& apply, const std::function<void()>& finish);


    /// The record type ids a reference by name resolves to, beside the ones
    /// stats/stat_design_data.h carries: what the design data writes in the
    /// `$#type:id$` form of the same references.
    static constexpr uint64_t kSkillTreeType = 297887639323616934ULL;
    static constexpr uint64_t kSkillType = 4146438674247114715ULL;
    static constexpr uint64_t kHitType = aoc::abilities::kHitRecordType;

    /// The catalogs this engine reads, by name (`INamedRecords`): a skill
    /// tree, a skill, an effect, a hit. Stats, formulas and equations the
    /// context answers itself from the design data.
    std::optional<aoc::stats::RecordRef> named(std::string_view type, std::string_view name) const override;
    std::optional<std::string> effect_duration(uint64_t effect) const override;

    /// One run of applications, so a chain cannot go round for ever.
    ///
    /// A hit applies an effect, that effect's hits fire, and one of those may
    /// apply an effect of its own -- which is not a curiosity but how a burn
    /// becomes visible: `Status_BurningStat` is `EFFECT_Hidden` and its own
    /// hit applies `Status_BurningAura`, the debuff a player reads as
    /// "Burning". So the chain has to be walked.
    ///
    /// Nothing in the records says how far, so the two guards here are
    /// guards and not game rules, and they say so: an effect is applied at
    /// most once per chain, and the chain is at most `kMaxDepth` deep. The
    /// burn needs two.
    struct Chain {
        static constexpr int kMaxDepth = 4;
        int depth = 0;
        bool applying_hit_taunts = false;
        bool allow_flat_health = false;
        std::vector<std::string> applied;
        // What the use that started the chain knows -- the caster's stats
        // and purchases, the charge -- for every expression along it.
        const aoc::world::EffectUse* use = nullptr;
        // Which effects may go on at all, when whoever opened the chain has
        // a rule of its own; empty lets every effect through, which is every
        // chain but one. A lingering zone landing on a player keeps off the
        // effects this server could never take off a character again
        // (abilities/effect_lifetime.h, `record_end`), and asks it here so an
        // effect an effect applies is asked too.
        std::function<bool(const aoc::abilities::EffectRecord&)> admits;
        // Whoever opened the chain has asked the requirement of the hit that
        // opens it, and it passed. A lingering zone asks once for both halves
        // of a hit -- the damage it deals and the effects it applies -- as
        // retail does, and a second asking here would roll a requirement's
        // dice twice: `Tank_IntimidatingAura_LingerHit_StaggerChance`, which
        // is `RandDouble() < 0.2`, would stagger one time in twenty-five. That
        // hit's alone: `apply_hit` takes it off the chain as it reads it, so
        // any hit after it on the same chain asks its own.
        bool requirement_passed = false;
        // A stat of the opening hit that its opener has paid another way, so
        // `move_stats` leaves it: the Apocalypse's first hit lands the 150% its
        // row would put on `Status_Burning` as a blow (`LingeringZone::first_hit`).
        // That hit's alone, as `requirement_passed` is.
        std::string paid_stat;
        // The reaction event this chain answers a hit of, so the hit's own
        // magnitude can read it through `GetStatModValue`/`GetHitEvent`, the
        // same way its trigger already does (`react`, `passes`). Null on
        // every chain but a reaction's: an ordinary cast or tick has no hit
        // event to answer, and `GetStatModValue` reads 0 rather than refuse
        // when this is null (world/npc_effect_context.h).
        const aoc::world::ReactionEvent* event = nullptr;
        // The hit that is currently landing's own `InputTerms`, bound fresh
        // by `bind_hit_terms` before its effects go on: (term id, value)
        // pairs `EffectContext::term_of` reads when no formula scope binds
        // the id -- `Ranger_MarkOfTheBear`'s bare `GetTerm` duration is the
        // case this exists for (docs/open-defects.md, "`Ranger_MarkOfTheBear`
        // never expires"). Cleared and rebuilt at the top of every hit this
        // chain lands, so one hit's bindings never leak into the next's.
        std::vector<std::pair<uint64_t, double>> hit_terms;
        // The longest anything this chain puts on may stand, where whatever
        // opened the chain has an end of its own. A lingering zone sets it
        // to what it has left; zero is no bound, which is what every other
        // caller means. A different rule from `admits`: that keeps an effect
        // off altogether, this lets it on for no longer than the zone that
        // put it there (`put_on`).
        double held_seconds = 0;
        uint64_t source_zone = 0;
        // The node a node boon is put on for (`put_on_caster`), carried to StatusEffect::source_node; zero on any other chain.
        int64_t source_node = 0;
        // The hits this chain has landed so far, by record id, the one
        // landing now included: what `GetAbilityHitCount` counts
        // (`EffectUse::landed_hits`, `count_landing`).
        std::vector<uint64_t> landed;
        // What the hit that fired this chain's hit in turn bound with
        // `keep_beyond_scope` (`terms_kept_beyond`): read under every hit
        // this chain lands, behind that hit's own `InputTerms` of the same id.
        std::vector<std::pair<uint64_t, double>> kept_terms;
        // The reaction whose hits this chain lands (`react`), zero on any
        // other: what a shown stat move is confirmed under
        // (`IEffectSink::effect_moved`).
        uint64_t reaction = 0;
        // The ability whose landing opened this chain (`land`), zero on any
        // other: what a shown Mana or Stamina gain is confirmed under
        // (`IEffectSink::effect_gained`).
        uint64_t gain_source = 0;
        uint64_t gain_source_type = 0;
        // fire_list's standing effect, distinct from the ability that put it on.
        uint64_t source_effect = 0;
        // Tick and apply hits can have different prediction flags even
        // when they name the same effect record (Communal Restoration).
        std::optional<EffectHitSource> confirmation_source;
        uint64_t origin_reaction = 0;
        bool enter(const std::string& name) {
            if (depth >= kMaxDepth) return false;
            if (std::find(applied.begin(), applied.end(), name) != applied.end()) return false;
            applied.push_back(name);
            ++depth;
            return true;
        }
        void leave() { --depth; }
    };

    /// A hit landing on `chain`: counted there, and the chain's use pointed
    /// at that count for as long as the guard lives, so this hit's own
    /// effects and every hit they fire in turn can ask `GetAbilityHitCount`
    /// (world/npc_effect_context.h, `EffectUse::landed_hits`). The use is
    /// the caller's and const, so a copy carries the count, and the guard
    /// hands the caller's back when the hit is done. A chain with no use
    /// has nobody to count for, and the question stays refused there.
    class CountedLanding {
    public:
        CountedLanding(Chain& chain, uint64_t hit) : chain_(chain), outer_(chain.use) {
            chain.landed.push_back(hit);
            if (outer_ && outer_->landed_hits != &chain.landed) {
                counted_ = *outer_;
                counted_->landed_hits = &chain.landed;
                chain.use = &*counted_;
            }
        }
        ~CountedLanding() { chain_.use = outer_; }
        CountedLanding(const CountedLanding&) = delete;
        CountedLanding& operator=(const CountedLanding&) = delete;

    private:
        Chain& chain_;
        const aoc::world::EffectUse* outer_;
        std::optional<aoc::world::EffectUse> counted_;
    };

    /// The catalogs are read, the world is written, the sink is told. All
    /// four outlive the engine; none is copied. The stat design may arrive
    /// later than the engine does -- the server reads it before the first
    /// login, not at start-up -- so it is set rather than passed.
    EffectEngine(const aoc::abilities::EffectRecordCatalog& records,
                 const aoc::abilities::SkillTreeCatalog& skills,
                 aoc::world::IEffectWorld& world, IEffectSink& sink)
        : records_(records), skills_(skills), world_(world), sink_(sink) {}

    /// The stat definitions the bounds and the expressions are read against.
    /// Without them a stat has no bounds and the expressions have no formula
    /// scope; the engine still runs, as it did before the design was loaded.
    void set_abilities(const aoc::abilities::AbilityCatalog* abilities) { abilities_ = abilities; }

    void set_stat_design(const aoc::stats::StatDesignData* design) { design_ = design; }
    // Configure before use: native consumers own complete Burning values; legacy callers price coefficients.
    void set_native_burning_values(bool native) { native_burning_values_ = native; }
    /// The reactions of the effect records (docs/abilities.md, "Reactions").
    /// Without them a standing effect answers no event.
    void set_reactions(const aoc::abilities::ReactionCatalog* reactions) { reactions_ = reactions; }
    /// The hits each projectile record lands (`AbilityHitCatalog::
    /// projectile_hits`). A reaction's hit that only launches a projectile
    /// (`EffectHit::projectiles`) lands that projectile's own hits on the
    /// actor it was fired at: Arrow Storm's `Weapon_Proc_Arrowstorm_Dmg`
    /// fires `Weapon_Proc_ArrowStorm_Hit_SpawnProjectile`, whose only effect
    /// is `Shortbow_ArrowProc_Projectile`, which lands
    /// `Weapon_Proc_ArrowStorm_Hit` (design/projectile-records.json). Without
    /// it a reaction's projectile lands nothing, on a creature or a player.
    void set_projectile_hits(const aoc::abilities::AbilityHitCatalog* hits) { projectile_hits_ = hits; }
    void set_crowd_control_records(const aoc::abilities::CrowdControlRecordCatalog* controls) { controls_ = controls; }
    const aoc::stats::StatDesignData* stat_design() const { return design_; }

    // ------------------------------------------------------------------
    // A hit's effects going on
    // ------------------------------------------------------------------

    /// A hit applying its effects to one target, on the owner's behalf, with
    /// the use built from whoever the owner is now -- what a field's tick
    /// does, where the use is not a cast's but the owner's standing sheet.
    ///
    /// Returns what the chain dealt, for the caller to land the same way a
    /// field's own tick is landed. `requirement_passed` says the caller has
    /// asked the hit's own requirement already, and been let through
    /// (`Chain::requirement_passed`). `held_seconds`, when above zero, is
    /// the longest anything the chain puts on may stand: what a lingering
    /// zone has left of its own life (`Chain::held_seconds`), so an aura the
    /// zone grants -- Arcane Circle's Arcane Might, a Bard dance's -- goes
    /// when the zone does rather than at the end of the session.
    /// `paid_stat` is a stat the caller has already paid another way, which
    /// this hit leaves unmoved (`Chain::paid_stat`).
    std::vector<EffectDamage> apply_hit(const std::string& owner_key, const std::string& hit_name,
                                        uint64_t actor, Clock::time_point now,
                                        uint64_t from_ability = 0,
                                        std::function<bool(const aoc::abilities::EffectRecord&)> admits = {},
                                        bool requirement_passed = false, double held_seconds = 0,
                                        uint64_t source_zone = 0, std::string paid_stat = {});

    /// One of an ability's own `EffectsIds` entries put on its caster, the
    /// moment the montage's `AoCAnimNotify_Effect` names its key: a regen
    /// drink's `Consumable_Regen_Drink` at 3.0077 s, the food's
    /// `General_Rest` at 3.01 (design/ability-gates.json "effects"). Through
    /// `put_on`, so it ticks, moves its record's stats, stacks by its group
    /// and shows like any effect a hit applies. `duration` is the entry's own
    /// (design/ability-effects.json), empty for the record's. `source_node`
    /// is the node of a node boon (StatusEffect::source_node), 0 otherwise;
    /// `source_citizen`, whether the bearer is a citizen of it -- what a
    /// boon's stat mods ask of the zone it stands in (`EffectUse::zoi_node`).
    /// Returns whether it stands afterwards.
    bool put_on_caster(const std::string& owner_key, uint64_t actor, uint64_t ability, uint64_t effect_id,
                       const std::string& duration, Clock::time_point now, int64_t source_node = 0,
                       std::optional<bool> source_citizen = std::nullopt) {
        const auto* record = records_.find_by_id(effect_id);
        if (!record) return false;
        const auto caster = sink_.caster(owner_key);
        std::optional<aoc::world::EffectUse> use;
        if (caster) {
            use = use_of(*caster, 1.0f, true);
            use->owner_key = owner_key;
            use->consumed_ability = ability;
            // The requirement asks IsCombatant(GetOwner()) and
            // IsCorrupted(GetOwner()). Filled here, from the live tier, so a
            // buff whose record refuses a combatant or a corrupted owner does
            // not land. Unset, those questions are refused and the buff does
            // not land either.
            use->owner_is_combatant = sink_.pvp_combatant_of(owner_key);
            use->owner_is_corrupted = sink_.pvp_corrupted_of(owner_key);
            if (source_node) {
                use->zoi_node = source_node;
                use->zoi_citizen = source_citizen;
            }
        }
        Chain chain;
        chain.use = use ? &*use : nullptr;
        chain.source_node = source_node;
        aoc::abilities::AppliedEffect applied;
        applied.effect = record->name;
        applied.effect_id = effect_id;
        applied.duration = duration;
        sink_.effect_dealt(owner_key, actor, put_on(applied, owner_key, actor, now, ability, chain), ability);
        return standing(actor, effect_id) != nullptr;
    }

    /// The `apply` hits of an effect something other than `put_on` put on --
    /// the press path, which holds an ability's own effects on the character
    /// (`GameServer::apply_ability_effects`) -- fired on `actor` as `put_on`
    /// fires them for its own. `Rogue_Guile`'s `Rogue_Guile_Reaction_Apply`
    /// puts on the hidden `Rogue_Guile_Reaction`, whose reaction is Feint's
    /// Advantage on the next combo finisher; held on the character only, it
    /// was never put on (Rogue round 1, "Feint: no advantage"). Returns how
    /// many hits fired.
    size_t fire_apply_hits(const std::string& owner_key, uint64_t actor, uint64_t ability, uint64_t effect_id,
                           Clock::time_point now) {
        const auto* record = records_.find_by_id(effect_id);
        if (!record || record->apply.empty()) return 0;
        const auto caster = sink_.caster(owner_key);
        std::optional<aoc::world::EffectUse> use;
        if (caster) {
            use = use_of(*caster, 1.0f, true);
            use->owner_key = owner_key;
            use->consumed_ability = ability;
        }
        Chain chain;
        chain.use = use ? &*use : nullptr;
        for (const auto& name : record->apply)
            sink_.effect_dealt(owner_key, actor, fire(name, actor, now, owner_key, ability, chain), ability);
        return record->apply.size();
    }

    /// Only what `hit_name` changes of effects already standing on `actor`
    /// (its `ModifyEffectsIds`), for a blow whose damage other code lands:
    /// a Summoner pet's basic attack (`GameServer::land_pet_strike`) deals
    /// its own flat blow, but its hit record still fires `Summoner_Hex_1s`,
    /// a second off its owner's Hex (design/effect-records.json). The use is
    /// the owner's, as `apply_hit` builds it, so `GetEffectInstigator()`
    /// reads the owner's key. Nothing for a dead actor or an unknown hit.
    void modify_only(const std::string& owner_key, const std::string& hit_name, uint64_t actor,
                     Clock::time_point now);

    /// The same, inside a chain the caller opened -- a cast's landing opens
    /// one with the use it knows (the charge, whether the target is the
    /// source), and the effects of a recursive hit share it. `landed`, when
    /// given, is told whether this hit's own gate let it through at all --
    /// the corpse check and its own requirement, below -- as against an
    /// empty return that just as well means "landed, dealt nothing":
    /// `land()` reads it to decide whether `EffectsAppliedToSelf` goes on
    /// the caster, which asks nothing about the struck target's health
    /// (found in review, 2026-09-24; `!hit Rogue_Sap_Advantage` without ten
    /// stacks of Sap used to put `Rogue_Advantage` on the caster anyway).
    std::vector<EffectDamage> apply_hit(const std::string& owner_key, const std::string& hit_name,
                                        uint64_t actor, Clock::time_point now,
                                        uint64_t from_ability, Chain& chain, bool* landed = nullptr);

    /// A hit known by its record id rather than its name -- an ability knows
    /// its hit by the id its animation named -- applied inside a chain built
    /// from a use the caller already has. What `GameServer::land_effects`
    /// does once it has resolved the client: the use, the chain, the
    /// application and the landing of what it dealt, in that order.
    /// `requirement_passed` as `apply_hit` takes it: the caller asked the
    /// hit's requirement once for the whole landing, and it passed.
    /// `caster_actor` is the world's own id for the caster; it is always
    /// `GameServer::character_actor` in production, never zero -- tests
    /// pass zero to check that `EffectsAppliedToSelf` is skipped rather than
    /// guessed at when there is nowhere to put it (`test_effect_engine`).
    ///
    /// `killed_by_this_hit` is `land_hit`'s own: the struck target is
    /// already dead in the world by the time a killing blow gets here, so
    /// the half that would put something on it -- `apply_hit`, below -- is
    /// skipped exactly as `land_hit`'s own `!strike.killed` guard always
    /// has. But the caster's own share, `EffectsAppliedToSelf`, is not the
    /// target's to refuse: the hit still landed, on whoever it killed, so
    /// its own requirement is asked once here instead, since `apply_hit`
    /// never runs to ask it (found in review, 2026-09-24: a killing
    /// Lacerate used to leave `Rogue_Doublestrike_Lacerate` off the rogue
    /// entirely).
    ///
    /// `ability_puts_on_self` is which effect ids `design/ability-effects.json`
    /// already puts on this same caster when the ability that owns this hit
    /// is used (`GameServer::land_effects`, `ability_effect_already_applies`)
    /// -- asked before a self effect goes on so the same buff does not go on
    /// twice through two stores that are never reconciled otherwise
    /// (`Rogue_Feint`'s hit and `Rogue_Feint`'s own effect list both name
    /// `Rogue_Guile`; found in review, 2026-09-24).
    ///
    /// `kept_terms` is what the hit that fired this one in turn bound with
    /// `keep_beyond_scope` (`terms_kept_beyond`); empty for a hit the caster
    /// landed directly.
    /// While one of these stands, a hit's effect applications are all asked
    /// their requirement against the target as it stood before the hit, and
    /// only then put on. An either/or pair reads that way and no other:
    /// `Summoner_Pet_Guardian_Taunt_Hit` applies `Status_Demoralized` when the
    /// target has none and `Status_Humiliated` when it has, and asked in turn
    /// the first made the second pass, so one press put on both (Summoner
    /// pass round 24). Stomp's Snared/Rooted/Tripped steps and StanceSwap's
    /// melee/ranged flip are the same shape. Opt-in: the pet kit opens one
    /// (`GameServer::land_pet_hit`); the Bard's stories, the other hits with
    /// a later effect asking for an earlier one, keep the order they had.
    class RequirementsFirst {
    public:
        explicit RequirementsFirst(EffectEngine& engine)
            : engine_(engine), was_(std::exchange(engine.requirements_first_, true)) {}
        ~RequirementsFirst() { engine_.requirements_first_ = was_; }
        RequirementsFirst(const RequirementsFirst&) = delete;
        RequirementsFirst& operator=(const RequirementsFirst&) = delete;
    private:
        EffectEngine& engine_;
        bool was_;
    };

    /// While one of these stands, every effect `put_on` puts on goes on with no end, whatever its record's duration
    /// says -- shown without a clock, standing until something takes it off (`take_off`). The owner's custom scroll
    /// (items/items_tuning.h) lands its hit under one; no retail landing opens one. Same shape as `RequirementsFirst`.
    class EndlessLanding {
    public:
        explicit EndlessLanding(EffectEngine& engine) : engine_(engine), was_(std::exchange(engine.endless_landing_, true)) {}
        ~EndlessLanding() { engine_.endless_landing_ = was_; }
        EndlessLanding(const EndlessLanding&) = delete;
        EndlessLanding& operator=(const EndlessLanding&) = delete;
    private:
        EffectEngine& engine_;
        bool was_;
    };

    /// Where `land`'s caster and target stand, which way the target faces
    /// and how the caster sees it, when the caller knows: copied onto the
    /// use, so the hit's requirement can ask `GetDistanceBetween`,
    /// `GetAngleBetween` and `IsApplicableTarget` of the two
    /// (`EffectUse::caster_at`, `target_at`, `target_candidate`). Unset,
    /// those questions are refused as before.
    struct Placement {
        std::optional<std::array<double, 3>> caster_at, target_at;
        std::optional<double> target_facing_deg;
        std::optional<aoc::world::HitCandidate> target_as;
        // The eligible recipients of this same hit, for shared magnitudes
        // such as Divine Flare's GetNumTargets(GetHitInProgress()).
        std::optional<int32_t> num_targets;
        std::optional<bool> pvp_force;
        bool reviewed_item_hit = false;
        bool allow_flat_health = false;
        // What a Mana or Stamina gain of this landing is confirmed under
        // (`GameServer::landing_source`): the carrying projectile, else the
        // ability. Zero source = the ability itself.
        uint64_t gain_source_type = 0;
        uint64_t gain_source = 0;
        // Caller-stamped landing instant so a hit's effect application and its
        // immediate recursive follow-up evaluate against the exact same clock
        // tick (#1368: `GetEffectRemainingDuration(...) >= 20.0`).
        std::optional<Clock::time_point> now;
        // The actor a `Default_Self` gate spread from (`EffectUse::source_view`).
        std::optional<aoc::world::EffectTargetView> source_view;
    };

    // Returns whether the hit's own admission passed, including effects-only hits.
    bool land(const std::string& owner_key,
              const std::optional<aoc::world::CharacterSnapshot>& caster, uint64_t actor,
              uint64_t ability, uint64_t hit_record, float charge, bool target_is_source,
              bool requirement_passed = false, uint64_t caster_actor = 0,
              bool killed_by_this_hit = false,
              const std::function<bool(uint64_t)>& ability_puts_on_self = {},
              const std::vector<std::pair<uint64_t, double>>& kept_terms = {});
    bool land(const std::string& owner_key,
              const std::optional<aoc::world::CharacterSnapshot>& caster, uint64_t actor,
              uint64_t ability, uint64_t hit_record, float charge, bool target_is_source,
              bool requirement_passed, uint64_t caster_actor, bool killed_by_this_hit,
              const std::function<bool(uint64_t)>& ability_puts_on_self,
              const std::vector<std::pair<uint64_t, double>>& kept_terms,
              const Placement& placed);

    // A notify can launch a friendly projectile whose child has no key in the ability's own hit map.
    bool launch_friendly_hit(const std::string& owner_key, const aoc::world::CharacterSnapshot& caster,
                             uint64_t self, uint64_t ability, uint64_t launch_id,
                             const std::string& targeting, float charge, const Placement& placed);

    /// The Health an item's own Self hit restores on its user, said and
    /// told. `land` moves every stat but Health (`move_stats`); an
    /// ability's heal is restored by its landing (`GameServer::landing_heal`)
    /// but an item cast's landing has none, so a health potion's hit
    /// (`Consumable_Potion_Health_T2`: `EvalFormula(HealingMod)` with `BVAdd`
    /// = the drunk item's own stat, `Base` bound to 0) landed and healed
    /// nothing. Read the way a salve's tick is (`restore_heal`): the
    /// HealingMod coefficient where there is one, else the plain BVAdd
    /// number times HealingMod's multipliers. Nothing when the hit's own
    /// requirement does not pass or its magnitude is not a heal.
    void heal_item_landing(const std::string& owner_key, const aoc::world::CharacterSnapshot& caster,
                           uint64_t actor, uint64_t ability, uint64_t hit_record);

    /// The `InputTerms` of `fired` bound with `keep_beyond_scope`, evaluated
    /// against the actor it struck as `bind_hit_terms` evaluates them, for
    /// `land` to hand the hits `fired` fires in turn. `Bard_Misc_Gambit_Target`
    /// binds `Bard_Gambit` this way, and `Bard_Misc_Gambit_Self` reads it on
    /// the Bard.
    std::vector<std::pair<uint64_t, double>> terms_kept_beyond(
        const std::string& owner_key, const std::optional<aoc::world::CharacterSnapshot>& caster,
        const aoc::abilities::EffectHit& fired, uint64_t actor, float charge);

    /// The `InputTerms` of `fired` that bind a term of retail's `Threat`
    /// equation (Base, Multiplier, Additive; world/threat_rules.h), each
    /// evaluated against the creature it struck with the caster as
    /// instigator, as `terms_kept_beyond` evaluates its own. A term whose
    /// expression does not evaluate here is left out, so the formula's own
    /// default stands for it. `GameServer::blame` hands them to
    /// `threat::damage_threat`.
    std::vector<aoc::world::threat::BoundTerm> threat_terms(
        const std::string& owner_key, const std::optional<aoc::world::CharacterSnapshot>& caster,
        const aoc::abilities::EffectHit& fired, uint64_t actor);

    /// One of a creature's hits landing on what it struck (round 2, stage
    /// 2.6; `GameServer::apply_creature_hit`).
    struct CreatureLanding {
        std::string owner_key;                      // "npc:<actor>" (world/npc_effect_owner.h)
        const aoc::world::EffectUse* use = nullptr; // the creature's (`IEffectSink::use_for`), aimed at `actor`
        uint64_t actor = 0;                         // what it struck: a character, or the creature itself
        uint64_t creature = 0;                      // the creature's own actor, for EffectsAppliedToSelf
        uint64_t ability = 0;                       // the ability whose hit it is
        uint64_t hit = 0;                           // the hit its montage named
        bool requirement_passed = false;            // the caller asked the hit's requirement already
        bool self_effects = true;                   // put EffectsAppliedToSelf on the creature
        // Fire its recursive hits for an enemy on `actor` too: not for a hit
        // landing on the creature itself, whose spread is not onto itself.
        bool recursive = true;
        // Which effects may go on at all (`Chain::admits`): crowd control
        // kept off players with `creature_effects.cc_on_players` off.
        std::function<bool(const aoc::abilities::EffectRecord&)> admits;
    };

    /// A creature's hit applying itself to what it struck, through the same
    /// chain a player's landing takes (`apply_hit`): its non-Health stat
    /// mods, what it takes off, the effects it applies -- their durations
    /// and stacks evaluated with the creature as instigator, so a knockdown's
    /// `1.5 * DisableDurationMod` reads the struck player's DisableReduction
    /// -- and what it modifies; then every hit it fires in turn (`recursive`,
    /// at most three deep, each for an enemy) on the same target, each asking
    /// its own requirement: ChainShockBounce's Status_Shocked,
    /// Hippo_ChargeStrength_Hit's stagger. Its Health, and its recursive
    /// hits' Health, are the blow's own path, not this one. Last, its
    /// EffectsAppliedToSelf (ApplyIfHit) on the creature, where it landed.
    /// What its effects' `apply` hits deal is handed to the sink
    /// (`effect_dealt`, the creature's owner key) as a tick's would be.
    void land_from_creature(const CreatureLanding& landing);

    /// A requirement asked of `actor` with `use`: whether it holds where it
    /// evaluates, nothing where it cannot -- unlike `passes`, which answers
    /// a refusal "no". A creature's hit that cannot be asked lands, as it
    /// always did (round 2, stage 2.4).
    std::optional<bool> asks(const std::string& requirement, uint64_t actor, Clock::time_point now,
                             const std::string& what, const aoc::world::EffectUse* use) const {
        if (requirement.empty()) return true;
        const auto value = number_of(requirement, actor, now, what, use);
        if (!value) return std::nullopt;
        return *value != 0;
    }

    // ------------------------------------------------------------------
    // The clocks
    // ------------------------------------------------------------------

    /// Effects whose time is up, taken off, and retail's own hit list fired
    /// for why.
    ///
    /// `UAoCStatsComponent::RemoveEffectStacks` (protocol-ref,
    /// protocol notes) reads a removal's reason once and
    /// collects exactly one list for it -- `expire` for one whose clock
    /// simply ran out, `remove` for one `take_off` marked spent, and
    /// `end` (`EffectRecord::end`, `FEffectRecordBase::EndHitsIds`,
    /// client type layout) beside
    /// whichever of those an entry's own `removal_reason`
    /// (world/status_effects.h) picks, not instead of it, both after the
    /// entry has left the combatant. This server was reading the address
    /// wrong until `RemovalReason` existed to carry it: every entry fired
    /// both `expire` and `end`, whatever actually removed it.
    ///
    /// Both fire in a loop of its own, over the whole pass, ahead of the
    /// hide loop below rather than interleaved with it entry by entry: what
    /// either puts on has to already be standing before *any* entry in this
    /// same pass is hidden and a watcher's crowd-control state recomputed,
    /// not only before its own entry's hide. Two entries can run out in one
    /// pass, and firing these per entry would let an earlier one's hide
    /// recompute with the later one's replacement not yet standing -- the
    /// wire would carry the flags cleared and then set again, not move
    /// straight across (`test_effect_engine`, "two entries in one pass").
    /// `hide_npc_effect` (game_server_combat.inl) recomputes from whatever
    /// the combatant still holds once the dying entry is already off it
    /// (`reap`, called above through `world_.expired`, erases the whole
    /// `gone` batch before either loop below starts) -- firing every
    /// entry's lists first is what lets `Tank_Grapple_Snare1`'s `end`
    /// (design/effect-records.json) stand `Tank_Grapple_Snare2` up before
    /// any recompute in the pass runs, so retail's own captured tier
    /// changes (frames 471/547, SnareValue alone) come out the same way
    /// rather than carrying StatusFlags at 0 first (docs/open-defects.md,
    /// "A tripped creature does not fall down"). Moving the reason's own
    /// list ahead of the hide loop too, beside `end`, is what changed here:
    /// retail fires the reason's list and `end` together
    /// (protocol notes), so both have to clear the same
    /// bar `end` alone used to.
    ///
    /// This loop only ever fires for a clock that simply ran out
    /// (`removal_reason == Expired`, the default, world/status_effects.h):
    /// `take_off` (a hit's own `removes`, `remove_after_hit`; a
    /// modify-effect; a revoked passive, `revoke`) marks its entry's clock
    /// spent and its reason `Removed` doing it -- retail's own bucket for
    /// its general-purpose removers (protocol notes) -- but
    /// fires its own `remove` and `end` right there, inside that same call,
    /// rather than leaving them for whenever this pass next reaps the
    /// doomed entry (`take_off`, below): retail's own order never leaves
    /// anything standing between an entry leaving `CurrentEffects` and its
    /// hit lists firing (protocol notes), and firing
    /// `remove` late let a doomed entry's list reach whatever now carries
    /// its record's name rather than only what it was written for --
    /// `Status_BurningAura`'s own dispel took a different player's fresh
    /// burn off, one tick after it landed, because this pass was the first
    /// thing ever to fire the doomed aura's own `remove` (found in review;
    /// `test_effect_engine`). A `gone` entry here whose reason is not
    /// `Expired` needs only hiding, below, from here on: whatever put it
    /// there already fired for it.
    ///
    /// What this never reaches: `put_on`'s own `result.ended` loop takes an
    /// overridden entry off directly, not through here, for any of the
    /// rules that can produce one -- it fires its own lists there instead
    /// (`put_on`, below), off the reason `EffectHolder::hold` already
    /// stamped the entry with, by whichever one branch of its own
    /// `switch (order.rule)` a call runs (`OverrideOldest`'s eviction is
    /// `Removed`; `OverrideAlways`'s is `NoApplyHits`) -- never more than
    /// one reason for what a single `hold` call evicts, since it never runs
    /// more than one of those branches. Nor a corpse's, for the same reason
    /// `expire` never has.
    ///
    /// `fire_list` opens one fresh `Chain` per call, so its guards -- an
    /// effect applied at most once, the chain at most four deep -- bound
    /// only what that one call's own hits cascade into, `end`'s no
    /// differently from `apply`'s. They do not bound a record whose `end`
    /// re-applies its own effect across separate calls: each pass here opens
    /// its own chain, so such a record would renew itself once every pass,
    /// forever, the way `Status_BurningStat` would too if its own
    /// requirement did not stop it (`put_on`, "this is what ends a burn") --
    /// the requirement, not the chain, is what ends that loop, and no record
    /// in the table needs `end` to have one (`test_effect_engine`, "how many
    /// records carry an end", walks every record's own `end` chain and pins
    /// that none of them re-applies an effect already in it).
    void expire(Clock::time_point now);

    /// Every effect whose own clock has come round.
    ///
    /// An effect that ticks does not wait to be reapplied.
    /// `Status_Conflagrating` -- which Combust, Meteor, Nova, Smite and
    /// Condemn put on, not the burn loop (design/effect-records.json) --
    /// lasts four seconds and ticks every half, and it is
    /// `STACK_StackSeperate`: every application is an entry on a clock of
    /// its own, each ticking. Each entry here ticks for itself.
    void tick(Clock::time_point now);

    // ------------------------------------------------------------------
    // The expressions
    // ------------------------------------------------------------------

    /// What a use knows that a combatant does not, for the expressions of
    /// the effects it puts on: the caster's sheet by stat id, the caster's
    /// purchases by skill id, the charge, and whether the combatant is the
    /// actor the hit spread from. The snapshot has to outlive the use.
    aoc::world::EffectUse use_of(const aoc::world::CharacterSnapshot& state, float charge,
                                 bool target_is_source) const;

    /// What `HasAlignment`, `IsFriendly` and `IsEnemy` read
    /// (world/npc_effect_context.h): the relationships, and the alignments
    /// every player carries -- `PlayerPawn_C`'s starting set, which is what
    /// `send_alignments` replicates. Without them the three refuse, as they
    /// always have; with them a caster's alignments are the player's.
    void set_relationships(const aoc::world::RelationshipCatalog* relationships,
                           std::optional<std::vector<uint64_t>> player_alignments);

    /// The effects another applier owns on the caster: Double Strike's three
    /// combo flags (abilities/combo_flags.h), which `GameServer::
    /// apply_combo_flags` puts on and `spend_combo_flags` takes off -- the
    /// path seen live letting Double Strike through. The triggers' hits name
    /// the same records in their `EffectsAppliedToSelf`, and
    /// `apply_self_effects` leaves every id listed here alone, so a flag is
    /// never put on twice. Empty until the server hands them in, and then
    /// nothing is skipped.
    void set_combo_flags(std::vector<uint64_t> effect_ids) { combo_flags_ = std::move(effect_ids); }

    /// Whether a dispel by category (`Cleric_Purify`, `Summoner_Shear_Dispel`:
    /// abilities/dispel_hits.h `dispels_by_category`) leaves the entries no
    /// cleanse may touch (`never_cleansed`: `*_ICD`, an endless record,
    /// summoning sickness). A hit carrying bRemoveAsDispel also leaves what
    /// its record's exported `bDispellable` forbids (`visit_hit_removals`). On
    /// unless the server hands in AOC_DISPEL_GUARD_OFF=1 (`GameServer::effects`);
    /// off, the filter alone decides, as before the guard.
    void set_dispel_guard(bool on) { dispel_guard_ = on; }

    /// What of a modify-cooldown record (`ModifyCooldown`, a hit's
    /// `ModifyCooldownsIds`) this server does not apply, or nothing when it
    /// applies the record. It applies `DeltaSeconds` alone -- and
    /// `DeltaCharges` of `kChargeGivingRecord` alone, a charge back for a
    /// pool that is not full: `bUseAbilityCost`, any other `DeltaCharges`
    /// (`Ranger_Dash_*` reads the pool the other way round, and no capture
    /// shows either), and a `ShouldTriggerCooldown` other than empty,
    /// `false` or `0` (one that can start a cooldown) are not read -- no
    /// capture here shows what any of them does on the wire -- and a record
    /// that writes one is refused whole rather than applied in part. A
    /// `DeltaSeconds` that comes to more than nothing is refused where it is
    /// evaluated (`modify_cooldowns`): lengthening a running cooldown and
    /// starting one (`Rogue_Thrash_SetCD`'s 15, the Spirit summons' 60) are
    /// the same record shape, and which retail does to a pool with no window
    /// running is not read. And a reduction whose other half is one of
    /// those is held back with it: `Rogue_Thrash_ResetCD` takes Thrash's
    /// cooldown back between combo steps only because `Rogue_Thrash_SetCD`
    /// puts 15 s on when the combo runs out; alone, Thrash would have none.
    static std::optional<std::string> cooldown_change_unread(const aoc::abilities::ModifyCooldown& record);

    /// The one modify-cooldown record whose `DeltaCharges` is applied:
    /// Elemental Empowerment's Firebolt charge (`Mage_EE_Fire_FireballCD`,
    /// design/effect-records.json, `Mage_EE_FireballCombo`).
    static constexpr std::string_view kChargeGivingRecord = "Mage_EE_FireballCombo";

    /// Whether this character bought any rank of that skill -- or that rank
    /// itself, when the reference names a rank -- in that tree.
    /// `Mage_ThermalEquilibrium`'s requirement asks
    /// `GetSkillPurchased(GetInstigator(), Mage,
    /// $#4847957796014348780:<rank>$)` of Mage_Passive_ThermalEquilibrium's
    /// one rank, 0x5429e6a13039c961, and a skill lookup alone never found it.
    /// Only a purchase made in `tree` counts, as in retail, whose
    /// `GetSkillPurchased` reads only the ranks `SkillTreePurchasesFastMap`
    /// holds under that tree (docs/abilities.md, "A finisher passive answers
    /// the Deadly Finisher, from its own weapon's tree").
    /// `Weapon_Finisher_Bleed` is one skill in eight weapon trees, and it
    /// answers only for the weapon whose tree it was bought in.
    bool skill_purchased(const aoc::world::CharacterSnapshot& state, uint64_t tree, uint64_t skill) const;

    /// Sets an override for dice rolls (e.g. Graceful Reflexes cleanse check).
    void set_roll_override(std::optional<double> roll) { roll_override_ = roll; }

    /// An expression evaluated against a combatant, or nothing when it cannot
    /// be -- never zero, which would be an answer rather than a refusal.
    /// `what` is the record's name, for the log line that says so. `entry`
    /// is the standing entry the expression is about, when it is about one:
    /// `GetEffectElapsedTime`, `GetEffectRemainingDuration` and
    /// `GetEffectInstigator` answer for that entry (`EffectContext::set_instance`).
    /// `hit_terms` is a landing hit's own `InputTerms`
    /// (`EffectEngine::bind_hit_terms`), for the three reads in `put_on` that
    /// answer for the hit that is putting the effect on: the application's
    /// own requirement and stacks, and the effect's duration -- the case
    /// this exists for is `Ranger_MarkOfTheBear`'s, a bare `GetTerm` with no
    /// formula scope of its own (docs/open-defects.md).
    /// `removal_filter` is `remove_after_hit`'s own, and nowhere else's: it
    /// lets a bare record reference answer as a value for that one filter
    /// (`EffectContext::record_value`), evaluated once per candidate entry
    /// with `entry` bound.
    /// `damage_mod_as_power` is `deal_health`'s own, for an amount read off
    /// the hit that triggered it (`EffectContext::set_damage_mod_as_power`).
    std::optional<double> number_of(const std::string& source, uint64_t actor,
                                    Clock::time_point now, const std::string& what,
                                    const aoc::world::EffectUse* use = nullptr,
                                    const std::vector<std::string>* tags = nullptr,
                                    const aoc::world::ReactionEvent* event = nullptr,
                                    const aoc::world::StatusEffect* entry = nullptr,
                                    const std::vector<std::pair<uint64_t, double>>* hit_terms = nullptr,
                                    bool removal_filter = false, bool damage_mod_as_power = false,
                                    const aoc::abilities::EffectRecord* incoming_progress = nullptr,
                                    const aoc::abilities::CrowdControlRecordCatalog* application_controls = nullptr,
                                    std::optional<bool> incoming_snare = std::nullopt,
                                    const aoc::world::ReactionEvent* current_hit = nullptr) const;

    /// An ability's activation requirement, evaluated as a character begins
    /// the use: against the caster's own actor, like a cost, and with
    /// `GetTarget()` what the use is aimed at -- `selection`, nothing when
    /// nothing is selected -- and the caster standing at `caster_at`
    /// (world/npc_effect_context.h, `EffectUse::activation`). `caster_moving`
    /// and `caster_in_combat` answer `IsMoving`/`IsInCombat`
    /// (`EffectContext::call`), the same way `GameServer::drain_held_costs`
    /// already computes them for a held ability's own cost --
    /// `aoc::abilities::moving` and `NpcAggro::hated_by_any` -- nothing when
    /// the caller does not know either, and then the two questions are
    /// refused as they always were. `General_Rest`'s
    /// `!IsInCombat(GetInstigator())` (design/ability-definitions.json:17745)
    /// and the three Summoner spirit guardians'
    /// `!IsMoving(GetInstigator())` (:31467/31497/31527) threw "no combatant
    /// answer" and refused every press, in or out of combat, until
    /// `GameServer::may_use` started passing these two through
    /// (game_server_abilities.inl). Nothing when the requirement cannot be
    /// evaluated.
    ///
    /// `fill`, when given, adds the rest of what only the caller knows to
    /// the use before it is asked, after the named answers above: the
    /// caster's history beyond them -- a cooldown still owed
    /// (`EffectUse::remaining_cooldown`), abilities by name -- as playtest's
    /// `GameServer::fill_history` sets it.
    std::optional<double> activation_of(const std::string& requirement, uint64_t actor,
                                        const aoc::world::CharacterSnapshot& state,
                                        std::optional<aoc::world::Selection> selection,
                                        std::optional<std::array<double, 3>> caster_at,
                                        Clock::time_point now, const std::string& what,
                                        std::optional<bool> caster_moving = std::nullopt,
                                        std::optional<bool> caster_in_combat = std::nullopt,
                                        std::optional<double> caster_seconds_since_projectile_fire = std::nullopt,
                                        std::optional<uint64_t> caster_last_ability = std::nullopt,
                                        std::optional<uint64_t> caster_using_ability = std::nullopt,
                                        const std::function<void(aoc::world::EffectUse&)>& fill = {}) const;

    /// A player's damage coefficient for one landing, where the damage
    /// export carries none because the record's number depends on the
    /// moment: `Rogue_Stab` is 1.25, and 2.5 with `Rogue_Advantage` on the
    /// rogue; `Bard_Song_Lullaby` is 0.5 and 0.03 more for each debuff on
    /// the target, up to five; `Bard_Dance_Maddening` binds DamageMod's
    /// `Base` to 0.70 for one target, down to 0.55 for five. The exporter
    /// kept only a coefficient that was already a constant, and eleven of
    /// a player's damaging abilities fell back to a flat 25
    /// (docs/abilities.md, "A hit whose number depends on the moment").
    ///
    /// `damage_mod_coefficient` (abilities/damage_mod_coefficient.h) is the
    /// one reading now, shared with a creature's own swing
    /// (`NpcAttackCatalog::coefficient_of`; used to be two, disagreeing on
    /// `Base` -- docs/open-defects.md, "Settled: one reader of DamageMod"): the
    /// magnitude with `DamageMod` standing at one, checked to be linear in
    /// it, times the `Base` it binds. This `EffectContext` is the moment it
    /// reads against: the struck creature answers `GetTarget()`, and the
    /// caster answers `GetInstigator()` -- its sheet, its purchases, and now
    /// the effects standing on it too, in any formula the magnitude calls,
    /// not only one of no terms (`EffectUse::caster_effects`,
    /// `EffectContext::effects_of`). A term bound to any other input of
    /// `DamageMod`, or a question the context cannot answer, is no
    /// coefficient at all, and the landing falls back as before.
    ///
    /// `by_projectile` says the landing came in on a projectile: a weapon's
    /// combo terms multiply by `WeaponCombo_SkillTreeCalculation`, which asks
    /// whether the hit's source is one, and the hit's own tags
    /// (`ComboStep.End`, ...) say the rest.
    std::optional<double> damage_coefficient(const aoc::abilities::EffectMagnitude& magnitude, uint64_t target,
                                             const aoc::world::CharacterSnapshot& caster,
                                             Clock::time_point now, bool by_projectile = false) const;
    std::optional<double> damage_coefficient(const aoc::abilities::EffectMagnitude& magnitude, uint64_t target,
                                             const aoc::world::CharacterSnapshot& caster,
                                             Clock::time_point now, bool by_projectile,
                                             const Placement& placed) const;

    /// What the caster's bought weapon-tree picks make of a combo hit's
    /// damage: `EvalFormula(WeaponCombo_SkillTreeCalculation)` for the
    /// landing of `magnitude`'s hit, or one when the magnitude does not
    /// name it. The number a combo row's own constant `base` leaves out
    /// (`DamageMath::ability_damage`'s `factor`). `hit_id` is the landing's
    /// hit record, whose tags the formula reads; without it the hit named
    /// like the magnitude, which most combos do not have (P153).
    double weapon_tree_multiplier(const aoc::abilities::EffectMagnitude& magnitude, uint64_t target,
                                  const aoc::world::CharacterSnapshot& caster, Clock::time_point now,
                                  bool by_projectile = false, uint64_t hit_id = 0) const;

    /// `HealingMod`'s own reading: `damage_mod_coefficient`
    /// (abilities/damage_mod_coefficient.h) again, the one reader
    /// `damage_coefficient` above already calls, given `HealingMod`'s
    /// formula id and `BV` (`kBaseTerm` again -- the same term id,
    /// docs/abilities/effect_record_catalog.h, `kHealingModFormulaId`) in
    /// place of `DamageMod`'s formula and `Base`. One reader, three call
    /// sites now -- this, `damage_coefficient` and
    /// `NpcAttackCatalog::coefficient_of` -- not a second copy of the
    /// mechanism with `HealingMod`'s id hand-substituted in, which is what
    /// this was before it drifted from `damage_mod_coefficient.h`: it read a
    /// magnitude whose export lost a term id instead of refusing it, the way
    /// `damage_mod_coefficient` already refused one on the damage side
    /// (found in review, 2026-09-25; design/effect-records.json's export
    /// carries no such heal today, so nothing here reads differently for it).
    ///
    /// A magnitude bound to `BVAdd` instead of `BV` -- the term `HealingMod`'s
    /// own equation adds outside `BV * Heal`, `(BV * Heal + BVAdd) * ...`
    /// (design/stat-equations.json:952-953) -- is refused here exactly as
    /// `damage_coefficient` refuses a `BaseAdd`-bound magnitude, for the
    /// same reason: `Rogue_DeathsMark_Lethal_Heal` binds only `BVAdd`
    /// (design/effect-records.json), and reading its raw expression as a
    /// coefficient of the killer's `HealingPower` turned a roughly 400 HP
    /// heal into a full heal at any positive `HealingPower` (found in
    /// review, 2026-09-24).
    ///
    /// `charge` is the use's `GetAbilityProgressRatio`, 0..1: a held heal
    /// released early heals for that share of its hold, because its own
    /// magnitude multiplies by it -- `Cleric_Deliverance_Heal`'s `Base` ends
    /// `* GetAbilityProgressRatio()` (design/ability-damage.json), so a
    /// release at the start of the hold heals for nothing and one held to
    /// the loop for the full amount. The landing passes the release's own
    /// charge (`PendingHit::charge`); a caller with no hold behind it keeps
    /// the full-charge default.
    /// `hit_count` counts earlier landings of this hit in the same use:
    /// Beam begins at zero and reads its falloff from each subsequent
    /// recipient, rather than resetting its magnitude for every bounce.
    std::optional<double> heal_coefficient(const aoc::abilities::EffectMagnitude& magnitude, uint64_t target,
                                           const aoc::world::CharacterSnapshot& caster,
                                           Clock::time_point now, float charge = 1.0f, int hit_count = 0) const;

    /// The same reading against a use the caller already has: an effect's
    /// own tick, whose use is the caster's as `fire_list` built it -- the
    /// charge it was put on with, the item it came from -- rather than a
    /// fresh one off the snapshot. `event` is the reaction hit the chain
    /// answers, when it answers one (`Chain::event`), for a heal written as a
    /// share of it (`Cleric_Beacon_Heal`). The overload above is this with
    /// `use_of(caster, 1, false)`.
    std::optional<double> heal_coefficient(const aoc::abilities::EffectMagnitude& magnitude, uint64_t target,
                                           const aoc::world::EffectUse& use, Clock::time_point now,
                                           const aoc::world::ReactionEvent* event = nullptr) const;

    /// Seed this engine's independent native hit-roll sequence.
    void seed_native_hit_rolls(uint32_t seed) {
        healing_critical_rolls_ = aoc::combat::HealingCriticalRoller(seed);
    }

    /// Native per-target critical roll, before this hit's heal magnitudes.
    /// Uses this hit's own tags, not the reaction's triggering damage event.
    aoc::combat::HealingCritical native_heal_critical(const aoc::abilities::EffectHit& hit, uint64_t target,
                            const aoc::world::EffectUse& use, Clock::time_point now,
                            std::optional<uint16_t> random_word = std::nullopt) const;

    /// The same native eligibility/rate roll for damage,
    /// using the damage school's critical power and the recipient's mitigation.
    /// Source metadata keeps projectile-only purchased modifiers on the actual projectile hit.
    aoc::combat::HealingCritical native_damage_critical(const aoc::abilities::EffectHit& hit, uint64_t target,
                            const aoc::world::EffectUse& use, Clock::time_point now,
                            std::optional<uint16_t> random_word = std::nullopt,
                            uint64_t source_record = 0, uint64_t source_type = 0) const;

    /// What the standing hit mods add to `hit`'s CriticalChance as it lands on `target`: every HitMod of an effect
    /// in `use.caster_effects`, or on the struck (its owner then the one struck), whose trigger holds puts in its
    /// CriticalChance rows, summed, as that
    /// term's FTermRecord merges (Merge_Add, docs/tank-fixes.md). `Weapon_Passive_Critical_Combos` is +0.01 a
    /// bought rank on any `ability.weaponcombo` hit (#883; the terms: design generator). A
    /// trigger, filter or row this cannot evaluate adds nothing.
    double hit_mod_critical_chance(const aoc::abilities::EffectHit& hit, uint64_t target,
                                   const aoc::world::EffectUse& use, Clock::time_point now,
                                   uint64_t source_ability = 0, uint64_t source_type = 0) const;

    /// What `hit`'s own `InputTerms` add to its CriticalChance as it lands on `target`: the hit function binds them
    /// (protocol-ref -> protocol-ref) and a Merge_Default or Merge_Add row adds, CriticalChance's own rule
    /// (docs/abilities.md, "A second binding for `GetTerm`"; docs/weapon-pass.md). Heartseeking's +0.3 beyond
    /// 20 m on `Ranger_Snipe_V2` and `Ranger_PowerShot` is such a row. A row that cannot be evaluated adds nothing.
    /// shortcut: a Merge_Overwrite row (Lethal Blow's consuming hit, Blood Fusion) is left out, since where it falls
    /// against the formula's own row is not read; read it when one of those hits needs a player crit.
    double hit_input_critical_chance(const aoc::abilities::EffectHit& hit, uint64_t target,
                                     const aoc::world::EffectUse& use, Clock::time_point now) const;

    /// If `hit`'s CriticalChance `InputTerms` carry an active `Merge_Overwrite` row (e.g. Lethal Blow's
    /// consuming hit, Blood Fusion reaction hit, Parasitism -> 0), returns the overwritten chance.
    std::optional<double> hit_input_critical_chance_override(const aoc::abilities::EffectHit& hit, uint64_t target,
                                                             const aoc::world::EffectUse& use,
                                                             Clock::time_point now) const;

    /// What the standing hit mods add to `hit`'s Accuracy term in UniversalMissChance (Merge_Add; CacheDB
    /// FTermRecordBase 0x5429e42d904e0005, e.g. Weapon_Proc_Heartseeker_Buff).
    double hit_mod_accuracy(const aoc::abilities::EffectHit& hit, uint64_t target,
                            const aoc::world::EffectUse& use, Clock::time_point now,
                            uint64_t source_ability = 0, uint64_t source_type = 0) const;

    /// What the standing hit mods add to `hit`'s CriticalDamage term as it lands on `target`: their rows, summed, as
    /// that term merges (Merge_Add, clamped at 0; CacheDB FTermRecordBase). DamageMod multiplies the term in on EVERY
    /// blow: `CalculateDamageCritical` (protocol-ref) is the school's CriticalPower on a crit and 1 otherwise, and
    /// the rows are added to either (Crushing Blows +0.1, Ranger_Focus +0.1, Heartseeker's +0.2/+0.1).
    double hit_mod_critical_damage(const aoc::abilities::EffectHit& hit, uint64_t target,
                                   const aoc::world::EffectUse& use, Clock::time_point now,
                                   uint64_t source_ability = 0, uint64_t source_type = 0) const;

    /// What the standing hit mods multiply `hit`'s Penetration term by as it lands on `target`: their rows,
    /// multiplied (Merge_Multiply; 1 without any). The term is `CalculateDamagePenetration` (protocol-ref),
    /// `1 - PenetrationStat`, so Power Through's 0.03-0.09 and Weighted Followthrough's 0.05-0.15 leave 3-15 % of
    /// the caster's penetration: what the client's merge does with retail's rows (docs/weapon-pass.md).
    double hit_mod_penetration(const aoc::abilities::EffectHit& hit, uint64_t target,
                               const aoc::world::EffectUse& use, Clock::time_point now,
                               uint64_t source_ability = 0, uint64_t source_type = 0) const;

    /// What the standing hit mods, the caster's and the struck's (a creature's shell: DustDevil_Immaterial x0.85 on a
    /// physical hit, CrystalGolem_AntiMagicShield x0.5 on a magical one), multiply `hit`'s damage by as it lands on
    /// `target`: their DamageMult rows, multiplied, as that term's FTermRecord merges (Merge_Multiply, clamped at 0, default 1; CacheDB
    /// FTermRecordBase 0x5429e56df8890001). Executioner is 1 + 0.01 a rank on a finisher step against a target
    /// above 25% health, Crushing Blows 1.1 on one, Heartseeker's buff 1.05 or 1.1. Taunt's and Status_Humiliated's rows are
    /// left to `aoc::combat::instigator_hit_mod_damage_multiplier`, which prices them already. `source_ability` answers
    /// `GetHitSourceRecord`, as a record of `source_type` (an ability unless told otherwise: a standing effect's
    /// tick is the effect's, which Status_Exposed's x1.25 asks for). A row this cannot evaluate multiplies by nothing.
    double hit_mod_damage_mult(const aoc::abilities::EffectHit& hit, uint64_t target,
                               const aoc::world::EffectUse& use, Clock::time_point now,
                               uint64_t source_ability = 0, uint64_t source_type = 0) const;

    /// Native miss/block metadata, rate expression and quantized roll.
    /// Unknown metadata or an unread rate refuses rather than inventing zero.
    std::optional<bool> hit_roll(const aoc::abilities::EffectHit& hit, uint64_t target,
        const aoc::world::EffectUse& use, const aoc::world::ReactionEvent& event,
        bool block, Clock::time_point now, std::optional<uint16_t> random_word = {}) const;

    // Actual current DamageMod, evaluated after the target's native roll.
    // Returns positive unrounded damage; ordinary classes retain their math.
    std::optional<double> native_damage_amount(const aoc::abilities::EffectMagnitude& magnitude,
                            uint64_t target, const aoc::world::EffectUse& use, Clock::time_point now,
                            const aoc::world::ReactionEvent& event,
                            const aoc::world::ReactionEvent* causal_hit = nullptr) const;

    /// Whether a record the skill tree grants stands as a passive once it
    /// is granted: one this server knows, without an end. 119 of the 560
    /// granted records are finite -- Mage_Passive_Fireball lasts a second,
    /// the weapon combo steps a tenth -- and those are what the skill
    /// applies for a moment, not what it holds; standing them for good
    /// would leave General_Stamina_Passive_Sprint_1's gravity and speed
    /// mods on the character forever.
    bool stands_as_passive(uint64_t effect_id) const;

    /// A passive the skill tree granted goes on the actor and stays: its
    /// record's stat mods hold, its tick hits run on its clock, its
    /// reactions (docs/abilities.md, "Reactions") answer for as long as it
    /// stands, and nothing but `revoke` takes it off, not even a death
    /// (`EffectHolder::reap`). Idempotent -- a second grant refreshes the
    /// one standing -- so a login can grant what a character already holds.
    /// Returns whether it stands afterwards. `stacks` above one lands that
    /// many stacks at once (the AppliedEffect's Stacks, clamped by the
    /// record's global stack limit), each holding every stat mod once: a
    /// guild skill node owned at rank N stands as N stacks of its
    /// GuildEffect (GameServer::sync_guild_effects). Granted again at
    /// another count, the standing entry is restacked in place.
    bool grant(const std::string& owner_key, uint64_t actor, uint64_t effect_id, int stacks = 1);

    /// An entry parked when its character left the world, put back on at the next login (world/parked_effects.h,
    /// docs/persistence.md "Effects across a relog"): the entry as it stood -- record, stacks, clock (`applied` and
    /// `expires` as parked, so the client's bar counts what is left of the whole length) -- landed by its record's
    /// stacking rule under a new entry id. The stat amounts it held are held down again as they were, not evaluated
    /// again: a meal's buff is `GetConsumedItemStat` of a meal that has been eaten, and retail's persisted record
    /// carries its AppliedStatMods (`FPersistedEffect`). Its `apply` hits do not fire again; they landed when it first
    /// went on (INFERRED: what InitNewEffect fires for a persisted effect is not read). Nothing for an entry with no end
    /// or one already over at `now`, or a dead actor. Returns whether it stands afterwards.
    bool put_back(const std::string& owner_key, uint64_t actor, aoc::world::StatusEffect entry, Clock::time_point now);

    /// Whether this actor is holding that effect right now.
    ///
    /// Asked from outside because the engine's holder is the only place that
    /// knows. A character has a second effect list of its own
    /// (`Character::ActiveEffect`, filled by the ability path), and the two
    /// do not mirror each other: an effect the engine put on -- which is
    /// every effect a hit applies -- is not in the character's list at all.
    /// Asking the wrong one is how the Summoner's pet came to be summoned,
    /// applied and then never spawned (2026-09-23; playtest 381f555f).
    bool holds(uint64_t actor, uint64_t effect_id) const {
        return standing(actor, effect_id) != nullptr;
    }

    /// When the standing entry of that effect was put on, if one stands.
    /// A recast of the same effect (`OverrideAlways`) evicts the old entry
    /// and gives the new one a fresh clock, so a caller comparing this
    /// against a clock it recorded earlier can tell a genuine reapplication
    /// apart from the same entry still standing (`GameServer::settle_pets`,
    /// Summoner pass round 18: a recast while the pet was already out never
    /// resent PetArray or the pet bar).
    std::optional<std::chrono::steady_clock::time_point> applied_at(uint64_t actor, uint64_t effect_id) const {
        const auto* entry = standing(actor, effect_id);
        if (!entry) return std::nullopt;
        return entry->applied;
    }

    /// Whether the actor cannot be killed right now: an effect whose record
    /// sets `bSetUnkillable` (`EffectRecord::set_unkillable`) stands on it,
    /// not already taken off. The client counts these on the stats
    /// component (`UAoCStatsComponent::UnkillableStacks`) and Health's own
    /// `value_min`, `IsUnkillable(GetInstigator())`, holds the bearer at one
    /// point while the count is above zero (design/stat-definitions.json).
    /// `Cleric_DefiantLight_Unkillable` is the one a player carries; its
    /// OwnerIsHit reactions then heal, put the ICD on and take Defiant Light
    /// off on the blow that would have killed (bug #15). Whoever takes a
    /// player's health down asks this (`GameServer::health_floor`).
    bool unkillable(uint64_t actor, Clock::time_point now = aoc::world::EffectClock::now()) const;
    bool pvp_opt_in_protection(uint64_t actor, Clock::time_point now = aoc::world::EffectClock::now()) const;

    /// The granted passive comes off, the way a general-purpose removal
    /// does: its clock is set to now, its own `remove` and `end` hits fire
    /// right there (`take_off`, below), and the later `expire` pass gives
    /// back what it moved, reports it gone and hides it.
    bool revoke(uint64_t actor, uint64_t effect_id);

    /// What a lingering zone's entry hit put on `actor`, taken off as the
    /// actor walks out (`GameServer::release_zone_effects`): the standing
    /// entry of `effect_id` that `instigator` put on -- the zone owner's
    /// key, the one the field's hit landed it with. Taken off as `take_off`
    /// takes anything off, so its `remove` and `end` lists fire: Arcane
    /// Circle's buff takes the caster's element stacks with it. Not a
    /// granted passive, which is `revoke`'s and which no zone ever lands --
    /// `revoke` refusing everything else is why walking out of a zone took
    /// nothing off -- and not another caster's copy of the same effect.
    bool release(uint64_t actor, uint64_t effect_id, const std::string& instigator, Clock::time_point now,
                 uint64_t source_zone = 0);

    /// Removes every standing non-granted, non-debuff, non-ICD effect on `actor` whose instigator is `instigator`,
    /// using RemovalReason::NoApplyHits so no remove-trigger proc fires. Used at duel activation to strip pre-existing
    /// party and opponent buffs, infinite auras, redirects and companion hidden markers (e.g. Tank_IronAura,
    /// Tank_Aegis_AllyBuff, Tank_Protect_Target, Bard_Music_*_Buff/_FX, Cleric_DefiantLight/_Unkillable) without
    /// clearing *_ICD cooldowns, granted passives, self-buffs or debuffs. Returns the number of effects taken off.
    size_t release_beneficial_from(uint64_t actor, const std::string& instigator, Clock::time_point now);

    /// An effect standing on the actor, taken off: its clock set to now,
    /// its reason marked `Removed`, and its own `remove` and `end` hits
    /// fired right here, before anything applied afterwards can be caught
    /// by them (protocol notes, `expire`'s own doc
    /// comment above). The later `expire` pass reaps the doomed entry --
    /// gives back what it moved, reports it gone and hides it -- but fires
    /// nothing for it a second time.
    ///
    /// `now` is the caller's own clock, not a fresh `EffectClock::now()`: a
    /// re-application in the same call -- `remove_after_hit` then `put_on`
    /// for the same record -- hands `hold` an `effect.applied` from that
    /// same `now`, and the doomed entry's `expires` has to be at or before
    /// it for `EffectHolder::hold`'s stale check to see it as gone rather
    /// than stack onto it (docs/open-defects.md, "`take_off` leaves the
    /// entry standing until the next tick"). `revoke` has no such `now` and
    /// keeps reading the wall clock.
    ///
    /// Fires nothing for an entry the live world already carries doomed --
    /// read before dooming it again, not assumed from `held`, which can be a
    /// caller's own stale snapshot (`remove_after_hit`'s loop over
    /// `world_.view`'s copy of `effects`): a reason list this same take-off
    /// is about to fire can itself take the same entry off from deeper in
    /// the call (another `remove_after_hit`, its own filter matching the
    /// same record), and `EffectHolder::hold`'s item-replace branch does not
    /// itself guard against replacing an already-doomed entry a second time.
    ///
    /// `reason` is `Removed` for every general-purpose take-off; an effect
    /// cost passes `Consumed` (`consume`), which fires `consume` instead.
    bool take_off(uint64_t actor, const aoc::world::StatusEffect& held,
                 Clock::time_point now = aoc::world::EffectClock::now(),
                 aoc::world::RemovalReason reason = aoc::world::RemovalReason::Removed,
                 bool synchronous_native_death = false,
                 const std::function<bool()>& native_current = {});

    /// Synchronously reverts stat moves and notifies `sink_.effect_hidden` for
    /// entries on `actor` already doomed by `take_off` (`expires <= now`,
    /// non-`Expired`, `!removal_completed`) so client `CrowdControlState` clears
    /// immediately before `confirm_ability` instead of waiting for `expire()` (#2056).
    void flush_taken_off(uint64_t actor, Clock::time_point now = aoc::world::EffectClock::now());

    /// An ability's effect cost paid by `actor`: up to `stacks` stacks of
    /// `effect_id` taken off, with retail's reason for it, `Consumed`
    /// (`abilities::effect_price_of`), so the record's `consume` list fires
    /// -- `Rogue_Advantage`'s `Rogue_Trounce_Add`. What stands is all that
    /// is taken; the count taken comes back, zero when none stood.
    int consume(uint64_t actor, uint64_t effect_id, int stacks, Clock::time_point now = aoc::world::EffectClock::now());

    using PreparedEffectFlags = std::function<std::optional<uint8_t>(
        const aoc::abilities::EffectRecord&, uint64_t, const aoc::world::EffectUse&,
        const aoc::world::ReactionEvent&, const std::vector<std::pair<uint64_t, double>>&, PreparedEffectPhase)>;

    // The hit's admission already passed. This prepares only native target
    // removals/application rows; no pools, effects, callbacks or children run.
    // Unknown immunity/resistance metadata refuses the plan. Unsupported
    // extra payload stages refuse until their own native stage is supplied.
    std::optional<PreparedHitPayload> prepare_hit_payload(
        const aoc::abilities::EffectHit& hit, uint64_t actor, Clock::time_point now,
        const aoc::world::EffectUse& use, const aoc::world::ReactionEvent& event,
        const PreparedEffectFlags& flags,
        const std::vector<std::pair<uint64_t, double>>& kept_terms = {},
        const std::function<bool(const aoc::abilities::EffectRecord&)>& admits = {});

    // Uses frozen application requirements/counts/override durations and
    // exact removal identities. Effect-instance initialization and a record's
    // own duration still run at application, as the native effect path does.
    std::vector<EffectDamage> commit_hit_payload(
        const std::string& owner_key, uint64_t ability, const PreparedHitPayload& payload,
        Clock::time_point now, const aoc::world::EffectUse& use,
        const aoc::world::ReactionEvent& event, const PreparedEffectFlags& flags,
        uint64_t source_zone = 0, double held_seconds = 0,
        std::vector<PreparedEffectApplication>* outcomes = nullptr);

    /// The effect of that record standing on the actor, if one does.
    /// `now`: the clock an expiry is judged on -- the world's own unless a caller that put the effect on at a time of its
    /// own says that time (a test, whose entries would otherwise run out on a slow machine between its put-on and its
    /// look: test_cleric_parity's Burning worker on a loaded CI runner, 2026-11-10).
    std::optional<aoc::world::StatusEffect> standing_effect(uint64_t actor, uint64_t effect_id,
                                                            Clock::time_point now = aoc::world::EffectClock::now()) const;

    /// The effect of that record standing on the actor that `instigator` put on -- the entry `release` would take off
    /// for the same key -- and not another caster's copy of the same record (`standing_effect` answers for whoever's
    /// comes first). A granted, removed or expired entry does not count, as in `release`. A mark a caster's second
    /// press acts on is theirs only (`GameServer::dimensional_bolt_recast`).
    std::optional<aoc::world::StatusEffect> standing_effect_from(
        uint64_t actor, uint64_t effect_id, const std::string& instigator,
        Clock::time_point now = aoc::world::EffectClock::now()) const;

    /// Whether a requirement lets something through. An empty one always
    /// does; one that cannot be evaluated never does. `entry` as `number_of`
    /// takes it: the standing entry the requirement is about, when it is
    /// about one -- a reaction's trigger is evaluated against the entry
    /// whose reaction it is (`EffectEngine::react`).
    bool passes(const std::string& requirement, uint64_t actor, Clock::time_point now,
                const std::string& what, const aoc::world::EffectUse* use = nullptr,
                const std::vector<std::string>* tags = nullptr,
                const aoc::world::ReactionEvent* event = nullptr,
                const aoc::world::StatusEffect* entry = nullptr,
                const std::vector<std::pair<uint64_t, double>>* hit_terms = nullptr,
                bool removal_filter = false) const;

    // ---- Reactions --------------------------------------------------------
    //
    // What happens to a combatant, told to the effects standing on it
    // (docs/abilities.md, "Reactions"): each reaction bound to the event
    // whose trigger passes fires its hits on the owner, the instigator or
    // the targets, as the record says. The passives the skill tree grants
    // are made of these -- Momentum on a Fighter's damaging hits, Courage
    // on a Tank's finisher, Divine Power on a Cleric's heal -- and so are
    // 85 debuffs that answer their bearer being hit.

    /// The owner dealt a hit: to the actors in `targets`.
    void owner_hits(const std::string& owner_key, uint64_t owner, aoc::world::ReactionEvent event,
                    const std::vector<uint64_t>& targets, bool defer_tank_courage = false);
    /// The complete native hit after its scalar recipient landings. Only
    /// Tank Courageous's owner-target Courage payload is deferred here.
    /// event.num_targets includes redirect entries; targets excludes them.
    void grouped_owner_hits(const std::string& owner_key, uint64_t owner,
                            aoc::world::ReactionEvent event, const std::vector<uint64_t>& targets);
    /// The reaction currently delivering synchronous effect damage, or none.
    /// The server uses this source for effect hit notifications.
    uint64_t reaction_source() const { return reacting_ ? reacting_record_ : 0; }
    enum class HitReactionPhase { Both, Applying, Settled };
    /// Applying rules run once for the complete hit; settled rules retain each target's measured event.
    void applying_hit_reactions(const std::string& owner_key, uint64_t owner,
                                aoc::world::ReactionEvent event, const std::vector<uint64_t>& targets,
                                HitReactionPhase phase = HitReactionPhase::Both);
    /// A hit's own OwnerIsHit rule that asks what the hit did (Body and Spirit; the Bloodrunner set's
    /// Proc_Siphon_Reaction_Heal_HoT) waits for the settled hit, a tick included: pricing a coefficient is too early.
    void settled_body_and_spirit_reactions(const std::string& owner_key, uint64_t instigator,
                                        uint64_t target, aoc::world::ReactionEvent event);
    /// The owner took a hit from `instigator`.
    void owner_is_hit(const std::string& owner_key, uint64_t owner, aoc::world::ReactionEvent event,
                      uint64_t instigator);
    /// A hit against the owner missed (`EHitFlag::Miss`): the fragility General_Dodge_Evasion carries
    /// breaks it, unless the Evasive Maneuver Tracker stands. Called by each site that decides a miss against
    /// a player; no OwnerIsHit reaction fires on it.
    void owner_evaded(uint64_t owner);
    /// Retail `ABaseCharacter::BreakStealth` (protocol-ref, protocol notes): removes every
    /// standing effect that grants stealth (`world::grants_stealth`: Rogue_Stealth, Ranger_Camouflage,
    /// Summoner_PhaseOut) with `RemovalReason::Removed` (reason byte 3). True when at least one was removed.
    bool break_stealth(uint64_t actor, Clock::time_point now = Clock::now());
    /// The effects of General_Dodge's press that `dodge_pressed` puts on through the engine (Evasion, and the
    /// Evasive Maneuver Tracker under its record's requirement), so the press's generic effect walk leaves them out.
    static bool dodge_gated_effect(uint64_t effect_id);
    /// A Dodge press has paid. `before` is the caster as it stood before the payment: the
    /// Tracker's requirement (skill bought and Stamina == MaxStamina) and Evasion's `pre_apply`
    /// (General_Stamina_Dodge_EvasiveManeuver_Apply_Hit, under its own requirement) are asked against it, since
    /// the cost has already left the live pool. Sprint and every other ability do not come here.
    void dodge_pressed(const std::string& owner_key, uint64_t actor, uint64_t ability,
                       const aoc::world::CharacterSnapshot& before, Clock::time_point now);
    // A creature's (or companion's) own OwnerIsHit reactions, for any striker.
    // Requires this actor's actual npc: key and creature use; it does not
    // activate other NPC reactions or the generic Incapacitated break path.
    void owner_is_hit_npc(const std::string& owner_key, uint64_t owner,
                                aoc::world::ReactionEvent event, uint64_t instigator);
    /// The owner consumed a use of an ability. `ability_name` is its own
    /// record name (`AbilityDefinition::name`), for `RecordNameContains(
    /// GetConsumedAbility(), ...)`; empty answers "does not contain" rather
    /// than refusing, as before this was read at all.
    void ability_consumed(const std::string& owner_key, uint64_t owner, uint64_t ability,
                          const std::vector<std::string>& ability_tags, const std::string& ability_name = {});
    /// The owner died, to `killer`: what an instigator-bound reaction's hits
    /// land on, so `Rogue_DeathsMark_Lethal` fires on whoever struck the
    /// killing blow and not on the corpse (design/effect-reactions.json;
    /// its own target is `HitInstigator`, an `EReactionTarget` flag
    /// `reaction_catalog.h` now reads -- `ReactionTargets::hit_instigator`).
    /// Its BVAdd heal reads the dead owner's source stats separately from
    /// the killer's target stats, and includes BaseValue's default of one.
    void owner_dies(const std::string& owner_key, uint64_t owner, uint64_t killer);

    /// A magnitude's amount, evaluated against the target as it stands.
    /// `event` is the reaction hit this amount answers, when it is one
    /// (`move_stats`): a magnitude that asks `GetStatModValue(GetHitEvent(),
    /// ...)`, as `Tank_Passive_Courageous_CourageOnTakeDmg` does
    /// (design/effect-records.json:88949), reads it nowhere else.
    ///
    /// Most magnitudes carry their real number in `terms`, not `value` --
    /// the file's own premise, above -- and `magnitude.amount()` reads the
    /// first one raw. That is the right reading for a `DamageMod`/
    /// `HealingMod` coefficient (`scaled()`), for a raw `Health` coefficient
    /// `fire` scales itself, and for a magnitude whose `value` never reads
    /// any of its own terms at all -- the lava's own `Status_Burning`
    /// magnitudes, whose `value` is nothing but a shared `EvalFormula(...)`,
    /// and `Bard_Song_Hymn_ManaGain_ST`/`_AOE`, which have term ids and no
    /// `value` at all (found in review, 2026-09-25; docs/open-defects.md).
    /// Whether `value` reads a term is the same question
    /// `damage_mod_coefficient`'s own `asked` (abilities/damage_mod_coefficient.h)
    /// already answers for `HealingMod`'s bindings, through `heal_coefficient`
    /// above: whether `:<term id>$` turns up in `value` or in another
    /// binding's own expression. Anything else that carries terms
    /// binds them into its own `value` through `GetTerm`, and reading the
    /// bare term dropped that expression on the floor:
    /// `Cleric_CommunalRestoration_TempHPBuff` is `GetTerm(Base) *
    /// GetStat(GetTarget(), MaxHealth)` with `Base` bound to 0.1, and read
    /// raw it gave +0.1 instead of +0.1 x MaxHealth. For those, evaluate
    /// `value` with the magnitude's own terms bound the way the landing
    /// hit's own `InputTerms` already are (`bind_hit_terms`,
    /// `EffectContext::term_of`): `GetTerm` answers from them when no
    /// formula scope binds the id first.
    ///
    /// Two more readings stay on the raw term. A value that ends in native
    /// code (`native_value`): `DamageMod`, `HealingMod`, and `BurnFormula`,
    /// the third, written exactly like `DamageMod` and named by all 16 burns
    /// -- evaluating it reads `GetHitInProgress` as a bare handle and
    /// answers nonsense. And an amount written as a share of the hit that
    /// triggered it (`reads_hit_event`) with no such hit here: outside the
    /// reaction it was written for, the term alone at least answers
    /// something.
    ///
    /// The term alone is still the answer when the whole expression cannot
    /// be evaluated, which is what it was before any of this: a magnitude
    /// whose value asks something this server has no answer for keeps the
    /// number it had rather than losing its modifier.
    std::optional<double> amount_of(const aoc::abilities::EffectMagnitude& magnitude, uint64_t actor,
                                    Clock::time_point now,
                                    const aoc::world::EffectUse* use = nullptr,
                                    const std::vector<std::string>* tags = nullptr,
                                    const aoc::world::ReactionEvent* event = nullptr,
                                    const std::vector<std::pair<uint64_t, double>>* hit_terms = nullptr) const;

    /// A magnitude's whole `Value`, its own `InputTerms` bound first --
    /// `amount_of`'s answer when it reads its terms, and `deal_health`'s
    /// read of a hit-event share, which alone asks EvalFormula(DamageMod)
    /// for the stand-in power (`damage_mod_as_power`). Nothing when the
    /// whole expression cannot be evaluated.
    std::optional<double> whole_value(const aoc::abilities::EffectMagnitude& magnitude, uint64_t actor,
                                      Clock::time_point now, const aoc::world::EffectUse* use,
                                      const std::vector<std::string>* tags,
                                      const aoc::world::ReactionEvent* event,
                                      bool damage_mod_as_power = false,
                                      const std::vector<std::pair<uint64_t, double>>* hit_terms = nullptr) const;

    /// What the design data says a stat may not go below or above.
    ///
    /// Not decoration: `Status_BurningDur` is capped at 24, and that number
    /// is the game's own words about the effect it carries -- "Lasts 8
    /// seconds or up to 24 seconds based on total applied burn". Without the
    /// cap a field's burn timer climbed for ever, because the lava tops that
    /// stat up by `Max(8.0 - dur, 4.0)` every tick and nothing stopped it.
    ///
    /// Both are expressions in the design data, so both are evaluated rather
    /// than parsed; one that cannot be evaluated is no bound at all.
    std::pair<std::optional<float>, std::optional<float>> stat_bounds(
            const std::string& stat, uint64_t actor, Clock::time_point now,
            const aoc::world::EffectUse* use = nullptr) const;

private:
    /// Whether the stat folds its modifiers as a product (`fold_mods`), in
    /// which case an effect's modifier on it is held by the effect and read
    /// where the stat is, never added into a total. Without the stat design
    /// nothing is known to multiply, and every modifier is moved as before.
    bool multiplies(const std::string& stat) const;

    /// Fuse (`Mage_Passive_Fuse`, 0x5429e55608f20407) holds a burn it lands
    /// on a Shocked target at x1.5: `BurnFormula`'s own `DamageMult` term
    /// (design/stat-formulas.json, term id 0x5429e56df8890001) --
    /// `var mult=1.0; if(GetSkillPurchased(GetInstigator(), Fuse)){
    /// if(GetEffectCount(GetTarget(), Status_Shocked)>0 ||
    /// GetEffectCountByTag(GetTarget(),"Debuff.Shocked")>0){mult=1.5;}} mult`.
    /// Reached only from `amount_of`'s raw-term return: a burn magnitude's
    /// `value` is a bare `EvalFormula(<F>)` with no coefficient of its own
    /// (`Mage_Fireball_BurningStat`, design/effect-records.json), and
    /// `F` is read out of that text and multiplied in only when `F`'s own
    /// equation is DamageMod's shared one (design/stat-equations.json,
    /// 0x5429e4ba694c0001 -- `kDamageModFormulaId` in
    /// effect_record_catalog.h names the *formula*, not this equation) and
    /// `F` binds a `DamageMult` term. No design data, no such `F`, no
    /// `DamageMult` term, or a term this cannot evaluate leaves the amount
    /// unmultiplied rather than refusing the burn.
    double formula_damage_mult(const aoc::abilities::EffectMagnitude& magnitude, uint64_t actor,
                               Clock::time_point now, const aoc::world::EffectUse* use,
                               const std::vector<std::string>* tags,
                               const aoc::world::ReactionEvent* event) const;

    /// Takes back one modifier an effect held while it stood (`put_on`): the
    /// other half of a while-it-lasts change, when the effect runs out or a
    /// refresh replaces it.
    ///
    /// Taking back a raise is floored at zero unless something standing on
    /// the combatant holds the same stat down. Some of what effects raise is
    /// a pool that something else spends: `Character::absorb` draws a
    /// shell's `TempHealth` down, and an ability's cost draws down a class
    /// resource such as the +20 `Fighter_Momentum` of `Fighter_Blitz_Raging`.
    /// What has been spent is already gone, and taking the whole raise back
    /// on top of it took it twice -- a shell broken and then refreshed came
    /// back as no shell at all (0 - 200 + 200), and one broken and then run
    /// out left `TempHealth` at -200, which ate the next shell whole (found
    /// in review, 2026-09-22; test_effect_engine).
    ///
    /// The floor is only for a stat nothing is holding down. `MoveSpeedMult`
    /// is raised by 59 effect records and lowered by 46, and a sprint that
    /// runs out under a snare must leave the snare's -0.5, not zero -- the
    /// snare would later give back +0.5 it never took. No effect record
    /// holds `TempHealth` or `Fighter_Momentum` down, so on those the floor
    /// is all there is. That split is this server's reading of the records
    /// (design/effect-records.json), not something read out of the client.
    /// Taking back a lowering adds up with no floor, as putting it on did.
    void give_back(uint64_t actor, const std::string& stat, float amount);
    /// What an effect holds down while it lasts, moved onto the actor's
    /// stats: a new entry's `moved`, or what an entry gained or lost with
    /// its stacks (`world::restack`). A multiplying stat is not moved.
    void hold_down(uint64_t actor, const std::string& effect,
                   const std::vector<std::pair<std::string, float>>& moved);

    /// A hit's own `InputTerms`, evaluated once against the struck actor and
    /// stored on the chain before its effects go on -- the client's own
    /// mechanism (protocol-ref binds them into the context protocol-ref hands
    /// its own effects): `Ranger_MarkOfTheBear`'s duration is a bare
    /// `GetTerm` with no formula of its own to open a scope, and this is the
    /// scope `EffectContext::term_of` reads instead (docs/open-defects.md,
    /// "`Ranger_MarkOfTheBear` never expires"). A filter is asked only for an
    /// optional term, as the client's own binding does; one bound already on
    /// the chain is replaced, not merged -- nothing here binds a term twice.
    void bind_hit_terms(const aoc::abilities::EffectHit& fired, uint64_t actor,
                        Clock::time_point now, Chain& chain);

    /// One of an effect's hit lists -- `apply`, `tick` or `expire` -- fired
    /// for an effect that is on, and what it dealt landed. The use is the
    /// effect's own: the caster as they stand now, the charge the effect
    /// was put on with.
    void fire_list(const std::vector<std::string>& hits, uint64_t actor,
                   const aoc::world::NpcEffect& effect, Clock::time_point now, bool ticking = false);

    /// What ends with `record` when it ends (Evasive Maneuver with General_Dodge_Evasion).
    void end_dependants(uint64_t actor, const aoc::abilities::EffectRecord& record, Clock::time_point now);
    /// An effect taken off before its clock ran out (`StatusEffect::removed`):
    /// its record's `RemoveHitsIds`, the ones its `expire` list does not fire
    /// already, and what those give their instigator (`self_effects`, which
    /// `fire` lands nowhere). `Bard_Dance_Shielding_TempHP` used up fires
    /// `Bard_Dance_Shielding_Passive`: a Resonance for a Bard who bought Mighty.
    void fire_removed(const aoc::abilities::EffectRecord& record, uint64_t actor,
                      const aoc::world::NpcEffect& effect, Clock::time_point now);

    /// A hit's own magnitudes, Health excepted, moved on the target. Health
    /// is the damage path's, which deals a hit's own Health where the hit
    /// lands; dealing it here as well would land every hit twice.
    /// `event` is the reaction event this hit answers, when `apply_hit` was
    /// called from `react` (`Chain::event`); null for an ordinary hit, which
    /// has none.
    /// `reaction`, where the hit is a reaction's (`Chain::reaction`), has a
    /// move the client draws a number for told to the sink under it, with
    /// `owner_key` (`IEffectSink::effect_moved`).
    void move_stats(const aoc::abilities::EffectHit& fired, uint64_t actor,
                    Clock::time_point now, const aoc::world::EffectUse* use,
                    const aoc::world::ReactionEvent* event = nullptr,
                    const std::string* owner_key = nullptr, uint64_t reaction = 0,
                    std::string_view paid_stat = {}, uint64_t gain_source = 0, uint64_t gain_type = 0,
                    const std::vector<std::pair<uint64_t, double>>* hit_terms = nullptr);
    void move_flat_health(const aoc::abilities::EffectHit& fired, uint64_t actor,
                          Clock::time_point now, const std::string& owner_key,
                          uint64_t from_ability, const Chain& chain);

    /// A coefficient for the caster's power, moved on the target by the
    /// formula it names: a shield's `TempHealth` up, a plant's Mana down.
    void move_scaled(const aoc::abilities::EffectMagnitude& magnitude, double coefficient,
                     const aoc::world::EffectUse* use, uint64_t actor, Clock::time_point now,
                     const std::string& by_hit);

    /// The `[Gain]` line for a stat move that raises Mana (issue #21, round 9:
    /// "can't tell if it gave mana"). Health has its own lines at each heal.
    void say_gain(uint64_t actor, const std::string& stat, float by, float value, const std::string& from);

    /// The `[Gain]` line for a heal: what it restored of what it asked.
    static void say_heal(uint64_t actor, float restored, double asked, const std::string& from);

    /// A coefficient times the caster's power, by the formula the magnitude
    /// names -- what the native `CalculateDamage()` and `HealingMod` do with
    /// it, as far as the design data spells it out.
    ///
    /// A heal (design/stat-formulas.json, HealingMod): the caster's
    /// HealingPower, times one plus PowerAddMult, MagicalPowerAddMult and
    /// HealingAddMult, times PowerMult, MagicalPowerMult and HealingMult --
    /// a multiplier the sheet does not carry is one -- times one plus the
    /// target's HealingReceivedAddMult. The critical term and the
    /// experience-debt dampening are left out, like their damage
    /// counterparts. Damage to a stat other than Health: the coefficient
    /// times the larger power, with no mitigation, because mitigation is
    /// Health's. Nothing without a caster to read: a heal from nobody heals
    /// nothing, and says so.
    std::optional<double> scaled_amount(const aoc::abilities::EffectMagnitude& magnitude,
                                        double coefficient, const aoc::world::EffectUse* use,
                                        uint64_t actor) const;

public:
    /// The amount an effect holds a stat by while it stands: a scaled
    /// magnitude is a coefficient for the caster's power (`HealingMod`/
    /// `DamageMod`, `effect_record_catalog.h`), signed + for a heal
    /// and - for damage; anything else is its own amount, unsigned. The same
    /// arithmetic `put_on` gives an effect's `stat_mods`
    /// (`effect_engine.h`, `put_on`), pulled out so `GameServer::
    /// apply_ability_effects`'s self-cast list path can read a magnitude the
    /// way the engine does instead of handing the raw formula string to the
    /// character's `StatSheet` (docs/mage-pass.md "Batch 3").
    /// `event`, where the chain answers one (`Chain::event`), is handed on to
    /// `amount_of`: a reaction's effect whose modifier reads the hit that
    /// triggered it (playtest).
    std::optional<double> held_amount(const aoc::abilities::EffectMagnitude& magnitude, uint64_t actor,
                                      Clock::time_point now, const aoc::world::EffectUse* use,
                                      const std::vector<std::string>* tags = nullptr,
                                      const aoc::world::ReactionEvent* event = nullptr,
                                      const std::vector<std::pair<uint64_t, double>>* hit_terms = nullptr) const;

    /// A heal's coefficient times the caster's HealingPower and its
    /// multipliers, times one plus the target's HealingReceivedAddMult.
    /// Nothing for a caster without HealingPower. Public, because a hit's
    /// own heal is the landing's to deal, the way a hit's own damage is.
    std::optional<double> scaled_heal(double coefficient, const aoc::world::EffectUse& use,
                                      uint64_t actor) const;

    /// `amount` times `HealingMod`'s multipliers, what `scaled_heal`
    /// multiplies the coefficient times HealingPower by: one plus the
    /// caster's PowerAddMult, MagicalPowerAddMult and HealingAddMult
    /// (HealAM), times its PowerMult, MagicalPowerMult and HealingMult
    /// (HealM), times one plus the target's HealingReceivedAddMult (Hrec);
    /// the critical term and the dampening are left out, as there.
    /// `(BV * Heal + BVAdd) * HealAM * HealM * CHeal * Hrec * Dampening`
    /// (design/stat-equations.json) multiplies `BVAdd` by them too, so a heal
    /// bound to `BVAdd` alone -- a salve's tick, the item's own Health -- is
    /// that number times these (`restore_heal`). A use with no caster's
    /// sheet multiplies by its own baselines, one.
    double heal_multiplied(double amount, const aoc::world::EffectUse& use, uint64_t actor) const;

    /// A damage coefficient times the larger of the caster's two powers,
    /// with no mitigation: what a stat other than Health takes.
    std::optional<double> scaled_by_power(double coefficient, const aoc::world::EffectUse& use) const;

private:
    /// The effect of that record standing on the actor, out of the world's
    /// view of it. The pointer is into `standing_view_`, good until the next
    /// call.
    const aoc::world::StatusEffect* standing(uint64_t actor, uint64_t effect_id,
                                             Clock::time_point now = aoc::world::EffectClock::now()) const;
    mutable std::vector<aoc::world::StatusEffect> standing_view_;

    /// One effect going on, and what it does the moment it does.
    ///
    /// Returns what its `apply` hits produced, as coefficients rather than
    /// numbers, because that is what a magnitude's term is everywhere else in
    /// this server (`ability_damage`).
    std::vector<EffectDamage> put_on(const aoc::abilities::AppliedEffect& applied,
                                     const std::string& owner_key, uint64_t actor,
                                     Clock::time_point now, uint64_t from_ability, Chain& chain,
                                     bool granted = false,
                                     const PreparedEffectApplication* prepared = nullptr);
    /// Whether `record` is turned away from `actor` as it goes on: its
    /// application roll, Boss tag / CC immunity (protocol-ref, protocol-ref),
    /// resist rate (`EffectRecordCatalog::resist_rate_of`), and standing
    /// `FResistanceRecordBase` carrier rolls (protocol-ref).
    std::optional<IEffectSink::Refusal> application_refusal(
        const aoc::abilities::EffectRecord& record, const std::string& owner_key, uint64_t actor,
        Clock::time_point now, const Chain& chain) const;
    std::optional<int> application_count(const aoc::abilities::AppliedEffect& applied,
        const aoc::abilities::EffectRecord& record, uint64_t actor, Clock::time_point now, const Chain& chain) const;
    std::optional<double> application_duration(const aoc::abilities::AppliedEffect& applied,
        const aoc::abilities::EffectRecord& record, uint64_t actor, Clock::time_point now, const Chain& chain) const;
    void visit_hit_removals(const aoc::abilities::EffectHit& hit, uint64_t actor, Clock::time_point now,
        const aoc::world::EffectUse* use,
        const std::function<bool(const aoc::world::StatusEffect&, int)>& take);

    void cache_conflagrating(aoc::world::StatusEffect& effect,
        const aoc::abilities::EffectRecord& record, uint64_t actor,
        Clock::time_point now, const Chain& chain);
    std::optional<double> native_damage_with_terms(const aoc::abilities::EffectMagnitude& magnitude,
        uint64_t target, const aoc::world::EffectUse& use, Clock::time_point now,
        const aoc::world::ReactionEvent& event,
        const std::vector<std::pair<uint64_t, double>>* prepared,
        const aoc::world::ReactionEvent* causal_hit = nullptr) const;

    /// `FAbilityHitRecordBase::EffectsAppliedToSelf`: what a landed hit puts
    /// on its own caster, not on what it struck. Doublestrike's whole
    /// mechanism -- its five `AnimMontages` entries each need one of three
    /// hidden buffs on the rogue, and none of them reaches the rogue any
    /// other way: not through `ApplyEffects`, which lands on the target, and
    /// not through a stat modifier, since Lacerate, Stab and Thump carry none
    /// (docs/abilities.md, "Doublestrike").
    ///
    /// Only `EApplyOnHitBehavior::ApplyIfHit` is acted on: the hit is one
    /// this server has already confirmed landed once, so its self effects go
    /// on once. What `ApplyForEachHit` means for a hit that strikes more
    /// than one target in the same use is not read anywhere in this
    /// repository, so it is left alone rather than guessed at
    /// (docs/open-defects.md).
    ///
    /// `max_applications` gates the application itself, not the stacks a
    /// single one adds: at or past that many already standing, this landing
    /// puts on no more -- except for a `STACK_StackInPlace` record, where
    /// the record's own in-place limit already caps what stands and this
    /// gate would only hold it below that limit. Most carriers of the field
    /// are exactly that shape: `Cleric_Mend_Combo`'s in-place limit is 5 and
    /// its `max_applications` is 1, so under the plain reading the second
    /// landing ever sees it already at its "limit" of one and skips, and the
    /// 2 s clock is never refreshed either -- `Cleric_Mend_Heal`'s own
    /// `GetEffectCount` term then never sees more than one stack (found in
    /// review, 2026-09-25; docs/open-defects.md, "the `max_applications`
    /// gate reads the first entry's own stacks"). None of Doublestrike's
    /// three ever reaches this gate at all -- all three are
    /// `STACK_OverrideAlways`, which never leaves more than one stack
    /// standing regardless of how many times it lands -- so this is this
    /// server's own reading of the field for whatever else carries one, not
    /// something seen gate a real landing.
    ///
    /// `ability_puts_on_self`, when it says yes for this entry's own effect
    /// id, means the ability this hit belongs to already puts the same
    /// effect on the same caster through its own `design/ability-effects.json`
    /// list (`GameServer::apply_ability_effects`), at the press rather than
    /// the landing. That store and this one are never reconciled -- a second
    /// copy through here would be a second icon and a second stat move for
    /// one press (`Rogue_Feint` -> `Rogue_Guile`; found in review,
    /// 2026-09-24) -- so an entry the press really does grant is left for
    /// that list to put on, and skipped here.
    ///
    /// `Rogue_Sap` -> `Rogue_Sap_Advantage` -> `Rogue_Advantage` looks like
    /// the same shape and is not: the press skips `Rogue_Advantage` outright
    /// (`abilities::skipped_at_the_press`, `GameServer::apply_ability_effects`)
    /// because no montage ever grants it that way, so `ability_puts_on_self`
    /// must say *no* for it here too, or this hit's own recursive grant is
    /// skipped for a press that skipped it as well, and Sap on ten stacks of
    /// Poison grants no Advantage at all (docs/abilities.md, "The recursion
    /// check still said the press granted it"; found in review, 2026-09-25).
    void apply_self_effects(const aoc::abilities::EffectHit& fired, const std::string& owner_key,
                            uint64_t caster_actor, uint64_t from_ability, Clock::time_point now,
                            const aoc::world::EffectUse* use,
                            const std::function<bool(uint64_t)>& ability_puts_on_self = {});

    /// What a hit's own `EffectsToRemoveIds` takes off the actor it just
    /// landed on, once it has gone off: `fired->removes`, filtered by
    /// `fired->removal_filter` against the actor -- one that cannot be
    /// evaluated lets nothing through -- at most `fired->max_removed` of
    /// their stacks (zero: all), an in-place entry left standing with the
    /// rest (`take_stacks`). `Rogue_AdvantageRemove`'s `removes:
    /// [Rogue_Advantage]`, Mage_EE_Fire's apply hits removing the other
    /// three elements. Called by `apply_hit` (an ability's own hit, and a
    /// reaction's: `Mage_Status_Shocked_ReactedHit`'s hit removes
    /// `Status_Shocked` through it) and `fire` (an effect's) -- the two
    /// places a hit lands.
    ///
    /// `removal_filter` is asked once per candidate entry, with that entry
    /// bound (`entry`, `EffectContext::set_instance`) rather than once for
    /// the whole actor: 18 of the 26 filters in the design data are either a
    /// bare effect-record reference or `GetEffect() == <record>`, and both
    /// need an entry to answer for -- asked with none, a record reference
    /// throws ("A record reference is not a value"), `number_of` catches
    /// it, `passes` refuses, and nothing was ever removed
    /// (docs/open-defects.md, "`remove_after_hit`'s filter asked no entry").
    ///
    /// A `take_off` entry stays in `view->effects`, doomed but not gone,
    /// until the next `expire` pass reaps it (`EffectHolder::hold`'s
    /// `same`/`counts` and `react` already skip such an entry). This loop
    /// has to as well: a record removed and re-applied earlier in the same
    /// drain leaves its doomed entry sitting before the fresh one `hold`
    /// added beside it, and a `max_removed`-limited removal that counted
    /// the doomed entry again would use up its budget and `break` before it
    /// ever reached the live one (found in review, 2026-09-25;
    /// docs/open-defects.md).
    void remove_after_hit(const aoc::abilities::EffectHit& fired, uint64_t actor, Clock::time_point now,
                          const aoc::world::EffectUse* use);

    /// `stacks` of an entry taken off and the entry left standing with the
    /// rest -- `max_removed` counts stacks (`remove_after_hit`; bug #14) --
    /// or the whole entry through `take_off` when that is all it holds.
    /// What the stacks held comes back (`world::restack`), the entry is
    /// shown with its new count on its own clock, and its `remove` list
    /// fires for them, its `end` only with the last
    /// (protocol notes). False for an entry no longer
    /// standing. `reason` picks the list as `take_off`'s does.
    bool take_stacks(uint64_t actor, const aoc::world::StatusEffect& held, int stacks, Clock::time_point now,
                     aoc::world::RemovalReason reason = aoc::world::RemovalReason::Removed);

    /// Each hit this one fires back on its own actor, with the area its link
    /// names (a Music's `Bard_Music_Help`; `abilities::fires_back_on_self`).
    /// The hits `fired` recurses into that `keep(fired, next, targeting)` accepts.
    std::vector<std::pair<const aoc::abilities::EffectHit*, std::string>> walk_recursion(
        const aoc::abilities::EffectHit& fired,
        const std::function<bool(const aoc::abilities::EffectHit&, const aoc::abilities::EffectHit&,
                                 const std::string&)>& keep) const;
    std::vector<std::pair<const aoc::abilities::EffectHit*, std::string>> self_recursions(
        const aoc::abilities::EffectHit& fired) const;

    /// One of an effect's hits going off: its damage out under its own
    /// records, its other stats moved, and the hits it recurses into that
    /// need no world to find -- a Self hit's back on its actor
    /// (`self_recursions`), an enemy hit's onto the actor it struck or back
    /// on the effect's instigator (`abilities::recurses_on_struck`,
    /// `recurses_onto_instigator`).
    std::vector<EffectDamage> fire(const std::string& hit_name, uint64_t actor,
                                   Clock::time_point now, const std::string& owner_key,
                                   uint64_t from_ability, Chain& chain);

    /// What an Amplified Explosion's hit spends of its caster: every
    /// Amplification stack (`Mage_Amplification_FullRemove`), landed on the
    /// caster whether the explosion killed or not (`apply_hit`, `land`).
    void spend_amplification(const std::string& owner_key, const std::string& hit_name,
                             Clock::time_point now, uint64_t from_ability, Chain& chain);

    /// A reaction's Self hit that recurses into a friendly hit launching a
    /// projectile: that projectile's own hits land on the caster and on
    /// whoever else `targeting` holds (`IEffectSink::also_reached`), under the
    /// launch's own `max_targets`. What the landings recurse into on the
    /// caster (`self_recursions`) runs after them all, on the caster, whoever
    /// took the landing. The melody finishers of `Bard_ResonantWeapon`:
    /// `_End_Pensive_RecurseAoE` -> `_AoE` -> `_Projectile`, the Mana and the
    /// `_Cost3` that spends Resonance. Nothing read the launch, so Pensive,
    /// Cheerful and Epic finishers gave nothing and spent nothing (#495).
    /// The sink orders the complete list by the area's Sorting before the cap,
    /// using each recipient's actual state, position and applicable-target context.
    void launch_to_friends(const std::string& owner_key, const aoc::abilities::EffectHit& launch,
                           const std::string& targeting, uint64_t self, Clock::time_point now,
                           uint64_t from_ability, const std::optional<aoc::world::CharacterSnapshot>& caster,
                           const Chain& chain);

    /// A chain of its own for one landing of a hit that lands more than once:
    /// the same record again is what one chain refuses (`Chain::enter`), and
    /// it nests no deeper than the first.
    static Chain chain_for_landing(const Chain& chain) {
        Chain landing;
        landing.use = chain.use;
        landing.event = chain.event;
        landing.reaction = chain.reaction;
        landing.depth = chain.depth;
        return landing;
    }

    /// A reaction's hit that landed on `from` and recurses into an area
    /// around it: each link's candidates (`IEffectSink::creatures_around`,
    /// nearest first) landed under the fired record's own caps
    /// (`abilities::land_capped`), each landing leaving in turn from where
    /// it struck. `tallies` counts per fired record for the whole bounce,
    /// the first struck actor already in it (`react`).
    void bounce_from(const std::string& owner_key, const aoc::abilities::EffectHit& hit, uint64_t from,
                     Clock::time_point now, uint64_t from_ability,
                     const std::optional<aoc::world::CharacterSnapshot>& caster, const Chain& chain,
                     std::map<uint64_t, aoc::abilities::HitTally>& tallies, int hops);

    /// What an entry that came off was holding down, given back -- each
    /// modifier through the stat-level `give_back`, lowerings first, so a
    /// multiplied one is left alone and a raise something has spent is
    /// not taken back twice (fix/multiplied-stat-mods).
    void give_back(uint64_t actor, const aoc::world::StatusEffect& effect);
    /// The EffectsAppliedToSelf of the hits an effect's own list fired, put on the effect's instigator: a removal's
    /// list (`fire_removed`) and an expiry's (`expire`).
    void list_self_effects(const std::vector<std::string>& hits, uint64_t actor, const aoc::world::NpcEffect& effect,
                           Clock::time_point now);

public:
    /// A record's `EEffectStackingType` as the rule the holder applies. The
    /// game spells one of them `STACK_StackSeperate`. A record that names
    /// none is `OverrideAlways`, which is what this server did with every
    /// record before the rest were read.
    static aoc::world::StackRule rule_of(const std::string& text);
    /// `EEffectStackDurationType` likewise. None named is `AlwaysRefresh`,
    /// the rule 2667 of the 2785 records carry.
    static aoc::world::StackRefresh refresh_of(const std::string& text);
    /// The order a record is put on its bearer by directly, `stacks` at once -- a tree's AoCSTT_ApplyEffect NumStacks,
    /// a blueprint's OnSpawnAbilityEffects StackCount: the record's own rule, refresh and limit, so a StackInPlace record
    /// lands its stacks on one entry held to its global limit (Skla'Risha's 9 carapace stacks).
    static aoc::world::StackOrder placed_stacks(const aoc::abilities::EffectRecord& record, int stacks);

    /// `RemovalReason` (world/status_effects.h) to the one list of the
    /// record's own hits it names -- the single reading `expire`,
    /// `take_off` and `put_on` all share, off the reason `EffectHolder::
    /// hold` stamps an entry it evicts with and `take_off` stamps a
    /// general-purpose removal with (protocol notes):
    /// `Expired` -> `expire`, `Removed` -> `remove`, `Consumed` ->
    /// `consume`, `NoApplyHits` -> no list at all, hence null rather than a
    /// pointer to one that is always empty. `Consumed` is retail's own
    /// reason for an effect cost, a resource an ability prices in another
    /// effect's own stacks (protocol-ref); it reaches here from `consume`,
    /// which pays one (`GameServer::pay_for_use`).
    static const std::vector<std::string>* reason_hits(const aoc::abilities::EffectRecord& record,
                                                        aoc::world::RemovalReason reason);

    /// An entry's whole length, from its StartTime; zero for none.
    static double length_of(const aoc::world::StatusEffect& entry);

private:
    /// Every `term_id` row of the caster's and the struck's standing hit mods whose trigger and filter hold for
    /// `hit` landing on `target`, evaluated; `hit_mod_critical_chance` and `hit_mod_damage_mult` merge them as their term does.
    std::vector<double> hit_mod_rows(uint64_t term_id, const aoc::abilities::EffectHit& hit, uint64_t target,
                                     const aoc::world::EffectUse& use, Clock::time_point now,
                                     uint64_t source_ability, uint64_t source_type = 0) const;

    /// The record's stacking block (its group's, when it has one), with its
    /// two expressions evaluated against the target as it stands now.
    ///
    /// A passive the skill tree grants is not stacked by its record's rule:
    /// it is one entry for as long as the skill is held (`put_on` hands a
    /// second grant the entry that stands), and an infinite one.
    aoc::world::StackOrder stack_order(const aoc::abilities::EffectRecord& record, int count,
                                       uint64_t actor, Clock::time_point now, const Chain& chain,
                                       bool granted) const;

    /// The effect record a modify-effect's target names:
    /// `GetEffectRecordByName("Status_Conflagrating")`, or the `$#type:id$`
    /// reference the design data writes for the same thing.
    const aoc::abilities::EffectRecord* target_of(const std::string& target) const;

    /// A modify-effect record, applied to what stands on the actor: what the
    /// client's own protocol-ref does with one.
    ///
    ///   DeltaStacks    the record's count (the sum of its entries' stacks)
    ///                  moved by the delta; at nothing or less every entry
    ///                  of it comes off.
    ///   DeltaSeconds   evaluated once per entry, with that entry as the one
    ///                  in question, and added to what it has left; the
    ///                  clock restarts from now with that as its length --
    ///                  not capped by ExtendedMaximum -- and an entry left
    ///                  with nothing comes off.
    ///
    /// `Mage_ThermalEquilibrium` is the one a Mage meets: when a Mage with
    /// the passive freezes a target that is Conflagrating, each
    /// Conflagrating entry's delta is its own elapsed time, which puts it
    /// back to its full four seconds.
    void modify(const std::string& name, uint64_t actor, Clock::time_point now, Chain& chain);

    /// A landed hit's `ModifyCooldownsIds` on the cooldowns of the actor it
    /// landed on (`IEffectSink::cooldown_modified`): each record's targets
    /// read without a use (`ModifyCooldown::target_of`, the ability catalog
    /// for a name, by FName: ignoring case), its `DeltaSeconds` evaluated
    /// against that actor with the chain's use and `GetInitialAbilityCooldown`
    /// answered for them (`IEffectSink::initial_cooldown`). What
    /// `cooldown_change_unread` refuses, a target only a use could name, and
    /// a delta that is not a reduction are said once a record and not
    /// applied. `Summoner_Hex_Reset` (Hex's detonation, over `Default_Self`
    /// onto the caster) and `Summoner_Hex_KillReset` (the mark's Lethal
    /// reaction, on its Instigator) take Hex's whole cooldown back this way
    /// (R3-5). `react` lands an Instigator target on the event's instigator
    /// -- whoever struck the blow -- not on the effect's, so only the
    /// Summoner's own killing blow or tick resets their Hex
    /// (docs/open-defects.md, "Hex's cooldown never came back early").
    void modify_cooldowns(const aoc::abilities::EffectHit& fired, uint64_t actor, Clock::time_point now,
                          const Chain& chain);

    /// An expression evaluated with one standing entry as the effect in
    /// question: `GetEffectElapsedTime` and `GetEffectRemainingDuration` of
    /// that entry's record answer for that entry.
    std::optional<double> number_for(const std::string& source, uint64_t actor, Clock::time_point now,
                                     const std::string& what, const aoc::world::EffectUse* use,
                                     const aoc::world::StatusEffect& entry) const;

    const aoc::abilities::EffectRecordCatalog& records_;
    const aoc::abilities::SkillTreeCatalog& skills_;
    aoc::world::IEffectWorld& world_;
    IEffectSink& sink_;
    mutable aoc::combat::HealingCriticalRoller healing_critical_rolls_;
    const aoc::abilities::AbilityCatalog* abilities_ = nullptr;
    // The moment `Now()` counts from in every expression this engine
    // evaluates (`EffectContext::set_clock_epoch`): its own start.
    const Clock::time_point started_ = aoc::world::EffectClock::now();
    const aoc::stats::StatDesignData* design_ = nullptr;
    const aoc::abilities::ReactionCatalog* reactions_ = nullptr;
    const aoc::abilities::AbilityHitCatalog* projectile_hits_ = nullptr;
    const aoc::abilities::CrowdControlRecordCatalog* controls_ = nullptr;
    // Who may do what to whom, and what every caster carries: for the three
    // expression functions that ask (`set_relationships`).
    const aoc::world::RelationshipCatalog* relationships_ = nullptr;
    std::optional<std::vector<uint64_t>> player_alignments_;
    // Effect ids `apply_self_effects` leaves to another applier
    // (`set_combo_flags`).
    std::vector<uint64_t> combo_flags_;
    // Whether `visit_hit_removals` keeps a dispel off what no cleanse may
    // touch (`set_dispel_guard`).
    bool dispel_guard_ = true;
    // Synchronous reactions stay at one level. Actual restorations and
    // authored reaction damage are queued below and drained in
    // bounded rounds after that event ends, so they can generate power.
    // The records guard themselves
    // (`GetRecordTypeId(GetHitSourceRecord(...)) != GetReactionTypeId()`),
    // but a guard the data forgot must not be a loop.
    bool reacting_ = false;
    mutable std::mt19937 dice_{static_cast<uint32_t>(aoc::util::random_seed64())};
    /// One uniform roll in [0, 1], or the override a test set.
    double roll_uniform() const {
        if (roll_override_) return *roll_override_;
        return std::uniform_real_distribution<double>(0.0, 1.0)(dice_);
    }
    std::optional<double> roll_override_;
    uint64_t reacting_record_ = 0;
    const AppliedHitObserver* applied_hit_observer_ = nullptr;
    struct PendingHitEvent {
        enum class Kind { OwnerHits, ApplyingHit, SettledHit };
        std::string owner_key;
        uint64_t owner = 0;
        std::vector<uint64_t> targets;
        aoc::world::ReactionEvent event;
        Kind kind = Kind::OwnerHits;
        bool defer_tank_courage = false;
        HitReactionPhase phase = HitReactionPhase::Both;
    };
    std::vector<PendingHitEvent> pending_hit_events_;
    bool draining_hit_events_ = false;
    // Effects the depth guard has stopped, said once each (`put_on`).
    std::set<std::string> depth_refused_;
    // `RequirementsFirst`: every application requirement of a hit is asked
    // before any of its effects goes on (`apply_hit`).
    bool requirements_first_ = false;
    // `EndlessLanding`: what `put_on` puts on has no end.
    bool endless_landing_ = false;
    bool native_burning_values_ = false;
    // A creature's effects kept off what it strikes for having no end, said
    // once each (`put_on`; round 2, stage 2.6).
    std::set<std::string> endless_creature_effects_;
    // Modify-cooldown records not applied, said once each (`modify_cooldowns`).
    std::set<std::string> cooldowns_unread_;
    // Active grouped effects limited per instigator across actors (e.g. Mage_EnchantWeapon).
    std::map<std::pair<std::string, std::string>, std::vector<uint64_t>> instigator_grouped_effects_;

    enum class Bound { OwnerHits, OwnerIsHit, AbilityConsume, OwnerDies };
    enum class OwnerHitScope { All, PerTarget, GroupedOwner };
    static bool bound(const aoc::abilities::ReactionEvents& events, Bound to);

    /// A reaction hit's own Health magnitude, dealt through the same
    /// coefficient gate an ability's own damage already goes through
    /// (`damage_coefficient`, `heal_coefficient`), not through the
    /// magnitude's raw first term the way `fire`'s own Health damage still
    /// is (its heal no longer is: `restore_heal`, bug #15). `apply_hit`'s
    /// `move_stats` skips Health on purpose -- most of its
    /// callers land a hit's Health through the ability that landed it, and a
    /// reaction hit lands through no ability at all, so `react()` deals it
    /// here instead. Reading the raw term the way `fire` does was tried
    /// first and was wrong: most of the reaction hits reaching this loop for
    /// the first time bind their number to `BaseAdd`/`BVAdd`, the term
    /// `DamageMod`/`HealingMod` add outside the caster's power rather than
    /// multiply it by, and a flat 400-ish heal read as 400 times
    /// `HealingPower` came out a full heal (`Rogue_DeathsMark_Lethal_Heal`,
    /// found in review, 2026-09-24). Both gates refuse those, the way
    /// `damage_coefficient` already refused `Status_BurningStatTick_DealDmg`'s
    /// own `BaseAdd`-bound burn -- so a magnitude that only ever had "no
    /// landing path" (docs/open-defects.md) keeps having none, rather than
    /// gaining a wrong one.
    ///
    /// `caster` is the same `CharacterSnapshot` `react()` already resolved
    /// for `use` (`sink_.caster(owner_key)`); without one, neither gate
    /// reads anything, the way an ability's own damage does not either.
    std::vector<EffectDamage> deal_health(const std::string& hit_name, uint64_t actor, Clock::time_point now,
                                          const std::optional<aoc::world::CharacterSnapshot>& caster,
                                          const aoc::world::EffectUse* use, const std::string& owner_key,
                                          uint64_t from_ability,
                                          const aoc::world::ReactionEvent* event = nullptr,
                                          const aoc::world::ReactionEvent* current_hit = nullptr,
                                          const EffectHitSource* confirmation_source = nullptr);

    /// A Health magnitude's number when it is a plain number of health: it
    /// names neither `DamageMod` nor `HealingMod` (`Ranger_Thorns_Damage`'s
    /// `-(level / 3)`, `Test_ThornsReaction`'s `-10`), or it names one with
    /// `Base`/`BV` bound explicitly to 0 so that only `BaseAdd`/`BVAdd`
    /// carries the number (`Passive_Stat_Thorns_Dmg`,
    /// `Rogue_Sap_Drain_Tick_Heal`; the term says "rn base value defaults to
    /// 1 ... so need to set to 0"). The formula's other factors (GlobalMod,
    /// DamageMult, Dampening ...) end in native code and are not applied
    /// here; a heal's own multipliers are, by `restore_heal`.
    /// Negative is damage for a plain number; a BaseAdd one is positive.
    /// None when the magnitude is neither shape.
    std::optional<double> flat_health(const aoc::abilities::EffectMagnitude& magnitude, uint64_t actor,
                                      Clock::time_point now, const aoc::world::EffectUse* use,
                                      const aoc::world::ReactionEvent* event) const;

    /// A heal magnitude of `fired` restored on `actor`, said and told: its
    /// `HealingMod` coefficient (`heal_coefficient`, read by the caller from
    /// whichever use it has) scaled by the caster's power and multipliers
    /// (`scaled_amount`), or, where the magnitude has no such coefficient,
    /// the plain number of health `flat_health` reads -- a salve's
    /// `BVAdd`, Soothing Shadows' share of the rogue's MaxHealth -- times
    /// HealingMod's multipliers alone (`heal_multiplied`). The one
    /// way both a reaction's hit (`deal_health`) and an effect's own hit
    /// (`fire`) heal a player's target.
    aoc::combat::HealingCritical native_hit_critical(const aoc::abilities::EffectHit& hit, uint64_t target,
                            const aoc::world::EffectUse& use, Clock::time_point now,
                            std::optional<uint16_t> random_word, bool healing,
                            uint64_t source_record = 0, uint64_t source_type = 0) const;

    void restore_heal(const aoc::abilities::EffectHit& fired, const aoc::abilities::EffectMagnitude& magnitude,
                      std::optional<double> coefficient, uint64_t actor, Clock::time_point now,
                      const aoc::world::EffectUse* use, const std::string& owner_key, uint64_t from_ability,
                      const aoc::world::ReactionEvent* event, uint64_t source_effect = 0,
                      const EffectHitSource* confirmation_source = nullptr,
                      aoc::combat::HealingCritical critical = {});
    /// A plain number of health restored on `actor`, said and told.
    void restore_flat(const aoc::abilities::EffectHit& fired, const aoc::abilities::EffectMagnitude& magnitude,
                      double amount, uint64_t actor, const std::string& owner_key, uint64_t from_ability,
                      uint64_t source_effect = 0, const EffectHitSource* confirmation_source = nullptr,
                      uint8_t heal_flags = 0, std::optional<bool> pvp_force = {});
    void notify_heal(const aoc::abilities::EffectHit& fired, uint64_t actor, const std::string& owner_key,
                     uint64_t from_ability, float requested, float restored, uint64_t source_effect = 0,
                     uint8_t heal_flags = 0, std::optional<bool> pvp_force = {});
    void drain_hit_events();

    bool owner_once_hit(const aoc::abilities::ReactionHit& delivered);
    std::unordered_map<uint64_t, bool> owner_once_hits_;   // by hit record id, `owner_once_hit`'s answers
    /// Every reaction of every effect standing on the owner that is bound
    /// to the event and whose trigger passes, fired where its record says.
    void react(const std::string& owner_key, uint64_t owner, const aoc::world::ReactionEvent& event,
               const std::vector<uint64_t>& targets, uint64_t instigator, Bound to,
               const std::vector<aoc::abilities::Reaction>* applying = nullptr,
               OwnerHitScope scope = OwnerHitScope::All,
               const std::vector<aoc::abilities::Reaction>* hit_reactions = nullptr);
};

}  // namespace aoc::net
