#pragma once
// A walk to a goal along the navmesh (world/nav_mesh.h), for whoever walks:
// a creature's chase, its leash walk and its walk home (npc_navmesh.inl).
//
// Three answers, and each walker keeps its old way for the first:
//
//   Off     no navmesh here: no file, either end outside the area it was
//           built for, or the walker stands where no floor is near (in a
//           rock, on a roof the mesh left out). It walks as it did before
//           the navmesh -- straight, or along footsteps.
//   Walk    a way to the goal: walk its corners.
//   NoWay   the goal is inside the area but nothing walkable reaches it --
//           a player on a roof, on a rock, behind a closed wall. The corners
//           (maybe none) end as near it as the walker can get. A chase that
//           keeps getting this is unreachable: the evade clock gives it up
//           and the leash walks it home (retail's `AoCSTC_NavAbuseCheck`,
//           `leash.nav_abuse_leashes`).
//
// Points are feet: the floor a body stands on, not its capsule's middle
// (callers take their own standing height off and put it back on).
//
// Pure apart from the NavMesh it is handed: `test_nav_course` walks one
// built in the test, with no server.
#include "world/nav_mesh.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace aoc::world {

enum class NavWay { Off, Walk, NoWay };

inline const char* nav_way_name(NavWay way) {
    switch (way) {
        case NavWay::Off: return "off";
        case NavWay::Walk: return "walk";
        case NavWay::NoWay: return "no way";
    }
    return "?";
}

struct NavPlan {
    NavWay way = NavWay::Off;
    std::vector<NavMesh::Point> corners;   // the first where the walker stands
};

// A route that ends this near the goal (flat) and within retail's climb height
// (`AgentMaxStepHeight = 100 cm`, docs/navmesh.md "Retail's settings") of the
// goal's floor reaches it. Higher than that without a connected walkable
// polygon (a fence, pillar, statue or steep rock ledge) is NoWay.
inline constexpr double kNavArriveCm = 150.0;
inline constexpr double kNavRiseCm = 100.0;
// How far off its floor a goal may lie and still be taken to stand on it: any
// floor `NavMesh::floor` finds (4 m up or down) -- a walker's own home or patrol
// point, a pet's quarry. A chase at a player's grounded floor passes
// `kNavRiseCm` instead (the perch rule, docs/navmesh.md "Creatures").
inline constexpr double kNavSnapAnyCm = std::numeric_limits<double>::infinity();

inline double nav_flat(const NavMesh::Point& a, const NavMesh::Point& b) { return std::hypot(a.x - b.x, a.y - b.y); }

/// The way from `from` to `goal` (both feet), as the top of this file says. The goal stands on the floor under it
/// within `goal_snap_cm` of its z, else on its own z.
inline NavPlan plan_nav_way(const NavMesh& nav, const NavMesh::Point& from, const NavMesh::Point& goal,
                            NavMesh::Agent agent = NavMesh::Agent::Default, double goal_snap_cm = kNavSnapAnyCm) {
    NavPlan plan;
    if (!nav.path_ready(from, goal)) return plan;
    if (nav.empty() || !nav.covers(from.x, from.y, agent) || !nav.covers(goal.x, goal.y, agent)) return plan;
    if (!nav.near_mesh(from, agent)) return plan;
    auto path = nav.path(from, goal, agent);
    plan.way = NavWay::NoWay;
    if (!path || path->empty()) return plan;
    // The floor the goal stands on: its own height when the mesh has none
    // near it (high on a roof the mesh left out), or -- a chase at a player
    // perched on a fence, pillar or rock with no navmesh on top -- none within
    // `goal_snap_cm`, so the ground below is no way to them.
    const auto mesh_floor = nav.floor(goal.x, goal.y, goal.z, agent);
    const double goal_floor = (mesh_floor && std::abs(*mesh_floor - goal.z) <= goal_snap_cm) ? *mesh_floor : goal.z;
    const auto& end = path->back();
    if (nav_flat(end, goal) <= kNavArriveCm && std::abs(end.z - goal_floor) <= kNavRiseCm) plan.way = NavWay::Walk;
    plan.corners = std::move(*path);
    return plan;
}

