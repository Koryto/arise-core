// write_sc_packet_prefix: the 38-bit outer layer, the FNetPacketNotify packed
// header with its history words, and the optional AoC custom field, each
// field's exact width, mask and bit offset traced from the writer and read
// back with ue5::read_bits.
#include "net/connection/sc_packet_prefix.h"

#include "protocol/wire/ue5_primitives.h"

#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

// ── The layout the header's own comment states ─────────────────────────────
//   Outer layer (38 bits): magic_header(32) + session_id(2) + client_id_bits(3)
//   + handshake_bit(1).  FNetPacketNotify packed header (32) + hist_word_count
//   history words of 32, then ClientState::CUSTOM_FIELD_BYTES x 8 bits when
//   cs.custom_field_captured.
constexpr size_t kOuterBits   = 32 + 2 + 3 + 1;   // 38
constexpr size_t kNotifyBits  = 32;
constexpr int    kHistBits    = 32;                // one 0xFFFFFFFF per word
constexpr size_t kCustomBits  = 6 * 8;             // CUSTOM_FIELD_BYTES == 6

constexpr uint32_t kSeqMask  = 0x3FFF;   // (hist_word_count - 1) & 0x0F below
constexpr uint32_t kHistMask = 0x0F;

uint32_t packed_of(uint16_t out_seq, uint16_t in_ack, uint16_t hist_word_count) {
    const uint16_t hwc = hist_word_count < 1 ? 1 : hist_word_count;
    return (static_cast<uint32_t>(out_seq & kSeqMask) << 18) |
           (static_cast<uint32_t>(in_ack & kSeqMask) <<  4) |
           static_cast<uint32_t>((hwc - 1) & kHistMask);
}

uint32_t read_u32(const uint8_t* buf, size_t len, size_t at, int bits) {
    size_t off = at;
    return static_cast<uint32_t>(ue5::read_bits(buf, len, off, bits));
}

// ── The outer layer: four fields, four widths, one bit each ─────────────────

void outer_layer_is_38_bits_of_four_fields() {
    ClientState cs;
    cs.magic_header   = 0xDEADBEEFu;
    cs.session_id     = 3;   // both bits set: 0b11
    cs.client_id_bits = 5;   // all three:  0b101
    cs.custom_field_captured = false;

    // 0xAA above 0x55 so that every field's bits are distinguishable: the
    // high bit of a byte is 1 in the fill and the low bit is 0, so a field
    // that lands in the wrong place cannot read back as the right value.
    uint8_t buf[64];
    for (const bool handshake : {false, true}) {
        std::memset(buf, 0xAA, sizeof(buf));   // so untouched bits are visible
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, handshake);

        // 38 bits written here, then the 32-bit packed header, then one
        // 32-bit history word, and nothing more: the custom field is off.
        assert(off == kOuterBits + kNotifyBits + kHistBits);
        assert(off == 102);
        // The history word really is one 32-bit word: the packed header ends
        // at bit 70 and the word runs from there to the end of the packet.
        assert(off - 70 == kHistBits);
        assert(off - 70 == 32u);

        size_t at = 0;
        assert(ue5::read_bits(buf, sizeof(buf), at, 32) == 0xDEADBEEFu);
        assert(ue5::read_bits(buf, sizeof(buf), at,  2) == 3u);
        assert(ue5::read_bits(buf, sizeof(buf), at,  3) == 5u);
        assert(ue5::read_bits(buf, sizeof(buf), at,  1) == (handshake ? 1u : 0u));
        assert(at == kOuterBits);

        // The handshake bit is bit 37, and is always written: a false flag
        // clears the bit rather than leaving the 0xAA that was there.
        assert(ue5::read_bits_at(buf, sizeof(buf), 37, 1) == (handshake ? 1u : 0u));
        assert(((buf[4] & 0x20) != 0) == handshake);
        // The packed header starts at bit 38 and holds the sequences.
        assert(read_u32(buf, sizeof(buf), 38, 32) == packed_of(cs.out_seq, cs.in_ack_seq, 1));
        // ... and the one history word after it is all ones: a fresh connection has missed nothing.
        assert(read_u32(buf, sizeof(buf), 70, 32) == 0xFFFFFFFFu);
    }

    // 102 bits is 12 bytes and 6 bits: bits 102.. are still the 0xAA fill.
    assert((buf[12] & 0xC0) == (0xAA & 0xC0));
    assert((buf[12] & 0xC0) != 0);
}

