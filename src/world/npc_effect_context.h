#pragma once
// Evaluating an effect's own expressions against a combatant (docs/abilities.md).
//
// The design data never gives an effect a number. It gives an expression, and
// the burn Magma Field applies is the clearest case there is:
//
//     Status_BurningStatTick_DealDmg   burn / Max(burnd, 1.0)
//     Status_BurningStatTick_ReduceDur - burn / Max(burnd, 1.0)
//     Status_BurningStat_DefaultDur    Max(8.0 - dur, 4.0)
//
// where `burn` and `burnd` are `GetStat(GetTarget(), ...)` of the target's own
// `Status_Burning` and `Status_BurningDur`. So the amount a burn deals is not
// a constant anywhere in the game's files; it is whatever the target is
// carrying at the moment it is asked, and it can only be read by evaluating.
//
// `stats::StatSheet` does this for a character, out of a full sheet a
// combatant does not have. This is the same language against the handful of
// stats an effect has put on an NPC.
//
// WHAT IT REFUSES
// ---------------
// Every function it does not know throws, and the caller drops that magnitude
// and says so in the log. That is the whole design: a context that answered
// an unknown call with zero would turn "this server cannot evaluate that yet"
// into "the game says nothing happens", which is the failure this repository
// has already made twice with damage records.
#include "abilities/ability_hit_catalog.h"
#include "abilities/cast_progress.h"
#include "abilities/reaction_catalog.h"
#include "stats/stat_design_data.h"
#include "stats/stat_expression.h"
#include "world/npc_combat.h"
#include "world/relationships.h"

#include <array>
#include <string_view>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::combat { struct NativeHitEvent; }
namespace aoc::abilities {
struct EffectRecord;
class EffectRecordCatalog;
class CrowdControlRecordCatalog;
}

