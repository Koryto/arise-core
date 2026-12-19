// Holds the bodies moved out of ue5_primitives.h.
// The header's own file comment explains the thing.
#include "protocol/wire/ue5_primitives.h"

#include <cstring>
#include <cstdio>
#include <sstream>
#include <iomanip>
#include <algorithm>

namespace ue5 {

// read_bits and write_bits move up to a byte per step, not a bit: every codec, emitter and packet frame goes through
// them. Bit for bit what the one-bit loops they replaced did -- bits past the buffer read as 0 and are not written,
// and the offset still advances by `count` (test_bit_primitives fuzzes both against those loops).
// A field wider than the uint64_t (a caller skipping a 130-bit struct) is one 64-bit chunk carried in the value and
// the rest past it: read_bits skips that rest, write_bits writes it as zeros. No shift ever reaches 64, which the
// shifts by `done` did for those widths (undefined; on x86 the bits wrapped into the low end of the value, #1416).
uint64_t read_bits(const uint8_t* data, size_t data_len,
                   size_t& bit_off, int count) {
    uint64_t val = 0;
    size_t pos = bit_off;
    const int carried = std::min(count, kBitsValueWidth);
    for (int done = 0; done < carried;) {
        const size_t byte = pos >> 3;
        if (byte >= data_len) break;
        const unsigned bit = pos & 7;
        const int take = std::min(8 - static_cast<int>(bit), carried - done);
        val |= static_cast<uint64_t>((data[byte] >> bit) & ((1u << take) - 1u)) << done;
        pos += take;
        done += take;
    }
    bit_off += count;
    return val;
}

void write_bits(uint8_t* data, size_t data_cap,
                size_t& bit_off, uint64_t value, int count) {
    size_t pos = bit_off;
    for (int done = 0; done < count;) {
        const size_t byte = pos >> 3;
        if (byte >= data_cap) break;
        const unsigned bit = pos & 7;
        const int take = std::min(8 - static_cast<int>(bit), count - done);
        const unsigned bits = (1u << take) - 1u, mask = bits << bit;
        const uint64_t rest = done < kBitsValueWidth ? value >> done : 0;  // past the value's 64 bits: zeros
        data[byte] = static_cast<uint8_t>((data[byte] & ~mask) |
                                          ((static_cast<unsigned>(rest) & bits) << bit));
        pos += take;
        done += take;
    }
    bit_off += count;
}

size_t strip_termination(const uint8_t* data, size_t len) {
    if (len == 0) return 0;
    uint8_t last = data[len - 1];
    size_t bits = len * 8;
    if (last != 0) {
        bits--;
        while (!(last & 0x80)) {
            last <<= 1;
            bits--;
        }
    }
    return bits;
}

size_t add_termination(uint8_t* data, size_t data_cap, size_t bit_off) {
    // write_bits drops the bits past data_cap but still advances bit_off, so the offset of a packet written past its
    // buffer is past it too, and a length taken from it would send the bytes beyond the buffer. No room for the
    // termination bit: refused, nothing written.
    if (bit_off >= data_cap * 8) return 0;
    write_bits(data, data_cap, bit_off, 1, 1);
    size_t pad = (8 - (bit_off % 8)) % 8;
    if (pad > 0) write_bits(data, data_cap, bit_off, 0, static_cast<int>(pad));
    return bit_off / 8;
}

uint32_t read_serialize_int(const uint8_t* data, size_t data_len,
                            size_t& off, uint32_t max_val) {
    if (max_val <= 1) return 0;
    uint32_t value = 0;
    uint32_t mask  = 1;
    while (value + mask < max_val && mask != 0) {
        if (read_bits(data, data_len, off, 1))
            value |= mask;
        mask <<= 1;
    }
    return value;
}

void write_serialize_int(uint8_t* data, size_t data_cap, size_t& off,
                         uint32_t value, uint32_t max_val) {
    // The loop writes value's own low bits, LSB first, as many as `serialize_int_bit_count` counts: one write_bits
    // of that many, instead of one per bit (every bunch header writes its channel index and its length this way).
    write_bits(data, data_cap, off, value, static_cast<int>(serialize_int_bit_count(value, max_val)));
}

size_t serialize_int_bit_count(uint32_t value, uint32_t max_val) {
    if (max_val <= 1) return 0;
    size_t bits = 0;
    uint32_t new_val = 0;
    uint32_t mask = 1;
    while (new_val + mask < max_val && mask != 0) {
        if (value & mask) new_val |= mask;
        ++bits;
        mask <<= 1;
    }
    return bits;
}

void write_sip(uint8_t* buf, size_t cap, size_t& off, uint64_t value) {
    do {
        uint8_t byte = static_cast<uint8_t>((value & 0x7F) << 1);
        value >>= 7;
        if (value > 0) byte |= 1; // continuation bit
        write_bits(buf, cap, off, byte, 8);
    } while (value > 0);
}

uint64_t read_sip(const uint8_t* data, size_t data_len, size_t& off) {
    uint64_t value = 0;
    int shift = 0;
    for (int i = 0; i < 10; ++i) {
        uint8_t bv = static_cast<uint8_t>(read_bits(data, data_len, off, 8));
        value |= static_cast<uint64_t>(bv >> 1) << shift;
        if ((bv & 1) == 0) break;
        shift += 7;
        if (shift >= 64) break;
    }
    return value;
}

std::string guid_to_hex(const uint8_t* b) {
    char buf[33];
    uint32_t a, bv, c, d;
    std::memcpy(&a,  b + 0,  4);
    std::memcpy(&bv, b + 4,  4);
    std::memcpy(&c,  b + 8,  4);
    std::memcpy(&d,  b + 12, 4);
    std::snprintf(buf, sizeof(buf), "%08x%08x%08x%08x", a, bv, c, d);
    return std::string(buf);
}

std::string hex_dump(const uint8_t* data, size_t len, size_t max) {
    std::ostringstream oss;
    size_t show = std::min(len, max);
    for (size_t i = 0; i < show; ++i) {
        oss << std::hex << std::setw(2) << std::setfill('0')
            << static_cast<unsigned>(data[i]);
        if (i + 1 < show) oss << ' ';
    }
    if (len > max) oss << " ... (" << len << "B total)";
    return oss.str();
}

}  // namespace ue5
