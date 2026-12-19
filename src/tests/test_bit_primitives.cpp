// ue5::read_bits and ue5::write_bits (protocol/wire/ue5_primitives.cpp), a byte per step, against the one-bit loops
// they replaced, on random offsets, widths, values and buffers. Every codec, emitter and packet frame reads and
// writes through these two, so neither may change a bit of what goes on or comes off the wire.
//
//   * write_bits: into a buffer of random noise (so "bits outside the field are untouched" is tested, not assumed),
//     offsets 0..70, widths 0..64, and one round in four with a capacity that cuts the field short -- the dropped
//     bits are not written and the offset still advances by the width.
//   * read_bits: the same offsets and widths over noise, with a length that cuts the field short -- what lies past
//     it reads as zero.
//   * write_sip / read_sip: SerializeIntPacked round-trips through both at every alignment.
//   * fields of 63, 64, 65 and 130 bits: wider than the uint64_t value is defined (its 64 bits, zeros past them)
//     and free of undefined shifts under -fsanitize=undefined (#1416).
//   * write_serialize_int: the bits the per-bit loop it replaced wrote, values in and out of range.
//
// The suite builds with -DNDEBUG, so CHECK aborts in every build.
#include "protocol/wire/ue5_primitives.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

static int g_checks = 0;
#define CHECK(condition, message)                                             \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(condition)) {                                                   \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, message); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

namespace {

std::mt19937_64 rng(0xb175b175b175ULL);

std::vector<uint8_t> noise(size_t bytes) {
    std::vector<uint8_t> out(bytes);
    for (auto& b : out) b = static_cast<uint8_t>(rng());
    return out;
}

// The loops the two replaced, verbatim.
void write_bits_bitwise(uint8_t* data, size_t data_cap, size_t& bit_off, uint64_t value, int count) {
    for (int i = 0; i < count; ++i) {
        size_t byte_idx = (bit_off + i) / 8;
        int    bit_idx  = (bit_off + i) % 8;
        if (byte_idx < data_cap) {
            if ((value >> i) & 1)
                data[byte_idx] |= (1 << bit_idx);
            else
                data[byte_idx] &= ~(1 << bit_idx);
        }
    }
    bit_off += count;
}

uint64_t read_bits_bitwise(const uint8_t* data, size_t data_len, size_t& bit_off, int count) {
    uint64_t val = 0;
    for (int i = 0; i < count; ++i) {
        size_t byte_idx = (bit_off + i) / 8;
        int    bit_idx  = (bit_off + i) % 8;
        if (byte_idx < data_len) {
            val |= static_cast<uint64_t>((data[byte_idx] >> bit_idx) & 1) << i;
        }
    }
    bit_off += count;
    return val;
}

void write_bits_matches_the_bitwise_loop() {
    for (int round = 0; round < 200000; ++round) {
        const size_t off = rng() % 71;
        const int count = static_cast<int>(rng() % 65);
        const uint64_t value = rng();
        const size_t room = (off + count + 7) / 8 + 2;
        const size_t cap = rng() % 4 ? room : rng() % (room + 1);
        const auto start = noise(room + 2);
        auto want = start, got = start;
        size_t want_off = off, got_off = off;
        write_bits_bitwise(want.data(), cap, want_off, value, count);
        ue5::write_bits(got.data(), cap, got_off, value, count);
        CHECK(got_off == want_off && got_off == off + count, "the offset advances by count, dropped bits included");
        CHECK(got == want, "write_bits writes the bits the loop wrote and nothing else");
    }
    std::printf("  [ok] write_bits == the bitwise loop (200000 random fields, noise around them, capacity cuts)\n");
}

void read_bits_matches_the_bitwise_loop() {
    for (int round = 0; round < 200000; ++round) {
        const size_t off = rng() % 71;
        const int count = static_cast<int>(rng() % 65);
        const size_t room = (off + count + 7) / 8 + 1;
        const size_t len = rng() % 4 ? room : rng() % (room + 1);
        const auto data = noise(room);
        size_t want_off = off, got_off = off;
        const uint64_t want = read_bits_bitwise(data.data(), len, want_off, count);
        const uint64_t got = ue5::read_bits(data.data(), len, got_off, count);
        CHECK(got_off == want_off && got_off == off + count, "the offset advances by count");
        CHECK(got == want, "read_bits reads what the loop read, zeros past the buffer");
    }
    std::printf("  [ok] read_bits == the bitwise loop (200000 random fields, length cuts)\n");
}

void sip_round_trips_at_every_alignment() {
    for (int round = 0; round < 50000; ++round) {
        const size_t off = rng() % 64;
        const uint64_t value = rng() >> (rng() % 64);
        std::vector<uint8_t> buf(32, 0);
        size_t w = off, r = off;
        ue5::write_sip(buf.data(), buf.size(), w, value);
        CHECK(ue5::read_sip(buf.data(), buf.size(), r) == value && r == w, "SerializeIntPacked round-trips");
    }
    std::printf("  [ok] write_sip / read_sip round-trip (50000 values, every alignment)\n");
}

// Fields at and around the value's width (#1416): 63 and 64 bits carry the whole value; 65 and 130 carry its 64 bits
// and zeros past them, as a codec skipping a 130-bit struct writes and reads it. Before, the shift by the bits done
// reached 64 in such a field (undefined; on x86 the high bits wrapped into the low end of the value).
void fields_around_the_value_width_round_trip() {
    constexpr int kWidth = ue5::kBitsValueWidth;
    constexpr uint64_t kPattern = 0xF0E1D2C3B4A59687ULL;  // every byte different, top bit set
    struct Field {
        int width;
        uint64_t value;
    };
    constexpr int kCoolingCommissionBits = 130;  // the element test_mayor_commission_codec_edges writes in one call
    const Field fields[] = {
        {kWidth - 1, kPattern >> 1}, {kWidth, kPattern}, {kWidth + 1, kPattern}, {kCoolingCommissionBits, kPattern}};
    const auto bit_at = [](const std::vector<uint8_t>& buf, size_t bit) {
        return ue5::read_bits_at(buf.data(), buf.size(), bit, 1);
    };
    for (const auto& field : fields) {
        for (size_t off = 0; off < 16; ++off) {
            const size_t end = off + static_cast<size_t>(field.width);
            const auto start = noise((end + 7) / 8 + 2);
            auto buf = start;
            size_t w = off;
            ue5::write_bits(buf.data(), buf.size(), w, field.value, field.width);
            CHECK(w == end, "a wide write advances the offset by its width");
            size_t r = off;
            CHECK(ue5::read_bits(buf.data(), buf.size(), r, field.width) == field.value && r == end,
                  "the field reads back as the value written, the offset past it");
            for (size_t at = off + kWidth; at < end; at += kWidth) {
                const int chunk = static_cast<int>(std::min<size_t>(kWidth, end - at));
                CHECK(ue5::read_bits_at(buf.data(), buf.size(), at, chunk) == 0, "past the value's 64 bits: zeros");
            }
            for (size_t bit = 0; bit < buf.size() * 8; ++bit) {
                if (bit >= off && bit < end) continue;
                CHECK(bit_at(buf, bit) == bit_at(start, bit), "no bit outside the field moves");
            }
            // A wide read of noise: the low 64 bits, whatever lies past them.
            const auto random = noise(buf.size());
            size_t wide = off;
            CHECK(ue5::read_bits(random.data(), random.size(), wide, field.width) ==
                          ue5::read_bits_at(random.data(), random.size(), off, std::min(field.width, kWidth)) &&
                      wide == end,
                  "a wide read returns the field's low 64 bits and skips the rest");
        }
    }
    std::printf("  [ok] fields of 63, 64, 65 and 130 bits round-trip at every alignment, zeros past 64 bits\n");
}

}  // namespace

