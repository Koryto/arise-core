#pragma once
// Reusable per-packet and per-bunch scratch storage for `GameServer::handle_game_data`
// and `GameServer::try_parse_bunch`.
//
// Eliminates 7+ heap vector allocations per inbound datagram (~4,100 datagrams/s at 129
// players) by reusing cleared vectors and a fixed 16-word inline history buffer across
// packets handled sequentially on the tick thread.

#include "protocol/wire/packed_character_move.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace aoc::net {

/// Timestamp + channel recorded for each ServerMove observed inside an inbound packet.
struct InboundServerMoveSeen {
    uint64_t ts = 0;
    uint32_t channel = 0;
};

/// Decoded reliable RPC content-block frame on the controller channel.
struct InboundRpcContentBlock {
    uint32_t handle = 0;
    uint64_t payload_bits = 0;
    size_t block_bit_start = 0;
    size_t payload_bit_start = 0;
};

/// Reusable scratch buffers for inbound packet/bunch parsing.
class InboundPacketScratch final {
public:
    /// UE5 FNetPacketNotify encodes `hist_count = (packed & 0x0F) + 1`, so at most 16 words.
    static constexpr size_t kMaxHistoryWords = 16;

    InboundPacketScratch();

    /// Clears all per-packet and per-bunch containers while retaining allocated capacity.
    void reset_packet() noexcept;

    /// Clears only per-bunch containers while retaining allocated capacity.
    void reset_bunch() noexcept;

    std::vector<uint32_t> hist;
    std::vector<int> nmt_types;
    std::vector<InboundServerMoveSeen> server_moves;
    std::vector<aoc::wire::PackedCharacterMove> position_moves;
    std::vector<aoc::wire::PackedCharacterMove> elevator_rides;
    std::vector<aoc::wire::PackedCharacterMove> ridden_moves;

    // Per-bunch scratch reused across bunches within a packet.
    std::vector<uint8_t> payload_bytes;
    std::vector<InboundRpcContentBlock> rpc_content_blocks;
};

}  // namespace aoc::net