// Narrow fields take their low bits and nothing else: the writer hands the
// whole field to write_bits and lets the bit count do the masking.
void narrow_fields_are_masked_to_their_widths() {
    ClientState cs;
    cs.magic_header   = 0xFFFFFFFFu;   // all 32 bits must survive
    cs.session_id     = 0xFDu;         // 0b11111101 -> 0b01
    cs.client_id_bits = 0xFDu;         // 0b11111101 -> 0b101
    cs.out_seq        = 0;
    cs.in_ack_seq     = 0;

    uint8_t buf[64];
    std::memset(buf, 0, sizeof(buf));
    size_t off = 0;
    write_sc_packet_prefix(buf, sizeof(buf), off, cs, false);

    size_t at = 0;
    assert(ue5::read_bits(buf, sizeof(buf), at, 32) == 0xFFFFFFFFu);
    assert(ue5::read_bits(buf, sizeof(buf), at,  2) == 1u);
    assert(ue5::read_bits(buf, sizeof(buf), at,  3) == 5u);
    assert(ue5::read_bits(buf, sizeof(buf), at,  1) == 0u);

    // Offsets are fixed by the widths, not by the values: 32, 34, 37, 38.
    assert(read_u32(buf, sizeof(buf), 32, 2) == 1u);
    assert(read_u32(buf, sizeof(buf), 34, 3) == 5u);
    assert(ue5::read_bits_at(buf, sizeof(buf), 37, 1) == 0u);
}

// The prefix is appended at whatever offset the caller already has: it never
// resets `off` and never assumes a byte boundary.
void prefix_appends_at_the_callers_offset() {
    ClientState cs;
    cs.magic_header   = 0x01020304u;
    cs.session_id     = 1;
    cs.client_id_bits = 2;
    cs.out_seq        = 7;
    cs.in_ack_seq     = 9;

    // Five bits of the caller's own prefix survive, and the prefix lands on
    // top of the caller's offset rather than resetting it.
    uint8_t buf[64];
    std::memset(buf, 0xAA, sizeof(buf));
    size_t off = 5;
    write_sc_packet_prefix(buf, sizeof(buf), off, cs, true);

    assert(off == 5 + 102);
    assert(read_u32(buf, sizeof(buf), 0, 5) == (0xAA & 0x1F));

    size_t at = 5;
    assert(ue5::read_bits(buf, sizeof(buf), at, 32) == 0x01020304u);
    assert(ue5::read_bits(buf, sizeof(buf), at,  2) == 1u);
    assert(ue5::read_bits(buf, sizeof(buf), at,  3) == 2u);
    assert(ue5::read_bits(buf, sizeof(buf), at,  1) == 1u);
    assert(at == 43);
    assert(read_u32(buf, sizeof(buf), 43, 32) == packed_of(7, 9, 1));
    // 7 << 18 | 9 << 4, with the history nibble at zero.
    assert(packed_of(7, 9, 1) == 0x001C0090u);
}

// ── The packed FNetPacketNotify header ─────────────────────────────────────
// out_seq in bits 18..31, in_ack_seq in bits 4..17, (hist_word_count - 1) in
// bits 0..3, all masked to 14 / 14 / 4 bits.

