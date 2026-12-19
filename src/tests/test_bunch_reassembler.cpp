// Reassembly of partial UE5 bunches across packets: ordering, channels, skips, and bit exactness.
#include "protocol/wire/bunch_reassembler.h"
#include "protocol/wire/ue5_primitives.h"
#include "protocol/wire/packet_parser.h"
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>
#undef NDEBUG
#include <cassert>

using aoc::protocol::wire::Direction;
using aoc::protocol::wire::FragmentKey;
using aoc::protocol::wire::FragmentKeyHash;
using aoc::protocol::wire::ParsedBunch;
using aoc::protocol::wire::ParsedPacket;
using aoc::protocol::wire::ReassembledBunch;
using aoc::protocol::wire::ReassemblyInput;
using aoc::protocol::wire::ReassemblyResult;
using aoc::protocol::wire::reassemble_partial_bunches;

namespace {

// Helper: writes a string of '0' and '1' characters at bit_offset into buf (LSB-first per byte).
void put_bits(std::vector<uint8_t>& buf, size_t bit_offset, std::string_view bits) {
    const size_t needed_bytes = (bit_offset + bits.size() + 7) / 8;
    if (buf.size() < needed_bytes) {
        buf.resize(needed_bytes, 0);
    }
    for (size_t i = 0; i < bits.size(); ++i) {
        const size_t bit_pos = bit_offset + i;
        const size_t byte_idx = bit_pos / 8;
        const int bit_idx = static_cast<int>(bit_pos % 8);
        if (bits[i] == '1') {
            buf[byte_idx] |= static_cast<uint8_t>(1 << bit_idx);
        } else {
            buf[byte_idx] &= static_cast<uint8_t>(~(1 << bit_idx));
        }
    }
}

// Helper: reads bit i from data using ue5::read_bits.
uint8_t read_bit(const uint8_t* data, size_t len, size_t bit_i) {
    size_t at = bit_i;
    return static_cast<uint8_t>(ue5::read_bits(data, len, at, 1));
}

// Helper: reads count bits starting at bit_offset as a std::string of '0' and '1'.
std::string read_bit_string(const uint8_t* data, size_t len, size_t bit_offset, size_t count) {
    std::string s;
    s.reserve(count);
    size_t at = bit_offset;
    for (size_t i = 0; i < count; ++i) {
        s += (ue5::read_bits(data, len, at, 1) ? '1' : '0');
    }
    return s;
}

} // namespace

