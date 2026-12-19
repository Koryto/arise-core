#include "abilities/npc_hit_volume_policy.h"

namespace aoc::abilities {

bool NpcHitVolumePolicy::has_usable_volume(const std::vector<AbilityReach>& volumes,
                                           double scale) noexcept {
    if (volumes.empty()) return false;
    return volumes_forward_reach_cm(volumes, scale) > 0.0;
}

bool NpcHitVolumePolicy::has_aoe_origin(const std::vector<AbilityReach>& volumes) noexcept {
    for (const auto& volume : volumes) {
        if (volume.aoe_origin()) return true;
    }
    return false;
}

bool NpcHitVolumePolicy::should_evaluate_by_volume(bool hit_volumes_enabled,
                                                   const std::vector<AbilityReach>& volumes,
                                                   bool in_place,
                                                   bool has_lunge_or_charge_travel,
                                                   bool swing_reaches_by_volume,
                                                   double start_edge_cm,
                                                   double body_radius_cm,
                                                   double volume_slack_cm,
                                                   double scale,
                                                   bool aoe_origin) noexcept {
    if (!hit_volumes_enabled || !has_usable_volume(volumes, scale)) return false;
    if (in_place || has_lunge_or_charge_travel || aoe_origin || has_aoe_origin(volumes)) return true;
    const double landing_reach = volumes_forward_reach_cm(volumes, scale);
    return swing_reaches_by_volume ||
           dealt_by_volume(landing_reach, start_edge_cm, body_radius_cm, volume_slack_cm);
}

}  // namespace aoc::abilities
