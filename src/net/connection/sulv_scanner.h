#pragma once
// Fast, lossless bit-level extraction and pre-filtering for inbound UE5 game bunches
// (`ServerUpdateLevelVisibility` detection and payload byte unpacking in `try_parse_bunch`).
//
// Every valid structured SULV entry (`aoc::wire::read_level_visibility`) contains the
// 12-byte ASCII substring `"_Generated_/"` at some bit offset `0..7` relative to byte
// boundaries. Checking for the 4-byte prefix `"_Gen"` across all 8 bit shifts using a
// 64-bit sliding window rejects 99.99% of movement/combat bunches in nanoseconds instead
// of running hundreds of `read_level_visibility` trials per movement packet.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::net {

/// Stateless utility class for extracting bunch payload bytes and pre-filtering
/// ServerUpdateLevelVisibility (SULV) payloads without per-bit brute-force scans.
class SulvScanner final {
public:
    static constexpr size_t kGeneratedPrefixLen = 4;   // "_Gen"
    static constexpr size_t kGeneratedMarkerLen = 12;  // "_Generated_/"

    /// Extracts `bit_count` bits starting at `bit_start` from `data[0..data_len)` into `out`
    /// (clearing `out` first while reusing its capacity). Trailing partial bits are zero-padded
    /// in the high bits of the final byte, matching byte-by-byte `ue5::read_bits(..., 8)`.
    static void extract_bunch_bytes(const uint8_t* data, size_t data_len,
                                    size_t bit_start, size_t bit_count,
                                    std::vector<uint8_t>& out);

    /// Lossless fast pre-filter: returns `true` if the bit range `[bit_start, bit_end)` in
    /// `data[0..data_len)` contains the 4-byte ASCII sequence `"_Gen"` at ANY bit alignment
    /// (`0..7`). Guaranteed never to return `false` when a valid `read_level_visibility` entry
    /// (whose `package_name` must contain `"_Generated_/"`) exists inside `[bit_start, bit_end)`.
    static bool may_contain_generated_marker(const uint8_t* data, size_t data_len,
                                             size_t bit_start, size_t bit_end) noexcept;

    /// Finds the first byte-aligned occurrence of `"_Generated_/"` inside `bytes[0..size)`
    /// using `std::memchr` acceleration, or `std::nullopt` if absent.
    static std::optional<size_t> find_ascii_generated(const uint8_t* bytes, size_t size) noexcept;
};

}  // namespace aoc::net
