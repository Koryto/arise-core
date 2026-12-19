// ============================================================================
//  world/gathering/active_gatherable_views.h
//
//  Per-connection side index tracking the tiny subset of `gatherable_views`
//  that currently require work in `GatherableActors::serve()` Passes 1 and 1b:
//    - `non_dormant`: views either mid-delivery (`!dormant && !opened`) or
//      open and awaiting their Dormancy close (`!dormant && opened`).
//    - `shown_gathered`: views previously shown as gathered (`h27=1`) that
//      need a respawn catch-up delta once their node respawns in range.
//
//  Most gatherable views in a player's neighborhood are dormant and not shown
//  gathered. Maintaining these two small sets eliminates two full `std::map`
//  scans of `cs.gatherable_views` per player per gathering tick (mirroring
//  `ActiveFoliageViews` for painted foliage).
//
//  LAYER: world / gathering
// ============================================================================
#pragma once

#include <cstdint>
#include <unordered_set>

namespace aoc { namespace world {

/// Compact per-connection index of non-dormant and shown-gathered gatherable views.
class ActiveGatherableViews {
public:
    /// Synchronizes `actor_id`'s membership in both index sets to match the
    /// view's current `dormant` and `shown_gathered` flags.
    void sync(uint64_t actor_id, bool dormant, bool shown_gathered);

    /// Removes `actor_id` from both index sets (when its view is erased).
    void erase(uint64_t actor_id) noexcept;

    /// Clears both index sets (on connection reset).
    void clear() noexcept;

    /// Views with `!dormant` (candidate work for Pass 1).
    const std::unordered_set<uint64_t>& non_dormant() const noexcept { return non_dormant_; }

    /// Views with `shown_gathered == true` (candidate work for Pass 1b).
    const std::unordered_set<uint64_t>& shown_gathered() const noexcept { return shown_gathered_; }

    bool has_non_dormant() const noexcept { return !non_dormant_.empty(); }
    bool has_shown_gathered() const noexcept { return !shown_gathered_.empty(); }

private:
    std::unordered_set<uint64_t> non_dormant_;
    std::unordered_set<uint64_t> shown_gathered_;
};

}}  // namespace aoc::world
