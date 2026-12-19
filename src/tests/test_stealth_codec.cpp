// StealthInfo.bInStealth against the retail rogue captures
// (protocol/emit/stealth_codec.h), and the reliable bunch that carries it.
//
// The block is 28 bits, which makes it the first thing to go out through
// ReliableActorFragments under 32 data bits -- where the client's
// SerializeInt(8224) reads BunchDataBits in fourteen bits, not thirteen. A
// fixed 13 made the client take the payload's first bit as the length's
// 14th and drop the connection on the overflow; it broke the pawn channel on
// 2026-09-21 (docs/bunch-header-data-bits.md). This check came from the
// playtest line's test_outgoing_bunch_scan, whose scanner is gone in favour
// of net/connection/outgoing_chseq_scanner.h (test_outgoing_chseq_scanner
// keeps the rest of it).
#include "protocol/emit/reliable_actor_fragments.h"
#include "protocol/emit/stealth_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::ReliableActorFragments;
using aoc::protocol::emit::StealthCodec;

static std::vector<uint8_t> bytes(const BunchWriter& writer) {
    return std::vector<uint8_t>(writer.data(), writer.data() + (writer.bit_pos() + 7) / 8);
}

int main() {
    // aoc_rogue_skill_stealth and aoc_rogue_skill_stealth_soothi: 18 bits.
    const auto on = StealthCodec::payload(true);
    assert(on.bit_pos() == 18);
    assert((bytes(on) == std::vector<uint8_t>{0x08, 0x03, 0x00}));

    // aoc_rogue_skill_thump, _trash, _shadow_cascade, _sleep_dart,
    // _feint_devious and _grappling_hook.
    const auto off = StealthCodec::payload(false);
    assert(off.bit_pos() == 18);
    assert((bytes(off) == std::vector<uint8_t>{0x08, 0x01, 0x00}));

    // The block around it: two flag bits and the payload length.
    const auto block = StealthCodec::block(true);
    assert(block.bit_pos() == 2 + 8 + 18);

    // The stealth flag is 28 bits: under 32, so its length is fourteen bits.
    // Read it the way the client does: the header fields in order, then
    // SerializeInt(8224) for the length, which must come out as 28 and
    // leave exactly the payload behind.
    {
        const auto small = ReliableActorFragments::encode(block, 19, 530);
        assert(small.size() == 1);
        const auto& bunch = small.front();
        size_t at = 0;
        const uint8_t* data = bunch.data();
        const size_t len = (bunch.bit_pos() + 7) / 8;
        assert(::ue5::read_bits(data, len, at, 3) == 0b100);           // control, paused, reliable
        assert(::ue5::read_sip(data, len, at) == 19);
        assert(::ue5::read_bits(data, len, at, 3) == 0);               // exports, guids, partial
        assert(::ue5::read_bits(data, len, at, 10) == 530);
        assert(::ue5::read_bits(data, len, at, 1) == 1);               // ChName hardcoded
        assert(::ue5::read_sip(data, len, at) == 102);
        const size_t length_at = at;
        assert(::ue5::read_bunch_data_bits(data, len, at) == 28);
        assert(at - length_at == 14);
        assert(at + 28 == bunch.bit_pos());
    }

    std::cout << "stealth: both captured payloads rebuilt, the block's length read back in 14 bits\n";
    return 0;
}
