#pragma once
// Where a chasing creature walks, and at what height, when the server knows
// no ground but what players have stood on (docs/creature-ai.md, "The
// grounded chase").
//
// The chase used to be one straight line aimed at the target every tick,
// with its height closing on the floor under the target's own z
// (`chase_goal_z_cm`, world/standing_height.h). With no landscape heights
// under them, that floor was wherever the target's z put it: a jump, a
// ledge, a roof, a gryphon's saddle. The creature rose to it through the
// air, and walked straight through whatever stood between.
//
// This plans it instead, from two things that are known: the floor under
// the creature (its own z less its standing height) and the floors the
// player has walked (world/ground_trail.h). The never-fly rule: every point
// of a route stands at a floor somebody stood on -- a trail point's, or the
// target's own grounded floor -- plus the creature's standing height, or at
// the creature's own z, held. With no trail to go by, a floor that is not
// one of those is only stepped to blind (a straight hop over ground nobody
// walked) when it is within `step_cm` plus `blind_grade` per cm of the hop,
// and never more than `blind_rise_max_cm`, its placement's slack included.
// With a trail, a hop onto it is a step and no more (`fits_step`): the
// trail says where a floor was jumped to rather than walked, and no slope
// nobody walked is assumed up to it. With the landscape's own heights under
// both ends (`landscape_between`) the terrain settles every step's height
// itself and no vertical test is made.
//
// What it decides, in order (`plan_chase`):
//  1. A target on a mount: ridden after on the creature's own floor (within
//     `mounted_band_cm`), with its height held; otherwise it stands.
//  2. A target whose floor is not known -- in the air longer than the
//     grace, or moved some way the trail did not see: it stands.
//  3. No trail to follow: straight up to `blind_hop_cm` (or `direct_cm`) if
//     the floor fits, else up to a vertical gap it cannot climb when close
//     (`Approach`), else it stands.
//  4. Their trail, however close they are: joined at the nearest point of
//     the newest segment with a point a step from its own floor (only when
//     none has one, and only onto a segment that did not begin with a jump
//     or a fall, a placement's slack as well), followed point by point, cut
//     short -- to the target itself, straight, when the trail allows --
//     wherever every skipped point lies inside a corridor of the straight
//     line and on its floor; a segment older than the one they stand on is
//     walked to its end and no further (`PartialTrail`: they jumped or fell
//     to a floor it cannot reach). No point to join: `Approach` when close,
//     else it stands -- or, `straight_without_walked_way`, straight at them
//     on a floor a blind hop could step to. A player a couple of metres off
//     through a wall they walked round is gone round to, not through; a
//     trail ahead more than `max_detour_ratio` times the straight line and
//     `blind_hop_cm` longer than it -- a long loop they walked -- is cut
//     straight, on a floor a blind hop could step to.
//
// Pure: no server, no clock. The server's chase (net/game_server/
// npc_movement.inl) turns a plan into a walk and the evade clock
// (world/npc_evade.h) reads `reachable()`.
#include "world/ground_trail.h"
#include "world/npc_walk.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

/// The planner's own numbers (config/creature-ai.json, "grounding" and
/// "trail_chase").
struct GroundChaseRule {
    double step_cm = 50;               // grounding.step_height_cm
    double blind_grade = 0.25;         // grounding.blind_grade
    double blind_rise_max_cm = 250;    // grounding.blind_rise_max_cm
    double direct_cm = 300;            // trail_chase.direct_cm
    double blind_hop_cm = 1500;        // trail_chase.blind_hop_cm
    double corridor_cm = 60;           // trail_chase.corridor_cm
    double waypoint_cm = 60;           // trail_chase.waypoint_reached_cm
    double walk_grade = 1.0;           // trail_chase.walk_grade
    std::size_t lookahead = 64;        // trail_chase.lookahead_points
    double mounted_band_cm = 250;      // grounding.mounted_band_cm
    bool follow_trail = true;          // trail_chase.enabled
    // trail_chase.straight_without_walked_way: a target no walked ground
    // joins, on a floor a blind hop could step to, is gone at straight
    // however far off -- not stood at, which the unreachable clock counted.
    // False here, the planner's old rule; config/creature-ai.json's default
    // is true.
    bool straight_without_walked_way = false;
    // trail_chase.max_detour_ratio: a trail ahead more than this many times
    // the straight line to them -- and more than `blind_hop_cm` longer than
    // it -- is a loop of their walk, not a way round something, and a target
    // on a floor a blind hop could step to is gone at straight instead
    // (SERVER). 0 is off, the planner's old rule; config/creature-ai.json's
    // default is 2.0.
    double max_detour_ratio = 0;
};

/// Where a chase that stops at its StateTree's own ArrivalDistance stops
/// (`chase.tree_arrival`; docs/creature-ai.md, "Chase"): ArrivalDistance is
/// measured edge to edge in three dimensions (UCombatHelper::IsWithinReach,
/// protocol-ref, SEEN), so on a floor `dz_cm` off its own it stops `radii_cm`
/// (both capsules' radii) plus sqrt(A^2 - dz^2) from the target's centre on
/// the flat, `within` arrival; a height of A or more it can never get within,
/// and it stops with the capsules touching on the flat, not within.
struct ArrivalStop {
    double stop_cm = 0;
    bool within = false;
};
inline ArrivalStop arrival_stop(double arrival_edge_cm, double radii_cm, double dz_cm) {
    const double a = std::max(0.0, arrival_edge_cm), dz = std::abs(dz_cm), radii = std::max(0.0, radii_cm);
    if (dz < a) return {radii + std::sqrt(a * a - dz * dz), true};
    return {radii, false};
}

