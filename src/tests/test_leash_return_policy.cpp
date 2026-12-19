// ============================================================================
//  tests/test_leash_return_policy.cpp
//
//  Unit tests for aoc::world::LeashReturnPolicy (#1933):
//   - Walk timeout / ground-stuck / cliff-tier mismatch snaps return walks
//     to their destination instead of stranding leashing creatures.
//   - Clean arrivals within arrival + tolerance do not snap.
//   - Combat/ambient walkers (chase, back, ambient, lunge, push) yield to
//     leash/walk-home, while existing leash, walk-home, and GM `!walk` are
//     preserved.
// ============================================================================
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "world/leash_return_policy.h"

#include <cassert>
#include <iostream>
#include <string_view>

using aoc::world::LeashReturnPolicy;

int main() {
    // Non-return walks (chase, ambient, push, lunge) never trigger destination snap.
    {
        LeashReturnPolicy::ReturnStopCheck check;
        check.is_return_walk = false;
        check.step_arrived = false;
        check.ground_stuck = true;
        check.x_cm = 0.0;
        check.goal_x_cm = 5000.0;
        const auto decision = LeashReturnPolicy::needs_destination_snap(check);
        assert(!decision.snap);
    }

    // Clean arrival at leash point within arrival radius + small slope difference: no snap.
    {
        LeashReturnPolicy::ReturnStopCheck check;
        check.is_return_walk = true;
        check.step_arrived = true;
        check.ground_stuck = false;
        check.x_cm = -860400.0;
        check.y_cm = 574000.0;
        check.z_cm = 25260.0;
        check.goal_x_cm = -860450.0;
        check.goal_y_cm = 574006.0;
        check.goal_z_cm = 25290.0;
        check.arrival_cm = 100.0;
        const auto decision = LeashReturnPolicy::needs_destination_snap(check);
        assert(!decision.snap);
    }

    // Warlord Trugz (#1933): hit cliff wall, then walk timed out 3.4 s later before stuck_home_seconds.
    {
        LeashReturnPolicy::ReturnStopCheck check;
        check.is_return_walk = true;
        check.step_arrived = false;
        check.ground_stuck = true;
        check.x_cm = -862053.0;
        check.y_cm = 574726.0;
        check.z_cm = 23990.0;
        check.goal_x_cm = -860450.0;
        check.goal_y_cm = 574006.0;
        check.goal_z_cm = 25290.0;
        check.arrival_cm = 50.0;
        const auto decision = LeashReturnPolicy::needs_destination_snap(check);
        assert(decision.snap);
        assert(std::string_view(decision.reason).find("ground blocked") != std::string_view::npos);
    }

    // Walk timed out without being flagged ground_stuck (e.g., long detour ran out of seconds_left).
    {
        LeashReturnPolicy::ReturnStopCheck check;
        check.is_return_walk = true;
        check.step_arrived = false;
        check.ground_stuck = false;
        check.x_cm = 0.0;
        check.y_cm = 0.0;
        check.z_cm = 1000.0;
        check.goal_x_cm = 800.0;
        check.goal_y_cm = 0.0;
        check.goal_z_cm = 1000.0;
        check.arrival_cm = 50.0;
        const auto decision = LeashReturnPolicy::needs_destination_snap(check);
        assert(decision.snap);
        assert(std::string_view(decision.reason).find("timed out") != std::string_view::npos);
    }

    // Step reported arrived, but creature stopped horizontally short (e.g., last step obstructed).
    {
        LeashReturnPolicy::ReturnStopCheck check;
        check.is_return_walk = true;
        check.step_arrived = true;
        check.ground_stuck = false;
        check.x_cm = 0.0;
        check.y_cm = 0.0;
        check.z_cm = 1000.0;
        check.goal_x_cm = 400.0;
        check.goal_y_cm = 0.0;
        check.goal_z_cm = 1000.0;
        check.arrival_cm = 50.0;
        const auto decision = LeashReturnPolicy::needs_destination_snap(check);
        assert(decision.snap);
        assert(std::string_view(decision.reason).find("short") != std::string_view::npos);
    }

    // Horizontally aligned beneath a cliff overhang (2D step_walk arrived, Z off by 13 m).
    {
        LeashReturnPolicy::ReturnStopCheck check;
        check.is_return_walk = true;
        check.step_arrived = true;
        check.ground_stuck = false;
        check.x_cm = -860450.0;
        check.y_cm = 574006.0;
        check.z_cm = 23990.0;
        check.goal_x_cm = -860450.0;
        check.goal_y_cm = 574006.0;
        check.goal_z_cm = 25290.0;
        check.arrival_cm = 50.0;
        const auto decision = LeashReturnPolicy::needs_destination_snap(check);
        assert(decision.snap);
        assert(std::string_view(decision.reason).find("elevation") != std::string_view::npos);
    }

    // Preemption rules: chase, back, ambient, lunge, push all yield; leash, home, GM walk do not.
    assert(LeashReturnPolicy::may_preempt_for_return({.leash = false, .home = false, .gm_walk = false}));
    assert(!LeashReturnPolicy::may_preempt_for_return({.leash = true, .home = false, .gm_walk = false}));
    assert(!LeashReturnPolicy::may_preempt_for_return({.leash = false, .home = true, .gm_walk = false}));
    assert(!LeashReturnPolicy::may_preempt_for_return({.leash = false, .home = false, .gm_walk = true}));

    std::cout << "leash return policy: all checks passed\n";
    return 0;
}
