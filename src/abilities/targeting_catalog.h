#pragma once
// What an ability is allowed to hit (docs/abilities.md).
//
// `TriggerHitWithTargetingRecord` is how the authority picks targets, and the
// record is design data: an angle and a distance, with a cone and a
// line-of-sight flag. That is why the client never sends
// `RequestHitVerification_Server` -- deciding is the server's job.
//
// `design generator export` writes them to
// `ability-targeting.json`. A record without a distance -- a melee combo,
// which carries hurt box volumes instead -- leaves the reach at zero, and the
// caller then falls back to the one actor the player has targeted.
#include <cmath>
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>
#include "abilities/ability_los_catalog.h"
#include "features/combat/data/target_sorting.h"

namespace aoc::abilities {

/// A player's capsule half height, the default `UCapsuleComponent` of a
/// character (world/monster_definition.h's `kDefaultCapsuleHalfHeightCm`):
/// how far above or below a volume's own extent a player's middle may stand
/// and still be in it.
inline constexpr double kPlayerHalfHeightCm = 96.0;

// How far one ability may be used, from its own record rather than from the
// targeting record it names. The two are different numbers: a ranged ability
// reads 3000 cm of `ValidDistance` while its targeting record says 4500 or
// 7000, because the first is how far it may be used and the second how far a
// target may be *locked*. A melee ability reads zero in both, and zero is not
// "no limit": its reach is the hurt box the animation sweeps, 65 cm for every
// one-handed combo. Treating that zero as "no check" is what let a scepter
// hit across the map (docs/abilities.md).
struct AbilityReach {
    float valid_distance = 0;   // FAoCAbilityRecordBase::ValidDistance, centimetres
    float valid_angle = 0;      // its own arc, 90 to 180 degrees for a spell
    float volume_reach = 0;     // the furthest its hurt box reaches, when it has one
    int volumes = 0;

    // The hurt box itself, in the character's own frame: where it sits ahead
    // of them and how far it spans. A melee volume is a box, and a box is not
    // a radius -- `WeaponCombo_Melee_2H_Spear` is 300 long and 100 wide,
    // centred 290 cm ahead, while the generic combo box is 250 in every
    // direction. Collapsing either to a single number makes a swing reach
    // sideways and behind exactly as far as it reaches forward.
    bool has_volume = false;
    int shape = 0;                       // EHitboxShape: 1 box, 2 sphere, 3 capsule, 4 cone
    float offset_x = 0, offset_y = 0, offset_z = 0;
    float extent_x = 0, extent_y = 0, extent_z = 0;
    float rotation_pitch = 0, rotation_yaw = 0, rotation_roll = 0;
    float radius = 0;                    // for a sphere, cone or capsule
    float capsule_half_height = 0;       // for a capsule (total half-height including hemispherical caps)
    // A hollow ring / annulus volume (`bHollow` in design/ability-targeting.json,
    // `inner_capsule_radius` / `inner_sphere_radius` in design/targeting-volumes.json):
    // targets whose edge stays strictly inside `inner_radius` stand in the safe inner
    // circle (ElderDragon_Fire_FuryFlame_2/3_Targeting, Ancients_Leader_CorruptionRings_2/3_Targeting,
    // Ancient_Lord_DoomPulse_Targeting, Shardmaw_InfernalArena_Lingering_Targeting; #1805).
    bool hollow = false;
    float inner_radius = 0;
    // `EShapeOriginOffset` from `design/ability-targeting.json` (`origin`):
    // 0 = OFFSET_Mesh (caster), 1 = OFFSET_AoE (snapshotted AoE target point),
    // 2 = OFFSET_Bone, 3 = OFFSET_Hit.
    uint8_t origin = 0;
    bool aoe_origin() const noexcept { return has_volume && origin == 1; }
    // A cone, from `design/targeting-volumes.json` -- the reading of
    // `FTargetingVolumeData` that the record's own expressions confirm.
    // `Mage_ConeOfCold` is one: origin 500 cm behind the character, 45
    // degrees, from 500 to 2000 cm along its axis.
    //
    // The angle is read as the whole arc, not half of it, because the only
    // other angle in this data is `ValidAngle` and `half_angle()` halves that
    // one. If a cone turns out to be twice as wide in play as it is here,
    // this is the line that says so.
    float angle = 0;
    float min_reach = 0, max_reach = 0;

    /// One keyframe from `FTargetingVolumeData::AnimationKeys` (`design/targeting-volumes.json`).
    /// Base volume properties sit at `t = 0.0`; each key specifies only fields whose `bAdd*Key` flag is set.
    struct AnimationKey {
        float t = 1.0f;  // NormalizedPercentToOccurAt in [0.0, 1.0]
        std::optional<std::array<float, 3>> location;
        std::optional<std::array<float, 3>> rotation;
        std::optional<std::array<float, 3>> box_extent;
        std::optional<float> sphere_radius;
        std::optional<float> inner_sphere_radius;
        std::optional<float> capsule_half_height;
        std::optional<float> inner_capsule_half_height;
        std::optional<float> capsule_radius;
        std::optional<float> inner_capsule_radius;
        std::optional<float> angle;
        std::optional<float> min_height;
        std::optional<float> max_height;
    };
    std::vector<AnimationKey> animation_keys;

    bool has_animation_keys() const noexcept { return !animation_keys.empty(); }

    /// Peak outer radius across base (`t = 0.0`) and every keyframe (`capsule_radius` for capsules,
    /// `sphere_radius` for spheres/other). Lets expanding waves (`HeatWave` 0->2500, `HammerfistQuake`
    /// 300->5000) report their full reach without mutating base `t = 0.0` geometry.
    float peak_radius() const {
        float peak = radius;
        for (const auto& key : animation_keys) {
            const auto& r = shape == 3 ? key.capsule_radius : key.sphere_radius;
            if (r) peak = std::max(peak, *r);
        }
        return peak;
    }

    /// Peak cone length across base (`t = 0.0`) and every keyframe (`max_height`).
    float peak_max_reach() const {
        float peak = max_reach;
        for (const auto& key : animation_keys)
            if (key.max_height) peak = std::max(peak, *key.max_height);
        return peak;
    }

    /// Effective radius including animated keyframes (alias of `peak_radius()`).
    float effective_radius() const { return peak_radius(); }

