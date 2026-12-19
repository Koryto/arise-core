#include "net/connection/world_traffic_window.h"

namespace aoc::net {

bool world_traffic_has_room(uint16_t out_seq, uint16_t out_ack_seq) {
    return ReliableResend::difference(out_seq, out_ack_seq) < kWorldTrafficWindow;
}

}  // namespace aoc::net
