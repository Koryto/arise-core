#include "world/npc_walk_speed.h"
#include "stats/stat_design_data.h"

#include <cassert>
#include <cmath>
#include <filesystem>
#include <iostream>

int main() {
    aoc::world::NpcWalkSpeedEvaluator evaluator;

    // 1. Null StatDesignData resolves once to unbounded (nullopt, nullopt).
    const auto empty_bounds = evaluator.bounds(nullptr);
    assert(!empty_bounds.first.has_value() && !empty_bounds.second.has_value());
    assert(evaluator.resolutions() == 1);
    assert(evaluator.evaluate_without_effects(nullptr, 1.15f) == 1.15f);
    assert(evaluator.resolutions() == 1);  // cached

    // 2. Real design/ StatDesignData parses MoveSpeedMult bounds once and reuses them.
    const auto design_dir = std::filesystem::path(AOC_REPO_ROOT) / "design";
    const auto design = aoc::stats::StatDesignData::load({
        (design_dir / "stat-definitions.json").string(),
        (design_dir / "stat-initializers.json").string(),
        (design_dir / "stat-equations.json").string(),
        (design_dir / "stat-curves.json").string(),
    });
    const auto* def = design.definition_named("MoveSpeedMult");
    assert(def != nullptr);

    const auto expected_low = aoc::stats::literal_bound(def->value_min);
    const auto expected_high = aoc::stats::literal_bound(def->value_max);
    const auto b = evaluator.bounds(&design);
    assert(b.first.has_value() == expected_low.has_value());
    assert(b.second.has_value() == expected_high.has_value());
    if (expected_low) assert(std::abs(*b.first - static_cast<float>(*expected_low)) < 1e-6f);
    if (expected_high) assert(std::abs(*b.second - static_cast<float>(*expected_high)) < 1e-6f);
    assert(evaluator.resolutions() == 2);

    // Fast path matches full move_speed_mult_scale with 0 delta without re-parsing.
    for (const float base : {0.05f, 0.5f, 1.0f, 1.15f, 5.0f}) {
        const float want = aoc::world::combined_run_speed_scale(
            1.0f, aoc::world::move_speed_mult_scale(base, 0.0f, b.first, b.second));
        const float got = evaluator.evaluate_without_effects(&design, base);
        assert(std::abs(got - want) < 1e-6f);
    }
    assert(std::abs(evaluator.move_speed_scale(&design, 1.0f, -0.35f) -
                    aoc::world::move_speed_mult_scale(1.0f, -0.35f, b.first, b.second)) < 1e-6f);
    assert(evaluator.resolutions() == 2);

    // 3. Invalidation forces re-resolution on next call.
    evaluator.invalidate();
    (void)evaluator.bounds(&design);
    assert(evaluator.resolutions() == 3);

    std::cout << "test_npc_walk_speed: all passed\n";
    return 0;
}