namespace aoc::world {

class StatDeltaHistory;

/// What a player has selected, as an activation requirement asks about it:
/// what the caster may do to it (`IsApplicableTarget`), where it stands, in
/// cm (`GetDistanceBetween`), and what is on it and how hurt it is
/// (`GetEffectCount`, `GetStat`). The view is a creature's `view_of`, which
/// reads its stats through the creature itself, so a selection is used before
/// the creature can go -- the way the effect world's views are.
struct Selection {
    HitCandidate candidate;
    std::array<double, 3> at{};
    EffectTargetView view;
};

/// What the use that put an effect on knows and a combatant does not: the
/// caster's stats and purchases, how far the use was charged, and whether the
/// combatant in question is the actor the hit spread from.
///
/// An effect's expressions ask all four. Frostbolt's chill lasts
/// `6 * EvalFormula(DisableDurationMod)`, and that formula's terms read the
/// *instigator's* `DisableDuration` and the target's `DisableReduction`;
/// Lightning Strike's Shocked stacks read `GetSkillPurchased(GetInstigator(),
/// ...)` and `GetAbilityProgressRatio()`; its spread's requirement reads
/// `GetSource() != GetTarget()`. Without this a chill lasted 0.00 s and the
/// stacks could not be evaluated at all -- "no combatant answer for
/// GetSkillPurchased" on every strike.
/// `GetAbilityProgressRatio("SongGroup")` after `seconds` of a Bard Music
/// playing, 0..1. `Bard_Music_Duration` is `Max(23 *
/// GetAbilityProgressRatio("SongGroup") + 1, 2.5)` with Counterpoint bought
/// (design/stat-equations.json). Crescendo's magnitudes `Lerp(mod, mod * 1.5,
/// ...)` read the same group. Answering it as a full charge put every Music
/// buff at 24 s on its first tick (Bard rounds 9 and 10).
///
/// Every Music montage (`ABLT_Bard_Music_{Relaxed,Lively,Intense}_{Flute,
/// Fiddle,Drum}`, read with `design generator`) carries two
/// `AoCAnimNotifyState_Progress` windows. The first, 0.01 s for 1.99 s, is the
/// cast bar. The second starts at **2.0 s**, and its `AoCProgressEnd` falls at
/// **21.99 s**. So the playing progress fills over 19.99 s and then stays
/// full. Counted from the press, where the Music's self effect goes on.
inline float song_group_ratio(double seconds_playing) {
    constexpr double kStart = 2.0, kEnd = 21.99;
    return static_cast<float>(std::clamp((seconds_playing - kStart) / (kEnd - kStart), 0.0, 1.0));
}

struct EffectUse {
    const StatDeltaHistory* caster_health_history = nullptr;
    // The current exact slot15/17 item's GameplayTags. Unread is not an
    // empty hand. These never become HitHasTag/ReactionEvent tags.
    std::optional<std::vector<std::string>> caster_item_tags;
    // Set for an authored WeaponCombo use (`reviewed_item_hit`): its damage
    // reads the current weapon's GameplayTags (DamageContextMode::ItemAware).
    bool reviewed_item_hit = false;
    /// The caster's sheet value for a stat, by the stat's record id.
    std::function<std::optional<float>(uint64_t)> caster_stat;
    /// Only for providers whose live view holds additive moves rather than a full sheet.
    /// The folded sheet excluding captured additive held moves lets self aliases add current moves exactly once.
    std::function<std::optional<float>(uint64_t)> caster_base_stat;
    /// Whether the caster bought a skill in one skill tree: any rank of it,
    /// or that rank itself when the reference names a rank, by the tree's
    /// and the skill's record ids. The tree decides. Retail's
    /// `GetSkillPurchased(actor, tree, skill)` looks only among the ranks
    /// bought in that tree (docs/abilities.md, "A finisher passive answers
    /// the Deadly Finisher, from its own weapon's tree"). One skill sits in
    /// several trees: `Weapon_Finisher_Bleed` sits in eight weapon trees
    /// under the same rank id (design/skill-trees.json). Tree 0 is no tree,
    /// and nothing is bought in it.
    std::function<bool(uint64_t tree, uint64_t skill)> skill_purchased;
    /// Purchases of the expression's actual target, separately from its instigator's purchases.
    std::function<std::optional<bool>(uint64_t tree, uint64_t skill)> target_skill_purchased;
    /// Purchases of the donor named by `GetEffectInstigator()`, even when
    /// another character owns the reacting effect (Bless Weapon Righteous,
    /// design/effect-reactions.json:1248). Unknown/offline donors are absent.
    std::function<std::optional<bool>(const std::string&, uint64_t tree, uint64_t skill)> skill_purchased_for;
    /// `GetCurrentWeaponSkilltree(GetInstigator())`: the tree of the weapon
    /// skill line the caster's client was last told
    /// (`CharacterSnapshot::weapon_skill_tree`), 0 while none. Retail reads
    /// the player's replicated `WeaponSkillLineId` and returns that
    /// record's `SkillTreeId` (the same section of docs/abilities.md).
    /// Nothing when whoever built the use does not know it, and then the
    /// question is refused.
    std::optional<uint64_t> caster_weapon_tree;
    /// `GetAbilityProgressRatio()`: how far the use was charged, 0..1.
    float charge = 1.0f;
    /// When the progress `GetAbilityProgressRatio("SongGroup")` reads began:
    /// the Bard Music's own self effect going on (`song_group_ratio`, below).
    std::optional<std::chrono::steady_clock::time_point> progress_since;
    /// `GetProgressDuration("DefaultGroup")` and
    /// `GetAbilityProgressRatio("DefaultGroup")`: the cast the caster is in
    /// the middle of, on the wall clock -- {0, 0} when none runs
    /// (abilities/cast_progress.h). Only `Cleric_DivineInfusion` asks, for its
    /// requirement (a cast must be running) and its price (20 Divine Power a
    /// second left). Set where a player's use is gated and priced
    /// (`GameServer::fill_history`); unset, the ratio stays the charge, as
    /// before, and the duration is refused.
    std::optional<aoc::abilities::CastProgress> cast_progress;
    /// `GetCharacterLevel(GetInstigator())`: the caster's level.
    int caster_level = 0;
    /// `GetPrimaryArchetype(GetSource())`: the caster's ECharacterClass enum when known.
    std::optional<int> caster_archetype;
    /// `GetTickCount()`: 1-based tick index on a ticking effect or lingering zone.
    std::optional<int> tick_count;
    /// Whether the combatant is the actor the hit spread from -- the source
    /// of a recursive hit is the actor the previous hit struck.
    bool target_is_source = false;
    /// The actor a recursive hit spread from, when it is neither the combatant
    /// nor the instigator: a `Default_Self` gate lands on the caster, and its
    /// `GetSource()` is the enemy its parent struck. `Ranger_Barrage_CDR` asks
    /// `GetEffectCount(GetSource(), Status_Bleeding)` of the arrow's target
    /// (design/effect-records.json, modify_cooldowns); read off the caster
    /// instead, nobody was ever bleeding and no arrow took time off (#1765).
    /// Read by the effect counts of `GetSource()` only (`effects_of`).
    std::optional<EffectTargetView> source_view;
    // Actual actor identity is independent of recursive-hit physical source.
    std::optional<bool> target_is_instigator;
    /// Whether the combatant is the instigator's offensive active target, what
    /// `GetActiveTarget(GetInstigator(), ETargetingIntention::Harm)` names.
    /// `Summoner_Pet_Hunter_Eviscerate_AOE` asks it to spare the mob the pet
    /// struck first (design/effect-records.json). Set only where a pet's hit
    /// lands (`GameServer::land_pet_hit`, from the mob the press was aimed
    /// at); unset, the question is refused as before.
    std::optional<bool> target_is_harm_target;
    /// `IsMoving` and `IsInCombat` of the caster, when whoever built the use
    /// knows them; nothing otherwise, and then both still refuse.
    ///
    /// `General_Sprint`'s cost asks both every tick it is held: `Enabled` is
    /// `IsMoving(GetOwner())` and the `Value` is 1.25, or 2.5 when
    /// `IsInCombat(GetSource())` (design/ability-definitions.json:17752).
    /// Nothing else in a use can answer them -- the stat sheet says 0 for
    /// `IsMoving` whatever the character is doing (stats/stat_sheet.h) -- so
    /// only the drain sets them, from the moves the client sends and the
    /// creatures' hate maps (`GameServer::drain_held_costs`). A use built
    /// anywhere else leaves them empty, and an expression that asks is
    /// refused as it always was.
    std::optional<bool> caster_moving;
    std::optional<bool> caster_in_combat;
    /// `Ranger_Dash`'s own questions about its caster (`AbilityHistory`,
    /// abilities/ability_history.h), set by `may_use` the way the two above
    /// are: the seconds since the caster's last projectile launch (infinity
    /// when they have not fired), and the ability record they used last and
    /// are using now (0 for none). Absent, the question is refused.
    std::optional<double> caster_seconds_since_projectile_fire;
    std::optional<uint64_t> caster_last_ability;
    std::optional<uint64_t> caster_using_ability;
    /// `HasAlignment(GetInstigator(), ...)`: the caster's alignments, which
    /// for a character are `PlayerPawn_C`'s starting set. Nothing when they
    /// are not known, and then the question is refused.
    std::optional<std::vector<uint64_t>> caster_alignments;
    /// `GetEffectCount(GetInstigator(), ...)` and its by-tag and
    /// by-record-and-instigator kin: what the caster carries, not what the
    /// combatant this context stands on does. `Rogue_Stab`'s
    /// `Status_Exposed` asks `GetEffectCount(GetInstigator(),
    /// Rogue_Advantage) > 0` of a hit landing on the struck creature, and
    /// without this it read what the creature carried -- always nothing --
    /// rather than what the rogue does (round 3, three-way review); a
    /// magnitude asks the same through `EffectEngine::damage_coefficient`,
    /// as `Bard_Harmony_Lullaby`'s own `GetSkillPurchased(GetInstigator(),
    /// ...) && GetEffectCount(GetInstigator(), ...)` does. Set by
    /// `EffectEngine::use_of` from the caster's own snapshot, which
    /// `damage_coefficient` builds its use through; nothing when a use was
    /// built some other way, and then `GetInstigator()`'s count falls back to the
    /// combatant's own, as it always did.
    const std::vector<StatusEffect>* caster_effects = nullptr;
    /// What `GetEffectCount(GetInstigator(), ...)` also has to count, beside
    /// `caster_effects`: the `effect_id` of every live per-press
    /// `ActiveEffect` the caster carries -- an ability's own self effect
    /// (`Character::apply_effect_request`, `game_server.h` ~5275), which
    /// never reaches `status_effects` and so `caster_effects` never carries
    /// it. `ActiveEffect` has no tags, so this cannot make
    /// `GetEffectCountByTag` see them too -- stated, not fixed here. Set by
    /// `EffectEngine::use_of` from the caster's own snapshot
    /// (`CharacterSnapshot::press_effect_ids`), same as `caster_effects`.
    /// The live defect: `Rogue_DeathsMark`'s activation requirement
    /// `GetEffectCount(GetInstigator(), Rogue_Stealth) > 0` was refused with
    /// Stealth up, because Stealth is put on this way (round 9, 2026-09-25).
    const std::vector<uint64_t>* caster_press_effects = nullptr;
    /// An activation requirement's `GetTarget()`: what the ability is aimed
    /// at -- the caster's selection -- and not the caster, whom a requirement
    /// names `GetInstigator()`. `Rogue_Kick`'s is
    /// `GetEffectCount(GetInstigator(), Rogue_Advantage) > 0 ||
    /// IsApplicableTarget(GetTarget(), EAffectedTarget::TARGET_Enemy)`.
    /// Set only where a use begins (`GameServer::may_use`), and there
    /// `selection` is empty when nothing is selected. `IsApplicableTarget`,
    /// `GetDistanceBetween`, `GetEffectCount`, `GetEffectCountByTag`,
    /// `GetStat`, `IsDead` and `MayHarm` are the questions answered about the
    /// selection; `GetTargetsDominantAlignment`, which
    /// `Test_CrowdControl_NonCombatants` asks of it, is still refused because
    /// it answers a record and the evaluator has no record value
    /// (docs/abilities.md, "What is on the target"; docs/open-defects.md).
    bool activation = false;
    std::optional<Selection> selection;
    /// Where the caster stands, in cm, when the server knows: the other end
    /// of an activation requirement's `GetDistanceBetween`, and of
    /// `GetAngleBetween` when the caster is its second argument
    /// (`Tank_Tomahawk->Tripped`'s own `GetAngleBetween(GetTarget(),
    /// GetInstigator())` reads it there).
    std::optional<std::array<double, 3>> caster_at;
    /// Where the struck actor stands and which way it faces: `GetTarget()`
    /// outside an activation requirement is the combatant this context
    /// stands on, and `Tank_Tomahawk->Tripped`'s own requirement asks
    /// `GetAngleBetween(GetTarget(), GetInstigator()) > 90.0 && ... < 270.0`
    /// of it (design/effect-records.json, the hit `0x5429e46250980000`,
    /// added there by `design generator`). Set by
    /// `GameServer::land_carried_hits`, `land_effects` (through
    /// `EffectEngine::Placement`) and `recursion_allows` from the roster and
    /// `GameServer::npc_facing`; nothing for a use built any other way, and
    /// then the question is refused. Nothing tracks the caster's own facing:
    /// no carried hit ever asks `GetAngleBetween` with the caster first
    /// (every requirement that does is a creature's own hit, landed outside
    /// `land_carried_hits`/`land_on_self`, the only places that set these
    /// fields at all), so that half would be a field nothing ever writes.
    std::optional<std::array<double, 3>> target_at;
    std::optional<double> target_facing_deg;
    /// The struck actor as the caster sees it, outside an activation:
    /// what `IsApplicableTarget(GetTarget(), <mask>)` reads of a landing.
    /// `Rogue_ShadowStep_AdvantagePredicate` asks it beside the distance
    /// (design/stat-equations.json). Set by `GameServer::land_effects` and
    /// `recursion_allows` for a creature; unset, the question is refused.
    std::optional<HitCandidate> target_candidate;
    /// Effective native permissions for this exact caster/recipient pair,
    /// after suppression, flagging options, ownership and protection. A base
    /// relationship mask is insufficient. Unset, `permissions_for` answers.
    std::optional<uint8_t> caster_target_permissions;
    std::optional<uint8_t> target_caster_permissions;
    /// The actual recipient is supplied by the engine before each
    /// requirement evaluation. The callback resolves this exact actor pair.
    std::function<std::optional<uint8_t>(uint64_t target_actor, bool reverse,
                                         std::optional<bool> force_override)> permissions_for;
    // Installed CL439850 caches only this bool on projectiles/zones/effects;
    // ordinary abilities read live force. Other permission inputs stay live.
    std::optional<bool> pvp_force;
    uint64_t permission_target_actor = 0;
    // Current authoritative debt / current level XP span. Contexts without
    // a character caster keep a factor of one.
    double caster_xp_debt_dampening = 1;
    double caster_xp_debt_ratio = 0;
    /// Actual caster identity, separate from the previous recursive Source.
    bool target_is_caster = false;
    /// Whose use this is: the owner key a status effect's own `instigator`
    /// holds (world/status_effects.h) when the entry the expression is about
    /// was put on by this same use. `GetEffectInstigator()` compares the two
    /// (`EffectContext::set_instance`, `EffectEngine::apply_hit`, `land`,
    /// `react`); Summoner_Hex_1s reads it against both `GetInstigator()` and
    /// `GetCreatureOwner()` to shorten only its own refresh
    /// (design/effect-records.json), and Rogue_DeathsMark's reactions read it
    /// against `GetInstigator()` alone (design/effect-reactions.json,
    /// Rogue_DeathsMark_ApplyFinal, Rogue_DeathsMark_Lethal). Nothing for a
    /// use nobody built from an owner key -- an activation requirement's,
    /// say -- and then the question is refused rather than answered "no".
    std::optional<std::string> owner_key;
    /// Answers for `IsCombatant(GetOwner())` and `IsCorrupted(GetOwner())` on
    /// this use. Unset, the question is refused rather than answered "no".
    std::optional<bool> owner_is_combatant;
    std::optional<bool> owner_is_corrupted;
    /// A node boon's use (EffectEngine::put_on_caster with a source node): the node whose zone of influence the bearer
    /// stands in, and whether it is a citizen (or the mayor) of it. What the boons' own stat mods ask --
    /// `Node_IsPlayerCitizenOfNode(GetActorGuid(GetOwner()), Node_GetNodeFromZoi(GetCurrentZoi(...)))`, the Factory's
    /// 0.05 / 150 mining speed for a citizen against 0.02 / 100 (design/effect-records.json
    /// Node_Factory_Default_Character_MiningSpeed) -- and nothing else answers: 0 and nullopt refuse them, as before.
    int64_t zoi_node = 0;
    std::optional<bool> zoi_citizen;
    /// `GetAbilityHitCount(<actor>, <hit record>)`: how many times that hit
    /// has landed in this use. Two sources, asked in this order:
    ///
    /// `landed_hits`, the hits the effect engine's chain has landed so far,
    /// the one landing now included (`EffectEngine::Chain::landed`). The
    /// Mage's amplifications read it: `Mage_Amplification_*_StackRemove`
    /// asks `GetAbilityHitCount(GetOwner(), <ElementalEquilibrium_Hit>) == 0`
    /// so that one element's application takes the others off, but
    /// Elemental Equilibrium's own hit, which puts all four on, does not;
    /// `Mage_Amplification_Apply_Fire` puts its damage buff on under the
    /// same question. Answered 0 for every use (playtest), Elemental
    /// Equilibrium stripped three of its own four elements; refused
    /// (develop), a single element stripped nothing and Apply_Fire's buff
    /// never went on.
    ///
    /// `hit_count`, a count the caller keeps itself: a damage or heal
    /// coefficient reads a landing as the first
    /// (`EffectEngine::damage_coefficient` sets 0) -- Rogue_Throw's 1.0, or
    /// 1.25 with Ricochet, less 0.1 a bounce, and nothing counts its bounces
    /// yet.
    ///
    /// Neither set, the question is refused rather than answered 0.
    std::optional<int> hit_count;
    const std::vector<uint64_t>* landed_hits = nullptr;
    /// Snapshot of an admitted ability instance's per-record counts; absent when that use's history is unknown.
    std::function<std::optional<int>(uint64_t)> ability_hit_count;
    /// `GetRemainingAbilityCooldown(<ability>)`: seconds left on an ability's
    /// cooldown for the caster, by ability record id. Piercing Shot's cost
    /// while Lightning Reload stands asks it of
    /// `GetAbilityRecordByName(...)`'s handle (`ability_handle`). Unset
    /// where nobody filled it in, and then the question is refused.
    /// `Ranger_Dash`'s own questions (`Now()`, `GetLastProjectileFireTime`,
    /// `GetLastAbility`, `GetUsingAbility`) are answered from
    /// `caster_seconds_since_projectile_fire`, `caster_last_ability` and
    /// `caster_using_ability` above (develop 19d7d54e, which the merge of
    /// 2026-10-01 kept over playtest's 1254afcc of the same fix).
    std::function<float(uint64_t)> remaining_cooldown;
    /// `GetRemainingAbilityCharges(<ability>)`: the charges an ability can
    /// spend right now, by ability record id. Set only where a hit's
    /// `DeltaCharges` is read (`EffectEngine::modify_cooldowns`); unset, the
    /// question is refused.
    std::function<float(uint64_t)> remaining_charges;
    /// `GetInitialAbilityCooldown(<ability>)`: the whole cooldown an ability
    /// starts at for the one whose cooldowns a hit's `ModifyCooldownsIds`
    /// moves, by ability record id -- its cooldown expression evaluated for
    /// them, nothing for an ability with none. Hex's resets take that much
    /// off Hex's clock (`EffectEngine::modify_cooldowns`, R3-5). Set only
    /// there; unset, the question is refused.
    std::function<std::optional<float>(uint64_t)> initial_cooldown;
    /// `GetConsumedItemStat(stat)` and `GetItemInstanceStat(
    /// GetAbilityItemInstance(), stat)`: a stat of the item the use consumed
    /// -- the springroll's MagicalMitigationRating, a salve's Health -- at
    /// that item's quality (docs/crafting.md, "Consumables and reward
    /// chests"). `consumed_ability` is the ability whose item is meant: the
    /// one being landed, or the one that put the ticking effect on
    /// (`StatusEffect::source_ability`); 0 is whichever was consumed last.
    /// Nothing when the caster consumed nothing, and then the question is
    /// refused.
    uint64_t consumed_ability = 0;
    std::function<std::optional<float>(uint64_t ability, uint64_t stat)> consumed_item_stat;
    /// A creature's own use (round 2, stage 2.5; world/npc_effect_owner.h):
    /// the one putting effects on is a creature, not a character -- its own
    /// stat sheet behind `caster_stat`, its own effects behind
    /// `caster_effects`, where it stands and faces behind `caster_at` and
    /// `caster_facing_deg`. `GetNpcEliteRank(GetInstigator())` answers its
    /// rank (ChainShockBounce's Status_Shocked asks `RandDouble() <= 0.25 *
    /// GetNpcEliteRank(GetInstigator())`, which never holds at rank 0),
    /// `GetAngleBetween(GetInstigator(), GetTarget())` its facing (eight plan
    /// hits ask `< 90`: the creature has to face whom it strikes), and
    /// `GetDistanceBetween` between the two answers outside an activation
    /// too. `keep_alive` owns whatever the use's functions and pointers read.
    bool creature_caster = false;
    std::optional<int> caster_elite_rank;
    std::optional<double> caster_facing_deg;
    /// Per-actor blackboard values read by `GetBlackboardGuid`, `GetBlackboardInt`,
    /// `GetBlackboardBool`, and `GetBlackboardFloat` (e.g. Tumok's `"TreeActor"`,
    /// `"HammerfistMax"`, `"TreePlaced"`, mushroom `"StompedByCyclops"`).
    std::map<std::string, uint64_t> blackboard_guids;
    std::map<std::string, int> blackboard_ints;
    std::map<std::string, bool> blackboard_bools;
    std::map<std::string, float> blackboard_floats;
    /// Resolves a live `EffectTargetView` for an actor GUID returned by `GetBlackboardGuid`
    /// (e.g. `GetHealthPercentage(GetBlackboardGuid(GetSource(), "TreeActor")) > 0.0` on
    /// `CyclopsShaman_EnragedRegeneration`, or `GetEffectCount(GetBlackboardGuid(...))`).
    /// Returning `std::nullopt` means the actor is absent/despawned (`GetHealthPercentage` -> 0.0,
    /// `GetEffectCount` -> 0).
    std::function<std::optional<EffectTargetView>(uint64_t)> actor_view_by_guid;
    std::shared_ptr<const void> keep_alive;
};

/// An effect's expressions, evaluated against whatever the effect stands on.
///
/// The combatant is an `EffectTargetView` -- health, level, what is on it,
/// what effects have moved on it -- and a mob and a character both answer
/// one, so a burn reads the same on either. `NpcEffectContext` below is the
/// same thing handed a mob.
/// What a reaction's trigger is evaluated against: the event that fired it
/// (docs/abilities.md, "Reactions"). A hit event carries the hit record and
/// what fired it, the hit's tags, what it did to each stat (Health negative
/// for damage, positive for a heal) and how many it struck; an ability
/// event carries the ability consumed and its tags.
struct NativeHitExpressionHeader {
    std::optional<aoc::stats::RecordRef> hit_record;
    std::optional<std::string> hit_name;
    // Disengaged is unavailable; an engaged empty vector is known empty.
    std::optional<std::vector<std::string>> hit_tags;
    std::optional<aoc::stats::RecordRef> source_record;
    std::optional<std::string> source_name;
    std::optional<std::vector<std::string>> source_tags;
};

struct ReactionEvent {
    // Snapshot of the reaction owner, distinct from the fired hit's target.
    // GetStat(GetSource(), ...) must not silently read the heal recipient.
    std::optional<EffectTargetView> source_view;
    uint64_t hit_record = 0;                     // FAbilityHitId
    std::string hit_name;                        // RecordNameIs(GetHitRecord(...), ...)
    uint64_t source_record = 0, source_type = 0; // what fired the hit: an ability, an effect, a reaction
    std::vector<std::string> tags;               // the hit record's EventTags
    std::vector<std::pair<uint64_t, float>> stat_mods;
    // FStatModInst keeps Value at +0x08 and EffectiveValue at +0x0C
    // (client type layout).
    // EffectiveValue is the actual vital change after shields, overkill
    // and overhealing (docs/abilities.md, "Value and EffectiveValue part
    // ways", tank frame 5092). Empty is unknown; explicit zero is measured.
    // Never substitute the requested stat_mods value for an absent measure.
    std::vector<std::pair<uint64_t, float>> effective_stat_mods;
    // A counted cohort can lack actual Redirect result rows; never read its first scalar as the total.
    bool stat_totals_known = true;
    // GetHitTargetByIndex reads the actual struck actors, rather than the
    // effect owner whose reaction is being evaluated (Judgment lifesteal).
    std::vector<std::optional<EffectTargetView>> target_views;
    // `EHitFlag` of the struck actor (protocol/emit/hit_confirmation_codec.h's
    // kHit*: Crit 1, Lethal 2, Block 4, Miss 8, Reflect 16, Redirect 32,
    // ActiveBlock 64), for `GetHitFlags`/`HitFlagsContains`. Set where the
    // caller knows them -- a creature's blow and tick on a player, `!hurt` --
    // and Lethal there whenever what got past the shield was all the health
    // the player had, an unkillable effect holding them up or not: that is
    // the blow `Cleric_DefiantLight_Unkillable`'s reactions wait for (bug
    // #15). Unset, the two functions are refused, as they always were.
    std::optional<uint8_t> hit_flags;
    int num_targets = 1;
    // Current hit's primary selection, resolved from the actual
    // gathered recipients before any Health/effects change them.
    std::optional<bool> hit_primary;
    uint64_t ability = 0;                        // GetConsumedAbility
    std::vector<std::string> ability_tags;
    // The consumed ability's own record name (`AbilityDefinition::name`),
    // for `RecordNameContains(GetConsumedAbility(), "text")`
    // (`Reaction_Stealth_AbilityBreak`'s own `!RecordNameContains(abil,
    // "Consumable")`, design/effect-reactions.json:5368) and
    // `RecordNameIs(GetConsumedAbility(), "...")`. Set by
    // `EffectEngine::ability_consumed`'s caller
    // (`GameServer::handle_ability_trigger`); empty answers "does not
    // contain" rather than refusing.
    std::string ability_name;
    // Whether the effect's owner is the one who dealt the hit (OwnerHits)
    // rather than the one struck (OwnerIsHit): `GetOwner()` follows it.
    bool owner_is_instigator = true;
    // At OwnerIsHit, whether the one struck dealt the hit itself (a tank's
    // own rolling Delay Pain tick): `GetOwner()` then names the instigator,
    // who is the one struck, and `GetHitFlags` of that actor answers.
    bool struck_is_instigator = false;
    // The ability whose landing this hit is, where `source_record` names
    // the projectile that carried it instead (`GameServer::hit_event_of`):
    // what a reaction's own hits are put on and confirmed under
    // (`EffectEngine::react`). Zero where `source_record` is that ability
    // already, or is an effect or a reaction.
    uint64_t landing_ability = 0;
    // The source delivery's cached force flag, independently of event owner.
    std::optional<bool> pvp_force;

