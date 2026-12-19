#pragma once
// A status effect standing on a combatant, the list one combatant keeps, and
// what an effect's expressions may see of the combatant it stands on
// (docs/abilities.md, design/effect-records.json).
//
// These used to be an NPC's alone -- `NpcEffect`, a list on `NpcCombatant`,
// a context that read `NpcCombatant` fields -- because for a long time the
// only thing an effect ever stood on was a mob. A character has the same
// effects put on it by the same records: the Bard's Glee after Quick Wit's
// Jest, the Mage's Shell, Magma Field's burn on its own caster. So the
// pieces that do not care what they stand on are here, and both a mob and a
// character carry an `EffectHolder` and answer through an `EffectTargetView`.
// `NpcEffect` stays as a name for what it always was.
//
// The world an engine writes to is `IEffectWorld`: whatever holds the
// combatants -- the NPC world, the characters, or both behind one door --
// answers for an actor by id, and the engine never asks what kind of thing
// the actor is. Who may be hit by what is the hit record's business
// (`ApplicableTargets`), decided before anything reaches here.
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::world {

/// `ERemoveEffectReason`, in the client's own order (client type layout
/// client type layout): which of an entry's own hit
/// lists `UAoCStatsComponent::RemoveEffectStacks` (protocol-ref) collects for
/// it, read once off the reason it is given (protocol notes)
/// -- `Expired` its `CachedExpireHits`, `Removed` its `CachedRemoveHits`,
/// `Consumed` its `CachedConsumeHits`, `NoApplyHits` none. `end`
/// (`CachedEndHits`) fires beside whichever of those a removal picks, not
/// instead of it (`EffectEngine::reason_hits`, read alike by
/// `EffectEngine::expire`, `take_off` and `put_on`).
///
/// `Expired` is the default: an entry nothing has explicitly taken off
/// leaves only because its own clock ran out, which is what most entries
/// that ever leave do. `Consumed` never leaves this server's own hands: it
/// is retail's own reason for an effect cost, a resource an ability prices
/// in another effect's own stacks (protocol-ref), and this server does not
/// price effect costs (docs/open-defects.md, "Settled: retail's own
/// removal-reason list") -- nothing here ever sets it, though
/// `EffectEngine::reason_hits` answers it correctly regardless, for
/// whenever that changes.
enum class RemovalReason : uint8_t { Expired = 0, Removed = 1, Consumed = 2, NoApplyHits = 3 };

/// One effect standing on a combatant.
///
/// Kept as what it is: a record, whoever put it there, and when it runs out.
/// The hits it fires are the engine's business -- this only says what is on
/// and for how long, and what it moved while it is.
struct StatusEffect {
    struct CachedTickDamage {
        uint64_t hit = 0, magnitude = 0;
        double amount = 0;
        uint8_t flags = 0;
        // A native amount is final health; otherwise it is a coefficient its
        // landing still scales (EffectDamage's own fields).
        bool flat = true, native = true;
        bool operator==(const CachedTickDamage&) const = default;
    };
    std::string name;                            // the record, e.g. Status_BurningStat
    uint64_t record = 0;                         // what the client looks it up by
    std::string instigator;                      // whose effect it is, for the damage
    std::chrono::steady_clock::time_point applied{};
    std::chrono::steady_clock::time_point expires{};
    // Why this entry is leaving, for whoever reaps it to fire the one hit
    // list retail fires for that reason (`RemovalReason`, above,
    // `EffectEngine::reason_hits`). `take_off` is one place this server
    // sets it to anything but the default: a hit's own `removes`, a
    // modify-effect and a revoked passive all mark an entry's clock spent
    // through it, which is retail's own `Removed` bucket for the
    // general-purpose removers (RemoveEffectById and the like,
    // protocol notes). The other: `EffectHolder::hold`'s
    // own eviction inside a stacking replacement stamps it too, by
    // whichever one branch of its own `switch (order.rule)` a call runs
    // (`EffectHolder::hold`) -- `OverrideAlways`'s is `NoApplyHits`,
    // `OverrideOldest`'s eviction and `StackInPlace`'s single-stack
    // replacement at the limit are both `Removed`, `OverrideDuration`'s is
    // `Expired`. Never more than one reason for what a single `hold` call
    // evicts: it runs exactly one of those branches per call, never more
    // than one.
    RemovalReason removal_reason = RemovalReason::Expired;
    uint64_t source_ability = 0;                 // the ability it came from
    // How far the use that put it on was charged, so a tick or an expiry
    // fired later still answers `GetAbilityProgressRatio()` as the use did.
    float charge = 1.0f;
    // When the Bard Music whose chain put it on began to play, so a tick or
    // a buff fired later still answers `GetAbilityProgressRatio("SongGroup")`
    // (world/npc_effect_context.h, `song_group_ratio`). Nothing for an effect
    // no Music chain put on: its own ticks count from its own `applied`.
    std::optional<std::chrono::steady_clock::time_point> progress_since;
    // The record's gameplay tags, so `GetEffectCountByTag(target,
    // "Debuff.Chilled")` -- what turns a chilled target frozen -- can be
    // counted off what is on the combatant without a catalog at hand.
    std::vector<std::string> tags;
    // Its own clock. An effect that ticks does not wait to be reapplied:
    // `Status_Conflagrating` lasts four seconds and ticks every half, each
    // application on a clock of its own (it is `STACK_StackSeperate`). Zero
    // does not tick.
    double tick_seconds = 0;
    std::chrono::steady_clock::time_point next_tick{};
    // The previous tick's own time, for the `[Timing]` line that measures
    // this one against it (`EffectEngine::tick`). Set in `due()` below,
    // after the copy for this tick is pushed, so that copy still carries the
    // *previous* tick's stamp -- default-constructed, epoch zero, for an
    // effect's first tick.
    std::chrono::steady_clock::time_point last_tick{};
    // How many times it has ticked, for the same line's "tick N": counted
    // in `due()` after the copy is pushed, like `last_tick`, so the copy
    // carries this tick's own index from zero.
    int ticks = 0;
    // Its place in the stats component's CurrentEffects array, so a refresh
    // updates the entry the client already has rather than adding a second
    // one, and an expiry can delete the right one.
    uint32_t item = 0;
    // What it added to the combatant's stats when it went on, so the same
    // amounts can be taken off when it comes off. An effect's own
    // `StatModsIds` are a while-it-lasts change -- `Status_Volatile` takes
    // 0.15 off the target's `MagicalMitigation` for six seconds -- and an
    // amount added with no memory of who added it can never be undone.
    std::vector<std::pair<std::string, float>> moved;
    // Set when the applying hit carries a threat input term (e.g. Tank_Taunt_Hit,
    // Summoner_Pet_Guardian_Taunt_Hit), so zero-threat Humiliated debuffs (Bard
    // CleverRetort/Menacing/Maddening/Marionette) apply their -15% damage mod
    // without falsely forcing NPC taunt aggro.
    bool taunts = false;
    // A passive the skill tree granted: it stands for as long as the skill
    // is held, whatever duration its record names, and comes off only when
    // the skill goes (`EffectEngine::grant` / `revoke`).
    bool granted = false;
    // `FEffectRecordBase::bPersistsThroughDeath` (0x2f8): stays on a corpse
    // when `EffectHolder::reap` clears non-persisting effects on death
    // (`UAoCStatsComponent::OnDeathInternal`, protocol-ref).
    bool persists_through_death = false;
    // What a death leaves standing: a granted passive or a persisting effect.
    // `EffectHolder::reap` keeps it on a corpse and
    // `GameServer::drop_buff_icons_on_death` leaves its icon up.
    bool survives_death() const { return granted || persists_through_death; }
    // Taken off before its clock ran out: a shield used up
    // (`Character::spend_status_shields`). Retail tells the two apart
    // (`ERemoveEffectReason` Expired / Removed, docs/client type layout) and a record keeps
    // a hit list for each: `Crab_Retract_TempHealth_Effect` removes into
    // `Crab_Retract_Interrupted_Hit`, the Ranger marks name one hit in both.
    // `EffectEngine::expire` fires the `remove` list for this one.
    //
    // A second way of saying `RemovalReason::Removed`, and the only one that
    // lands its hits' `self_effects`: this entry leaves through the ordinary
    // reap (its clock set to now, its `removal_reason` still `Expired`), so
    // `expire` fires its `expire` list, then `fire_removed` (its `remove`
    // list and the hits' self effects), then `end`; a `take_off` stamps
    // `removal_reason` instead and fires the `remove` list where it happens,
    // without the self effects (docs/open-defects.md, "Effect removal is built
    // twice"). Folding the two into one is open.
    bool removed = false;
    // `CurrentStacks`: how many of it this one entry is. One, except for a
    // `STACK_StackInPlace` record put on again below its in-place limit --
    // the client's own count (protocol-ref) is the sum of this over every
    // entry of the record, which is what `GetEffectCount` answers here too.
    int stacks = 1;
    // The stats in `moved` that repeat with each stack: only those whose
    // design says so (`EffectEngine::put_on`). Any other held mod stays at
    // its single amount however many stacks stand.
    std::vector<std::string> per_stack;
    // The stats each stack holds its own amount of, as the application
    // that added it evaluated it: an absorb shield stacked in place, one
    // `TempHealth` entry in `moved` per stack (`EffectEngine::put_on`).
    // Retail's Ward adds a fresh shield beside a half-spent one, and at its
    // limit replaces the newest stack's (Ward.pcap pkt 876, 1056, 1258: 42.46
    // then 21.23 beside it; 15.74 left of that one, then a fresh 21.23 in its
    // place). Held once, a second finisher refreshed the clock and added no
    // shield (bug #14).
    std::vector<std::string> per_application;
    // FEffectRecordBase::EffectCategory, independent of gameplay tags.
    // Native IsDebuff/IsBuff compare it with Debuff/Buff respectively
    // (protocol-ref / protocol-ref; client type layout).
    std::string category;
    // Caster level at application (`EffectUse::caster_level`); 0 when unknown.
    // Used by single-slot buff stacking so a stronger buff overwrites a weaker one
    // and an equal-level buff replaces it rather than stacking or downgrading.
    int caster_level = 0;
    bool is_buff() const { return category.find("EFFECT_Buff") != std::string::npos; }
    // Only the source force flag is cached. Other permissions stay current.
    std::optional<bool> pvp_force;
    // A reviewed non-recalculating effect's prepared Health hits. Native
    // FEffectInst::CachedTickHits holds prebuilt FHitInst/StatMods (SDK
    // client type layout, :15243). An engaged empty cache
    // still means prepared; do not reevaluate against later target stats.
    std::optional<std::vector<CachedTickDamage>> cached_tick_damage;
    // Exact lingering instance, for native overlap-end removal by source
    // GUID. Zero is an application with no reviewed zone attribution.
    uint64_t source_zone = 0;
    // FEffectInst::SourceNode (client type layout, replicated): the node whose boon this is, 0 for any
    // other effect. The client's node-boon headers name the node from it (FEffectInstUI::SourceNode, :27703); #440.
    int64_t source_node = 0;
    // Explicit native death removal already returned moved stats and hid
    // this entry synchronously. The later reap must not do those twice.
    bool removal_completed = false;
    // Cumulative damage tracked for FFragileEffectDefRecordBase threshold breaks
    // (Bard_Marionette 0x5429e5ca3f590028: 10% of instigator MaxHealth).
    float fragility_damage_taken = 0.0f;

    // Whether each stack holds its own amount of `stat` (`per_application`).
    bool holds_per_application(const std::string& stat) const {
        return std::find(per_application.begin(), per_application.end(), stat) != per_application.end();
    }

    // Internal cause retained by effects a reaction applied. It does not
    // change the effect/tick's source record sent to the client.
    uint64_t origin_reaction = 0;

    bool operator==(const StatusEffect&) const = default;
};
using NpcEffect = StatusEffect;

/// `GetEffectCount`: the stacks of `record` standing in `on` at `now`, the
/// sum of `StatusEffect::stacks` over every entry of it neither run out nor
/// taken off. An effect's own expressions (`EffectContext::count_of`) and a
/// creature's damage magnitude (`NpcAttackCatalog::coefficient_at`) count
/// alike.
inline int effect_count(const std::vector<StatusEffect>& on, uint64_t record,
                        std::chrono::steady_clock::time_point now) {
    int stacks = 0;
    for (const auto& one : on) {
        if ((one.expires.time_since_epoch().count() && one.expires <= now) || one.removed) continue;
        if (one.record == record) stacks += one.stacks;
    }
    return stacks;
}

/// `EEffectStackingType`, in the client's own order: the stacking function
/// (protocol-ref) switches on the value at protocol-ref and protocol-ref, and
/// 0 is the remove-and-add path, 1 the "only if longer" compare, 2 the
/// separate instances, 3 the in-place count, 4 the oldest-out.
enum class StackRule : uint8_t {
    OverrideAlways = 0, OverrideDuration = 1, StackSeparate = 2, StackInPlace = 3, OverrideOldest = 4,
};
/// `EEffectStackDurationType`: what a StackInPlace application does to the
/// clock. 0 never touches it (protocol-ref `test al, al`), 1 refreshes it
/// even at the limit (protocol-ref), 3 extends it (protocol-ref), and 2
/// refreshes only below the limit.
enum class StackRefresh : uint8_t {
    NeverRefresh = 0, AlwaysRefresh = 1, RefreshUntilLimit = 2, ExtendDuration = 3,
};

/// How one application stacks onto what already stands: the record's
/// stacking block with its expressions already evaluated, because the world
/// reads no design data and evaluates nothing.
///
/// `count` is the application's StackCount, N. `extension` is the record's
/// ExtensionAmount evaluated while the old instance still stands --
/// `Status_Volatile`'s is `Max(6.0 - GetEffectRemainingDuration(GetTarget(),
/// Status_Volatile), 3.0)` and it must read the old clock, not the new one.
struct StackOrder {
    StackRule rule = StackRule::OverrideAlways;
    StackRefresh refresh = StackRefresh::AlwaysRefresh;
    bool compare_source = false;   // match only the same instigator's
    int global_limit = 0;          // zero or less: no limit
    int in_place_limit = 0;        // InPlaceStackLimit, evaluated; empty is zero
    int count = 1;
    // How many stacks an `OverrideAlways` lands. Retail's lands one; a
    // granted passive lands its count, held to the record's global limit
    // (`EffectEngine::stack_order`): a guild skill node owned at rank N is
    // N stacks of its GuildEffect (GameServer::sync_guild_effects).
    int land_stacks = 1;
    double extension = 0;
    double extended_maximum = 0;
    // `bInfiniteDuration` (the record's +0x248, which every refresh path
    // checks first): an effect without an end is never refreshed, extended
    // or replaced for being longer.
    bool infinite = false;
    // The other records of its effect group, whose stacks count against the
    // same limits. The client's count (protocol-ref) matches an entry by
    // record, or -- when the record is in a group -- by the group
    // (protocol-ref): five Bard notes of three kinds are five
    // notes. Empty for the 2505 effects in no group.
    std::vector<uint64_t> kin;
    bool limit_stacks_from_instigator = false;
    int instigator_stack_limit = 0;
    std::string group;
};

/// What one application did to the list: the entries it took off to make
/// room, the entries it added, and the ones it changed in place. The client
/// is told each -- a deletion, a new item, a changed item -- and the engine
/// gives back what an entry that came off was holding down.
struct HoldResult {
    std::vector<StatusEffect> ended;
    std::vector<StatusEffect> added;
    std::vector<StatusEffect> changed;
    /// What a changed entry now holds beyond what it held: the stacks it
    /// gained, each holding its stat mods (`restack`). The engine moves these.
    std::vector<std::pair<std::string, float>> grew;
    /// Set when a standing entry's clock was extended (STACK_ExtendDuration):
    /// the seconds added and the seconds it had left before.
    std::optional<double> extended_by, remaining_before;
    /// Set when a standing entry kept its item id (`changed`) and restarted its
    /// finite clock in place (`StackInPlace` refresh, #1136): the client keeps
    /// the Duration an entry was first sent with unless the entry is redrawn.
    bool clock_restarted = false;

    /// Whether the application landed at all. A refusal -- a limit reached,
    /// a shorter override, an in-place stack already full with no refresh --
    /// changes nothing and fires nothing.
    bool landed() const { return !added.empty() || !changed.empty(); }
    /// The entry it landed in: the last one added or changed, zero for none.
    uint32_t item() const {
        if (!added.empty()) return added.back().item;
        return changed.empty() ? 0 : changed.back().item;
    }
};

/// Sets an entry's stack count, and what it holds with it: each stack holds
/// the stat mods named in `per_stack` once. Hands back how far each stat moves.
///
/// Read from the design, not from client code (protocol-ref, which an
/// in-place stack calls with the stacks added, is unread): `Bard_Resonance`
/// holds `Bard_Resonance_Stat` +1 and stacks in place to 10, and the stat's
/// `value_max` is 10; `Rogue_Advantage` holds +1, stacks to 1 or 2 by skill,
/// and its stat's maximum is 2 (design/effect-records.json,
/// stat-definitions.json). Bard sign-off round 3 (2026-09-28): the Resonance
/// ring, which reads the stat, showed 1 with two stacks on.
///
/// A `per_application` stat is each stack's own (a shield per stack): stacks
/// taken off take their own amounts with them, the newest first, whatever is
/// left of each; stacks added hold what `fresh` -- the application that adds
/// them, as it evaluated its own stat mods -- holds of the stat, each. With
/// no `fresh` (a modify-effect's DeltaStacks) added stacks hold none.
inline std::vector<std::pair<std::string, float>> restack(
        StatusEffect& on, int stacks, const std::vector<std::pair<std::string, float>>* fresh = nullptr) {
    std::vector<std::pair<std::string, float>> grew;
    if (on.stacks > 0 && stacks != on.stacks)
        for (auto& [stat, amount] : on.moved) {
            if (std::find(on.per_stack.begin(), on.per_stack.end(), stat) == on.per_stack.end()) continue;
            const float scaled = amount / static_cast<float>(on.stacks) * static_cast<float>(stacks);
            grew.emplace_back(stat, scaled - amount);
            amount = scaled;
        }
    for (const auto& stat : on.per_application) {
        for (int gone = on.stacks - stacks; gone > 0; --gone) {
            const auto newest = std::find_if(on.moved.rbegin(), on.moved.rend(),
                                             [&](const auto& held) { return held.first == stat; });
            if (newest == on.moved.rend()) break;
            grew.emplace_back(stat, -newest->second);
            on.moved.erase(std::next(newest).base());
        }
        if (!fresh || stacks <= on.stacks) continue;
        const auto own = std::find_if(fresh->begin(), fresh->end(),
                                      [&](const auto& held) { return held.first == stat; });
        if (own == fresh->end()) continue;
        for (int added = stacks - std::max(on.stacks, 0); added > 0; --added) {
            on.moved.emplace_back(stat, own->second);
            grew.emplace_back(stat, own->second);
        }
    }
    on.stacks = stacks;
    return grew;
}

/// The newest stack's `per_application` amounts given up and the fresh
/// application's held in their place: one stack off and one on at the
/// in-place limit (`EffectHolder::hold`, AlwaysRefresh). Retail's Ward at
/// its limit of two replaced the newest shield, 15.74 left of 21.23, with a
/// fresh 21.23 and left the spent one standing (Ward.pcap pkt 1258). Hands
/// back how far each stat moves.
inline std::vector<std::pair<std::string, float>> renew_newest(
        StatusEffect& on, const std::vector<std::pair<std::string, float>>& fresh) {
    std::vector<std::pair<std::string, float>> grew;
    for (const auto& stat : on.per_application) {
        const auto own = std::find_if(fresh.begin(), fresh.end(), [&](const auto& held) { return held.first == stat; });
        const auto newest = std::find_if(on.moved.rbegin(), on.moved.rend(),
                                         [&](const auto& held) { return held.first == stat; });
        if (own == fresh.end() || newest == on.moved.rend()) continue;
        grew.emplace_back(stat, -newest->second);
        grew.emplace_back(stat, own->second);
        newest->second = own->second;
    }
    return grew;
}

/// The effects standing on one combatant, and their clocks.
struct EffectHolder {
    std::vector<StatusEffect> effects;   // what is on it right now
    uint32_t next_item = 0;              // the last entry id handed out

    /// Puts an effect on by its record's stacking rule, as the client's own
    /// stacking function does (protocol-ref, docs/abilities.md "Stacking"):
    ///
    ///   OverrideAlways    every entry of the record (of the same instigator,
    ///                     when `compare_source`) comes off and one new entry
    ///                     goes on -- a new item on the wire, a new clock.
    ///   StackSeparate     N new entries beside the ones there, unless the
    ///                     stacks already there are more than the global
    ///                     limit (`count > limit` at protocol-ref). N is not
    ///                     in the check, so an application lands whole on a
    ///                     count at the limit: a fourth snare beside three,
    ///                     or a second Leapstrike's three beside the first's.
    ///   OverrideOldest    the oldest entries come off until N more fit the
    ///                     global limit, then N new ones go on.
    ///   OverrideDuration  the entry there is replaced only if the new one
    ///                     would run out later (protocol-ref).
    ///   StackInPlace      one entry, whose stack count climbs to the
    ///                     in-place limit and whose clock the refresh rule
    ///                     decides; at the limit, AlwaysRefresh restarts the
    ///                     clock and ExtendDuration adds the extension, up to
    ///                     the extended maximum.
    ///
    /// Where nothing of the record stands (of this instigator, when sources
    /// are compared), OverrideDuration and StackInPlace put one entry on --
    /// of N stacks for StackInPlace -- unless N and what already counts are
    /// past the global limit (protocol-ref). N is held to the global limit
    /// first, which is this server's reading of a caller not yet read.
    ///
    /// `effect.applied` is now and `effect.expires` the new end (zero: none).
    /// An effect that already carries an entry id is not an application at
    /// all: it replaces that entry exactly, which is how the engine sets an
    /// entry's clock to now to take it off.
    HoldResult hold(StatusEffect effect, const StackOrder& order = {});

    /// Every effect whose duration has run out, taken off and handed back
    /// so the caller can fire what the record says happens when it expires.
    ///
    /// Everything a corpse carries comes off, whatever its own clock says:
    /// death ends an effect as surely as time does, and it has to come off
    /// through here so that whoever is watching is told it is gone.
    ///
    /// All but a passive the skill tree granted, which ends when the skill
    /// goes and not before (`granted`), and a death takes no skill away. It
    /// used to come off with the rest and nothing put it back: the heartbeat
    /// grants a passive when the skills change, and a death changes none. So
    /// every passive a character held was gone from its first death until it
    /// logged in again (docs/open-defects.md, "A player dies and gets up
    /// where they fell").
    std::vector<StatusEffect> reap(std::chrono::steady_clock::time_point now, bool alive);

    /// Every effect whose own clock has come round, with that clock advanced.
    ///
    /// One tick per call at most per effect, so a stall cannot pay out a
    /// burst: the next tick is set from now rather than from what it should
    /// have been.
    std::vector<StatusEffect> due(std::chrono::steady_clock::time_point now);

    /// Whether `reap(now, true)` would take anything off, and whether `due(now)` would hand anything out: asked
    /// without a copy of the character, so the effect pass skips the copy-on-write for every character with
    /// nothing due (`WorldState::reap_status`, `due_status`).
    bool any_over(std::chrono::steady_clock::time_point now) const;
    bool any_due(std::chrono::steady_clock::time_point now) const;
};

/// What an effect's expressions may see of the combatant they are evaluated
/// against: its health, its level and rank, what is on it, and the stats
/// effects have moved on it. A mob and a character both answer this; where
/// the numbers live is theirs to know.
struct EffectTargetView {
    float health = 0, max_health = 0;
    int level = 1, elite_rank = 0;
    // A copy, not a pointer: a character's list lives behind a lock and a
    // snapshot, and an expression is short. A mob carries a handful.
    std::vector<StatusEffect> effects;
    /// A stat effects have moved, by the design data's name for it. Health
    /// and MaxHealth are asked of the fields above, never of this.
    std::function<float(const std::string&)> stat;
    float stat_of(const std::string& name) const { return stat ? stat(name) : 0.0f; }
    /// The records a character's ability path holds with their stat
    /// modifiers already on its sheet (net/character/character_effect_world.h).
    /// The engine puts the same record on without moving those stats again,
    /// or Stealth's -0.2 MoveSpeedMult landed twice. Empty for a mob.
    std::vector<uint64_t> sheet_held;
    bool holds_on_sheet(uint64_t record) const {
        return std::find(sheet_held.begin(), sheet_held.end(), record) != sheet_held.end();
    }
    /// The alignments it carries, in the order it carries them, and its
    /// `DefaultOutgoingRelationship` -- what `HasAlignment` and `IsFriendly`
    /// ask of it (world/relationships.h). Nothing when the world holding it
    /// does not know them: a creature spawned from a captured template has no
    /// Blueprint to read them from, and an expression that asks is refused
    /// rather than told "none".
    std::optional<std::vector<uint64_t>> alignments;
    uint64_t default_outgoing = 0;
    // Whether it is on the move, where the world knows: a creature's walk
    // (`NpcCombatant::moving`). `IsMoving(GetTarget())` answers from it;
    // unset, the question is refused as before.
    std::optional<bool> moving;
    // Its primary archetype as the client's `ECharacterClass` numbers it:
    // None 0, Ranger 1, Bard 2, Cleric 3, Fighter 4, Rogue 5, Summoner 6,
    // Tank 7, Mage 8 (archive client type layout;
    // `archetype_number`, the party frame's too). `GetPrimaryArchetype(GetTarget())`
    // answers from it -- Scorpion Focus's per-class tick. Unset, the question
    // is refused rather than answered "None": a creature view never sets it.
    std::optional<uint8_t> archetype;
    // Whether the actor carries the Boss tag (`ignores_crowd_control(npc.monster_definition)`,
    // `Character.Monster.Boss` protocol-ref): `BossIgnoreTags` (protocol-ref) and Boss crowd-control
    // application immunity (protocol-ref) refuse incoming effects on it.
    bool boss = false;
    // Whether the target is a creature/NPC (`view_of(NpcCombatant)` sets true; players keep false):
    // allows creature-cast endless encounter effects on other NPCs (e.g. Firebrand's
    // `ElderDragon_Fire_FlameMinion_UnderAbsorption` beam on Flame Minions) while keeping endless
    // creature debuffs strictly blocked on players.
    bool creature = false;
};

/// `ECharacterClass` for a class name ("Mage", any case), or 0 (None) for a
/// name that is no class.
inline uint8_t archetype_number(std::string_view name) {
    static constexpr std::string_view kClasses[] = {"Ranger", "Bard", "Cleric", "Fighter",
                                                    "Rogue", "Summoner", "Tank", "Mage"};
    for (uint8_t i = 0; i < 8; ++i) {
        const auto& cls = kClasses[i];
        if (cls.size() == name.size() &&
            std::equal(cls.begin(), cls.end(), name.begin(), [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
            }))
            return static_cast<uint8_t>(i + 1);
    }
    return 0;
}

/// The world an effect engine writes to: combatants by actor id, whatever
/// they are.
class IEffectWorld {
public:
    virtual ~IEffectWorld() = default;
    /// The combatant as an expression sees it, or nothing for an actor this
    /// world does not hold.
    virtual std::optional<EffectTargetView> view(uint64_t actor) const = 0;
    /// Whether `view` would answer for the actor, without building the view
    /// (its effects and stat closure): which world an actor belongs to.
    virtual bool has(uint64_t actor) const { return view(actor).has_value(); }
    /// Whether the actor is here and standing. A corpse takes no effects.
    virtual bool alive(uint64_t actor) const = 0;
    /// Moves one of the stats an effect keeps, and hands back what it now is.
    /// Additive, because that is what the records are; the bounds are the
    /// stat definition's own, passed in because the world reads no design
    /// data.
    virtual float move_stat(uint64_t actor, const std::string& stat, float by,
                            std::optional<float> low, std::optional<float> high) = 0;
    /// Puts an effect on by its stacking rule (`EffectHolder::hold`), and
    /// says what that took off, added and changed. Nothing for an actor
    /// this world does not hold, or a corpse.
    virtual HoldResult hold_effect(uint64_t actor, StatusEffect effect, const StackOrder& order = {}) = 0;
    /// Heals a living actor by an amount, up to its maximum, and hands back
    /// what it restored: a heal's Health magnitude, scaled, landing.
    virtual float restore(uint64_t actor, float amount) = 0;
    /// Every effect whose time is up, taken off.
    virtual std::vector<std::pair<uint64_t, StatusEffect>> expired(
        std::chrono::steady_clock::time_point now) = 0;
    /// Every effect whose own clock has come round.
    virtual std::vector<std::pair<uint64_t, StatusEffect>> due_ticks(
        std::chrono::steady_clock::time_point now) = 0;
};

/// The names of what stands on an actor now, one per entry: the before and
/// after of a landing's `[Ability]` line (net/ability_trace.h). Nothing for an
/// actor the world does not hold.
inline std::vector<std::string> effect_names(const IEffectWorld& world, uint64_t actor) {
    std::vector<std::string> out;
    if (const auto view = world.view(actor))
        for (const auto& effect : view->effects) out.push_back(effect.name);
    return out;
}

/// Several worlds behind one door: the mobs and the characters, each with
/// its own actor ids. An actor is asked of each in turn and belongs to the
/// first that knows it; the clocks are everyone's.
class CompositeEffectWorld : public IEffectWorld {
public:
    explicit CompositeEffectWorld(std::vector<IEffectWorld*> worlds) : worlds_(std::move(worlds)) {}
    std::optional<EffectTargetView> view(uint64_t actor) const override {
        for (auto* world : worlds_) if (auto found = world->view(actor)) return found;
        return std::nullopt;
    }
    bool has(uint64_t actor) const override {
        for (auto* world : worlds_) if (world->has(actor)) return true;
        return false;
    }
    // The owning world is found by `has`, not by building a view in each: a view copies the actor's effects and stat
    // tables, and these are asked per hit and per recipient (live 2026-11-22, 186 players).
    bool alive(uint64_t actor) const override {
        for (auto* world : worlds_) if (world->has(actor)) return world->alive(actor);
        return false;
    }
    float move_stat(uint64_t actor, const std::string& stat, float by,
                    std::optional<float> low, std::optional<float> high) override {
        for (auto* world : worlds_) if (world->has(actor)) return world->move_stat(actor, stat, by, low, high);
        return 0.0f;
    }
    HoldResult hold_effect(uint64_t actor, StatusEffect effect, const StackOrder& order = {}) override {
        for (auto* world : worlds_) if (world->has(actor)) return world->hold_effect(actor, std::move(effect), order);
        return {};
    }
    float restore(uint64_t actor, float amount) override {
        for (auto* world : worlds_) if (world->has(actor)) return world->restore(actor, amount);
        return 0.0f;
    }
    std::vector<std::pair<uint64_t, StatusEffect>> expired(std::chrono::steady_clock::time_point now) override {
        std::vector<std::pair<uint64_t, StatusEffect>> out;
        for (auto* world : worlds_) { auto some = world->expired(now); out.insert(out.end(), some.begin(), some.end()); }
        return out;
    }
    std::vector<std::pair<uint64_t, StatusEffect>> due_ticks(std::chrono::steady_clock::time_point now) override {
        std::vector<std::pair<uint64_t, StatusEffect>> out;
        for (auto* world : worlds_) { auto some = world->due_ticks(now); out.insert(out.end(), some.begin(), some.end()); }
        return out;
    }
private:
    std::vector<IEffectWorld*> worlds_;
};

}  // namespace aoc::world