void packed_header_places_each_field_where_the_writer_says() {
    struct Case { uint16_t out_seq, in_ack; uint16_t hwc; uint32_t expect; };
    const Case cases[] = {
        {0,      0,      1, 0x00000000u},
        {1,      0,      1, 0x00040000u},   // out_seq sits 18 bits up
        {0,      1,      1, 0x00000010u},   // in_ack sits 4 bits up
        {1,      1,      2, 0x00040011u},   // two history words, so nibble 1
        {5,      9,      3, 0x00140092u},   // 5<<18 | 9<<4 | 2
        {0x3FFF, 0x3FFF, 16, 0xFFFFFFFFu},  // every field at its maximum
    };

    for (const auto& c : cases) {
        ClientState cs;
        cs.magic_header   = 0xA5A5A5A5u;
        cs.session_id     = 0;
        cs.client_id_bits = 0;
        cs.out_seq        = c.out_seq;
        cs.in_ack_seq     = c.in_ack;

        std::vector<uint8_t> buf((38 + 32 + 32u * c.hwc) / 8 + 2, 0);
        size_t off = 0;
        write_sc_packet_prefix(buf.data(), buf.size(), off, cs, false, c.hwc);

        assert(off == 38 + 32 + 32u * c.hwc);
        const uint32_t packed = read_u32(buf.data(), buf.size(), 38, 32);
        assert(packed == c.expect);
        assert(packed == packed_of(c.out_seq, c.in_ack, c.hwc));

        // Each field read back out of its own slice of the same 32 bits.
        assert((packed >> 18) == (c.out_seq & kSeqMask));
        assert(((packed >> 4) & kSeqMask) == (c.in_ack & kSeqMask));
        assert((packed & kHistMask) == ((c.hwc - 1) & kHistMask));
    }
}

// Both sequence numbers are 14 bits wide (SEQ_MASK in client_state.h), so
// anything past bit 13 of either is dropped rather than folded in.
void sequence_numbers_are_masked_to_14_bits() {
    const struct { uint16_t out_seq, in_ack; uint32_t expect; } cases[] = {
        {0x4005, 0,       0x00140000u},  // bit 14 of out_seq dropped
        {0,      0x4009,  0x00000090u},  // bit 14 of in_ack dropped
        {0xFFFF, 0xFFFF,  0xFFFFFFF0u},  // both saturate at 0x3FFF, nibble 0
        {0x8000, 0x0001,  0x00000010u},  // 0x8000 & 0x3FFF == 0
    };

    for (const auto& c : cases) {
        ClientState cs;
        cs.out_seq    = c.out_seq;
        cs.in_ack_seq = c.in_ack;

        uint8_t buf[32];
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == c.expect);
        assert(packed == packed_of(c.out_seq, c.in_ack, 1));
        // The dropped bits are dropped, not folded into the field above it:
        // out_seq reads back as its own low 14 bits and no more.
        assert((packed >> 18) == (c.out_seq & kSeqMask));
        assert(((packed >> 4) & kSeqMask) == (c.in_ack & kSeqMask));
        // The two fields never share a bit: out_seq occupies bits 18..31 and
        // in_ack_seq bits 4..17, so the two field masks 0xFFFC0000 (bits
        // 18..31) and 0x0003FFF0 (bits 4..17) are disjoint and, between them,
        // leave only the low four bits for the history nibble. Each masked
        // half is therefore exactly its own field and nothing else -- which
        // is only true if the shifts are 18 and 4, not 16 and 4.
        assert((packed & 0xFFFC0000u) == (static_cast<uint32_t>(c.out_seq & kSeqMask) << 18));
        assert((packed & 0x0003FFF0u) == (static_cast<uint32_t>(c.in_ack & kSeqMask) << 4));
        assert((packed & 0x0000000Fu) == 0u);   // nibble: one history word
        // The three field masks together are 0xFFFFFFFF, so the two masked
        // reads above already account for every bit: no sequence bit spilled
        // below bit 4 or above bit 31, and the nibble is all that is left.
        assert((static_cast<uint32_t>(c.out_seq & kSeqMask) << 18 |
                static_cast<uint32_t>(c.in_ack & kSeqMask) << 4) == c.expect);
        assert(packed_of(c.out_seq, c.in_ack, 1) == c.expect);
    }
}

// ── hist_word_count ────────────────────────────────────────────────────────
// Default 1, 0 clamped up to 1, N words of 0xFFFFFFFF, and the count that
// reaches the packed header is N - 1 in four bits.

