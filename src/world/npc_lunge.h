#pragma once
// A creature's short, fast walk through an `AoCAnimNotifyState_
// VelocityToLocation` window (docs/creature-lunges.md): Wolf's Pounce, the
// Cyclops shaman's StompFrenzy and about fifty other creature montages move
// the creature toward its target while they run. Built on `NpcWalk`, the
// same mover a chase already steps (world/npc_walk.h) -- this is only the
// two things a lunge needs that a chase does not: a speed that may be
// recomputed every tick from what is left of the window rather than held
// constant, and a facing that only turns when the window says to.
// `net/game_server/npc_movement.inl`'s own `lunge` kind is the caller: it
// creates the walk (`start_walk`) and steps it (`step_walk`) exactly as a
// chase does, and calls `aim_lunge` every tick in between, the way `chase`
// calls `aim_walk`.
#include "world/npc_walk.h"

#include <array>
#include <chrono>

namespace aoc::world {

/// What one tick of a lunge needs off the record: `Speed` as authored,
/// whether it is recomputed every tick from what is left of the window
/// (`bConstantTimeToLocation`), and whether the creature turns to face where
/// it moves (`bForceLookAt`) (docs/creature-lunges.md). Not
/// `abilities::LungeWindow` itself -- only the three fields a walker in
/// flight asks of one; `world::NpcLunge` (world/npc_aggro.h) is where the
/// window is scheduled onto the wall clock.
struct LungeRule {
    double speed_cm_s = 0;
    bool constant_time = false;
    bool force_look_at = false;
};

/// Re-aims `walk` at (`goal_x`, `goal_y`, `goal_z`) and sets its speed for
/// this tick, the way a chase's own `aim_walk` call does and a plain chase
/// does not also have to.
///
/// `rule.constant_time`'s speed is the remaining 3D distance over
/// `remaining_seconds`, recomputed fresh every call rather than held from the
/// first (docs/creature-lunges.md, "How fast"; a creature's own montage
/// plays at rate one -- net/game_server/npc_attacks.inl, `begin_swing`'s own
/// comment -- so there is no play rate left to fold into the ratio the way
/// the client's own tick does). `remaining_seconds` at or below zero leaves
/// the speed at zero rather than dividing by nothing: the window has ended,
/// and stopping the walk is the caller's to do.
///
/// Facing follows `rule.force_look_at`: turned to the heading when set, kept
/// as it was otherwise -- `aim_walk` alone only ever sets `NpcWalk::yaw_deg`,
/// never leaves it alone on request, so this saves it first and restores it
/// after when the window does not want a turn.
///
/// Never touches `walk.speed_scale`: neither a snare nor `MoveSpeedMult`
/// slows a lunge the way they slow a chase, because the override velocity
/// replaces the creature's own (docs/creature-lunges.md). A freshly
/// `start_walk`ed walker already leaves `speed_scale` at its default of 1,
/// and this leaves it exactly as it found it either way.
void aim_lunge(NpcWalk& walk, const LungeRule& rule, double goal_x, double goal_y, double goal_z,
              double remaining_seconds);

/// How far a lunge stops short of its target: the two capsules touching,
/// rather than overlapping and rather than `ArrivedDist` (docs/creature-
/// lunges.md, "How fast, and where it stops" -- retail cuts the last step to
/// land exactly on this distance, protocol-ref). `creature_body_radius_cm` is
/// the lunging creature's own, already scaled (`MonsterDefinition::
/// body_radius_cm`); `target_body_radius_cm` is the one being lunged at --
/// `NPCCharacter` and `PlayerPawn_C` alike set `kDefaultNpcBodyRadiusCm`
/// (world/npc.h) unless a roster entry says otherwise. Negative input is
/// clamped to zero rather than shortening the other capsule's own share.
double lunge_stop_short_cm(double creature_body_radius_cm, double target_body_radius_cm);

/// What a lunge window asks of its walker: how far from the goal it stops,
/// and whether it moves at all.
struct LungeStop {
    /// 2D distance from the goal at which the walk stops, centre to centre
    /// (`NpcWalk::stop_short_cm`).
    double stop_short_cm = 0;
    /// False when the creature already stands within `stop_short_cm` of the
    /// goal: no walker is started, and nothing steps it back out.
    bool moves = true;
};

/// The stop of one lunge window, the rule `GameServer::lunge` hands to its walker.
///
/// - A `stop_at_point` window (`VEL_Relative`, a destination point rather than
///   a target) stops at the point itself: 0, and it always moves.
/// - Any other window stops where the capsules touch (`lunge_stop_short_cm`),
///   which is all retail's notify does (docs/creature-lunges.md, "How fast,
///   and where it stops").
/// - `window_stop_short_cm` (the row's `stop_short_cm`, `abilities::
///   LungeWindow::stop_short_cm`; 0 = absent) raises that stop to this many cm,
///   never below the capsule stop, for a target-directed window: not a `fixed`
///   one (a charge toward the point its target stood on), which ignores it. It
///   is this server's stand-in for retail's held Loop and its Release gate --
///   the creature runs at its target until the gate's "target within N cm"
///   opens -- not a field of the notify, which carries no such thing. The
///   distance is 2D and centre to centre, the one `step_walk` stops by; a
///   creature `distance_cm` already within it when the window is asked does
///   not move. `distance_cm` is read only for that case. A value that is not a
///   positive finite number is "absent".
LungeStop lunge_window_stop(double creature_body_radius_cm, double target_body_radius_cm, bool fixed,
                            bool stop_at_point, double window_stop_short_cm, double distance_cm);

/// What a lunge window does when it finds a lunge walker already in flight on its creature.
enum class LungeInFlight {
    /// The walker is the window's own, started by an earlier tick of it: it is re-aimed (`aim_lunge`) and walks on.
    ReAim,
    /// The walker belongs to another window, one that has ended while the walker still holds a few milliseconds of its
    /// budget: it is ended, and this window starts a walker of its own.
    Replace,
};

/// Whether a lunge window re-aims the lunge walker in flight on its creature or replaces it. A walker is the window's own
/// when the window it was started for ends at the same instant (`NpcWalker::lunge_ends_at`; the same comparison
/// `NpcAggro::lunge_arrived` finds a window by). Anything else is another window's.
///
/// A walker of another window cannot serve this one: `aim_lunge` sets the goal, the facing and the speed and nothing else, so
/// the walker keeps the stop (`NpcWalk::stop_short_cm`) and the time (`NpcWalk::seconds_left`) it was started with, the earlier
/// window's. The Disease zombie's Charge (#1876) is the case: its run-up (0.5 to 1.4333 s) stops 800 cm short and a walker that
/// outlived it by a few milliseconds ran out of time under the leap (1.4333 to 2.1282 s) and then reported the leap's window as
/// used (`lunge_arrived`), so the leap never started (docs/creature-ai.md, "The leap is root motion (#1876)").
/// Only the two end times are compared: `NpcAggro::lunge_now` offers one window at a time, after dropping every window whose
/// end has passed, so two windows never share an end.
LungeInFlight lunge_in_flight(std::chrono::steady_clock::time_point walker_window_ends_at,
                              std::chrono::steady_clock::time_point window_ends_at);

/// World destination of a `VEL_Relative` (`location_type == 1`, `TARGET_Self`)
/// lunge: the creature's own position plus `local_offset` rotated by `yaw_deg`
/// (docs/creature-lunges.md, protocol-ref).
std::array<double, 3> relative_lunge_goal(double x, double y, double z, double yaw_deg,
                                          const std::array<float, 3>& local_offset);

}  // namespace aoc::world