    /// Evaluates an animated volume at normalized progress `norm_t` in `[0.0, 1.0]`, linearly
    /// interpolating each animated property from base (`t = 0.0`) through `animation_keys`.
    /// The returned snapshot has `animation_keys` cleared so `contains()`/`bound()`/`reach()`
    /// measure that instant's exact shape.
    AbilityReach volume_at(double norm_t) const {
        if (animation_keys.empty()) return *this;
        const double clamped = std::clamp(norm_t, 0.0, 1.0);
        const auto interp_scalar = [&](float base, auto get_opt) -> float {
            std::vector<std::pair<double, float>> knots;
            knots.reserve(animation_keys.size() + 1);
            for (const auto& key : animation_keys)
                if (const auto val = get_opt(key)) knots.emplace_back(static_cast<double>(key.t), *val);
            if (knots.empty()) return base;
            if (knots.front().first > 0.0) knots.insert(knots.begin(), {0.0, base});
            if (clamped <= knots.front().first) return knots.front().second;
            if (clamped >= knots.back().first) return knots.back().second;
            for (size_t i = 1; i < knots.size(); ++i) {
                if (clamped <= knots[i].first) {
                    const double span = knots[i].first - knots[i - 1].first;
                    const double alpha = span > 1e-9 ? (clamped - knots[i - 1].first) / span : 1.0;
                    return static_cast<float>(knots[i - 1].second + (knots[i].second - knots[i - 1].second) * alpha);
                }
            }
            return knots.back().second;
        };
        const auto interp_vec3 = [&](std::array<float, 3> base, auto get_opt) -> std::array<float, 3> {
            return {
                interp_scalar(base[0], [&](const AnimationKey& k) -> std::optional<float> {
                    const auto v = get_opt(k); return v ? std::optional<float>((*v)[0]) : std::nullopt;
                }),
                interp_scalar(base[1], [&](const AnimationKey& k) -> std::optional<float> {
                    const auto v = get_opt(k); return v ? std::optional<float>((*v)[1]) : std::nullopt;
                }),
                interp_scalar(base[2], [&](const AnimationKey& k) -> std::optional<float> {
                    const auto v = get_opt(k); return v ? std::optional<float>((*v)[2]) : std::nullopt;
                }),
            };
        };
        AbilityReach out = *this;
        out.animation_keys.clear();
        const auto loc = interp_vec3({offset_x, offset_y, offset_z}, [](const AnimationKey& k) { return k.location; });
        out.offset_x = loc[0]; out.offset_y = loc[1]; out.offset_z = loc[2];
        const auto rot = interp_vec3({rotation_pitch, rotation_yaw, rotation_roll},
                                     [](const AnimationKey& k) { return k.rotation; });
        out.rotation_pitch = rot[0]; out.rotation_yaw = rot[1]; out.rotation_roll = rot[2];
        const auto ext = interp_vec3({extent_x, extent_y, extent_z}, [](const AnimationKey& k) { return k.box_extent; });
        out.extent_x = ext[0]; out.extent_y = ext[1]; out.extent_z = ext[2];
        if (shape == 3) {
            out.capsule_half_height = interp_scalar(capsule_half_height,
                                                    [](const AnimationKey& k) { return k.capsule_half_height; });
            out.radius = interp_scalar(radius, [](const AnimationKey& k) { return k.capsule_radius; });
            out.inner_radius = interp_scalar(inner_radius,
                                             [](const AnimationKey& k) { return k.inner_capsule_radius; });
        } else {
            out.radius = interp_scalar(radius, [](const AnimationKey& k) { return k.sphere_radius; });
            out.inner_radius = interp_scalar(inner_radius,
                                             [](const AnimationKey& k) { return k.inner_sphere_radius; });
        }
        out.hollow = hollow && out.inner_radius > 0.0f;
        out.angle = interp_scalar(angle, [](const AnimationKey& k) { return k.angle; });
        out.min_reach = interp_scalar(min_reach, [](const AnimationKey& k) { return k.min_height; });
        out.max_reach = interp_scalar(max_reach, [](const AnimationKey& k) { return k.max_height; });
        out.volume_reach = out.shape == 4 ? out.max_reach : out.radius;
        return out;
    }

    // What a use has to be inside. A melee ability's own reach is the volume
    // plus the target's body, which the caller adds; nothing known at all
    // leaves it unchecked, which is what the server did everywhere before.
    float reach() const { return valid_distance > 0 ? valid_distance : volume_reach; }
    bool known() const { return reach() > 0; }
    bool melee() const { return valid_distance <= 0 && volumes > 0; }
    /// Unit centerline axis of a capsule in the caster's local frame (local +Z rotated by UE FRotator(pitch, yaw, roll)).
    std::array<double, 3> capsule_axis() const {
        if (rotation_pitch == 0.0f && rotation_yaw == 0.0f && rotation_roll == 0.0f) return {0.0, 0.0, 1.0};
        constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
        const double sp = std::sin(rotation_pitch * kDegToRad), cp = std::cos(rotation_pitch * kDegToRad);
        const double sy = std::sin(rotation_yaw * kDegToRad), cy = std::cos(rotation_yaw * kDegToRad);
        const double sr = std::sin(rotation_roll * kDegToRad), cr = std::cos(rotation_roll * kDegToRad);
        return {-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp};
    }
    /// Half-length of a capsule's inner axis segment (UE CapsuleHalfHeight includes both hemispherical caps).
    double capsule_segment_half() const {
        return std::max(0.0, static_cast<double>(capsule_half_height) - static_cast<double>(radius));
    }

    // The farthest from the character (or the point a volume is measured from) anything `contains` can take in
    // before the target's body is added -- the same reading as `contains`, every shape: a box's far corner, a
    // sphere's offset plus radius, a capsule's rotated far endpoint plus radius, a cone's apex offset plus its
    // reach, and `reach()` for the flat test. What an area hit asks the creatures' grid for (`NpcCombatWorld::nearby`).
    double bound(double scale = 1.0) const {
        double farthest = reach();
        if (has_volume) {
            const double offset = std::hypot(offset_x, offset_y);
            if (shape == 1) {
                farthest = std::max(farthest, static_cast<double>(std::hypot(std::abs(offset_x) + extent_x,
                                                                             std::abs(offset_y) + extent_y)));
            } else if (shape == 3) {
                const auto axis = capsule_axis();
                const double seg = capsule_segment_half();
                const double end_pos = std::hypot(offset_x + axis[0] * seg, offset_y + axis[1] * seg);
                const double end_neg = std::hypot(offset_x - axis[0] * seg, offset_y - axis[1] * seg);
                farthest = std::max(farthest, std::max(end_pos, end_neg) + static_cast<double>(radius));
            } else {
                farthest = std::max(farthest, offset + std::max(radius, shape == 4 ? max_reach : 0.0f));
            }
        }
        if (!animation_keys.empty()) {
            for (const auto& key : animation_keys)
                farthest = std::max(farthest, volume_at(static_cast<double>(key.t)).bound(1.0));
        }
        return farthest * scale;
    }
    /// A sphere with no offset: it points nowhere, so it stands wherever the
    /// hit that owns it lands rather than in front of anyone.
    bool centred_sphere() const {
        return has_volume && shape == 2 && offset_x == 0 && offset_y == 0 && offset_z == 0;
    }

