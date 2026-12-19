#include "net/connection/sulv_scanner.h"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

// Writes `bits` from `value` LSB-first at `bit_pos` into `buf` (matching UE5 bit-packing).
void write_bits(std::vector<uint8_t>& buf, size_t& bit_pos, uint64_t value, unsigned count) {
    for (unsigned i = 0; i < count; ++i, ++bit_pos) {
        if ((value >> i) & 1u)
            buf[bit_pos >> 3] |= static_cast<uint8_t>(1u << (bit_pos & 7));
    }
}

void write_bytes_at_shift(std::vector<uint8_t>& buf, size_t& bit_pos, const std::string& text) {
    for (unsigned char c : text) write_bits(buf, bit_pos, c, 8);
}

}  // namespace

int main() {
    using aoc::net::SulvScanner;

    // 1. extract_bunch_bytes parity across all 8 bit alignments + leftover tail bits.
    {
        std::vector<uint8_t> raw(32, 0);
        for (size_t i = 0; i < raw.size(); ++i) raw[i] = static_cast<uint8_t>((i * 73u + 19u) & 0xFFu);

        std::vector<uint8_t> out;
        for (size_t shift = 0; shift < 8; ++shift) {
            for (size_t bit_count : {size_t{0}, size_t{5}, size_t{8}, size_t{13}, size_t{64}, size_t{99}}) {
                SulvScanner::extract_bunch_bytes(raw.data(), raw.size(), shift, bit_count, out);
                const size_t expected_bytes = (bit_count + 7) / 8;
                assert(out.size() == expected_bytes);
                for (size_t b = 0; b < bit_count; ++b) {
                    const size_t src_bit = shift + b;
                    const uint8_t want = static_cast<uint8_t>((raw[src_bit >> 3] >> (src_bit & 7)) & 1u);
                    const uint8_t got = static_cast<uint8_t>((out[b >> 3] >> (b & 7)) & 1u);
                    assert(got == want);
                }
                // High padding bits in partial last byte must be zero.
                if (bit_count % 8 != 0) {
                    const uint8_t high_mask = static_cast<uint8_t>(~((1u << (bit_count % 8)) - 1u));
                    assert((out.back() & high_mask) == 0);
                }
            }
        }
    }

    // 2. may_contain_generated_marker detects "_Generated_/" at EVERY bit shift 0..7.
    {
        const std::string payload = "/Game/World/_Generated_/Cell_X0_Y0";
        for (size_t shift = 0; shift < 8; ++shift) {
            std::vector<uint8_t> buf(64, 0);
            size_t pos = shift;
            write_bits(buf, pos, 0xA5u, 8);
            write_bytes_at_shift(buf, pos, payload);
            assert(SulvScanner::may_contain_generated_marker(buf.data(), buf.size(), shift, pos));
        }

        // Typical movement packet payload without "_Gen" is cleanly rejected.
        std::vector<uint8_t> move_pkt(64, 0);
        for (size_t i = 0; i < move_pkt.size(); ++i) move_pkt[i] = static_cast<uint8_t>((i * 29u + 7u) & 0xFFu);
        assert(!SulvScanner::may_contain_generated_marker(move_pkt.data(), move_pkt.size(), 3, 500));

        // Too short (< 12 bytes) is rejected even if "_Gen" appears.
        const uint8_t short_buf[8] = {'_', 'G', 'e', 'n', 'e', 'r', 'a', 't'};
        assert(!SulvScanner::may_contain_generated_marker(short_buf, sizeof(short_buf), 0, 64));
    }

    // 3. find_ascii_generated matches byte-aligned marker and skips false '_' prefixes.
    {
        const std::string s = "foo_bar_baz_Generated_/StreamCell_12";
        const auto pos = SulvScanner::find_ascii_generated(
            reinterpret_cast<const uint8_t*>(s.data()), s.size());
        assert(pos.has_value() && *pos == 11);

        const std::string absent = "foo_bar_Gen_not_generated";
        assert(!SulvScanner::find_ascii_generated(
            reinterpret_cast<const uint8_t*>(absent.data()), absent.size()).has_value());
    }

    std::cout << "test_sulv_scanner: all passed\n";
    return 0;
}
