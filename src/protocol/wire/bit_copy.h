// ============================================================================
//  protocol/wire/bit_copy.h
//
//  `ue5::copy_bits`: a run of bits from one buffer to another, 56 bits or a byte at a time. Kept out of ue5_primitives.h on
//  purpose -- that header is in nearly every translation unit, and only the bunch copies use this
//  (BunchWriter::write_bit_range, and every splice of a bunch into an outgoing packet).
// ============================================================================
#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ue5 {

/// Copy `n_bits` bits from `src` (starting at bit `src_off`) into `dst` at bit `dst_off`, LSB-first per byte, and
/// advance `dst_off` by `n_bits`. Exactly `n_bits` calls of `ue5::write_bits(.., 1)` with the source's bits: bits of
/// `dst` outside the range are untouched, bits past `dst_cap` bytes are dropped (the offset still advances, as
/// write_bits does), and a byte-aligned run is one memcpy. An unaligned run goes 56 bits a step through one 64-bit
/// load and store on a little-endian host (the wire is LSB-first, so the bytes are the integer), a byte a step for
/// the tail: the remote players' pass copies two ~260-bit runs per viewer and subject, and a byte a step was 40% of
/// it (docs/remote-players.md "Movement cost"). test_bit_copy.cpp fuzzes it against the bitwise loop.
inline void copy_bits(uint8_t* dst, size_t dst_cap, size_t& dst_off,
                      const uint8_t* src, size_t src_off, size_t n_bits) {
    size_t pos = dst_off, from = src_off, left = n_bits;
    while (left > 0) {
        const size_t di = pos >> 3;
        if (di >= dst_cap) break;   // write_bits drops what lies past the buffer
        const unsigned db = pos & 7, sb = from & 7;
        if (db == 0 && sb == 0 && left >= 8) {
            // Both sides on a byte boundary: whole bytes at once, as many as fit.
            const size_t bytes = std::min(left >> 3, dst_cap - di);
            std::memcpy(dst + di, src + (from >> 3), bytes);
            pos += bytes * 8; from += bytes * 8; left -= bytes * 8;
            continue;
        }
        if constexpr (std::endian::native == std::endian::little) {
            // 64 source bits left keeps the 8-byte load inside the run's own bytes; 8 destination bytes must fit.
            if (left >= 64 && di + 8 <= dst_cap) {
                uint64_t s, d;
                std::memcpy(&s, src + (from >> 3), 8);
                std::memcpy(&d, dst + di, 8);
                const uint64_t mask = ((uint64_t{1} << 56) - 1) << db;   // db <= 7: bits db..db+55 of the 64
                d = (d & ~mask) | (((s >> sb) << db) & mask);             // s >> sb holds at least 57 source bits
                std::memcpy(dst + di, &d, 8);
                pos += 56; from += 56; left -= 56;
                continue;
            }
        }
        const size_t take = std::min<size_t>(8 - db, left);
        unsigned v = static_cast<unsigned>(src[from >> 3]) >> sb;
        if (sb + take > 8) v |= static_cast<unsigned>(src[(from >> 3) + 1]) << (8 - sb);   // the bits do lie in that byte
        const unsigned bits = (1u << take) - 1u, mask = bits << db;
        dst[di] = static_cast<uint8_t>((dst[di] & ~mask) | ((v & bits) << db));
        pos += take; from += take; left -= take;
    }
    dst_off += n_bits;
}

}  // namespace ue5
