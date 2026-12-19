#pragma once
// ============================================================================
//  features/caravans/net/caravan_placement.h
//
//  What the server asks of a placement before it follows it. The Convert's ServerHandleStateChangeFromDeployable (683) and the Unstuck's ServerPlaceDeployable (735) both carry the TargetTransform the
//  player put the preview at -- the dock, or the floor the wagon is to be put on -- and it is the client's number: one that is no number, lies outside the world or lies farther from the vehicle across the
//  ground than the record's placement cylinder lets a preview go (and a little more, CaravanConversionCodec::kPlacementSlackCm) is not followed. The cylinder's radius is the SERVER's copy, never the
//  message's own PlacementCylinderRadius, which the client could make as large as it liked.
// ============================================================================
#include "features/caravans/wire/caravan_conversion_codec.h"

#include <array>
#include <string>

namespace aoc::net {

struct PlacementCheck {
    /// Why the placement is not followed; empty when it is.
    std::string refusal;
    /// How far the translation stands from the anchor across the ground (x and y), in cm: measured when the refusal is empty, or when the refusal is the distance's.
    double apart_cm = 0;
};

/// `target`'s rotation and translation are numbers, the translation lies inside the world (`valid_character_position`) and stands within `radius_cm` plus the slack of `anchor` across the ground.
/// `anchor_name` is what the refusal calls the anchor: "vehicle" or "wagon".
PlacementCheck check_placement(const aoc::protocol::emit::DeployTransform& target, const std::array<double, 3>& anchor, double radius_cm, const char* anchor_name);

}  // namespace aoc::net
