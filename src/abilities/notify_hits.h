#pragma once
// The hits one `AoCAnimNotify_AbilityHit` fires: its `HitKey` and its
// `AdditionalHitKeys` (docs/client type layout, UAoCAnimNotify_AbilityHit;
// design/ability-gates.json, `additional_keys`), each the hit record the
// ability's own `HitsIds` name for it (design/ability-hits.json).
//
// A landing applies its HitKey, and 55 abilities' notifies fire more keys
// than that (docs/open-defects.md, "an additional key lands nothing but a
// zone"). Retail lands and confirms them all: both Hoarfrost casts in the
// Mage rotation captures carry the spawn hit of its HitKey 2 beside the blow
// of its extra key 1, in one message. Each key is a record of its own, with
// its own requirement and its own targets (`EffectHit::targets`), so each is
// resolved strictly here -- a key the ability names no hit for
// (`Rogue_Stealth`'s 2), or whose record the effect export refuses by name
// (`cachedb_lingering.is_record_name`, `design generator`) and
// no row has been added back for, is left out rather than resolved to
// another hit, which is what the damage export's lookup does for a key it
// never read.
#include "abilities/ability_effect_catalog.h"
#include "abilities/ability_hit_catalog.h"
#include "abilities/damage_catalog.h"
#include "abilities/effect_record_catalog.h"
#include "abilities/timing_catalog.h"

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace aoc::abilities {

struct NotifyHit {
    int key = 0;
    const EffectHit* record = nullptr;
    // Whether the damage export deals a blow under this very key: the key was
    // read, and with a coefficient. Not the ability's first hit, which is
    // what `DamageCatalog::base_for` answers for a key it never read.
    bool damages = false;
};

/// Every key the notify fires, its HitKey first, each once and none of them
/// zero -- Magma Field's one notify 1, 2 and 3; the Amplifications' 1 and 1
/// once -- with the record the ability names for it.
inline std::vector<NotifyHit> notify_hits(uint64_t ability, const AbilityEvent& notify,
                                          const AbilityHitCatalog& hits,
                                          const EffectRecordCatalog& records,
                                          const DamageCatalog& damage) {
    std::vector<NotifyHit> out;
    const auto* keys = hits.find(ability);
    if (!keys) return out;
    std::vector<int> fired{notify.key};
    fired.insert(fired.end(), notify.also.begin(), notify.also.end());
    std::set<int> seen;
    for (const int key : fired) {
        if (!key || !seen.insert(key).second) continue;
        const auto named = keys->hits.find(key);
        if (named == keys->hits.end() || !named->second) continue;
        const auto* record = records.hit_by_id(named->second);
        if (!record) continue;
        out.push_back({key, record, damage.deals_damage(ability, key)});
    }
    return out;
}

/// Whether the ability names a record for this key at all, and that record
/// rules the enemy out: `ApplicableTargets` without the Enemy bit, a mask of
/// 0 (for nobody, `Mage_Hoarfrost_Spawn`) included, as much as Self alone
/// (`Bard_Song_Dissonance_Lament`, `_Lullaby`, `Bard_Dance_Passive_Power_Trigger`,
/// all 1). Checked before `DamageCatalog` ever gets a say, because its own
/// fallback for the notify's own key -- `base_for`, `record_name`, resolved
/// with no notion of who a key is for -- is what put those three on the
/// enemy for the same amount as the song's or dance's real blow, doubling
/// the landing the client draws (docs/open-defects.md).
///
/// A key the ability names no record for answers false, and so does a key
/// whose record is named Enemy: `Cleric_Condemn`'s key 1, `Rogue_ShadowCascade`'s,
/// `Summoner_Hex`'s, `_MassAffliction`'s, `_SpiritShred`'s and `Mage_Fissure`'s
/// all name a real record here, `ApplicableTargets` 2 like the rest -- this
/// only rules out Self, Ally or nobody, so it leaves all six to the rest of
/// `key_lands_bare`: five of them land bare under their own record
/// (`key_lands_own_effects`), and `Mage_Fissure`'s keeps `DamageCatalog`'s
/// fallback.
inline bool key_excludes_enemy(uint64_t ability, int key, const AbilityHitCatalog& hits,
                               const EffectRecordCatalog& records) {
    const auto* keys = hits.find(ability);
    if (!keys) return false;
    const auto named = keys->hits.find(key);
    if (named == keys->hits.end() || !named->second) return false;
    const auto* record = records.hit_by_id(named->second);
    return record && !(record->targets & ProjectileHit::kEnemy);
}

/// The id of the record the ability's own `HitsIds` names for a key,
/// straight off this export -- none of `DamageCatalog::hit_record`'s
/// fallback to a sibling key when this one names nothing. Zero for a key
/// the ability names no hit for.
inline uint64_t hit_record_id_for(uint64_t ability, int key, const AbilityHitCatalog& hits) {
    const auto* keys = hits.find(ability);
    if (!keys) return 0;
    const auto named = keys->hits.find(key);
    return named == keys->hits.end() ? 0 : named->second;
}

/// Whether every hit key this step fires, its extra keys and its windows
/// excludes enemies (`key_excludes_enemy`): an area sweep from the caster
/// then has nobody to strike, and the use belongs to the caster's own
/// landing. `Bard_Song_Serenade_AOE` is the shape: its four key-1 notifies
/// are `_Ally_AOE` (Self + Ally, the Bard's heal), key 6 and key 3 Self. Its
/// cone "caught 6" goblins, took the use, and the heal never ran -- no heal
/// line in all of Bard round 9 (emu-20260926-183616.log, 19:21:07-10), where
/// plain Serenade, with no cone, heals 38 a tick. A key that names no hit
/// record lands nothing on anybody and is passed over (Serenade AOE's extra
/// key 2); false for a step with no key that names one.
inline bool every_key_excludes_enemy(uint64_t ability, const AbilityTiming& played, const AbilityHitCatalog& hits,
                                     const EffectRecordCatalog& records) {
    bool any = false;
    // True when the key is for nobody or for no enemy; `any` counts the named ones.
    const auto excluded = [&](int key) {
        if (!hit_record_id_for(ability, key, hits)) return true;
        any = true;
        return key_excludes_enemy(ability, key, hits, records);
    };
    for (const auto& hit : played.hits) {
        if (!excluded(hit.key)) return false;
        for (const int also : hit.also)
            if (!excluded(also)) return false;
    }
    for (const auto& window : played.windows)
        if (!excluded(window.key)) return false;
    return any;
}

/// Whether an area sweep from the caster must leave the use to the caster's
/// own landing (`strike_self`): nothing the step fires is for an enemy
/// (`every_key_excludes_enemy`), and one of its keys has a landing on the
/// caster in the damage join that heals, as Serenade AOE's `_Ally_AOE`. Only
/// then is there something for `strike_self` to do; an ability whose keys
/// are all spawns or buffs (Magma Field, the Saga, the Stories) keeps the
/// sweep, so nothing falls through to the selected target instead.
inline bool sweep_leaves_use_to_caster(uint64_t ability, const AbilityTiming& played, const AbilityHitCatalog& hits,
                                       const EffectRecordCatalog& records, const DamageCatalog& damage) {
    if (!every_key_excludes_enemy(ability, played, hits, records)) return false;
    // A heal only: a self landing that only puts effects on is the extra
    // keys' business (`queue_self_extras`), which run whichever path took
    // the use.
    const auto heals = [&](int key) {
        const auto* landing = damage.self_landing(ability, key, 0);
        return landing && (landing->heals_health() || landing->heals_unread());
    };
    for (const auto& hit : played.hits)
        if (heals(hit.key)) return true;
    for (const auto& window : played.windows)
        if (heals(window.key)) return true;
    return false;
}

/// Whether the ability names a record for this key that moves no stat at
/// all -- applies only effects, the way `Mage_Blizzard_Chilled_Hit` applies
/// `Status_Chilled` and nothing else. On its own this is not a reason to
/// land the key for zero rather than `DamageCatalog::base_for`'s fallback:
/// `Mage_Fissure`'s key 1 answers true here too, and its only number is
/// that fallback. See `key_lands_bare`, below, for the rest of what decides
/// that.
inline bool key_moves_no_stat(uint64_t ability, int key, const AbilityHitCatalog& hits,
                              const EffectRecordCatalog& records) {
    const auto id = hit_record_id_for(ability, key, hits);
    if (!id) return false;
    const auto* record = records.hit_by_id(id);
    return record && record->stat_mods.empty();
}

/// Whether the ability opens a window, in any of its montages, under a
/// different key than `hit_key` for which the damage export reads a
/// positive coefficient -- the same test `NotifyHit::damages` uses, above.
/// `Mage_Blizzard`'s key-1 `Shard_Damage` window is one, beside its key-2
/// `Chilled_Hit` blows (design/ability-gates.json); `WeaponCombo_Ranged_Wand`'s
/// window keys 6 and 8 are the same shape, beside its steps 4, 6 and 7's
/// point hits. `hit_key` need not be a point hit's own key: `Tank_Charge`'s
/// key-1 window deals damage beside its own key-3 window
/// (`Tank_Charge_Knockback_Hit`), and `Summoner_Disintegrate`'s key-1 window
/// beside its own key-2 (`_Snare`) -- neither ability has a point hit at all
/// (docs/open-defects.md). `record` is null for an ability `TimingCatalog`
/// never read, which opens no window either.
inline bool has_paired_damage_window(uint64_t ability, int hit_key, const AbilityTiming* record,
                                     const DamageCatalog& damage) {
    if (!record) return false;
    const auto opens_it = [&](const auto& timing) {  // the record and each of its steps
        for (const auto& window : timing.windows)
            if (window.key != hit_key && damage.deals_damage(ability, window.key)) return true;
        return false;
    };
    if (opens_it(*record)) return true;
    for (const auto& step : record->steps)
        if (opens_it(step)) return true;
    return false;
}

/// Whether this window key lands bare under its own record and walks its own
/// recursion straight back into a real, keyed, Health-moving hit of the
/// ability's own -- `Mage_PrismaticBeam`'s key 11,
/// `Mage_PrismaticBeam_Recurse` (0x5429e63bb1c900c6,
/// design/effect-records.json), which is never itself confirmed
/// on the wire: one cast in `pcaps/mage_combat_ability_rotation.zip ->
/// aoc_mage_ability_rotation_lightning_prismatic_beam.pcap` confirms nine
/// `_Dmg` (0x5429e62bd8a80036) hits about 0.34 s apart, five of them carrying
/// `_Lightning_Status`, and `..._arcane_circle_prismatic_fire.pcap` confirms
/// ten `_Dmg` ticks with `_Fire_Status` on every one -- never a confirmation
/// of `_Recurse` itself, which moves no stat of its own (offline probe
/// 2026-09-25, docs/mage-pass.md).
///
/// `key_lands_effects_only`'s own "no key of the ability's reaches Self"
/// guard keeps key 11 out on its own, the same as it keeps `Ranger_Thorns`'s
/// key 4 out: the beam's key 1, `Mage_PrismaticBeam_Arcane_Mana`, is
/// `ApplicableTargets` 3, Self and Enemy. This is what lets it through
/// regardless, and only it: `Mage_Slumber`'s key 1 lands bare through
/// `key_lands_effects_only` instead (it recurses into `Mage_Slumber_Aoe`,
/// which applies `Status_Incapacitated` and deals none of the ability's own),
/// and `Mage_Blizzard`'s key 2 (`Chilled_Hit`) through
/// `has_paired_damage_window` (a different key's window carries the number;
/// itself fires nothing in turn) -- neither of their own recursions reaches a
/// real Health hit of the ability's own.
///
/// The shared tail of `key_recurses_into_own_damage` and
/// `point_key_recurses_into_own_damage`, once each has decided the key is a
/// window or a point hit: it moves no stat of its own and does not exclude
/// the enemy, and some `recursive` link of its own record names a hit the
/// ability carries a key for (`DamageCatalog::key_of_hit`), read, with a
/// positive coefficient (`base_for`) -- which `DamageCatalog::load` only ever
/// fills for a hit that is both for the enemy and Health-moving (or unstated),
/// so this does not also have to ask `targets` or `moves_no_health` of the
/// linked hit itself.
inline bool recurses_into_own_damage(uint64_t ability_id, int hit_key, const AbilityHitCatalog& hits,
                                     const EffectRecordCatalog& records, const DamageCatalog& damage) {
    if (!key_moves_no_stat(ability_id, hit_key, hits, records)
        || key_excludes_enemy(ability_id, hit_key, hits, records))
        return false;
    const auto* own = records.hit_by_id(hit_record_id_for(ability_id, hit_key, hits));
    if (!own) return false;
    for (const auto& link : own->recursive) {
        const auto key = damage.key_of_hit(ability_id, link.hit_id);
        if (key > 0 && damage.read(ability_id, key) && damage.base_for(ability_id, key) > 0) return true;
    }
    return false;
}

/// True only when: the key is unread by `DamageCatalog` (`!damage.read`,
/// same test `key_lands_bare`'s own first clause uses); it is a `hit_windows`
/// key of the ability's timing record or of one of its steps (the beam's real
/// damage is in its windows, not its point `hits` -- `AbilityTiming`'s own
/// comment above `arrivals`); and `recurses_into_own_damage` holds for it.
inline bool key_recurses_into_own_damage(uint64_t ability_id, int hit_key, const AbilityHitCatalog& hits,
                                         const EffectRecordCatalog& records, const DamageCatalog& damage,
                                         const AbilityTiming* record) {
    if (hit_key == 0 || damage.read(ability_id, hit_key) || !record) return false;
    const auto opens_the_key = [&](const auto& timing) {
        for (const auto& window : timing.windows)
            if (window.key == hit_key) return true;
        return false;
    };
    bool windowed = opens_the_key(*record);
    if (!windowed)
        for (const auto& step : record->steps)
            if (opens_the_key(step)) { windowed = true; break; }
    if (!windowed) return false;
    return recurses_into_own_damage(ability_id, hit_key, hits, records, damage);
}

/// Same shape as `key_recurses_into_own_damage`, for a key fired as one of
/// the timing record's (or a step's) point `hits` rather than a `hit_windows`
/// key -- Chain Lightning's key 8, `Mage_ChainLightning_Secondary`: Staggered-
/// and Earth-passive-gated, no `stat_mods` of its own, recursing into
/// `_Secondary_2` (base 1.25, ability-damage.json). Without this,
/// key 8 fell to `DamageCatalog`'s fallback for an unread key -- key 1's own
/// number -- and its recursion walked key 1's record instead of its own
/// (docs/open-defects.md; live round 11, gm-8, 89 confirmed as
/// `Mage_ChainLightning_Hit` via `own_hit_record`'s fallback).
inline bool point_key_recurses_into_own_damage(uint64_t ability_id, int hit_key, const AbilityHitCatalog& hits,
                                               const EffectRecordCatalog& records, const DamageCatalog& damage,
                                               const AbilityTiming* record) {
    if (hit_key == 0 || damage.read(ability_id, hit_key) || !record) return false;
    const auto fires_the_key = [&](const auto& timing) {
        for (const auto& point : timing.hits)
            if (point.key == hit_key) return true;
        return false;
    };
    bool pointed = fires_the_key(*record);
    if (!pointed)
        for (const auto& step : record->steps)
            if (fires_the_key(step)) { pointed = true; break; }
    if (!pointed) return false;
    // Only a key behind its own requirement (Chain Lightning's key 8: the
    // Earth passive and a Staggered target). An ungated one such as
    // Mage_Fissure's key 1 keeps its fallback landing, as reviewed before.
    const auto* own = records.hit_by_id(hit_record_id_for(ability_id, hit_key, hits));
    if (!own || own->requirement.empty()) return false;
    return recurses_into_own_damage(ability_id, hit_key, hits, records, damage);
}

/// Whether a recursive link's own shape already limits it to (at most) one
/// landing per use, the way `Rogue_AdvantageRemove`'s `max_global "1"` on
/// `Default_Self` does (design/effect-records.json, reached from
/// `Rogue_Backstab`'s own recursion, ~69805-69811) or the way Chain
/// Lightning's own jump does -- `Mage_ChainLightning_Hit`'s caps 1/1/6
/// (design/effect-records.json) into a real 1250 cm sphere,
/// `Mage_ChainLightning_Targeting_Recursive` (design/ability-targeting.json,
/// non-empty `volumes`). Both are true, so a caller may trust
/// the existing once-per-use default rather than resetting it every tick.
///
/// `record` is the *containing* hit -- the one whose own `.recursive` this
/// link came off, `Mage_PrismaticBeam_Recurse` for its own five links, not
/// `Mage_EE_Lightning_Damage_Bounce` for the one `_Lightning_Status` names:
/// that one does carry `caps` of its own (design/effect-records.json),
/// and the answer here is false all the same, because the
/// record asked is `Mage_PrismaticBeam_Lightning_Status`, which carries none
/// (~59685-59700). False only when the containing record has no `caps` of
/// its own, `has_area` is false and `targeting` is not `Default_Self`: the
/// five `_Recurse` links (`Mage_PrismaticBeam_Recurse` itself carries no
/// `caps`, design/effect-records.json) and `_Lightning_Status`'s
/// own link -- exactly the shape the beam's tick needs to bypass the
/// in-house once-per-target default (docs/mage-pass.md, "Round 7";
/// docs/open-defects.md, "A hit with no per-target cap strikes each
/// target once").
inline bool implicit_once_per_use(const EffectHit& record, bool has_area, const std::string& targeting) {
    return record.caps.any() || has_area || targeting == "Default_Self";
}

/// Whether a recursive `next` lands for every landing of its parent rather
/// than once per use: a `Default_Self` gate that names no `caps` and only
/// moves cooldowns. Each of a Barrage's arrows fires `Ranger_Barrage_CDR`
/// (design/effect-records.json, no `caps`), 0.1 s off Barrage for a Bleeding
/// target and 0.2 s for a Hemorrhaging one; held to once per use, a 15-arrow
/// Barrage took 0.1 s at most (#1765). It recurses into nothing, so no chain
/// can re-strike its origin.
inline bool lands_per_parent_landing(const EffectHit& next, const std::string& targeting) {
    if (next.caps.any() || !next.effects.empty() || !next.self_effects.empty()
        || !next.stat_mods.empty() || !next.recursive.empty())
        return false;
    if (targeting == "Default_Self")
        return !next.modify_cooldowns.empty() && next.removes.empty() && next.modifies.empty();
    // #2017: a pure `Default_Recursive` dispel gate (e.g., Bard_Dance_Nimble_Dispel_Debuff / _CC)
    // fires on every parent tick for every ally reached, not once across the entire cast.
    if (targeting == "Default_Recursive")
        return (!next.removal_filter.empty() || !next.removes.empty()) && next.modify_cooldowns.empty() && next.modifies.empty();
    return false;
}

/// Whether a key lands bare because its own record puts effects on the enemy
/// or recurses into a hit that does, with no damage row for the ability
/// anywhere in the export -- not a sibling key's window carrying the number
/// (`has_paired_damage_window`'s shape above), an ability the damage export
/// never names once. Live 2026-09-25: `Mage_Slumber` was paid, played out
/// and nothing landed, because `key_lands_bare` asked only for a paired
/// window and never looked at this key's own `recursive` (docs/mage-pass.md
/// "Round 4", docs/ability-audit.md pattern b). Its key 1 resolves to
/// `Mage_Slumber`, `ApplicableTargets` Enemy, no `stat_mods`, that recurses
/// into `Mage_Slumber_Aoe`, which puts on `Status_Incapacitated` -- the sleep
/// the cast is for.
///
/// Excluded: an ability the damage join names anywhere at all
/// (`DamageCatalog::in_join`, not `damages()` -- a projectile-only ability
/// such as `Rogue_Caltrops` is in the join by its projectile's row, never
/// its own key's, and `damages()` alone would have missed that and landed
/// this key bare on top of the projectile's own blow); a record that
/// includes Self alongside Enemy, or Self alone (`Rogue_Adrenaline`'s, which
/// puts its own effect on the caster and nothing else); an ability with any
/// other key of its own that reaches Self (`Ranger_Thorns`'s key 1, the buff
/// the cast is for; `Mage-A1_DrainEssence`, `Ranger_Stalk`,
/// `Summoner_Pet_Guardian_Taunt`) -- all of those keep going through
/// `strike_self`, conservatively, rather than losing that half here; a
/// record with a `stat_mods` of its own, which is `DamageCatalog`'s to read,
/// not this predicate's. Not excluded, since 2026-09-26: a Self record that
/// is inert -- puts nothing on and fires nothing of its own -- see the guard
/// below, `Bard_Dance_Mesmerizing`.
inline bool key_lands_effects_only(uint64_t ability_id, int hit_key, const AbilityHitCatalog& hits,
                                   const EffectRecordCatalog& records, const DamageCatalog& damage) {
    if (hit_key == 0 || damage.in_join(ability_id)) return false;
    if (!key_moves_no_stat(ability_id, hit_key, hits, records)
        || key_excludes_enemy(ability_id, hit_key, hits, records))
        return false;
    const auto* record = records.hit_by_id(hit_record_id_for(ability_id, hit_key, hits));
    // What the caster puts on itself when this lands counts too: Shadowstep's
    // only key, `Rogue_ShadowStep_Target` (Enemy, no stat_mods), has nothing
    // for the enemy and one `EffectsAppliedToSelf`, `Rogue_Advantage`, behind
    // its own distance requirement -- and nothing landed (Rogue round 1).
    if (!record || (record->effects.empty() && record->self_effects.empty() && record->recursive.empty()))
        return false;
    // Conservative: an ability with any key of its own that reaches Self --
    // this one included -- keeps that half going through `strike_self`, same
    // as today; this key only lands bare when no key of the ability's does.
    //
    // Excepted, since 2026-09-26 (issue #21): a Self record that is inert --
    // empty `effects`, `self_effects`, `stat_mods` and `recursive` --
    // because it can never be the "half" this guard exists to protect: it
    // puts nothing on the caster for `strike_self` to land in the first
    // place. `Bard_Dance_Mesmerizing` (0x5429e5cb4e9009a2,
    // design/ability-hits.json) named nothing else at all: its key
    // 1, `Bard_Dance_Passive_Energy_Trigger` (0x5429e5d89b0c1ef3,
    // design/effect-records.json), carries only its own
    // skill-purchased `requirement`; its key 3,
    // `Bard_Dance_Passive_Power_Trigger` (0x5429e6ce3a060066,
    // design/effect-records.json), carries a `removes` of its
    // own (`Bard_Flourish_Power`) and nothing else. `removes` does not count
    // as doing something for this guard: the ability is outside the damage
    // join (the `in_join` check above), so `DamageCatalog::self_landing` --
    // the one thing `strike_self` asks before it lands anything -- reads
    // `own_hits_`, which `DamageCatalog::load` only ever fills from an
    // ability's own row in `ability-damage.json`, and an ability the join
    // never named has no such row and so no `own_hits_` at all. `strike_self`
    // was never going to land either trigger's `removes`, so excluding them
    // here loses nothing, and the ability's real key 2,
    // `Bard_Dance_Mesmerizing_Hit` (0x5429e5cb5b3a0d9f,
    // design/effect-records.json, `Status_Incapacitated` and
    // `Status_Stunned`, `ApplicableTargets` 2), lands bare instead of
    // nothing. A Self record with real effects -- `Ranger_Thorns`'s key 1 --
    // still blocks, same as before this exception.
    const auto* keys = hits.find(ability_id);
    if (keys)
        for (const auto& entry : keys->hits) {
            const auto* other = records.hit_by_id(entry.second);
            if (!other || !(other->targets & ProjectileHit::kSelf)) continue;
            if (other->effects.empty() && other->self_effects.empty()
                && other->stat_mods.empty() && other->recursive.empty())
                continue;
            return false;
        }
    return true;
}

/// Whether a key the montage fires lands bare under its own record because
/// its own record is a debuff and nothing else -- no `stat_mods`, effects to
/// put on the enemy -- while every number the damage join carries for the
/// ability belongs to a key the montage never fires: a detonation, an
/// effect's own tick, a skill-gated rider. `DamageCatalog::base_for` and
/// `hit_record` lend an unread key the ability's first joined entry
/// (`DamageCatalog::pick`), and for this shape that entry is not this
/// landing's at all: it is a hit that lands some other way, later.
///
/// Retail lands these keys bare, under their own record (bug #13,
/// 2026-10-09: "Cleric Condemn has no effect"). In
/// `ASH  CAPS/Archtype/Cleric/Cleric 2nd & 3rd Skill Block/Condemn`,
/// `condemn_incapacitated.pcap` confirms one `Cleric_Condemn_Hit` with no
/// StatMods, 1.9 s after the trigger, and
/// the same packet carries `Status_Incapacitated` and the `General_Stun`
/// crowd-control record; `condemn_stunned.pcap` (Judgment, then Smite's
/// `Status_Conflagrating`, then Condemn) confirms the same bare hit beside
/// `Status_Stunned`. The Summoner's rotation captures
/// (`ASH  CAPS/Archtype/summoner/summoner_and_pet_kit_with_combos`) are the
/// same shape: `aoc_summoner_ability_rotation_hex.pcap` confirms
/// `Summoner_Hex` bare and its only damage is `Summoner_Hex_Detonate`'s,
/// 25 s later; `..._spirit_shred.pcap` confirms `Summoner_SpiritShred` bare
/// and then its `_Damage` ticks every 2 s. The server lent all of them the
/// joined key's number and record instead: Condemn hit for
/// `Cleric_Condemn_Infernal`'s 0.5 under Infernal's record, whose own
/// skill-gated requirement then refused its effects, so neither
/// `Status_Incapacitated` nor `Status_Stunned` -- `Cleric_Condemn_Hit`'s two
/// applications, picked by `GetEffectCount(GetTarget(), Status_Conflagrating)`
/// -- ever went on (docs/open-defects.md).
///
/// True only when all of these hold:
/// - the join never read the key (`!damage.read`), its own record moves no
///   stat (`key_moves_no_stat`), is for the enemy (`!key_excludes_enemy`)
///   and puts at least one effect on: a record that only recurses --
///   `Mage_Fissure_Hit_Recursive`, Fissure's key 1 -- is not this shape and
///   keeps its fallback;
/// - `record` (the ability's montage timing; false when there is none) fires
///   the key itself, as a point hit, an extra key or a window;
/// - the join carries rows of the ability's own (`damage.read` on an
///   `own_hits` row: `DamageCatalog::add_ability_hits` adds every key of
///   `ability-hits.json` to `own_hits` on the server, Condemn's key 1
///   included, and none of those is a row the join read), and the montage
///   fires none of them -- so a paired window (`has_paired_damage_window`,
///   Blizzard's key-1 `Shard_Damage`) and every montage that lands its own
///   joined blow stay as they are, and an ability only a projectile row puts
///   in the join (`Rogue_Caltrops`) has no own rows to ask;
/// - no key the montage fires, this one included, reaches the caster with
///   something to put on, the same guard `key_lands_effects_only` keeps over
///   the ability's whole `HitsIds` -- here only over what the montage
///   fires, because a key nothing fires never lands through `strike_self`
///   either: `Summoner_Hex_Reset`, Hex's Self key 3, is reached only from
///   `_Detonate`'s own recursion.
///
/// Over this export that is five keys, all key 1 (pinned by
/// test_notify_hits.cpp): `Cleric_Condemn`, `Summoner_Hex`,
/// `Summoner_MassAffliction` (its DoT and `Status_Weakened`),
/// `Summoner_SpiritShred` (its DoT) and `Rogue_ShadowCascade` (its mark).
inline bool key_lands_own_effects(uint64_t ability_id, int hit_key, const AbilityHitCatalog& hits,
                                  const EffectRecordCatalog& records, const DamageCatalog& damage,
                                  const AbilityTiming* record) {
    if (hit_key == 0 || !record || damage.read(ability_id, hit_key)) return false;
    if (!key_moves_no_stat(ability_id, hit_key, hits, records)
        || key_excludes_enemy(ability_id, hit_key, hits, records))
        return false;
    const auto* own = records.hit_by_id(hit_record_id_for(ability_id, hit_key, hits));
    if (!own || own->effects.empty()) return false;
    // Every key the montage fires, in the record and in each of its steps.
    std::set<int> fired;
    const auto collect = [&](const auto& timing) {
        for (const auto& point : timing.hits) {
            fired.insert(point.key);
            fired.insert(point.also.begin(), point.also.end());
        }
        for (const auto& window : timing.windows) fired.insert(window.key);
    };
    collect(*record);
    for (const auto& step : record->steps) collect(step);
    if (!fired.count(hit_key)) return false;
    // The join's own rows, and that the montage lands none of them itself.
    bool joined = false;
    for (const auto& row : damage.own_hits(ability_id)) {
        if (!damage.read(ability_id, row.key)) continue;   // adopted from ability-hits.json, not read
        if (fired.count(row.key)) return false;
        joined = true;
    }
    if (!joined) return false;
    for (const int key : fired) {
        const auto* other = records.hit_by_id(hit_record_id_for(ability_id, key, hits));
        if (!other || !(other->targets & ProjectileHit::kSelf)) continue;
        if (other->effects.empty() && other->self_effects.empty()
            && other->stat_mods.empty() && other->recursive.empty())
            continue;
        return false;
    }
    return true;
}

/// Whether a key the montage fires lands bare under its own record because
/// the only other keys of the ability that reach the caster are ones the
/// caster's own landing carries by itself: `Fighter_BattleCry` (issue #794).
/// Its key 2, `Fighter_BattleCry_Enemy` (Enemy, Weakened and Demoralized, no
/// `stat_mods`), is fired beside key 1, `Fighter_BattleCry_Ally` (Self +
/// Party, Riled, recursing into Momentum on the caster). That Self key has
/// real content, so `key_lands_effects_only`'s guard ("any key of the
/// ability's that reaches Self") refused key 2: the cast paid, animated, set
/// its cooldown and put nothing on the enemy. The guard exists so the Self
/// half is not lost; `GameServer::strike_self` runs for every use whichever
/// path struck the enemy, and lands each Self key the damage catalog has a
/// row for (`DamageCatalog::self_landing`, filled from ability-hits.json by
/// `add_ability_hits`), so that half is not lost here.
///
/// True when: the ability is outside the damage join (`!in_join`), the key is
/// unread by it, the montage fires the key, its record is for the enemy alone
/// with effects and no `stat_mods`, and every key the montage fires that
/// reaches Self either does nothing at all, or is a group buff (Self + Party,
/// never Enemy) that `self_landing` has a row for. Any other Self key with real
/// content (`Ranger_Thorns` key 1, `Mage-A1_DrainEssence`, `Mage__Torrent`,
/// the pets' Taunt) still keeps the key out: those were not looked at, and a
/// census in test_notify_hits.cpp pins that only Battle Cry is let through.
/// Keys the montage never fires (`Fighter_BattleCry_Momentum_2`, a rider of the
/// recursion) are not asked: nothing lands them through the cast.
inline bool key_lands_beside_own_self_landing(uint64_t ability_id, int hit_key, const AbilityHitCatalog& hits,
                                              const EffectRecordCatalog& records, const DamageCatalog& damage,
                                              const AbilityTiming* record) {
    if (hit_key == 0 || !record || damage.in_join(ability_id) || damage.read(ability_id, hit_key)) return false;
    if (!key_moves_no_stat(ability_id, hit_key, hits, records)
        || key_excludes_enemy(ability_id, hit_key, hits, records))
        return false;
    const auto* own = records.hit_by_id(hit_record_id_for(ability_id, hit_key, hits));
    if (!own || own->targets != ProjectileHit::kEnemy || own->effects.empty()) return false;
    constexpr uint8_t kParty = 8;   // world/relationships.h `affected_target::kParty`
    std::set<int> fired;
    const auto collect = [&](const auto& timing) {
        for (const auto& point : timing.hits) {
            fired.insert(point.key);
            fired.insert(point.also.begin(), point.also.end());
        }
        for (const auto& window : timing.windows) fired.insert(window.key);
    };
    collect(*record);
    for (const auto& step : record->steps) collect(step);
    if (!fired.count(hit_key)) return false;
    bool beside = false;
    for (const int key : fired) {
        if (key == hit_key) continue;
        const auto* other = records.hit_by_id(hit_record_id_for(ability_id, key, hits));
        if (!other || !(other->targets & ProjectileHit::kSelf)) continue;
        if (other->effects.empty() && other->self_effects.empty()
            && other->stat_mods.empty() && other->recursive.empty())
            continue;
        if ((other->targets & ProjectileHit::kEnemy) || !(other->targets & kParty)
            || !damage.self_landing(ability_id, key, 0))
            return false;
        beside = true;
    }
    return beside;
}

/// Whether a point key the montage fires lands bare under its own record
/// because every step that fires it also fires a key with damage of its own:
/// then the cast refuses it a loan (`GameServer::lending_for`, `may_borrow`
/// false), it prices at zero, and without this nothing claimed it and the
/// landing was dropped without a word. `Rogue_AcrobaticStrike`'s key 2,
/// `Rogue_AcrobaticStrike_Initial` at 0.000 s (OffBalance, and the recursion
/// whose `Rogue_Facing` gate puts `Rogue_Advantage` on the caster), beside
/// key 1's three blows: "4 x 4 damage" and only "2 of 4" to "4 of 4" landed
/// (Rogue round 1, 18:18:37). The key's own record must reach the enemy only,
/// move no stat, be unread by the damage join and carry something to land --
/// effects, caster effects or a recursion. A key that would borrow (no own
/// damage beside it) keeps its loan: this never zeroes a number.
inline bool key_lands_beside_own_damage(uint64_t ability, int hit_key, const AbilityHitCatalog& hits,
                                        const EffectRecordCatalog& records, const DamageCatalog& damage,
                                        const AbilityTiming* record) {
    if (hit_key == 0 || !record || damage.read(ability, hit_key)) return false;
    if (!key_moves_no_stat(ability, hit_key, hits, records) || key_excludes_enemy(ability, hit_key, hits, records))
        return false;
    const auto* own = records.hit_by_id(hit_record_id_for(ability, hit_key, hits));
    if (!own || (own->targets & ProjectileHit::kSelf)) return false;
    if (own->effects.empty() && own->self_effects.empty() && own->recursive.empty()) return false;
    const auto damages = [&](int key) {
        return key != hit_key && (damage.deals_damage(ability, key)
                                  || !damage.formula_for(ability, key, false).empty());
    };
    bool fired = false;
    const auto step_ok = [&](const auto& timing) {
        bool here = false, beside = false;
        for (const auto& point : timing.hits) {
            if (point.key == hit_key) here = true;
            else if (damages(point.key)) beside = true;
        }
        for (const auto& window : timing.windows)
            if (damages(window.key)) beside = true;
        if (!here) return true;
        fired = true;
        return beside;
    };
    if (!step_ok(*record)) return false;
    for (const auto& step : record->steps)
        if (!step_ok(step)) return false;
    return fired;
}

/// Whether a key lands with none of its own damage because a window
/// elsewhere in the same montage already carries it, rather than through
/// `DamageCatalog::base_for`'s fallback to a sibling key's number: the
/// damage export never carried a row for this key at all, its own record
/// moves no stat, and the montage opens a window under a different key that
/// does deal damage. Nothing here asks whether `hit_key` is a point hit's
/// own or a window's: `Mage_Blizzard`'s key 2, beside its key-1
/// `Shard_Damage` window, is the shape this was built for, and
/// `WeaponCombo_Ranged_Wand`'s steps 4, 6 and 7 are shaped the same way --
/// all four point hits. `Tank_Charge`'s key 3 and `Summoner_Disintegrate`'s
/// key 2 answer for the identical reason with no point hit in the montage at
/// all, each its own `hit_windows` entry beside a different key's damaging
/// one: `Tank_Charge_Knockback_Hit`'s stagger and `Summoner_Disintegrate_Snare`'s
/// snare are their own records, not a second helping of the coefficient beside them
/// (docs/open-defects.md, `test_notify_hits.cpp`). A key with no stat_mods
/// and no paired window does not land bare on that account. A three-way
/// review of the first version of this fix found it zeroing six of them --
/// `Cleric_Condemn`'s, `Summoner_Hex`'s, `_MassAffliction`'s,
/// `_SpiritShred`'s, `Rogue_ShadowCascade`'s and `Mage_Fissure`'s -- and they
/// kept the fallback, with no capture either way. The protocol observations since
/// say otherwise for the first five, which land bare through
/// `key_lands_own_effects`, above (bug #13); `Mage_Fissure`'s key 1, which
/// only recurses, still keeps the fallback (docs/open-defects.md).
/// `key_lands_bare` also lands a key through `key_lands_effects_only`, above, when there is no
/// paired window at all but the key's own record reaches the enemy on
/// nothing but effects and recursion; and through
/// `point_key_recurses_into_own_damage`, a point key whose own record
/// recurses into the ability's real damage the way a window key can
/// (`key_recurses_into_own_damage`) -- Chain Lightning's key 8.
inline bool key_lands_bare(uint64_t ability, int hit_key, const AbilityHitCatalog& hits,
                           const EffectRecordCatalog& records, const DamageCatalog& damage,
                           const AbilityTiming* record) {
    return (hit_key != 0 && !damage.read(ability, hit_key)
        && key_moves_no_stat(ability, hit_key, hits, records)
        && has_paired_damage_window(ability, hit_key, record, damage))
        || key_lands_effects_only(ability, hit_key, hits, records, damage)
        || key_lands_own_effects(ability, hit_key, hits, records, damage, record)
        || key_lands_beside_own_self_landing(ability, hit_key, hits, records, damage, record)
        || key_lands_beside_own_damage(ability, hit_key, hits, records, damage, record)
        || key_recurses_into_own_damage(ability, hit_key, hits, records, damage, record)
        || point_key_recurses_into_own_damage(ability, hit_key, hits, records, damage, record);
}

/// The hit record a landing of the ability's own key is confirmed under and
/// puts its effects on from (`GameServer::own_hit_record`): the key's own
/// `HitsIds` record when it lands bare (`key_lands_bare`), otherwise what
/// `DamageCatalog::hit_record` picks -- the key's joined row, or the
/// ability's first for a key the join never read. Bare, `Cleric_Condemn`'s
/// key 1 is `Cleric_Condemn_Hit`, whose two applications are the
/// incapacitate and the stun; borrowed, it was `Cleric_Condemn_Infernal`.
inline uint64_t landing_hit_record(uint64_t ability, int hit_key, const AbilityHitCatalog& hits,
                                   const EffectRecordCatalog& records, const DamageCatalog& damage,
                                   const AbilityTiming* record) {
    if (key_lands_bare(ability, hit_key, hits, records, damage, record))
        return hit_record_id_for(ability, hit_key, hits);
    return damage.hit_record(ability, hit_key);
}

/// The hit record whose caps bind a landing of the ability's own key, which
/// is what `strike_volume`, `strike_active_target` and `land_sweep` read
/// MaxTargets and MaxHitsGlobally off (`GameServer::capping_hit_record`):
/// the record the key lands under (`landing_hit_record`) where it names one
/// of the two, otherwise the record `HitsIds` names for the key
/// (`hit_record_id_for`), and the landing record again where neither does.
/// Null for a key that lands under no record.
///
/// The landing record first: it is the hit that is confirmed and whose
/// effects go on. `Summoner_SoulFlare` lands under key 0, which `HitsIds`
/// names nothing for, as `Summoner_SoulFlare_Damage` and its five;
/// `Mage_Elemental_Empowerment`'s key 1 (`Mage_EE_Remove` by `HitsIds`)
/// lands as `Mage_EE_Ice_Damage` and its three; `Mage__ArcaneBeam`'s key 1
/// as `Mage_ArcaneBeam_Tick` and its one. The `HitsIds` record only where
/// the landing one names no cap: `Ranger_BearTrap`'s key 4 is
/// `Ranger_BearTrap_ImpactHit_Base`, MaxHitsGlobally 1, and lands as
/// `Ranger_BearTrap_TripHit`, which names none -- read off the landing
/// record alone, a Bear Trap caught every enemy in its volume -- and the
/// two weapon combos' key 6, `Weapon_2H_Sword_Proc6_Hit` with its one, land
/// as `WeaponCombo_Sword_2H_Hit1`.
///
/// This is this server's choice, not a reading of retail: nothing we hold
/// says which record's cap binds where the two differ. The rule is the
/// landing record's caps, else those of the record `HitsIds` names, where the
/// walks read every cap before they asked the landing: no key that had a cap
/// loses it. Only the two caps `hit_target_cap` reads (volume_sweep.h)
/// decide: a record with a MaxHitsPerTarget alone names no cap here. The data
/// is in test_notify_hits.cpp.
inline const EffectHit* capping_hit_record(uint64_t ability, int hit_key, const AbilityHitCatalog& hits,
                                           const EffectRecordCatalog& records, const DamageCatalog& damage,
                                           const AbilityTiming* record) {
    const auto names_a_cap = [](const EffectHit* hit) {
        return hit && (!hit->caps.max_targets.empty() || !hit->caps.max_global.empty());
    };
    const auto* landing = records.hit_by_id(landing_hit_record(ability, hit_key, hits, records, damage, record));
    if (names_a_cap(landing)) return landing;
    const auto* named = records.hit_by_id(hit_record_id_for(ability, hit_key, hits));
    return names_a_cap(named) ? named : landing;
}

/// The notify's extra keys that land on the enemy its HitKey struck, beside
/// that landing: `Rogue_Thump`'s 6, the daze; `Mage_Hoarfrost`'s 1, its blow
/// -- its own HitKey 2 is `Mage_Hoarfrost_Spawn`, which `key_excludes_enemy`
/// now keeps off the enemy outright, so nothing here has to guess whether
/// the primary landing already claimed this record first. Left out:
/// - a key for nobody (`ApplicableTargets` 0, Magma Field's spawn hits) or
///   for the caster alone;
/// - one whose record moves a stat under a key the damage export never
///   read: what it deals is unknown, not nothing (damage_catalog.h), and
///   landed as a hit that moves nothing it would be confirmed as one.
inline std::vector<NotifyHit> enemy_extras(uint64_t ability, const AbilityEvent& notify,
                                           const AbilityHitCatalog& hits,
                                           const EffectRecordCatalog& records,
                                           const DamageCatalog& damage) {
    std::vector<NotifyHit> out;
    for (const auto& hit : notify_hits(ability, notify, hits, records, damage)) {
        if (hit.key == notify.key || !(hit.record->targets & ProjectileHit::kEnemy)) continue;
        if (!hit.record->stat_mods.empty() && !damage.read(ability, hit.key)) continue;
        out.push_back(hit);
    }
    return out;
}

/// The notify's extra keys that put an effect on the caster, whatever took
/// the use: `Bard_AddResonance`, a stack of `Bard_Resonance` for each dance
/// and song that fires it and seven for the Saga's third step -- beside the
/// stack the ResonantWeapon passive's reaction already adds when any of them
/// is used (design/effect-reactions.json, `Bard_ResonantWeapon_Resonance`);
/// both are the data's, and whether retail counts both is not captured --
/// and Serenade's `Bard_Song_Serenade_Spirited`, a shield on a Bard who
/// bought its skill. Only a record for the caster and not the enemy
/// (`enemy_extras` has those) that puts effects on and does nothing else: no
/// stat moved, no hit fired in turn, nothing taken off or changed. The rest
/// -- the songs' Dissonance, which fires at allies; Umbral Cloak's stealth,
/// which takes off the Advantage its cast puts on -- is open (docs/open-defects.md).
/// A cooldown-only extra is also a landing: the dances' Energy trigger
/// carries ModifyCooldownsIds rather than an effect (design/effect-records.json,
/// Bard_Dance_Passive_Energy_Trigger). Its purchase gate stays at landing.
inline std::vector<NotifyHit> self_extras(uint64_t ability, const AbilityEvent& notify,
                                          const AbilityHitCatalog& hits,
                                          const EffectRecordCatalog& records,
                                          const DamageCatalog& damage) {
    std::vector<NotifyHit> out;
    for (const auto& hit : notify_hits(ability, notify, hits, records, damage)) {
        const auto& record = *hit.record;
        if (hit.key == notify.key || !(record.targets & ProjectileHit::kSelf)
            || (record.targets & ProjectileHit::kEnemy))
            continue;
        const bool cooldown_only = !record.modify_cooldowns.empty() && record.effects.empty()
            && record.self_effects.empty() && record.projectiles.empty() && record.input_terms.empty()
            && record.progress_modifiers.empty() && record.resurrect.empty() && !record.resurrect_id;
        if ((record.effects.empty() && !cooldown_only) || !record.stat_mods.empty() || !record.recursive.empty()
            || !record.removes.empty() || !record.modifies.empty())
            continue;
        out.push_back(hit);
    }
    return out;
}

/// The notify's keys -- its own HitKey or one of its additional ones -- that
/// gate a recursion from the caster onto the enemy: excluded from the enemy
/// by their own record (`key_excludes_enemy`), yet firing a hit in turn
/// (`EffectHit::recursive`) that is itself for the enemy.
/// `Tank_TremoringBellow`'s one key, 1, is `Tank_TremoringBellow_StompPackage`,
/// `ApplicableTargets` 1 -- Self alone -- whose `recursive` fires
/// `Tank_TremoringBellow_Stomp` (Enemy, 1.5) and `_Shout` over
/// `Tank_AOE_Combo_Targeting`; `walk_recursion` already reads such an area
/// around whatever the parent hit struck, and what a Self hit struck is the
/// caster. Excluding this key outright (`key_excludes_enemy`) took the
/// ability's only damage with it, because nothing else walked a Self hit's
/// own recursion.
///
/// The one-level check for "itself for the enemy" is deliberate, not a
/// depth this walks: it is what keeps `Bard_Song_Dissonance_Lament`'s own
/// recursion (into `Bard_Song_Dissonance_Allies`, for Ally and Party, never
/// Enemy) out of `walk_recursion`'s area search, which does not know an
/// ally from an enemy and would otherwise put an allies-only record on
/// whatever it found in `npc_combat().all()` -- every Bard song and dance
/// shares this same Dissonance shape, and none of it reaches the enemy.
///
/// Unlike `self_extras`, the notify's own HitKey is not skipped here: it is
/// the only key an ability shaped this way carries.
inline std::vector<NotifyHit> self_recursions(uint64_t ability, const AbilityEvent& notify,
                                              const AbilityHitCatalog& hits,
                                              const EffectRecordCatalog& records,
                                              const DamageCatalog& damage) {
    std::vector<NotifyHit> out;
    for (const auto& hit : notify_hits(ability, notify, hits, records, damage)) {
        if ((hit.record->targets & ProjectileHit::kEnemy) || hit.record->recursive.empty()) continue;
        bool reaches_enemy = false;
        for (const auto& link : hit.record->recursive) {
            const auto* next = records.hit(link.hit);
            if (next && (next->targets & ProjectileHit::kEnemy)) { reaches_enemy = true; break; }
        }
        if (!reaches_enemy) continue;
        out.push_back(hit);
    }
    return out;
}

/// Whether the notify's own HitKey lands although it moves no stat and fires
/// nothing in turn -- `Mage_Illuminate_Spawn` (design/effect-records.json),
/// `ApplicableTargets` 1 (Self), no `stat_mods`, only a
/// `self_effects` entry (`EApplyOnHitBehavior::ApplyIfHit`, `Mage_Illuminate`,
/// a 60s `OverrideAlways` buff, ~24482-24494). `self_extras`, above, always
/// skips the notify's own key (its `hit.key == notify.key` guard) and
/// requires a non-empty `effects`, which a `self_effects`-only record such as
/// this one never has, so nothing ever queued the hit at all: six live
/// casts, 01:00:09-01:00:20, nothing but "uses" (docs/mage-pass.md).
///
/// Excluded: a record for the Enemy as well as Self (the enemy path is
/// `enemy_extras`'s); one with a `stat_mods`, `recursive`, `removes` or
/// `modifies` of its own -- any of those is `DamageCatalog`'s or
/// `land_hit`'s own recursion's to land, not this key's whole shape, and
/// `self_recursions` already claims a non-empty `recursive`; a key the
/// damage export already deals under (`damage.in_join`); and a record whose
/// own `effects` or `self_effects` the ability's press already puts on the
/// caster, `press_puts_on` -- not merely an ability that has a press list at
/// all (`has_press_effects`, this predicate's own parameter before
/// 2026-09-26, `ability_effect_catalog().find(ability) != nullptr`), which
/// refused every Self key of an ability with any own list, whether or not
/// that list touched this key's effect. `press_puts_on` is
/// `GameServer::ability_effect_already_applies` (game_server.h),
/// itself asked of one effect id at a time -- the same question
/// `EffectEngine::apply_self_effects` (effect_engine.h) puts to
/// each `self_effects` entry with `EApplyOnHitBehavior::ApplyIfHit` before
/// landing it, so a caller giving this predicate the same function answers
/// both consistently rather than reconciling two separate stores by hand.
/// Six Bard Stories (`Bard_Story_Conflict/Chaos/Destiny/Wonder/Triumph/Joy`)
/// each carry an own list of one entry, the story buff itself with a
/// `stat_mods` (design/ability-effects.json for Conflict's); their
/// key 1 (`Bard_Story_Conflict`, design/effect-records.json)
/// names that very effect id among its own `effects`, so `press_puts_on`
/// refuses it -- landing it again here would be a second copy of the same
/// buff for one press. That refusal is conservative, not complete: the same
/// record also carries `Bard_Story_Conflict2`, gated on the target already
/// holding the story, which a second cast in retail would land instead --
/// here the press puts plain Conflict on again and Conflict2 never lands
/// (open, docs/bard-pass.md; filtering per effect at the landing, as
/// `EffectEngine::apply_self_effects` does for `self_effects`, would reach it).
/// Their key 2 (`Bard_ApplyTragedy` for Conflict and
/// Chaos, `_ApplyMystery` for Destiny and Wonder, `_ApplyComedy` for Joy and
/// Triumph; design/effect-records.json)
/// puts on `Bard_Note_Tragedy`/`_Mystery`/`_Comedy` instead,
/// an id no press list names at all, so `press_puts_on` says no and this
/// admits it -- the note the Saga needs to consume. `Bard_Misc_Flourish`'s
/// own list (`Bard_Flourish_Free/Power/Energy`, design/ability-effects.json
/// ~379-403) carries no `stat_mods` on any entry, so
/// `ability_effect_already_applies` -- which only ever answers yes for an
/// entry `apply_ability_effects` (game_server.h) would actually
/// apply at the press -- says no for all three regardless of id; its key 1,
/// `Bard_Flourish_Self` (`Bard_Flourish_Power` + `Bard_Pep`,
/// design/effect-records.json), is admitted rather than
/// refused, so the Bard's own Pep buff finally lands.
/// Whether an ability record belongs to one of the eight player classes
/// (`AbilityDefinition::class_name`). `self_key_lands_effects_only` is only
/// asked for these: the same record shape also covers 80 consumables and
/// ~100 creature abilities, whose self buffs are a question of their own.
inline bool is_player_class(std::string_view class_name) {
    for (const char* player : {"Bard", "Cleric", "Fighter", "Mage", "Ranger", "Rogue", "Summoner", "Tank"})
        if (class_name == player) return true;
    return false;
}

/// A player's own ability, not a pet's: `Summoner_Pet_*` records carry the
/// Summoner's class but their Self hits are the pet's (review, 2026-09-26).
inline bool is_player_own_ability(std::string_view class_name, std::string_view name) {
    return is_player_class(class_name) && name.find("_Pet_") == std::string_view::npos;
}

/// `self_key_lands_effects_only` (its doc comment is above `is_player_class`)
/// also refuses a key `DamageCatalog::self_landing` already has a row for,
/// the guard `self_key_lands_removes_only` and `friendly_area_effects_key`
/// below keep too: `GameServer::strike_self` lands that key on the caster through its
/// own Self hit, so landing it here as well puts the same record on twice
/// for one press. Before the develop sync of 2026-10-01 `in_join` alone
/// covered it, since only the damage join filled `own_hits_`; playtest's
/// `DamageCatalog::add_ability_hits` (ad5d2790, read from ability-hits.json
/// at load, `DesignLibrary::damage_catalog`) fills it for the abilities
/// outside the join as well, and the six Stories' key 2, `Bard_Misc_Flourish`'s
/// key 1 and `Bard__Story_TempHP_ST`'s key 2 then landed through both
/// (test_notify_hits.cpp, "one applier"). `strike_self` is that one applier.
inline bool self_key_lands_effects_only(uint64_t ability, const AbilityEvent& notify,
                                        const AbilityHitCatalog& hits,
                                        const EffectRecordCatalog& records,
                                        const DamageCatalog& damage,
                                        const std::function<bool(uint64_t)>& press_puts_on) {
    if (damage.in_join(ability)) return false;
    if (damage.self_landing(ability, notify.key, notify.projectile)) return false;
    const auto id = hit_record_id_for(ability, notify.key, hits);
    if (!id) return false;
    const auto* record = records.hit_by_id(id);
    if (!record) return false;
    // Self only: an Ally half (Cleric_Barrier_Hit, 5) would land on whoever
    // the ally is, which this -- landing on the caster -- cannot know (review).
    if (!(record->targets & ProjectileHit::kSelf) || (record->targets & ProjectileHit::kEnemy)
        || (record->targets & ProjectileHit::kAlly))
        return false;
    if (!record->stat_mods.empty() || !record->recursive.empty() || !record->removes.empty()
        || !record->modifies.empty())
        return false;
    if (record->effects.empty() && record->self_effects.empty()) return false;
    // Refused when the press already puts any one of these on: a Story's key
    // 1, whose own effect is the buff `apply_ability_effects` already grants
    // at the press (see the doc comment above), not the note its key 2 puts
    // on instead.
    if (press_puts_on) {
        for (const auto& effect : record->effects)
            if (press_puts_on(effect.effect_id)) return false;
        for (const auto& self : record->self_effects)
            if (press_puts_on(self.effect_id)) return false;
    }
    return true;
}

/// The self notifies of an ability that has no montage at all: one landing
/// at 0 s for each key whose targeting record is `Default_Self`, in key
/// order. `Bard_Misc_Fortissimo` (0x5429e78e7d716775) is not in
/// design/ability-timing.json or the montage paths. Its only key, 1, is
/// `Bard_Fortissimo_Self` with `Default_Self` targeting
/// (design/ability-hits.json), so nothing ever fired that key. Round 9
/// (19:27:24) logged "has no montage timing; its hits land at once", and
/// then no `Bard_Fortissimo` buff went on. Keys with any other targeting are
/// left alone: without a montage there is no time or aim to give them.
inline std::vector<AbilityEvent> untimed_self_keys(uint64_t ability, const AbilityHitCatalog& hits) {
    std::vector<AbilityEvent> out;
    const auto* keys = hits.find(ability);
    if (!keys) return out;
    for (const auto& [key, record] : keys->hits) {
        if (!record) continue;
        const auto target = keys->targeting.find(key);
        if (target == keys->targeting.end() || target->second != "Default_Self") continue;
        AbilityEvent event;
        event.key = key;
        out.push_back(event);
    }
    return out;
}

/// Whether a hit record does nothing but take effects off: a `removes`, and
/// no `effects`, `self_effects`, `stat_mods`, `recursive` or `modifies`.
inline bool only_removes(const EffectHit& record) {
    return (!record.removes.empty() || !record.removal_filter.empty()) && record.effects.empty()
        && record.self_effects.empty() && record.stat_mods.empty() && record.recursive.empty()
        && record.modifies.empty();
}

/// Whether the notify's own HitKey lands although it fires nothing but a
/// `removes` on the caster -- `Bard_Saga`'s key 1, `Bard_Saga_ConsumeThemes`
/// (0x5429e5d8a78c00b7, design/ability-hits.json),
/// `ApplicableTargets` 1 (Self), no `effects`, `self_effects`, `stat_mods`,
/// `recursive` or `modifies` -- only a `removes` of
/// `Bard_Note_Tragedy`/`_Mystery`/`_Comedy` (design/effect-records.json),
/// the notes the Saga's own earlier keys (its Stories' key 2,
/// `self_key_lands_effects_only`'s own doc comment above) put on. Nothing
/// else lands this key: `self_key_lands_effects_only` refuses it outright,
/// its very first check, because `Bard_Saga` deals real damage under other
/// keys of its own (`Bard_Saga_Apoc_InitialHit` key 2,
/// `_Apoc_InitialBurn` key 3, `_HorrorsUnknown_Hit` key 4, `_RTV_Hit` key 10;
/// design/ability-damage.json) and so is in `DamageCatalog`'s
/// join (`damage.in_join`); and `self_extras` requires a non-empty `effects`
/// (its own guard above), which a `removes`-only record never has. Left
/// untouched today, the notes never come off after a Saga.
///
/// True only when: the key's own record is Self alone (no Enemy, no Ally);
/// its `removes` is non-empty; `effects`, `self_effects`, `stat_mods`,
/// `recursive` and `modifies` are all empty, so there is nothing else here
/// for another predicate to land instead; and `DamageCatalog::self_landing`
/// finds no row of the ability's own for this very key already landing on
/// the caster (Bard_Saga has none for key 1 -- `ability-damage.json` never
/// lists it -- so this never doubles a landing `strike_self` already
/// covers). Once admitted, the engine applies the `removes` the same way it
/// applies any other hit's: `EffectEngine::remove_after_hit`
/// (effect_engine.h), called from both `apply_hit` and
/// `fire`, logs each removal itself
/// (`"[Combat] {} takes {} off actor {:#x}"`, effect_engine.h), so this
/// predicate only has to get the key queued -- not log the removal a second
/// time.
///
/// Same restriction as `self_key_lands_effects_only`: asked only of a
/// player's own ability (`is_player_own_ability`, the caller's job, same as
/// there).
inline bool self_key_lands_removes_only(uint64_t ability, const AbilityEvent& notify,
                                        const AbilityHitCatalog& hits,
                                        const EffectRecordCatalog& records,
                                        const DamageCatalog& damage) {
    const auto id = hit_record_id_for(ability, notify.key, hits);
    if (!id) return false;
    const auto* record = records.hit_by_id(id);
    if (!record) return false;
    if (!(record->targets & ProjectileHit::kSelf) || (record->targets & ProjectileHit::kEnemy)
        || (record->targets & ProjectileHit::kAlly))
        return false;
    if (!only_removes(*record)) return false;
    return damage.self_landing(ability, notify.key, 0) == nullptr;
}

/// The Self row a use lands when its montage names no hit key to land it
/// under (`GameServer::strike_self`'s key 0, at 0 s): `self_landing`'s first
/// Self row, unless that row only takes off an effect the same ability's own
/// list puts on (`AbilityEffectCatalog`). A removal is the end of something,
/// and at the start of the use the only thing there is to end is what the use
/// itself just applied: `Tank_Reflect`'s montage names no hit key, its first
/// Self row is `Tank_Deflect_RemoveBuff` (key 2, `removes` `Tank_Reflect`, an
/// effect of its own list), and landing it 6 ms after the cast took off the
/// carrier whose `Tank_Reflect_Trigger` reaction is the only thing that fires
/// `Tank_Deflect_Reflect_Hit` -- Reflect never reflected a blow. Retail
/// reaches that hit from the ReflectSuccess branch, after a reflect
/// (design/ability-branches.json; the branch's own record is not exported).
/// A removal of something else stays: `Summoner_PetCommand_Dismiss` has no
/// montage at all, and its one Self row takes the pet's buffs off.
inline const HitRow* untimed_self_landing(uint64_t ability, const EffectRecordCatalog& records,
                                          const AbilityEffectCatalog& effects,
                                          const DamageCatalog& damage) {
    const auto* row = damage.self_landing(ability, 0, 0);
    if (!row) return nullptr;
    const auto* record = records.hit_by_id(row->hit_id);
    const auto* own = effects.find(ability);
    if (!record || !own || !only_removes(*record)) return row;
    for (const auto& removed : record->removes)
        for (const auto& effect : own->effects)
            if (effect.name == removed) return nullptr;
    return row;
}

/// Whether a key's own hit record does nothing but launch a projectile: it
/// names one (`projectiles`) and carries no `effects`, `stat_mods`,
/// `recursive`, `removes` or `modifies`. Such a key does not land on the
/// struck enemy itself -- its projectile does -- so it must not borrow a
/// sibling key's damage through `DamageCatalog::base_for`'s fallback for a key
/// the join never read. `Bard_Saga`'s key 7, `Bard_Saga_MOC_InitProj` (the
/// Creation story), borrowed key 2's `Bard_Saga_Apoc_InitialHit` and put the
/// Apocalypse's 40 damage and Shaken on every goblin (Bard round 7, 18:23:41).
inline bool key_only_launches(uint64_t ability, int key, const AbilityHitCatalog& hits,
                              const EffectRecordCatalog& records) {
    const auto id = hit_record_id_for(ability, key, hits);
    if (!id) return false;
    const auto* record = records.hit_by_id(id);
    return record && !record->projectiles.empty() && record->effects.empty() && record->stat_mods.empty()
           && record->recursive.empty() && record->removes.empty() && record->modifies.empty()
           && record->self_effects.empty();
}

/// The ability's own hit key that a launch-only key's projectile lands, or 0.
/// No montage notify names such a key: `Bard_Song_Hymn` fires key 1
/// (`Bard_Song_Hymn_ST`, which only launches `Bard_Song_Hymn_Proj`) four
/// times and never key 2, `Bard_Song_Hymn_ProjHit`, the projectile's landing
/// and the song's Mana. Read from the exports
/// (`AbilityHitCatalog::adopt_projectile_hits`); the whole game has three:
/// Hymn 1 -> 2, Hymn AOE 1 -> 2, Saga 9 -> 10 (Return's heal).
inline int launched_landing_key(uint64_t ability, int key, const AbilityHitCatalog& hits,
                                const EffectRecordCatalog& records) {
    if (!key_only_launches(ability, key, hits, records)) return 0;
    const auto* record = records.hit_by_id(hit_record_id_for(ability, key, hits));
    const auto* keys = hits.find(ability);
    for (const auto projectile : record->projectiles) {
        const auto* landed = hits.projectile_hits(projectile);
        if (!landed) continue;
        for (const auto hit : *landed)
            for (const auto& [own, id] : keys->hits)
                if (id == hit && own != key) return own;
    }
    return 0;
}

/// The launch-only key whose projectile lands `key`, or 0: what
/// `launched_landing_key` finds, read back. Hymn AOE's Mana lands under key 2,
/// `Default_Self`; the cone it reaches is key 1's.
inline int launching_key(uint64_t ability, int key, const AbilityHitCatalog& hits,
                         const EffectRecordCatalog& records) {
    const auto* keys = key ? hits.find(ability) : nullptr;
    if (!keys) return 0;
    for (const auto& [own, id] : keys->hits)
        if (launched_landing_key(ability, own, hits, records) == key) return own;
    return 0;
}

/// The ability's projectile key a recursive hit launches, or 0: a gate with
/// no key of its own, no stat mods and no recursion that names a projectile
/// it fires (`EffectHit::projectiles`, design generator).
/// `Bard_Misc_Discordance_Bounce1` -> key 2 (`_Bounce1`, landing `_Hit2`),
/// `_Bounce2` -> key 3 (`_Hit3`); `GameServer::walk_recursion` flies it from
/// the struck actor to someone the use has not struck yet.
inline int launched_projectile_key(uint64_t ability, const EffectHit& next, const AbilityHitCatalog& hits,
                                   const DamageCatalog& damage) {
    if (damage.key_of_hit(ability, next.id) || !next.stat_mods.empty() || !next.recursive.empty()
        || next.projectiles.empty())
        return 0;
    return hits.projectile_key(ability, next.projectiles.front());
}

/// Whether a press-list entry belongs to a montage other than the one being
/// played, so the press must not put it on. `Bard_Saga` plays one of six
/// montages (abilities/saga_variant.h) and its own list names two of their
/// buffs: `Bard_Saga_BoundingHero` (key 2), which only the Hero montage's
/// hit key 6 (`Bard_Saga_Hero`) puts on, and `Bard_Saga_Pantheon` (key 3),
/// which hit key 8 puts on. Putting the whole list on at the press gave every
/// Saga both, whichever story it told (docs/bard-pass.md).
///
/// True only when: the ability has more than one montage; one or more of its
/// own hit keys (`HitsIds`) put `effect_id` on (`effects` or `self_effects`);
/// and the played step fires none of those keys (its hits, their additional
/// keys, or its windows). Everything else keeps the press's own behaviour,
/// including an entry a key of the played step names.
inline bool press_entry_belongs_to_another_step(uint64_t ability, const AbilityTiming& timing, int step,
                                                uint64_t effect_id, const AbilityHitCatalog& hits,
                                                const EffectRecordCatalog& records) {
    if (timing.steps.size() < 2 || !effect_id) return false;
    const auto* keys = hits.find(ability);
    if (!keys) return false;
    // A key puts the effect on through its own record or through a hit that
    // record fires in turn: the 2H sword's `Weapon_2H_Sword_Proc` is only on
    // `Hit3+_Proc_Haste`, which key 5 (`Hit3_Proc_2`) fires recursively, and
    // only the `_03_Proc` montage fires key 5.
    const std::function<bool(const EffectHit*, int)> puts_on = [&](const EffectHit* record, int depth) {
        if (!record) return false;
        for (const auto& applied : record->effects)
            if (applied.effect_id == effect_id) return true;
        for (const auto& self : record->self_effects)
            if (self.effect_id == effect_id) return true;
        if (depth >= 3) return false;
        for (const auto& link : record->recursive) {
            const auto* next = link.hit_id ? records.hit_by_id(link.hit_id) : records.hit(link.hit);
            if (puts_on(next, depth + 1)) return true;
        }
        return false;
    };
    // A launcher's projectile lands the keys no montage names (the wand's
    // `Weapon_Wand_ProcHit`, keys 10 and 11, reaches its buff by recursion,
    // and a projectile lands them), so its keys count through a recursive
    // link only when a montage fires them. A melee chain has no such landing:
    // a key none of its montages fires is never played (the halberd's key 5).
    bool launches = false;
    std::set<int> fired;
    for (int index = 0; index < static_cast<int>(timing.steps.size()); ++index) {
        const auto step_view = timing.for_step(index);
        launches |= !step_view.fires.empty();
        for (const auto& hit : step_view.hits) {
            fired.insert(hit.key);
            fired.insert(hit.also.begin(), hit.also.end());
        }
        for (const auto& window : step_view.windows) fired.insert(window.key);
    }
    std::set<int> naming;
    for (const auto& [key, id] : keys->hits) {
        const auto* record = id ? records.hit_by_id(id) : nullptr;
        if (!record) continue;
        bool direct = false;
        for (const auto& applied : record->effects) direct |= applied.effect_id == effect_id;
        for (const auto& self : record->self_effects) direct |= self.effect_id == effect_id;
        if (direct || ((!launches || fired.count(key)) && puts_on(record, 0))) naming.insert(key);
    }
    if (naming.empty()) return false;
    const auto played = timing.for_step(step);
    for (const auto& hit : played.hits) {
        if (naming.count(hit.key)) return false;
        for (const int also : hit.also)
            if (naming.count(also)) return false;
    }
    for (const auto& window : played.windows)
        if (naming.count(window.key)) return false;
    return true;
}

/// Whether a press-list entry is put on the caster anyway by one of the
/// played step's own keys, landing on them with its own hit. Then the press
/// putting it on as well is a second copy. `Bard_Dance_Shielding` lists
/// `Bard_Dance_Shielding_TempHP` (design/ability-effects.json), and its
/// montage's key 2, `Bard_Dance_Shielding_LingerTick` (ApplicableTargets 5,
/// Self + Ally; a heal plus `_TempHP` and `_ICD`, design/effect-records.json),
/// lands on the dancer 0.35 s in. Bard round 11 read "Muffzz holds 2
/// shield(s), 175 in all": 88 from the press, 87 from the key. The montage
/// itself carries no effect notify for the entry (design/ability-gates.json
/// `effects` is empty for ABLT_Bard_Dance_Rejuvenating).
///
/// Only a key with a landing of its own on the caster
/// (`DamageCatalog::self_landing`) counts: that is the landing whose effects
/// go on the caster through the hit path. An effects-only self key is
/// `self_key_lands_effects_only`'s, and that one already refuses a key whose
/// effect the press puts on, so the two can never both stand down.
inline bool self_key_lands_area_effects(uint64_t ability, const AbilityEvent& notify,
                                        const AbilityHitCatalog& hits,
                                        const EffectRecordCatalog& records,
                                        const DamageCatalog& damage,
                                        const std::function<bool(const std::string&)>& is_area);

/// `is_area` also counts a key the caster's own landing takes through
/// `self_key_lands_area_effects` -- a key with no self landing in the damage
/// join, whose area stands around the caster. Without it the two were
/// disjoint: `Bard_Song_Anthem_AOE`'s press list put
/// `Bard_Song_Anthem_Ally_Minor` on, and its key 1 (Self + Ally + Party, an
/// area) put it on again 1.7 s later -- two buff entries on the vitals, keys
/// 21 and 22 (Bard round 9, emu-20260926-183616.log 19:21:19-19:21:21).
inline bool press_entry_landed_by_own_key(uint64_t ability, const AbilityTiming& timing, int step,
                                          uint64_t effect_id, const AbilityHitCatalog& hits,
                                          const EffectRecordCatalog& records, const DamageCatalog& damage,
                                          const std::function<bool(const std::string&)>& is_area = {}) {
    if (!effect_id) return false;
    const auto played = timing.for_step(step);
    std::set<int> keys;
    for (const auto& hit : played.hits) {
        keys.insert(hit.key);
        for (const int also : hit.also) keys.insert(also);
    }
    for (const auto& window : played.windows) keys.insert(window.key);
    for (const int key : keys) {
        if (!key) continue;
        AbilityEvent as_notify;
        as_notify.key = key;
        const bool lands_on_caster = damage.self_landing(ability, key, 0)
            || (is_area && self_key_lands_area_effects(ability, as_notify, hits, records, damage, is_area));
        if (!lands_on_caster) continue;
        const auto* record = records.hit_by_id(hit_record_id_for(ability, key, hits));
        if (!record || !(record->targets & ProjectileHit::kSelf)) continue;
        for (const auto& applied : record->effects)
            if (applied.effect_id == effect_id) return true;
    }
    return false;
}

/// Whether `key` is a Self-only hit that puts on an effect the ability's own
/// press list leaves to it (`skipped_at_the_press`): a montage that throws a
/// projectile lands such a key at its own notify, beside its launches
/// (`AbilityTiming::arrivals`, `lands_beside_launches`). `Ranger_Snipe`'s key 2,
/// `Ranger_Snipe_Hasting` (Self, design/effect-records.json), notified at
/// 3.0226 s after a 2.9329 s cast end (design/ability-gates.json): the press
/// put the 5 s haste on at the start of the cast instead (#1765).
inline bool self_key_takes_press_effect(uint64_t ability, int key, const AbilityHitCatalog& hits,
                                        const EffectRecordCatalog& records, const AbilityEffectCatalog& press) {
    constexpr uint8_t kSelf = 1;
    const auto* listed = press.find(ability);
    const auto* record = key ? records.hit_by_id(hit_record_id_for(ability, key, hits)) : nullptr;
    if (!listed || !record || record->targets != kSelf) return false;
    for (const auto& applied : record->effects)
        for (const auto& entry : listed->effects)
            if (entry.id == applied.effect_id && skipped_at_the_press(entry)) return true;
    return false;
}

/// Whether the notify's own HitKey lands its effects on the caster because
/// the key's area is around the caster and its record takes allies and self
/// alike -- `Bard_Dance_Nimble`'s key 2, `Bard_Dance_Nimble_LingerTick`
/// (0x5429e592fbdc00db, `ApplicableTargets` 5 = Self + Ally, `effects`
/// Bard_Dance_Nimble + Bard_Pep, two `recursive` dispels that carry nothing
/// in the export), whose key 2 targeting is `Bard_Dance_AOE`, a 500 cm sphere
/// with `use_aoe_location` false (design/ability-targeting.json). The caster
/// stands inside its own area, so the Self half is theirs; the Ally half
/// would be a party, which this server does not have. Before this, the key
/// went only down the enemy path and landed nothing ("used but landed
/// nothing: out of reach", Bard round 1, 12:39:47).
///
/// `self_key_lands_effects_only` refuses the shape on purpose for a key with
/// no area: `Cleric_Barrier_Hit` (also 5) goes on the selected ally, and its
/// targeting `Cleric_Barrier` has no volume -- `is_area` says no for it.
///
/// True only when: the record is Self and Ally, never Enemy; it has `effects`;
/// no `stat_mods`, `removes` or `modifies` (a heal or a strip is another
/// predicate's); the key's own targeting record is an area (`is_area`, the
/// caller's `TargetingCatalog::volumes_named`); and `DamageCatalog` has no
/// self-landing row for this key already.
/// The one rule behind `self_key_lands_area_effects` and
/// `ally_key_lands_around_caster`: an effects-only key for friends, never
/// Enemy, whose own targeting is an area around the caster. `with_self`
/// says which of the two masks it is: Self + Ally, or Ally / Party alone.
inline bool friendly_area_effects_key(uint64_t ability, const AbilityEvent& notify,
                                      const AbilityHitCatalog& hits,
                                      const EffectRecordCatalog& records,
                                      const DamageCatalog& damage,
                                      const std::function<bool(const std::string&)>& is_area,
                                      bool with_self) {
    constexpr uint8_t kParty = 8;   // world/relationships.h `affected_target::kParty`
    const auto id = hit_record_id_for(ability, notify.key, hits);
    if (!id) return false;
    const auto* record = records.hit_by_id(id);
    if (!record) return false;
    if (record->targets & ProjectileHit::kEnemy) return false;
    if (with_self ? !(record->targets & ProjectileHit::kSelf) || !(record->targets & ProjectileHit::kAlly)
                  : (record->targets & ProjectileHit::kSelf) || !(record->targets & (ProjectileHit::kAlly | kParty)))
        return false;
    if (record->effects.empty()) return false;
    if (!record->stat_mods.empty() || !record->removes.empty() || !record->modifies.empty()) return false;
    const auto targeting = hits.targeting_of(ability, notify.key);
    if (targeting.empty() || !is_area || !is_area(targeting)) return false;
    return damage.self_landing(ability, notify.key, 0) == nullptr;
}

inline bool self_key_lands_area_effects(uint64_t ability, const AbilityEvent& notify,
                                        const AbilityHitCatalog& hits,
                                        const EffectRecordCatalog& records,
                                        const DamageCatalog& damage,
                                        const std::function<bool(const std::string&)>& is_area) {
    return friendly_area_effects_key(ability, notify, hits, records, damage, is_area, true);
}

/// The same key for allies or party alone, no Self: landed through the
/// caster's own landing (which shares it with everyone the area holds,
/// `GameServer::share_with_allies`) but not put on the caster.
/// `Bard_Misc_Flourish`'s key 2, `Bard_Flourish_Allies` (ApplicableTargets
/// 4, Ally; Bard_Pep; requirement: the Dynamism passive), under
/// `Bard_Flourish_Pep`, a 500 cm sphere: nothing queued it, so it reached
/// nobody with Dynamism bought and a party bot 3 m away (Bard passives
/// round A, 02:16:48 and 02:17:09: key 1 only).
inline bool ally_key_lands_around_caster(uint64_t ability, const AbilityEvent& notify,
                                         const AbilityHitCatalog& hits,
                                         const EffectRecordCatalog& records,
                                         const DamageCatalog& damage,
                                         const std::function<bool(const std::string&)>& is_area) {
    return friendly_area_effects_key(ability, notify, hits, records, damage, is_area, false);
}

} // namespace aoc::abilities
