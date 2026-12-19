#pragma once
// The passes of a held ability's loop that a release never reached.
//
// `aoc::abilities::repeat_held_loop` (abilities/repeated_landings.h) lays a
// held ability's loop out for every pass the longest hold allows, and the
// call site queues each landing of a further pass as a `PendingHit` with
// `looped` set and `released` at the moment that shot leaves. A release
// that comes first takes back what has not left yet: a shot already loosed
// still lands, one that would have left after the key came up does not.

#include <chrono>
#include <cstdint>
#include <string>

#include "net/connection/client_state.h"

namespace aoc::net {

/// Whether `hit` is a later pass of a held loop that has not left yet at
/// `now`: stamped `looped`, with its `released` still ahead. What a release
/// (`take_back_unreached`) and a cancel (`take_back_use`, use_cancel.h) both
/// take back.
inline bool unreached(const ClientState::PendingHit& hit, std::chrono::steady_clock::time_point now) {
    return hit.looped && hit.released > now;
}

/// Erases `cs`'s looped pending hits of `ability_id` whose `released` is
/// still ahead of now, and says how many in the log under `name`.
void take_back_unreached(ClientState& cs, uint64_t ability_id, const std::string& name);

}  // namespace aoc::net
