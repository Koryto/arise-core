#pragma once
// Resolving a pawn's ServerMovePacked when its MovementBase names the CollisionCylinder
// of a dynamic character actor -- a summoned mount (MountLayout::kCapsule = 30), a creature
// (NpcCombatant::capsule_guid), or another player's body (PlayerBody::kCollisionCylinder = 44),
// whether exported directly or serialized inline via ObjectId == 1 ("CollisionCylinder",
// protocol notes).
//
// UE5 sends Location and Acceleration in the base component's local frame (unscaled, turned by
// FRotator(0, yaw, 0).RotateVector, MovementBaseUtility::TransformBasedLocation / Direction;
// test_elevator_based_move.cpp:86-103). Resolved moves clear `based` and enter `position_moves`
// so the normal movement gate and position check judge them.
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/wire/packed_character_move.h"

#include <array>
#include <cmath>
#include <optional>

namespace aoc::net {

inline constexpr double kMaxActorBaseAcrossCm = 500.0;
inline constexpr double kMaxActorBaseVerticalCm = 600.0;

inline bool actor_base_matches(const protocol::emit::FIntrepidNetworkGUID& actor,
                               const protocol::emit::FIntrepidNetworkGUID& capsule,
                               const wire::PackedCharacterMove& based) {
    if (!based.based || based.has_base_bone) return false;
    if (based.base_inline) {
        return based.base_cylinder && actor.ObjectId != 0 &&
               based.base_object == actor.ObjectId &&
               based.base_server == actor.ServerId &&
               based.base_randomizer == actor.Randomizer;
    }
    return capsule.ObjectId != 0 &&
           based.base_object == capsule.ObjectId &&
           based.base_server == capsule.ServerId &&
           based.base_randomizer == capsule.Randomizer;
}

inline std::optional<wire::PackedCharacterMove> actor_based_move(
        const wire::PackedCharacterMove& based,
        const std::array<double, 3>& base_world_cm,
        double base_yaw_deg) {
    if (!based.based || based.has_base_bone) return std::nullopt;
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(based.location[i]) || !std::isfinite(based.acceleration[i]) ||
            !std::isfinite(base_world_cm[i]))
            return std::nullopt;
    }
    if (!std::isfinite(base_yaw_deg)) return std::nullopt;
    if (std::hypot(based.location[0], based.location[1]) > kMaxActorBaseAcrossCm ||
        std::abs(based.location[2]) > kMaxActorBaseVerticalCm)
        return std::nullopt;

    constexpr double kPi = 3.14159265358979323846;
    const double rad = base_yaw_deg * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);

    wire::PackedCharacterMove in_world = based;
    in_world.based = false;
    in_world.location = {
        base_world_cm[0] + based.location[0] * c - based.location[1] * s,
        base_world_cm[1] + based.location[0] * s + based.location[1] * c,
        base_world_cm[2] + based.location[2],
    };
    in_world.acceleration = {
        based.acceleration[0] * c - based.acceleration[1] * s,
        based.acceleration[0] * s + based.acceleration[1] * c,
        based.acceleration[2],
    };
    return in_world;
}

}  // namespace aoc::net