void history_word_count_from_zero_to_many() {
    ClientState cs;
    cs.out_seq    = 3;
    cs.in_ack_seq = 4;

    // 0 is clamped to 1: byte-for-byte what an explicit 1 produces.
    uint8_t zero_buf[64], one_buf[64];
    std::memset(zero_buf, 0, sizeof(zero_buf));
    std::memset(one_buf, 0, sizeof(one_buf));
    size_t zero_off = 0, one_off = 0;
    write_sc_packet_prefix(zero_buf, sizeof(zero_buf), zero_off, cs, false, 0);
    write_sc_packet_prefix(one_buf,  sizeof(one_buf),  one_off,  cs, false, 1);
    assert(zero_off == one_off);
    assert(zero_off == 102);
    assert(std::memcmp(zero_buf, one_buf, sizeof(zero_buf)) == 0);

    // The default argument is 1, not 0 and not 2.
    uint8_t def_buf[64];
    std::memset(def_buf, 0, sizeof(def_buf));
    size_t def_off = 0;
    write_sc_packet_prefix(def_buf, sizeof(def_buf), def_off, cs, false);
    assert(def_off == 102);
    assert(std::memcmp(def_buf, one_buf, sizeof(def_buf)) == 0);

    // N words, each all ones, in order, and the nibble counts them from zero.
    for (uint16_t hwc : {uint16_t{2}, uint16_t{3}, uint16_t{15}, uint16_t{16}, uint16_t{17}}) {
        std::vector<uint8_t> buf((38 + 32 + 32u * hwc) / 8 + 2, 0);
        size_t off = 0;
        write_sc_packet_prefix(buf.data(), buf.size(), off, cs, false, hwc);
        assert(off == 38 + 32 + 32u * hwc);

        const uint32_t packed = read_u32(buf.data(), buf.size(), 38, 32);
        assert((packed & kHistMask) == ((hwc - 1) & kHistMask));
        for (uint16_t w = 0; w < hwc; ++w)
            assert(read_u32(buf.data(), buf.size(), 70 + 32u * w, 32) == 0xFFFFFFFFu);
        // One word past the end is not part of this packet: the buffer is
        // zeroed and only hwc words were written.
        assert(read_u32(buf.data(), buf.size(), 70 + 32u * hwc, 32) == 0u);
    }

    // hwc and hwc + 16 land on the same four-bit nibble (the count is masked
    // with 0x0F) even though they write very different numbers of words, and
    // the shorter one's word region is the longer one's midpoint.
    {
        const uint16_t pairs[][2] = {{1, 17}, {2, 18}, {15, 31}, {16, 32}};
        for (const auto& p : pairs) {
            std::vector<uint8_t> lo((38 + 32 + 32u * p[0]) / 8 + 2, 0);
            std::vector<uint8_t> hi((38 + 32 + 32u * p[1]) / 8 + 2, 0);
            size_t lo_off = 0, hi_off = 0;
            write_sc_packet_prefix(lo.data(), lo.size(), lo_off, cs, false, p[0]);
            write_sc_packet_prefix(hi.data(), hi.size(), hi_off, cs, false, p[1]);

            assert(lo_off == 38 + 32 + 32u * p[0]);
            assert(hi_off == 38 + 32 + 32u * p[1]);
            assert((read_u32(lo.data(), lo.size(), 38, 32) & kHistMask) ==
                   (read_u32(hi.data(), hi.size(), 38, 32) & kHistMask));
            // The longer packet's extra 16 words are all ones, from the
            // shorter packet's end onwards.
            for (uint16_t w = p[0]; w < p[1]; ++w)
                assert(read_u32(hi.data(), hi.size(), 70 + 32u * w, 32) == 0xFFFFFFFFu);
            // And the shorter packet's own bits are still there in the longer,
            // byte for byte, up to where the extra words begin.
            assert(std::memcmp(lo.data(), hi.data(), (38 + 32 + 32u * p[0]) / 8) == 0);
        }
    }

    // A count whose history words would not fit the 65535 words the loop can
    // write is still written in full: 100 words, nibble 3.
    {
        const uint16_t hwc = 100;
        std::vector<uint8_t> buf((38 + 32 + 32u * hwc) / 8 + 2, 0);
        size_t off = 0;
        write_sc_packet_prefix(buf.data(), buf.size(), off, cs, false, hwc);
        assert(off == 38 + 32 + 32u * hwc);
        assert((read_u32(buf.data(), buf.size(), 38, 32) & kHistMask) == 3u);
        assert(read_u32(buf.data(), buf.size(), 70 + 32u * 99, 32) == 0xFFFFFFFFu);
    }
}

// ── The AoC custom field ───────────────────────────────────────────────────
// 6 bytes, only when cs.custom_field_captured, immediately after the history
// words, byte values carried through in order.

