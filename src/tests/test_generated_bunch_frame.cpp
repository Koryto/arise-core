// aoc::net::frame_generated_bunch (net/connection/outgoing_packet.h) frames one generated bunch (net/bunch_generator.h; GameServer::send_generated_bunch,
// replay mode) into a packet: frame_bunch's packet open, the bunch header, the payload, frame_bunch's packet close. Ground truth for the header:
// BunchDataBits is SerializeInt(bits, MaxPacket * 8), 14 bits for a bunch of 0-31 data bits and 13 bits from 32 on (docs/bunch-header-data-bits.md:21-22,
// protocol/wire/ue5_primitives.h:101-107). The first bunch below is the one config/generated_channels.json ships (channel 119, 31 bits, payload 56 61 08 00):
// written with a fixed 13-bit field, the client's reader takes the payload's first bit as the field's fourteenth and reads the payload one bit late.
// A bunch whose packet does not fit the buffer is refused without spending a sequence number.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/connection/outgoing_packet.h"

#include "net/bunch_generator.h"
#include "net/connection/client_state.h"
#include "protocol/wire/ue5_primitives.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <utility>
#include <vector>

namespace {

aoc::GeneratedBunch bunch(uint32_t channel, std::vector<uint8_t> payload, uint32_t bits) {
    aoc::GeneratedBunch gb;
    gb.channel = channel;
    gb.payload = std::move(payload);
    gb.bit_count = bits;
    return gb;
}

// The bits a packet on a fresh connection carries before its bunch: frame_bunch's packet open, measured by framing an empty bunch,
// which ends with the sentinel and the termination bit. (aoc::net::kPacketPrefixBits is the most a prefix can take, not this one.)
size_t prefix_bits() {
    ClientState cs;
    uint8_t buf[64] = {};
    const auto empty = aoc::net::frame_bunch(buf, sizeof(buf), cs, nullptr, 0);
    return ue5::strip_termination(buf, empty.length) - 1;
}

// Reads the bunch back out of a framed packet the way the client does, and checks every header field, every payload bit,
// the AoC sentinel bit and that the termination bit comes right after it.
void reads_back(const uint8_t* buf, size_t len, const aoc::GeneratedBunch& gb, size_t prefix) {
    size_t off = prefix;
    assert(ue5::read_bits(buf, len, off, 1) == 0);                                          // bControl
    assert(ue5::read_bits(buf, len, off, 1) == (gb.b_is_replication_paused ? 1u : 0u));    // bIsReplicationPaused
    assert(ue5::read_bits(buf, len, off, 1) == 0);                                          // bReliable
    assert(ue5::read_sip(buf, len, off) == gb.channel);                                     // ChIndex
    assert(ue5::read_bits(buf, len, off, 1) == 0);                                          // bHasExports
    assert(ue5::read_bits(buf, len, off, 1) == 0);                                          // bHasMustMap
    assert(ue5::read_bits(buf, len, off, 1) == 0);                                          // bPartial
    assert(ue5::read_bunch_data_bits(buf, len, off) == gb.bit_count);
    for (uint32_t i = 0; i < gb.bit_count; ++i)
        assert(ue5::read_bits(buf, len, off, 1) == ((gb.payload[i >> 3] >> (i & 7)) & 1u));
    assert(ue5::read_bits(buf, len, off, 1) == 1);                                          // the AoC sentinel bit
    assert(ue5::strip_termination(buf, len) == off);                                        // the termination bit next
}

}  // namespace

int main() {
    // BunchDataBits' own width, independent of any byte rounding the packet length might hide (found weak in
    // /review, 2026-10-01: the byte-length assert alone cannot tell 13 bits from 14 apart).
    assert(ue5::bunch_data_bits_width(31) == 14);
    assert(ue5::bunch_data_bits_width(32) == 13);

    const size_t prefix = prefix_bits();

    // The shipped entry: 31 bits on channel 119 (config/generated_channels.json:11-15). Its BunchDataBits takes 14 bits:
    // prefix + 3 + ChIndex 8 + 3 + BunchDataBits 14 + payload 31 + sentinel 1 + termination 1.
    {
        ClientState cs;
        cs.out_seq = 100;
        const auto gb = bunch(119, {0x56, 0x61, 0x08, 0x00}, 31);
        uint8_t buf[512] = {};
        const auto packet = aoc::net::frame_generated_bunch(buf, sizeof(buf), cs, gb);
        assert(packet.length == (prefix + 3 + 8 + 3 + 14 + 31 + 2 + 7) / 8);
        assert(packet.sequence == 100);
        assert(cs.out_seq == 101);
        reads_back(buf, packet.length, gb, prefix);
    }

    // From 32 data bits the field is 13 bits wide.
    {
        ClientState cs;
        const auto gb = bunch(119, {0x01, 0x02, 0x03, 0x04, 0x05}, 40);
        uint8_t buf[512] = {};
        const auto packet = aoc::net::frame_generated_bunch(buf, sizeof(buf), cs, gb);
        reads_back(buf, packet.length, gb, prefix);
    }

    // The largest bunch one 512-byte packet holds: prefix + 3 + 8 + 3 + 13 + payload + sentinel + termination = 4096 bits.
    const uint32_t largest = static_cast<uint32_t>(512 * 8 - prefix - (3 + 8 + 3 + 13) - 2);
    {
        ClientState cs;
        const auto gb = bunch(119, std::vector<uint8_t>((largest + 8) / 8, 0x5A), largest);
        uint8_t buf[512] = {};
        const auto packet = aoc::net::frame_generated_bunch(buf, sizeof(buf), cs, gb);
        assert(packet.length == 512);
        reads_back(buf, packet.length, gb, prefix);
    }

    // One bit more does not fit: refused, and no sequence number is spent on it.
    {
        ClientState cs;
        cs.out_seq = 7;
        const auto gb = bunch(119, std::vector<uint8_t>((largest + 8) / 8, 0x5A), largest + 1);
        uint8_t buf[512] = {};
        const auto packet = aoc::net::frame_generated_bunch(buf, sizeof(buf), cs, gb);
        assert(packet.length == 0);
        assert(cs.out_seq == 7);
    }

    std::cout << "generated bunch frame checks passed\n";
}
