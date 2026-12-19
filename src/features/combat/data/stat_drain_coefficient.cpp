#include "features/combat/data/stat_drain_coefficient.h"

namespace aoc::combat {

bool StatDrainCoefficient::applies(const abilities::EffectMagnitude& magnitude) noexcept {
    return !magnitude.stat.empty() && magnitude.stat != "Health" &&
           magnitude.scaled() && magnitude.terms.empty();
}

std::optional<double> StatDrainCoefficient::evaluate(const abilities::EffectMagnitude& magnitude,
                                                     stats::ExpressionContext& context) {
    if (!applies(magnitude)) return std::nullopt;
    const auto read = magnitude.heals()
        ? abilities::damage_mod_coefficient(
              magnitude, context,
              abilities::EffectMagnitude::kHealingModFormulaId, "HealingMod", "BV")
        : abilities::damage_mod_coefficient(
              magnitude, context,
              abilities::EffectMagnitude::kDamageModFormulaId, "DamageMod", "Base");
    return read.value;
}

}  // namespace aoc::combat
