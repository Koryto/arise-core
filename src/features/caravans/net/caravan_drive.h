#pragma once
// ============================================================================
//  features/caravans/net/caravan_drive.h
//
//  What the server keeps of a wagon while somebody drives it: where it stands, which way it faces and how fast it has been
//  seen to go (docs/caravans.md M7.2, docs/caravans-driving.md sections 6 and 7).
//
//  A driven wagon moves on its driver's client. Every `ServerMovePacked` the client sends on the wagon's channel says where
//  it has taken it, the server answers that the move is good, and retail never did otherwise (3 corrections in 2513 moves,
//  all of a raft falling after a bad placement). So the wagon's location is the newest move's. Its FACING is the one thing
//  no move carries: a move's rotation is the camera's, which stays where it was while the wagon turns (3.2 degrees through
//  all 774 moves of L__Caravan_Movement_in_order_then_ALL), and the wagon's own yaw is in nothing the client sends. The
//  server has to work it out, for the place it puts the driver down at, for the heading the wagon is shown with when a
//  client opens it again and for what observers will be sent (docs/caravans.md M7.2b).
//
//  It turns at Caravan_TurnRate (25 degrees a second) for as long as an input to the side is held, at any speed, standing,
//  going forward or in reverse, and it does not turn the other way when reversing (measured, caravans-driving.md 7.4: Y+
//  is +25.0, Y- is -25.0, with X+, with X- and with neither). The move's four AoC input bits are what say which key is held
//  (aoc::wire::PackedCharacterMove::input); the time they were held for is the difference of two moves' timestamps,
//  which is the client's own clock and restarts at every possession (the first move of a ride was 0.0086,
//  L__Wagon_Mount_as_Driver pkt435). The move's input turns the wagon over the interval that ends with it: the facing the
//  move's acceleration implies is the one the wagon had when the interval began (replayed against all 774 moves of the
//  capture, test_caravan_driving: the heading stays within 3 degrees of what the wagon's accelerations measure, 1.6 degrees
//  rms, over 57 seconds of every combination of keys).
//
//  Nothing here is sent: the service decides what to do with the pose. And nothing here corrects a client -- the speeds are
//  measured, so that the first live ride says whether the stats the server sent are what the client moved with
//  (docs/caravans-driving.md 10, the first unknown).
// ============================================================================
#include "protocol/wire/packed_character_move.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace aoc::net {

class CaravanDrive {
public:
    /// How the wagon handles: Caravan_TurnRate (BasicCaravan::kTurnRate). Its speeds are the client's own -- it predicts the wagon's move with them -- and the server reads the speed a driver shows
    /// (`top_forward_cm_per_second`, `top_backward_cm_per_second`) for the log, and applies none.
    struct Handling {
        double turn_rate_deg_per_second = 0;
    };

    /// The longest a move's interval counts for, in seconds: the wagon's movement component simulates at most
    /// ServerMaxSimulationTimeStep a step (0.5, Caravan_Base.json:113). A client that went quiet for longer does not turn
    /// the wagon for the whole pause.
    static constexpr double kLongestInterval = 0.5;

    /// A wagon standing at `location` facing `yaw_deg`, about to be driven.
    CaravanDrive(const std::array<double, 3>& location, double yaw_deg, const Handling& handling);

    /// The driver's next move: the wagon is where it says, it has turned for the interval since the move before it, and the
    /// step from the move before it is a speed.
    void apply(const aoc::wire::PackedCharacterMove& move);

    const std::array<double, 3>& location() const { return location_; }
    /// Degrees in [0, 360), growing to the right.
    double yaw_deg() const { return yaw_deg_; }
    /// The newest move's AoC input bits (aoc::wire::kMoveInput*): what the wagon's handle 67 tells its observers
    /// (CaravanService::step_relays).
    uint8_t input() const { return input_; }
    /// The newest move's timestamp, seconds on the driver's own clock (it restarts at possession): the wagon's handle 31
    /// to its observers, as retail's are (docs/caravans-driving.md 6.5). None before the first move.
    std::optional<double> stamp() const { return last_stamp_; }
    /// Moves applied.
    size_t moves() const { return moves_; }
    /// The fastest the wagon has been seen to go in the horizontal plane, in cm/s, over a step taken with only the forward
    /// (or only the backward) key held; zero until there was one.
    double top_forward_cm_per_second() const { return top_forward_; }
    double top_backward_cm_per_second() const { return top_backward_; }

private:
    Handling handling_;
    std::array<double, 3> location_;
    double yaw_deg_;
    uint8_t input_ = 0;
    size_t moves_ = 0;
    std::optional<double> last_stamp_;   // the newest move's timestamp, seconds on the client's clock
    double top_forward_ = 0, top_backward_ = 0;
};

}  // namespace aoc::net
