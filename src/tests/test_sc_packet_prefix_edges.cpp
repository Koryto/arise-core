// write_sc_packet_prefix edge cases: 14-bit sequence boundaries, single-bit packed
// header probes, byte 4 transitions, capacity cutoffs, and byte-boundary offsets.
#include "net/connection/sc_packet_prefix.h"

#include "protocol/wire/ue5_primitives.h"

#undef NDEBUG
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>

namespace {

uint32_t read_u32(const uint8_t* buf, size_t len, size_t at, int bits) {
    size_t off = at;
    return static_cast<uint32_t>(ue5::read_bits(buf, len, off, bits));
}

// Sequential field-by-field decode verifies each field in order and advances
// bit offset to match write_sc_packet_prefix end position exactly.
void sequential_field_by_field_decode_advances_to_exact_offset() {
    ClientState cs;
    cs.magic_header   = 0x0F1E2D3Cu;
    cs.session_id     = 2;
    cs.client_id_bits = 6;
    cs.out_seq        = 1234;
    cs.in_ack_seq     = 5678;
    cs.custom_field_captured = true;
    cs.custom_field[0] = 0x11;
    cs.custom_field[1] = 0x22;
    cs.custom_field[2] = 0x33;
    cs.custom_field[3] = 0x44;
    cs.custom_field[4] = 0x55;
    cs.custom_field[5] = 0x66;

    uint8_t buf[64];
    std::memset(buf, 0, sizeof(buf));
    size_t off = 0;
    const uint16_t hwc = 3;
    write_sc_packet_prefix(buf, sizeof(buf), off, cs, true, hwc);

    // Total bits: 38 outer + 32 packed + 3*32 history + 48 custom = 214 bits.
    assert(off == 38 + 32 + 32u * hwc + 48);
    assert(off == 214);

    size_t at = 0;
    // Outer layer: 32-bit magic, 2-bit session, 3-bit client_id, 1-bit handshake.
    assert(ue5::read_bits(buf, sizeof(buf), at, 32) == 0x0F1E2D3Cu);
    assert(at == 32);
    assert(ue5::read_bits(buf, sizeof(buf), at, 2) == 2u);
    assert(at == 34);
    assert(ue5::read_bits(buf, sizeof(buf), at, 3) == 6u);
    assert(at == 37);
    assert(ue5::read_bits(buf, sizeof(buf), at, 1) == 1u);
    assert(at == 38);

    // Packed notify header: 32 bits with hwc-1 nibble, in_ack, and out_seq.
    const uint32_t packed = static_cast<uint32_t>(ue5::read_bits(buf, sizeof(buf), at, 32));
    assert(at == 70);
    assert((packed & 0x0Fu) == ((hwc - 1) & 0x0Fu));
    assert((packed & 0x0Fu) == 2u);
    assert(((packed >> 4) & 0x3FFFu) == 5678u);
    assert(((packed >> 18) & 0x3FFFu) == 1234u);
    assert(packed == ((1234u << 18) | (5678u << 4) | 2u));

    // Three history words of 0xFFFFFFFF each.
    for (uint16_t i = 0; i < hwc; ++i) {
        assert(ue5::read_bits(buf, sizeof(buf), at, 32) == 0xFFFFFFFFu);
        assert(at == 70 + 32u * (i + 1));
    }
    assert(at == 166);

    // Custom field: 6 bytes (48 bits) in sequential order.
    for (int i = 0; i < ClientState::CUSTOM_FIELD_BYTES; ++i) {
        assert(ue5::read_bits(buf, sizeof(buf), at, 8) == cs.custom_field[i]);
        assert(at == 166 + 8u * (i + 1));
    }
    assert(at == 214);
    assert(at == off);

    // Also verify uncaptured case field-by-field reaches exactly 102 bits.
    cs.custom_field_captured = false;
    std::memset(buf, 0, sizeof(buf));
    off = 0;
    write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
    assert(off == 102);

    at = 0;
    assert(ue5::read_bits(buf, sizeof(buf), at, 32) == 0x0F1E2D3Cu);
    assert(ue5::read_bits(buf, sizeof(buf), at, 2) == 2u);
    assert(ue5::read_bits(buf, sizeof(buf), at, 3) == 6u);
    assert(ue5::read_bits(buf, sizeof(buf), at, 1) == 0u);
    assert(at == 38);
    const uint32_t packed_no_cust = static_cast<uint32_t>(ue5::read_bits(buf, sizeof(buf), at, 32));
    assert(at == 70);
    assert((packed_no_cust & 0x0Fu) == 0u);
    assert(((packed_no_cust >> 4) & 0x3FFFu) == 5678u);
    assert(((packed_no_cust >> 18) & 0x3FFFu) == 1234u);
    assert(ue5::read_bits(buf, sizeof(buf), at, 32) == 0xFFFFFFFFu);
    assert(at == 102);
    assert(at == off);
}

// Sequence numbers at 14-bit boundaries (0x2000, 0x3FFF, 0x4000, 0x4001):
// bit 13 survives, bit 14 is dropped, and in_ack_seq bit 14 never leaks into out_seq bit 0.
void sequence_numbers_just_inside_and_outside_14_bit_limits() {
    uint8_t buf[32];

    // out_seq bit 13 (0x2000, MSB of 14-bit sequence) sets packed bit 31.
    {
        ClientState cs;
        cs.out_seq = 0x2000;
        cs.in_ack_seq = 0;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == 0x80000000u);
        assert((packed >> 18) == 0x2000u);
        assert(((packed >> 4) & 0x3FFFu) == 0u);
        assert((packed & 0x0Fu) == 0u);
    }

