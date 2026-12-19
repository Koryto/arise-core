#include "features/combat/data/gather_cone_height.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace aoc::combat {

namespace {
// `AbilityReach::shape` is EHitboxShape: 1 box, 2 sphere, 3 capsule, 4 cone (targeting_catalog.h).
constexpr int kConeShape = 4;

double sanitize_pitch(double pitch_deg) noexcept {
    if (!std::isfinite(pitch_deg)) return 0.0;
    return std::clamp(pitch_deg, -GatherConeFrame::kMaxPitchDeg, GatherConeFrame::kMaxPitchDeg);
}
}  // namespace

GatherConeFrame::GatherConeFrame(double yaw_deg, double pitch_deg) noexcept
    : yaw_deg_(std::isfinite(yaw_deg) ? yaw_deg : 0.0),
      pitch_deg_(sanitize_pitch(pitch_deg)) {
    const double yaw = yaw_deg_ * std::numbers::pi / 180.0;
    const double pitch = pitch_deg_ * std::numbers::pi / 180.0;
    cos_yaw_ = std::cos(yaw);
    sin_yaw_ = std::sin(yaw);
    cos_pitch_ = std::cos(pitch);
    sin_pitch_ = std::sin(pitch);
}

bool GatherConeFrame::holds_height(const aoc::abilities::AbilityReach& cone, double dx, double dy, double floor_dz,
                                   double scale, double target_half_height_cm) const noexcept {
    if (cone.shape != kConeShape || !(cone.angle > 0) || !(cone.max_reach > 0)) return true;
    const double ahead_xy = dx * cos_yaw_ + dy * sin_yaw_ - cone.offset_x * scale;
    if (ahead_xy <= 0) return false;  // behind the apex: `contains` refuses it as well
    const double off_z = floor_dz - cone.offset_z * scale;
    // Project (ahead_xy, off_z) into the vertical plane aligned with the pitched cone axis.
    // At pitch == 0 this reduces identically to along_axis = ahead_xy, perp_z = off_z.
    const double along_axis = ahead_xy * cos_pitch_ + off_z * sin_pitch_;
    if (along_axis <= 0) return false;
    const double perp_z = -ahead_xy * sin_pitch_ + off_z * cos_pitch_;
    const double half = cone.angle * 0.5 * std::numbers::pi / 180.0;
    const double body_allowance = std::max(
        aoc::abilities::kPlayerHalfHeightCm,
        std::isfinite(target_half_height_cm) ? target_half_height_cm : 0.0);
    return std::abs(perp_z) <= along_axis * std::tan(half) + body_allowance;
}

bool gather_cone_holds_height(const aoc::abilities::AbilityReach& cone, double dx, double dy, double yaw_deg,
                              double floor_dz, double scale, double pitch_deg, double target_half_height_cm) {
    return GatherConeFrame(yaw_deg, pitch_deg)
        .holds_height(cone, dx, dy, floor_dz, scale, target_half_height_cm);
}

}  // namespace aoc::combat