/// The creature that chases.
struct ChaseSelf {
    double x = 0, y = 0, z = 0;
    double standing_cm = kPlayerStandingHeightCm;   // its own standing height
    double reach_cm = 200;                          // the swing it chases into reach of
    // Its StateTree's own ArrivalDistance (edge to edge) and both capsules'
    // radii (its own and the player's 22): set, the chase stops there
    // (`arrival_stop`) instead of 0.8 of `reach_cm` from the centre.
    std::optional<double> arrival_edge_cm;
    double radii_cm = 0;
    // How much higher than its own z says its floor may really be: a
    // creature still standing where its placement put it, whose placement
    // z sits anywhere from the ground to its standing height over it
    // (docs/open-defects.md, "A GM goblin stands lower than the world's
    // own"). Zero for one that has walked: its z is a floor plus its
    // standing height then (`placement_floor_slack_cm`). Never lifts a blind
    // hop past `blind_rise_max_cm`.
    double floor_slack_up_cm = 0;
};

/// Chosen, not read: a chase stops this far into its reach, so the swing
/// that follows is not measured at the very edge of it (the legacy chase in
/// net/game_server/npc_movement.inl and `arrival_stop` here alike).
inline constexpr double kChaseIntoReach = 0.8;

/// How far from its placement on the flat a creature still stands on it,
/// for its slack (`placement_floor_slack_cm`).
inline constexpr double kPlacementSlackRadiusCm = 100;

/// `ChaseSelf::floor_slack_up_cm` for a creature at (x, y, z) whose
/// placement is (home_x, home_y, home_z): its standing height while it still
/// stands on the placement -- within `kPlacementSlackRadiusCm` of it on the
/// flat and a centimetre of its height -- and nothing once it has moved off
/// it, whether its walk changed its height or held it (an `Approach`, a
/// `Ride`). Nothing either where the landscape's own heights put the
/// placement at that ground plus its standing height exactly
/// (`ground_at_home_cm`; world/standing_height.h,
/// `population_rest_height_cm`): its floor is known there.
double placement_floor_slack_cm(double home_x, double home_y, double home_z, double x, double y, double z,
                                double standing_cm, std::optional<double> ground_at_home_cm);

/// Whom it chases.
struct ChaseTarget {
    std::string key;
    double x = 0, y = 0, z = 0;                 // live
    std::optional<double> floor_cm;             // the grounded floor, when known
    bool mounted = false;
    const GroundTrail* trail = nullptr;
};

enum class ChaseWay {
    Straight,       // a straight line to them
    Trail,          // along their trail
    JoinTrail,      // a blind hop onto their trail
    Ride,           // after a rider on its own floor, height held
    PartialTrail,   // along an older segment, to where it ends: no further
    Approach,       // up to them with its height held, short of a floor it cannot climb
    Stand,          // nowhere to go
    Navmesh,        // round what stands in the way, planned on the navmesh (world/nav_chase.h)
};

enum class ChaseBlock {
    None,
    Airborne,       // their floor is not known: in the air, or moved unseen
    Mounted,        // riding off its floor
    Above,          // on a floor above its own nobody walked up to
    Below,          // on a floor below its own nobody walked down to
    NoWalkedWay,    // no ground they walked joins its own
    NoNavWay,       // the navmesh covers both ends but has no way between them (world/nav_chase.h)
};

/// Where one creature is on its target's trail, kept from one tick's plan to
/// the next: the segment and the point it is making for. Never moves back
/// along a segment; a fresh join starts it again.
struct ChaseCursor {
    std::string target;
    uint32_t segment = 0;
    uint64_t seq = 0;
    bool joined = false;    // on a segment at all
    bool joining = false;   // hopped on and not there yet
    // What the server last said about this chase, so it says a change once.
    ChaseWay logged_way = ChaseWay::Stand;
    ChaseBlock logged_block = ChaseBlock::None;
    bool logged = false;
    double logged_at_s = 0;
};

struct ChasePlan {
    ChaseWay way = ChaseWay::Stand;
    ChaseBlock block = ChaseBlock::None;
    std::vector<WalkPoint> route;   // the walk's goal, then the rest of the way
    double stop_short_cm = 0;       // how far short of the route's last point it stops
    bool ends_at_target = false;    // the route's last point is the target itself
    double own_floor_cm = 0;
    std::optional<double> target_floor_cm;
    std::size_t trail_points_ahead = 0;

    /// Whether this way gets it to them: the evade clock runs on any other.
    bool reachable() const {
        return way == ChaseWay::Straight || way == ChaseWay::Trail || way == ChaseWay::JoinTrail ||
               way == ChaseWay::Ride || way == ChaseWay::Navmesh;
    }
};

/// One tick's plan (the file comment has the cases). `cursor` is this
/// creature's own, carried from tick to tick, and reset when `target.key`
/// changes. `landscape_between`: both the creature and the target's floor
/// stand on the landscape's own heights, which settle the walk's height
/// every step.
ChasePlan plan_chase(const ChaseSelf& self, const ChaseTarget& target, ChaseCursor& cursor,
                     const GroundChaseRule& rule, bool landscape_between);

/// The height a lunge (docs/creature-lunges.md) aims at: the target's own
/// floor plus the creature's standing height when that floor is grounded and
/// a blind hop could step to it, the creature's own height otherwise.
double grounded_hop_z_cm(const ChaseSelf& self, const ChaseTarget& target, const GroundChaseRule& rule,
                         bool landscape_between);

/// Words for the log.
const char* describe_way(ChaseWay way);

}  // namespace aoc::world
