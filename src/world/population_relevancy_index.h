// ============================================================================
//  world/population_relevancy_index.h
//
//  Cache-friendly O(1) lookup + 2D spatial grid index for world population
//  relevancy candidate collection (`GameServer::population_open_candidates`).
//
//  On a full world (~57,000+ population actors), storing actors only in an
//  ordered `std::map` forces:
//    1. O(log N) red-black tree traversals for every open view and drifted
//       creature lookup during each player's relevancy pass.
//    2. Pointer chases from grid buckets into scattered `std::map` nodes just
//       to read static placement `(x_cm, y_cm)` during radius checks.
//
//  `PopulationRelevancyIndex` keeps:
//    - A flat `std::unordered_map<uint64_t, const void*>` for O(1) actor ->
//      entry lookup.
//    - Spatial cell buckets storing cache-local `(actor, x_cm, y_cm, payload)`
//      entries directly by value so the 3x3 cell walk checks squared 2D
//      distance without dereferencing scattered map nodes.
//
//  LAYER: world / population
// ============================================================================
#pragma once

#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace aoc { namespace world {

/// Spatial + hash index over static population actor placements.
class PopulationRelevancyIndex {
public:
    /// Cache-local entry stored directly inside spatial grid buckets.
    struct Entry {
        uint64_t actor = 0;
        double x_cm = 0.0;
        double y_cm = 0.0;
        const void* payload = nullptr;
    };

    /// Rebuilds both the O(1) actor lookup map and the spatial grid from
    /// `entries` using square cells of width `cell_cm`.
    void rebuild(double cell_cm, const std::vector<Entry>& entries);

    /// Incrementally adds one entry when the index is valid (`cell_cm_ > 0`).
    void insert(const Entry& entry);

    /// Incrementally removes one entry when the index is valid (`cell_cm_ > 0`).
    void remove(uint64_t actor, double x_cm, double y_cm);

    /// Marks the index stale so the next `matches()` check triggers a rebuild.
    void invalidate() noexcept { invalidated_ = true; }

    /// Clears all entries and resets cell metadata.
    void clear() noexcept;

    /// O(1) lookup of an actor's opaque payload pointer, or nullptr if absent.
    const void* find(uint64_t actor) const noexcept;

    /// Appends payloads of entries within `radius_cm` (2D Euclidean, inclusive)
    /// of `(x_cm, y_cm)` for which `accept(entry.actor)` returns true.
    template <typename Predicate>
    void collect_within(double x_cm, double y_cm, double radius_cm,
                        std::vector<const void*>& out, Predicate&& accept) const {
        if (by_actor_.empty() || radius_cm < 0.0) return;
        const double inv_cell = 1.0 / cell_cm_;
        const auto cx0 = static_cast<int64_t>(std::floor((x_cm - radius_cm) * inv_cell));
        const auto cx1 = static_cast<int64_t>(std::floor((x_cm + radius_cm) * inv_cell));
        const auto cy0 = static_cast<int64_t>(std::floor((y_cm - radius_cm) * inv_cell));
        const auto cy1 = static_cast<int64_t>(std::floor((y_cm + radius_cm) * inv_cell));
        const double r2 = radius_cm * radius_cm;
        for (int64_t cx = cx0; cx <= cx1; ++cx) {
            for (int64_t cy = cy0; cy <= cy1; ++cy) {
                const auto it = cells_.find(pack_cell(cx, cy));
                if (it == cells_.end()) continue;
                for (const auto& entry : it->second) {
                    const double dx = entry.x_cm - x_cm;
                    const double dy = entry.y_cm - y_cm;
                    if (dx * dx + dy * dy > r2) continue;
                    if (!accept(entry.actor)) continue;
                    out.push_back(entry.payload);
                }
            }
        }
    }

    size_t size() const noexcept { return by_actor_.size(); }
    double cell_cm() const noexcept { return cell_cm_; }
    bool valid() const noexcept { return !invalidated_ && cell_cm_ > 0.0; }
    bool matches(size_t actor_count, double desired_cell_cm) const noexcept {
        return !invalidated_ && by_actor_.size() == actor_count && cell_cm_ == desired_cell_cm;
    }

private:
    static uint64_t pack_cell(int64_t cx, int64_t cy) noexcept {
        return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) |
               static_cast<uint32_t>(cy);
    }

    double cell_cm_ = 0.0;
    bool invalidated_ = false;
    std::unordered_map<uint64_t, const void*> by_actor_;
    std::unordered_map<uint64_t, std::vector<Entry>> cells_;
};

}}  // namespace aoc::world