    // out_seq maximum 14-bit value (0x3FFF, 16383) sets all 14 bits (bits 18..31).
    {
        ClientState cs;
        cs.out_seq = 0x3FFF;
        cs.in_ack_seq = 0;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == 0xFFFC0000u);
        assert((packed >> 18) == 0x3FFFu);
        assert(((packed >> 4) & 0x3FFFu) == 0u);
    }

    // out_seq bit 14 (0x4000, 16384, just outside limit) is masked to zero.
    {
        ClientState cs;
        cs.out_seq = 0x4000;
        cs.in_ack_seq = 0;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == 0u);
        assert((packed >> 18) == 0u);
    }

    // out_seq bit 14 + 1 (0x4001, 16385) retains only bit 0 (packed bit 18).
    {
        ClientState cs;
        cs.out_seq = 0x4001;
        cs.in_ack_seq = 0;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == 0x00040000u);
        assert((packed >> 18) == 1u);
    }

    // in_ack_seq bit 13 (0x2000, MSB of 14-bit sequence) sets packed bit 17.
    {
        ClientState cs;
        cs.out_seq = 0;
        cs.in_ack_seq = 0x2000;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == 0x00020000u);
        assert(((packed >> 4) & 0x3FFFu) == 0x2000u);
        assert((packed >> 18) == 0u);
    }

    // in_ack_seq maximum 14-bit value (0x3FFF, 16383) sets bits 4..17.
    {
        ClientState cs;
        cs.out_seq = 0;
        cs.in_ack_seq = 0x3FFF;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == 0x0003FFF0u);
        assert(((packed >> 4) & 0x3FFFu) == 0x3FFFu);
        assert((packed >> 18) == 0u);
    }

    // in_ack_seq bit 14 (0x4000, just outside limit) is masked to zero and
    // must not bleed into out_seq bit 0 (bit 18 of packed notify header).
    {
        ClientState cs;
        cs.out_seq = 0;
        cs.in_ack_seq = 0x4000;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == 0u);
        assert(((packed >> 4) & 0x3FFFu) == 0u);
        assert((packed >> 18) == 0u);
    }

    // in_ack_seq bit 14 + 1 (0x4001) retains only bit 0 (packed bit 4).
    {
        ClientState cs;
        cs.out_seq = 0;
        cs.in_ack_seq = 0x4001;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == 0x00000010u);
        assert(((packed >> 4) & 0x3FFFu) == 1u);
        assert((packed >> 18) == 0u);
    }

    // Mutual boundary tie: out_seq bit 0 is 0 with bits 1..13 as 1 (0x3FFE),
    // and in_ack_seq bit 0 is 1 with bits 1..13 as 0 (0x0001).
    {
        ClientState cs;
        cs.out_seq = 0x3FFE;
        cs.in_ack_seq = 0x0001;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == 0xFFF80010u);
        assert((packed >> 18) == 0x3FFEu);
        assert(((packed >> 4) & 0x3FFFu) == 0x0001u);
        assert((packed & 0x0Fu) == 0u);
    }
}