    // Explicit full native-hit mode. Default scalar callbacks, including
    // existing Cleric paths, never synthesize this from their one target.
    std::shared_ptr<const aoc::combat::NativeHitEvent> native_hit;
    // The current expression source/standing reaction owner, distinct
    // from the original FHitInst.Source actor stored in native_hit.
    uint64_t native_source_actor = 0;
    // Only explicit native construction supplies these actual record IDs
    // and names. Missing metadata is not inferred from scalar defaults.
    std::optional<NativeHitExpressionHeader> native_header;

    /// What `stat_mods` asked of `stat` (`GetStatModValue`): nothing where the
    /// hit moved no such stat.
    std::optional<float> stat_mod(uint64_t stat) const { return find_mod(stat_mods, stat); }
    /// What `effective_stat_mods` measured of `stat` (`GetStatModEffectiveValue`):
    /// nothing where it was not measured, never `stat_mod`'s answer in its place.
    std::optional<float> effective_stat_mod(uint64_t stat) const { return find_mod(effective_stat_mods, stat); }

private:
    static std::optional<float> find_mod(const std::vector<std::pair<uint64_t, float>>& mods, uint64_t stat) {
        for (const auto& [id, value] : mods) if (id == stat) return value;
        return std::nullopt;
    }
};

class EffectContext : public aoc::stats::ExpressionContext {
public:
    /// `effect_tags` are the gameplay tags of the effect in question -- the
    /// one being applied -- for `EffectHasTag(GetEffect(), ...)`. The view
    /// is copied: a handful of numbers, a pointer to the effect list and one
    /// std::function, so the context may outlive the expression that made
    /// the view, but not the combatant.
    /// `names` resolves the references written by name that the design data
    /// alone cannot -- a skill, a tree, an effect, a hit -- and may be null.
    /// `relationships` answers who may do what to whom, for `IsFriendly` and
    /// `IsEnemy` and for an alignment written by name; without it those
    /// refuse.
    /// `hit_terms` is the hit that is landing's own `InputTerms`, bound once
    /// against whatever it struck before its effects went on
    /// (`EffectEngine::bind_hit_terms`): (id, value) pairs `term_of` reads
    /// when no formula scope binds the id -- `Ranger_MarkOfTheBear`'s
    /// duration, a bare `GetTerm` with no scope of its own, is read from
    /// here (docs/open-defects.md, "`Ranger_MarkOfTheBear` never expires").
    EffectContext(EffectTargetView target, const aoc::stats::StatDesignData* design,
                  std::chrono::steady_clock::time_point now, const EffectUse* use = nullptr,
                  const std::vector<std::string>* effect_tags = nullptr,
                  const aoc::stats::INamedRecords* names = nullptr,
                  const ReactionEvent* event = nullptr,
                  const RelationshipCatalog* relationships = nullptr,
                  const std::vector<std::pair<uint64_t, double>>* hit_terms = nullptr)
        : target_(std::move(target)), design_(design), now_(now), use_(use), tags_(effect_tags), names_(names),
          event_(event), relationships_(relationships), hit_terms_(hit_terms) {}