    /// How far up or down the shape reaches from its origin: a box's half height, a sphere's
    /// radius, a rotated capsule's Z projection plus radius, a cone's length, each beside its own offset, at `scale`.
    double vertical_extent_cm(double scale = 1.0) const {
        double half = radius;
        if (shape == 1) half = extent_z;
        else if (shape == 3) half = std::abs(capsule_axis()[2]) * capsule_segment_half() + static_cast<double>(radius);
        else if (shape == 4) half = max_reach;
        return (std::abs(static_cast<double>(offset_z)) + std::max(0.0, half)) * scale;
    }

    /// Whether a body whose floor is `floor_dz` cm above or below the floor of the area's
    /// origin is within the shape's own height, plus a player's half height as for a creature's
    /// blow on a player (`in_volumes`, npc_hit_volume.h). Floors, not centres
    /// (`aoc::anticheat::floor_gap_cm`): a creature's z is its capsule's middle. A shape with
    /// no volume is a distance, and its reach bounds the height too.
    bool reaches_floor(double floor_dz, double scale = 1.0) const {
        const double extent = has_volume ? vertical_extent_cm(scale) : reach() * scale;
        return std::abs(floor_dz) <= extent + kPlayerHalfHeightCm;
    }

    /// Is a point inside the hurt box, given where the character looks?
    ///
    /// `dx`/`dy` are the target relative to the character in world axes and
    /// `yaw_deg` is where the character faces; the point is rotated into the
    /// box's own frame before it is measured. `slack` is the target's own body,
    /// which a swing only has to reach the surface of.
    ///
    /// Height is the shape's own vertical extent (`reaches_floor`); `floor_dz` is the body's
    /// floor less the origin's floor. A body on another floor is out; 0 (the default) is the
    /// same floor.
    ///
    /// `reach_from_caster` measures a cone's reach from the character rather
    /// than from the cone's own origin. Scatter Shot's gather cone opens
    /// 250 cm behind the ranger and reads 2500 cm of reach, and retail's
    /// homing arrow struck a mob 2290 cm from the ranger that the apex
    /// reading puts 16 cm outside, while one 2569 cm out went untouched
    /// (ranger_skill_concetrated_scatter_shot_no_hold, ranger_skill_scatter_shot).
    bool contains(double dx, double dy, double yaw_deg, double slack,
                  double scale = 1.0, bool use_facing = true, bool reach_from_caster = false,
                  double floor_dz = 0.0) const {
        if (!reaches_floor(floor_dz, scale)) return false;
        if (!has_volume || !use_facing) {
            const double dist = std::hypot(dx, dy);
            if (dist > reach() * scale + slack) return false;
            if (has_volume && hollow && inner_radius > 0.0f && dist < inner_radius * scale - slack) return false;
            return true;
        }
        const double yaw = yaw_deg * 3.14159265358979323846 / 180.0;
        const double forward = dx * std::cos(yaw) + dy * std::sin(yaw);
        const double side = -dx * std::sin(yaw) + dy * std::cos(yaw);
        // The scale grows the whole volume about the character: where it sits
        // and how far it spans, so the shape is kept and only its size moves.
        if (shape == 1) {
            const double px = forward - offset_x * scale;
            const double py = side - offset_y * scale;
            double lx = px, ly = py;
            if (rotation_yaw != 0.0f) {
                const double ry = rotation_yaw * 3.14159265358979323846 / 180.0;
                const double cr = std::cos(ry), sr = std::sin(ry);
                lx = px * cr + py * sr;
                ly = -px * sr + py * cr;
            }
            return std::abs(lx) <= extent_x * scale + slack
                && std::abs(ly) <= extent_y * scale + slack;
        }
        // A capsule's axis starts along local +Z and rotates by (pitch, yaw, roll):
        // Pitch=90 (CrystalGolem_Disintegrate, DustDevil_Gale) lies along +X as a beam;
        // Roll=+-90 (MountainLion_Hamstring, Shardmaw_Cleave) lies along Y as a sweep bar;
        // unrotated (0,0,0) collapses in XY to a disk (or hollow ring) of `radius` around (offset_x, offset_y).
        if (shape == 3) {
            const auto axis = capsule_axis();
            const double seg = capsule_segment_half() * scale;
            const double ux = axis[0] * seg;
            const double uy = axis[1] * seg;
            const double px = forward - offset_x * scale;
            const double py = side - offset_y * scale;
            const double len2 = ux * ux + uy * uy;
            const double t = len2 > 1e-12 ? std::clamp((px * ux + py * uy) / len2, -1.0, 1.0) : 0.0;
            const double dist = std::hypot(px - t * ux, py - t * uy);
            if (dist > radius * scale + slack) return false;
            if (hollow && inner_radius > 0.0f && dist < inner_radius * scale - slack) return false;
            return true;
        }
        // A cone opens along the character's forward (rotated by `rotation_yaw`
        // when authored) from its own origin, and is bounded along that axis
        // rather than by a radius. Cones wider than 180 degrees (e.g.
        // CrawlerAutomata_Chop 240 deg) admit targets behind their apex plane
        // up to `angle / 2`.
        if (shape == 4 && angle > 0 && max_reach > 0) {
            const double px = forward - offset_x * scale;
            const double py = side - offset_y * scale;
            double ahead = px, across = py;
            if (rotation_yaw != 0.0f) {
                const double ry = rotation_yaw * 3.14159265358979323846 / 180.0;
                const double cr = std::cos(ry), sr = std::sin(ry);
                ahead = px * cr + py * sr;
                across = -px * sr + py * cr;
            }
            const double apex_dist = std::hypot(ahead, across);
            const double along = reach_from_caster ? std::hypot(forward, side) : apex_dist;
            if (along > max_reach * scale + slack) return false;
            const double half = angle * 0.5 * 3.14159265358979323846 / 180.0;
            if (angle <= 180.0f) {
                if (ahead <= 0) return false;              // behind its own origin
                // Native UE cone_overlaps (protocol-ref) checks MinHeight axially along forward rather
                // than radially from the apex, turning a 180-deg cone with MinHeight > 0 (e.g. Tumok's
                // RootShearVineSpike min_reach=700, max_reach=3800) into a frontal spherical cap.
                const double near_measure = reach_from_caster ? along : ahead;
                if (near_measure < min_reach * scale - slack) return false;
                // The body counts: a target whose edge reaches into the cone is
                // in it, the same slack every other shape here allows.
                const double spread = std::abs(across) - slack;
                return spread <= 0 || std::atan2(spread, ahead) <= half;
            }
            if (along < min_reach * scale - slack) return false;
            if (apex_dist <= slack) return true;
            const double theta = std::atan2(std::abs(across), ahead);
            const double angular_slack = std::asin(std::min(1.0, slack / apex_dist));
            return theta - angular_slack <= half;
        }
        const double dist = std::hypot(forward - offset_x * scale, side - offset_y * scale);
        if (dist > radius * scale + slack) return false;
        if (hollow && inner_radius > 0.0f && dist < inner_radius * scale - slack) return false;
        return true;
    }
};

/// The farthest any of `shapes` takes anything in (`AbilityReach::bound`).
inline double bound_of(const std::vector<AbilityReach>& shapes, double scale = 1.0) {
    double farthest = 0;   // not `far`: windows.h defines that away
    for (const auto& shape : shapes) farthest = std::max(farthest, shape.bound(scale));
    return farthest;
}

/// Where a ground-clicked ability's volume is measured from: the point the
/// client aimed at, or the caster.
///
/// `Mage_Hoarfrost` (`bIsAOEClickedAbility`, `docs/re/ability-aoe-clicked.json`)
/// carries its ground point in `ServerTriggerAbility`; this server used to
/// sweep its 600 cm sphere from the caster, and a cast aimed 11 m away caught
/// nothing (`dist/Release/logs/emu-20260925-210841.log`, 21:13:19: "0
/// caught"). A retail probe this session (offline scratch
/// scripts, `pcaps/mage_combat_ability_rotation.zip`,
/// `..._hoarfrost.pcap` and `..._cone_of_cold_hoarfost_frozen_combo.pcap`)
/// found the struck target 157.7 cm / 416.3 cm (3D) from the clicked point
/// and 1976.6 cm / 1128.0 cm from the caster, with the hit's `ImpactNormal`
/// equal to the unit vector impact->aim on both casts: retail centres the
/// sphere on the clicked point. The design record disagrees -- origin 1
/// (`EAbilitySystemOrigin::Instigator`,
/// `client type layout`) with
/// `use_aoe_location` false -- and how the client gets from that to the aim
/// point is in none of the four evidence sources; only that it does.
///
/// Gated to a use whose every named shape is a sphere (`EHitboxShape` 2),
/// because a box or a cone is measured in the caster's own frame
/// (`Tank_Wall`'s wall, `Mage_ConeOfCold`'s cone) and nothing in the evidence
/// says one of those is ever read from a click instead. The gate is not
/// Hoarfrost's alone: every `aoe_clicked` ability whose named volumes are all
/// spheres and that `strike_volume` sweeps at all moves to the clicked point
/// with it -- `Cleric_ChainsOfRestraint`, `Summoner_MassAffliction`,
/// `Summoner_Void`, `PotionLauncher_Explosive` and the unused
/// `Ranger-Old_SleepTrap` / `Test_LingeringZoneDamage` (pinned in
/// test_volume_sweep). Only Hoarfrost is backed by a capture; the rest follow
/// because a clicked sphere read from the caster is the same mistake. Three
/// more are clicked spheres this rule answers yes for but `strike_volume`
/// never sweeps: `Fighter_Leapstrike`, `MountAbility_Wyrmling_Divebomb` and
/// the unused `Mage-Old_Blizzard_Prototype` carry a reach of their own (2000,
/// 2500 and 2000 cm), so they are aimed abilities and it returns before the
/// sweep. `Mage__Ice_Comet` is a clicked sphere too but a projectile, and
/// `strike_volume` hands it to the projectile sweep first. `Mage_MagmaField`,
/// `Mage__GlacialVortex`, `Mage__LiquidFire`, the `Tank_AbsorptionField`
/// click and `Mage_Meteor`'s landing name `SHAPE_Point`/`SHAPE_None` records
/// (`design/targeting-volumes.json`), so they stay centred on the caster.
inline bool volume_measured_from_click(bool trigger_has_location,
                                       const std::vector<AbilityReach>& shapes) {
    if (!trigger_has_location || shapes.empty()) return false;
    return std::all_of(shapes.begin(), shapes.end(),
                       [](const AbilityReach& shape) { return shape.shape == 2; });
}

/// `ETargetDiscoveryBehavior::PrefersActiveTargets`
/// (client type layout): a lock-on
/// that asks the caster's active target first, then the use's own targets
/// (docs/fix-patterns.md P301, the client's read of protocol-ref).
inline constexpr int kDiscoveryPrefersActiveTargets = 1;

struct AbilityTargeting {
    float angle = 0;        // ValidAngle, the full arc in degrees
    float distance = 0;     // ValidDistance, centimetres
    float min_distance = 0; // ValidMinDistance
    bool cone = false;
    bool line_of_sight = false;
    // bCheckValidity: a lock-on's own target checked when it lands.
    bool check_validity = false;
    // Whether it has volumes at all, and whether any asks bEnableLOSCheck
    // (821 of the 874 volumes do).
    bool has_volumes = false;
    bool volume_line_of_sight = false;
    // The lock-on's discovery behaviour, an `ETargetDiscoveryBehavior` value.
    int discovery = 0;

