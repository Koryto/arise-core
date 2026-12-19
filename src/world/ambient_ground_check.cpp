#include "world/ambient_ground_check.h"

#include "world/npc_walk.h"
#include "world/standing_height.h"

#include <algorithm>
#include <cmath>

namespace aoc::world {

bool step_got_nowhere(double asked, double moved, bool obstructed) {
    return obstructed && asked > 1.0 && moved < std::min(5.0, std::max(1.0, 0.1 * asked));
}

GroundStride ground_stride(const WorldGround& ground, double x, double y, double feet_z, double goal_x, double goal_y,
                           const GroundAgent& agent, bool slide, bool place, const GroundFloor* floor_hint) {
    GroundStride stride;
    stride.step = step_creature(ground, x, y, feet_z, goal_x, goal_y, agent, slide, place, floor_hint);
    stride.asked = std::hypot(goal_x - x, goal_y - y);
    if (!stride.step.known) return stride;
    stride.moved = std::hypot(stride.step.x - x, stride.step.y - y);
    stride.stuck = step_got_nowhere(stride.asked, stride.moved, stride.step.obstructed);
    return stride;
}

OldWayStride old_way_stride(const WorldGround& ground, const NpcWalk& walk, double from_x, double from_y, double z_cm,
                            double standing_cm, const GroundAgent& agent) {
    OldWayStride out;
    const double asked = std::hypot(walk.x - from_x, walk.y - from_y);
    // The landscape's heights; with none the walk's own height stays (`settled_height_cm` answers `walk.z` where it has no ground).
    out.z_cm = ground.terrain() ? settled_height_cm(z_cm, walk, *ground.terrain(), from_x, from_y, standing_cm) : walk.z;
    const double from[3] = {from_x, from_y, z_cm - standing_cm}, to[3] = {walk.x, walk.y, out.z_cm - standing_cm};
    if (asked > 1.0 && !open_step(ground, from, to, agent)) {
        out.open = false;
        out.stop = GroundStep::Stop::Wall;
    }
    return out;
}

AmbientGroundCheck::Pace AmbientGroundCheck::Pace::of_walker(double speed_cm_s, double speed_scale, double seconds,
                                                             double arrival_cm) {
    // `step_walk_path` floors the scale at 0, moves `speed_cm_s x min(spent, seconds_left)` and spends `dt x scale` seconds
    // of the budget a step (npc_walk.h:355-357, :391); a step comes every `NpcWalk::kUpdatePeriod` (npc_movement.inl,
    // `kWalkStepEvery`).
    const double scale = std::isfinite(speed_scale) ? std::max(0.0, speed_scale) : 1.0;
    Pace pace;
    pace.stride_cm = std::max(0.0, speed_cm_s) * scale * NpcWalk::kUpdatePeriod;
    pace.arrival_cm = arrival_cm;
    // A walker that covers no ground (no speed, no scale), or has no finite time to do it in (a budget of a leg at no speed is
    // infinite, `length / 0 + slack`), takes no stride: its walk is refused at once, `OutOfStrides` after none. Counting an
    // infinite budget out would be a cast of `ceil(inf)` to an integer, and a stride of 0 never nears the point.
    const bool walks = std::isfinite(pace.stride_cm) && pace.stride_cm > 0 && std::isfinite(seconds) && seconds > 0;
    pace.max_strides = walks ? static_cast<std::size_t>(std::ceil(seconds / (scale * NpcWalk::kUpdatePeriod) - 1e-9)) : 0;
    return pace;
}

AmbientGroundCheck::Walked AmbientGroundCheck::walk(const Feet& from, const Spot& to, const GroundAgent& agent,
                                                    NavMesh::Agent nav_agent, bool place, const Pace& pace) const {
    // A leg that arrives at `where`, and one that is refused at `where`.
    const auto arrived = [](const Feet& where, std::size_t strides) {
        Walked walked;
        walked.end = where;
        walked.strides = strides;
        walked.at = where;
        return walked;
    };
    const auto refused = [](const Feet& where, std::size_t strides, Walked::Ended ended) {
        Walked walked;
        walked.strides = strides;
        walked.at = where;
        walked.ended = ended;
        return walked;
    };
    // The navmesh answers where it covers both ends and has a floor under the start (the rule of
    // ambient_leg_walk: npc_movement.inl, "NavMesh::raycast, seen from above").
    if (!nav_->empty() && nav_->covers(from.x, from.y, nav_agent) && nav_->covers(to.x, to.y, nav_agent)) {
        if (const auto floor = nav_->floor(from.x, from.y, from.z, nav_agent)) {
            const auto ray = nav_->raycast({from.x, from.y, *floor}, {to.x, to.y, *floor}, nav_agent);
            if (ray && ray->share < 1.0) return refused(from, 0, Walked::Ended::Stuck);   // `NavMesh::raycast` caps the share at 1 (nav_mesh.cpp)
            const auto end = nav_->floor(to.x, to.y, ray ? ray->at.z : *floor, nav_agent);
            return arrived(Feet{to.x, to.y, end ? *end : *floor}, 0);
        }
    }
    if (!enabled_) return arrived(Feet{to.x, to.y, from.z}, 0);

    const double stop_at = std::max(1.0, pace.arrival_cm);
    double x = from.x, y = from.y, feet = from.z;
    std::optional<GroundFloor> standing_on;
    std::size_t taken = 0;
    for (;;) {
        const double remaining = std::hypot(to.x - x, to.y - y);
        if (remaining <= stop_at) return arrived(Feet{x, y, feet}, taken);
        if (taken >= pace.max_strides) return refused(Feet{x, y, feet}, taken, Walked::Ended::OutOfStrides);   // the walker's time is up
        const double reach = std::min(pace.stride_cm, remaining);
        const double goal_x = x + (to.x - x) / remaining * reach;
        const double goal_y = y + (to.y - y) / remaining * reach;
        const auto stride = ground_stride(*ground_, x, y, feet, goal_x, goal_y, agent, slide_, place,
                                          standing_on ? &*standing_on : nullptr);
        ++taken;
        if (!stride.step.known) {
            // Nothing here moves it: the walker walks it the old way, on the landscape's heights, and stands, stuck, where a
            // structure is in the way or its feet would end in a solid. The walk is a body of the feet's height, not sloping
            // (an ambient leg's), standing where the stride means to go.
            NpcWalk walk;
            walk.x = goal_x;
            walk.y = goal_y;
            walk.z = feet;
            const auto old_way = old_way_stride(*ground_, walk, x, y, feet, 0.0, agent);
            if (!old_way.open) {
                Walked walked = refused(Feet{x, y, feet}, taken, Walked::Ended::Stuck);
                walked.stop = old_way.stop;
                return walked;
            }
            x = goal_x;
            y = goal_y;
            feet = old_way.z_cm;
            standing_on.reset();   // the walker keeps no floor from an unknown stride (`ground_walker_step`: `walker.floor.reset()`)
            continue;
        }
        if (stride.stuck) {
            Walked walked = refused(Feet{stride.step.x, stride.step.y, stride.step.feet_z}, taken, Walked::Ended::Stuck);
            walked.stop = stride.step.stop;
            walked.mesh = stride.step.mesh;
            return walked;
        }
        x = stride.step.x;
        y = stride.step.y;
        feet = stride.step.feet_z;
        standing_on = stride.step.floor;
    }
}

}  // namespace aoc::world
