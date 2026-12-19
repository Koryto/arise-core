// The PacketInfo after the AoC custom field (net/connection/packet_info.h):
// where the first bunch bit of a data packet is.
//
// The packets are built bit by bit from the layout of UE5's
// UNetConnection::ReadPacketInfo (docs/ue5-packet-format-analysis.md,
// Scenario C) -- [bHasPacketInfoPayload], then only when it is set
// [JitterClockTimeMS:10][bHasServerFrameTime] and a server's [FrameTimeByte:8]
// -- rather than taken from a capture, because what is pinned here is that
// layout. tools/test_phase1_parser_packet_info.py holds the committed
// Emberspring revive capture to the same rule: all 21 client packets without
// PacketInfo end their bunches exactly at their content end read this way,
// and none do with the flag read on every packet, which is what the receive
// path and the relay did until the review of 825c5f9..28.
//
// For whoever edits this: the suite builds with -DNDEBUG, so <cassert>
// compiles to nothing. CHECK aborts in every build.
#include "net/connection/packet_info.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/ue5_primitives.h"
#include <cstdio>
#include <cstdlib>

#define CHECK(condition, message)                                             \
    do {                                                                      \
        if (!(condition)) {                                                   \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, message); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

namespace {

using aoc::net::PacketDirection;
using aoc::net::read_packet_info;
using aoc::protocol::emit::BunchWriter;

size_t size_of(const BunchWriter& bits) { return (bits.bit_pos() + 7) / 8; }

// A packet with no PacketInfo goes straight to its bunches: one bit, and the
// next one is the first bunch bit. The receive path used to take that bunch
// bit for bHasServerFrameTime, one bit late for everything after.
void a_client_packet_without_packet_info() {
    BunchWriter packet;
    packet.write_bit(0);        // bHasPacketInfoPayload
    packet.write_bit(1);        // the first bit of the first bunch: bControl
    packet.write_bits(0x5, 3);
    size_t off = 0;
    const auto info = read_packet_info(packet.data(), size_of(packet), off, PacketDirection::ClientToServer);
    CHECK(!info.present && !info.has_server_frame_time, "no payload, no frame-time flag");
    CHECK(off == 1, "the first bunch bit is the second bit of the PacketInfo");
    CHECK(ue5::read_bits(packet.data(), size_of(packet), off, 1) == 1, "and it is the bunch's own");
}

// The relay's case: a server packet without PacketInfo whose first bunch bit
// is 1. Read the old way that 1 was the flag and the next eight bits a
// FrameTimeByte, so the relay started its bunch walk nine bits late.
void a_server_packet_without_packet_info() {
    BunchWriter packet;
    packet.write_bit(0);
    packet.write_bit(1);
    packet.write_bits(0xA7, 8);
    size_t off = 0;
    const auto info = read_packet_info(packet.data(), size_of(packet), off, PacketDirection::ServerToClient);
    CHECK(!info.present && !info.has_server_frame_time && info.frame_time == 0, "nothing but the absent flag");
    CHECK(off == 1, "not ten bits in, where the old read left it");
}

// With the payload: the jitter clock, then the flag. A client never writes
// the FrameTimeByte after a set flag, so its first bunch bit follows at once.
void a_client_packet_with_packet_info() {
    BunchWriter packet;
    packet.write_bit(1);
    packet.write_bits(0x2A5, 10);   // JitterClockTimeMS
    packet.write_bit(1);            // bHasServerFrameTime
    packet.write_bit(1);            // bunch
    size_t off = 0;
    const auto info = read_packet_info(packet.data(), size_of(packet), off, PacketDirection::ClientToServer);
    CHECK(info.present && info.jitter_ms == 0x2A5, "the jitter clock");
    CHECK(info.has_server_frame_time && info.frame_time == 0, "the flag, and no byte after it from a client");
    CHECK(off == 12, "1 + 10 + 1 bits");
}

// A server's set flag is followed by the FrameTimeByte; a clear one is not.
void a_server_packet_with_packet_info() {
    {
        BunchWriter packet;
        packet.write_bit(1);
        packet.write_bits(0x015, 10);
        packet.write_bit(1);
        packet.write_bits(0xC3, 8);     // FrameTimeByte
        size_t off = 0;
        const auto info = read_packet_info(packet.data(), size_of(packet), off, PacketDirection::ServerToClient);
        CHECK(info.present && info.jitter_ms == 0x015 && info.has_server_frame_time, "payload and flag");
        CHECK(info.frame_time == 0xC3, "the FrameTimeByte");
        CHECK(off == 20, "1 + 10 + 1 + 8 bits");
    }
    {
        BunchWriter packet;
        packet.write_bit(1);
        packet.write_bits(0x3FF, 10);
        packet.write_bit(0);
        packet.write_bits(0xFF, 8);     // bunch bits, not a FrameTimeByte
        size_t off = 0;
        const auto info = read_packet_info(packet.data(), size_of(packet), off, PacketDirection::ServerToClient);
        CHECK(info.present && info.jitter_ms == 0x3FF && !info.has_server_frame_time, "payload, no flag");
        CHECK(info.frame_time == 0 && off == 12, "no byte after a clear flag");
    }
}

}  // namespace

int main() {
    a_client_packet_without_packet_info();
    a_server_packet_without_packet_info();
    a_client_packet_with_packet_info();
    a_server_packet_with_packet_info();
    std::puts("test_packet_info: all passed");
    return 0;
}
