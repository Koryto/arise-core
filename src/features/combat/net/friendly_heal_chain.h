#pragma once
// A heal that jumps from its recipient to another friend. Resplendent Beam's
// own hit recurses into a sphere, once per recipient, with a charge-dependent
// limit for the whole use (design/effect-records.json, Cleric_ResplendentBeam_Hit).
#include "abilities/recursion_caps.h"
#include "features/combat/net/friendly_target_order.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace aoc::net {

struct FriendlyHealTarget {
    uint64_t actor = 0;
    double x = 0, y = 0, z = 0;
    double body_radius = 0;
};

class FriendlyHealChain {
public:
    FriendlyHealChain(std::vector<FriendlyHealTarget> targets, aoc::abilities::RecursionCaps caps,
                      FriendlyHealPriorityOf priority = {});

    // The initial heal has already landed. It counts towards max_global and
    // max_per_target before a recursion can find that same actor again.
    // A supplied priority consumes the targeting record's native Sorting.
    // No callback preserves the existing policy of other callers.
    // land receives recipient, prior-hit count, and previous recipient (the
    // captured Beam hop's Source; Instigator stays the original caster).
    int continue_after(uint64_t initial,
                       const std::function<bool(const FriendlyHealTarget&, const FriendlyHealTarget&)>& reaches,
                       const std::function<void(uint64_t, int, uint64_t)>& land);

private:
    std::vector<FriendlyHealTarget> targets_;
    aoc::abilities::RecursionCaps caps_;
    aoc::abilities::HitTally tally_;
    FriendlyHealPriorityOf priority_;
    void spread(const FriendlyHealTarget& origin,
                const std::function<bool(const FriendlyHealTarget&, const FriendlyHealTarget&)>& reaches,
                const std::function<void(uint64_t, int, uint64_t)>& land);
};

}  // namespace aoc::net
