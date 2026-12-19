#include "abilities/npc_volume_scale_policy.h"

#include <cmath>

namespace aoc::abilities {

double NpcVolumeScalePolicy::effective_volume_scale(double melee_reach_scale,
                                                    double actor_default_scale) noexcept {
    const double base = (std::isfinite(melee_reach_scale) && melee_reach_scale > 0.0)
        ? melee_reach_scale
        : 1.0;
    const double actor = (std::isfinite(actor_default_scale) && actor_default_scale > 0.0)
        ? actor_default_scale
        : 1.0;
    return base * actor;
}

}  // namespace aoc::abilities
