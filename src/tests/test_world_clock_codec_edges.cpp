// Edge behaviors of the world clock codec: canonical byte layouts, zero epoch, negative and fractional time, 12 Hz stepping, and IEEE-754 precision.
#include "protocol/emit/world_clock_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::WorldClockCodec;

namespace {

// Reads each field of the 91-bit world clock bunch back with the independent ue5 readers.
struct DecodedBlock {
    uint64_t flag_rep_layout = 0;
    uint64_t flag_actor = 0;
    uint64_t payload_bits = 0;
    size_t   payload_start = 0;
    uint64_t checksum_bit = 0;
    uint64_t handle = 0;
    double   seconds = 0.0;
    uint64_t raw_double = 0;
    uint64_t end_of_stream = 0;
    size_t   total_bits = 0;
};

DecodedBlock decode_block(const BunchWriter& block) {
    DecodedBlock d;
    const uint8_t* data = block.data();
    const size_t len = block.byte_size();
    size_t at = 0;

    d.flag_rep_layout = ue5::read_bits(data, len, at, 1);
    d.flag_actor = ue5::read_bits(data, len, at, 1);
    d.payload_bits = ue5::read_sip(data, len, at);
    d.payload_start = at;

    d.checksum_bit = ue5::read_bits(data, len, at, 1);
    d.handle = ue5::read_sip(data, len, at);
    d.raw_double = ue5::read_bits(data, len, at, 64);
    std::memcpy(&d.seconds, &d.raw_double, sizeof(double));
    d.end_of_stream = ue5::read_sip(data, len, at);
    d.total_bits = at;

    assert(at - d.payload_start == d.payload_bits);
    assert(at == block.bit_pos());
    return d;
}

}  // namespace