    // A lock-on with no volume that prefers the caster's active target: each
    // hit dealt through it is aimed at whatever the caster has selected when
    // it lands (#1354).
    bool follows_active_target() const { return discovery == kDiscoveryPrefersActiveTargets && !has_volumes; }

    // Whether a hit dealt through this record asks the struck to see whoever
    // dealt it when it lands (client protocol-ref; round 2's line-of-sight
    // report): a volume's own bEnableLOSCheck, or -- a lock-on, with no
    // volume -- its validity check with line of sight. NPC landings of a
    // ranged lock-on do not use this alone (`npc_landing_asks_sight` in
    // npc_attack_catalog.cpp, INFERRED, no protocol observations). Do not change
    // this formula to cover that case: melee lock-ons and player abilities
    // keep it.
    bool asks_sight_on_hit() const { return has_volumes ? volume_line_of_sight : check_validity && line_of_sight; }

    // A record that names a reach can be resolved against the world; one that
    // does not is a melee shape this server does not model.
    bool reaches() const { return distance > 0; }
    // Half the arc, which is what a direction is compared against. An arc of
    // zero with a reach means "no angular limit", not "nothing".
    float half_angle() const { return angle > 0 ? angle * 0.5f : 180.0f; }
};

class TargetingCatalog {
public:
    static TargetingCatalog load(const std::filesystem::path& path) {
        TargetingCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        for (const auto& row : document.value("records", nlohmann::json::array())) {
            const auto name = row.value("name", std::string{});
            if (name.empty()) continue;
            AbilityTargeting entry;
            entry.angle = row.value("valid_angle", 0.0f);
            entry.distance = row.value("valid_distance", 0.0f);
            entry.min_distance = row.value("valid_min_distance", 0.0f);
            entry.cone = row.value("cone_check", false);
            entry.line_of_sight = row.value("line_of_sight", false);
            entry.check_validity = row.value("check_validity", false);
            entry.discovery = row.value("discovery", 0);
            for (const auto& v : row.value("volumes", nlohmann::json::array())) {
                entry.has_volumes = true;
                if (v.value("line_of_sight", false)) entry.volume_line_of_sight = true;
            }
            catalog.records_[name] = entry;
            if (auto sorting = target_sorting_from_json(row)) catalog.sorting_[name] = std::move(*sorting);
            // The record's own volumes, for a recursion whose targeting
            // `targeting-volumes.json` never read: 22 of the 112 targeting
            // records a recursive hit names, `Bard_Misc_Discordance_RecurseAOE`
            // (a 1000 cm sphere) among them. Without an area its bounce fell
            // back to the struck actor alone (Bard round 3, "no bounce").
            // `adopt_volumes`' reading is believed first (`volumes_named`).
            size_t vol_index = 0;
            for (const auto& v : row.value("volumes", nlohmann::json::array())) {
                AbilityReach volume;
                volume.has_volume = true;
                volume.shape = v.value("shape", 0);
                const auto location = v.value("location", std::vector<double>{0, 0, 0});
                if (location.size() == 3) {
                    volume.offset_x = static_cast<float>(location[0]);
                    volume.offset_y = static_cast<float>(location[1]);
                    volume.offset_z = static_cast<float>(location[2]);
                }
                const auto extent = v.value("box_extent", std::vector<double>{0, 0, 0});
                if (extent.size() == 3) {
                    volume.extent_x = static_cast<float>(extent[0]);
                    volume.extent_y = static_cast<float>(extent[1]);
                    volume.extent_z = static_cast<float>(extent[2]);
                }
                volume.radius = volume.shape == 3 ? v.value("capsule_radius", 0.0f)
                                                  : v.value("sphere_radius", 0.0f);
                if (volume.shape == 3) volume.capsule_half_height = v.value("capsule_half_height", 0.0f);
                const bool is_hollow = v.value("hollow", false);
                if (is_hollow) catalog.hollow_volumes_.insert({name, vol_index});
                const int raw_origin = v.value("origin", 0);
                volume.origin = static_cast<uint8_t>(std::max(0, raw_origin));
                if (volume.origin == 1) catalog.aoe_origin_volumes_.insert({name, vol_index});
                volume.inner_radius = volume.shape == 3 ? v.value("inner_capsule_radius", 0.0f)
                                                        : v.value("inner_sphere_radius", 0.0f);
                volume.hollow = is_hollow && volume.inner_radius > 0.0f;
                volume.angle = v.value("angle", 0.0f);
                volume.min_reach = v.value("min_height", 0.0f);
                volume.max_reach = v.value("max_height", 0.0f);
                volume.volumes = 1;
                volume.volume_reach = volume.shape == 4 ? volume.max_reach : volume.radius;
                catalog.record_volumes_[name].push_back(volume);
                ++vol_index;
            }
        }
        for (const auto& row : document.value("abilities", nlohmann::json::array())) {
            const auto id = row.value("ability_id", std::string{});
            if (id.empty()) continue;
            AbilityReach reach;
            reach.valid_distance = row.value("valid_distance", 0.0f);
            reach.valid_angle = row.value("valid_angle", 0.0f);
            reach.volume_reach = row.value("volume_reach", 0.0f);
            reach.volumes = row.value("volumes", 0);
            if (row.contains("reach_volume")) {
                const auto& v = row.at("reach_volume");
                const auto location = v.value("location", std::vector<double>{});
                const auto extent = v.value("box_extent", std::vector<double>{});
                if (location.size() == 3 && extent.size() == 3) {
                    reach.has_volume = true;
                    reach.shape = v.value("shape", 0);
                    reach.offset_x = static_cast<float>(location[0]);
                    reach.offset_y = static_cast<float>(location[1]);
                    reach.offset_z = static_cast<float>(location[2]);
                    reach.extent_x = static_cast<float>(extent[0]);
                    reach.extent_y = static_cast<float>(extent[1]);
                    reach.extent_z = static_cast<float>(extent[2]);
                    reach.radius = reach.shape == 3 ? v.value("capsule_radius", 0.0f)
                                                    : v.value("sphere_radius", 0.0f);
                    if (reach.shape == 3) reach.capsule_half_height = v.value("capsule_half_height", 0.0f);
                    // A cone's reach is its length, `max_height`, the same
                    // rule `AbilityReach::contains` above and `adopt_volumes`
                    // below both use -- not the side radius this row's own
                    // `volume_reach` still carries, because the exporter's
                    // `volume_reach()` folds every shape's *width* into that
                    // field alike (design generator:82-88).
                    // `Basilisk_PetrifyingGaze` (valid_distance 300,
                    // sphere_radius 100, max_height 3000) swung at 100 cm
                    // instead of 300 until this recomputed it for shape 4
                    // (regression from develop, found in review of 39).
                    if (reach.shape == 4)
                        reach.volume_reach = static_cast<float>(std::hypot(location[0], location[1]))
                                            + v.value("max_height", 0.0f);
                }
            }
            if (!reach.known()) continue;
            const uint64_t ability_id = std::stoull(id, nullptr, 16);
            catalog.reach_[ability_id] = reach;
            if (const auto ab_name = row.value("name", std::string{}); !ab_name.empty())
                catalog.ability_ids_by_lower_name_[ascii_lower(ab_name)].push_back(ability_id);
        }
        catalog.adopt_aim(path.parent_path() / "ability-aim.json");
        catalog.los_ = AbilityLosCatalog::load(path.parent_path() / AbilityLosCatalog::kFile);
        return catalog;
    }

