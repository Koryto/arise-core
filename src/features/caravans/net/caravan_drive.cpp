// ============================================================================
//  features/caravans/net/caravan_drive.cpp -- see caravan_drive.h and docs/caravans.md (M7.2 "as built").
// ============================================================================
#include "features/caravans/net/caravan_drive.h"

#include "features/caravans/net/caravan_util.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace aoc::net {

CaravanDrive::CaravanDrive(const std::array<double, 3>& location, double yaw_deg, const Handling& handling)
    : handling_(handling), location_(location), yaw_deg_(caravan_util::wrapped_degrees(yaw_deg)) {}

void CaravanDrive::apply(const aoc::wire::PackedCharacterMove& move) {
    const double stamp = std::bit_cast<float>(move.timestamp_bits);
    // The interval this move's input held for: the client's clock since the move before it. A stamp that did not advance (a
    // repeated move, a client whose clock restarted) turns nothing.
    double interval = 0;
    if (last_stamp_ && stamp > *last_stamp_) interval = stamp - *last_stamp_;

    const bool right = (move.input & aoc::wire::kMoveInputRight) != 0;
    const bool left = (move.input & aoc::wire::kMoveInputLeft) != 0;
    const int turn = (right ? 1 : 0) - (left ? 1 : 0);
    const double turned = turn * handling_.turn_rate_deg_per_second * std::min(interval, kLongestInterval);
    yaw_deg_ = caravan_util::wrapped_degrees(yaw_deg_ + turned);

    // A speed is only read off two moves that follow each other closely, and only while the wagon was told to go one way.
    if (moves_ > 0 && interval > 0 && interval <= kLongestInterval) {
        const double step = std::hypot(move.location[0] - location_[0], move.location[1] - location_[1]) / interval;
        const bool forward = (move.input & aoc::wire::kMoveInputForward) != 0;
        const bool backward = (move.input & aoc::wire::kMoveInputBackward) != 0;
        if (forward && !backward) top_forward_ = std::max(top_forward_, step);
        if (backward && !forward) top_backward_ = std::max(top_backward_, step);
    }

    location_ = move.location;
    input_ = move.input;
    last_stamp_ = stamp;
    ++moves_;
}

}  // namespace aoc::net
