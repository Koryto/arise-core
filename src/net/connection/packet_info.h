#pragma once
// The PacketInfo that follows the AoC custom field in every data packet, as
// UE5's UNetConnection::ReadPacketInfo reads it
// (docs/ue5-packet-format-analysis.md, Scenario C):
//
//   [bHasPacketInfoPayload]                       and, only when it is 1:
//   [JitterClockTimeMS, 10 bits][bHasServerFrameTime]
//   [FrameTimeByte, 8 bits]      -- from a server only, after a set flag
//
// A packet without the payload -- the second and later packets a client sends
// in one frame -- goes straight to its bunches. The receive path and the relay
// used to take the frame-time flag on every packet, so every bunch of such a
// packet was read one bit late (nine on a server packet whose first bunch bit
// was 1): its NMT type, its moves and its RPCs came out as garbage. Read this
// way, all 21 client packets without PacketInfo in the Emberspring revive
// capture end exactly at their content end, and none read the old way
// (tools/test_phase1_parser_packet_info.py holds the capture to the same rule).
//
// One function so every reader keeps the one rule -- the receive path, the
// relay and the packet parser (protocol/wire/packet_parser.cpp), which kept a
// copy of its own and had to be corrected apart -- and so a test can hold it:
// the first two live inside GameServer, which no test constructs.
#include "protocol/wire/ue5_primitives.h"

#include <cstddef>
#include <cstdint>

namespace aoc::net {

struct PacketInfo {
    bool present = false;              // bHasPacketInfoPayload
    uint16_t jitter_ms = 0;            // JitterClockTimeMS
    bool has_server_frame_time = false;
    uint8_t frame_time = 0;            // FrameTimeByte; a client never writes one
};

enum class PacketDirection { ClientToServer, ServerToClient };

/// Reads the PacketInfo at `off` and leaves `off` on the first bunch bit.
/// Bits past `len` read as zero, as ue5::read_bits reads them for every other
/// field of the header; the caller compares `off` with its own bit count.
PacketInfo read_packet_info(const uint8_t* data, size_t len, size_t& off, PacketDirection from);

}  // namespace aoc::net
