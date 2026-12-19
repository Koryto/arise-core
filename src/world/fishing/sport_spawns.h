#pragma once
// Sport fishing population-area spawning, partition spreading and refill relocation
// (CacheDB t361/t234/t228/t230, CL439850). Where a hooked fish may swim: world/fishing/sport_water.h.
//
// Pure & header-only: no GameServer, no I/O. Tested directly by
// test_sport_fishing_spawns without a live server or database.
#include "world/fishing/sport_catalog.h"
#include "world/fishing/sport_rules.h"
#include "world/fishing/sport_settings.h"
#include "world/fishing/sport_state.h"
#include "world/water_volumes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <tuple>
#include <utility>
#include <vector>

namespace aoc::world::fishing {

/// Bounding-box origin of a population area (min(center - extent) across circles).
/// Verified to 0.01 cm against all 9 retail TUR_West radar points:
/// (bbox_min + 0.5 * PartitionLength) mod PartitionLength == (3323.26, 1088.15).
inline std::array<double, 2> sport_area_bbox_min(const SportPopulationArea& area) {
    double min_x = std::numeric_limits<double>::infinity();
    double min_y = std::numeric_limits<double>::infinity();
    for (const auto& c : area.circles) {
        min_x = std::min(min_x, c.center[0] - c.extent_cm);
        min_y = std::min(min_y, c.center[1] - c.extent_cm);
    }
    if (!std::isfinite(min_x)) min_x = 0.0;
    if (!std::isfinite(min_y)) min_y = 0.0;
    return {min_x, min_y};
}

inline std::pair<int64_t, int64_t> sport_partition_cell(double x, double y, const std::array<double, 2>& bbox_min,
                                                        double partition_length_cm) {
    const int64_t ix = static_cast<int64_t>(std::floor((x - bbox_min[0]) / partition_length_cm));
    const int64_t iy = static_cast<int64_t>(std::floor((y - bbox_min[1]) / partition_length_cm));
    return {ix, iy};
}

inline std::array<double, 2> sport_partition_center(int64_t ix, int64_t iy, const std::array<double, 2>& bbox_min,
                                                    double partition_length_cm) {
    return {bbox_min[0] + (static_cast<double>(ix) + 0.5) * partition_length_cm,
            bbox_min[1] + (static_cast<double>(iy) + 0.5) * partition_length_cm};
}

/// Validates that `(x, y)` lies on the expected water surface (`Sea` for Salt, `Swim` for Fresh).
/// When `water_volumes` is null or empty (e.g. unit tests without water data), accepts and keeps `ref_z`.
inline bool sport_water_point_valid(const WaterVolumes* water_volumes, SportWater water, double x, double y,
                                    double ref_z, double& out_z) {
    out_z = ref_z;
    if (!water_volumes || water_volumes->empty()) return true;
    const WaterWindow window{500.0, 500.0};
    const auto hit = water_volumes->surface_at(x, y, ref_z, window);
    if (!hit || !hit->box) return false;
    const auto expected = water == SportWater::Fresh ? WaterBox::Kind::Swim : WaterBox::Kind::Sea;
    if (hit->box->kind != expected) return false;
    // Retail saltwater grounds sit at circle Z (3900, 100 cm above sea 3800); freshwater grounds sit at lake surface Z.
    if (water == SportWater::Fresh) out_z = hit->surface_z;
    return true;
}

/// Spawns one ground inside `area` respecting circle weights, per-circle MaxNumSpawns (<= 0 unlimited),
/// PartitionLength cell centering and non-overlap when `prevent_overlap` is true, minimum 2D separation,
/// and WaterVolumes containment so schools spread cleanly across valid water.
inline std::optional<SportGround> sport_spawn_in_area(const SportPopulationArea& area, size_t area_index,
                                                      const std::vector<SportGround>& existing, double now,
                                                      const WaterVolumes* water_volumes, double min_separation_cm,
                                                      std::mt19937_64& rng, uint64_t& serial) {
    if (area.circles.empty()) return std::nullopt;
    std::vector<int> circle_counts(area.circles.size(), 0);
    for (const auto& g : existing) {
        if (g.expired(now) || g.area_index != area_index) continue;
        if (g.circle_index < circle_counts.size()) ++circle_counts[g.circle_index];
    }

    // Collect eligible circles (weight > 0 and under per-circle MaxNumSpawns cap).
    std::vector<size_t> eligible;
    std::vector<double> weights;
    for (size_t i = 0; i < area.circles.size(); ++i) {
        const auto& c = area.circles[i];
        if (c.weight <= 0) continue;
        if (c.max_spawns > 0 && circle_counts[i] >= c.max_spawns) continue;
        eligible.push_back(i);
        // Favor less-populated circles proportionally when spreading multiple spawns across unlimited circles,
        // preserving circle weights while preventing clustering in a single circle.
        weights.push_back(static_cast<double>(c.weight) / static_cast<double>(1 + circle_counts[i]));
    }
    if (eligible.empty()) return std::nullopt;

    const auto bbox_min = sport_area_bbox_min(area);
    const bool use_grid = area.prevent_overlap && area.partition_length_cm > 0.0;
    const double pl = area.partition_length_cm;
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    constexpr double kTwoPi = 6.28318530717958647692;

    const auto conflicts = [&](double x, double y, bool has_cell, int64_t cx, int64_t cy, double sep_cm) {
        for (const auto& g : existing) {
            if (g.expired(now)) continue;
            if (use_grid && has_cell && g.area_index == area_index && g.has_cell && g.cell_x == cx && g.cell_y == cy)
                return true;
            if (sep_cm > 0.0 && g.definition.water == area.water &&
                sport_distance_2d(g.definition.center, {x, y, 0.0}) < sep_cm)
                return true;
        }
        return false;
    };

    const auto make_ground = [&](size_t ci, double x, double y, double z, bool has_cell, int64_t cx, int64_t cy) {
        SportGround g;
        g.definition.center = {x, y, z};
        g.definition.water = area.water;
        g.definition.set = area.name;
        g.definition.observed = false;
        g.area_index = area_index;
        g.circle_index = ci;
        g.cell_x = cx;
        g.cell_y = cy;
        g.has_cell = has_cell;
        g.area_respawn_s = area.respawn_s;
        const uint64_t salt = (++serial * 0x9E3779B97F4A7C15ULL) ^
                              (static_cast<uint64_t>(std::llround(x)) << 20) ^
                              static_cast<uint64_t>(std::llround(y));
        g.tracking_guid = sport_ground_guid("", salt);
        return g;
    };

    // Two passes: preferred separation first, then relaxed to partition cell / non-overlap if tight.
    const std::array<double, 2> separations{min_separation_cm, use_grid ? pl : 0.0};
    for (const double sep_cm : separations) {
        for (int attempt = 0; attempt < 64; ++attempt) {
            const size_t pick = sport_pick_weighted(weights, uni(rng));
            const size_t ci = eligible[pick];
            const auto& circle = area.circles[ci];
            const double radius = circle.extent_cm * std::sqrt(uni(rng));
            const double angle = kTwoPi * uni(rng);
            double x = circle.center[0] + radius * std::cos(angle);
            double y = circle.center[1] + radius * std::sin(angle);
            int64_t cx = 0, cy = 0;
            bool has_cell = false;
            if (use_grid) {
                std::tie(cx, cy) = sport_partition_cell(x, y, bbox_min, pl);
                const auto centered = sport_partition_center(cx, cy, bbox_min, pl);
                x = centered[0];
                y = centered[1];
                has_cell = true;
                // Keep snapped cell center within the circle (or within one cell diagonal of edge).
                if (sport_distance_2d(circle.center, {x, y, 0.0}) > circle.extent_cm + pl * 0.75) continue;
            }
            if (conflicts(x, y, has_cell, cx, cy, sep_cm)) continue;
            double z = circle.center[2];
            if (!sport_water_point_valid(water_volumes, area.water, x, y, circle.center[2], z)) continue;
            return make_ground(ci, x, y, z, has_cell, cx, cy);
        }
    }

    // Fallback: try verified circle centers directly so tight lakes never fail to spawn.
    for (const size_t ci : eligible) {
        const auto& circle = area.circles[ci];
        double x = circle.center[0], y = circle.center[1];
        int64_t cx = 0, cy = 0;
        bool has_cell = false;
        if (use_grid) {
            std::tie(cx, cy) = sport_partition_cell(x, y, bbox_min, pl);
            const auto centered = sport_partition_center(cx, cy, bbox_min, pl);
            x = centered[0];
            y = centered[1];
            has_cell = true;
        }
        if (conflicts(x, y, has_cell, cx, cy, use_grid ? pl : 0.0)) continue;
        double z = circle.center[2];
        if (!sport_water_point_valid(water_volumes, area.water, x, y, circle.center[2], z)) continue;
        return make_ground(ci, x, y, z, has_cell, cx, cy);
    }
    return std::nullopt;
}

/// Preferred minimum separation between grounds of the same water type so capsules do not stack.
inline double sport_min_separation_cm(const SportPopulationArea& area, const SportFishingSettings& settings) {
    const double radius = settings.radius_for(area.water);
    if (area.prevent_overlap && area.partition_length_cm > 0.0)
        return std::max(area.partition_length_cm * 2.0, radius * 1.5);
    return area.partition_length_cm > 0.0 ? area.partition_length_cm : radius;
}

/// Builds the initial set of fishing grounds from CacheDB population areas (when `inferred_grounds` is on
/// and `catalog.areas()` is present) or falls back to the 9 observed TUR_West radar grounds.
inline std::vector<SportGround> sport_build_initial_grounds(const SportFishingCatalog& catalog,
                                                            const SportFishingSettings& settings,
                                                            const WaterVolumes* water_volumes,
                                                            std::mt19937_64& rng, uint64_t& serial) {
    std::vector<SportGround> built;
    if (settings.inferred_grounds && !catalog.areas().empty()) {
        for (size_t ai = 0; ai < catalog.areas().size(); ++ai) {
            const auto& area = catalog.areas()[ai];
            if (area.water == SportWater::Salt ? !settings.saltwater : !settings.freshwater) continue;
            const int low = std::max(0, area.min_spawns);
            const int high = std::max(low, area.max_spawns);
            const int target = high > low ? std::uniform_int_distribution<int>(low, high)(rng) : low;
            const double sep = sport_min_separation_cm(area, settings);
            for (int n = 0; n < target; ++n) {
                auto spawned = sport_spawn_in_area(area, ai, built, 0.0, water_volumes, sep, rng, serial);
                if (!spawned) break;
                built.push_back(std::move(*spawned));
            }
        }
        return built;
    }
    size_t index = 0;
    for (const auto& definition : catalog.grounds()) {
        ++index;
        if (definition.water == SportWater::Salt ? !settings.saltwater : !settings.freshwater) continue;
        if (!definition.observed && !settings.inferred_grounds) continue;
        SportGround ground;
        ground.definition = definition;
        ground.area_respawn_s = definition.water == SportWater::Fresh ? 150.0 : 300.0;
        const auto salt = (static_cast<uint64_t>(index) << 48) ^ static_cast<uint64_t>(std::llround(definition.center[0])) ^
                          (static_cast<uint64_t>(std::llround(definition.center[1])) << 20);
        ground.tracking_guid = sport_ground_guid(definition.tracking_guid, salt);
        built.push_back(std::move(ground));
    }
    return built;
}

}  // namespace aoc::world::fishing