int main() {
    // Empty input produces no bunches and an empty skip set.
    {
        const auto result = reassemble_partial_bunches({});
        assert(result.bunches.empty());
        assert(result.skip_set.empty());
    }

    // Three-fragment chain: exactly one bunch, summed bits, concatenated payload, correct endpoints and skip set.
    {
        ParsedPacket p0, p1, p2;
        std::vector<uint8_t> raw0, raw1, raw2;

        put_bits(raw0, 0, "10101");       // 5 bits: 1, 0, 1, 0, 1
        put_bits(raw1, 0, "011");         // 3 bits: 0, 1, 1
        put_bits(raw2, 0, "1110001");     // 7 bits: 1, 1, 1, 0, 0, 0, 1

        ParsedBunch b0;
        b0.channel = 4;
        b0.is_partial = true;
        b0.partial_initial = true;
        b0.partial_final = false;
        b0.is_reliable = true;
        b0.bunch_data_bits = 5;
        b0.data_start_bit = 0;
        p0.bunches.push_back(b0);

        ParsedBunch b1;
        b1.channel = 4;
        b1.is_partial = true;
        b1.partial_initial = false;
        b1.partial_final = false;
        b1.bunch_data_bits = 3;
        b1.data_start_bit = 0;
        p1.bunches.push_back(b1);

        ParsedBunch b2;
        b2.channel = 4;
        b2.is_partial = true;
        b2.partial_initial = false;
        b2.partial_final = true;
        b2.bunch_data_bits = 7;
        b2.data_start_bit = 0;
        p2.bunches.push_back(b2);

        const std::vector<ReassemblyInput> inputs = {
            {&p0, raw0.data(), raw0.size()},
            {&p1, raw1.data(), raw1.size()},
            {&p2, raw2.data(), raw2.size()},
        };

        const auto result = reassemble_partial_bunches(inputs);
        assert(result.bunches.size() == 1);
        const auto& bunch = result.bunches[0];
        assert(bunch.total_bits == 5 + 3 + 7);
        assert(bunch.header.bunch_data_bits == 15);
        assert(bunch.header.partial_initial == true);
        assert(bunch.header.partial_final == true);
        assert(bunch.header.is_complete_bunch() == true);
        assert(bunch.header.channel == 4);
        assert(bunch.header.is_reliable == true);
        assert(bunch.source_pkt_first == 0);
        assert(bunch.source_pkt_last == 2);
        assert(bunch.direction == Direction::ServerToClient);

        // Payload bits are concatenated in fragment order.
        assert(read_bit_string(bunch.data.data(), bunch.data.size(), 0, 15) == "101010111110001");
        assert(read_bit(bunch.data.data(), bunch.data.size(), 0) == 1);
        assert(read_bit(bunch.data.data(), bunch.data.size(), 1) == 0);
        assert(read_bit(bunch.data.data(), bunch.data.size(), 4) == 1);
        assert(read_bit(bunch.data.data(), bunch.data.size(), 5) == 0);
        assert(read_bit(bunch.data.data(), bunch.data.size(), 7) == 1);
        assert(read_bit(bunch.data.data(), bunch.data.size(), 8) == 1);
        assert(read_bit(bunch.data.data(), bunch.data.size(), 14) == 1);

        // Agreement with ue5::read_bits on the concatenated payload.
        size_t at = 0;
        assert(ue5::read_bits(bunch.data.data(), bunch.data.size(), at, 15) == 0x47D5);
        assert(at == 15);

        // Skip set contains exactly the three input fragments.
        assert(result.skip_set.size() == 3);
        assert(result.skip_set.count(FragmentKey{0, 0}) == 1);
        assert(result.skip_set.count(FragmentKey{1, 0}) == 1);
        assert(result.skip_set.count(FragmentKey{2, 0}) == 1);
    }

    // Payloads that are not byte aligned: bit exact concatenation and zeroed high padding bits.
    {
        ParsedPacket p0, p1, p2;
        std::vector<uint8_t> raw0, raw1, raw2;

        put_bits(raw0, 3, "11010");             // 5 bits at bit 3
        put_bits(raw1, 7, "10110011101");       // 11 bits at bit 7
        put_bits(raw2, 13, "010101111");        // 9 bits at bit 13

        ParsedBunch b0;
        b0.channel = 1;
        b0.is_partial = true;
        b0.partial_initial = true;
        b0.partial_final = false;
        b0.bunch_data_bits = 5;
        b0.data_start_bit = 3;
        p0.bunches.push_back(b0);

        ParsedBunch b1;
        b1.channel = 1;
        b1.is_partial = true;
        b1.partial_initial = false;
        b1.partial_final = false;
        b1.bunch_data_bits = 11;
        b1.data_start_bit = 7;
        p1.bunches.push_back(b1);

        ParsedBunch b2;
        b2.channel = 1;
        b2.is_partial = true;
        b2.partial_initial = false;
        b2.partial_final = true;
        b2.bunch_data_bits = 9;
        b2.data_start_bit = 13;
        p2.bunches.push_back(b2);

        const std::vector<ReassemblyInput> inputs = {
            {&p0, raw0.data(), raw0.size()},
            {&p1, raw1.data(), raw1.size()},
            {&p2, raw2.data(), raw2.size()},
        };

        const auto result = reassemble_partial_bunches(inputs);
        assert(result.bunches.size() == 1);
        const auto& bunch = result.bunches[0];
        assert(bunch.total_bits == 5 + 11 + 9);
        assert(bunch.header.bunch_data_bits == 25);
        assert(bunch.data.size() == 4);

        // Concatenated bits are bit-exact across non-byte-aligned start offsets.
        assert(read_bit_string(bunch.data.data(), bunch.data.size(), 0, 25) == "1101010110011101010101111");

        // The unused high 7 bits of the last byte are strictly zero.
        assert(read_bit_string(bunch.data.data(), bunch.data.size(), 25, 7) == "0000000");
        assert(bunch.data[3] == 0x01);
        assert((bunch.data[3] & 0xFE) == 0);

        // Decoded byte values agree with traced bit layout.
        size_t at = 0;
        assert(ue5::read_bits(bunch.data.data(), bunch.data.size(), at, 8) == 0xAB);
        assert(ue5::read_bits(bunch.data.data(), bunch.data.size(), at, 8) == 0xB9);
        assert(ue5::read_bits(bunch.data.data(), bunch.data.size(), at, 8) == 0xEA);
        assert(ue5::read_bits(bunch.data.data(), bunch.data.size(), at, 8) == 0x01);
        assert(at == 32);
    }

    // Two-fragment chain (initial, final) reassembles with two fragments skipped.
    {
        ParsedPacket p0, p1;
        std::vector<uint8_t> raw0, raw1;

        put_bits(raw0, 0, "1001");
        put_bits(raw1, 0, "0110");

        ParsedBunch b0;
        b0.channel = 7;
        b0.is_partial = true;
        b0.partial_initial = true;
        b0.partial_final = false;
        b0.bunch_data_bits = 4;
        b0.data_start_bit = 0;
        p0.bunches.push_back(b0);

        ParsedBunch b1;
        b1.channel = 7;
        b1.is_partial = true;
        b1.partial_initial = false;
        b1.partial_final = true;
        b1.bunch_data_bits = 4;
        b1.data_start_bit = 0;
        p1.bunches.push_back(b1);

        const std::vector<ReassemblyInput> inputs = {
            {&p0, raw0.data(), raw0.size()},
            {&p1, raw1.data(), raw1.size()},
        };

        const auto result = reassemble_partial_bunches(inputs);
        assert(result.bunches.size() == 1);
        assert(result.bunches[0].total_bits == 8);
        assert(result.bunches[0].source_pkt_first == 0);
        assert(result.bunches[0].source_pkt_last == 1);
        assert(read_bit_string(result.bunches[0].data.data(), result.bunches[0].data.size(), 0, 8) == "10010110");

        assert(result.skip_set.size() == 2);
        assert(result.skip_set.count(FragmentKey{0, 0}) == 1);
        assert(result.skip_set.count(FragmentKey{1, 0}) == 1);
    }

    // A fragment that is both partial_initial and partial_final is self-contained: no bunch and empty skip set.
    {
        ParsedPacket p0;
        std::vector<uint8_t> raw0;
        put_bits(raw0, 0, "101010");

        ParsedBunch b0;
        b0.channel = 2;
        b0.is_partial = true;
        b0.partial_initial = true;
        b0.partial_final = true;
        b0.bunch_data_bits = 6;
        b0.data_start_bit = 0;
        p0.bunches.push_back(b0);

        const std::vector<ReassemblyInput> inputs = {
            {&p0, raw0.data(), raw0.size()},
        };

        const auto result = reassemble_partial_bunches(inputs);
        assert(result.bunches.empty());
        assert(result.skip_set.empty());
    }

    // Incomplete chain (initial and middle, no final) produces no bunches and an empty skip set.
    {
        ParsedPacket p0, p1;
        std::vector<uint8_t> raw0, raw1;
        put_bits(raw0, 0, "1111");
        put_bits(raw1, 0, "0000");

        ParsedBunch b0;
        b0.channel = 3;
        b0.is_partial = true;
        b0.partial_initial = true;
        b0.partial_final = false;
        b0.bunch_data_bits = 4;
        b0.data_start_bit = 0;
        p0.bunches.push_back(b0);

        ParsedBunch b1;
        b1.channel = 3;
        b1.is_partial = true;
        b1.partial_initial = false;
        b1.partial_final = false;
        b1.bunch_data_bits = 4;
        b1.data_start_bit = 0;
        p1.bunches.push_back(b1);

        const std::vector<ReassemblyInput> inputs = {
            {&p0, raw0.data(), raw0.size()},
            {&p1, raw1.data(), raw1.size()},
        };

        const auto result = reassemble_partial_bunches(inputs);
        assert(result.bunches.empty());
        assert(result.skip_set.empty());
    }

    // Middle or final fragments without a preceding initial fragment on their channel are ignored.
    {
        ParsedPacket p0, p1;
        std::vector<uint8_t> raw0, raw1;
        put_bits(raw0, 0, "1100");
        put_bits(raw1, 0, "0011");

        ParsedBunch b0;
        b0.channel = 8;
        b0.is_partial = true;
        b0.partial_initial = false;
        b0.partial_final = false;
        b0.bunch_data_bits = 4;
        b0.data_start_bit = 0;
        p0.bunches.push_back(b0);

        ParsedBunch b1;
        b1.channel = 8;
        b1.is_partial = true;
        b1.partial_initial = false;
        b1.partial_final = true;
        b1.bunch_data_bits = 4;
        b1.data_start_bit = 0;
        p1.bunches.push_back(b1);

        const std::vector<ReassemblyInput> inputs = {
            {&p0, raw0.data(), raw0.size()},
            {&p1, raw1.data(), raw1.size()},
        };

        const auto result = reassemble_partial_bunches(inputs);
        assert(result.bunches.empty());
        assert(result.skip_set.empty());
    }

    // Second partial_initial before final drops the first chain; only the second chain is reassembled and skipped.
    {
        ParsedPacket p0, p1, p2, p3;
        std::vector<uint8_t> raw0, raw1, raw2, raw3;
        put_bits(raw0, 0, "1111");
        put_bits(raw1, 0, "0000");
        put_bits(raw2, 0, "1010");
        put_bits(raw3, 0, "0101");

        // Chain 1 (pkt 0 and 1)
        ParsedBunch b0;
        b0.channel = 9;
        b0.is_partial = true;
        b0.partial_initial = true;
        b0.partial_final = false;
        b0.bunch_data_bits = 4;
        b0.data_start_bit = 0;
        p0.bunches.push_back(b0);

        ParsedBunch b1;
        b1.channel = 9;
        b1.is_partial = true;
        b1.partial_initial = false;
        b1.partial_final = false;
        b1.bunch_data_bits = 4;
        b1.data_start_bit = 0;
        p1.bunches.push_back(b1);

        // Chain 2 (pkt 2 and 3)
        ParsedBunch b2;
        b2.channel = 9;
        b2.is_partial = true;
        b2.partial_initial = true;
        b2.partial_final = false;
        b2.bunch_data_bits = 4;
        b2.data_start_bit = 0;
        p2.bunches.push_back(b2);

        ParsedBunch b3;
        b3.channel = 9;
        b3.is_partial = true;
        b3.partial_initial = false;
        b3.partial_final = true;
        b3.bunch_data_bits = 4;
        b3.data_start_bit = 0;
        p3.bunches.push_back(b3);

        const std::vector<ReassemblyInput> inputs = {
            {&p0, raw0.data(), raw0.size()},
            {&p1, raw1.data(), raw1.size()},
            {&p2, raw2.data(), raw2.size()},
            {&p3, raw3.data(), raw3.size()},
        };

        const auto result = reassemble_partial_bunches(inputs);
        assert(result.bunches.size() == 1);
        assert(result.bunches[0].source_pkt_first == 2);
        assert(result.bunches[0].source_pkt_last == 3);
        assert(result.bunches[0].total_bits == 8);
        assert(read_bit_string(result.bunches[0].data.data(), result.bunches[0].data.size(), 0, 8) == "10100101");

        // Skip set contains only fragments from the second chain.
        assert(result.skip_set.size() == 2);
        assert(result.skip_set.count(FragmentKey{2, 0}) == 1);
        assert(result.skip_set.count(FragmentKey{3, 0}) == 1);
        assert(result.skip_set.count(FragmentKey{0, 0}) == 0);
        assert(result.skip_set.count(FragmentKey{1, 0}) == 0);
    }

    // Two interleaved channels reassemble independently regardless of output map iteration order.
    {
        ParsedPacket p0, p1;
        std::vector<uint8_t> raw0, raw1;

        put_bits(raw0, 0, "1100");             // ch 11 initial: 4 bits
        put_bits(raw0, 8, "11110000");         // ch 22 initial: 8 bits
        put_bits(raw1, 0, "00001111");         // ch 22 final: 8 bits
        put_bits(raw1, 8, "0011");             // ch 11 final: 4 bits

        // Packet 0: bunch 0 is ch 11, bunch 1 is ch 22
        ParsedBunch p0_b0;
        p0_b0.channel = 11;
        p0_b0.is_partial = true;
        p0_b0.partial_initial = true;
        p0_b0.partial_final = false;
        p0_b0.bunch_data_bits = 4;
        p0_b0.data_start_bit = 0;
        p0.bunches.push_back(p0_b0);

        ParsedBunch p0_b1;
        p0_b1.channel = 22;
        p0_b1.is_partial = true;
        p0_b1.partial_initial = true;
        p0_b1.partial_final = false;
        p0_b1.bunch_data_bits = 8;
        p0_b1.data_start_bit = 8;
        p0.bunches.push_back(p0_b1);

        // Packet 1: bunch 0 is ch 22, bunch 1 is ch 11
        ParsedBunch p1_b0;
        p1_b0.channel = 22;
        p1_b0.is_partial = true;
        p1_b0.partial_initial = false;
        p1_b0.partial_final = true;
        p1_b0.bunch_data_bits = 8;
        p1_b0.data_start_bit = 0;
        p1.bunches.push_back(p1_b0);

        ParsedBunch p1_b1;
        p1_b1.channel = 11;
        p1_b1.is_partial = true;
        p1_b1.partial_initial = false;
        p1_b1.partial_final = true;
        p1_b1.bunch_data_bits = 4;
        p1_b1.data_start_bit = 8;
        p1.bunches.push_back(p1_b1);

        const std::vector<ReassemblyInput> inputs = {
            {&p0, raw0.data(), raw0.size()},
            {&p1, raw1.data(), raw1.size()},
        };

        const auto result = reassemble_partial_bunches(inputs);
        assert(result.bunches.size() == 2);

        // Find bunches by channel without assuming unordered_map iteration order.
        const ReassembledBunch* bunch11 = nullptr;
        const ReassembledBunch* bunch22 = nullptr;
        for (const auto& b : result.bunches) {
            if (b.header.channel == 11) bunch11 = &b;
            if (b.header.channel == 22) bunch22 = &b;
        }
        assert(bunch11 != nullptr);
        assert(bunch22 != nullptr);

        assert(bunch11->total_bits == 8);
        assert(bunch11->source_pkt_first == 0);
        assert(bunch11->source_pkt_last == 1);
        assert(read_bit_string(bunch11->data.data(), bunch11->data.size(), 0, 8) == "11000011");

        assert(bunch22->total_bits == 16);
        assert(bunch22->source_pkt_first == 0);
        assert(bunch22->source_pkt_last == 1);
        assert(read_bit_string(bunch22->data.data(), bunch22->data.size(), 0, 16) == "1111000000001111");

        // Skip set contains all four interleaved fragments with their correct packet and bunch indices.
        assert(result.skip_set.size() == 4);
        assert(result.skip_set.count(FragmentKey{0, 0}) == 1);
        assert(result.skip_set.count(FragmentKey{0, 1}) == 1);
        assert(result.skip_set.count(FragmentKey{1, 0}) == 1);
        assert(result.skip_set.count(FragmentKey{1, 1}) == 1);
    }

    // A null parsed packet is skipped, but subsequent packet indices advance.
    {
        ParsedPacket p0, p2;
        std::vector<uint8_t> raw0, raw2;
        put_bits(raw0, 0, "101");
        put_bits(raw2, 0, "010");

        ParsedBunch b0;
        b0.channel = 15;
        b0.is_partial = true;
        b0.partial_initial = true;
        b0.partial_final = false;
        b0.bunch_data_bits = 3;
        b0.data_start_bit = 0;
        p0.bunches.push_back(b0);

        ParsedBunch b2;
        b2.channel = 15;
        b2.is_partial = true;
        b2.partial_initial = false;
        b2.partial_final = true;
        b2.bunch_data_bits = 3;
        b2.data_start_bit = 0;
        p2.bunches.push_back(b2);

        const std::vector<ReassemblyInput> inputs = {
            {&p0, raw0.data(), raw0.size()},
            {nullptr, nullptr, 0},
            {&p2, raw2.data(), raw2.size()},
        };

        const auto result = reassemble_partial_bunches(inputs);
        assert(result.bunches.size() == 1);
        assert(result.bunches[0].source_pkt_first == 0);
        assert(result.bunches[0].source_pkt_last == 2);
        assert(result.bunches[0].total_bits == 6);
        assert(read_bit_string(result.bunches[0].data.data(), result.bunches[0].data.size(), 0, 6) == "101010");

        assert(result.skip_set.size() == 2);
        assert(result.skip_set.count(FragmentKey{0, 0}) == 1);
        assert(result.skip_set.count(FragmentKey{2, 0}) == 1);
        assert(result.skip_set.count(FragmentKey{1, 0}) == 0);
    }

    // Non-partial bunches interleaved between fragments neither join nor break the partial chain.
    {
        ParsedPacket p0, p1;
        std::vector<uint8_t> raw0, raw1;
        put_bits(raw0, 0, "111");
        put_bits(raw1, 0, "000");              // non-partial payload
        put_bits(raw1, 8, "101");              // partial final payload

        ParsedBunch p0_b0;
        p0_b0.channel = 16;
        p0_b0.is_partial = true;
        p0_b0.partial_initial = true;
        p0_b0.partial_final = false;
        p0_b0.bunch_data_bits = 3;
        p0_b0.data_start_bit = 0;
        p0.bunches.push_back(p0_b0);

        ParsedBunch p1_b0;                     // non-partial bunch
        p1_b0.channel = 16;
        p1_b0.is_partial = false;
        p1_b0.bunch_data_bits = 3;
        p1_b0.data_start_bit = 0;
        p1.bunches.push_back(p1_b0);

        ParsedBunch p1_b1;                     // partial final bunch
        p1_b1.channel = 16;
        p1_b1.is_partial = true;
        p1_b1.partial_initial = false;
        p1_b1.partial_final = true;
        p1_b1.bunch_data_bits = 3;
        p1_b1.data_start_bit = 8;
        p1.bunches.push_back(p1_b1);

        const std::vector<ReassemblyInput> inputs = {
            {&p0, raw0.data(), raw0.size()},
            {&p1, raw1.data(), raw1.size()},
        };

        const auto result = reassemble_partial_bunches(inputs);
        assert(result.bunches.size() == 1);
        assert(result.bunches[0].source_pkt_first == 0);
        assert(result.bunches[0].source_pkt_last == 1);
        assert(result.bunches[0].total_bits == 6);
        assert(read_bit_string(result.bunches[0].data.data(), result.bunches[0].data.size(), 0, 6) == "111101");

        // Only partial fragments are placed in the skip set; non-partial bunch is untouched.
        assert(result.skip_set.size() == 2);
        assert(result.skip_set.count(FragmentKey{0, 0}) == 1);
        assert(result.skip_set.count(FragmentKey{1, 1}) == 1);
        assert(result.skip_set.count(FragmentKey{1, 0}) == 0);
    }

    // Payload overrun past raw_len reads as zero bits while still counting toward total_bits.
    {
        ParsedPacket p0, p1;
        // raw0 has 1 byte with 1s in bits 4..7; bits past byte 0 are beyond raw_len.
        const std::vector<uint8_t> raw0 = {0xF0};
        // raw1 has 1 byte with 1s in bits 0..3.
        const std::vector<uint8_t> raw1 = {0x0F};

        ParsedBunch b0;
        b0.channel = 19;
        b0.is_partial = true;
        b0.partial_initial = true;
        b0.partial_final = false;
        b0.bunch_data_bits = 12;               // 4 valid bits + 8 overrun bits
        b0.data_start_bit = 4;
        p0.bunches.push_back(b0);

        ParsedBunch b1;
        b1.channel = 19;
        b1.is_partial = true;
        b1.partial_initial = false;
        b1.partial_final = true;
        b1.bunch_data_bits = 4;
        b1.data_start_bit = 0;
        p1.bunches.push_back(b1);

        const std::vector<ReassemblyInput> inputs = {
            {&p0, raw0.data(), raw0.size()},
            {&p1, raw1.data(), raw1.size()},
        };

        const auto result = reassemble_partial_bunches(inputs);
        assert(result.bunches.size() == 1);
        const auto& bunch = result.bunches[0];
        assert(bunch.total_bits == 12 + 4);
        assert(bunch.header.bunch_data_bits == 16);
        assert(bunch.data.size() == 2);

        // Bits 0..3 are 1s, overrun bits 4..11 are 0s, bits 12..15 are 1s.
        assert(read_bit_string(bunch.data.data(), bunch.data.size(), 0, 16) == "1111000000001111");

        // Decoded uint16 agrees with traced little-endian byte pattern (0x0F, 0xF0).
        size_t at = 0;
        assert(ue5::read_bits(bunch.data.data(), bunch.data.size(), at, 16) == 0xF00F);
        assert(at == 16);

        assert(result.skip_set.size() == 2);
        assert(result.skip_set.count(FragmentKey{0, 0}) == 1);
        assert(result.skip_set.count(FragmentKey{1, 0}) == 1);
    }

    std::cout << "test_bunch_reassembler: all cases passed\n";
    return 0;
}