    /// The standing entry the expression is about, when it is about one: a
    /// modify-effect's DeltaSeconds is evaluated once per entry of its
    /// target, and `GetEffectElapsedTime` of that record means that entry's.
    void set_instance(const StatusEffect* entry) { instance_ = entry; }
    void set_native_hit_actors(uint64_t instigator, uint64_t source, uint64_t target);
    // Non-null opts in to native causal slot18 versus construction slot19.
    // The ctor's event remains causal; current and its rows/header must
    // outlive evaluation. Call before issuing any record/ability handles.
    void set_native_hit_in_progress(const ReactionEvent* current);
    // Native application slot1A is distinct from the standing record at15.
    // Only the reviewed application reader supplies these actual records.
    void set_application_context(const aoc::abilities::EffectRecord* incoming,
        const aoc::abilities::EffectRecordCatalog* records,
        const aoc::abilities::CrowdControlRecordCatalog* controls, std::optional<bool> incoming_snare);

    /// The moment `Now()` counts its seconds from: the engine's own start
    /// (`EffectEngine`), so a float keeps the clock to about 8 ms through a
    /// day of uptime. `Now()` is asked two ways in the design data -- as a
    /// clock a launch time is subtracted from (`Ranger_Dash`) and as a coin
    /// flip on the second (`Int(Now())%2`, design/effect-records.json) -- and
    /// both need a clock that runs. Without an epoch, `Now()` is refused.
    void set_clock_epoch(std::chrono::steady_clock::time_point epoch) { epoch_ = epoch; }

