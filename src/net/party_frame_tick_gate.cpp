#include "net/party_frame_tick_gate.h"

namespace aoc::net {

bool PartyFrameTickGate::can_skip(const Inputs& in) noexcept {
    if (in.force || !in.party_shown || in.has_refused_send) return false;
    if (!in.live_topology_rev || !in.shown_topology_rev) return false;
    if (*in.live_topology_rev != *in.shown_topology_rev) return false;
    if (in.now - in.member_stats_at >= in.member_stats_every) return false;
    if (!in.stats_replace) {
        if (in.now - in.stats_at >= in.stats_every) return false;
        if (in.now - in.place_at >= in.place_every) return false;
    }
    return true;
}

}  // namespace aoc::net
