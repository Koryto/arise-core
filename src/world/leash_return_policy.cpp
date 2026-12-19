// ============================================================================
//  world/leash_return_policy.cpp
//
//  See leash_return_policy.h.
// ============================================================================
#include "world/leash_return_policy.h"

#include <algorithm>
#include <cmath>

namespace aoc { namespace world {

LeashReturnPolicy::SnapDecision LeashReturnPolicy::needs_destination_snap(
    const ReturnStopCheck& check) noexcept {
    if (!check.is_return_walk) return {};
    if (check.ground_stuck) {
        return {true, "ground blocked before reaching destination"};
    }
    if (!check.step_arrived) {
        return {true, "walk timed out before reaching destination"};
    }
    const double dx = check.goal_x_cm - check.x_cm;
    const double dy = check.goal_y_cm - check.y_cm;
    const double horizontal_gap = std::hypot(dx, dy);
    const double max_horizontal = std::max(0.0, check.arrival_cm) + kHorizontalToleranceCm;
    if (horizontal_gap > max_horizontal) {
        return {true, "stopped short of destination"};
    }
    const double vertical_gap = std::abs(check.goal_z_cm - check.z_cm);
    if (vertical_gap > kVerticalToleranceCm) {
        return {true, "stopped off destination elevation"};
    }
    return {};
}

bool LeashReturnPolicy::may_preempt_for_return(const ActiveWalkFlags& flags) noexcept {
    return !flags.leash && !flags.home && !flags.gm_walk;
}

}}  // namespace aoc::world
