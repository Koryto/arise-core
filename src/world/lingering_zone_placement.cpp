#include "world/lingering_zone_placement.h"

#include <cmath>
#include <numbers>

namespace aoc::world {

bool LingeringZonePlacement::stands_on_caster(const abilities::LingeringZone& zone) {
    return zone.origin == "Instigator" || zone.origin == "Owner" || zone.origin == "Source";
}

bool LingeringZonePlacement::hovers_at_capsule_center(const abilities::LingeringZone& zone) {
    return zone.name == "Mage_ArcaneEye";
}

double LingeringZonePlacement::ground_z(const WorldGround* ground, double x_cm, double y_cm,
                                        double actor_z_cm, double actor_standing_height_cm,
                                        double spawn_offset_z) {
    const double feet_z = actor_z_cm - actor_standing_height_cm;
    double base_z = feet_z;
    if (ground) {
        const SettleReach reach{kGroundSettleDownCm, kGroundSettleRiseCm, false};
        if (const auto settled = ground->settle(x_cm, y_cm, feet_z, GroundAgent{}, reach))
            base_z = settled->z;
    }
    return base_z + spawn_offset_z;
}

double LingeringZonePlacement::attached_world_z(double owner_z_cm, double owner_standing_height_cm,
                                                const abilities::LingeringZone& zone) {
    if (hovers_at_capsule_center(zone)) return owner_z_cm;
    return owner_z_cm - owner_standing_height_cm;
}

std::array<double, 3> LingeringZonePlacement::attachment_offset_for(
    const abilities::LingeringZone& zone) {
    if (zone.attachment_offset) return *zone.attachment_offset;
    if (hovers_at_capsule_center(zone)) return {0.0, 0.0, kPlayerStandingHeightCm};
    return {0.0, 0.0, 0.0};
}

std::array<double, 3> LingeringZonePlacement::apply_spawn_offset(
    double x_cm, double y_cm, double z_cm, double yaw_deg, const std::array<double, 3>& offset) {
    const double yaw = yaw_deg * std::numbers::pi / 180.0;
    const double cos_yaw = std::cos(yaw);
    const double sin_yaw = std::sin(yaw);
    return {x_cm + offset[0] * cos_yaw - offset[1] * sin_yaw,
            y_cm + offset[0] * sin_yaw + offset[1] * cos_yaw,
            z_cm + offset[2]};
}

std::array<double, 3> LingeringZonePlacement::resolve_caster_spot(
    const WorldGround* ground, const std::array<double, 3>& caster_pos,
    double caster_yaw_deg, double caster_standing_height_cm,
    const abilities::LingeringZone& zone,
    const std::optional<std::array<double, 3>>& trigger_location) {
    if (trigger_location && !stands_on_caster(zone)) return *trigger_location;

    double x = caster_pos[0];
    double y = caster_pos[1];
    double offset_z = 0.0;
    if (zone.spawn_offset && stands_on_caster(zone)) {
        const auto shifted = apply_spawn_offset(x, y, 0.0, caster_yaw_deg, *zone.spawn_offset);
        x = shifted[0];
        y = shifted[1];
        offset_z = shifted[2];
    }

    const double z = zone.follows_owner()
        ? attached_world_z(caster_pos[2], caster_standing_height_cm, zone) + offset_z
        : ground_z(ground, x, y, caster_pos[2], caster_standing_height_cm, offset_z);
    return {x, y, z};
}

std::array<double, 3> LingeringZonePlacement::resolve_creature_spot(
    const WorldGround* ground, const std::array<double, 3>& anchor_pos,
    double anchor_standing_height_cm, const abilities::LingeringZone& zone,
    double anchor_yaw_deg) {
    double x = anchor_pos[0];
    double y = anchor_pos[1];
    double offset_z = 0.0;
    if (zone.spawn_offset && stands_on_caster(zone)) {
        const auto shifted = apply_spawn_offset(x, y, 0.0, anchor_yaw_deg, *zone.spawn_offset);
        x = shifted[0];
        y = shifted[1];
        offset_z = shifted[2];
    }
    const double z = zone.follows_owner()
        ? attached_world_z(anchor_pos[2], anchor_standing_height_cm, zone) + offset_z
        : ground_z(ground, x, y, anchor_pos[2], anchor_standing_height_cm, offset_z);
    return {x, y, z};
}

}  // namespace aoc::world
