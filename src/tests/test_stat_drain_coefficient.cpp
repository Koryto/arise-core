// Unit tests for aoc::combat::StatDrainCoefficient (Arcane Pollen & ArcaneBlast Mana drain).
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "features/combat/data/stat_drain_coefficient.h"
#include "stats/stat_expression.h"

#include <cassert>
#include <cmath>
#include <cstdio>

namespace {

struct StubContext final : aoc::stats::ExpressionContext {
    float call(std::string_view, const std::vector<aoc::stats::Argument>&) override { return 0.0f; }
};

}  // namespace

int main() {
    using namespace aoc::abilities;
    using namespace aoc::combat;

    StubContext ctx;

    // 1. PlantMonster_Arcane_Pollen_ManaDamage: non-Health DamageMod formula with empty terms -> 0.12.
    {
        EffectMagnitude pollen;
        pollen.name = "PlantMonster_Arcane_Pollen_ManaDamage";
        pollen.stat = "Mana";
        pollen.value = "0.12 * EvalFormula($#4547065559311335368:6064629862506364928$)";
        assert(pollen.damages());
        assert(pollen.scaled());
        assert(StatDrainCoefficient::applies(pollen));
        const auto coeff = StatDrainCoefficient::evaluate(pollen, ctx);
        assert(coeff.has_value());
        assert(std::abs(*coeff - 0.12) < 1e-6);
    }

    // 2. AnimatedArmor_Blaster_ArcaneBlast_Tick_ManaDamage: non-Health DamageMod -> 0.25.
    {
        EffectMagnitude blast;
        blast.name = "AnimatedArmor_Blaster_ArcaneBlast_Tick_ManaDamage";
        blast.stat = "Mana";
        blast.value = "0.25 * EvalFormula($#4547065559311335368:6064629862506364928$)";
        assert(StatDrainCoefficient::applies(blast));
        const auto coeff = StatDrainCoefficient::evaluate(blast, ctx);
        assert(coeff.has_value());
        assert(std::abs(*coeff - 0.25) < 1e-6);
    }

    // 3. Health magnitudes, flat Mana magnitudes, and terms-carrying magnitudes are NOT handled here.
    {
        EffectMagnitude hp;
        hp.stat = "Health";
        hp.value = "0.5 * EvalFormula($#4547065559311335368:6064629862506364928$)";
        assert(!StatDrainCoefficient::applies(hp));
        assert(!StatDrainCoefficient::evaluate(hp, ctx).has_value());

        EffectMagnitude flat_mana;
        flat_mana.stat = "Mana";
        flat_mana.value = "-50.0";
        assert(!StatDrainCoefficient::applies(flat_mana));

        EffectMagnitude with_terms;
        with_terms.stat = "Mana";
        with_terms.value = "EvalFormula($#4547065559311335368:6064629862506364928$)";
        with_terms.terms = {"0.15"};
        with_terms.term_ids = {EffectMagnitude::kBaseTerm};
        assert(!StatDrainCoefficient::applies(with_terms));
    }

    std::puts("test_stat_drain_coefficient: ok");
    return 0;
}
