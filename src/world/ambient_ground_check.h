#pragma once
// Whether an ambient (wander) leg can be walked: the check the wander generator asks of every waypoint
// (docs/creature-ambient-walk.md, "Generation"). Retail validates each generated point with a path query from the
// agent's nav location (Wander_ValidatePoint, GenSeq.c:98); ours answers from the navmesh where it covers both ends
// and otherwise from the ground the walker itself walks on -- a dry run of the straight leg over `step_creature`, slide
// included -- so a point behind a wall, past a ledge or up a too-steep face is refused instead of walked into again on
// every bounce of an out-and-back route (#46).
#include "world/creature_ground.h"
#include "world/nav_mesh.h"
#include "world/npc_walk.h"
#include "world/world_ground.h"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace aoc::world {

/// Whether a step got nowhere: it asked more than a centimetre, something stood in its way and it moved less than a tenth
/// of the step, under 5 cm -- so a creature pressed into a corner creeping a centimetre a step is not sent running in place.
bool step_got_nowhere(double asked, double moved, bool obstructed);

/// One stride of a walk on the ground: `step_creature` and what the walker makes of it (`stuck`). The walker's step on the
/// ground (`GameServer::ground_walker_step`) and the dry run of a leg (`AmbientGroundCheck::walk`) both take their strides
/// through this, so the dry run is the walk's step and no other.
struct GroundStride {
    CreatureStep step;     // where the stride leaves the feet; `known` false: nothing here moves it (the caller walks it the old way)
    double asked = 0;      // the ground the stride asked to cover, from the feet to the goal
    double moved = 0;      // the ground it covered; 0 where `step.known` is false
    bool stuck = false;    // it got nowhere (`step_got_nowhere`); never where `step.known` is false
};

/// A stride from feet at (x, y, feet_z) toward (goal_x, goal_y). `place`: a creature whose feet are on no floor it can stand on
/// within a step is put on the nearest one first (false for a node town's creature on its own landscape; the walker's
/// `!on_node_platform`). `floor_hint`: the floor the last stride left the feet on (`GroundStride::step.floor`), only while they
/// have not moved since -- the walker keeps it with the spot it was left at.
GroundStride ground_stride(const WorldGround& ground, double x, double y, double feet_z, double goal_x, double goal_y,
                           const GroundAgent& agent, bool slide, bool place, const GroundFloor* floor_hint);

/// What the walker makes of a stride that `ground_stride` found no floor for (`GroundStride::step.known` false): it walks the
/// landscape's heights, as it did before the ground had floors (`settled_height_cm`, world/standing_height.h) -- but never
/// through a structure or into a solid (`open_step`); a step that would is refused, and it stands, stopped as against a wall. The
/// walker's step on the ground (`GameServer::ground_walker_step`) and the dry run of a leg (`AmbientGroundCheck::walk`) both take
/// such a stride through this, so the dry run meets the structure a creature on a node town's own landscape (`place` false, a
/// ground no file has) would be stopped by, and no more.
struct OldWayStride {
    bool open = true;  // the stride may be taken; false: it stands where it is, `stop` says why
    double z_cm = 0;   // the body's height after it (`settled_height_cm`)
    GroundStep::Stop stop = GroundStep::Stop::None;   // `Wall` where it is refused, as against a wall of no mesh we know
};

/// The old-way stride of a body at (from_x, from_y) with its z at `z_cm`, `standing_cm` over its feet, to the point `walk`
/// stands at (`walk.x`, `walk.y`: where the walk has moved it this stride) and whose height (`walk.z`, `walk.slope`) is the
/// walk's own. The dry run of an ambient leg, whose body is its feet, asks it with `standing_cm` 0 and a walk that does not slope.
OldWayStride old_way_stride(const WorldGround& ground, const NpcWalk& walk, double from_x, double from_y, double z_cm,
                            double standing_cm, const GroundAgent& agent);

/// The time (s) a wander's leg may take beyond its length at its speed: slack for the ground's turns and the first step.
/// `ambient_start_leg` (npc_movement.inl) adds it to the budget of every leg it starts; the path check hands the same budget
/// to the dry run (`Pace::of_walker`'s `seconds`), and `collision_probe --legs` budgets the legs it is asked with it too.
inline constexpr double kLegSlackS = 1.0;

