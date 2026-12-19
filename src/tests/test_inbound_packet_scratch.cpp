#include "net/connection/inbound_packet_scratch.h"

#include <cassert>
#include <iostream>

int main() {
    aoc::net::InboundPacketScratch scratch;

    // Pre-reserved capacities are ready before the first packet.
    assert(scratch.hist.capacity() >= aoc::net::InboundPacketScratch::kMaxHistoryWords);
    assert(scratch.payload_bytes.capacity() >= 256);

    // Populate packet and bunch containers.
    scratch.hist.resize(8, 0x12345678u);
    scratch.nmt_types.push_back(1);
    scratch.server_moves.push_back({42u, 19u});
    scratch.position_moves.emplace_back();
    scratch.elevator_rides.emplace_back();
    scratch.ridden_moves.emplace_back();
    scratch.payload_bytes.assign(128, 0xABu);
    scratch.rpc_content_blocks.push_back({7u, 64u, 10u, 20u});

    const size_t hist_cap = scratch.hist.capacity();
    const size_t bytes_cap = scratch.payload_bytes.capacity();

    // reset_bunch clears only per-bunch buffers, leaving packet buffers intact.
    scratch.reset_bunch();
    assert(scratch.payload_bytes.empty() && scratch.payload_bytes.capacity() == bytes_cap);
    assert(scratch.rpc_content_blocks.empty());
    assert(scratch.hist.size() == 8 && scratch.nmt_types.size() == 1 && scratch.server_moves.size() == 1);

    // reset_packet clears everything while preserving allocated capacities.
    scratch.reset_packet();
    assert(scratch.hist.empty() && scratch.hist.capacity() == hist_cap);
    assert(scratch.nmt_types.empty() && scratch.server_moves.empty());
    assert(scratch.position_moves.empty() && scratch.elevator_rides.empty() && scratch.ridden_moves.empty());
    assert(scratch.payload_bytes.empty() && scratch.rpc_content_blocks.empty());

    std::cout << "test_inbound_packet_scratch: all passed\n";
    return 0;
}