    // The ability's own reach, by record id.
    /// The volumes read from the design database, by ability name.
    ///
    /// `design/ability-targeting.json` was read out of a running client and
    /// flattens a hurt box to one volume; this is `design/targeting-volumes.json`,
    /// read from the database on disk with every number checked against the
    /// expression the record writes beside it. Where both have something to
    /// say, this one is believed.
    ///
    /// An ability names several targeting records -- Cone of Cold names
    /// thirteen, one for itself and twelve for the mines it lays -- and which
    /// one is its own hurt box is decided by what each record does in the
    /// data, because the list is in the order the ids first appear in the
    /// record's bytes and says nothing (design generator):
    ///
    ///  - a *splash* is named as the area of a recursive hit
    ///    (design/effect-records.json): the ground round where another hit
    ///    lands, like `Ranger_Scattershot_Hit` under each arrow;
    ///  - a *zone* is a lingering zone's area (design/lingering-zones.json);
    ///  - a *marker* has no area -- every volume SHAPE_None or SHAPE_Point,
    ///    `Ranger_Scattershot_Ground_Hit`, the `_ClickLocation`s;
    ///  - anything else *gathers*: the ability's own volume.
    ///
    /// The record sharing the ability's name if it gathers, else the first
    /// that gathers, else -- nothing to choose between -- the one sharing its
    /// name, else the first. Scatter Shot names its 150 cm splash first and
    /// its 50 degree `Ranger_Scattershot_Gathertargets` cone second, and read
    /// by names alone it swept the splash and caught nothing 13 m out. The
    /// per-launch `TargetingKey` that really picks the record is not exported
    /// yet; until it is, this is the stand-in.
    void adopt_volumes(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return;
        nlohmann::json document;
        input >> document;
        read_roles(path.parent_path());
        std::map<std::string, std::vector<AbilityReach>> shapes;
        std::map<uint64_t, std::vector<AbilityReach>> by_id;
        for (const auto& row : document.value("records", nlohmann::json::array())) {
            const auto name = row.value("name", std::string{});
            if (name.empty()) continue;
            if (auto sorting = target_sorting_from_json(row)) sorting_[name] = std::move(*sorting);
            const auto id_text = row.value("targeting_id", std::string{});
            const uint64_t id = id_text.empty() ? 0 : std::stoull(id_text, nullptr, 16);
            size_t vol_index = 0;
            for (const auto& entry : row.value("volumes", nlohmann::json::array())) {
                AbilityReach volume;
                volume.has_volume = true;
                volume.shape = shape_of(entry.value("shape", std::string{}));
                const auto location = entry.value("location", std::vector<double>{0, 0, 0});
                if (location.size() == 3) {
                    volume.offset_x = static_cast<float>(location[0]);
                    volume.offset_y = static_cast<float>(location[1]);
                    volume.offset_z = static_cast<float>(location[2]);
                }
                const auto extent = entry.value("box_extent", std::vector<double>{0, 0, 0});
                if (extent.size() == 3) {
                    volume.extent_x = static_cast<float>(extent[0]);
                    volume.extent_y = static_cast<float>(extent[1]);
                    volume.extent_z = static_cast<float>(extent[2]);
                }
                const auto rotation = entry.value("rotation", std::vector<double>{0, 0, 0});
                if (rotation.size() == 3) {
                    volume.rotation_pitch = static_cast<float>(rotation[0]);
                    volume.rotation_yaw = static_cast<float>(rotation[1]);
                    volume.rotation_roll = static_cast<float>(rotation[2]);
                }
                // A capsule's reach is its `capsule_radius`; the
                // `sphere_radius` on a capsule record is a 24 cm stub. The
                // other loader in this file already tests the shape, but
                // `adopt_volumes` is the authoritative path and overwrites
                // `by_name_`, so that correct read was being thrown away.
                volume.radius = volume.shape == 3 ? entry.value("capsule_radius", 0.0f)
                                                  : entry.value("sphere_radius", 0.0f);
                if (volume.shape == 3) volume.capsule_half_height = entry.value("capsule_half_height", 0.0f);
                volume.inner_radius = volume.shape == 3 ? entry.value("inner_capsule_radius", 0.0f)
                                                        : entry.value("inner_sphere_radius", 0.0f);
                // `targeting-volumes.json` keeps non-zero default stubs (`inner_capsule_radius` 7.5,
                // `inner_sphere_radius` 12.0) on non-hollow records, while `ability-targeting.json`
                // carries the authored `hollow` flag (`hollow_volumes_`; #1805).
                const bool is_hollow = entry.value("hollow", false)
                    || hollow_volumes_.count({name, vol_index}) != 0;
                volume.hollow = is_hollow && volume.inner_radius > 0.0f;
                int raw_origin = entry.value("origin", 0);
                if (raw_origin == 0 && aoe_origin_volumes_.count({name, vol_index}) != 0) raw_origin = 1;
                volume.origin = static_cast<uint8_t>(std::max(0, raw_origin));
                volume.angle = entry.value("angle", 0.0f);
                volume.min_reach = entry.value("min_height", 0.0f);
                volume.max_reach = entry.value("max_height", 0.0f);
                if (const auto keys = entry.find("animation_keys"); keys != entry.end() && keys->is_array()) {
                    const auto read_vec3 = [](const nlohmann::json& obj,
                                              const char* field) -> std::optional<std::array<float, 3>> {
                        const auto it = obj.find(field);
                        if (it == obj.end() || !it->is_array() || it->size() != 3) return std::nullopt;
                        return std::array<float, 3>{(*it)[0].get<float>(), (*it)[1].get<float>(),
                                                    (*it)[2].get<float>()};
                    };
                    const auto read_opt_f = [](const nlohmann::json& obj, const char* field) -> std::optional<float> {
                        const auto it = obj.find(field);
                        if (it == obj.end() || !it->is_number()) return std::nullopt;
                        return it->get<float>();
                    };
                    for (const auto& k : *keys) {
                        AbilityReach::AnimationKey ak;
                        ak.t = k.value("t", 1.0f);
                        ak.location = read_vec3(k, "location");
                        ak.rotation = read_vec3(k, "rotation");
                        ak.box_extent = read_vec3(k, "box_extent");
                        ak.sphere_radius = read_opt_f(k, "sphere_radius");
                        ak.inner_sphere_radius = read_opt_f(k, "inner_sphere_radius");
                        ak.capsule_half_height = read_opt_f(k, "capsule_half_height");
                        ak.inner_capsule_half_height = read_opt_f(k, "inner_capsule_half_height");
                        ak.capsule_radius = read_opt_f(k, "capsule_radius");
                        ak.inner_capsule_radius = read_opt_f(k, "inner_capsule_radius");
                        ak.angle = read_opt_f(k, "angle");
                        ak.min_height = read_opt_f(k, "min_height");
                        ak.max_height = read_opt_f(k, "max_height");
                        volume.animation_keys.push_back(std::move(ak));
                    }
                    std::stable_sort(volume.animation_keys.begin(), volume.animation_keys.end(),
                                     [](const AbilityReach::AnimationKey& a, const AbilityReach::AnimationKey& b) {
                                         return a.t < b.t;
                                     });
                }
                volume.volumes = 1;
                volume.volume_reach = volume.shape == 4 ? volume.peak_max_reach() : volume.peak_radius();
                shapes[name].push_back(volume);
                if (id) by_id[id].push_back(volume);
                ++vol_index;
            }
        }
        for (const auto& row : document.value("abilities", nlohmann::json::array())) {
            const auto ability = row.value("ability", std::string{});
            const auto named = row.value("targeting", nlohmann::json::array());
            if (ability.empty() || named.empty()) continue;
            const auto gathers = [&](const std::string& record) {
                const auto found = shapes.find(record);
                if (found == shapes.end() || found->second.empty()) return false;
                if (splash_.count(record) || zone_.count(record)) return false;
                return std::any_of(found->second.begin(), found->second.end(),
                                   [](const AbilityReach& v) { return v.shape != 0 && v.shape != 5; });
            };
            std::string chosen;
            for (const auto& one : named)
                if (one.get<std::string>() == ability && gathers(ability)) { chosen = ability; break; }
            for (const auto& one : named) {
                if (!chosen.empty()) break;
                if (gathers(one.get<std::string>())) chosen = one.get<std::string>();
            }
            const bool own = !chosen.empty();
            if (!own) {
                chosen = named.front().get<std::string>();
                for (const auto& one : named)
                    if (one.get<std::string>() == ability) { chosen = ability; break; }
            }
            if (own && chosen != ability && chosen != named.front().get<std::string>()) ++regathered_;
            const auto found = shapes.find(chosen);
            if (found != shapes.end() && !found->second.empty()) {
                by_name_[ability] = found->second;
                chosen_[ability] = {chosen, own};
                // A multi-volume targeting record pairing a cone with a smaller sphere/box
                // (e.g. ElderDragon_Fire_GroundBreath_Targeting: Cone 1800 + Sphere 100,
                // Bat_Shriek: Cone 1200 + Sphere 300, Dunir_Fighter_ZammersRage: Cone 1000 + Sphere 300)
                // had its flattened `reach_volume` in ability-targeting.json picked from the smaller
                // companion volume because the exporter folded the cone's 24 cm sphere_radius instead of
                // its max_height (#1805). Raise `reach_[id].volume_reach` to the cone's true length.
                float max_expanded_reach = 0.0f;
                for (const auto& vol : found->second) {
                    if (vol.shape == 4 && vol.peak_max_reach() > 0.0f) {
                        const float cone_reach = static_cast<float>(std::hypot(vol.offset_x, vol.offset_y))
                                               + vol.peak_max_reach();
                        max_expanded_reach = std::max(max_expanded_reach, cone_reach);
                    }
                    if (vol.has_animation_keys()) {
                        max_expanded_reach = std::max(max_expanded_reach, static_cast<float>(vol.bound(1.0)));
                    }
                }
                if (max_expanded_reach > 0.0f) {
                    if (const auto ids = ability_ids_by_lower_name_.find(ascii_lower(ability));
                        ids != ability_ids_by_lower_name_.end()) {
                        for (const uint64_t ability_id : ids->second) {
                            if (const auto r = reach_.find(ability_id);
                                r != reach_.end() && max_expanded_reach > r->second.volume_reach)
                                r->second.volume_reach = max_expanded_reach;
                        }
                    }
                }
            }
        }
        // And by the record's own name, for a hit that names its targeting
        // record directly: a recursive hit's area is around what was struck,
        // and the record it names is not the ability's own.
        by_record_ = std::move(shapes);
        by_record_id_ = std::move(by_id);
    }

