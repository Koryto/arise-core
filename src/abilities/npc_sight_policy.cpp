#include "abilities/npc_sight_policy.h"

namespace aoc::abilities {

bool NpcSightPolicy::requires_los_to_cast(bool ability_los_at_use,
                                          bool chase_checks_los_at_arrival,
                                          const NpcSwing& swing) noexcept {
    if (ability_los_at_use) return true;
    if (!chase_checks_los_at_arrival) return false;
    for (const auto& landing : swing.landings) {
        if (landing.kind != NpcLandingKind::Self && landing.line_of_sight) {
            return true;
        }
    }
    return false;
}

}  // namespace aoc::abilities
