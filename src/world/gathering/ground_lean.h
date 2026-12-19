#pragma once
// How a spawner's rare leans on the rock it takes over (docs/gathering-wire.md "A rare on a rock leans with the
// ground"). Retail opens the rare's AGatherableActor exactly on the foliage instance it suppressed, and with a
// rotation: 3 762 of the 3 807 captured opens that stand on an instance carry one (SEEN). On a Basalt or Granite
// rock its up axis is the normal of what the rock stands on: the landscape's, 562 of 593 within 5 degrees (SEEN,
// every such open on the landscape), and a cliff's or a rock mesh's off it, 11 of 19 (SEEN, the opens on a
// structure's floor); on a VolcanicRock or Sandstone rock it stands upright, 44 of 44 (SEEN). This server knows where
// each instance stands but not how it is turned (design/foliage-instances.json keeps the translation alone), so the
// lean is rebuilt from the heights of that surface -- what the host's own rotation is, from the painter's
// align-to-normal, is INFERRED from that agreement. Upright, a shallow ore on a slope sinks into the ground on its
// uphill side.
#include "world/world_ground.h"

#include <array>
#include <cmath>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace aoc::world {

/// Whether a rare standing on an instance of `species` (a foliage component's dde_record_name,
/// design/foliage-cells.json) leans with the ground: a Basalt or a Granite rock (docs/gathering-wire.md "A rare on
/// a rock leans with the ground", SEEN per host species). Every other host keeps the upright stance.
inline bool host_leans_with_ground(std::string_view species) {
    return species.starts_with("Stone_Basalt_") || species.starts_with("Stone_Granite_");
}

/// The landscape's height at (x, y), nothing where there is none (world/terrain_heights.h TerrainHeights::ground).
using GroundHeightAt = std::function<std::optional<double>(double x_cm, double y_cm)>;
/// Every floor on the vertical line at (x, y), the landscape's among them (world/world_ground.h WorldGround::floors).
using FloorsAt = std::function<std::vector<GroundFloor>(double x_cm, double y_cm)>;

/// The slope is the heights 1 m either side: the step that fits retail's leans best (median 0.60 degrees off the
/// normal it gives, against 0.67 at 2 m).
inline constexpr double kGroundLeanStepCm = 100.0;
/// A host from 1 m under the landscape to 30 cm over it stands on it: inside that band 606 of 652 retail rares on a
/// Basalt or Granite rock lean with the landscape, outside it (a cave floor, a structure) 2 of 31 do. A host off the
/// landscape stands on a structure's floor by the same band (`floor_lean_pyr_deg`).
inline constexpr double kGroundLeanBelowCm = 100.0;
inline constexpr double kGroundLeanAboveCm = 30.0;
/// A floor 1 m to the side more than this far up or down from the host's own structure floor is not that floor's
/// surface -- its edge, the landscape far under a cliff, a rock beside it -- and gives no lean: no retail rare on a
/// Basalt or Granite rock leans more than 43.5 degrees (683 opens), and 1 m in 1 m is 45.
inline constexpr double kFloorLeanMaxRiseCm = 100.0;

/// The pitch, yaw and roll (an FRotator in degrees, the order the open's rotation is written in) that stand an
/// actor's up axis on the normal of a surface whose heights 1 m east, west, south and north of it are given, yaw 0.
///
/// The up axis of an FRotator with yaw 0 is (-cos(roll) sin(pitch), sin(roll), cos(roll) cos(pitch)): the
/// rotation matrix's Z row. The same formula, read the other way, measured the leans quoted above off retail's
/// captured rotations.
inline std::array<double, 3> lean_of_heights_pyr_deg(double east, double west, double south, double north) {
    const double hx = (east - west) / (2 * kGroundLeanStepCm), hy = (south - north) / (2 * kGroundLeanStepCm);
    const double length = std::sqrt(hx * hx + hy * hy + 1.0);
    const double nx = -hx / length, ny = -hy / length, nz = 1.0 / length;
    constexpr double kDegrees = 180.0 / 3.14159265358979323846;
    return std::array<double, 3>{std::atan2(-nx, nz) * kDegrees, 0.0, std::asin(ny) * kDegrees};
}

