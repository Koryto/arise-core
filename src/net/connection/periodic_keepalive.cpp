// Holds the bodies moved out of periodic_keepalive.h.
// The header's own file comment explains the thing.
#include "net/connection/periodic_keepalive.h"

namespace aoc::net {

bool keepalive_due(const ClientState& cs, bool replay_active,
                   std::chrono::steady_clock::time_point now) {
    if (cs.phase < ClientState::HANDSHAKE_COMPLETE) return false;

    const auto interval = (cs.nmt_state >= 4) ? std::chrono::milliseconds(200)
                                              : std::chrono::milliseconds(500);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        now - cs.last_keepalive_sent);
    if (elapsed < interval) return false;

    const bool active_send = (cs.bootstrap_active || replay_active) &&
                             cs.phase == ClientState::CONNECTED;
    return !active_send;
}

}  // namespace aoc::net
