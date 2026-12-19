// Holds the bodies moved out of level_visibility.h.
// The header's own file comment explains the thing.
#include "protocol/wire/level_visibility.h"

#include <bit>
#include <cstring>
#include <string_view>
#include <utility>

namespace aoc::wire {

namespace visibility_detail {

bool Reader::read(unsigned n, uint32_t& out) {
    if (n > 32 || pos > end || n > end - pos) return false;
    out = 0;
    for (unsigned i = 0; i < n; ++i, ++pos)
        out |= uint32_t((data[pos / 8] >> (pos % 8)) & 1u) << i;
    return true;
}

bool Reader::packed(uint32_t& out) {
    out = 0;
    for (unsigned shift = 0; shift < 35; shift += 7) {
        uint32_t byte;
        if (!read(8, byte) || (shift == 28 && (byte >> 1) > 15)) return false;
        out |= (byte >> 1) << shift;
        if (!(byte & 1)) return true;
    }
    return false;
}

bool Reader::name(std::string& out) {
    uint32_t hardcoded, count;
    if (!read(1, hardcoded)) return false;
    if (hardcoded) {
        // Only NAME_None is needed as an explicit empty filename here.
        if (!packed(count) || count != 0) return false;
        out.clear();
        return true;
    }
    if (!read(32, count) || count > 512 || size_t(count) * 8 > end - pos)
        return false;
    out.clear();
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t c;
        if (!read(8, c)) return false;
        if (i + 1 == count) { if (c != 0) return false; }
        else {
            if (c < 32 || c > 126) return false;
            out.push_back(static_cast<char>(c));
        }
    }
    uint32_t number;
    // Generated package paths in this recognizer have no FName suffix.
    return read(32, number) && number == 0;
}

}  // namespace visibility_detail

bool read_level_visibility(const uint8_t* data, size_t size,
                           size_t end, size_t& pos, LevelVisibility& out) {
    if (!data || end / 8 > size || (end / 8 == size && end % 8) || pos > end)
        return false;

    // A valid entry requires 3 flag bits + hardcoded(0, 1b) + count(32b) +
    // package_name containing "_Generated_/" + NUL (>=13 bytes = 104b) +
    // FName number(32b) + optional filename(>=0b) + instigator(1b) + packed(>=8b).
    constexpr size_t kMinPackageCount = 13;  // "_Generated_/" (12) + NUL (1)
    constexpr size_t kHeaderBits = 3 + 1 + 32;
    constexpr size_t kMinEntryBits = kHeaderBits + kMinPackageCount * 8 + 32 + 1 + 8;
    if (end - pos < kMinEntryBits) return false;

    uint64_t header = 0;
    const size_t first_byte = pos >> 3;
    const unsigned bit_shift = static_cast<unsigned>(pos & 7);
    if constexpr (std::endian::native == std::endian::little) {
        if (first_byte + 8 <= size) {
            std::memcpy(&header, data + first_byte, 8);
        } else {
            for (size_t i = 0; i < 6 && first_byte + i < size; ++i)
                header |= uint64_t(data[first_byte + i]) << (i * 8);
        }
    } else {
        for (size_t i = 0; i < 6 && first_byte + i < size; ++i)
            header |= uint64_t(data[first_byte + i]) << (i * 8);
    }
    header >>= bit_shift;

    const uint32_t same = static_cast<uint32_t>(header & 1u);
    const uint32_t visible = static_cast<uint32_t>((header >> 1) & 1u);
    const uint32_t trying = static_cast<uint32_t>((header >> 2) & 1u);
    const uint32_t hardcoded = static_cast<uint32_t>((header >> 3) & 1u);
    const uint32_t count = static_cast<uint32_t>((header >> 4) & 0xFFFFFFFFu);
    if (hardcoded != 0 || count < kMinPackageCount || count > 512)
        return false;

    const size_t body_pos = pos + kHeaderBits;
    const size_t min_tail_bits = size_t(count) * 8 + 32 + (same ? 0 : 9) + 9;
    if (min_tail_bits > end - body_pos)
        return false;

    // Decode and validate package_name on the stack so rejected offsets never
    // construct LevelVisibility or heap-allocate std::string.
    char pkg_buf[512];
    const unsigned bshift = static_cast<unsigned>(body_pos & 7);
    size_t byte_idx = body_pos >> 3;
    if (bshift == 0) {
        for (uint32_t i = 0; i < count; ++i, ++byte_idx) {
            const uint8_t c = data[byte_idx];
            if (i + 1 == count) {
                if (c != 0) return false;
            } else {
                if (c < 32 || c > 126) return false;
                pkg_buf[i] = static_cast<char>(c);
            }
        }
    } else {
        const unsigned inv_shift = 8 - bshift;
        for (uint32_t i = 0; i < count; ++i, ++byte_idx) {
            const uint8_t c = static_cast<uint8_t>((data[byte_idx] >> bshift) |
                                                   (data[byte_idx + 1] << inv_shift));
            if (i + 1 == count) {
                if (c != 0) return false;
            } else {
                if (c < 32 || c > 126) return false;
                pkg_buf[i] = static_cast<char>(c);
            }
        }
    }

    const std::string_view pkg_view(pkg_buf, count - 1);
    if (pkg_view.find("_Generated_/") == std::string_view::npos)
        return false;

    visibility_detail::Reader r{data, end, body_pos + size_t(count) * 8};
    uint32_t number = 0;
    // Generated package paths in this recognizer have no FName suffix.
    if (!r.read(32, number) || number != 0)
        return false;

    LevelVisibility entry;
    entry.package_name.assign(pkg_view.data(), pkg_view.size());
    entry.filename_is_package = same != 0;
    entry.b_is_visible = visible != 0;
    entry.b_try_make_visible = trying != 0;
    if (same) entry.filename = entry.package_name;
    else if (!r.name(entry.filename)) return false;

    uint32_t instigator = 0, index = 0;
    if (!r.read(1, instigator) || !r.packed(index)) return false;
    entry.visibility_request_id = (index & 0x7fffffffu) | (instigator << 31);
    out = std::move(entry);
    pos = r.pos;
    return true;
}

}  // namespace aoc::wire
