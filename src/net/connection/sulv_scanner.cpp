#include "net/connection/sulv_scanner.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace aoc::net {

namespace {

// Little-endian 32-bit encoding of the 4-byte ASCII prefix "_Gen":
// byte 0 = '_' (0x5F), byte 1 = 'G' (0x47), byte 2 = 'e' (0x65), byte 3 = 'n' (0x6E).
constexpr uint32_t kGeneratedPrefixLE = 0x6E65475Fu;
constexpr char kGeneratedMarker[SulvScanner::kGeneratedMarkerLen] = {
    '_', 'G', 'e', 'n', 'e', 'r', 'a', 't', 'e', 'd', '_', '/'
};

inline uint64_t load_le64_safe(const uint8_t* data, size_t data_len, size_t byte_off) noexcept {
    if (byte_off >= data_len) return 0;
    uint64_t word = 0;
    const size_t avail = data_len - byte_off;
    if constexpr (std::endian::native == std::endian::little) {
        if (avail >= 8) {
            std::memcpy(&word, data + byte_off, 8);
            return word;
        }
    }
    const size_t n = std::min<size_t>(avail, 8);
    for (size_t i = 0; i < n; ++i)
        word |= static_cast<uint64_t>(data[byte_off + i]) << (i * 8);
    return word;
}

}  // namespace

void SulvScanner::extract_bunch_bytes(const uint8_t* data, size_t data_len,
                                      size_t bit_start, size_t bit_count,
                                      std::vector<uint8_t>& out) {
    out.clear();
    if (!data || bit_count == 0) return;
    const size_t max_bits = data_len * 8;
    if (bit_start >= max_bits) return;
    const size_t clamped_bits = std::min(bit_count, max_bits - bit_start);
    const size_t full_bytes = clamped_bits >> 3;
    const size_t rem_bits = clamped_bits & 7;
    const size_t out_bytes = full_bytes + (rem_bits ? 1 : 0);
    out.resize(out_bytes);

    const size_t byte_off = bit_start >> 3;
    const unsigned shift = static_cast<unsigned>(bit_start & 7);
    if (shift == 0) {
        if (full_bytes > 0) std::memcpy(out.data(), data + byte_off, full_bytes);
        if (rem_bits > 0) {
            const uint8_t mask = static_cast<uint8_t>((1u << rem_bits) - 1u);
            out[full_bytes] = static_cast<uint8_t>(data[byte_off + full_bytes] & mask);
        }
        return;
    }

    const unsigned inv_shift = 8u - shift;
    for (size_t i = 0; i < full_bytes; ++i) {
        const uint8_t lo = data[byte_off + i];
        const uint8_t hi = (byte_off + i + 1 < data_len) ? data[byte_off + i + 1] : 0;
        out[i] = static_cast<uint8_t>((lo >> shift) | (hi << inv_shift));
    }
    if (rem_bits > 0) {
        const size_t idx = byte_off + full_bytes;
        const uint8_t lo = (idx < data_len) ? data[idx] : 0;
        const uint8_t hi = (idx + 1 < data_len) ? data[idx + 1] : 0;
        const uint8_t combined = static_cast<uint8_t>((lo >> shift) | (hi << inv_shift));
        const uint8_t mask = static_cast<uint8_t>((1u << rem_bits) - 1u);
        out[full_bytes] = static_cast<uint8_t>(combined & mask);
    }
}

bool SulvScanner::may_contain_generated_marker(const uint8_t* data, size_t data_len,
                                               size_t bit_start, size_t bit_end) noexcept {
    if (!data || bit_end <= bit_start) return false;
    const size_t max_bits = data_len * 8;
    const size_t clamped_end = std::min(bit_end, max_bits);
    if (clamped_end <= bit_start || clamped_end - bit_start < kGeneratedMarkerLen * 8)
        return false;

    // Any occurrence of "_Generated_/" inside [bit_start, clamped_end) has its 4-byte
    // prefix "_Gen" starting at some bit p in [bit_start, clamped_end - 96].
    // Walk byte offsets covering that bit span and check all 8 bit shifts per byte
    // via a 64-bit load (which holds 32 + 7 = 39 bits = 5 bytes).
    const size_t first_byte = bit_start >> 3;
    const size_t last_prefix_bit = clamped_end - kGeneratedMarkerLen * 8;
    const size_t last_byte = last_prefix_bit >> 3;

    for (size_t b = first_byte; b <= last_byte; ++b) {
        const uint64_t w = load_le64_safe(data, data_len, b);
        for (unsigned shift = 0; shift < 8; ++shift) {
            if (static_cast<uint32_t>(w >> shift) == kGeneratedPrefixLE) {
                const size_t match_bit = (b << 3) + shift;
                if (match_bit >= bit_start && match_bit <= last_prefix_bit) return true;
            }
        }
    }
    return false;
}

std::optional<size_t> SulvScanner::find_ascii_generated(const uint8_t* bytes, size_t size) noexcept {
    if (!bytes || size < kGeneratedMarkerLen) return std::nullopt;
    const size_t limit = size - kGeneratedMarkerLen + 1;
    size_t pos = 0;
    while (pos < limit) {
        const void* hit = std::memchr(bytes + pos, '_', limit - pos);
        if (!hit) return std::nullopt;
        const size_t idx = static_cast<size_t>(static_cast<const uint8_t*>(hit) - bytes);
        if (std::memcmp(bytes + idx, kGeneratedMarker, kGeneratedMarkerLen) == 0)
            return idx;
        pos = idx + 1;
    }
    return std::nullopt;
}

}  // namespace aoc::net
