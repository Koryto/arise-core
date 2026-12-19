#pragma once
// Sparse runtime indices for world foliage ticks (src/net/game_server/foliage_cells.inl):
//   - FoliageRegrowthIndex tracks only the foliage cell actor IDs that currently hold
//     at least one timed/regrowing FoliageComponentState, replacing the 3,886-cell /
//     44,172-component full scan on every 100 ms population tick and season flip.
//   - ActiveFoliageViews tracks only the non-dormant foliage views on a connection
//     (in-flight fragment delivery or awaiting its next-tick Dormancy close), replacing
//     the linear scan over all accumulated dormant views in Pass 1.

#include <cstddef>
#include <cstdint>
#include <set>
#include <vector>

namespace aoc::world {

class FoliageComponentState;

/// Tracks foliage cell actor IDs whose components currently hold at least one
/// active regrowth timer (`FoliageComponentState::timed() == true`).
///
/// Iteration order is ascending actor ID to preserve deterministic tick order
/// identical to walking `std::map<uint64_t, FoliageCellActor>`.
class FoliageRegrowthIndex final {
public:
    /// Marks `actor_id` as having at least one pending regrowth timer.
    void track(uint64_t actor_id);

    /// Stops tracking `actor_id` (e.g., when a retired settlement cell is reaped).
    void untrack(uint64_t actor_id);

    /// Returns whether `actor_id` is currently tracked.
    bool contains(uint64_t actor_id) const;

    bool empty() const { return tracked_actors_.empty(); }
    size_t size() const { return tracked_actors_.size(); }
    void clear() { tracked_actors_.clear(); }

    /// Returns true if any component in `states` currently carries a pending regrowth deadline.
    static bool any_timed(const std::vector<FoliageComponentState>& states);

    /// Visits every tracked actor ID in ascending order without removing entries
    /// (used for season/day-night timer rescaling).
    template <class Fn>
    void for_each_tracked(Fn&& fn) const {
        for (const uint64_t actor_id : tracked_actors_) {
            fn(actor_id);
        }
    }

    /// Visits every tracked actor ID in ascending order; removes any entry for
    /// which `keep_tracking(actor_id)` returns false (cell gone or no timed
    /// components remaining).
    template <class KeepFn>
    void sweep(KeepFn&& keep_tracking) {
        for (auto it = tracked_actors_.begin(); it != tracked_actors_.end();) {
            if (keep_tracking(*it)) {
                ++it;
            } else {
                it = tracked_actors_.erase(it);
            }
        }
    }

private:
    std::set<uint64_t> tracked_actors_;
};

/// Per-connection index of non-dormant foliage views (either delivering open
/// fragments or waiting for their scheduled Dormancy close).
///
/// Because foliage cell views are never relevancy-closed, `ClientState::foliage_views`
/// grows monotonically across a session. Keeping the tiny active subset separate
/// makes Pass 1 of `tick_foliage_cells` O(active) instead of O(total visited cells).
class ActiveFoliageViews final {
public:
    /// Marks `actor_id` as non-dormant (needs Pass 1 delivery or Dormancy close).
    void activate(uint64_t actor_id);

    /// Marks `actor_id` as dormant or removed (no longer visited by Pass 1).
    void deactivate(uint64_t actor_id);

    bool contains(uint64_t actor_id) const;
    bool empty() const { return active_actors_.empty(); }
    size_t size() const { return active_actors_.size(); }
    void clear() { active_actors_.clear(); }

    /// Visits every active actor ID in ascending order; removes any entry for
    /// which `keep_active(actor_id)` returns false.
    template <class KeepFn>
    void sweep(KeepFn&& keep_active) {
        for (auto it = active_actors_.begin(); it != active_actors_.end();) {
            if (keep_active(*it)) {
                ++it;
            } else {
                it = active_actors_.erase(it);
            }
        }
    }

private:
    std::set<uint64_t> active_actors_;
};

}  // namespace aoc::world
