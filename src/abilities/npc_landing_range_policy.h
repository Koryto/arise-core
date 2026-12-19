#pragma once
// Landing range & hit-volume selection policy for NPC attacks.
//
// Encapsulates two combat-range invariants for creature swings:
// 1. `effective_volume_start_edge_cm`: extends `volume_start_edge_cm` for
//    authored melee hurtboxes whose targeting record omits `valid_distance`
//    (`usage_range_cm == 0`), such as `SkeletonReaper_Slice` and
//    `SkeletonReaper_Guillotine` (250 cm frontal boxes with an 800 cm StateTree
//    gate). Previously `volume_start_edge_cm` bailed out when `usage_range_cm == 0`,
//    causing `dealt_by_volume` to fall back to an 800 cm 360-degree circle.
//    Far-gate root-motion leaps (`CrawlerAutomata_Vault` 1600 cm,
//    `BanditRaider_HeavySlash` 1800 cm) remain untouched.
// 2. `bounded_lock_on_cap_cm`: prevents non-projectile lock-on swings whose
//    targeting record has `check_validity == false` (such as `Deer_Melee_Targeting`,
//    `valid_distance: 280`, or legacy `General_SingleTarget` with no plan option)
//    from hitting targets at unlimited range when the player runs away, while
//    never letting an unchecked placeholder `valid_distance` clamp below the
//    swing's own StateTree start-gate envelope (`landing_edge_cm + radii_cm`)
//    plus unchecked grace (e.g. `Crocodile_Bite_Targeting` 100 cm vs 500 cm gate).

#include "abilities/npc_attack_catalog.h"
#include "abilities/npc_attack_plan.h"

#include <optional>

namespace aoc::abilities {

/// Governs volume-vs-distance selection and lock-on reach caps for NPC swings.
class NpcLandingRangePolicy final {
public:
    /// Maximum StateTree distance gate (cm) treated as a local melee/cleave
    /// start when a targeting record authors a hit volume with `valid_distance == 0`.
    /// Gates beyond this (e.g. 1600-2400 cm root-motion leaps) keep their raw gate.
    static constexpr double kMaxLocalVolumeGateCm = 1000.0;

    /// Maximum extra grace (cm) added on top of an authored targeting
    /// `valid_distance` when `check_validity == false` (e.g. `Deer_Melee_Targeting`).
    static constexpr double kUncheckedValidDistanceGraceCm = 100.0;

    /// Effective start edge distance (cm) passed into `dealt_by_volume`.
    static double effective_volume_start_edge_cm(const world::NpcPlanOption& option,
                                                 const NpcSwing& swing,
                                                 double radii_cm) noexcept;

    /// Upper distance bound (cm, centre-to-centre) for a non-projectile lock-on
    /// landing, wrapping `lock_on_max_distance_cm` so neither an authored
    /// `valid_distance` with `check_validity == false` nor a legacy swing without
    /// a StateTree option becomes infinite-range.
    static std::optional<double> bounded_lock_on_cap_cm(const world::NpcPlanOption* option,
                                                        double landing_edge_cm,
                                                        double radii_cm,
                                                        double max_grace_cm,
                                                        bool check_validity,
                                                        double valid_distance_cm,
                                                        double swing_reach_cm) noexcept;
};

}  // namespace aoc::abilities
