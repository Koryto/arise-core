// ============================================================================
//  world/gathering/materialization_spatial_index.h
//
//  Uniform 2D spatial grid over active connected player positions for O(1)
//  proximity queries during rare gatherable dematerialization.
//
//  In `GatherableSpawnApplier::update_materialization()`, Pass 1 checks every
//  currently materialized rare gatherable (`M`) to see whether any connected
//  player (`N`) is still within `close_radius_cm`. A nested `O(M * N)` scan
//  grows quadratically as player count rises (`M` scales with `N`).
//
//  `PlayerProximityGrid` hashes active players into cells sized to
//  `close_radius_cm` once per tick so each materialized node inspects only
//  its 3x3 cell neighborhood (`O(N + M)` total). For very small player counts
//  (<= `kLinearThreshold`), queries scan the contiguous vector directly with
//  zero hash overhead.
//
//  LAYER: world / gathering
// ============================================================================
#pragma once

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace aoc { namespace world {

/// 2D spatial proximity index over active player coordinates.
class PlayerProximityGrid {
public:
    /// Below or at this player count, a flat linear scan beats hashing.
    static constexpr size_t kLinearThreshold = 8;

    /// Rebuilds the index from `players` using cells of width `cell_size_cm`.
    /// Callers may reuse one `PlayerProximityGrid` instance across ticks to
    /// amortize bucket and vector capacity.
    void rebuild(const std::vector<std::array<double, 2>>& players, double cell_size_cm);

    /// Returns true if any indexed player lies within `radius_cm` (2D Euclidean
    /// distance, inclusive) of `(x_cm, y_cm)`.
    /// Note: callers querying with `radius_cm <= cell_size_cm` inspect at most
    /// a 3x3 cell neighborhood; larger radii span the exact required cells.
    bool any_within(double x_cm, double y_cm, double radius_cm) const noexcept;

    /// Clears all stored players and grid buckets.
    void clear() noexcept;

    bool empty() const noexcept { return players_.empty(); }
    size_t size() const noexcept { return players_.size(); }

private:
    static uint64_t pack_cell(int32_t cx, int32_t cy) noexcept {
        return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) |
               static_cast<uint32_t>(cy);
    }

    double cell_size_cm_ = 1.0;
    std::vector<std::array<double, 2>> players_;
    std::unordered_map<uint64_t, std::vector<uint32_t>> cells_;
};

}}  // namespace aoc::world
