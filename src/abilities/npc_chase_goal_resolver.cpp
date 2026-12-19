#include "abilities/npc_chase_goal_resolver.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace aoc::abilities {

std::optional<double> NpcChaseGoalResolver::narrowed_arrival_edge_cm(
    const world::NpcCombatPlan& plan,
    const NpcPlannedRotation& planned,
    double base_arrival_edge_cm,
    const std::function<bool(const world::NpcPlanOption&)>& is_cc_disabled) {
    if (base_arrival_edge_cm <= kRangedStopThresholdCm || !is_cc_disabled) {
        return std::nullopt;
    }

    bool any_ranged_disabled = false;
    bool any_ranged_usable = false;
    double best_melee_within_cm = std::numeric_limits<double>::infinity();

    const size_t count = std::min(plan.options.size(), planned.swings.size());
    for (size_t i = 0; i < count; ++i) {
        const auto& option = plan.options[i];
        const auto& swing = planned.swings[i];
        if (!swing || swing->landings.empty()) continue;
        if (!option.within_cm || *option.within_cm <= 0.0) continue;

        const double reach = *option.within_cm;
        const bool disabled = is_cc_disabled(option);
        if (reach > kRangedStopThresholdCm) {
            if (disabled) {
                any_ranged_disabled = true;
            } else {
                any_ranged_usable = true;
            }
        } else if (!disabled && (!option.beyond_cm || *option.beyond_cm <= 0.0)) {
            best_melee_within_cm = std::min(best_melee_within_cm, reach);
        }
    }

    if (!any_ranged_disabled || any_ranged_usable ||
        !std::isfinite(best_melee_within_cm)) {
        return std::nullopt;
    }

    const double narrowed = std::max(kMinMeleeArrivalCm, best_melee_within_cm * kMeleeArrivalScale);
    if (narrowed >= base_arrival_edge_cm) return std::nullopt;
    return narrowed;
}

}  // namespace aoc::abilities
