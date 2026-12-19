#include "abilities/npc_landing_range_policy.h"

#include <algorithm>

namespace aoc::abilities {

double NpcLandingRangePolicy::effective_volume_start_edge_cm(const world::NpcPlanOption& option,
                                                             const NpcSwing& swing,
                                                             double radii_cm) noexcept {
    const double base = volume_start_edge_cm(option, swing, radii_cm);
    // When the targeting record authored an explicit hit volume (`reach_from_record`)
    // without a `valid_distance` (`usage_range_cm <= 0`), and the swing is a local
    // stationary melee/cleave (no lunges, not a charge, gate <= 1000 cm), cap the
    // start edge to the volume's own edge reach so `dealt_by_volume` honors the
    // frontal box/cone instead of falling back to an 800 cm 360-degree circle.
    if (swing.reach_from_record && !(swing.usage_range_cm > 0.0) &&
        !swing.charges && swing.lunges.empty() &&
        option.within_cm && *option.within_cm > 0.0 && *option.within_cm <= kMaxLocalVolumeGateCm) {
        const double clamped = std::max(0.0, swing.reach_cm - std::max(0.0, radii_cm));
        return std::min(base, clamped);
    }
    return base;
}

std::optional<double> NpcLandingRangePolicy::bounded_lock_on_cap_cm(const world::NpcPlanOption* option,
                                                                    double landing_edge_cm,
                                                                    double radii_cm,
                                                                    double max_grace_cm,
                                                                    bool check_validity,
                                                                    double valid_distance_cm,
                                                                    double swing_reach_cm) noexcept {
    auto cap = lock_on_max_distance_cm(option, landing_edge_cm, radii_cm, max_grace_cm,
                                       check_validity, valid_distance_cm);

    // An authored `valid_distance` on a lock-on record with `check_validity == false`
    // (e.g. `Deer_Melee_Targeting`, `valid_distance: 280`) still bounds melee reach
    // with a modest grace so players running out of melee are not struck from ~8 m.
    // Because retail ignores `valid_distance` when `check_validity == false`, many
    // targeting records leave a placeholder smaller than the StateTree's own start
    // gate (`Crocodile_Bite_Targeting` 100 cm vs 360 cm chase / 500 cm gate,
    // `Dunir_Mage_ForgeBurst_Targeting` 200 cm vs 1500 cm gate, `Najash_Hunter_Melee`
    // 300 cm vs 425 cm gate). Floor the unchecked cap at the swing's own start-gate
    // envelope (`landing_edge_cm + radii_cm`) plus the unchecked grace so swings
    // started legally inside their gate cannot be rejected out of hand (#1963).
    if (!check_validity && valid_distance_cm > 0.0) {
        const double grace = max_grace_cm > 0.0 ? std::min(max_grace_cm, kUncheckedValidDistanceGraceCm) : 0.0;
        const bool has_gate = option && option->within_cm && *option->within_cm > 0.0 && landing_edge_cm > 0.0;
        const double gate_floor = has_gate ? (landing_edge_cm + std::max(0.0, radii_cm) + grace) : 0.0;
        const double authored_cap = std::max(valid_distance_cm + grace, gate_floor);
        cap = cap ? std::min(*cap, authored_cap) : authored_cap;
    }

    // Legacy swings without a StateTree option (or unbounded options) with
    // `check_validity == false` and `valid_distance == 0` must still be bounded
    // by the swing's own reach plus grace rather than landing at infinite distance.
    if (!cap && !check_validity && swing_reach_cm > 0.0 && max_grace_cm > 0.0) {
        cap = swing_reach_cm + max_grace_cm;
    }

    return cap;
}

}  // namespace aoc::abilities
