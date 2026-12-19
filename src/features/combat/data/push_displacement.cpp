// Holds the bodies moved out of push_displacement.h.
// The header's own file comment explains the thing.
#include "features/combat/data/push_displacement.h"

#include "stats/stat_expression.h"
#include "world/monster_definition.h"
#include "world/npc_effect_context.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <numbers>

namespace aoc::combat {

std::optional<aoc::protocol::emit::CrowdControlDisplacement> push_displacement(
    const aoc::abilities::CrowdControlRecord& record, const std::array<uint32_t, 4>& caster_guid,
    const std::array<double, 3>& caster_at, double caster_yaw_deg, double sync_start) {
    if (!record.displaces_from_source()) return std::nullopt;
    for (const auto coordinate : caster_at)
        if (!std::isfinite(coordinate)) return std::nullopt;
    if (!std::isfinite(caster_yaw_deg) || !std::isfinite(sync_start)) return std::nullopt;
    aoc::protocol::emit::CrowdControlDisplacement state;
    state.override_client_auth_movement = record.override_client_auth_movement;
    state.record_to_displace = static_cast<int64_t>(record.id);
    // Source is the caster: frame 162 names the same CharacterGuid twice.
    state.instigator_guid = caster_guid;
    state.source_guid = caster_guid;
    state.sync_start = sync_start;
    // A yaw alone as a quaternion: Z = sin(yaw/2), W = cos(yaw/2) >= 0 for a
    // yaw in [-180, 180], which is the W NetSerialize leaves implied. Frame
    // 162's Z -0.48604 is a -58.2 degree yaw; its X/Y (5e-7, 3e-7) are the
    // caster's own sub-degree tilt, which this server does not track.
    const double half = std::remainder(caster_yaw_deg, 360.0) * std::numbers::pi / 360.0;
    state.origin_rotation_xyz = {0.0, 0.0, std::sin(half)};
    // Frame 162's origin is 98 cm under the caster's standing capsule centre:
    // the player's own standing height, so the actor's feet.
    state.origin_translation = {caster_at[0], caster_at[1], caster_at[2] - aoc::world::kPlayerStandingHeightCm};
    return state;
}

double PushPath::travelled_at(double seconds) const {
    if (travelled_cm.empty() || !(seconds > 0)) return 0.0;
    const double steps = seconds / kStepS;
    const auto last = travelled_cm.size() - 1;
    if (!(steps < static_cast<double>(last))) return travelled_cm.back();
    const auto at = static_cast<size_t>(steps);
    const double fraction = steps - static_cast<double>(at);
    return travelled_cm[at] + (travelled_cm[at + 1] - travelled_cm[at]) * fraction;
}

PushPath knockback_slide(double speed_cm_s, const PushMovement& movement) {
    PushPath path;
    if (!std::isfinite(speed_cm_s) || !(speed_cm_s > 0)) return path;
    const double dt = PushPath::kStepS;
    const double friction = movement.ground_friction * movement.braking_friction_factor;
    double speed = speed_cm_s, travelled = 0;
    path.travelled_cm.push_back(0);
    // Bounded: braking takes any speed to a stop in well under this many steps.
    for (int step = 0; step < 100000 && speed >= 10.0; ++step) {
        const double next = std::max(0.0, speed - (friction * speed + movement.braking_deceleration) * dt);
        travelled += 0.5 * (speed + next) * dt;
        speed = next;
        path.travelled_cm.push_back(travelled);
    }
    return path;
}

PushPath push_path(const std::string& parameterization,
                   const std::function<std::optional<double>(double away_cm)>& magnitude, double push_seconds,
                   const PushMovement& movement) {
    PushPath path;
    const bool force = parameterization == "Force";
    if (!force && parameterization != "Acceleration") return path;
    if (!std::isfinite(push_seconds) || !(movement.mass > 0)) return path;
    // UE's BRAKE_TO_STOP_VELOCITY, the speed ApplyVelocityBraking stops at.
    constexpr double kBrakeToStopCmS = 10.0;
    // A push is over in seconds; this only bounds a magnitude that is not.
    constexpr double kLongestCoastS = 10.0;
    const double dt = PushPath::kStepS;
    const double friction = std::max(0.0, movement.ground_friction * movement.braking_friction_factor);
    const double braking = std::max(0.0, movement.braking_deceleration);
    if (!(friction > 0)) return path;
    double speed = 0, travelled = 0;
    path.travelled_cm.push_back(0.0);
    for (size_t step = 0;; ++step) {
        const double t = static_cast<double>(step) * dt;
        const bool pushing = t < push_seconds;
        if (!pushing && (speed <= 0 || t > push_seconds + kLongestCoastS)) break;
        double accel = 0;
        if (pushing) {
            const auto pushed = magnitude(travelled);
            if (pushed && std::isfinite(*pushed)) accel = force ? *pushed / movement.mass : *pushed;
        }
        // dv/dt = accel - braking - friction * v while it moves, solved
        // exactly over the step with the push held where the step began:
        // v runs toward `settles` as e^(-friction t). A push no stronger
        // than the braking never starts it, and braking never reverses it;
        // once the push is over it stops at kBrakeToStopCmS.
        const double settles = (accel - braking) / friction;
        const double floor = pushing ? 0.0 : kBrakeToStopCmS;
        double moving_for = dt;
        if (speed <= 0 && settles <= 0) {
            moving_for = 0;
        } else if (settles < floor) {
            // It slows to its stop within the step, or after it.
            const double stops = std::log((speed - settles) / (floor - settles)) / friction;
            if (stops < dt) moving_for = std::max(0.0, stops);
        }
        const double decay = std::exp(-friction * moving_for);
        travelled += settles * moving_for + (speed - settles) * (1.0 - decay) / friction;
        speed = moving_for < dt ? 0.0 : settles + (speed - settles) * decay;
        path.travelled_cm.push_back(travelled);
    }
    return path;
}

std::optional<double> push_magnitude(const aoc::abilities::CrowdControlRecord& record,
                                     const std::array<double, 3>& caster_at, const std::array<double, 3>& target_at) {
    aoc::world::EffectUse use;
    use.caster_at = caster_at;
    use.target_at = target_at;
    aoc::world::EffectContext context(aoc::world::EffectTargetView{}, nullptr, std::chrono::steady_clock::now(), &use);
    try {
        const double value = aoc::stats::evaluate(record.push_magnitude, context);
        return std::isfinite(value) ? std::optional(value) : std::nullopt;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<CreaturePush> creature_push(const aoc::abilities::CrowdControlRecord& record,
                                          const std::array<double, 3>& caster_at, double caster_yaw_deg,
                                          const std::array<double, 3>& target_at, double push_seconds,
                                          const PushMovement& movement) {
    if (!record.displaces_from_source() || record.push_magnitude.empty()) return std::nullopt;
    for (const auto coordinate : caster_at)
        if (!std::isfinite(coordinate)) return std::nullopt;
    for (const auto coordinate : target_at)
        if (!std::isfinite(coordinate)) return std::nullopt;
    if (!std::isfinite(caster_yaw_deg) || record.push_direction[2] != 0.0) return std::nullopt;
    // PushDirection in the origin's frame, the origin facing the caster's yaw
    // (OriginOrientation "Source"; its scale is the world's).
    const double yaw = caster_yaw_deg * std::numbers::pi / 180.0;
    const double ax = record.push_direction[0], ay = record.push_direction[1];
    double dx = ax * std::cos(yaw) - ay * std::sin(yaw), dy = ax * std::sin(yaw) + ay * std::cos(yaw);
    const double length = std::hypot(dx, dy);
    if (!(length > 0)) return std::nullopt;
    dx /= length;
    dy /= length;
    const std::array<double, 3> origin{caster_at[0], caster_at[1], caster_at[2] - aoc::world::kPlayerStandingHeightCm};
    bool ended = false;
    CreaturePush push;
    push.heading_deg = std::atan2(dy, dx) * 180.0 / std::numbers::pi;
    if (push.heading_deg < 0) push.heading_deg += 360.0;
    push.path = push_path(record.push_parameterization, [&](double away_cm) -> std::optional<double> {
        if (ended) return std::nullopt;
        const std::array<double, 3> at{target_at[0] + dx * away_cm, target_at[1] + dy * away_cm, target_at[2]};
        // Within the arrival distance of the origin a step pushes nothing,
        // and with bEndPushAtArrival nothing after it does (protocol-ref).
        const double from_origin = std::hypot(at[0] - origin[0], at[1] - origin[1], at[2] - origin[2]);
        if (from_origin <= record.push_arrival_distance) {
            ended = record.end_push_at_arrival;
            return std::nullopt;
        }
        return push_magnitude(record, caster_at, at);
    }, push_seconds, movement);
    if (push.path.travelled_cm.empty()) return std::nullopt;
    return push;
}

}  // namespace aoc::combat
