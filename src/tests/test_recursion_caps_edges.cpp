// land_capped's two default members (recursion_caps.h:39,41): a default-constructed RecursionCaps strikes an actor once per use, and enforces that cap.
#include "abilities/recursion_caps.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <functional>
#include <iostream>
#include <optional>
#include <vector>

using aoc::abilities::HitTally;
using aoc::abilities::land_capped;
using aoc::abilities::RecursionCaps;

namespace {

// One firing of one record over `candidates`, every candidate passing
// `allows` and every landing answering: returns what landed, and appends the
// actors landed, in order, to `landed`.
int fire(const std::vector<uint64_t>& candidates, const RecursionCaps& caps, HitTally& tally,
         std::vector<uint64_t>& landed) {
    return land_capped(candidates, caps, tally, [](size_t) { return true; },
                       [&](size_t i) -> std::optional<std::function<void()>> {
                           const uint64_t actor = candidates[i];
                           return [&landed, actor] { landed.push_back(actor); };
                       });
}

}  // namespace

int main() {
    // The defaults the header states: no cap on the firing or the use, one
    // strike per actor, and the per-actor cap enforced.
    {
        const RecursionCaps defaults;
        assert(!defaults.max_targets);
        assert(defaults.max_per_target == 1);
        assert(!defaults.max_global);
        assert(defaults.enforce_per_target);
    }

    // The same actor listed twice in one firing: the second is skipped, not
    // landed. Traced through the loop with `max_per_target` 1 -- i=0 reads
    // per_actor[7] as 0, lands and counts it to 1; i=1 reads 1, `1 >= 1`
    // holds, `continue` -- and the different actor after it still lands, so
    // the skip costs the firing nothing.
    {
        HitTally tally;
        std::vector<uint64_t> landed;
        const std::vector<uint64_t> candidates{7, 7, 8};
        const RecursionCaps caps;   // every member at its default
        assert(fire(candidates, caps, tally, landed) == 2);
        assert((landed == std::vector<uint64_t>{7, 8}));
        assert(tally.per_actor[7] == 1);
        assert(tally.per_actor[8] == 1);
        assert(tally.total == 2);

        // A later firing in the same use, with `max_targets` unset so nothing
        // else can end it: both actors read 1, both are skipped, nothing lands
        // and the use's counts stand where the first firing left them.
        assert(fire(candidates, caps, tally, landed) == 0);
        assert(landed.size() == 2);
        assert(tally.per_actor[7] == 1 && tally.per_actor[8] == 1);
        assert(tally.total == 2);
    }

    // `enforce_per_target`'s default alone: the cap is named outright at 1 and
    // only the enforcement is left at its default, so an actor already
    // counted once in this use is skipped (1 >= 1) while the next one lands
    // and takes the use's total from its earlier landing to 2.
    {
        HitTally tally;
        tally.per_actor[9] = 1;    // one earlier landing in this use
        tally.total = 1;           // the use total that landing left behind
        std::vector<uint64_t> landed;
        const std::vector<uint64_t> candidates{9, 10};
        RecursionCaps caps;
        caps.max_per_target = 1;   // named, not defaulted; enforcement defaulted
        assert(fire(candidates, caps, tally, landed) == 1);
        assert((landed == std::vector<uint64_t>{10}));
        assert(tally.per_actor[9] == 1);
        assert(tally.per_actor[10] == 1);
        assert(tally.total == 2);

        // Both actors are on the map, each counted once: the skipped one kept
        // the count it came in with, the landed one gained its first.
        assert(tally.per_actor.size() == 2);
    }

    // The cap is per use, not per firing: spend one use on the same pair --
    // two firings, the second landing nothing -- then begin a new use with the
    // fresh HitTally the header describes ("Cleared when a new use of the
    // ability begins") and the very same firing lands both again.
    {
        const std::vector<uint64_t> candidates{7, 7, 8};
        const RecursionCaps caps;
        HitTally spent;
        std::vector<uint64_t> first;
        assert(fire(candidates, caps, spent, first) == 2);
        assert(fire(candidates, caps, spent, first) == 0);
        assert(spent.total == 2);

        HitTally fresh;   // a new use of the ability begins
        std::vector<uint64_t> second;
        assert(fire(candidates, caps, fresh, second) == 2);
        assert((second == std::vector<uint64_t>{7, 8}));
        assert(fresh.per_actor[7] == 1 && fresh.total == 2);
        assert(first.size() == 2);
    }

    std::cout << "test_recursion_caps_edges: ok\n";
    return 0;
}
