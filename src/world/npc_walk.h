#pragma once
// A creature walking a straight line on the ground, and when to tell the
// client about it (docs/open-defects.md, "Creatures do not chase").
//
// The first step toward a creature that chases: a walk a GM starts with
// `!walk`, to see whether a stream of movement updates is drawn as a walk
// before any AI decides where to go. Pure, so the stepping is tested without
// a game running; the server's tick (net/game_server/npc_movement.inl) feeds
// it a measured time step and sends what it says to send.
//
// Two things retail showed and this keeps to (the guard's run in
// protocol/emit/captured_actor_movement.h):
//
//  * An update every 62.5 ms, by time. The guard's timestamps step 62.5 ms
//    (93.75 when a frame was skipped) and its updates average about 67 ms on
//    every NPC channel in that capture. The combat loop that drives this
//    sleeps 16 ms and then works, so its period is longer than 16 ms and not
//    steady: "every fourth tick" would drift, a schedule by time does not.
//  * The height is not invented. The walk itself knows no ground, so it
//    keeps the z it started at and sends no vertical velocity -- retail's vz
//    was zero even over a 99 cm drop. That is only right on flat ground,
//    which is where `!spawnmonster` stands a creature: on the GM's own
//    ground, five metres ahead. A walk toward somewhere whose height *is*
//    measured -- a chase toward the landscape's own ground under a player,
//    or a walk home to the spawn point's own rest height -- may `slope`:
//    its z then closes on the goal's, by the room left before it stops
//    short (`interpolate_height_cm`), so it arrives at the height it is
//    walking to rather than keeping the one it left. Where the main
//    landscape's heights were read (world/terrain_heights.h) and the
//    creature stands on that landscape rather than on a town's floor over
//    it, the tick moves each step's z by what the ground does instead,
//    keeping a non-sloping walk's height above it and closing a sloping
//    one's the same way on its own goal (`settle_height`, npc_movement.inl,
//    `aoc::world::settled_height_cm`, world/standing_height.h). Still no
//    vertical velocity, as retail.
//
// It ends with exactly one update at zero velocity, as the guard's run did
// when it reached its target (1752 cm/s to nothing in one update, packet
// 286), so the client does not keep extrapolating a creature that stopped.
#include <algorithm>
#include <cmath>
#include <deque>
#include <optional>

namespace aoc::world {

struct NpcWalk {
    /// Retail's cadence: 62.5 ms from one update to the next.
    static constexpr double kUpdatePeriod = 0.0625;
    /// The most one step moves for, in seconds. A tick the server stalled
    /// on for longer is not made up in one jump -- the time is lost instead,
    /// which a GM's test walk can afford and a jump across the screen would
    /// hide what is being tested.
    static constexpr double kLongestStep = 0.25;

