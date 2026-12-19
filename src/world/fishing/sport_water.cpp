// Holds the body of world/fishing/sport_water.h; its file comment explains the rule.
#include "world/fishing/sport_water.h"

#include <algorithm>
#include <optional>

namespace aoc::world::fishing {

namespace {

/// Halvings of the step from `from` to `candidate` when it leaves the water: a step is one root-motion tick (1/15 s,
/// at most ~1200 cm/s, about 80 cm), which 8 halvings narrow to well under a centimetre.
constexpr int kShoreSearchHalvings = 8;

}  // namespace

std::array<double, 3> sport_keep_in_water(const WaterVolumes* water_volumes, const WaterGroundAt* ground, SportWater water,
                                          const std::array<double, 3>& from, const std::array<double, 3>& candidate,
                                          double swim_z, double body_cm, double max_depth_cm) {
    std::array<double, 3> kept = candidate;
    std::optional<double> surface;
    if (water_volumes && !water_volumes->empty()) {
        const auto expected = water == SportWater::Fresh ? WaterBox::Kind::Swim : WaterBox::Kind::Sea;
        const auto surface_here = [&](double x, double y) -> std::optional<double> {
            const auto hit = water_volumes->surface_at(x, y, swim_z, kSportFishWaterWindow, ground);
            if (!hit || !hit->box || hit->box->kind != expected) return std::nullopt;
            return hit->surface_z;
        };
        surface = surface_here(candidate[0], candidate[1]);
        if (!surface) {
            surface = surface_here(from[0], from[1]);
            if (!surface) {
                kept[0] = from[0];
                kept[1] = from[1];
            } else {
                // The farthest point on the way that is still water.
                double lo = 0.0, hi = 1.0;
                for (int i = 0; i < kShoreSearchHalvings; ++i) {
                    const double mid = 0.5 * (lo + hi);
                    const double mx = from[0] + (candidate[0] - from[0]) * mid;
                    const double my = from[1] + (candidate[1] - from[1]) * mid;
                    if (const auto s = surface_here(mx, my)) {
                        lo = mid;
                        surface = s;
                    } else {
                        hi = mid;
                    }
                }
                kept[0] = from[0] + (candidate[0] - from[0]) * lo;
                kept[1] = from[1] + (candidate[1] - from[1]) * lo;
            }
        }
    }
    kept[2] = std::min(candidate[2], swim_z);
    if (max_depth_cm > 0.0) kept[2] = std::max(kept[2], swim_z - max_depth_cm);
    if (ground && *ground) {
        if (const auto floor = (*ground)(kept[0], kept[1])) {
            double lowest = *floor + body_cm;
            // Shallower water than the fish's body: it lies at the surface, which the ground rule put over the floor.
            if (surface && *surface > *floor) lowest = std::min(lowest, *surface);
            kept[2] = std::max(kept[2], lowest);
        }
    }
    return kept;
}

}  // namespace aoc::world::fishing