    /// How each ability is aimed (design/ability-aim.json): self, ground,
    /// unit, cone, direction; and whom it applies to, its ApplicableTargets
    /// mask (ignores_selected_enemy).
    void adopt_aim(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return;
        nlohmann::json document;
        input >> document;
        for (const auto& row : document.value("abilities", nlohmann::json::array())) {
            const auto id_str = row.value("ability_id", std::string{});
            if (id_str.empty()) continue;
            const auto id = std::stoull(id_str, nullptr, 0);
            const auto name = row.value("ability", std::string{});
            const auto mode = row.value("mode", std::string{});
            if (!mode.empty()) {
                aim_mode_by_id_[id] = mode;
                if (!name.empty()) aim_mode_by_name_[name] = mode;
            }
            // A ground-clicked ability's AreaTargetRange: how far from the
            // caster its decal may be placed (Summoner_PetCommand_GotoLocation
            // 4000). Absent, null or 0: the record sets none.
            if (const auto decal = row.find("area_decal_range");
                decal != row.end() && decal->is_number() && decal->get<double>() > 0)
                area_decal_range_by_id_[id] = decal->get<float>();
            const auto fields = row.value("fields", nlohmann::json::object());
            if (fields.contains("applicable_targets"))
                applicable_targets_by_id_[id] = fields.value("applicable_targets", 0u);
            if (fields.contains("target_requirement"))
                target_requirement_by_id_[id] = fields.value("target_requirement", std::string{});
            if (fields.contains("fallback_target"))
                fallback_target_by_id_[id] = fields.value("fallback_target", std::string{});
            if (fields.contains("activation_input"))
                activation_input_by_id_[id] = fields.value("activation_input", std::string{});
        }
    }

