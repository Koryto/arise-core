#pragma once
// What takes an ability's own effect off its user again (docs/abilities.md,
// "What ends an effect a use put on").
//
// `apply_ability_effects` puts every effect an ability's `EffectsIds` names,
// that moves a stat, on the character who used it. Until 2026-09-22 that was
// a question nobody had to answer, because `ability-effects.json` was not
// deployed and 518 abilities changed nothing (docs/open-defects.md). Deploying
// it switches every one of them on, and an effect nothing takes off is a stat
// the character keeps for the rest of the session. So each effect is asked,
// before it goes on, which end the server knows for it:
//
//   Clock    its duration runs out -- any effect without `bInfiniteDuration`.
//            `Bard_Music_Epic_Buff`, and most of the rest.
//   Toggle   the ability pressed again: `Tank_IronAura`, the Ranger hunts.
//   Hold     the key coming up: every effect of a `bHoldAnimation` ability,
//            `General_Sprint`'s speed and `General_Guard`'s mitigation among
//            them (`HeldEffects` below).
//   Spent    an absorb shield used up (`world::Character::absorb`):
//            `Tank_AbsorptionField_Shield`, whose record is infinite for
//            exactly that reason.
//
// and two it must not be put on at all:
//
//   Debuff   the record's own category says it harms whoever bears it. In an
//            ability's `EffectsIds` that is what one of its hits puts on the
//            *target*: `Status_Staggered` is on `Tank_ShieldAssault`'s list
//            and is what the hit of the same name applies,
//            `Tank_AncestralBolas_Snare` is what `Tank_AncestralBolas_SnareHit`
//            applies (design/effect-records.json). This server puts the list
//            on the *user*, so a Tank would stagger himself for six seconds
//            with every Shield Assault.
//   Nothing  `bInfiniteDuration` on an ability that is neither a toggle nor
//            held, and not a shield: `Fighter_Berserk`, `Mage_ArcaneCircle`,
//            `Rogue_SmokeBomb`, `Ranger_Salvo`. What ends these in the game
//            is something this server does not model -- leaving the circle,
//            the smoke clearing, the salvo's last arrow -- so put on, they
//            would stand until the character logged out.
//
// That is this server's reading, not the game's: the game applies an
// ability's effects through its montage's notifies and hits, to whoever those
// name, and has no need of a table like this one. It is what keeps the
// shortcut honest until the effects travel the way the game sends them.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "abilities/ability_catalog.h"
#include "abilities/ability_effect_catalog.h"
#include "abilities/animation_gate.h"
#include "abilities/effect_record_catalog.h"
#include "abilities/lingering_zone_catalog.h"
#include "abilities/timing_catalog.h"