class AmbientGroundCheck {
public:
    /// Feet at `x`, `y`, `z`: where a leg starts, and where a walked one ends.
    struct Feet {
        double x = 0, y = 0, z = 0;
    };
    struct Spot {
        double x = 0, y = 0;
    };

    /// How the dry run strides: the walker's pace, so it meets what the walker meets. A `Pace{}` is a walker that cannot move:
    /// no stride and no strides, so every leg beyond its arrival is refused at once; the walker's own comes from `of_walker`.
    struct Pace {
        double stride_cm = 0;         // the ground one stride covers
        double arrival_cm = 0;        // a leg arrives within this of its point (floored at 1 cm)
        std::size_t max_strides = 0;  // the strides the walker's time budget allows; more is a leg that times out, refused

        /// The walker's own pace (`NpcWalker`, npc_movement.inl, `tick_npc_movement` and `ambient_start_leg`): a step every
        /// `NpcWalk::kUpdatePeriod`, `speed_cm_s` x `speed_scale` x that long (`step_walk`: the speed times the time spent, the
        /// time scaled by `speed_scale`), and a time budget of `seconds` spent at `speed_scale` x the clock, so it has
        /// `seconds / (speed_scale x kUpdatePeriod)` steps. The nominal stride: a late pass steps longer, never shorter.
        /// A walker that covers no ground (a speed or a scale of 0, a stride that is not a number) or whose budget is not a
        /// finite time -- a leg walked at no speed takes `length / 0 + slack` -- gets no strides: its walk is refused at once
        /// (`Walked::Ended::OutOfStrides` after none), never counted out as an infinite loop.
        static Pace of_walker(double speed_cm_s, double speed_scale, double seconds, double arrival_cm);
    };

    /// A walked leg: where it ends (nullopt when it is blocked) and how many strides were taken. `at` is where the feet stood
    /// when it ended -- `end` for a leg that arrived, where the walker would have been stopped for one that was not -- and
    /// `stop` and `mesh` what stopped a stride that got nowhere (`CreatureStep::stop`, `CreatureStep::mesh`; none for a leg
    /// that ran out of strides).
    struct Walked {
        /// Why the walk ended. `Stuck`: a stride got nowhere -- the walker would have been stopped there -- whether it was
        /// stepped on a floor (`CreatureStep`) or, where the ground has none, refused the old way (`old_way_stride`: `stop` Wall,
        /// `mesh` 0). A stride that finds no floor is not an end: the walker goes on over the landscape's heights, and so does the walk.
        enum class Ended { Arrived, Stuck, OutOfStrides };
        std::optional<Feet> end;
        std::size_t strides = 0;
        Feet at;
        Ended ended = Ended::Arrived;
        GroundStep::Stop stop = GroundStep::Stop::None;
        uint32_t mesh = 0;
    };

    /// `slide` and `enabled` are the creature-ai `collision` rule's; `enabled` false is a world with no collision, where
    /// every leg arrives. The navmesh and the ground are borrowed and outlive the check.
    AmbientGroundCheck(const NavMesh& nav, const WorldGround& ground, bool slide, bool enabled)
        : nav_(&nav), ground_(&ground), slide_(slide), enabled_(enabled) {}

    /// The leg from `from` to `to`, walked as the walker walks it. Where the navmesh covers both ends (and has a floor under
    /// `from`): the navmesh's ray along the floor, ending at `to`. Otherwise a dry run of the straight leg, `pace.stride_cm`
    /// a stride (`ground_stride`, the floor each stride left the feet on handed to the next), until within `pace.arrival_cm`
    /// of `to`. The feet are placed on a floor at every stride, as the walker places them, every stride as the walker takes it:
    /// one that finds no floor goes over the landscape's heights unless a structure stands in its way or its feet would end in
    /// a solid (`old_way_stride`). Blocked -- `end` nullopt -- when a stride gets nowhere (`step_got_nowhere`, or the old way
    /// refused) and when the strides run out. A leg that starts, or goes on, over ground the files hold no floor for is
    /// judged against the structures along it, as the walker is stopped by them; it is not clear for being unknown.
    Walked walk(const Feet& from, const Spot& to, const GroundAgent& agent, NavMesh::Agent nav_agent, bool place,
                const Pace& pace) const;

private:
    const NavMesh* nav_;
    const WorldGround* ground_;
    bool slide_;
    bool enabled_;
};

}  // namespace aoc::world