// The loop write_serialize_int replaced.
void write_serialize_int_bitwise(uint8_t* data, size_t cap, size_t& off, uint32_t value, uint32_t max_val) {
    if (max_val <= 1) return;
    uint32_t new_val = 0, mask = 1;
    while (new_val + mask < max_val && mask != 0) {
        ue5::write_bits(data, cap, off, (value & mask) ? 1 : 0, 1);
        if (value & mask) new_val |= mask;
        mask <<= 1;
    }
}

void write_serialize_int_matches_the_bitwise_loop() {
    for (int round = 0; round < 200000; ++round) {
        const uint32_t max_val = round % 5 == 0 ? static_cast<uint32_t>(rng()) : static_cast<uint32_t>(rng() % 70000);
        const uint32_t value = round % 3 == 0 ? static_cast<uint32_t>(rng()) : (max_val ? static_cast<uint32_t>(rng()) % max_val : 0);
        const size_t start = rng() % 71;
        const size_t cap = rng() % 4 ? (start + 40) / 8 + 1 : rng() % ((start + 40) / 8 + 2);
        const auto noise_buf = noise(cap + 1);
        auto want = noise_buf, got = noise_buf;
        size_t want_off = start, got_off = start;
        write_serialize_int_bitwise(want.data(), cap, want_off, value, max_val);
        ue5::write_serialize_int(got.data(), cap, got_off, value, max_val);
        CHECK(got_off == want_off && got == want, "write_serialize_int writes what the per-bit loop wrote");
    }
    std::printf("  [ok] write_serialize_int == the per-bit loop (200000 values, in and out of range, capacity cuts)\n");
}

int main() {
    write_bits_matches_the_bitwise_loop();
    read_bits_matches_the_bitwise_loop();
    sip_round_trips_at_every_alignment();
    fields_around_the_value_width_round_trip();
    write_serialize_int_matches_the_bitwise_loop();
    std::printf("test_bit_primitives: %d checks passed\n", g_checks);
    return 0;
}
