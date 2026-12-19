// ============================================================================
//  tests/test_active_gatherable_views.cpp
//
//  Unit tests for aoc::world::ActiveGatherableViews (Perf/OOP Wave 8).
// ============================================================================
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "world/gathering/active_gatherable_views.h"

#include <cassert>
#include <iostream>

using aoc::world::ActiveGatherableViews;

int main() {
    ActiveGatherableViews active;
    assert(!active.has_non_dormant());
    assert(!active.has_shown_gathered());

    // Newly opened view: not dormant, not shown gathered.
    active.sync(101, /*dormant=*/false, /*shown_gathered=*/false);
    assert(active.has_non_dormant());
    assert(active.non_dormant().count(101) == 1);
    assert(!active.has_shown_gathered());

    // Transitions to dormant after Pass 1 closes dormancy.
    active.sync(101, /*dormant=*/true, /*shown_gathered=*/false);
    assert(!active.has_non_dormant());
    assert(!active.has_shown_gathered());

    // Node harvested: reopened (!dormant) and marked shown_gathered.
    active.sync(101, /*dormant=*/false, /*shown_gathered=*/true);
    assert(active.non_dormant().count(101) == 1);
    assert(active.shown_gathered().count(101) == 1);

    // Goes dormant again while still shown_gathered (waiting for respawn).
    active.sync(101, /*dormant=*/true, /*shown_gathered=*/true);
    assert(!active.has_non_dormant());
    assert(active.shown_gathered().count(101) == 1);

    // Respawn delta sent: reopened (!dormant), shown_gathered cleared.
    active.sync(101, /*dormant=*/false, /*shown_gathered=*/false);
    assert(active.non_dormant().count(101) == 1);
    assert(!active.has_shown_gathered());

    // Second node + erase removes from both sets.
    active.sync(202, /*dormant=*/false, /*shown_gathered=*/true);
    assert(active.non_dormant().size() == 2);
    assert(active.shown_gathered().size() == 1);

    active.erase(202);
    assert(active.non_dormant().size() == 1);
    assert(!active.has_shown_gathered());

    // Clear resets both sets.
    active.clear();
    assert(!active.has_non_dormant());
    assert(!active.has_shown_gathered());

    std::cout << "active gatherable views: all checks passed\n";
    return 0;
}
