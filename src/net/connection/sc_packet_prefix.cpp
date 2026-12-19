// Holds the bodies moved out of sc_packet_prefix.h.
// The header's own file comment explains the thing.
#include "net/connection/sc_packet_prefix.h"

void write_sc_packet_prefix(uint8_t* buf, size_t cap, size_t& off,
                            const ClientState& cs,
                            bool handshake_bit,
                            uint16_t hist_word_count) {
    ue5::write_bits(buf, cap, off, cs.magic_header,     32);
    ue5::write_bits(buf, cap, off, cs.session_id,        2);
    ue5::write_bits(buf, cap, off, cs.client_id_bits,    3);
    ue5::write_bits(buf, cap, off, handshake_bit ? 1u : 0u, 1);

    if (hist_word_count < 1) hist_word_count = 1;
    uint32_t packed = (static_cast<uint32_t>(cs.out_seq    & 0x3FFF) << 18) |
                      (static_cast<uint32_t>(cs.in_ack_seq & 0x3FFF) <<  4) |
                      (static_cast<uint32_t>((hist_word_count - 1) & 0x0F));
    ue5::write_bits(buf, cap, off, packed, 32);
    // What arrived, not all ones: a clear bit is a NAK, and the client sends that packet's reliable bunches again
    // (net/connection/incoming_receipts.h).
    for (uint16_t i = 0; i < hist_word_count; ++i)
        ue5::write_bits(buf, cap, off, cs.packet_receipts.word(i), 32);

    if (cs.custom_field_captured) {
        for (int i = 0; i < ClientState::CUSTOM_FIELD_BYTES; ++i)
            ue5::write_bits(buf, cap, off, cs.custom_field[i], 8);
    }
}