void custom_field_is_written_only_when_captured() {
    ClientState cs;
    cs.magic_header   = 0;
    cs.session_id     = 0;
    cs.client_id_bits = 0;
    cs.out_seq        = 0;
    cs.in_ack_seq     = 0;
    cs.custom_field[0] = 0x80;
    cs.custom_field[1] = 0x01;
    cs.custom_field[2] = 0xFF;
    cs.custom_field[3] = 0x00;
    cs.custom_field[4] = 0x5A;
    cs.custom_field[5] = 0xA5;

    // Captured: 48 more bits straight after the history words, in order.
    cs.custom_field_captured = true;
    uint8_t on[64];
    std::memset(on, 0xAA, sizeof(on));
    size_t on_off = 0;
    write_sc_packet_prefix(on, sizeof(on), on_off, cs, false, 1);
    // The declared sizes and the bits actually written agree: one 8-bit
    // write_bits per CUSTOM_FIELD_BYTES, so 6 bytes is 48 bits.
    assert(on_off - 102 == kCustomBits);
    assert(on_off - 102 == 8u * static_cast<size_t>(ClientState::CUSTOM_FIELD_BYTES));
    assert(on_off - 102 == static_cast<size_t>(ClientState::CUSTOM_FIELD_BITS));
    assert(ClientState::CUSTOM_FIELD_BITS == 8 * ClientState::CUSTOM_FIELD_BYTES);
    assert(on_off == 102 + 48);
    assert(on_off == 150);
    for (int i = 0; i < ClientState::CUSTOM_FIELD_BYTES; ++i)
        assert(read_u32(on, sizeof(on), 102 + 8u * i, 8) == cs.custom_field[i]);
    // Byte i of the field owns bits 102+8i .. 109+8i -- one 8-bit write_bits
    // call each, so the slots are byte-wide and each starts where the last
    // ended, not one bit after it.
    assert(ue5::read_bits_at(on, sizeof(on), 102, 8) == 0x80u);
    assert(ue5::read_bits_at(on, sizeof(on), 110, 8) == 0x01u);
    assert(ue5::read_bits_at(on, sizeof(on), 118, 8) == 0xFFu);
    assert(ue5::read_bits_at(on, sizeof(on), 126, 8) == 0x00u);
    assert(ue5::read_bits_at(on, sizeof(on), 134, 8) == 0x5Au);
    assert(ue5::read_bits_at(on, sizeof(on), 142, 8) == 0xA5u);
    // Inside one slot the order is still LSB-first, so the slot's top bit is
    // the byte's own top bit: 0x5A's is 0, 0xA5's is 1.
    assert(ue5::read_bits_at(on, sizeof(on), 141, 1) == 0u);
    assert(ue5::read_bits_at(on, sizeof(on), 149, 1) == 1u);
    // The buffer byte by byte after the prefix. 102 is 12 bytes and 6 bits, so
    // the field starts in the top two bits of byte 12 and its 48 bits run
    // through byte 18. Each byte is (the low six bits of the byte straddling
    // its start) | (the low two bits of the byte straddling its end) << 6,
    // every written bit replacing the 0xAA that was under it and every
    // unwritten one keeping it -- except byte 12, whose low six bits are the
    // top of the 0xFFFFFFFF history word, and byte 18, whose high two bits
    // are past the field's end and stay 0xAA.
    assert(on[12] == ((0xFFu >> 2) | ((0x80u & 0x03u) << 6)));
    assert(on[13] == (((0x80u >> 2) & 0x3Fu) | ((0x01u & 0x03u) << 6)));
    assert(on[14] == (((0x01u >> 2) & 0x3Fu) | ((0xFFu & 0x03u) << 6)));
    assert(on[15] == (((0xFFu >> 2) & 0x3Fu) | ((0x00u & 0x03u) << 6)));
    assert(on[16] == (((0x00u >> 2) & 0x3Fu) | ((0x5Au & 0x03u) << 6)));
    assert(on[17] == (((0x5Au >> 2) & 0x3Fu) | ((0xA5u & 0x03u) << 6)));
    assert(on[18] == (((0xA5u >> 2) & 0x3Fu) | ((0xAAu & 0x03u) << 6)));
    // The same seven bytes spelled out: 0x3F, 0x60, 0xC0, 0x3F, 0x80, 0x56, 0xA9.
    assert(on[12] == 0x3Fu);
    assert(on[13] == 0x60u);
    assert(on[14] == 0xC0u);
    assert(on[15] == 0x3Fu);   // 0x3F, not 0xBF: f3=0x00 cleared the top two
    assert(on[16] == 0x80u);   // 0x80, not 0xAA: f3=0x00 cleared the low six
    assert(on[17] == 0x56u);
    assert(on[18] == 0xA9u);
    // The two bits of byte 18 above the field are the 0xAA fill, so the field
    // did not spill a ninth byte and did not overwrite what came before it.
    assert((on[18] & 0xC0) == (0xAA & 0xC0));
    assert((on[18] & 0xC0) == 0x80u);
    // Nothing past the field was touched at all.
    for (size_t i = 19; i < sizeof(on); ++i)
        assert(on[i] == 0xAAu);

    // Not captured: the same bytes in the record are not written at all, and
    // the packet ends 48 bits earlier.
    cs.custom_field_captured = false;
    uint8_t off_buf[64];
    std::memset(off_buf, 0xAA, sizeof(off_buf));
    size_t off_end = 0;
    write_sc_packet_prefix(off_buf, sizeof(off_buf), off_end, cs, false, 1);
    assert(off_end == 102);
    for (size_t i = 13; i < sizeof(off_buf); ++i)
        assert(off_buf[i] == 0xAA);

    // The flag alone decides, and it decides where the history words end:
    // with two history words the field starts 134 bits in, not 102.
    cs.custom_field_captured = true;
    uint8_t two[64];
    std::memset(two, 0, sizeof(two));
    size_t two_off = 0;
    write_sc_packet_prefix(two, sizeof(two), two_off, cs, true, 2);
    assert(two_off == 38 + 32 + 64 + 48);
    assert(two_off == 182);
    for (int i = 0; i < 6; ++i)
        assert(read_u32(two, sizeof(two), 134 + 8u * i, 8) == cs.custom_field[i]);
    // Two history words sit between the packed header and the field, both
    // all ones, and the handshake bit that separates the outer layer.
    assert(read_u32(two, sizeof(two), 70, 32) == 0xFFFFFFFFu);
    assert(read_u32(two, sizeof(two), 102, 32) == 0xFFFFFFFFu);
    assert(ue5::read_bits_at(two, sizeof(two), 37, 1) == 1u);

    // Same two history words, flag off: the field is gone and the packet ends
    // 48 bits earlier, at the end of the second history word.
    cs.custom_field_captured = false;
    uint8_t two_off_buf[64];
    std::memset(two_off_buf, 0, sizeof(two_off_buf));
    size_t two_off_end = 0;
    write_sc_packet_prefix(two_off_buf, sizeof(two_off_buf), two_off_end, cs, true, 2);
    assert(two_off_end == 134);
    assert(std::memcmp(two_off_buf, two, 17) == 0);   // same 134 bits
    assert(two_off_buf[17] == 0x00u);                 // field never written
    for (size_t i = 17; i < sizeof(two_off_buf); ++i)
        assert(two_off_buf[i] == 0x00u);
}

