#pragma once
// Where a creature itself stood on its way out of a fight, so the walk back
// -- the leash walk to where the fight began, or the walk home to its
// placement -- retraces them instead of cutting a straight line through
// whatever its chase went round (docs/creature-ai.md, "The way back").
//
// Every footstep is a place the creature stood after the grounded chase put
// it there (world/npc_ground_chase.h), so the way back along them is
// grounded too: its height changes only between heights it already stood
// at. A path that crosses itself is cut back to the crossing (loop erasure),
// so a creature that circled a player walks back once, not round the circle
// again; and the oldest steps go first past `limit`.
//
// Header-only, no server: `test_npc_footsteps` records synthetic walks.
#include "world/npc_walk.h"

#include <cmath>
#include <cstddef>
#include <deque>
#include <vector>

namespace aoc::world {

/// config/creature-ai.json, "leash_walk".
struct FootstepRule {
    double spacing_cm = 100;
    std::size_t limit = 256;
};

class NpcFootsteps {
public:
    /// Where the creature stands after one step of a chase, a lunge or a
    /// step back. Kept when it is at least `spacing_cm` from the last one;
    /// within `spacing_cm` of an older one, everything after that one goes.
    void record(double x_cm, double y_cm, double z_cm, const FootstepRule& rule) {
        if (!std::isfinite(x_cm) || !std::isfinite(y_cm) || !std::isfinite(z_cm)) return;
        // Back beside an older step than the newest -- it turned round, or
        // came round a loop -- everything after that one goes. Oldest first,
        // so the loop cut away is the longest.
        for (std::size_t i = 0; i + 1 < steps_.size(); ++i) {
            if (flat(steps_[i], x_cm, y_cm) < rule.spacing_cm) {
                steps_.erase(steps_.begin() + static_cast<std::ptrdiff_t>(i) + 1, steps_.end());
                return;
            }
        }
        if (!steps_.empty() && flat(steps_.back(), x_cm, y_cm) < rule.spacing_cm) return;
        steps_.push_back({x_cm, y_cm, z_cm});
        while (steps_.size() > rule.limit && !steps_.empty()) steps_.pop_front();
    }

    /// The way back to `to`: the newest footstep first, then each older one,
    /// then `to` itself. Footsteps it already stands within `skip_within_cm`
    /// of, from (`from_x`, `from_y`), are left out at the start, so it does
    /// not turn back for a step it is standing on.
    std::vector<WalkPoint> way_back(WalkPoint to, double from_x, double from_y, double skip_within_cm = 0) const {
        std::vector<WalkPoint> out;
        out.reserve(steps_.size() + 1);
        bool leaving = true;
        for (auto it = steps_.rbegin(); it != steps_.rend(); ++it) {
            if (leaving && flat(*it, from_x, from_y) < skip_within_cm) continue;
            leaving = false;
            out.push_back(*it);
        }
        out.push_back(to);
        return out;
    }

    /// `way_back` with nothing skipped.
    std::vector<WalkPoint> way_back(WalkPoint to) const { return way_back(to, 0, 0, 0); }

    void clear() { steps_.clear(); }
    std::size_t size() const { return steps_.size(); }
    bool empty() const { return steps_.empty(); }

private:
    static double flat(const WalkPoint& p, double x_cm, double y_cm) { return std::hypot(p.x - x_cm, p.y - y_cm); }
    std::deque<WalkPoint> steps_;
};

}  // namespace aoc::world
