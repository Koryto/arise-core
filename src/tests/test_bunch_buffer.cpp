// Unit tests for BunchBuffer bit packing, UE5 wire encodings, and buffer lifecycle.
#include "protocol/bunch_builder.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

using aoc::protocol::BunchBuffer;

int main() {
    // write_bits with n=0 appends zero bits without modifying bit count or byte size.
    {
        BunchBuffer b0;
        b0.write_bits(0xABCDULL, 0);
        assert(b0.bit_count() == 0);
        assert(b0.byte_size() == 0);
    }

    // write_bits masks an all-ones value to exactly n bits for all bit widths from 1 to 64.
    for (int n = 1; n <= 64; ++n) {
        BunchBuffer buf;
        const uint64_t all_ones = ~0ULL;
        buf.write_bits(all_ones, n);
        assert(buf.bit_count() == static_cast<std::size_t>(n));
        assert(buf.byte_size() == (static_cast<std::size_t>(n) + 7) / 8);

        std::size_t at = 0;
        const uint64_t got = ue5::read_bits(buf.bytes().data(), buf.byte_size(), at, n);
        const uint64_t expected = (n == 64) ? ~0ULL : ((1ULL << n) - 1ULL);
        assert(got == expected);
        assert(at == static_cast<std::size_t>(n));
    }

    // write_bits masks an alternating bit pattern to exactly n bits for all bit widths from 1 to 64.
    for (int n = 1; n <= 64; ++n) {
        BunchBuffer buf;
        const uint64_t pattern = 0xAAAAAAAAAAAAAAAAULL;
        buf.write_bits(pattern, n);
        assert(buf.bit_count() == static_cast<std::size_t>(n));
        assert(buf.byte_size() == (static_cast<std::size_t>(n) + 7) / 8);

        std::size_t at = 0;
        const uint64_t got = ue5::read_bits(buf.bytes().data(), buf.byte_size(), at, n);
        const uint64_t expected = (n == 64) ? pattern : (pattern & ((1ULL << n) - 1ULL));
        assert(got == expected);
        assert(at == static_cast<std::size_t>(n));
    }

    // write_bits packs mixed bit widths back-to-back across unaligned byte boundaries.
    {
        BunchBuffer mixed_buf;
        mixed_buf.write_bits(5ULL, 3);
        mixed_buf.write_bits(1ULL, 1);
        mixed_buf.write_bits(341ULL, 9);
        mixed_buf.write_bits(87381ULL, 17);
        mixed_buf.write_bits(21ULL, 5);
        mixed_buf.write_bits(0xFEDCBA9876543210ULL, 64);
        mixed_buf.write_bits(2ULL, 2);

        constexpr std::size_t kMixedTotalBits = 3 + 1 + 9 + 17 + 5 + 64 + 2; // 101 bits
        assert(mixed_buf.bit_count() == kMixedTotalBits);
        assert(mixed_buf.byte_size() == (kMixedTotalBits + 7) / 8);

        std::size_t at = 0;
        assert(ue5::read_bits(mixed_buf.bytes().data(), mixed_buf.byte_size(), at, 3) == 5ULL);
        assert(at == 3);
        assert(ue5::read_bits(mixed_buf.bytes().data(), mixed_buf.byte_size(), at, 1) == 1ULL);
        assert(at == 4);
        assert(ue5::read_bits(mixed_buf.bytes().data(), mixed_buf.byte_size(), at, 9) == 341ULL);
        assert(at == 13);
        assert(ue5::read_bits(mixed_buf.bytes().data(), mixed_buf.byte_size(), at, 17) == 87381ULL);
        assert(at == 30);
        assert(ue5::read_bits(mixed_buf.bytes().data(), mixed_buf.byte_size(), at, 5) == 21ULL);
        assert(at == 35);
        assert(ue5::read_bits(mixed_buf.bytes().data(), mixed_buf.byte_size(), at, 64) == 0xFEDCBA9876543210ULL);
        assert(at == 99);
        assert(ue5::read_bits(mixed_buf.bytes().data(), mixed_buf.byte_size(), at, 2) == 2ULL);
        assert(at == 101);
        assert(at == mixed_buf.bit_count());
    }

    // write_sip encodes 7-bit chunks with continuation bits matching 8 * ceil(sig_bits / 7) and reads back via read_sip.
    {
        const uint64_t sip_values[] = {
            0ULL,
            1ULL,
            127ULL,
            128ULL,
            16383ULL,
            16384ULL,
            2097151ULL,
            2097152ULL,
            0xFFFFFFFFULL,
            0x100000000ULL,
            UINT64_MAX
        };

        for (uint64_t val : sip_values) {
            BunchBuffer sbuf;
            sbuf.write_sip(val);

            // Compute significant bits: bit position of highest 1-bit, minimum 1 byte (8 bits).
            std::size_t sig_bits = 0;
            uint64_t tmp = val;
            while (tmp > 0) {
                ++sig_bits;
                tmp >>= 1;
            }
            const std::size_t expected_bytes = (sig_bits == 0) ? 1 : ((sig_bits + 6) / 7);
            const std::size_t expected_bits = expected_bytes * 8;

            assert(sbuf.bit_count() == expected_bits);
            assert(sbuf.byte_size() == expected_bytes);

            std::size_t at = 0;
            const uint64_t read_val = ue5::read_sip(sbuf.bytes().data(), sbuf.byte_size(), at);
            assert(read_val == val);
            assert(at == expected_bits);
            assert(at == sbuf.bit_count());
        }
    }

    // write_sip streams multiple variable-length varints back-to-back without intervening padding.
    {
        const uint64_t stream_values[] = {
            0ULL, 127ULL, 128ULL, 16383ULL, 16384ULL, 2097151ULL, 2097152ULL, 0xFFFFFFFFULL, UINT64_MAX
        };
        BunchBuffer stream_buf;
        for (uint64_t val : stream_values) {
            stream_buf.write_sip(val);
        }
        std::size_t at = 0;
        for (uint64_t val : stream_values) {
            const uint64_t read_val = ue5::read_sip(stream_buf.bytes().data(), stream_buf.byte_size(), at);
            assert(read_val == val);
        }
        assert(at == stream_buf.bit_count());
    }

    // write_serialize_int writes zero bits when max_val is 0 or 1.
    {
        BunchBuffer zero_max_buf;
        zero_max_buf.write_serialize_int(0, 0);
        assert(zero_max_buf.bit_count() == 0);
        assert(zero_max_buf.byte_size() == 0);
        zero_max_buf.write_serialize_int(0, 1);
        assert(zero_max_buf.bit_count() == 0);
        assert(zero_max_buf.byte_size() == 0);
    }

    // write_serialize_int matches read_serialize_int and serialize_int_bit_count for all values below small max bounds.
    {
        const uint32_t exhaustive_maxes[] = {2, 3, 7, 8, 9, 100, 256};
        for (uint32_t max_val : exhaustive_maxes) {
            for (uint32_t val = 0; val < max_val; ++val) {
                BunchBuffer sibuf;
                sibuf.write_serialize_int(val, max_val);
                const std::size_t expected_bits = ue5::serialize_int_bit_count(val, max_val);
                assert(sibuf.bit_count() == expected_bits);
                assert(sibuf.byte_size() == (expected_bits + 7) / 8);

                std::size_t at = 0;
                const uint32_t read_val = ue5::read_serialize_int(
                    sibuf.bytes().data(), sibuf.byte_size(), at, max_val);
                assert(read_val == val);
                assert(at == expected_bits);
                assert(at == sibuf.bit_count());
            }
        }
    }

    // write_serialize_int matches read_serialize_int and serialize_int_bit_count for sampled values at large max bounds.
    {
        const uint32_t sample_maxes[] = {1000u, 0x7fffffffu};
        for (uint32_t max_val : sample_maxes) {
            const uint32_t samples[] = {0u, 1u, max_val / 2u, max_val - 1u};
            for (uint32_t val : samples) {
                BunchBuffer sibuf;
                sibuf.write_serialize_int(val, max_val);
                const std::size_t expected_bits = ue5::serialize_int_bit_count(val, max_val);
                assert(sibuf.bit_count() == expected_bits);
                assert(sibuf.byte_size() == (expected_bits + 7) / 8);

                std::size_t at = 0;
                const uint32_t read_val = ue5::read_serialize_int(
                    sibuf.bytes().data(), sibuf.byte_size(), at, max_val);
                assert(read_val == val);
                assert(at == expected_bits);
                assert(at == sibuf.bit_count());
            }
        }
    }

    // write_fstring_ansi encodes an empty string as a 32-bit zero count with no payload bytes.
    {
        BunchBuffer empty_str_buf;
        empty_str_buf.write_fstring_ansi("");
        assert(empty_str_buf.bit_count() == 32);
        assert(empty_str_buf.byte_size() == 4);

        std::size_t at = 0;
        const uint64_t count_val = ue5::read_bits(empty_str_buf.bytes().data(), empty_str_buf.byte_size(), at, 32);
        assert(count_val == 0);
        assert(at == 32);
        assert(at == empty_str_buf.bit_count());
    }

    // write_fstring_ansi encodes non-empty strings as 32-bit length (chars + 1) followed by ASCII bytes and NUL.
    {
        BunchBuffer abc_buf;
        abc_buf.write_fstring_ansi("abc");
        assert(abc_buf.bit_count() == 32 + (3 + 1) * 8); // 64 bits = 8 bytes
        assert(abc_buf.byte_size() == 8);

        std::size_t at = 0;
        const uint64_t count_val = ue5::read_bits(abc_buf.bytes().data(), abc_buf.byte_size(), at, 32);
        assert(count_val == 4);
        assert(at == 32);

        const uint64_t char_a = ue5::read_bits(abc_buf.bytes().data(), abc_buf.byte_size(), at, 8);
        assert(char_a == static_cast<uint64_t>('a'));
        assert(at == 40);

        const uint64_t char_b = ue5::read_bits(abc_buf.bytes().data(), abc_buf.byte_size(), at, 8);
        assert(char_b == static_cast<uint64_t>('b'));
        assert(at == 48);

        const uint64_t char_c = ue5::read_bits(abc_buf.bytes().data(), abc_buf.byte_size(), at, 8);
        assert(char_c == static_cast<uint64_t>('c'));
        assert(at == 56);

        const uint64_t char_nul = ue5::read_bits(abc_buf.bytes().data(), abc_buf.byte_size(), at, 8);
        assert(char_nul == 0);
        assert(at == 64);
        assert(at == abc_buf.bit_count());
    }

    // write_raw_bits copies arbitrary bit counts verbatim from source bytes using LSB-first bit indexing.
    {
        const uint8_t raw_src[] = {0b10110001, 0b11010010, 0b01101100, 0b11110000};
        constexpr std::size_t kCopyBits = 25;
        BunchBuffer raw_buf;
        raw_buf.write_raw_bits(raw_src, sizeof(raw_src), kCopyBits);
        assert(raw_buf.bit_count() == kCopyBits);
        assert(raw_buf.byte_size() == 4);

        std::size_t at = 0;
        for (std::size_t i = 0; i < kCopyBits; ++i) {
            const uint64_t expected_bit = (static_cast<uint64_t>(raw_src[i >> 3]) >> (i & 7)) & 1ULL;
            const uint64_t read_bit = ue5::read_bits(raw_buf.bytes().data(), raw_buf.byte_size(), at, 1);
            assert(read_bit == expected_bit);
        }
        assert(at == kCopyBits);
        assert(at == raw_buf.bit_count());
    }

    // write_raw_bits truncates at source buffer boundary when requested bit count exceeds available source bytes.
    {
        const uint8_t raw_src[] = {0xAA, 0x55, 0xCC};
        constexpr std::size_t kAvailableBytes = 2;
        constexpr std::size_t kAvailableBits = kAvailableBytes * 8; // 16 bits
        constexpr std::size_t kRequestedBits = 40; // exceeds source capacity

        BunchBuffer clamped_buf;
        clamped_buf.write_raw_bits(raw_src, kAvailableBytes, kRequestedBits);
        assert(clamped_buf.bit_count() == kAvailableBits);
        assert(clamped_buf.byte_size() == kAvailableBytes);

        std::size_t at = 0;
        for (std::size_t i = 0; i < kAvailableBits; ++i) {
            const uint64_t expected_bit = (static_cast<uint64_t>(raw_src[i >> 3]) >> (i & 7)) & 1ULL;
            const uint64_t read_bit = ue5::read_bits(clamped_buf.bytes().data(), clamped_buf.byte_size(), at, 1);
            assert(read_bit == expected_bit);
        }
        assert(at == kAvailableBits);
        assert(at == clamped_buf.bit_count());
    }

    // write_raw_bits writes zero bits when source byte count is zero.
    {
        const uint8_t raw_src[] = {0x12, 0x34};
        BunchBuffer zero_src_buf;
        zero_src_buf.write_raw_bits(raw_src, 0, 16);
        assert(zero_src_buf.bit_count() == 0);
        assert(zero_src_buf.byte_size() == 0);
    }

    // write_compressed_rotator emits 3 bits (one zero flag per axis) when all rotation components are zero.
    {
        BunchBuffer zero_rot_buf;
        zero_rot_buf.write_compressed_rotator(0, 0, 0);
        assert(zero_rot_buf.bit_count() == 3);
        assert(zero_rot_buf.byte_size() == 1);

        std::size_t at = 0;
        assert(ue5::read_bits(zero_rot_buf.bytes().data(), zero_rot_buf.byte_size(), at, 1) == 0);
        assert(ue5::read_bits(zero_rot_buf.bytes().data(), zero_rot_buf.byte_size(), at, 1) == 0);
        assert(ue5::read_bits(zero_rot_buf.bytes().data(), zero_rot_buf.byte_size(), at, 1) == 0);
        assert(at == 3);
        assert(at == zero_rot_buf.bit_count());
    }

    // write_compressed_rotator emits 17 bits per non-zero axis (flag bit + 16-bit short) for 51 bits total.
    {
        constexpr uint16_t kPitch = 0x1234;
        constexpr uint16_t kYaw   = 0x5678;
        constexpr uint16_t kRoll  = 0x9ABC;

        BunchBuffer nz_rot_buf;
        nz_rot_buf.write_compressed_rotator(kPitch, kYaw, kRoll);
        assert(nz_rot_buf.bit_count() == 17 + 17 + 17); // 51 bits
        assert(nz_rot_buf.byte_size() == 7);

        std::size_t at = 0;
        assert(ue5::read_bits(nz_rot_buf.bytes().data(), nz_rot_buf.byte_size(), at, 1) == 1);
        assert(ue5::read_bits(nz_rot_buf.bytes().data(), nz_rot_buf.byte_size(), at, 16) == kPitch);
        assert(ue5::read_bits(nz_rot_buf.bytes().data(), nz_rot_buf.byte_size(), at, 1) == 1);
        assert(ue5::read_bits(nz_rot_buf.bytes().data(), nz_rot_buf.byte_size(), at, 16) == kYaw);
        assert(ue5::read_bits(nz_rot_buf.bytes().data(), nz_rot_buf.byte_size(), at, 1) == 1);
        assert(ue5::read_bits(nz_rot_buf.bytes().data(), nz_rot_buf.byte_size(), at, 16) == kRoll);
        assert(at == 51);
        assert(at == nz_rot_buf.bit_count());
    }

    // write_compressed_rotator encodes each axis independently with 1 bit for zero or 17 bits for non-zero.
    {
        BunchBuffer mix_rot_buf;
        mix_rot_buf.write_compressed_rotator(0, 0x4321, 0);
        assert(mix_rot_buf.bit_count() == 1 + 17 + 1); // 19 bits
        assert(mix_rot_buf.byte_size() == 3);

        std::size_t at = 0;
        assert(ue5::read_bits(mix_rot_buf.bytes().data(), mix_rot_buf.byte_size(), at, 1) == 0);
        assert(ue5::read_bits(mix_rot_buf.bytes().data(), mix_rot_buf.byte_size(), at, 1) == 1);
        assert(ue5::read_bits(mix_rot_buf.bytes().data(), mix_rot_buf.byte_size(), at, 16) == 0x4321);
        assert(ue5::read_bits(mix_rot_buf.bytes().data(), mix_rot_buf.byte_size(), at, 1) == 0);
        assert(at == 19);
        assert(at == mix_rot_buf.bit_count());
    }

    // write_conditional_vector_stub emits a single bit matching the boolean serialization presence flag.
    {
        BunchBuffer stub_false_buf;
        stub_false_buf.write_conditional_vector_stub(false);
        assert(stub_false_buf.bit_count() == 1);
        assert(stub_false_buf.byte_size() == 1);
        std::size_t at_false = 0;
        assert(ue5::read_bits(stub_false_buf.bytes().data(), stub_false_buf.byte_size(), at_false, 1) == 0);
        assert(at_false == 1);
        assert(at_false == stub_false_buf.bit_count());

        BunchBuffer stub_true_buf;
        stub_true_buf.write_conditional_vector_stub(true);
        assert(stub_true_buf.bit_count() == 1);
        assert(stub_true_buf.byte_size() == 1);
        std::size_t at_true = 0;
        assert(ue5::read_bits(stub_true_buf.bytes().data(), stub_true_buf.byte_size(), at_true, 1) == 1);
        assert(at_true == 1);
        assert(at_true == stub_true_buf.bit_count());
    }

    // reset clears bit count and byte size to 0 and produces identical byte content to a fresh buffer.
    {
        BunchBuffer reset_buf;
        assert(reset_buf.bit_count() == 0);
        assert(reset_buf.byte_size() == 0);

        // Populate with an initial payload
        reset_buf.write_bits(0xABCDULL, 16);
        reset_buf.write_fstring_ansi("initial");
        assert(reset_buf.bit_count() > 0);
        assert(reset_buf.byte_size() > 0);

        reset_buf.reset();
        assert(reset_buf.bit_count() == 0);
        assert(reset_buf.byte_size() == 0);

        // Write an identical payload into reset buffer and fresh buffer
        reset_buf.write_bits(0xFEEDFACECAFEULL, 48);
        reset_buf.write_fstring_ansi("reused");
        reset_buf.write_compressed_rotator(1, 2, 3);

        BunchBuffer fresh_buf;
        fresh_buf.write_bits(0xFEEDFACECAFEULL, 48);
        fresh_buf.write_fstring_ansi("reused");
        fresh_buf.write_compressed_rotator(1, 2, 3);

        assert(reset_buf.bit_count() == fresh_buf.bit_count());
        assert(reset_buf.byte_size() == fresh_buf.byte_size());
        assert(reset_buf.bytes() == fresh_buf.bytes());
    }

    // byte_size equals ceil(bit_count / 8) monotonically across progressive single-bit appends.
    {
        BunchBuffer step_buf;
        for (std::size_t bits = 0; bits <= 65; ++bits) {
            const std::size_t expected_ceil_bytes = (bits + 7) / 8;
            assert(step_buf.bit_count() == bits);
            assert(step_buf.byte_size() == expected_ceil_bytes);
            step_buf.write_bits(1ULL, 1);
        }
    }

    // Const and non-const bytes accessors both return references to the internal buffer storage.
    {
        BunchBuffer accessor_buf;
        accessor_buf.write_bits(0x42ULL, 8);
        const BunchBuffer& const_ref = accessor_buf;
        assert(const_ref.bytes().size() == 1);
        assert(const_ref.bytes()[0] == 0x42);

        // Modifying underlying data via non-const bytes() is immediately reflected via const bytes()
        accessor_buf.bytes()[0] = 0x99;
        assert(const_ref.bytes()[0] == 0x99);
    }

    std::cout << "test_bunch_buffer: all BunchBuffer assertions passed\n";
    return 0;
}