// Single-bit probes isolate each boundary bit of the packed notify header:
// bits 0 and 3 (hwc nibble), bits 4 and 17 (in_ack_seq), bits 18 and 31 (out_seq).
void packed_header_single_bit_probes_isolate_all_field_boundaries() {
    uint8_t buf[32];

    // Bit 0: history word count nibble LSB (hwc = 2 -> 2 - 1 = 1).
    {
        ClientState cs;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 2);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == 0x00000001u);
    }

    // Bit 3: history word count nibble MSB (hwc = 9 -> 9 - 1 = 8).
    {
        ClientState cs;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 9);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == 0x00000008u);
    }

    // Bit 4: in_ack_seq LSB (in_ack_seq = 1).
    {
        ClientState cs;
        cs.in_ack_seq = 1;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == 0x00000010u);
    }

    // Bit 17: in_ack_seq MSB (in_ack_seq = 0x2000).
    {
        ClientState cs;
        cs.in_ack_seq = 0x2000;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == 0x00020000u);
    }

    // Bit 18: out_seq LSB (out_seq = 1).
    {
        ClientState cs;
        cs.out_seq = 1;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == 0x00040000u);
    }

    // Bit 31: out_seq MSB (out_seq = 0x2000).
    {
        ClientState cs;
        cs.out_seq = 0x2000;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        const uint32_t packed = read_u32(buf, sizeof(buf), 38, 32);
        assert(packed == 0x80000000u);
    }
}

// Byte 4 straddles the outer layer and packed header: bits 0..1 (session_id),
// bits 2..4 (client_id_bits), bit 5 (handshake_bit), bits 6..7 (packed bits 0..1).
void byte4_transition_straddles_outer_layer_and_packed_header() {
    uint8_t buf[16];

    // All zero across byte 4.
    {
        ClientState cs;
        cs.session_id = 0;
        cs.client_id_bits = 0;
        std::memset(buf, 0xAA, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        assert(buf[4] == 0x00u);
    }

    // Only session_id set (3 = 0b11 in bits 0..1).
    {
        ClientState cs;
        cs.session_id = 3;
        cs.client_id_bits = 0;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        assert(buf[4] == 0x03u);
    }

    // Only client_id_bits set (7 = 0b111 in bits 2..4 -> 7 << 2 = 0x1C).
    {
        ClientState cs;
        cs.session_id = 0;
        cs.client_id_bits = 7;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        assert(buf[4] == 0x1Cu);
    }

    // Only handshake_bit set (bit 5 -> 1 << 5 = 0x20).
    {
        ClientState cs;
        cs.session_id = 0;
        cs.client_id_bits = 0;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, true, 1);
        assert(buf[4] == 0x20u);
    }

    // Only packed bit 0 set via hwc = 2 ((2 - 1) & 3 = 1 -> 1 << 6 = 0x40).
    {
        ClientState cs;
        cs.session_id = 0;
        cs.client_id_bits = 0;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 2);
        assert(buf[4] == 0x40u);
    }

    // Only packed bit 1 set via hwc = 3 ((3 - 1) & 3 = 2 -> 2 << 6 = 0x80).
    {
        ClientState cs;
        cs.session_id = 0;
        cs.client_id_bits = 0;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 3);
        assert(buf[4] == 0x80u);
    }

    // All bits in byte 4 set simultaneously: 0x03 | 0x1C | 0x20 | 0x40 | 0x80 = 0xFF.
    {
        ClientState cs;
        cs.session_id = 3;
        cs.client_id_bits = 7;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, true, 4);
        assert(buf[4] == 0xFFu);
    }
}