    /// Turns on `record_value` below, for `EffectEngine::remove_after_hit`'s
    /// own filter and nowhere else: every other expression still throws for
    /// a bare record used as a value, as it always has.
    void set_removal_filter(bool on) { removal_filter_ = on; }
    /// Turns on `EvalFormula(DamageMod)` answering minus the caster's larger
    /// power, for `EffectEngine::deal_health`'s amount written as a share of
    /// the hit that triggered it (`Tank_Reflect_Damage`) and nowhere else:
    /// every other DamageMod magnitude is a coefficient scaled where it
    /// lands, and a Mana one (`SpellRazer_VoidPericer_ManaDamage`) read
    /// through this would come out negative and be scaled again (found in review).
    void set_damage_mod_as_power(bool on) { damage_mod_as_power_ = on; }

    /// A record by type name and record name. The design data answers for a
    /// stat, a formula and an equation; whatever else was handed in answers
    /// for the rest. `Bard_QuickWit_Jest`'s requirement is written
    /// `GetSkillPurchased(GetInstigator(), $SkillTree:Bard$,
    /// $Skill:Bard_Passive_QuickWit_Jest$)`, and 17 records spell a
    /// reference this way (docs/abilities.md).
    std::optional<aoc::stats::RecordRef> named(std::string_view type, std::string_view name) override;