// A custom field of zeros is still 48 bits: the flag, not the bytes, decides
// whether the field is there.
void captured_all_zero_field_still_costs_48_bits() {
    ClientState cs;
    cs.custom_field_captured = true;
    for (int i = 0; i < 6; ++i) cs.custom_field[i] = 0;

    uint8_t buf[64];
    std::memset(buf, 0xAA, sizeof(buf));
    size_t off = 0;
    write_sc_packet_prefix(buf, sizeof(buf), off, cs, false);
    assert(off == 150);
    for (int i = 0; i < 6; ++i)
        assert(read_u32(buf, sizeof(buf), 102 + 8u * i, 8) == 0u);
}

// ── Capacity ───────────────────────────────────────────────────────────────
// write_bits skips bits past cap but still counts them, so a buffer too small
// for the prefix is truncated in place and `off` still names the full end.

void a_short_buffer_is_truncated_but_still_counted() {
    ClientState cs;
    cs.magic_header   = 0x89ABCDEFu;
    cs.session_id     = 2;
    cs.client_id_bits = 6;
    cs.out_seq        = 11;
    cs.in_ack_seq     = 12;
    cs.custom_field_captured = true;
    for (int i = 0; i < 6; ++i) cs.custom_field[i] = static_cast<uint8_t>(0x10 + i);

    uint8_t small[8];
    std::memset(small, 0xAA, sizeof(small));
    size_t small_off = 0;
    write_sc_packet_prefix(small, sizeof(small), small_off, cs, false);

    // 150 bits were written into a 64-bit buffer: the offset advances anyway,
    // past the end, because write_bits counts the bits it skipped.
    assert(small_off == 150);
    // What did fit is the low 64 bits, and they are the same 64 bits a big
    // buffer would have: the outer layer and the first 26 bits of `packed`.
    uint8_t big[64];
    std::memset(big, 0xAA, sizeof(big));
    size_t big_off = 0;
    write_sc_packet_prefix(big, sizeof(big), big_off, cs, false);
    assert(big_off == 150);
    assert(small_off == big_off);
    assert(std::memcmp(small, big, 8) == 0);
    // The outer layer fits whole; the packed header is cut at the cap, and
    // bits 64.. of it are simply absent rather than wrapped or dropped early.
    size_t at = 0;
    assert(ue5::read_bits(small, sizeof(small), at, 32) == 0x89ABCDEFu);
    assert(ue5::read_bits(small, sizeof(small), at,  2) == 2u);
    assert(ue5::read_bits(small, sizeof(small), at,  3) == 6u);
    assert(ue5::read_bits(small, sizeof(small), at,  1) == 0u);
    assert(at == 38);
    // `packed` is 11 << 18 | 12 << 4 | 0 = 0x002C00C0, and the cap let
    // through exactly its low 26 bits (bits 38..63); the rest were skipped.
    assert(read_u32(small, sizeof(small), 38, 26) == 0x002C00C0u);
    assert(read_u32(small, sizeof(small), 38, 26) == packed_of(11, 12, 1));
    // Those 26 bits are the history-word-free part: the nibble never made it.
    assert((read_u32(small, sizeof(small), 38, 26) & 0x0Fu) == 0u);
    // The history word and the custom field landed past the end of `small`
    // but inside `big`.
    assert(read_u32(big, sizeof(big), 70, 32) == 0xFFFFFFFFu);
    for (int i = 0; i < 6; ++i)
        assert(read_u32(big, sizeof(big), 102 + 8u * i, 8) == 0x10u + i);
}

}  // namespace