namespace aoc::abilities {

enum class EffectEnd { Clock, Toggle, Hold, Spent, Debuff, Nothing };

/// Whether an effect with this end goes on the user at all.
inline bool applies(EffectEnd end) { return end != EffectEnd::Debuff && end != EffectEnd::Nothing; }

/// The end, in the log's words.
inline const char* describe(EffectEnd end) {
    switch (end) {
        case EffectEnd::Clock: return "runs out on its own clock";
        case EffectEnd::Toggle: return "comes off when the toggle is pressed again";
        case EffectEnd::Hold: return "comes off when the hold ends";
        case EffectEnd::Spent: return "comes off when the shield is used up";
        case EffectEnd::Debuff: return "is a debuff, which a hit puts on the target, not the user";
        case EffectEnd::Nothing: return "never runs out, and nothing this server knows would take it off";
    }
    return "?";
}

/// Which end the server knows for one effect of a used ability.
///
/// `record` is the effect's own record, where the category and
/// `bInfiniteDuration` are; without one the effect is taken to run out,
/// which is what the fallback duration makes it do. `temporary_health` is
/// the design's id for `TempHealth`, zero when there is none -- then nothing
/// counts as a shield.
inline EffectEnd effect_end(const AbilityDefinition* ability, const AbilityEffect& effect,
                            const EffectRecord* record, uint64_t temporary_health) {
    if (record && record->category.find("EFFECT_Debuff") != std::string::npos) return EffectEnd::Debuff;
    if (ability && ability->toggle()) return EffectEnd::Toggle;
    if (ability && ability->held) return EffectEnd::Hold;
    if (!record || !record->infinite_duration) return EffectEnd::Clock;
    const bool shield = temporary_health && !effect.stat_modifiers.empty()
        && std::all_of(effect.stat_modifiers.begin(), effect.stat_modifiers.end(),
                       [&](const EffectStatModifier& modifier) { return modifier.stat_id == temporary_health; });
    return shield ? EffectEnd::Spent : EffectEnd::Nothing;
}

/// Which end the server knows for an effect a *hit* puts on a character, from
/// the effect's record alone.
///
/// `effect_end` asks it of an ability's own list, where the ability can be a
/// toggle or held. A lingering zone's hit has no ability of that kind behind
/// it -- it lands on whoever stands in the zone, at whatever moment the zone
/// says -- so only the record answers:
///
///   Clock    not `bInfiniteDuration`: its duration runs out.
///   Spent    infinite, and every stat it moves is `TempHealth`: an absorb
///            shield, which `world::Character::absorb` ends when it is used
///            up. `Tank_AbsorptionField_Shield`, what the field's
///            `Tank_AbsorptionField_EnterHit` puts on.
///   Nothing  infinite and anything else. Four zones a player stands up put
///            one of these on whoever walks in -- `Mage_ArcaneCircle` (20%
///            more magical power), `Rogue_SmokeBomb` (evasion),
///            `Tank_Aegis_AllyBuff`, `Cleric_DivineFlare_Shielding` -- and
///            none of their zones names a hit that takes it off again. In the
///            game, leaving the zone presumably does; this server does not
///            know that, and put on, each would stand until logout.
///
/// A debuff is not refused here the way `effect_end` refuses one: a hit puts
/// a debuff on its target, which is what it is for.
/// `Tank_AbsorptionField_Shield_ICD`, the field's ten-second guard against
/// shielding the same player twice, is one.
inline EffectEnd record_end(const EffectRecord& record, const EffectRecordCatalog& records) {
    if (!record.infinite_duration) return EffectEnd::Clock;
    const bool shield = !record.stat_mods.empty()
        && std::all_of(record.stat_mods.begin(), record.stat_mods.end(), [&](const std::string& name) {
               const auto* magnitude = records.magnitude(name);
               return magnitude && magnitude->stat == "TempHealth";
           });
    return shield ? EffectEnd::Spent : EffectEnd::Nothing;
}

/// An effect's own record: by its name, and by its id when the name finds
/// none.
///
/// The ability effect export and the effect records do not always agree on
/// the name. `WeaponCombo_Melee_2H_Sword`, `_Halberd` and `_MartialStaff`
/// each list `WeaponCombo_Melee_Sword_2H_Heavy_Snare` twice, and the records
/// are `..._Heavy_Snare_1` (0x5429e390a5160001, 0.5 s) and `..._Heavy_Snare_2`
/// (0x5429e390a9300003, 1.0 s); `Bard_Saga_Pantheon` is `Bard_Saga_Pantheon_1`
/// (design/ability-effects.json, design/effect-records.json). Those two
/// names are the only misses over the deployed file, and both records are
/// plain and finite, so the missing record gave them the right end by
/// accident. A debuff or an infinite record found only by its id would not
/// have been so lucky: without its record every effect is `Clock`. The id is
/// a walk over the records, and only a name that misses pays for it.
inline const EffectRecord* own_record(const EffectRecordCatalog& records, const AbilityEffect& effect) {
    if (const auto* named = records.find(effect.name)) return named;
    return effect.id ? records.find_by_id(effect.id) : nullptr;
}

/// Whether nothing in the game's own data puts this entry of an ability's
/// `EffectsIds` (`TMap<int32,FEffectId>`) on at all.
///
/// The map is read from exactly two places: a montage's own effect notify,
/// naming the key it stands for (`UAoCAnimNotify_Effect` or
/// `UAoCAnimNotifyState_Effect::EffectKey`, `AbilityTiming::effect_keys`), or
/// a hit landing and applying the id directly, in its own `ApplyEffects` or
/// `EffectsAppliedToSelf` (`EffectRecordCatalog::all_hits`). An entry neither
/// names is put on by nothing -- which is the three current 2H combos' keys 1
/// and 2, `WeaponCombo_Melee_Sword_2H_Heavy_Snare_1`/`_2`: none of the six
/// montages the combos play carries an effect notify
/// (design/ability-gates.json's `effects` is empty for all of them), and no
/// hit anywhere -- not just the ability's own -- applies either id. Retail's
/// own capture of the swinger agrees: 24 landed 2H hits never carry either
/// snare id, only the swinger's own `Fighter_CombatMomentum_DegenDelay`
/// (docs/open-defects.md).
///
/// `timing` null is not evidence for this rule, only the absence of it: it
/// means the ability's montages were never read at all, which is a different
/// claim from "read, and found to name nothing." Neither is a non-null
/// `timing` whose own `montages_read` is false: `TimingCatalog::fill_from`
/// hands out entries like that for every ability the client-memory export
/// alone covers (`ability-timing.json`, which never reads a notify object
/// and so never carries a `steps` array), and a design directory with no
/// `ability-gates.json` at all leaves every entry in that state
/// (`net::DesignLibrary::timing_catalog`). An entry the containers export
/// never even loaded a row for behaves the same way once merged; without the
/// flag both looked exactly like "read, and named nothing," and would have
/// silenced `General_Sprint`'s speed along with the snare (review of this
/// branch, 2026-09-24).
///
/// An empty `records.all_hits()` is the same kind of silence, not an answer:
/// `effect-records.json` missing leaves the catalog with no hits at all, and
/// that must not be read as "no hit names it either."
///
/// `weapon_combo`: a weapon combo's `EffectsIds` is one list shared by a
/// weapon family (the Wand, Book, Orb and Spellstaff combos all list the
/// Longbow's `Weapon_Longbow_PerfectAim` and `Weapon_Proc_EssenceHarvest_Buff`;
/// design/ability-effects.json), whose appliers are reaction hits of other
/// chains (`WeaponCombo_Longbow_04+_PerfectAim`, `Weapon_Ranged_Wand_Proc_BonusBuff`,
/// design/effect-records.json), each landing it on its own trigger. The Wand
/// montage's only effect notify is key 3 (design/ability-gates.json), so a
/// hit elsewhere applying the id is no reason to put it on at every swing
/// (Keith, Wand Echo recheck round 1, 2026-10-03: both showed as buffs).
/// For a weapon combo only a notify naming the key counts.
inline bool nothing_puts_it_on(const AbilityTiming* timing, const AbilityEffect& effect,
                               const EffectRecordCatalog& records, bool weapon_combo = false) {
    if (!timing || !timing->montages_read) return false;
    const auto keys = timing->effect_keys();
    if (std::find(keys.begin(), keys.end(), effect.key) != keys.end()) return false;
    if (weapon_combo) return true;
    if (!effect.id) return false;
    if (records.all_hits().empty()) return false;
    for (const auto& [name, hit] : records.all_hits()) {
        for (const auto& applied : hit.effects)
            if (applied.effect_id == effect.id) return false;
        for (const auto& self : hit.self_effects)
            if (self.effect_id == effect.id) return false;
    }
    return true;
}

/// The press-list entries a played montage turns on through its own effect
/// notifies that stand while it plays: hidden, endless and ticking.
/// `Bard_Music_Epic`'s three instrument montages notify key 1 at 2.01 s
/// (design/ability-gates.json), and key 1 is `Bard_Music_Epic_Self` -- hidden,
/// `infinite_duration`, a 2 s tick into `_Self_Tick` (design/effect-records.json).
/// Its fourth montage, `ABLT_Bard_Music_Off`, notifies nothing: that press
/// turns the music off. `GameServer::play_music` holds what this returns.
inline std::vector<uint64_t> sustained_by_step(const AbilityEffects& list, const AbilityStep& step,
                                               const EffectRecordCatalog& records) {
    std::vector<uint64_t> out;
    for (const auto& notify : step.effects)
        for (const auto& effect : list.effects) {
            if (effect.key != notify.key) continue;
            const auto* record = own_record(records, effect);
            if (record && record->hidden() && record->infinite_duration && record->ticks()
                && std::find(out.begin(), out.end(), effect.id) == out.end())
                out.push_back(effect.id);
        }
    return out;
}

/// What a Music press does to the Music already playing (`GameServer::play_music`).
enum class MusicPress { Plays, PlaysOn, Stops };

/// The client picks the montage, and the montage says it: the Off montage
/// sustains nothing and stops the music; an instrument montage plays -- the
/// same Music on (its `_Self` stays), or a new one in place of the last.
/// Pressing the same Music again used to stop it here. Nothing retail showed
/// that: the client sent the Flute montage (index 1) at every press, never
/// `ABLT_Bard_Music_Off` (index 3), and Keith's music went off under him
/// (Bard sign-off round 1, 09:29:54, "playing cheerful again turned it off").
inline MusicPress music_press(uint64_t playing, uint64_t pressed, bool sustains) {
    if (!sustains) return MusicPress::Stops;
    return playing == pressed ? MusicPress::PlaysOn : MusicPress::Plays;
}

// UAnimMontage::GetGroupName resolves the montage's first slot through its
// skeleton (design/ability-montage-groups.json): Bard_Music_* montages map to
// SongGroup, Bard_Misc_Flourish and emotes map to EmoteGroup, and ordinary
// casts keep the captured DefaultGroup. Falls back to SongGroup for Bard_Music
// when montage groups were not adopted.
inline const char* montage_group_of(const AbilityDefinition* ability) {
    if (ability && !ability->montage_group.empty()) return ability->montage_group.c_str();
    if (ability && ability->shared_cooldown_tag == "Bard_Music") return "SongGroup";
    return "DefaultGroup";
}

/// Whether pressing a toggle switches it off: it does when *any* of its
/// effects is still on, and then all of them come off and none goes on.
///
/// A toggle is on or off as a whole. Deciding effect by effect is what made
/// a Ranger's hunt pressed off put its eight-second `_Empowered` back on:
/// the hunt itself was on and came off, `_Empowered` had already run out and
/// so counted as off, and was put on again (docs/open-defects.md).
template <typename IsOn>
inline bool toggle_switches_off(const std::vector<uint64_t>& effects, IsOn is_on) {
    return std::any_of(effects.begin(), effects.end(), is_on);
}

/// Why an entry of an ability's own effect list does not go on its caster
/// at the press.
enum class PressSkip {
    NoModifier,       // no stat modifier: nothing to hold up, not tracked at all
    NotAtThePress,    // `skipped_at_the_press`: something else puts it on instead
    NothingPutsItOn,  // `nothing_puts_it_on`: no notify or hit ever applies it
    FieldPutsItOn,    // the ability's own field puts it on its owner instead
    NoEnd,            // `effect_end` does not `apply`: a debuff, or no end known
};

/// One entry of the list, as the press sees it: its own record and end
/// (both unset for an entry skipped before they are read), and the reason
/// it is skipped -- nothing when it goes on.
struct PressEffect {
    const AbilityEffect* effect = nullptr;
    const EffectRecord* record = nullptr;
    EffectEnd end = EffectEnd::Nothing;
    std::optional<PressSkip> skip;
};

/// The one walk over an ability's own effect list that decides what a press
/// puts on its caster. `GameServer::apply_ability_effects` puts on what it
/// does not skip and says why it skipped the rest; `toggle_own_effect_ids`
/// (below) is its ids, which `GameServer::may_use` asks before a toggle's
/// press ever reaches `apply_ability_effects`. One walk, so a filter added
/// here reaches both: two copies of the five filters could drift, and a
/// toggle press would then switch neither on nor off.
///
/// The filters, in order: no stat modifier; `skipped_at_the_press`
/// (`Rogue_Advantage`'s per-press shortcut); `nothing_puts_it_on`; then,
/// read off the entry's own record, an end that `applies` and is not one
/// the ability's own field (`LingeringZone::puts_on_owner`) puts on instead.
///
/// `temporary_health` is the design's id for `TempHealth`
/// (`GameServer::temporary_health_stat_id`), zero when there is none, the
/// same argument `effect_end` takes.
std::vector<PressEffect> press_effects(const AbilityEffects& ability_effects,
                                       const AbilityDefinition* ability,
                                       const AbilityTiming* timing,
                                       const EffectRecordCatalog& records,
                                       uint64_t temporary_health,
                                       const LingeringZone* field);

/// The ids of the effects a press of this ability puts on its own caster:
/// `press_effects` less what it skips.
std::vector<uint64_t> toggle_own_effect_ids(const AbilityEffects& ability_effects,
                                            const AbilityDefinition* ability,
                                            const AbilityTiming* timing,
                                            const EffectRecordCatalog& records,
                                            uint64_t temporary_health,
                                            const LingeringZone* field);

/// The own effects of a toggle that only the engine holds, and that a press
/// while one of them stands switches off: a Fighter Form's.
///
/// A Form's own effect moves no stat (design/ability-effects.json), so the
/// press holds nothing of it (`PressSkip::NoModifier`) and
/// `toggle_own_effect_ids` is empty for it; the Form's own hit, for Self
/// alone, puts it on through the engine (`Fighter_FormOfCelerity`,
/// design/effect-records.json). `landed_on_self` is what this use's own Self
/// hits land (`GameServer::self_landing_effects`). The engine's entry is then
/// the only one there is, and it is what a press asks and takes off: the
/// Form's activation requirement, `GetEffectCount(GetInstigator(), <the
/// Form>) == 0` (design/ability-definitions.json), refuses every other press
/// while it stands. Held by the press as well, as a flag, a Form stood twice
/// -- two icons for one, and a switch-off took off only one of them (review
/// of combined board MR 5, 2026-10-14).
///
/// Pinned to the Fighter, whose only toggles are the three Forms
/// (design/ability-definitions.json). Elemental Empowerment's own hits put
/// its stat-less effects on as well, and answer its second press with hits
/// of their own (`GameServer::apply_ability_effects`, the landing toggles); a
/// switch-off here would cut that short.
std::vector<uint64_t> engine_held_toggle_ids(const AbilityEffects& ability_effects,
                                             const AbilityDefinition* ability,
                                             const std::set<uint64_t>& landed_on_self);

/// The effects a held ability put on, kept until its hold is over.
///
/// A toggle was the only thing whose effect the server ever took back
/// (`world::Character::remove_effect`); everything else ran out. A held
/// ability does neither: `General_Sprint` carries `bInfiniteDuration` and no
/// duration at all, so its speed, once on, stayed on -- the warning the
/// 2026-09-22 open-defects entry gave before the file could be deployed.
///
/// The hold is `ClientState::holding` (abilities/animation_gate.h), which is
/// what the server already believes about the key, and the effects share its
/// end rather than inventing one. That end is any of
///
///   * the repeats stopping -- the hold lapses (`hold_over`, every tick);
///   * another held ability taking the hold (`hold_over`);
///   * the client saying it let go -- `ServerNotifyHeldAbilityCancelled` --
///     or ending the use -- `ServerEndAbility` -- both of which the game
///     server answers from the same component. Either one ends the server's
///     hold as well (`let_go`), or the next press would be taken for a
///     repeat and put nothing on;
///   * a fresh press of the same ability, which is a new hold with its own
///     effects;
///   * the character's death: a corpse holds nothing (`hold_over`).
///
/// A relog needs nothing: the character is built afresh at login
/// (`WorldState::login`) and carries no effect over.
struct HeldEffects {
    uint64_t ability_id = 0;
    std::vector<uint64_t> effects;
    bool empty() const { return ability_id == 0; }
};

/// Every hold's effects, one record per ability.
///
/// One record was enough while a hold's effects lasted only as long as the
/// hold itself. A drain -- Sprint, Guard -- keeps its effects on until the
/// drain ends (`end_drain`), long after its `holding` has lapsed, and two
/// drains can run at once (abilities/held_drain.h). With the single record,
/// the paths that end an ordinary hold -- the use ending, a fresh press of
/// another held ability, the release of the current hold -- took off
/// whichever drain's effects were recorded, and the drain went on charging
/// for a speed or a mitigation that was gone. A second hold's effects were
/// also written over the first's, which then never came off (review of
/// branch 28, 2026-09-23). Each record now ends on its own: a drain's with
/// its drain, any other the way a hold always ended.
class HeldEffectsByAbility {
public:
    bool empty() const { return records_.empty(); }
    const std::vector<HeldEffects>& all() const { return records_; }
    const HeldEffects* find(uint64_t ability_id) const {
        const auto it = std::find_if(records_.begin(), records_.end(),
                                     [&](const HeldEffects& held) { return held.ability_id == ability_id; });
        return it == records_.end() ? nullptr : &*it;
    }
    /// One more effect a hold of `ability_id` put on.
    void add(uint64_t ability_id, uint64_t effect_id) {
        if (!ability_id) return;
        auto it = std::find_if(records_.begin(), records_.end(),
                               [&](const HeldEffects& held) { return held.ability_id == ability_id; });
        if (it == records_.end()) it = records_.insert(records_.end(), HeldEffects{ability_id, {}});
        it->effects.push_back(effect_id);
    }
    /// A hold's record, taken out so its effects can come off; an empty
    /// record if it had none. A second call finds nothing.
    HeldEffects take(uint64_t ability_id) {
        const auto it = std::find_if(records_.begin(), records_.end(),
                                     [&](const HeldEffects& held) { return held.ability_id == ability_id; });
        if (it == records_.end()) return {};
        auto held = std::move(*it);
        records_.erase(it);
        return held;
    }
    /// The holds a fresh press of the held ability `pressed` ends: its own
    /// earlier record, which the press replaces, and every other hold that
    /// a running drain does not keep (`kept`, asked by ability).
    template <class Kept>
    std::vector<uint64_t> ended_by_press(uint64_t pressed, Kept&& kept) const {
        std::vector<uint64_t> ended;
        for (const auto& held : records_)
            if (held.ability_id == pressed || !kept(held.ability_id)) ended.push_back(held.ability_id);
        return ended;
    }

private:
    std::vector<HeldEffects> records_;
};

/// Why a hold's effects are over, or `No`.
enum class HoldOver { No, Lapsed, Replaced, Fallen };

inline const char* describe(HoldOver over) {
    switch (over) {
        case HoldOver::No: return "still held";
        case HoldOver::Lapsed: return "the key came up";
        case HoldOver::Replaced: return "another hold took its place";
        case HoldOver::Fallen: return "the character is dead";
    }
    return "?";
}

/// Whether the hold that put `on` is over, as the server's own hold says.
///
/// The hold's `until` is already the generous one: it outlasts the first
/// animation and any use the character is busy with (`renew`, `busy_until`),
/// so a swing during a block does not count as letting go here any more than
/// it does for the block itself -- and Guard's mitigation stays on through
/// the swing. That is this server's reading, not something seen: `busy_until`
/// was made so the block's array entry is not torn out and built again while
/// the client is quiet during a swing, not because retail was found to keep
/// the block's mitigation through one, and `handle_ability_trigger` says the
/// block "gives way" to an attack. Whether retail does is still open
/// (docs/open-defects.md, 2026-09-22) and wants a live check; it matters,
/// because a creature's damage reads the player's mitigation.
inline HoldOver hold_over(const HeldEffects& on, const HeldAbility& holding,
                          AnimationClock::time_point now, bool alive) {
    if (on.empty()) return HoldOver::No;
    if (!alive) return HoldOver::Fallen;
    if (holding.ability_id != on.ability_id) return HoldOver::Replaced;
    if (now >= holding.until) return HoldOver::Lapsed;
    return HoldOver::No;
}

// `let_go` -- the hold after the client said outright that it let go:
// over now, rather than whenever the repeats' `until` would have run out
// -- is abilities/animation_gate.h's, which fix/sprint-stamina-drain wrote
// for the same reason this file needed it: a second Guard pressed within
// half a second of letting go of the first was taken for a repeat and
// went without its mitigation. The two copies met in the defect sweep and
// were the same function; one is kept.
}