    /// The volumes of one targeting record, by that record's name, or nothing.
    /// `targeting-volumes.json`'s reading first, then the record's own
    /// volumes from `ability-targeting.json` (`load`).
    ///
    /// Two records can share a name with different shapes
    /// (`Book_Projectile_Split_Targeting`: 1000 cm in 0x5429e673177400f3,
    /// 350 cm in 0x5429e6732e700672, which the Book's hits name,
    /// design/targeting-volumes.json:4132,4165); `id`, when the caller has
    /// it (a recursive hit's `targeting_id`), picks the one record, not the
    /// union of both.
    const std::vector<AbilityReach>* volumes_named(std::string_view record, uint64_t id = 0) const {
        if (id) {
            const auto exact = by_record_id_.find(id);
            if (exact != by_record_id_.end() && !exact->second.empty()) return &exact->second;
        }
        const auto it = by_record_.find(std::string(record));
        if (it != by_record_.end() && !it->second.empty()) return &it->second;
        const auto own = record_volumes_.find(std::string(record));
        return own == record_volumes_.end() || own->second.empty() ? nullptr : &own->second;
    }

    /// The hurt-box volumes of that ability, or nothing.
    const std::vector<AbilityReach>* volumes_of(std::string_view ability) const {
        const auto it = by_name_.find(std::string(ability));
        return it == by_name_.end() ? nullptr : &it->second;
    }

    /// The targeting record `volumes_of` answers with, or empty.
    std::string record_of(std::string_view ability) const {
        const auto it = chosen_.find(std::string(ability));
        return it == chosen_.end() ? std::string() : it->second.first;
    }
    /// Whether that record is the ability's own gathering volume, swept from
    /// the caster, rather than a fallback with no better choice.
    bool gathers(std::string_view ability) const {
        const auto it = chosen_.find(std::string(ability));
        return it != chosen_.end() && it->second.second;
    }
    /// Whether a record is the area of a recursive hit.
    bool splash(std::string_view record) const { return splash_.count(std::string(record)) != 0; }
    /// How many abilities took a gathering record over the first one listed.
    size_t regathered() const { return regathered_; }
    /// Whether the files the roles are read from were found beside the volumes.
    bool roles_read() const { return roles_read_; }

    static int shape_of(const std::string& name) {
        if (name == "SHAPE_Box") return 1;
        if (name == "SHAPE_Sphere") return 2;
        if (name == "SHAPE_Capsule") return 3;
        if (name == "SHAPE_Cone") return 4;
        if (name == "SHAPE_Point") return 5;
        if (name == "SHAPE_OctreeSphere") return 6;
        return 0;
    }

    const AbilityReach* reach_of(uint64_t ability_id) const {
        const auto it = reach_.find(ability_id);
        return it == reach_.end() ? nullptr : &it->second;
    }
    size_t reaches() const { return reach_.size(); }
    size_t shaped() const { return by_name_.size(); }

