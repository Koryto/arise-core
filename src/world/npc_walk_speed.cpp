#include "world/npc_walk_speed.h"

#include "stats/stat_design_data.h"

namespace aoc::world {

namespace {
std::optional<float> to_float_bound(std::optional<double> v) noexcept {
    return v ? std::optional<float>(static_cast<float>(*v)) : std::nullopt;
}
}  // namespace

NpcWalkSpeedEvaluator::Bounds NpcWalkSpeedEvaluator::bounds(const aoc::stats::StatDesignData* design) {
    if (resolved_ && cached_design_ == design) return cached_bounds_;
    cached_design_ = design;
    resolved_ = true;
    ++resolutions_;
    const auto* definition = design ? design->definition_named("MoveSpeedMult") : nullptr;
    if (!definition) {
        cached_bounds_ = {std::nullopt, std::nullopt};
        return cached_bounds_;
    }
    cached_bounds_ = {
        to_float_bound(aoc::stats::literal_bound(definition->value_min)),
        to_float_bound(aoc::stats::literal_bound(definition->value_max)),
    };
    return cached_bounds_;
}

float NpcWalkSpeedEvaluator::move_speed_scale(const aoc::stats::StatDesignData* design,
                                              float own_base, float delta) {
    const auto [low, high] = bounds(design);
    return move_speed_mult_scale(own_base, delta, low, high);
}

float NpcWalkSpeedEvaluator::evaluate_without_effects(const aoc::stats::StatDesignData* design,
                                                      float own_base) {
    const auto [low, high] = bounds(design);
    return combined_run_speed_scale(1.0f, move_speed_mult_scale(own_base, 0.0f, low, high));
}

void NpcWalkSpeedEvaluator::invalidate() noexcept {
    cached_design_ = nullptr;
    resolved_ = false;
    cached_bounds_ = {std::nullopt, std::nullopt};
}

}  // namespace aoc::world