    /// Only while `set_removal_filter` is on: a bare `$#...$` used as a value
    /// on its own -- 16 of the 26 removal filters -- is always true, the
    /// documented rule for one with no entry to compare against
    /// (docs/open-defects.md, "remove_after_hit asked its filter with no
    /// entry to ask it about"). A comparison, `GetEffect() == <record>`
    /// (`Tank_Deflect_RemoveBuff`, `Tank_Protect_Cancel`), has gone to
    /// `is_record` below since 70e49f05, so `record` is never read here any
    /// more: comparing it against the entry in question was dead code
    /// once every `==`/`!=` stopped reaching this function at all (found in
    /// review of 39). Off everywhere else, so a record used as a value keeps
    /// throwing as it always has.
    std::optional<float> record_value(const aoc::stats::RecordRef& record) override;

    /// `ECharacterClass::Mage` and its siblings, as the numbers
    /// `GetPrimaryArchetype` answers (`EffectTargetView::archetype`), and
    /// `EEffectCategory::EFFECT_Buff` and its siblings, as `GetEffectCategory`'s.
    /// Anything else is no literal, and throws as before.
    std::optional<float> literal(std::string_view text) override;

    float call(std::string_view function, const std::vector<aoc::stats::Argument>& arguments) override;

    /// Whether one of the handles `call` hands out for the event
    /// (`GetHitRecord`, `GetHitSourceRecord`, `GetConsumedAbility`) names
    /// the same record as a literal, for `Evaluator::evaluate`'s `==`/`!=`
    /// special case (stats/stat_expression.h). Before this existed those
    /// three handles were plain numbers with nothing behind them, so a
    /// trigger that compared one against a record threw "A record
    /// reference is not a value" every time -- `Mage_Status_Shocked_Reaction`'s
    /// `sourceRecord == $#...$` and `Rogue_Trounce_Consume`'s `abil ==
    /// $#...$` among them (design/effect-reactions.json). No event, or a
    /// handle none of the three, is nothing: the evaluator's own refusal,
    /// not a false.
    std::optional<bool> is_record(float handle, const aoc::stats::RecordRef& reference) override;

    static constexpr float kInstigator = 0, kSource = 1, kTarget = 2, kEffect = 3;
    static constexpr float kHitEvent = 4, kHitRecord = 5, kHitSource = 6, kAbility = 7;
    static constexpr float kSelection = 8;
    /// `GetEffectInstigator()` when the entry in question belongs to
    /// someone other than the use: a handle equal to no other.
    static constexpr float kOtherInstigator = 9;
    /// `GetAbilityItemInstance()`: the item the use consumed, which only
    /// `GetItemInstanceStat` reads. 12, clear of `kNoAbility` (10) and
    /// `kWeaponTree` (11) below; ability handles start at 16.
    static constexpr float kItemInstance = 12;
    static constexpr float kNullActor = 13; // Explicit native null actor, separate from instigator0.
    static constexpr float kHitInProgress = 14;
    static constexpr float kEffectInProgress = 15;
    /// `GetCurrentWeaponSkilltree(GetInstigator())`: the caster's weapon
    /// tree, which `GetSkillPurchased` reads out of the use
    /// (`EffectUse::caster_weapon_tree`). A tree is a record, and the
    /// evaluator has no record value, so the call hands back a handle. Every
    /// call the design data makes is the tree argument of a
    /// `GetSkillPurchased`.
    static constexpr float kWeaponTree = 11;  // 10 is kNoAbility below; ability handles start at 16
    /// An ability record, as `GetLastAbility`/`GetUsingAbility`/
    /// `GetAbilityRecordByName` hand it out: a handle this context interns
    /// per record id, from `kFirstAbilityHandle` up, so the same id is the
    /// same handle and two ids are two -- `CurrentAbility != DashAbility`
    /// compares small integers, exact for any 64-bit ids, where the ids
    /// themselves would round together in a float. `kNoAbility` is none,
    /// equal to no record.
    static constexpr float kNoAbility = 10;
    static constexpr float kFirstAbilityHandle = 16;
    /// A node boon's zone and its node (`GetCurrentZoi`, `Node_GetNodeFromZoi`, `EffectUse::zoi_node`): handles below
    /// every other -- a native hit's actors count down from -1 to -(2^24 - 1) -- which only `Node_GetNodeFromZoi` and
    /// `Node_IsPlayerCitizenOfNode` read.
    static constexpr float kBoonZoi = -30000000.0f, kBoonZoiNode = -31000000.0f;
    /// `GetActiveTarget(GetInstigator(), ETargetingIntention::Harm)` when the
    /// combatant is not that target (`EffectUse::target_is_harm_target`): a
    /// handle equal to no other, below the boon handles.
    static constexpr float kOtherActiveTarget = -32000000.0f;
    /// Base handle for actor GUIDs interned by `GetBlackboardGuid` (counts down from
    /// `-16000000.0f` where IEEE-754 float ULP is 1.0, disjoint from hit targets `-1..-N`,
    /// `kBoonZoi` `-30000000`, and `kFirstAbilityHandle` `>= 16`).
    static constexpr float kBlackboardGuidBase = -16000000.0f;
    static_assert(kItemInstance > kWeaponTree && kItemInstance < kFirstAbilityHandle,
                  "the item handle must not collide with the actor, weapon-tree or ability handles");
    static_assert(kNullActor > kItemInstance && kNullActor < kFirstAbilityHandle);
    static_assert(kEffectInProgress > kNullActor && kEffectInProgress < kFirstAbilityHandle);
    static_assert(kHitInProgress > kNullActor && kHitInProgress < kEffectInProgress);
    // The design record types a trigger names by function
    // (design/effect-reactions.json `type_ids`, design generator).
    static constexpr uint64_t kReactionRecordType = aoc::abilities::kReactionType;
    static constexpr uint64_t kHitRecordType = aoc::abilities::kHitRecordType;
    static constexpr uint64_t kAbilityRecordType = aoc::abilities::kAbilityRecordType;
    // The projectile table's type, 979581256175327151: the same id
    // `AbilityHitCatalog` refuses a projectile entry without.
    static constexpr uint64_t kProjectileRecordType = aoc::abilities::AbilityHitCatalog::kProjectileType;
    /// A record type as the number an expression compares. A float keeps
    /// 24 bits of a 64-bit id, which tells the handful of types apart and
    /// is the same on both sides of every comparison.
    static float type_handle(uint64_t type) { return static_cast<float>(type); }
    /// Overrides `RandDouble`/`RandDoubleRange`/`RandIntRange`/`RandBool` with a fixed [0, 1] draw for deterministic tests.
    void set_roll_override(double roll) { roll_override_ = roll; }

