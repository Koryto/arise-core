// world/volume_hold.cpp -- see volume_hold.h.
#include "world/volume_hold.h"

#include "world/restricted_volumes.h"

namespace aoc::world {

namespace {

double distance_squared(const std::array<double, 3>& a, const std::array<double, 3>& b) {
    const double dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return dx * dx + dy * dy + dz * dz;
}

} // namespace

VolumeHold::Answer VolumeHold::ask(const RestrictedVolumes& volumes, const std::optional<std::array<double, 3>>& placed,
                                   const std::array<double, 3>& to, bool no_clip, uint64_t drop_epoch) {
    // Both are about the move being asked, so they are spent whatever the answer is: a datagram lost, or a teleport not taken, makes the start of
    // THIS move unknown and no later one.
    const bool lost_datagrams = seen_epoch_ && *seen_epoch_ != drop_epoch;
    seen_epoch_ = drop_epoch;
    const bool start_unknown = lost_datagrams || place_not_taken_;
    place_not_taken_ = false;

    if (no_clip || !placed) {   // a GM walking through the world, a player the server has not placed: nothing to hold them at
        held_.reset();
        return {};
    }
    if (start_unknown) {
        // Where the move starts is not known, so the line from `placed` is not its path: only where it ends can be judged, and what a hold
        // measured from `placed` is not the start of this move either. A player the server placed INSIDE the box keeps the way out open
        // (RestrictedVolume::contains(`placed`), as `RestrictedVolumes::refuses` skips a box the move starts in).
        held_.reset();
        if (const auto* volume = volumes.refuses_arrival(to); volume && !volume->contains(*placed)) {
            held_ = *placed;
            return {volume, true};
        }
        return {};
    }
    if (const auto* volume = volumes.refuses(*placed, to)) {
        held_ = *placed;
        return {volume, true};
    }
    // A refusal stands: the player has not been seen back within a step of the place it holds them at. Not for a hold the server has left behind by
    // placing the player somewhere else.
    if (held_ && *held_ == *placed && distance_squared(*placed, to) > kStepCm * kStepCm) return {nullptr, true};
    held_.reset();
    return {};
}

} // namespace aoc::world