// Outer layer limits: session_id at 2-bit limit (3 inside, 4 outside -> 0),
// client_id_bits at 3-bit limit (7 inside, 8 outside -> 0).
void outer_layer_just_inside_and_outside_bit_limits() {
    uint8_t buf[16];

    // session_id = 3 (0b11, just inside 2-bit limit).
    {
        ClientState cs;
        cs.session_id = 3;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        assert(ue5::read_bits_at(buf, sizeof(buf), 32, 2) == 3u);
        assert(ue5::read_bits_at(buf, sizeof(buf), 32, 1) == 1u);
        assert(ue5::read_bits_at(buf, sizeof(buf), 33, 1) == 1u);
    }

    // session_id = 4 (0b100, just outside 2-bit limit masks to 0).
    {
        ClientState cs;
        cs.session_id = 4;
        std::memset(buf, 0xFF, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        assert(ue5::read_bits_at(buf, sizeof(buf), 32, 2) == 0u);
        assert(ue5::read_bits_at(buf, sizeof(buf), 32, 1) == 0u);
        assert(ue5::read_bits_at(buf, sizeof(buf), 33, 1) == 0u);
    }

    // session_id = 2 (0b10, bit 32 is 0 and bit 33 is 1).
    {
        ClientState cs;
        cs.session_id = 2;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        assert(ue5::read_bits_at(buf, sizeof(buf), 32, 2) == 2u);
        assert(ue5::read_bits_at(buf, sizeof(buf), 32, 1) == 0u);
        assert(ue5::read_bits_at(buf, sizeof(buf), 33, 1) == 1u);
    }

    // client_id_bits = 7 (0b111, just inside 3-bit limit).
    {
        ClientState cs;
        cs.client_id_bits = 7;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        assert(ue5::read_bits_at(buf, sizeof(buf), 34, 3) == 7u);
        assert(ue5::read_bits_at(buf, sizeof(buf), 34, 1) == 1u);
        assert(ue5::read_bits_at(buf, sizeof(buf), 35, 1) == 1u);
        assert(ue5::read_bits_at(buf, sizeof(buf), 36, 1) == 1u);
    }

    // client_id_bits = 8 (0b1000, just outside 3-bit limit masks to 0).
    {
        ClientState cs;
        cs.client_id_bits = 8;
        std::memset(buf, 0xFF, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        assert(ue5::read_bits_at(buf, sizeof(buf), 34, 3) == 0u);
        assert(ue5::read_bits_at(buf, sizeof(buf), 34, 1) == 0u);
        assert(ue5::read_bits_at(buf, sizeof(buf), 35, 1) == 0u);
        assert(ue5::read_bits_at(buf, sizeof(buf), 36, 1) == 0u);
    }

    // client_id_bits = 3 (0b011, bits 34 and 35 are 1, bit 36 is 0).
    {
        ClientState cs;
        cs.client_id_bits = 3;
        std::memset(buf, 0, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        assert(ue5::read_bits_at(buf, sizeof(buf), 34, 3) == 3u);
        assert(ue5::read_bits_at(buf, sizeof(buf), 34, 1) == 1u);
        assert(ue5::read_bits_at(buf, sizeof(buf), 35, 1) == 1u);
        assert(ue5::read_bits_at(buf, sizeof(buf), 36, 1) == 0u);
    }
}

// hist_word_count clamp when custom field is captured: hwc = 0 clamps to 1,
// advancing to 150 bits and preserving history word before custom field.
void hist_word_count_clamping_with_captured_custom_field() {
    ClientState cs;
    cs.custom_field_captured = true;
    for (int i = 0; i < ClientState::CUSTOM_FIELD_BYTES; ++i)
        cs.custom_field[i] = static_cast<uint8_t>(0xA0 + i);

    uint8_t buf0[64], buf1[64];
    std::memset(buf0, 0xEE, sizeof(buf0));
    std::memset(buf1, 0xEE, sizeof(buf1));
    size_t off0 = 0, off1 = 0;

    write_sc_packet_prefix(buf0, sizeof(buf0), off0, cs, false, 0);
    write_sc_packet_prefix(buf1, sizeof(buf1), off1, cs, false, 1);

    // Both must advance to exactly 150 bits: 38 + 32 + 32 + 48.
    assert(off0 == 150);
    assert(off1 == 150);
    assert(off0 == off1);
    assert(std::memcmp(buf0, buf1, sizeof(buf0)) == 0);

    // Verify hwc = 0 clamped to 1 wrote exactly one history word of 0xFFFFFFFF
    // at bit 70, followed by the custom field at bit 102.
    assert((read_u32(buf0, sizeof(buf0), 38, 32) & 0x0Fu) == 0u);
    assert(read_u32(buf0, sizeof(buf0), 70, 32) == 0xFFFFFFFFu);
    for (int i = 0; i < ClientState::CUSTOM_FIELD_BYTES; ++i) {
        assert(read_u32(buf0, sizeof(buf0), 102 + 8u * i, 8) == static_cast<uint32_t>(0xA0 + i));
    }
}

// Capacity boundaries: cap = 0 writes 0 bytes but counts, cap = 4 writes only
// magic_header, cap 12 vs 13 at bit 102, and cap 18 vs 19 at bit 150.
void buffer_capacity_boundaries_at_field_and_byte_cutoffs() {
    ClientState cs;
    cs.magic_header = 0xA1B2C3D4u;
    cs.session_id = 3;
    cs.client_id_bits = 7;
    cs.out_seq = 100;
    cs.in_ack_seq = 200;

    // cap = 0: exactly zero bytes modified, but off advances full 102 bits.
    {
        uint8_t buf[4] = {0xAA, 0xBB, 0xCC, 0xDD};
        size_t off = 0;
        write_sc_packet_prefix(buf, 0, off, cs, false, 1);
        assert(off == 102);
        assert(buf[0] == 0xAA && buf[1] == 0xBB && buf[2] == 0xCC && buf[3] == 0xDD);
    }

    // cap = 4: magic_header (32 bits = 4 bytes) written, byte 4 untouched.
    {
        uint8_t buf[6] = {0, 0, 0, 0, 0x55, 0x55};
        size_t off = 0;
        write_sc_packet_prefix(buf, 4, off, cs, false, 1);
        assert(off == 102);
        // LSB-first: 0xA1B2C3D4 written as D4, C3, B2, A1.
        assert(buf[0] == 0xD4u);
        assert(buf[1] == 0xC3u);
        assert(buf[2] == 0xB2u);
        assert(buf[3] == 0xA1u);
        assert(buf[4] == 0x55u);
        assert(buf[5] == 0x55u);
    }

    // cap = 12 vs cap = 13 for 102-bit prefix (12 bytes + 6 bits).
    {
        uint8_t buf12[14];
        std::memset(buf12, 0x77, sizeof(buf12));
        size_t off12 = 0;
        write_sc_packet_prefix(buf12, 12, off12, cs, false, 1);
        assert(off12 == 102);
        // Byte 12 is at index 12 >= cap (12), so byte 12 is untouched.
        assert(buf12[12] == 0x77u);

        uint8_t buf13[14];
        std::memset(buf13, 0x77, sizeof(buf13));
        size_t off13 = 0;
        write_sc_packet_prefix(buf13, 13, off13, cs, false, 1);
        assert(off13 == 102);
        // Byte 12 index 12 < cap (13), so low 6 bits (history 0x3F) written:
        // 0x3F | (0x77 & 0xC0) = 0x3F | 0x40 = 0x7Fu.
        assert(buf13[12] == 0x7Fu);
        assert(buf13[13] == 0x77u);
    }

    // cap = 18 vs cap = 19 for 150-bit prefix (18 bytes + 6 bits).
    {
        cs.custom_field_captured = true;
        for (int i = 0; i < ClientState::CUSTOM_FIELD_BYTES; ++i)
            cs.custom_field[i] = 0xFF;

        uint8_t buf18[20];
        std::memset(buf18, 0x33, sizeof(buf18));
        size_t off18 = 0;
        write_sc_packet_prefix(buf18, 18, off18, cs, false, 1);
        assert(off18 == 150);
        // Byte 18 is at index 18 >= cap (18), so byte 18 is untouched.
        assert(buf18[18] == 0x33u);

        uint8_t buf19[20];
        std::memset(buf19, 0x33, sizeof(buf19));
        size_t off19 = 0;
        write_sc_packet_prefix(buf19, 19, off19, cs, false, 1);
        assert(off19 == 150);
        // Byte 18 index 18 < cap (19), so low 6 bits (0x3F from 0xFF) written:
        // 0x3F | (0x33 & 0xC0) = 0x3F | 0x00 = 0x3Fu.
        assert(buf19[18] == 0x3Fu);
        assert(buf19[19] == 0x33u);
    }
}

// Non-zero start offsets: off = 2 makes 102-bit prefix align to exact 13-byte
// boundary (2 + 102 = 104 bits), and off = 7 tests bit-misaligned byte packing.
void non_zero_offsets_pin_byte_aligned_and_unaligned_landings() {
    ClientState cs;
    cs.magic_header = 0x11223344u;
    cs.session_id = 1;
    cs.client_id_bits = 4;
    cs.out_seq = 15;
    cs.in_ack_seq = 25;

    // off = 2: exactly 104 bits total (13 bytes), leaving byte 12 fully written
    // (0xFF from history word) and byte 13 completely untouched.
    {
        uint8_t buf[20];
        std::memset(buf, 0x55, sizeof(buf));
        size_t off = 2;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        assert(off == 104);
        assert(off % 8 == 0);

        // Byte 0 retains its low two bits (0x55 & 0x03 = 0x01).
        assert((buf[0] & 0x03u) == 0x01u);

        // Byte 12 contains bits 96..103 of buffer (bits 94..101 of history word):
        // all 8 bits are 1, so byte 12 is 0xFF.
        assert(buf[12] == 0xFFu);

        // Byte 13 is past the 104-bit write, so it remains untouched.
        assert(buf[13] == 0x55u);

        // Read back all fields starting at bit 2.
        size_t at = 2;
        assert(ue5::read_bits(buf, sizeof(buf), at, 32) == 0x11223344u);
        assert(ue5::read_bits(buf, sizeof(buf), at, 2) == 1u);
        assert(ue5::read_bits(buf, sizeof(buf), at, 3) == 4u);
        assert(ue5::read_bits(buf, sizeof(buf), at, 1) == 0u);
        const uint32_t packed = static_cast<uint32_t>(ue5::read_bits(buf, sizeof(buf), at, 32));
        assert(((packed >> 18) & 0x3FFFu) == 15u);
        assert(((packed >> 4) & 0x3FFFu) == 25u);
        assert((packed & 0x0Fu) == 0u);
        assert(ue5::read_bits(buf, sizeof(buf), at, 32) == 0xFFFFFFFFu);
        assert(at == 104);
    }

    // off = 7: starts at the final bit of byte 0.
    {
        uint8_t buf[24];
        std::memset(buf, 0xAA, sizeof(buf));
        size_t off = 7;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, true, 1);
        assert(off == 7 + 102);
        assert(off == 109);

        // Low 7 bits of byte 0 are untouched fill (0xAA & 0x7F = 0x2A).
        assert((buf[0] & 0x7Fu) == 0x2Au);

        // Read back starting at bit 7.
        size_t at = 7;
        assert(ue5::read_bits(buf, sizeof(buf), at, 32) == 0x11223344u);
        assert(ue5::read_bits(buf, sizeof(buf), at, 2) == 1u);
        assert(ue5::read_bits(buf, sizeof(buf), at, 3) == 4u);
        assert(ue5::read_bits(buf, sizeof(buf), at, 1) == 1u);
        const uint32_t packed = static_cast<uint32_t>(ue5::read_bits(buf, sizeof(buf), at, 32));
        assert(((packed >> 18) & 0x3FFFu) == 15u);
        assert(((packed >> 4) & 0x3FFFu) == 25u);
        assert((packed & 0x0Fu) == 0u);
        assert(ue5::read_bits(buf, sizeof(buf), at, 32) == 0xFFFFFFFFu);
        assert(at == 109);
        assert(at == off);
    }
}

// Custom field edge patterns: alternating 0x00 and 0xFF placed after 3 history
// words (starts at bit 166, ends at bit 214) and uncaptured untouched byte 13..
void custom_field_edge_patterns_and_placement_after_multiple_history_words() {
    ClientState cs;
    cs.magic_header = 0x99887766u;
    cs.session_id = 0;
    cs.client_id_bits = 0;
    cs.out_seq = 0;
    cs.in_ack_seq = 0;

    // Uncaptured custom field: bits 102.. are untouched. Byte 12 has low 6 bits
    // from history word (0x3F) and high 2 bits from fill 0xAA (0x80) -> 0xBF.
    {
        cs.custom_field_captured = false;
        uint8_t buf[32];
        std::memset(buf, 0xAA, sizeof(buf));
        size_t off = 0;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, 1);
        assert(off == 102);
        assert(buf[12] == 0xBFu);
        for (size_t i = 13; i < sizeof(buf); ++i) {
            assert(buf[i] == 0xAAu);
        }
    }

    // Captured custom field with hwc = 3: 38 + 32 + 96 = 166 bits before custom field.
    // 6 bytes {0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF} run from bit 166 to 214.
    // Byte 26 has low 6 bits (0x3F) and high 2 bits fill 0x55 & 0xC0 (0x40) -> 0x7F.
    {
        cs.custom_field_captured = true;
        cs.custom_field[0] = 0x00;
        cs.custom_field[1] = 0xFF;
        cs.custom_field[2] = 0x00;
        cs.custom_field[3] = 0xFF;
        cs.custom_field[4] = 0x00;
        cs.custom_field[5] = 0xFF;

        uint8_t buf[32];
        std::memset(buf, 0x55, sizeof(buf));
        size_t off = 0;
        const uint16_t hwc = 3;
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, false, hwc);
        assert(off == 38 + 32 + 32u * hwc + 48);
        assert(off == 214);

        size_t at = 166;
        for (int i = 0; i < ClientState::CUSTOM_FIELD_BYTES; ++i) {
            const uint32_t val = static_cast<uint32_t>(ue5::read_bits(buf, sizeof(buf), at, 8));
            assert(val == ((i % 2 == 0) ? 0x00u : 0xFFu));
        }
        assert(at == 214);
        assert(buf[26] == 0x7Fu);
        for (size_t i = 27; i < sizeof(buf); ++i) {
            assert(buf[i] == 0x55u);
        }
    }
}

}  // namespace

int main() {
    sequential_field_by_field_decode_advances_to_exact_offset();
    sequence_numbers_just_inside_and_outside_14_bit_limits();
    packed_header_single_bit_probes_isolate_all_field_boundaries();
    byte4_transition_straddles_outer_layer_and_packed_header();
    outer_layer_just_inside_and_outside_bit_limits();
    hist_word_count_clamping_with_captured_custom_field();
    buffer_capacity_boundaries_at_field_and_byte_cutoffs();
    non_zero_offsets_pin_byte_aligned_and_unaligned_landings();
    custom_field_edge_patterns_and_placement_after_multiple_history_words();

    std::cout << "test_sc_packet_prefix_edges: passed all edge assertions\n";
    return 0;
}
