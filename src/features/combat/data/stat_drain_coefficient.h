#pragma once
// Coefficient extractor for non-Health `DamageMod` / `HealingMod` stat magnitudes
// in `EffectEngine::move_stats` (such as `PlantMonster_Arcane_Pollen_ManaDamage`
// and `AnimatedArmor_Blaster_ArcaneBlast_Tick_ManaDamage`).
//
// In `design/effect-records.json`, Mana/Stamina drain magnitudes authored as
// `"0.12 * EvalFormula(DamageMod)"` with an empty `terms` array return that raw
// `EvalFormula(...)` string from `EffectMagnitude::amount()`. `EffectEngine::amount_of`
// passes it to `number_of(...)`, which cannot evaluate `EvalFormula` and throws
// `ExpressionError`, silently dropping the Mana drain.
//
// `StatDrainCoefficient` delegates those formula-valued scaled magnitudes to
// `aoc::abilities::damage_mod_coefficient`, returning the linear coefficient
// (e.g. `0.12`) so `EffectEngine::move_scaled` drains Mana/Stamina cleanly
// against caster power.

#include "abilities/damage_mod_coefficient.h"
#include "abilities/effect_record_catalog.h"
#include "stats/stat_expression.h"

#include <optional>

namespace aoc::combat {

/// Resolves formula-valued `DamageMod` / `HealingMod` coefficients for non-Health stat moves.
class StatDrainCoefficient final {
public:
    /// Returns true when `magnitude` is a non-Health scaled magnitude whose
    /// `amount()` carries a raw `EvalFormula(...)` (`terms.empty()`).
    static bool applies(const abilities::EffectMagnitude& magnitude) noexcept;

    /// Evaluates the linear `DamageMod` or `HealingMod` coefficient for `magnitude`
    /// against `context`, or `std::nullopt` if refused or not applicable.
    static std::optional<double> evaluate(const abilities::EffectMagnitude& magnitude,
                                          stats::ExpressionContext& context);
};

}  // namespace aoc::combat