/// Which of the floors over a point (`NavMesh::floors`, lowest first) a body
/// put there stands on: the one nearest `near_z` (its feet, when the caller
/// knows a height to go by) if one is within `kPickNearCm` of it, else the
/// highest -- what a map looking down on the point shows. Nothing with no
/// floors.
inline constexpr double kPickNearCm = 400.0;
inline std::optional<double> pick_floor(const std::vector<double>& floors, std::optional<double> near_z) {
    if (floors.empty()) return std::nullopt;
    if (near_z) {
        const auto nearest = std::min_element(floors.begin(), floors.end(), [&](double a, double b) {
            return std::abs(a - *near_z) < std::abs(b - *near_z);
        });
        if (std::abs(*nearest - *near_z) <= kPickNearCm) return *nearest;
    }
    return floors.back();
}

/// A walk along a plan, planned again as its goal moves.
class NavCourse {
public:
    // Planned again once the goal has moved this far, or this long after the
    // last plan (a door, a walker pushed off its line, a goal that crept), or
    // at once when the navmesh's tiles changed (a town's stage, NavMesh::changes).
    static constexpr double kReplanCm = 100.0;
    static constexpr double kReplanSeconds = 1.0;
    // A corner this near is passed: the next one is aimed at.
    static constexpr double kCornerCm = 40.0;

    /// Plans when due, then where to walk next: `aim` is the first corner
    /// further than `step_cm` (what the walker covers in its next step) and
    /// `kCornerCm`, or the last one; `last` says it is the last. `now_s` is
    /// any clock in seconds. Off leaves `aim` alone.
    NavWay steer(const NavMesh& nav, const NavMesh::Point& from, const NavMesh::Point& goal, double now_s,
                 double step_cm, NavMesh::Agent agent, NavMesh::Point& aim, bool& last,
                 double goal_snap_cm = kNavSnapAnyCm) {
        const bool due = !planned_ || nav_flat(goal, goal_) > kReplanCm || std::abs(goal.z - goal_.z) > kReplanCm ||
                         now_s - planned_at_ >= kReplanSeconds || now_s < planned_at_ || nav.changes() != changes_;
        if (due) {
            auto plan = plan_nav_way(nav, from, goal, agent, goal_snap_cm);
            way_ = plan.way;
            corners_ = std::move(plan.corners);
            next_ = corners_.size() > 1 ? 1 : 0;
            goal_ = goal;
            planned_at_ = now_s;
            planned_ = true;
            changes_ = nav.changes();
        }
        last = true;
        if (way_ == NavWay::Off || corners_.empty()) return way_;
        const double pass = std::max(kCornerCm, step_cm);
        while (next_ + 1 < corners_.size() && nav_flat(from, corners_[next_]) <= pass) ++next_;
        aim = corners_[next_];
        last = next_ + 1 >= corners_.size();
        return way_;
    }

    NavWay way() const { return way_; }
    const std::vector<NavMesh::Point>& corners() const { return corners_; }
    /// The corners still ahead, the one aimed at first.
    std::vector<NavMesh::Point> ahead() const {
        if (corners_.empty()) return {};
        return {corners_.begin() + static_cast<std::ptrdiff_t>(std::min(next_, corners_.size())), corners_.end()};
    }
    /// How far it still is along the corners from `from`, or straight to the
    /// goal with no plan.
    double remaining_cm(const NavMesh::Point& from) const {
        if (corners_.empty()) return nav_flat(from, goal_);
        double sum = 0;
        NavMesh::Point at = from;
        for (size_t i = next_; i < corners_.size(); ++i) {
            sum += nav_flat(at, corners_[i]);
            at = corners_[i];
        }
        return sum;
    }
    void reset() { *this = NavCourse{}; }

private:
    NavWay way_ = NavWay::Off;
    std::vector<NavMesh::Point> corners_;
    size_t next_ = 0;
    NavMesh::Point goal_{};
    double planned_at_ = 0;
    bool planned_ = false;
    uint64_t changes_ = 0;   // NavMesh::changes() when planned: a town's tiles laid since make the plan stale
};

}  // namespace aoc::world
