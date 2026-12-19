// ============================================================================
//  world/gathering/materialization_spatial_index.cpp
//
//  See materialization_spatial_index.h.
// ============================================================================
#include "world/gathering/materialization_spatial_index.h"

#include <cmath>

namespace aoc { namespace world {

void PlayerProximityGrid::rebuild(const std::vector<std::array<double, 2>>& players,
                                  double cell_size_cm) {
    players_ = players;
    cells_.clear();
    cell_size_cm_ = cell_size_cm > 0.0 ? cell_size_cm : 1.0;
    if (players_.size() <= kLinearThreshold) return;

    const double inv_cell = 1.0 / cell_size_cm_;
    cells_.reserve(players_.size() * 2);
    for (uint32_t i = 0; i < static_cast<uint32_t>(players_.size()); ++i) {
        const auto cx = static_cast<int32_t>(std::floor(players_[i][0] * inv_cell));
        const auto cy = static_cast<int32_t>(std::floor(players_[i][1] * inv_cell));
        cells_[pack_cell(cx, cy)].push_back(i);
    }
}

bool PlayerProximityGrid::any_within(double x_cm, double y_cm, double radius_cm) const noexcept {
    if (players_.empty() || radius_cm < 0.0) return false;
    const double r2 = radius_cm * radius_cm;

    if (players_.size() <= kLinearThreshold) {
        for (const auto& p : players_) {
            const double dx = p[0] - x_cm;
            const double dy = p[1] - y_cm;
            if (dx * dx + dy * dy <= r2) return true;
        }
        return false;
    }

    const double inv_cell = 1.0 / cell_size_cm_;
    const auto cx0 = static_cast<int32_t>(std::floor((x_cm - radius_cm) * inv_cell));
    const auto cx1 = static_cast<int32_t>(std::floor((x_cm + radius_cm) * inv_cell));
    const auto cy0 = static_cast<int32_t>(std::floor((y_cm - radius_cm) * inv_cell));
    const auto cy1 = static_cast<int32_t>(std::floor((y_cm + radius_cm) * inv_cell));
    for (int32_t cx = cx0; cx <= cx1; ++cx) {
        for (int32_t cy = cy0; cy <= cy1; ++cy) {
            const auto it = cells_.find(pack_cell(cx, cy));
            if (it == cells_.end()) continue;
            for (const uint32_t idx : it->second) {
                const auto& p = players_[idx];
                const double dx = p[0] - x_cm;
                const double dy = p[1] - y_cm;
                if (dx * dx + dy * dy <= r2) return true;
            }
        }
    }
    return false;
}

void PlayerProximityGrid::clear() noexcept {
    players_.clear();
    cells_.clear();
}

}}  // namespace aoc::world
