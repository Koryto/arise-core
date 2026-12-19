// features/relevancy/data/relevancy_tiers.h: retail's tiers and radii, and when the switch steps between them.
#include "features/relevancy/data/relevancy_tiers.h"

#include <cassert>
#include <iostream>

using aoc::relevancy::Rules;
using aoc::relevancy::Tier;
using aoc::relevancy::TierSwitch;

namespace {
// `seconds` of passes of `ms` each, 60 a second, from `t`; true when any of them stepped. `t` ends where they did.
bool run(TierSwitch& sw, double ms, double seconds, double& t) {
    bool stepped = false;
    for (int i = 0, n = static_cast<int>(seconds * 60); i < n; ++i) {
        t += 1.0 / 60;
        stepped = sw.pass(ms, t) || stepped;
    }
    return stepped;
}
}  // namespace

int main() {
    // Player relevancy radii per tier, applied equally to creatures so NPCs do not pop out closer than players.
    assert(aoc::relevancy::radii_of(Tier::Balanced).player_cm == 11000 && aoc::relevancy::radii_of(Tier::Balanced).character_cm == 11000);
    assert(aoc::relevancy::radii_of(Tier::Performance).player_cm == 8000 && aoc::relevancy::radii_of(Tier::Performance).character_cm == 8000);
    assert(aoc::relevancy::radii_of(Tier::UltraPerformance).player_cm == 6000 && aoc::relevancy::radii_of(Tier::UltraPerformance).character_cm == 6000);
    assert(aoc::relevancy::radii_of(Tier::Unrestrained).player_cm == 0);

    {
        TierSwitch sw;
        double t = 0;
        assert(sw.tier() == Tier::Balanced);
        // Within budget: nothing moves, and it never steps up past Balanced.
        assert(!run(sw, 3.0, 60, t) && sw.tier() == Tier::Balanced);
        // Over budget: one step at the first full window, the next only once the first has settled (10 s).
        assert(run(sw, 12.0, 4.5, t) && sw.tier() == Tier::Performance && sw.last_mean_ms() > 8.0);
        assert(!run(sw, 12.0, 5.0, t) && sw.tier() == Tier::Performance);
        assert(run(sw, 12.0, 6.0, t) && sw.tier() == Tier::UltraPerformance);
        // The heaviest stays the heaviest.
        assert(!run(sw, 30.0, 30.0, t) && sw.tier() == Tier::UltraPerformance);
        // Between the thresholds nothing moves either way.
        assert(!run(sw, 6.0, 60.0, t) && sw.tier() == Tier::UltraPerformance);
        // Room again: up one step, the next one 30 s later.
        assert(run(sw, 2.0, 4.5, t) && sw.tier() == Tier::Performance);
        assert(!run(sw, 2.0, 25.0, t) && sw.tier() == Tier::Performance);
        assert(run(sw, 2.0, 8.0, t) && sw.tier() == Tier::Balanced);
        assert(!run(sw, 2.0, 60.0, t) && sw.tier() == Tier::Balanced);
    }
    {
        // A lone spike inside a window of good passes does not step: the window's mean decides.
        TierSwitch sw;
        double t = 0;
        run(sw, 3.0, 1.0, t);
        t += 1.0 / 60;
        assert(!sw.pass(200.0, t));
        assert(!run(sw, 3.0, 1.5, t) && sw.tier() == Tier::Balanced);
    }
    {
        // Unrestrained as the lightest: it starts there and comes back to it.
        Rules rules;
        rules.lightest = Tier::Unrestrained;
        TierSwitch sw(rules);
        double t = 0;
        assert(sw.tier() == Tier::Unrestrained);
        assert(run(sw, 12.0, 4.5, t) && sw.tier() == Tier::Balanced);
        assert(run(sw, 2.0, 34.0, t) && sw.tier() == Tier::Unrestrained);
    }
    std::cout << "test_relevancy_tiers: all passed\n";
    return 0;
}