/// Whether a host at `z_cm` stands on the landscape whose height there is `here_cm` (kGroundLeanBelowCm,
/// kGroundLeanAboveCm).
inline bool stands_on_landscape(std::optional<double> here_cm, double z_cm) {
    return here_cm && z_cm >= *here_cm - kGroundLeanBelowCm && z_cm <= *here_cm + kGroundLeanAboveCm;
}

/// The lean that stands an actor's up axis on the landscape's normal at (x, y). Nothing when a height is missing or
/// `z_cm` is not on the landscape there.
inline std::optional<std::array<double, 3>> ground_lean_pyr_deg(const GroundHeightAt& ground, double x_cm, double y_cm,
                                                                double z_cm) {
    if (!stands_on_landscape(ground(x_cm, y_cm), z_cm)) return std::nullopt;
    const auto east = ground(x_cm + kGroundLeanStepCm, y_cm), west = ground(x_cm - kGroundLeanStepCm, y_cm);
    const auto south = ground(x_cm, y_cm + kGroundLeanStepCm), north = ground(x_cm, y_cm - kGroundLeanStepCm);
    if (!east || !west || !south || !north) return std::nullopt;
    return lean_of_heights_pyr_deg(*east, *west, *south, *north);
}

/// The lean that stands an actor's up axis on the normal of the structure floor a host off the landscape stands on
/// -- a cliff, a rock mesh. Of the 19 retail rares on a Basalt or Granite rock that stand on one, 11 have their up
/// axis within 5 degrees of the normal this gives (median 3.6), against 2 upright and 1 on the landscape's (SEEN).
/// The host's floor is the structure's (never the landscape's) nearest it of those it stands on, from 1 m under to
/// 30 cm over; the height 1 m to each side is the floor there nearest that one, the landscape's included. Nothing
/// when the host stands on no structure's floor (a cave the collision does not hold) or a side's nearest floor is
/// more than kFloorLeanMaxRiseCm from it.
inline std::optional<std::array<double, 3>> floor_lean_pyr_deg(const FloorsAt& floors, double x_cm, double y_cm,
                                                               double z_cm) {
    std::optional<double> on;
    for (const auto& f : floors(x_cm, y_cm))
        if (!f.terrain && z_cm >= f.z - kGroundLeanBelowCm && z_cm <= f.z + kGroundLeanAboveCm &&
            (!on || std::abs(f.z - z_cm) < std::abs(*on - z_cm)))
            on = f.z;
    if (!on) return std::nullopt;
    const auto side = [&](double x, double y) -> std::optional<double> {
        std::optional<double> nearest;
        for (const auto& f : floors(x, y))
            if (!nearest || std::abs(f.z - *on) < std::abs(*nearest - *on)) nearest = f.z;
        if (!nearest || std::abs(*nearest - *on) > kFloorLeanMaxRiseCm) return std::nullopt;
        return nearest;
    };
    const auto east = side(x_cm + kGroundLeanStepCm, y_cm), west = side(x_cm - kGroundLeanStepCm, y_cm);
    const auto south = side(x_cm, y_cm + kGroundLeanStepCm), north = side(x_cm, y_cm - kGroundLeanStepCm);
    if (!east || !west || !south || !north) return std::nullopt;
    return lean_of_heights_pyr_deg(*east, *west, *south, *north);
}

/// The lean a rare on a leaning host opens with: the landscape's (`ground_lean_pyr_deg`) where the host stands on
/// the landscape, otherwise that of the structure floor it stands on (`floor_lean_pyr_deg`) when `floors` is set.
/// Nothing stands the actor upright, as before.
inline std::optional<std::array<double, 3>> host_lean_pyr_deg(const GroundHeightAt& ground, const FloorsAt& floors,
                                                              double x_cm, double y_cm, double z_cm) {
    if (stands_on_landscape(ground(x_cm, y_cm), z_cm)) return ground_lean_pyr_deg(ground, x_cm, y_cm, z_cm);
    if (!floors) return std::nullopt;
    return floor_lean_pyr_deg(floors, x_cm, y_cm, z_cm);
}

}  // namespace aoc::world