    double x = 0, y = 0, z = 0;           // where it is now, cm
    double goal_x = 0, goal_y = 0;        // what it walks toward
    double goal_z = 0;                    // the goal's measured height, when it slopes
    bool slope = false;                   // whether z closes on goal_z as it walks
    double speed_cm_s = 600;              // NPCPawn's MaxRunSpeed
    // The share of `speed_cm_s` the walker moves at, floored at 0 and
    // otherwise open-ended: the fight's own walks set it every step from a
    // snare's own share (world/crowd_control.h, `movement_scale`, 0..1) times
    // the creature's own `MoveSpeedMult` (world/move_speed_mult.h,
    // `move_speed_mult_scale`), which for an ordinary creature alone is
    // already over 1 (its own elite-rank curve, `NPC_Elite_Scalar`, applies
    // at rank zero too). One is no modifier of any kind.
    double speed_scale = 1;
    double stop_short_cm = 0;             // how far from the goal it stops
    double seconds_left = 0;              // how long it may still walk, at its whole speed
    double yaw_deg = 0;                   // the way it faces: the way it walks
    // The way it faces once it has stopped, where that is not the way it
    // walked: a leash walk ends idle at its placement's own facing, and the
    // update that says it stopped has to say so too -- a yaw set on the
    // server alone is never told to the client, and the two disagree about
    // which way the creature faces (`step_walk` turns it on the stop).
    std::optional<double> stop_yaw_deg;
    double until_update_s = 0;            // when the next update is due
    bool finished = false;                // the stop has been reported
    // A chase that reached its stop and stands there with its walk kept
    // (`park_walk`; creature AI hotfix 2, stage 3 M2, `chase.park_at_arrival`):
    // retail's MoveToTarget keeps running at its arrival (bStopAtArrival
    // false for the goblin, the wolf, the raider and the bear), where this
    // server used to send a stop, end the walk and start a new one the next
    // tick -- a stop and a start every 30 to 110 ms while the target stood
    // just past its arrival. Parked, a step does nothing at all; `aim_walk`
    // walks it again once its goal is `resume_beyond_cm` past its stop.
    bool parked = false;
    double resume_beyond_cm = 25;
    // A chase that follows a goal drawing away (`follow`; creature AI review
    // of hotfix 2, finding 2, `chase.follow`). Without it a chase ran at its
    // whole speed into the last of its room, arrived in one step, sent a stop
    // (velocity 0, handle 67 0) and parked, and ran again 25 cm later: against
    // a player backing off slower than it runs, a goblin flipped between run
    // and idle 8 times a second and a wolf slid 25-48 cm an update in its
    // idle pose. Following, the last step on its own goal (its route's last
    // leg) moves at how fast the goal draws away plus the room left spread
    // over `kFollowHorizon`, at most its whole speed: the room closes over a
    // few updates and then it keeps pace, every update a moving one whose
    // velocity is the ground it covered. It does not stop while its goal
    // drew away within the last `settle_s`; once the goal holds still that
    // long, or comes nearer, it runs the rest of its room at its whole speed
    // and stops there, the one stop, as before.
    bool follow = false;
    double settle_s = 0.15;
    std::optional<double> last_room;      // room left after the last step, against the goal it had then
    double recede_cm_s = 0;               // how fast its goal draws away, smoothed over kFollowSmoothing
    double since_receded_s = 1e9;         // since its goal last drew away
    double follow_vx = 0, follow_vy = 0;  // the velocity a following step last reported
    /// The room a following walk closes per second, beyond its goal's own pace,
    /// is the room over this: about two update periods.
    static constexpr double kFollowHorizon = 2 * kUpdatePeriod;
    /// The time constant its goal's pace is smoothed over.
    static constexpr double kFollowSmoothing = 0.15;
    /// How far its goal must draw away in one step to count as drawing away.
    static constexpr double kRecedeEpsilonCm = 0.5;
};

/// Forgets what a following walk measured of its goal, so the next step
/// starts measuring afresh: a walk that starts, unparks or turns onto a new
/// goal does not read the jump to it as its goal drawing away.
inline void reset_follow(NpcWalk& walk) {
    walk.last_room.reset();
    walk.recede_cm_s = 0;
    walk.since_receded_s = 1e9;
    walk.follow_vx = walk.follow_vy = 0;
}

/// What one step asks the caller to send.
struct NpcWalkStep {
    bool send = false;      // an update is due now, at the walker's position
    bool stopped = false;   // it is the last one: velocity zero, walk over
    double vx = 0, vy = 0;  // cm/s; vz is always zero
    // The stop is the walk reaching its stop distance (or a walk of speed
    // zero), not its time running out: a chase that arrives parks, one that
    // ran out of time ends.
    bool arrived = false;
};

/// A walk that has reported its stop stands where it is, kept: every step
/// does nothing until `aim_walk` (or `unpark_walk`) walks it again, its time
/// untouched meanwhile.
inline void park_walk(NpcWalk& walk, double resume_beyond_cm) {
    walk.parked = true;
    walk.finished = true;
    walk.resume_beyond_cm = std::isfinite(resume_beyond_cm) ? std::max(0.0, resume_beyond_cm) : 0.0;
}

/// A parked walk walks again, and its next step sends at once: the client
/// hears it has started on the first step, not a period later. Its time is
/// the caller's to give it again, as a chase does on every aim.
inline void unpark_walk(NpcWalk& walk) {
    walk.parked = false;
    walk.finished = false;
    walk.until_update_s = 0;
    // Its goal has just drawn away past its stop: a following walk follows
    // from its first step, at the room's own pace until it has measured the
    // goal's.
    reset_follow(walk);
    walk.since_receded_s = 0;
}

/// The bearing from (0,0) toward (dx, dy): atan2, degrees, normalised to
/// [0, 360) -- retail's yaw convention. `aim_walk` below turns this into a
/// walker's own facing; the GM `!rares` command (game_server_console.inl)
/// reuses it for its own bearing line to a standing rare spawn.
inline double heading_deg(double dx, double dy) {
    const double heading = std::atan2(dy, dx) * 180.0 / 3.14159265358979323846;
    return heading < 0 ? heading + 360.0 : heading;
}

/// Points a walk at a goal and turns it to face the heading at once; one
/// already within `stop_short_cm` of the goal keeps the yaw it had. A chase
/// calls this every tick with where its target now stands.
///
/// A parked walk (`park_walk`) takes the new goal and stays parked, facing
/// the way its stop said, while the goal is no more than `resume_beyond_cm`
/// past its stop; farther, it walks again (`unpark_walk`) and turns to it.
inline void aim_walk(NpcWalk& walk, double goal_x, double goal_y, double goal_z) {
    walk.goal_x = goal_x;
    walk.goal_y = goal_y;
    walk.goal_z = goal_z;
    const double dx = goal_x - walk.x, dy = goal_y - walk.y;
    const double distance = std::hypot(dx, dy);
    if (walk.parked) {
        if (!(distance - walk.stop_short_cm > walk.resume_beyond_cm)) return;
        unpark_walk(walk);
    }
    if (distance > walk.stop_short_cm) walk.yaw_deg = heading_deg(dx, dy);
}

/// The one rule a sloping walk's height closes on its goal by: the fraction
/// of the room left before the stop-short point that a step covered,
/// applied to the gap between `before` and `goal`. `step_walk` uses this for
/// its own no-terrain slope, and `aoc::world::settled_height_cm`
/// (world/standing_height.h) uses it again once terrain heights are read, so
/// the two close a walk on its goal the same way and can never disagree.
/// Room before `<= 0` means nothing has moved yet -- the walk started
/// already within its own stop-short distance -- and `before` stands,
/// unchanged, rather than snapping straight to `goal` on a step that moves
/// nothing in x or y either. The step that finishes a walk always covers all
/// the room that is left, so its own fraction is exactly one and this lands
/// exactly on `goal`.
inline double interpolate_height_cm(double before, double goal, double room_before, double room_after) {
    if (!(room_before > 1e-9)) return before;
    const double fraction = std::clamp((room_before - room_after) / room_before, 0.0, 1.0);
    return before + (goal - before) * fraction;
}

/// A walk from where the creature stands toward a point, for at most
/// `seconds`, aimed as `aim_walk` aims it. It keeps its z unless the caller
/// sets `slope` and a measured `goal_z`.
inline NpcWalk start_walk(double x, double y, double z, double goal_x, double goal_y,
                          double speed_cm_s, double seconds, double stop_short_cm,
                          double yaw_deg) {
    NpcWalk walk;
    walk.x = x;
    walk.y = y;
    walk.z = z;
    walk.speed_cm_s = std::max(0.0, speed_cm_s);
    walk.seconds_left = std::max(0.0, seconds);
    walk.stop_short_cm = std::max(0.0, stop_short_cm);
    walk.yaw_deg = yaw_deg;
    aim_walk(walk, goal_x, goal_y, z);
    return walk;
}

/// Moves the walker by `dt_s` seconds of measured time and says whether an
/// update is due. Once it has reported its stop it does nothing more. The
/// stop turns it to `stop_yaw_deg` when it has one, so the caller sends it
/// the way it will stand.
///
/// A snare or a `MoveSpeedMult` modifier (`speed_scale`) slows the walk and
/// stretches it, or -- an ordinary creature's own elite-rank curve, already
/// over 1 -- speeds it up: the walker covers ground at the share of its
/// speed `speed_scale` leaves it, reports that velocity, and spends the time
/// it may still walk at the same share -- so a walk home sized to its
/// distance at full speed still arrives at whatever share it walked at. The
/// cadence stays on the clock regardless. A scale of 0 would move nothing
/// and spend nothing; the fight's walks hold a creature in place instead
/// (`tick_npc_movement`). Floored at 0 only: `speed_scale` is not bounded
/// above here, since a creature's own untouched `MoveSpeedMult` already
/// starts past 1 and the ceiling that matters is the stat's own
/// (`move_speed_mult_bounds`, net/game_server/npc_movement.inl).
inline NpcWalkStep step_walk(NpcWalk& walk, double dt_s) {
    NpcWalkStep step;
    if (walk.finished || walk.parked) return step;
    const double dt = std::isfinite(dt_s) ? std::clamp(dt_s, 0.0, NpcWalk::kLongestStep) : 0.0;
    const double scale = std::isfinite(walk.speed_scale) ? std::max(0.0, walk.speed_scale) : 1.0;
    const double spent = dt * scale;
    const double dx = walk.goal_x - walk.x, dy = walk.goal_y - walk.y;
    const double distance = std::hypot(dx, dy);
    const double room = distance - walk.stop_short_cm;
    const double ux = distance > 0 ? dx / distance : 0, uy = distance > 0 ? dy / distance : 0;
    double moved = room > 0 ? std::min(walk.speed_cm_s * std::min(spent, walk.seconds_left), room) : 0;
    // Following (`NpcWalk::follow`): how far the goal drew away since the
    // last step -- the creature has not moved since, so the room's growth is
    // the goal's -- smoothed into its pace; drawing away within `settle_s`,
    // the walk keeps pace with it rather than arriving.
    bool following = false;
    if (walk.follow) {
        if (walk.last_room && dt > 0) {
            const double grew = room - *walk.last_room;
            const double alpha = dt / (dt + NpcWalk::kFollowSmoothing);
            walk.recede_cm_s += alpha * (grew / dt - walk.recede_cm_s);
            if (grew > NpcWalk::kRecedeEpsilonCm) walk.since_receded_s = 0;
            else if (grew < -NpcWalk::kRecedeEpsilonCm) walk.since_receded_s = walk.settle_s;   // it comes nearer
            else walk.since_receded_s += dt;
        }
        following = walk.since_receded_s < walk.settle_s && walk.speed_cm_s > 0;
        if (following && room > 0) {
            const double pace = std::max(0.0, walk.recede_cm_s) + room / NpcWalk::kFollowHorizon;
            moved = std::min(moved, pace * dt);
        }
    }
    walk.x += ux * moved;
    walk.y += uy * moved;
    // Closes on `goal_z` the same rule `interpolate_height_cm` (above)
    // documents: by the room this step covered, not the whole remaining
    // distance.
    if (walk.slope) walk.z = interpolate_height_cm(walk.z, walk.goal_z, room, room - moved);
    walk.seconds_left -= spent;
    if (walk.follow) walk.last_room = room - moved;
    // A following walk that has closed its room has not arrived: it stands
    // at its stop, keeping pace, until its goal holds still.
    const bool arrived = !following && (room - moved <= 1e-6 || walk.speed_cm_s <= 0);
    if (walk.seconds_left <= 0 || arrived) {
        walk.finished = true;
        if (walk.stop_yaw_deg) walk.yaw_deg = *walk.stop_yaw_deg;
        step.send = true;
        step.stopped = true;
        step.arrived = arrived;
        return step;
    }
    if (following) {
        // The ground it covered this step, as a velocity; a step its goal
        // paused on (moved nothing) keeps the last one, so one quiet tick of
        // the target's own updates is not told to the client as a stop.
        if (moved > 0 && dt > 0) {
            walk.follow_vx = ux * moved / dt;
            walk.follow_vy = uy * moved / dt;
        }
        step.vx = walk.follow_vx;
        step.vy = walk.follow_vy;
    } else {
        step.vx = ux * walk.speed_cm_s * scale;
        step.vy = uy * walk.speed_cm_s * scale;
    }
    walk.until_update_s -= dt;
    if (walk.until_update_s > 0) return step;
    // Due. The next one is a period after this one was due, not after now,
    // so a late tick does not push every later update back with it; a tick
    // so late that a whole period went by starts the schedule afresh.
    walk.until_update_s += NpcWalk::kUpdatePeriod;
    if (walk.until_update_s <= 0) walk.until_update_s = NpcWalk::kUpdatePeriod;
    step.send = true;
    return step;
}

/// A point a walk passes through on its way, and the height it stands at
/// there (`step_walk_path`): a trail point's own floor plus the creature's
/// standing height, or a height it already had (world/npc_ground_chase.h).
struct WalkPoint {
    double x = 0, y = 0, z = 0;
};

/// `step_walk` along a route of several legs: the walk's own goal is the
/// leg it is on, `rest` the points after it, and only the last leg stops
/// `final_stop_short_cm` short. With nothing in `rest` this is `step_walk`
/// itself, to the bit: the walk keeps the `stop_short_cm` it has, which
/// whoever started it set -- a GM's `!walk` its two metres -- and
/// `final_stop_short_cm` is not asked. The step that turns onto the last
/// leg sets it from `final_stop_short_cm` (below).
///
/// A step that reaches a leg's end lands exactly on that point -- x, y, and
/// its z when the walk slopes -- turns to the next one and carries on with
/// whatever of the step's distance is left, so a corner costs no time and
/// sends no update of its own: no stop, no stutter, the same 62.5 ms
/// cadence. The velocity an update carries is the leg it ends the step on.
/// Between two points a sloping walk's z closes on the next point's by the
/// distance covered, the same rule `step_walk` closes on a single goal by
/// (`interpolate_height_cm`), so the height only ever moves between heights
/// it was given.
inline NpcWalkStep step_walk_path(NpcWalk& walk, std::deque<WalkPoint>& rest, double final_stop_short_cm,
                                  double dt_s) {
    if (rest.empty()) return step_walk(walk, dt_s);
    const double final_stop = std::max(0.0, final_stop_short_cm);
    NpcWalkStep step;
    if (walk.finished || walk.parked) return step;
    // On a route's legs its goal is a point it walks through, not the one it
    // follows: what a following walk measured of its goal starts afresh on
    // the last leg (`NpcWalk::follow`, `step_walk`).
    walk.last_room.reset();
    const double dt = std::isfinite(dt_s) ? std::clamp(dt_s, 0.0, NpcWalk::kLongestStep) : 0.0;
    const double scale = std::isfinite(walk.speed_scale) ? std::max(0.0, walk.speed_scale) : 1.0;
    const double spent = dt * scale;
    double budget = walk.speed_cm_s * std::max(0.0, std::min(spent, walk.seconds_left));
    double ux = 0, uy = 0;
    bool arrived = false;
    for (;;) {
        const bool last_leg = rest.empty();
        walk.stop_short_cm = last_leg ? final_stop : 0.0;
        const double dx = walk.goal_x - walk.x, dy = walk.goal_y - walk.y;
        const double distance = std::hypot(dx, dy);
        const double room = distance - walk.stop_short_cm;
        if (distance > 0) {
            ux = dx / distance;
            uy = dy / distance;
        }
        if (!last_leg && room <= budget) {
            // This leg ends inside the step: on its point exactly, then on
            // to the next with what is left.
            walk.x = walk.goal_x;
            walk.y = walk.goal_y;
            if (walk.slope) walk.z = walk.goal_z;
            budget -= std::max(0.0, room);
            const WalkPoint next = rest.front();
            rest.pop_front();
            walk.stop_short_cm = rest.empty() ? final_stop : 0.0;
            aim_walk(walk, next.x, next.y, next.z);
            continue;
        }
        const double moved = room > 0 ? std::min(budget, room) : 0;
        walk.x += ux * moved;
        walk.y += uy * moved;
        if (walk.slope) walk.z = interpolate_height_cm(walk.z, walk.goal_z, room, room - moved);
        arrived = last_leg && room - moved <= 1e-6;
        break;
    }
    if (walk.speed_cm_s <= 0) arrived = true;
    walk.seconds_left -= spent;
    if (walk.seconds_left <= 0 || arrived) {
        walk.finished = true;
        if (walk.stop_yaw_deg) walk.yaw_deg = *walk.stop_yaw_deg;
        step.send = true;
        step.stopped = true;
        step.arrived = arrived;
        return step;
    }
    step.vx = ux * walk.speed_cm_s * scale;
    step.vy = uy * walk.speed_cm_s * scale;
    walk.until_update_s -= dt;
    if (walk.until_update_s > 0) return step;
    walk.until_update_s += NpcWalk::kUpdatePeriod;
    if (walk.until_update_s <= 0) walk.until_update_s = NpcWalk::kUpdatePeriod;
    step.send = true;
    return step;
}

}  // namespace aoc::world
