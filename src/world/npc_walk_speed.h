#pragma once
// Cached `MoveSpeedMult` clamp bounds and fast-path walk speed evaluator for NPC walkers.
//
// `GameServer::fight_walk_scale` runs at 62.5 Hz for every active walker. Previously every
// call looked up `"MoveSpeedMult"` in `StatDesignData` and parsed `value_min`/`value_max`
// via `literal_bound` (`std::strtof`), plus scanned `status.effects` even when empty.
// `NpcWalkSpeedEvaluator` caches the static bounds per `StatDesignData*` and exposes an
// O(1) evaluation path when no status effects are active on the creature.

#include "world/move_speed_mult.h"

#include <optional>
#include <utility>

namespace aoc::stats {
class StatDesignData;
}

namespace aoc::world {

/// Caches `MoveSpeedMult` min/max clamp bounds from `StatDesignData` and evaluates
/// combined run-speed scale cleanly with an O(1) empty-effects fast path.
class NpcWalkSpeedEvaluator final {
public:
    using Bounds = std::pair<std::optional<float>, std::optional<float>>;

    /// Returns cached `(value_min, value_max)` bounds for `"MoveSpeedMult"`, re-reading
    /// from `design` only when the `StatDesignData*` pointer changes.
    Bounds bounds(const aoc::stats::StatDesignData* design);

    /// Evaluates `move_speed_mult_scale(own_base, delta, low, high)` using cached bounds.
    float move_speed_scale(const aoc::stats::StatDesignData* design, float own_base, float delta);

    /// O(1) fast path when the creature carries no status effects (`crowd_control_scale = 1.0f`,
    /// `move_speed_delta = 0.0f`): clamps `own_base` against cached `MoveSpeedMult` bounds.
    float evaluate_without_effects(const aoc::stats::StatDesignData* design, float own_base);

    /// Clears the cached `StatDesignData*` binding (e.g. for tests or design reload).
    void invalidate() noexcept;

    /// Number of times bounds were parsed from `StatDesignData` (for diagnostics/tests).
    size_t resolutions() const noexcept { return resolutions_; }

private:
    const aoc::stats::StatDesignData* cached_design_ = nullptr;
    bool resolved_ = false;
    Bounds cached_bounds_{std::nullopt, std::nullopt};
    size_t resolutions_ = 0;
};

}  // namespace aoc::world
