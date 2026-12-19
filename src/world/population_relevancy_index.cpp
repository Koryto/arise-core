// ============================================================================
//  world/population_relevancy_index.cpp
//
//  See population_relevancy_index.h.
// ============================================================================
#include "world/population_relevancy_index.h"

namespace aoc { namespace world {

void PopulationRelevancyIndex::rebuild(double cell_cm, const std::vector<Entry>& entries) {
    by_actor_.clear();
    cells_.clear();
    cell_cm_ = cell_cm > 0.0 ? cell_cm : 1000.0;
    invalidated_ = false;
    if (entries.empty()) return;

    by_actor_.reserve(entries.size());
    const double inv_cell = 1.0 / cell_cm_;
    for (const auto& entry : entries) {
        by_actor_.emplace(entry.actor, entry.payload);
        const auto cx = static_cast<int64_t>(std::floor(entry.x_cm * inv_cell));
        const auto cy = static_cast<int64_t>(std::floor(entry.y_cm * inv_cell));
        cells_[pack_cell(cx, cy)].push_back(entry);
    }
}

void PopulationRelevancyIndex::insert(const Entry& entry) {
    if (!valid()) return;
    by_actor_[entry.actor] = entry.payload;
    const double inv_cell = 1.0 / cell_cm_;
    const auto cx = static_cast<int64_t>(std::floor(entry.x_cm * inv_cell));
    const auto cy = static_cast<int64_t>(std::floor(entry.y_cm * inv_cell));
    cells_[pack_cell(cx, cy)].push_back(entry);
}

void PopulationRelevancyIndex::remove(uint64_t actor, double x_cm, double y_cm) {
    if (!valid()) return;
    by_actor_.erase(actor);
    const double inv_cell = 1.0 / cell_cm_;
    const auto cx = static_cast<int64_t>(std::floor(x_cm * inv_cell));
    const auto cy = static_cast<int64_t>(std::floor(y_cm * inv_cell));
    const auto it = cells_.find(pack_cell(cx, cy));
    if (it == cells_.end()) return;
    auto& list = it->second;
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].actor == actor) {
            list[i] = list.back();
            list.pop_back();
            break;
        }
    }
}

void PopulationRelevancyIndex::clear() noexcept {
    by_actor_.clear();
    cells_.clear();
    cell_cm_ = 0.0;
    invalidated_ = false;
}

const void* PopulationRelevancyIndex::find(uint64_t actor) const noexcept {
    const auto it = by_actor_.find(actor);
    return it == by_actor_.end() ? nullptr : it->second;
}

}}  // namespace aoc::world
