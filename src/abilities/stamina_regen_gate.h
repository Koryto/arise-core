#pragma once

#include <cstdint>

namespace aoc::abilities {

class EffectRecordCatalog;

/// General_Dodge_Evasion: stands 0.5 s from a Dodge press, holds Stamina's
/// regeneration at zero and breaks on the first miss against its owner
/// (design/effect-records.json:20808, `duration` "0.5").
inline constexpr uint64_t kDodgeEvasionEffect = 0x609c14dc567aULL;

/// General_Stamina_Dodge_EvasiveManeuver_Tracker: put on with Evasion by the
/// same press; while it stands Evasion survives a miss
/// (design/effect-records.json:21229, `duration` "0.5").
inline constexpr uint64_t kDodgeTrackerEffect = 0x5429e90dd0a303c1ULL;

/// Whether this effect alone holds Stamina's regeneration at zero while it
/// stands: the terms of `StaminaRegeneration`'s `disableRegen` that ask nothing
/// else (design/stat-definitions.json:32141). General_Sprint, the fifth term,
/// counts only while its source moves, so its drain says that one
/// (`StaminaRegenBlock`, abilities/held_drain.h).
bool stops_stamina_regen(uint64_t effect_record);

/// Whether the record is tagged `Effect.DisableStamRegen`, as General_Sprint and
/// General_Sprint_Roadrunner are (design/effect-records.json).
bool tagged_stamina_regen_hold(const EffectRecordCatalog& records, uint64_t effect_record);

}  // namespace aoc::abilities