// The history words are what arrived: a client packet the socket dropped is a
// clear bit, the NAK that has the client send its reliable bunches again
// (net/connection/incoming_receipts.h).
void history_words_carry_the_packets_that_arrived() {
    ClientState cs;
    cs.init_sequences(100, 50);           // in_ack_seq 49, everything before it acknowledged
    cs.packet_receipts.record(50);
    cs.packet_receipts.record(52);        // 51 dropped
    cs.in_ack_seq = cs.packet_receipts.newest();
    uint8_t buf[64] = {};
    size_t off = 0;
    write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 2);
    assert(read_u32(buf, sizeof(buf), 38, 32) == packed_of(cs.out_seq, 52, 2));
    assert(read_u32(buf, sizeof(buf), 70, 32) == 0xFFFFFFFDu);
    assert(read_u32(buf, sizeof(buf), 102, 32) == 0xFFFFFFFFu);
}

int main() {
    outer_layer_is_38_bits_of_four_fields();
    narrow_fields_are_masked_to_their_widths();
    prefix_appends_at_the_callers_offset();
    packed_header_places_each_field_where_the_writer_says();
    sequence_numbers_are_masked_to_14_bits();
    history_word_count_from_zero_to_many();
    custom_field_is_written_only_when_captured();
    captured_all_zero_field_still_costs_48_bits();
    a_short_buffer_is_truncated_but_still_counted();
    history_words_carry_the_packets_that_arrived();

    std::cout << "sc_packet_prefix: 38-bit outer layer, 32-bit packed notify "
                 "header, history words, 48-bit custom field\n";
    return 0;
}