    /// How far from the caster a ground-clicked ability's point may be, cm:
    /// its record's AreaTargetRange (design/ability-aim.json
    /// `area_decal_range`). 0 when the record sets none or is not ground-clicked.
    float area_decal_range(uint64_t ability_id) const {
        const auto it = area_decal_range_by_id_.find(ability_id);
        return it == area_decal_range_by_id_.end() ? 0.0f : it->second;
    }

    bool empty() const { return records_.empty(); }
    size_t size() const { return records_.size(); }

    // By ability name. The targeting record is named after the ability with a
    // `_Targeting` suffix, and a few carry the bare name.
    const AbilityTargeting* find(std::string_view ability) const {
        for (const auto* suffix : {"_Targeting", ""}) {
            const auto it = records_.find(std::string(ability) + suffix);
            if (it != records_.end()) return &it->second;
        }
        return nullptr;
    }

    // Null is unread/invalid; a non-null empty vector is native read-empty.
    const std::vector<TargetSorting>* sorting_named(std::string_view record) const;

    // By the record's own name, exactly.
    const AbilityTargeting* record_named(std::string_view record) const {
        const auto it = records_.find(std::string(record));
        return it == records_.end() ? nullptr : &it->second;
    }

    std::string_view aim_mode(uint64_t ability_id) const {
        const auto it = aim_mode_by_id_.find(ability_id);
        return it == aim_mode_by_id_.end() ? std::string_view{} : it->second;
    }

    std::string_view aim_mode(std::string_view ability_name) const {
        const auto it = aim_mode_by_name_.find(std::string(ability_name));
        return it == aim_mode_by_name_.end() ? std::string_view{} : it->second;
    }

    // FAoCAbilityRecordBase::ApplicableTargets, exported in ability-aim.json.
    // A missing mask differs from an explicitly untargeted ability (zero).
    std::optional<unsigned> applicable_targets(uint64_t ability_id) const {
        const auto it = applicable_targets_by_id_.find(ability_id);
        return it == applicable_targets_by_id_.end() ? std::nullopt : std::optional<unsigned>{it->second};
    }

    bool is_self(uint64_t ability_id) const { return aim_mode(ability_id) == "self"; }
    bool is_self(std::string_view ability_name) const { return aim_mode(ability_name) == "self"; }

    bool is_ground(uint64_t ability_id) const { return aim_mode(ability_id) == "ground"; }
    bool is_ground(std::string_view ability_name) const { return aim_mode(ability_name) == "ground"; }

    std::string_view target_requirement(uint64_t ability_id) const {
        const auto it = target_requirement_by_id_.find(ability_id);
        return it == target_requirement_by_id_.end() ? std::string_view{} : it->second;
    }
    std::string_view fallback_target(uint64_t ability_id) const {
        const auto it = fallback_target_by_id_.find(ability_id);
        return it == fallback_target_by_id_.end() ? std::string_view{} : it->second;
    }

    std::string_view activation_input(uint64_t ability_id) const {
        const auto it = activation_input_by_id_.find(ability_id);
        return it == activation_input_by_id_.end() ? std::string_view{} : it->second;
    }

    bool is_continual(uint64_t ability_id) const {
        return activation_input(ability_id) == "Continual";
    }

    bool requires_target(uint64_t ability_id) const {
        return target_requirement(ability_id) == "Always";
    }

    /// design/ability-los.json, the one copy the server holds (use-time sight and target validity).
    const AbilityLosCatalog& los() const { return los_; }

    bool check_target_validity(uint64_t ability_id) const {
        return los_.check_target_validity(ability_id);
    }

    bool requires_living_target(uint64_t ability_id) const {
        return is_continual(ability_id) && requires_target(ability_id) && check_target_validity(ability_id);
    }

    /// A self ability that applies to no enemy: its ApplicableTargets mask
    /// (design generator exports the byte) lacks TARGET_Enemy, 2 in
    /// EAffectedTarget (client type layout).
    /// Such a use aims at nobody the player selected: Tank_Aegis, mask 0.
    /// "Self" alone says less, only that the ability needs no target and has
    /// its volumes at the caster: Rogue_Kick is self, with mask 2, and wants
    /// an enemy selected. An ability with no mask in the file is not one.
    bool ignores_selected_enemy(uint64_t ability_id) const {
        constexpr unsigned kTargetEnemy = 2;
        const auto mask = applicable_targets_by_id_.find(ability_id);
        return is_self(ability_id) && mask != applicable_targets_by_id_.end() && (mask->second & kTargetEnemy) == 0;
    }

private:
    // The records a recursive hit names as its area, and the zones' areas.
    void read_roles(const std::filesystem::path& directory) {
        bool effects_read = false, zones_read = false;
        if (std::ifstream effects{directory / "effect-records.json"}) {
            nlohmann::json document;
            effects >> document;
            const auto hits = document.value("hits", nlohmann::json::object());
            for (const auto& [name, hit] : hits.items())
                for (const auto& link : hit.value("recursive", nlohmann::json::array()))
                    if (const auto area = link.value("targeting", std::string{}); !area.empty())
                        splash_.insert(area);
            effects_read = true;
        }
        if (std::ifstream zones{directory / "lingering-zones.json"}) {
            nlohmann::json document;
            zones >> document;
            for (const auto& zone : document.value("zones", nlohmann::json::array()))
                if (const auto area = zone.value("targeting", std::string{}); !area.empty())
                    zone_.insert(area);
            zones_read = true;
        }
        roles_read_ = effects_read && zones_read;
    }

    static std::string ascii_lower(std::string_view text) {
        std::string out(text);
        for (char& ch : out)
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        return out;
    }

    std::map<std::string, AbilityTargeting> records_;
    std::map<std::string, std::vector<TargetSorting>> sorting_;
    std::map<uint64_t, AbilityReach> reach_;
    std::map<std::string, std::vector<uint64_t>> ability_ids_by_lower_name_;
    std::set<std::pair<std::string, size_t>> hollow_volumes_;
    std::set<std::pair<std::string, size_t>> aoe_origin_volumes_;
    std::map<std::string, std::vector<AbilityReach>> by_name_;
    std::map<std::string, std::vector<AbilityReach>> by_record_;
    std::map<uint64_t, std::vector<AbilityReach>> by_record_id_;
    std::map<std::string, std::pair<std::string, bool>> chosen_;   // ability -> (record, gathers)
    std::set<std::string> splash_, zone_;
    size_t regathered_ = 0;
    bool roles_read_ = false;
    std::map<std::string, std::vector<AbilityReach>> record_volumes_;
    std::map<uint64_t, std::string> aim_mode_by_id_;
    std::map<std::string, std::string> aim_mode_by_name_;
    std::map<uint64_t, unsigned> applicable_targets_by_id_;
    std::map<uint64_t, std::string> target_requirement_by_id_, fallback_target_by_id_;
    std::map<uint64_t, std::string> activation_input_by_id_;
    AbilityLosCatalog los_;  // design/ability-los.json, read once by AbilityLosCatalog
    std::map<uint64_t, float> area_decal_range_by_id_;
};
}