    /// Whether a tag list carries a tag or one of its children:
    /// `Element.Magical.Ice` carries `Element.Magical`.
    static bool tagged(const std::vector<std::string>& tags, const std::string& asked);

private:
    // Whether the first argument is the combatant's own handle (or none was
    // given). The instigator's handle names the caster, whom the combatant
    // does not know.
    bool handle_is_target(const std::vector<aoc::stats::Argument>& arguments) const;
    // Whether an argument -- the first, unless `at` says otherwise -- is the
    // caster's handle. The instigator's always is. The combatant's own is
    // too when the combatant is the one the use starts from, which is how a
    // cost is evaluated: against the caster's own actor, with
    // `target_is_source` set (`EffectEngine::use_of(state, 1, true)`), so
    // `GetSource()` -- what Sprint's `IsInCombat(GetSource())` hands over --
    // is the combatant. `!event_` keeps that reading off `GetOwner()`: a
    // reaction's own `use_of(..., true)` (`EffectEngine::react`) sets the
    // same `target_is_source`, and `GetOwner()` of an `OwnerIsHit` reaction
    // returns this same `kTarget` handle to mean the struck creature, not
    // the caster (`EffectContext::call`, "GetOwner"). Without the guard,
    // `use_of` now always carrying `caster_effects` (`EffectEngine::use_of`)
    // read the caster's effects for every `GetEffectCount(GetOwner(), ...)`
    // ICD check an `OwnerIsHit` reaction asks -- `Tank_Passive_Courageous_
    // CourageOnTakeDmg`'s own `fortified` term among them -- in place of the
    // struck creature's (found chasing `test_effect_engine`'s Tank_Fortify
    // case double-crediting Courage). `event_` is set only inside a
    // reaction's own evaluation (`EffectEngine::react`), never for a cost.
    // No argument names nobody.
    bool names_caster(const std::vector<aoc::stats::Argument>& arguments, size_t at = 0) const;
    // The bare `GetInstigator()` handle, without `names_caster`'s
    // `target_is_source` allowance: the exact test `effects_of` asks before
    // it reaches into `caster_effects`, factored out so `count_of`'s
    // press-effect fallback (below) asks the same question rather than
    // copying it.
    bool names_bare_instigator(const std::vector<aoc::stats::Argument>& arguments, size_t at = 0) const;
    /// `GetSource()` answered by `EffectUse::source_view`, not by the caster.
    bool reads_source_view(const std::vector<aoc::stats::Argument>& arguments) const;
    // Whether an argument -- the first, unless `at` says otherwise -- is an
    // activation requirement's selection: its `GetTarget()`, the one actor
    // besides the combatant a use knows.
    bool names_selection(const std::vector<aoc::stats::Argument>& arguments, size_t at = 0) const;
    // The tree a `GetSkillPurchased(actor, tree, skill)` names: a tree
    // record, or the caster's weapon tree behind `kWeaponTree`. Retail
    // registers the function with three parameters and no other count
    // (docs/abilities.md, "A finisher passive answers the Deadly Finisher,
    // from its own weapon's tree"). Anything else is refused.
    uint64_t tree_named(const std::vector<aoc::stats::Argument>& arguments) const;
    // Where an actor handed to `GetDistanceBetween` stands, in an activation
    // requirement: the caster's position, or the selection's. Nothing for no
    // selection, which is the client's missing actor. Anyone else, or a
    // caster whose position is not known, is refused.
    std::optional<std::array<double, 3>> position_of(const std::vector<aoc::stats::Argument>& arguments,
                                                     size_t at) const;

    // Where an actor handed to `GetAngleBetween` stands: the same actor
    // resolution `GetSource()`/`GetTarget()`/`GetInstigator()` already share
    // for alignments (`actor_of`, `alignments_of`, below) -- so `GetSource()`
    // reads as the combatant here too, when the use says the hit spread from
    // it (`Ancient_One_VoidArc_Damage_Hit`'s own
    // `GetAngleBetween(GetSource(),GetTarget()) < 60.`). The combatant's own
    // handle reads `EffectUse::target_at`, the caster's `EffectUse::caster_at`.
    // No `use_->activation` guard here, unlike `position_of`: `GetAngleBetween`
    // is not asked of an activation requirement's selection at all, only of
    // a landing hit. Nothing for either actor whose position a use was not
    // told, and nothing at all for a third actor.
    std::optional<std::array<double, 3>> angle_position_of(const std::vector<aoc::stats::Argument>& arguments,
                                                            size_t at) const;
    // That actor's own facing, in degrees: `EffectUse::target_facing_deg`.
    // Nothing for the caster -- `EffectUse` tracks no facing for it, only a
    // position (see its own comment) -- or for a third actor.
    std::optional<double> angle_facing_of(const std::vector<aoc::stats::Argument>& arguments, size_t at) const;

