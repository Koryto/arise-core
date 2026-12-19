#pragma once
// Where a creature's hit lands: in the volume its targeting record names, in
// the creature's own frame at the moment the hit is dealt (round 2, stage
// 2.3; docs/creature-ai.md, "Hit windows and volumes").
//
// Retail's client dispatches a hit -- a point notify, and every tick of a
// window -- to whoever stands in the hit's targeting volume
// (`UAoCAnimNotifyState_AbilityHit::NotifyStateTick` protocol-ref and the point
// notify's dispatch protocol-ref, SEEN; round 2, angle 2). A box, a sphere, a
// capsule or a cone, placed ahead of the creature, turned with it: a step
// sideways out of the raider's HeavySlash box escapes it, its LeapStrike's
// 3 m sphere about it does not. The flat test is `AbilityReach::contains`,
// the one a player's own swing asks; the height is the floors' difference
// beyond the reach slack (`NpcAggro::reach_dz_cm`), held to the volume's own
// height and the player's.
#include "abilities/targeting_catalog.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace aoc::abilities {

/// Forward reach of a single static (un-animated) volume snapshot at `scale`.
inline double static_volume_forward_reach_cm(const AbilityReach& volume, double scale = 1.0) {
    switch (volume.shape) {
        case 1: return (volume.offset_x + volume.extent_x) * scale;
        case 3: {
            const auto axis = volume.capsule_axis();
            return (volume.offset_x + std::abs(axis[0]) * volume.capsule_segment_half() + volume.radius) * scale;
        }
        case 4: return (volume.offset_x + volume.max_reach) * scale;
        default: return (volume.offset_x + volume.radius) * scale;
    }
}

/// How far ahead of the creature's centre a volume reaches along its
/// forward axis, at `scale`: a box's far face, a sphere's or a capsule's far
/// edge, a cone's length past its origin. For animated volumes (e.g.
/// expanding waves like `ElderDragon_Fire_HeavyStomp_Targeting` and
/// `ElderDragon_Fire_HeatWave_Targeting` whose `capsule_radius` grows from
/// 0 to 2500 cm across `animation_keys`), returns the peak forward reach
/// across `t = 0` and every keyframe.
inline double volume_forward_reach_cm(const AbilityReach& volume, double scale = 1.0) {
    double farthest = static_volume_forward_reach_cm(volume, scale);
    for (const auto& key : volume.animation_keys) {
        farthest = std::max(farthest,
                            static_volume_forward_reach_cm(volume.volume_at(static_cast<double>(key.t)), scale));
    }
    return farthest;
}
inline double volumes_forward_reach_cm(const std::vector<AbilityReach>& volumes, double scale = 1.0) {
    double farthest = 0;
    for (const auto& volume : volumes) farthest = std::max(farthest, volume_forward_reach_cm(volume, scale));
    return farthest;
}

/// How far up or down a volume reaches from the creature's middle: a box's
/// half height, a sphere's or a capsule's radius, a cone's length, each
/// beside its own offset.
inline double volume_vertical_reach_cm(const AbilityReach& volume, double scale = 1.0) {
    return volume.vertical_extent_cm(scale);
}

/// Whether a player's blow lands on a target by the ability's targeting
/// record alone (`GameServer::target_in_reach`, the branch with no volume).
/// The record's distance is a 3D reach: `distance_3d_cm` is the flat distance
/// with the floor gap beyond the slack joined to it
/// (`aoc::anticheat::ranged_distance_cm`, as a ranged ability's range is), and
/// it is what the reach is compared with when the ability guard asks for
/// height (`height_counts`, `anticheat.abilities.enabled`). With it off the
/// flat distance alone is -- every other branch of `target_in_reach` skips the
/// floor gap with the guard off, and this one must not be the exception.
/// `min_cm` is the record's near edge, always a flat one.
inline bool targeting_record_reaches(double flat_cm, double distance_3d_cm, double reach_cm, double min_cm,
                                     bool height_counts) {
    if (flat_cm < min_cm) return false;
    return (height_counts ? distance_3d_cm : flat_cm) <= reach_cm;
}

/// Whether a player stands in any of `volumes`: `dx`/`dy` the player's
/// centre less the creature's, world axes; `yaw_deg` where the creature
/// faces; `dz_beyond` the height between their floors past the reach slack
/// (zero where a floor is not known); `player_radius_cm` the player's body,
/// which a volume only has to reach the edge of.
inline bool in_volumes(const std::vector<AbilityReach>& volumes, double dx, double dy, double dz_beyond,
                       double yaw_deg, double player_radius_cm, double scale = 1.0) {
    for (const auto& volume : volumes) {
        if (!volume.has_volume) continue;
        if (dz_beyond > volume_vertical_reach_cm(volume, scale) + kPlayerHalfHeightCm) continue;
        if (volume.contains(dx, dy, yaw_deg, player_radius_cm, scale)) return true;
    }
    return false;
}

/// Whether a swing that may start with its target `start_edge_cm` from the
/// creature, edge to edge, is dealt by its volume: the volume reaches that
/// far, within `slack_cm`. One whose gate lets it start farther out than its
/// volume reaches gets there by root motion this server does not play -- the
/// bear's Ravage starts 18-24 m out with a box 3 m ahead -- and is landed by
/// distance as before (`attacks.volume_slack_cm`).
inline bool dealt_by_volume(double forward_reach_cm, double start_edge_cm, double body_radius_cm,
                            double slack_cm) {
    if (!(forward_reach_cm > 0.0)) return false;
    return start_edge_cm <= forward_reach_cm - std::max(0.0, body_radius_cm) + slack_cm;
}
inline bool dealt_by_volume(const std::vector<AbilityReach>& volumes, double start_edge_cm, double body_radius_cm,
                            double slack_cm, double scale = 1.0) {
    if (volumes.empty()) return false;
    return dealt_by_volume(volumes_forward_reach_cm(volumes, scale), start_edge_cm, body_radius_cm, slack_cm);
}

/// Sweeping jaw yaw offset (degrees) for skeletal-bone breath windows whose cone
/// follows a sweeping head/jaw animation (`Elderdragon_Fire_GroundBreath_L`:
/// -60 -> +60 deg, `Elderdragon_Fire_GroundBreath_R`: +60 -> -60 deg across
/// normalized window progress `norm_t` in [0, 1]). Returns 0.0 for all other
/// abilities.
inline double sweeping_breath_yaw_offset_deg(uint64_t ability_id, double norm_t) noexcept {
    constexpr uint64_t kGroundBreathL = 0x5429e6339ba60002ULL;
    constexpr uint64_t kGroundBreathR = 0x5429e69159500000ULL;
    const double t = std::clamp(norm_t, 0.0, 1.0);
    if (ability_id == kGroundBreathL) return -60.0 + 120.0 * t;
    if (ability_id == kGroundBreathR) return 60.0 - 120.0 * t;
    return 0.0;
}

}  // namespace aoc::abilities
