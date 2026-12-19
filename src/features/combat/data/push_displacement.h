#pragma once
// A push or a pull on a creature (docs/abilities.md, "Displacement
// crowd-control state" and "Who moves a pushed creature"): the displacement
// crowd-control state `CrowdControlStateCodec::displacement_properties`
// carries, built from the record and the player who cast it, and the path
// the push carries the creature along, which the server walks it down.
//
// The client never moves a creature from that state. It turns the record's
// push into an `AddForce` on the creature's movement component
// (`UAoCStatsComponent::UpdatePushVelocity` protocol-ref, the vtable call at
// protocol-ref), and a force only acts inside the movement component's own
// step, which for a creature runs on the server: the client draws a creature
// where the server's movement updates put it. Keith's live test of
// 2026-10-29 20:30:52 is the same answer from the other side: the state
// reached the client and the goblin did not move. The captured start
// (wire fixture cb283618, Mage Tempestuous push frames 162/192) shows the
// pushed creature's replicated location within 10 cm of where it stood for
// the whole push; which mass or tick rate kept retail's server from moving
// that creature is not known (docs/abilities.md, "Who moves a pushed
// creature").
#include "abilities/crowd_control_record_catalog.h"
#include "protocol/emit/crowd_control_state_codec.h"
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace aoc::combat {

/// The state `record` starts when `caster` (CharacterGuid words, capsule
/// centre, yaw in degrees) pushes at `sync_start` on the shared clock.
/// Nothing for a record that does not displace, or whose OriginTransform is
/// not the caster's own location and orientation ("Source"/"Source", the one
/// origin a capture shows): any other origin is not built from a guess.
std::optional<aoc::protocol::emit::CrowdControlDisplacement> push_displacement(
    const aoc::abilities::CrowdControlRecord& record, const std::array<uint32_t, 4>& caster_guid,
    const std::array<double, 3>& caster_at, double caster_yaw_deg, double sync_start);

/// What a walking creature's movement component brakes and weighs with: the
/// values `UCharacterMovementComponent`'s constructor (protocol-ref) writes,
/// which NPCPawn's own CharMoveComp (config/monsters/blueprints/NPCPawn.json)
/// and the goblin's leave alone. `bUseSeparateBrakingFriction` stays clear
/// (protocol-ref sets bits 1 and 2 of +0x338 only), so braking uses the
/// ground friction.
struct PushMovement {
    double mass = 100.0;                   // Mass, +0x350 (protocol-ref)
    double ground_friction = 8.0;          // GroundFriction, +0x284 (protocol-ref)
    double braking_friction_factor = 2.0;  // BrakingFrictionFactor, +0x2E4 (protocol-ref)
    double braking_deceleration = 2048.0;  // BrakingDecelerationWalking, +0x2F0 (protocol-ref)
};

/// How far along its push a creature has travelled, by time from the push's
/// start: `travelled_cm[i]` at `i * kStepS`, the last where it comes to rest.
struct PushPath {
    /// The integration step. Not a game number: small enough that the
    /// result is the movement component's own equations, not this step's.
    static constexpr double kStepS = 0.004;
    std::vector<double> travelled_cm;
    double length_cm() const { return travelled_cm.empty() ? 0.0 : travelled_cm.back(); }
    double seconds() const { return travelled_cm.empty() ? 0.0 : (travelled_cm.size() - 1) * kStepS; }
    /// Clamped to the path: 0 before it, its length after it.
    double travelled_at(double seconds) const;
};

/// The path a Force or an Acceleration push (`parameterization`, the
/// record's PushParameterization) carries a walking creature along, while it
/// stands for `push_seconds` and then as the creature brakes to a stop.
/// `magnitude(away_cm)` is the record's PushMagnitude with the creature
/// `away_cm` along the push, or nothing for a step it pushes nothing.
///
/// Each step is the movement component's: the push's `AddForce` (a Force
/// over the mass; an Acceleration as it stands, since
/// `UpdatePushVelocity` multiplies it by the mass first) is added to the
/// velocity, and then `ApplyVelocityBraking` takes `ground_friction *
/// braking_friction_factor` times the velocity plus `braking_deceleration`
/// off it, never past zero: a push weaker than the braking moves nothing.
/// Once the push is over, under `BRAKE_TO_STOP_VELOCITY` (10 cm/s) it stops.
/// Empty for any other parameterization: a Velocity push sets the
/// creature's velocity outright and where that ends is not read, and only
/// a Time push reads PushDuration (protocol-ref).
PushPath push_path(const std::string& parameterization,
                   const std::function<std::optional<double>(double away_cm)>& magnitude, double push_seconds,
                   const PushMovement& movement = {});

/// A knocked-back body's slide once it lands with `speed_cm_s` across the
/// ground (#742): `ApplyVelocityBraking`, `ground_friction *
/// braking_friction_factor` times the velocity plus `braking_deceleration`
/// off it each step, stopping under BRAKE_TO_STOP_VELOCITY (10 cm/s) -- the
/// walking movement's braking with no input, as `push_path` brakes a push.
/// Empty for no speed.
PushPath knockback_slide(double speed_cm_s, const PushMovement& movement = {});

/// `record`'s PushMagnitude with its instigator's root at `caster_at` and the
/// creature's at `target_at` (both capsule centres: `GetDistanceBetween`
/// measures root to root in three dimensions), evaluated the way a hit's
/// expressions are. Nothing when the expression cannot be evaluated.
std::optional<double> push_magnitude(const aoc::abilities::CrowdControlRecord& record,
                                     const std::array<double, 3>& caster_at, const std::array<double, 3>& target_at);

/// A push from its caster, laid out: the way the creature travels (degrees,
/// retail's yaw convention) and how far it has travelled by when.
struct CreaturePush {
    double heading_deg = 0;
    PushPath path;
};

/// The push `record` gives a creature whose root stands at `target_at` when
/// its caster, root at `caster_at` and facing `caster_yaw_deg`, pushes it for
/// `push_seconds` (its crowd-control state's own time). The direction is
/// PushDirection turned by the caster's yaw; the origin the arrival is
/// measured from is the caster's feet, as the state's own is
/// (`push_displacement`). With `end_push_at_arrival`, a creature that comes
/// within `push_arrival_distance` of it is pushed no further.
///
/// Nothing for a record `push_displacement` builds no state for, a
/// direction with any height (a launch is not a walk), a parameterization
/// `push_path` does not lay out, or a position that is not a number.
std::optional<CreaturePush> creature_push(const aoc::abilities::CrowdControlRecord& record,
                                          const std::array<double, 3>& caster_at, double caster_yaw_deg,
                                          const std::array<double, 3>& target_at, double push_seconds,
                                          const PushMovement& movement = {});

}  // namespace aoc::combat
