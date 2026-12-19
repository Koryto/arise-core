#pragma once
// How high a gathering cone reaches above and below the caster (#1433, #1931). `AbilityReach::contains` asks a cone's
// height through `reaches_floor`, which takes the cone's whole length as its vertical extent: Scatter Shot's
// 2500 cm gather cone took in creatures up to ~26 m above or below the Ranger, so its arrows struck and pulled
// mobs on the floor under a dungeon walkway. Conversely, projecting the cone strictly horizontally ignored the
// caster's look pitch (`ControlRotation` pitch) and clipped elevated targets on hills and slopes (#1931).
//
// `GatherConeFrame` models the cone's 3D aim axis from `(yaw_deg, pitch_deg)` and checks vertical containment against
// the cone's half-angle opening plus the target's vertical body allowance. At `pitch_deg == 0` with the default
// player half-height, it reduces to the horizontal opening rule, preserving multi-floor separation.
#include "abilities/targeting_catalog.h"

namespace aoc::combat {

/// 3D aiming frame for a gathering cone (yaw and pitch in degrees, UE5 convention: positive pitch aims upward).
class GatherConeFrame final {
public:
    /// Clamp pitch strictly below +/-90 degrees so the horizontal forward projection stays well-defined.
    static constexpr double kMaxPitchDeg = 89.0;

    explicit GatherConeFrame(double yaw_deg, double pitch_deg = 0.0) noexcept;

    double yaw_deg() const noexcept { return yaw_deg_; }
    double pitch_deg() const noexcept { return pitch_deg_; }

    /// Whether a body at horizontal offset `(dx, dy)` and floor offset `floor_dz` (target floor minus cone origin
    /// floor, in cm) lies within `cone`'s pitched vertical opening at `scale`, allowing `target_half_height_cm`
    /// (at least `kPlayerHalfHeightCm`) for the body's vertical extent. Any non-cone shape, or a cone without an
    /// angle or reach, is left to `AbilityReach::contains` and returns `true`.
    bool holds_height(const aoc::abilities::AbilityReach& cone, double dx, double dy, double floor_dz,
                      double scale = 1.0,
                      double target_half_height_cm = aoc::abilities::kPlayerHalfHeightCm) const noexcept;

private:
    double yaw_deg_ = 0.0;
    double pitch_deg_ = 0.0;
    double cos_yaw_ = 1.0;
    double sin_yaw_ = 0.0;
    double cos_pitch_ = 1.0;
    double sin_pitch_ = 0.0;
};

/// Convenience wrapper around `GatherConeFrame::holds_height`.
/// When `pitch_deg` is 0 and `target_half_height_cm` is `kPlayerHalfHeightCm`, this matches the horizontal opening
/// rule `|floor_dz - offset_z * scale| <= ahead * tan(half) + kPlayerHalfHeightCm`.
bool gather_cone_holds_height(const aoc::abilities::AbilityReach& cone, double dx, double dy, double yaw_deg,
                              double floor_dz, double scale = 1.0, double pitch_deg = 0.0,
                              double target_half_height_cm = aoc::abilities::kPlayerHalfHeightCm);

}  // namespace aoc::combat
