#pragma once
// The bounds of what a rider's own move may claim relative to the thing that carries it. A move on a lift names its place
// as an offset from the platform (`elevator_world_point(shaft, offset, z)`): an unbounded offset puts the pawn anywhere
// in the world, so the offset is clamped to the platform's neighbourhood.
#include <algorithm>
#include <array>
#include <cmath>

namespace aoc::anticheat {

/// A lift platform's reach, as a box around the platform: 500 cm either way across, 300 cm below, 800 cm above. The SHAPE is new -- a box around the platform
/// in the platform's own frame, which is what the client's offset is. The numbers are borrowed from `ride_elevator`'s recognition of a pawn in a shaft
/// (net/game_server/elevators.inl:390), which tests a radius of 500 cm around the shaft root and 300 cm below the root / 800 cm above the shaft's top, in the WORLD
/// frame; nothing in docs/ says how big a platform is (probe P4). A wide platform would be clamped; the report is how it would be noticed.
constexpr double kLiftHalfWidthCm = 500.0;
constexpr double kLiftBelowCm = 300.0;
constexpr double kLiftAboveCm = 800.0;

inline bool lift_offset_in_bounds(const std::array<double, 3>& offset) {
    return std::abs(offset[0]) <= kLiftHalfWidthCm && std::abs(offset[1]) <= kLiftHalfWidthCm &&
           offset[2] >= -kLiftBelowCm && offset[2] <= kLiftAboveCm;
}

inline std::array<double, 3> clamp_lift_offset(const std::array<double, 3>& offset) {
    return {std::clamp(offset[0], -kLiftHalfWidthCm, kLiftHalfWidthCm),
            std::clamp(offset[1], -kLiftHalfWidthCm, kLiftHalfWidthCm),
            std::clamp(offset[2], -kLiftBelowCm, kLiftAboveCm)};
}

/// A ship's deck, as a box around the part a move names (`ride_deck`, net/game_server/boats.inl), in that part's own frame:
/// 2500 cm either way along the keel, 800 cm either way across, 800 cm below and 1600 cm above. The numbers are ours, with
/// margin, from the Corsair's WaterShapeComponent box (1173 x 313 x 528 cm half-extents, BP_CorsairBase's cooked export),
/// live Corsair bowsprit walks reaching x = 2093 cm on CharacterMesh0 (part +50), and its mesh 502 cm under the root
/// (BP_NavalVehicleBase's CollisionCylinder, docs/boats.md 4.12 "On the deck"); retail's own Corsair deck sample
/// (940.7, -153.6, 441.0) and the live Rowboat's (-0.8, 0, 113.0) are well inside.
constexpr double kDeckHalfLengthCm = 2500.0;
constexpr double kDeckHalfWidthCm = 800.0;
constexpr double kDeckBelowCm = 800.0;
constexpr double kDeckAboveCm = 1600.0;

inline bool deck_offset_in_bounds(const std::array<double, 3>& offset) {
    return std::abs(offset[0]) <= kDeckHalfLengthCm && std::abs(offset[1]) <= kDeckHalfWidthCm &&
           offset[2] >= -kDeckBelowCm && offset[2] <= kDeckAboveCm;
}

inline std::array<double, 3> clamp_deck_offset(const std::array<double, 3>& offset) {
    return {std::clamp(offset[0], -kDeckHalfLengthCm, kDeckHalfLengthCm),
            std::clamp(offset[1], -kDeckHalfWidthCm, kDeckHalfWidthCm),
            std::clamp(offset[2], -kDeckBelowCm, kDeckAboveCm)};
}

}  // namespace aoc::anticheat