int main() {
    // The handle is measured 23, explicitly not the counted 18th ClassRep property.
    assert(WorldClockCodec::kWorldTimeHandle != 18u);

    // Canonical byte layout for 0.0 seconds (server epoch / bootstrap baseline).
    const auto block_zero = WorldClockCodec::world_time(0.0);
    assert(block_zero.bit_pos() == 91u);
    assert(block_zero.byte_size() == 12u);
    assert(block_zero.byte_size() == (block_zero.bit_pos() + 7u) / 8u);
    const uint8_t kExpectedZero[12] = {
        0x8b, 0x72, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };
    assert(std::memcmp(block_zero.data(), kExpectedZero, sizeof(kExpectedZero)) == 0);
    const auto d_zero = decode_block(block_zero);
    assert(d_zero.flag_rep_layout == 1u);
    assert(d_zero.flag_actor == 1u);
    assert(d_zero.payload_bits == 81u);
    assert(d_zero.checksum_bit == 0u);
    assert(d_zero.handle == 23u);
    assert(d_zero.raw_double == 0u);
    assert(d_zero.seconds == 0.0);
    assert(!std::signbit(d_zero.seconds));
    assert(d_zero.end_of_stream == 0u);

    // Canonical byte layout for 1.0 second: double exponent 0x3ff spans bytes 8, 9, 10.
    const auto block_one = WorldClockCodec::world_time(1.0);
    assert(block_one.bit_pos() == 91u);
    assert(block_one.byte_size() == 12u);
    const uint8_t kExpectedOne[12] = {
        0x8b, 0x72, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0xff, 0x01, 0x00
    };
    assert(std::memcmp(block_one.data(), kExpectedOne, sizeof(kExpectedOne)) == 0);
    const auto d_one = decode_block(block_one);
    assert(d_one.raw_double == 0x3ff0000000000000ULL);
    assert(d_one.seconds == 1.0);

    // Negative zero (-0.0) preserves IEEE-754 sign bit at out bit 82 (byte 10 bit 2).
    const auto block_neg_zero = WorldClockCodec::world_time(-0.0);
    assert(block_neg_zero.bit_pos() == 91u);
    assert(block_neg_zero.byte_size() == 12u);
    const uint8_t kExpectedNegZero[12] = {
        0x8b, 0x72, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00
    };
    assert(std::memcmp(block_neg_zero.data(), kExpectedNegZero, sizeof(kExpectedNegZero)) == 0);
    const auto d_neg_zero = decode_block(block_neg_zero);
    assert(d_neg_zero.raw_double == 0x8000000000000000ULL);
    assert(d_neg_zero.seconds == 0.0);
    assert(std::signbit(d_neg_zero.seconds));

    // Negative time (-1.0) combines exponent and sign bit into byte 10 (0x05).
    const auto block_neg_one = WorldClockCodec::world_time(-1.0);
    assert(block_neg_one.bit_pos() == 91u);
    assert(block_neg_one.byte_size() == 12u);
    const uint8_t kExpectedNegOne[12] = {
        0x8b, 0x72, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0xff, 0x05, 0x00
    };
    assert(std::memcmp(block_neg_one.data(), kExpectedNegOne, sizeof(kExpectedNegOne)) == 0);
    const auto d_neg_one = decode_block(block_neg_one);
    assert(d_neg_one.raw_double == 0xbff0000000000000ULL);
    assert(d_neg_one.seconds == -1.0);

    // Fractional power of two (0.5): double bit 52 is 0 leaving byte 8 zeroed.
    const auto block_half = WorldClockCodec::world_time(0.5);
    assert(block_half.bit_pos() == 91u);
    assert(block_half.byte_size() == 12u);
    const uint8_t kExpectedHalf[12] = {
        0x8b, 0x72, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x01, 0x00
    };
    assert(std::memcmp(block_half.data(), kExpectedHalf, sizeof(kExpectedHalf)) == 0);
    const auto d_half = decode_block(block_half);
    assert(d_half.raw_double == 0x3fe0000000000000ULL);
    assert(d_half.seconds == 0.5);

    // Exact bit offsets: header flags at 0..1, checksum at 10, and EOS at 83.
    assert(ue5::read_bits_at(block_zero.data(), block_zero.byte_size(), 0, 1) == 1u);
    assert(ue5::read_bits_at(block_zero.data(), block_zero.byte_size(), 1, 1) == 1u);
    assert(ue5::read_bits_at(block_zero.data(), block_zero.byte_size(), 10, 1) == 0u);
    assert(ue5::read_bits_at(block_zero.data(), block_zero.byte_size(), 83, 8) == 0u);

    // Capture advance of 14.074 seconds over 14.0 seconds wall clock cited in world_clock_codec.h.
    const double capture_advance = 14.074;
    const auto block_capture = WorldClockCodec::world_time(capture_advance);
    const auto d_capture = decode_block(block_capture);
    assert(d_capture.seconds == capture_advance);
    assert(d_capture.handle == 23u);
    assert(d_capture.payload_bits == 81u);
    assert(d_capture.total_bits == 91u);

    // 12 Hz send rate cited in world_clock_codec.h: 12 sequential ticks accumulate to 1.0 second.
    const double tick_step = 1.0 / 12.0;
    double accumulated_time = 0.0;
    auto prev_tick_block = WorldClockCodec::world_time(accumulated_time);
    for (int step = 1; step <= 12; ++step) {
        accumulated_time += tick_step;
        const auto tick_block = WorldClockCodec::world_time(accumulated_time);
        assert(tick_block.bit_pos() == 91u);
        assert(tick_block.byte_size() == 12u);
        assert(std::memcmp(tick_block.data(), prev_tick_block.data(), 12) != 0);

        const auto cur_d = decode_block(tick_block);
        const auto prev_d = decode_block(prev_tick_block);
        assert(cur_d.handle == 23u);
        assert(cur_d.payload_bits == 81u);
        assert(cur_d.checksum_bit == 0u);
        assert(cur_d.end_of_stream == 0u);
        assert(cur_d.seconds > prev_d.seconds);
        assert(std::abs((cur_d.seconds - prev_d.seconds) - tick_step) < 1e-15);

        prev_tick_block = tick_block;
    }
    assert(std::abs(decode_block(prev_tick_block).seconds - 1.0) < 1e-15);

    // Double precision: 53-bit mantissa value preserves precision that 32-bit float loses.
    const double high_precision = 1234567.890123456;
    const auto block_precise = WorldClockCodec::world_time(high_precision);
    const auto d_precise = decode_block(block_precise);
    assert(d_precise.seconds == high_precision);
    assert(d_precise.seconds != static_cast<double>(static_cast<float>(high_precision)));

    // Extreme IEEE-754 values preserve the 91-bit length, 81-bit payload, and handle 23 framing.
    const double denorm = std::numeric_limits<double>::denorm_min();
    const auto block_denorm = WorldClockCodec::world_time(denorm);
    const auto d_denorm = decode_block(block_denorm);
    assert(d_denorm.seconds == denorm);
    assert(d_denorm.total_bits == 91u);

    const double norm_min = std::numeric_limits<double>::min();
    const auto block_norm_min = WorldClockCodec::world_time(norm_min);
    const auto d_norm_min = decode_block(block_norm_min);
    assert(d_norm_min.seconds == norm_min);
    assert(d_norm_min.total_bits == 91u);

    const double d_max = std::numeric_limits<double>::max();
    const auto block_max = WorldClockCodec::world_time(d_max);
    const auto d_max_dec = decode_block(block_max);
    assert(d_max_dec.seconds == d_max);
    assert(d_max_dec.total_bits == 91u);

    const double inf_pos = std::numeric_limits<double>::infinity();
    const auto block_inf = WorldClockCodec::world_time(inf_pos);
    const auto d_inf = decode_block(block_inf);
    assert(std::isinf(d_inf.seconds) && d_inf.seconds > 0.0);
    assert(d_inf.total_bits == 91u);

    const double inf_neg = -std::numeric_limits<double>::infinity();
    const auto block_neginf = WorldClockCodec::world_time(inf_neg);
    const auto d_neginf = decode_block(block_neginf);
    assert(std::isinf(d_neginf.seconds) && d_neginf.seconds < 0.0);
    assert(d_neginf.total_bits == 91u);

    const double qnan = std::numeric_limits<double>::quiet_NaN();
    const auto block_nan = WorldClockCodec::world_time(qnan);
    const auto d_nan = decode_block(block_nan);
    assert(std::isnan(d_nan.seconds));
    assert(d_nan.handle == 23u);
    assert(d_nan.payload_bits == 81u);
    assert(d_nan.total_bits == 91u);

    // Idempotence and zero-padded trailing bits in the 12th byte.
    const auto idemp_1 = WorldClockCodec::world_time(9876.54321);
    const auto idemp_2 = WorldClockCodec::world_time(9876.54321);
    assert(idemp_1.bit_pos() == idemp_2.bit_pos());
    assert(idemp_1.byte_size() == idemp_2.byte_size());
    assert(std::memcmp(idemp_1.data(), idemp_2.data(), idemp_1.byte_size()) == 0);
    assert((idemp_1.bytes()[11] >> 3) == 0u);

    std::cout << "world clock codec edges: canonical byte layouts, zero epoch, negative/fractional time, 12 Hz stepping, IEEE-754 precision\n";
    return 0;
}
