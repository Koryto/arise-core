#include "net/connection/inbound_packet_scratch.h"

namespace aoc::net {

InboundPacketScratch::InboundPacketScratch() {
    hist.reserve(kMaxHistoryWords);
    payload_bytes.reserve(256);
}

void InboundPacketScratch::reset_packet() noexcept {
    hist.clear();
    nmt_types.clear();
    server_moves.clear();
    position_moves.clear();
    elevator_rides.clear();
    ridden_moves.clear();
    reset_bunch();
}

void InboundPacketScratch::reset_bunch() noexcept {
    payload_bytes.clear();
    rpc_content_blocks.clear();
}

}  // namespace aoc::net