    /// Which actor a handle names, as far as alignments go: the combatant, the
    /// caster, or one this context cannot name. `GetSource()` is the
    /// combatant when the use says the hit spread from it, and otherwise an
    /// actor -- the one a recursive hit spread from -- that is not in reach
    /// here.
    enum class Actor { Unknown, Target, Instigator };
    Actor actor_of(const std::vector<aoc::stats::Argument>& arguments, size_t at) const;
    /// That actor's alignments, or nothing when they are not known.
    const std::vector<uint64_t>* alignments_of(const std::vector<aoc::stats::Argument>& arguments, size_t at) const;
    /// That actor as the resolver asks about it: its alignments and its
    /// default. A caster is a character, and a character sets none.
    std::optional<RelationshipSide> side_of(const std::vector<aoc::stats::Argument>& arguments, size_t at) const;
    float roll(float low, float high) const;
    float number(const std::vector<aoc::stats::Argument>& arguments, size_t at) const;
    const aoc::stats::RecordRef& record(const std::vector<aoc::stats::Argument>& arguments, size_t at) const;
    // A stat is named by record reference, and the combatant keeps its stats
    // by name -- so this is where the two meet, and without the stat design
    // data there is no way across.
    float stat_of(const std::vector<aoc::stats::Argument>& arguments) const;
    // A record's count is its stacks, summed over its entries: the client's
    // own count (protocol-ref -> protocol-ref) adds up CurrentStacks. Three
    // Snared entries are three; one Shocked entry of five stacks is five.
    // By tag the same, which is this server's reading: the by-tag count's
    // own body is not read.
    float count_of(const std::vector<aoc::stats::Argument>& arguments) const;
    float evaluate_nested(const std::string& source);
    float formula_of(const std::vector<aoc::stats::Argument>& arguments);
    float equation_of(const std::vector<aoc::stats::Argument>& arguments);
    float curve_of(const std::vector<aoc::stats::Argument>& arguments) const;
    float term_of(const std::vector<aoc::stats::Argument>& arguments);
    // The entry of that record: the one in question when it is one; otherwise
    // prefer active entries put on by `use_->owner_key` (for `compare_source`
    // records such as Summoner_SpiritShred and Cleric_SoothingGlow), breaking
    // ties -- or falling back when no owner entry stands -- by longest
    // remaining duration, keeping the oldest entry when expiries match.
    const StatusEffect* entry_of(const aoc::stats::RecordRef& reference) const;
    float remaining_of(const std::vector<aoc::stats::Argument>& arguments) const;
    float elapsed_of(const std::vector<aoc::stats::Argument>& arguments) const;

    /// What is on the combatant.
    const std::vector<StatusEffect>& effects() const { return target_.effects; }
    /// What is on the actor a count is asked of: the combatant, the caster
    /// (`EffectUse::caster_effects`, set by `EffectEngine::use_of` from the
    /// caster's own snapshot), or
    /// an activation requirement's selection. Nothing selected has nothing
    /// on it: the client counts a missing actor's effects as 0
    /// (docs/abilities.md). `Rogue_Sap` wants its target poisoned, and was
    /// asked whether the rogue was.
    ///
    /// `GetInstigator()` is the caster, not the combatant this context
    /// stands on, and answers out of `caster_effects` when a use carries it.
    /// The bare instigator handle only, not `names_caster`: `use_of` sets
    /// `caster_effects` on every use now, and `names_caster` is also true of
    /// `GetTarget()` for a use with `target_is_source` -- a reaction's, or a
    /// recursion's aimed back at its origin -- where `GetTarget()` must still
    /// read the combatant (`Rogue_Sap_Advantage` counts ten `Status_Poisoned`
    /// on the goblin, not the rogue; found reviewing the merge of
    /// fix/advantage-grants, 2026-09-24). `Rogue_Stab`'s `Status_Exposed` asks
    /// `GetEffectCount(GetInstigator(), Rogue_Advantage) > 0` of a hit that
    /// lands on the struck creature, and without this it read the struck
    /// creature's own effects -- never the rogue's -- because nothing here
    /// told `GetInstigator()` and the combatant apart (round 3, three-way
    /// review). Nothing when the use does not carry the caster's effects --
    /// built some other way, or not at all -- and then this falls back to
    /// the combatant's own, as every reader of `GetInstigator()`'s count did
    /// until now.
    const std::vector<StatusEffect>& effects_of(const std::vector<aoc::stats::Argument>& arguments) const;
    const EffectTargetView* hit_target_of(const std::vector<aoc::stats::Argument>& arguments) const;
    float blackboard_guid_handle(uint64_t guid) const;
    std::optional<uint64_t> blackboard_guid_of(float handle) const;
    std::optional<uint64_t> blackboard_guid_of(const std::vector<aoc::stats::Argument>& arguments,
                                               size_t at = 0) const;
    const EffectTargetView* blackboard_view(uint64_t guid) const;
    mutable std::vector<uint64_t> blackboard_guid_handles_;
    mutable std::map<uint64_t, std::optional<EffectTargetView>> blackboard_views_;
    uint64_t native_actor(float handle) const;
    float native_actor_handle(uint64_t actor) const;
    const ReactionEvent& native_event_arg(const std::vector<aoc::stats::Argument>& arguments) const;
    std::optional<float> native_hit_call(std::string_view function,
        const std::vector<aoc::stats::Argument>& arguments);
    float native_record_handle(const aoc::stats::RecordRef& reference);
    const aoc::stats::RecordRef* native_record_of(float handle) const;
    aoc::stats::RecordRef native_record_arg(const aoc::stats::Argument& argument) const;
    const std::string* native_record_name(const aoc::stats::RecordRef& reference) const;
    const ReactionEvent* native_current_hit_ = nullptr;
    std::vector<aoc::stats::RecordRef> native_record_handles_;
    mutable std::vector<uint64_t> native_actor_handles_;

    EffectTargetView target_;
    uint64_t native_instigator_actor_ = 0, native_source_actor_ = 0, native_target_actor_ = 0;
    const aoc::stats::StatDesignData* design_ = nullptr;
    std::chrono::steady_clock::time_point now_;
    const EffectUse* use_ = nullptr;
    const std::vector<std::string>* tags_ = nullptr;
    const aoc::stats::INamedRecords* names_ = nullptr;
    const ReactionEvent* event_ = nullptr;
    const RelationshipCatalog* relationships_ = nullptr;
    const StatusEffect* instance_ = nullptr;
    const aoc::abilities::EffectRecord* application_progress_ = nullptr;
    const aoc::abilities::EffectRecordCatalog* application_records_ = nullptr;
    const aoc::abilities::CrowdControlRecordCatalog* application_controls_ = nullptr;
    std::optional<bool> application_snare_;
    const aoc::abilities::EffectRecord* application_record(const aoc::stats::Argument& argument) const;
    std::optional<std::chrono::steady_clock::time_point> epoch_;
    // The ability records handed out as handles, in handle order
    // (`kFirstAbilityHandle` + index).
    std::vector<uint64_t> ability_handles_;
    float ability_handle(uint64_t record);
    // The formulas being evaluated, innermost last; GetTerm reads them.
    std::vector<const aoc::stats::StatFormula*> terms_;
    // The landing hit's own `InputTerms`, read when no formula scope binds
    // the id (`EffectEngine::bind_hit_terms`).
    const std::vector<std::pair<uint64_t, double>>* hit_terms_ = nullptr;
    bool removal_filter_ = false;
    bool damage_mod_as_power_ = false;
    std::optional<double> roll_override_;
};

/// The context handed a mob, which is what it always was: its view is
/// `view_of`'s (world/npc_combat.h), the one the effect engine reads too.
class NpcEffectContext : public EffectContext {
public:
    NpcEffectContext(const NpcCombatant& target, const aoc::stats::StatDesignData* design,
                     std::chrono::steady_clock::time_point now, const EffectUse* use = nullptr,
                     const std::vector<std::string>* effect_tags = nullptr,
                     const aoc::stats::INamedRecords* names = nullptr,
                     const RelationshipCatalog* relationships = nullptr)
        : EffectContext(view_of(target), design, now, use, effect_tags, names, nullptr, relationships) {}
};
}
