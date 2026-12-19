#pragma once
// What a dispel never takes, where the export cannot say so.
//
// A hit that takes effects off by its removal filter alone -- no
// `removes` (`EffectsToRemoveIds`) and a filter that asks the entry's
// category -- is a dispel: `Cleric_Purify` ("IsDebuff(GetEffect())", up
// to 3 stacks, develop 7d541e97b), `Summoner_Shear_Dispel`
// ("IsBuff(GetEffect())", 1 a tick), and since #1232 the cleanses the old
// export had lost (Cleric_CleansingWave_Hit_CleanseNegative,
// Summoner_PhaseOut, Consumable_Potion_Hexbreaker_Tick, ...). `IsDebuff` / `IsBuff` compare the entry's EffectCategory alone
// (world/npc_effect_context.cpp, `EffectContext::call`), and 316 records
// are EFFECT_Debuff, among them ones no cleanse may touch. Retail's
// FEffectRecordBase carries `bDispellable` (0x00C8), which says so per
// record; design generator exports it now, and a hit
// that carries bRemoveAsDispel leaves what it forbids
// (`EffectEngine::visit_hit_removals`). `never_cleansed` stays beside it
// for the category dispels (round 5's Purify report).
//
// The other four filter-only removals in the data name their record by id
// (`GetEffect() == $#...$`: Tank_Aegis_Cancel, Rogue_Thrash_Complete,
// Rogue_DeathsMark_ApplyFinal, Rogue_Sap_Dispel) and say themselves what
// they take, so `dispels_by_category` leaves them out.
#include <optional>
#include <string_view>

namespace aoc::abilities {

/// Whether a hit's removal is a dispel by category: it names no record
/// (`names_records` is `!EffectHit::removes.empty()`) and its
/// `removal_filter` asks `IsDebuff`, `IsBuff` or `GetEffectCategory`
/// (Cleric_ConsecratingWave_EnemyHit_Dispel's `== EFFECT_Buff`).
inline bool dispels_by_category(bool names_records, std::string_view removal_filter) {
    if (names_records || removal_filter.empty()) return false;
    return removal_filter.find("IsDebuff(") != std::string_view::npos
        || removal_filter.find("IsBuff(") != std::string_view::npos
        || removal_filter.find("GetEffectCategory(") != std::string_view::npos;
}

/// The entries no dispel by category may take, whatever the hit's
/// bRemoveAsDispel and the record's `bDispellable` say:
///   - an internal cooldown, `*_ICD` -- `Cleric_DefiantLight_ICD` is the
///     180 s between two cheat-deaths (a Purify would hand an ally a second
///     Unkillable), `Tank_AbsorptionField_Shield_ICD` the 10 s between two
///     shields of the field, `Status_Frozen_ICD`, `Status_Shocked_ICD`,
///     `Status__Petrified_ICD`;
///   - an endless one (`bInfiniteDuration`, the record's
///     `infinite_duration`), a state something else holds and takes off:
///     `Corruption_1..5`, `Player_CrateEquipped_Effect`,
///     `Quest_HarrowersUndeadCurse`, `General_Drowning`, a field's snare --
///     and for Shear, an endless buff: a toggle (`Tank_IronAura`), an armor
///     type's passive;
///   - any effect whose CacheDB `bDispellable` flag is explicitly false
///     (e.g. `Summoner_SummoningSickness` and its `_Pet`).
inline bool never_cleansed(std::string_view name, bool infinite, std::optional<bool> dispellable = std::nullopt) {
    if (infinite) return true;
    if (dispellable.has_value() && !*dispellable) return true;
    constexpr std::string_view kCooldown = "_ICD";
    return name.size() >= kCooldown.size() && name.substr(name.size() - kCooldown.size()) == kCooldown;
}

}  // namespace aoc::abilities
