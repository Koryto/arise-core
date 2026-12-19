// Holds the bodies moved out of packet_info.h.
// The header's own file comment explains the thing.
#include "net/connection/packet_info.h"

namespace aoc::net {

PacketInfo read_packet_info(const uint8_t* data, size_t len, size_t& off, PacketDirection from) {
    PacketInfo info;
    info.present = ue5::read_bits(data, len, off, 1) != 0;
    if (!info.present) return info;
    info.jitter_ms = static_cast<uint16_t>(ue5::read_bits(data, len, off, 10));
    info.has_server_frame_time = ue5::read_bits(data, len, off, 1) != 0;
    if (info.has_server_frame_time && from == PacketDirection::ServerToClient)
        info.frame_time = static_cast<uint8_t>(ue5::read_bits(data, len, off, 8));
    return info;
}

}  // namespace aoc::net
