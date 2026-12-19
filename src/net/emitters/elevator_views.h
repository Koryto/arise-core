#pragma once
// ============================================================================
//  net/emitters/elevator_views.h
//
//  What GameServer's lift glue (net/game_server/elevators.inl,
//  docs/elevators.md "The lifts") decides for one connection, as pure
//  functions beside the shaft's emitter, so that test_elevator_views can
//  check them:
//
//    elevator_view_step        tick_elevator_views: keep a shaft, open it or
//                              close it for a connection;
//    elevator_held_after_open  what a connection holds once it has an open;
//    elevator_update           tick_elevators: a change reliably (a gate or
//                              MoveState, with the platform's height), the
//                              height alone unreliably, or nothing, under
//                              every set of switches;
//    elevator_platform_named   ride_elevator: a based move's base is a
//                              platform's GUID, all three of its parts;
//    elevator_ride_height      the platform's height a rider stands on;
//    elevator_ride_take        what the receive path takes from the rides a
//                              packet carried, in order or not.
// ============================================================================
#include "net/emitters/elevator_shaft_emitter.h"
#include "protocol/wire/packed_character_move.h"
#include "world/elevator_catalog.h"

#include <cmath>
#include <optional>
#include <vector>

namespace aoc { namespace net {

/// What a shaft replicates at a moment of its cycle.
inline ElevatorShaftReplicated elevator_replicated(const world::ElevatorState& state) {
    ElevatorShaftReplicated out;
    out.top_gate_open = state.top_gate_open;
    out.bottom_gate_open = state.bottom_gate_open;
    out.move_state = state.move_state;
    out.platform_z_cm = state.platform_z_cm;
    return out;
}

/// What a connection holds once it has an open built from `state` with
/// `options`: what the open carried, and the class default (both gates
/// shut, MoveState 0, the platform at the bottom) for what it did not.
inline ElevatorShaftReplicated elevator_held_after_open(ElevatorShaftReplicated state,
                                                        const ElevatorShaftOpenOptions& options) {
    if (!options.gates || options.client_cycle) {
        state.top_gate_open = state.bottom_gate_open = false;
        state.move_state = 0;
    }
    if (!options.platform || options.client_cycle) state.platform_z_cm = 0;
    return state;
}

/// One shaft for one connection, at each pass of tick_elevator_views.
enum class ElevatorViewStep {
    Keep,    // nothing to do: not open and not to open, or open and staying
    Open,    // open it, or go on with an open already started
    Close,   // let it go
};

/// `wanted`: the lifts are on and the switches pick the shaft
/// (ElevatorSettings::selects). `started`: the connection has a view of it,
/// and `opened`: that view's open has been delivered. `distance_cm` is from
/// the shaft's middle, none while the server does not know where the player
/// is. A shaft opens within `radius_cm` and closes beyond `close_radius_cm`
/// (the radius and a quarter), so a player between the two keeps what they
/// have. An open under way is finished first, even if the shaft is no longer
/// wanted, and closed at a later pass.
inline ElevatorViewStep elevator_view_step(bool wanted, bool started, bool opened, std::optional<double> distance_cm,
                                           double radius_cm, double close_radius_cm) {
    if (started && opened)
        return !wanted || (distance_cm && *distance_cm > close_radius_cm) ? ElevatorViewStep::Close
                                                                          : ElevatorViewStep::Keep;
    if (started || (wanted && distance_cm && *distance_cm <= radius_cm)) return ElevatorViewStep::Open;
    return ElevatorViewStep::Keep;
}

/// How tick_elevators tells one connection about one shaft, at one pass.
enum class ElevatorSend {
    Nothing,
    Reliable,     // the variables that changed, PlatformBottom's height in the same bunch when `with_platform`
    Unreliable,   // PlatformBottom's height alone
};

struct ElevatorUpdate {
    ElevatorSend send = ElevatorSend::Nothing;
    bool with_platform = false;
    /// What the connection holds once this is sent (what it was told, when
    /// nothing is).
    ElevatorShaftReplicated want;
};

/// A height that moved less than this since it was last sent is not sent.
inline constexpr double kElevatorHeightStepCm = 0.5;

/// What to send a connection that was last told `told`, the cycle being at
/// `clock`, under `settings`. `client_cycle`: its open left the cycle to the
/// client, which is told nothing more. With `gates` off the variables stay
/// what the open left; with `platform` off the height does. A gate or
/// MoveState that changed goes reliably, with the height when the platform
/// is on; a height alone that moved, unreliably.
inline ElevatorUpdate elevator_update(const ElevatorShaftReplicated& told, const world::ElevatorState& clock,
                                      const world::ElevatorSettings& settings, bool client_cycle) {
    ElevatorUpdate out;
    out.want = told;
    if (client_cycle) return out;
    auto want = elevator_replicated(clock);
    if (!settings.gates) {
        want.top_gate_open = told.top_gate_open;
        want.bottom_gate_open = told.bottom_gate_open;
        want.move_state = told.move_state;
    }
    if (!settings.platform) want.platform_z_cm = told.platform_z_cm;
    const bool variables = want.top_gate_open != told.top_gate_open ||
                           want.bottom_gate_open != told.bottom_gate_open || want.move_state != told.move_state;
    if (variables) {
        out.send = ElevatorSend::Reliable;
        out.with_platform = settings.platform;
        out.want = want;
    } else if (std::abs(want.platform_z_cm - told.platform_z_cm) >= kElevatorHeightStepCm) {
        out.send = ElevatorSend::Unreliable;
        out.want = want;
    }
    return out;
}

/// Whether a based move's base is `platform`: its object, its server and its
/// randomizer, all three.
inline bool elevator_platform_named(const protocol::emit::FIntrepidNetworkGUID& platform,
                                    const wire::PackedCharacterMove& move) {
    return move.based && move.base_object == platform.ObjectId && move.base_server == platform.ServerId &&
           move.base_randomizer == platform.Randomizer;
}

/// The platform's height under a rider of `shaft`, as their connection has
/// it. With the shaft open to them, that is the height they were last told
/// (`told_z_cm`). If their open left the cycle to the client
/// (`client_cycle`), it is where that cycle is `since_open_s` after the open:
/// the Blueprint's first tick starts it rising (PauseTime -1), so the open
/// is the cycle's rising edge. Not open to them, it is where the server's
/// clock has it (`clock_z_cm`).
inline double elevator_ride_height(const world::ElevatorShaft& shaft, bool open_here, bool client_cycle,
                                   double told_z_cm, double since_open_s, double clock_z_cm) {
    if (!open_here) return clock_z_cm;
    if (client_cycle) return world::elevator_state_at(shaft, shaft.pause_s + since_open_s).platform_z_cm;
    return told_z_cm;
}

/// What the receive path takes from the rides one packet carried
/// (`ride_elevator`, in the order they were read). The newest ride is where
/// the player is and what the players who see them are told, including its
/// complete rotation (an omitted compressed axis means zero). A packet out
/// of order (reordered or repeated) gives nothing: its rides are acknowledged and no more. The
/// watchers take a move on the ground only from a packet in order too.
struct ElevatorRideTake {
    const wire::PackedCharacterMove* newest = nullptr;
    std::optional<double> yaw_deg, pitch_deg;
};

inline ElevatorRideTake elevator_ride_take(const std::vector<wire::PackedCharacterMove>& rides, bool in_order) {
    ElevatorRideTake out;
    if (!in_order || rides.empty()) return out;
    out.newest = &rides.back();
    // Native protocol-ref/protocol-ref: absence is zero, not an unchanged axis.
    // See docs/character-position-persistence.md.
    out.yaw_deg = out.newest->yaw_deg;
    out.pitch_deg = out.newest->pitch_deg;
    return out;
}

}}  // namespace aoc::net
