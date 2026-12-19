#pragma once
// Chase-stop resolver for crowd-controlled (silenced) ranged NPCs.
//
// Ranged casters like `ST_GoblinSeer` and `ST_GoblinFlameShaman` author a
// 1600 cm StateTree `chase.arrival_cm` alongside both ranged spells (`within_cm`
// 2400) and a melee fallback (`GoblinShaman_Bludgeon`, `within_cm` 240). When
// Silence disables every ranged option, `plan_chase_stop` previously still
// stopped the creature at 1600 cm so it stood idle at range instead of closing
// to bludgeon its target.
//
// `NpcChaseGoalResolver` inspects the plan's usable offensive options and
// narrows `arrival_edge_cm` to the melee option's reach when all ranged options
// are disabled by standing crowd control.

#include "abilities/npc_attack_plan.h"

#include <functional>
#include <optional>

namespace aoc::abilities {

/// Computes an adjusted chase arrival distance (edge-to-edge cm) when CC disables ranged options.
class NpcChaseGoalResolver final {
public:
    /// Minimum chase stop distance (cm) considered a ranged caster stop.
    static constexpr double kRangedStopThresholdCm = 500.0;

    /// Fraction of the melee option's `within_cm` used as the narrowed stop distance.
    static constexpr double kMeleeArrivalScale = 0.8;

    /// Floor for the narrowed melee arrival edge distance (cm).
    static constexpr double kMinMeleeArrivalCm = 120.0;

    /// Returns a narrowed chase arrival edge distance (cm) when `base_arrival_edge_cm`
    /// is a ranged stop (> 500 cm), every ranged offensive option is disabled by
    /// `is_cc_disabled`, and at least one usable melee offensive option exists in
    /// `plan`/`planned`. Returns `std::nullopt` when no narrowing is needed.
    static std::optional<double> narrowed_arrival_edge_cm(
        const world::NpcCombatPlan& plan,
        const NpcPlannedRotation& planned,
        double base_arrival_edge_cm,
        const std::function<bool(const world::NpcPlanOption&)>& is_cc_disabled);
};

}  // namespace aoc::abilities
