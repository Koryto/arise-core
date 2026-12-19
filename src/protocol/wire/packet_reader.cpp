// Holds the bodies moved out of packet_reader.h.
// The header's own file comment explains the thing.
#include "protocol/wire/packet_reader.h"

#include <algorithm>
#include <limits>

namespace aoc { namespace protocol { namespace wire {

namespace {
size_t capacity_bits(const uint8_t* data, size_t byte_len) {
    return data && byte_len <= std::numeric_limits<size_t>::max() / 8 ? byte_len * 8 : 0;
}
}

PacketReader::PacketReader(const uint8_t* data, size_t byte_len)
    : PacketReader(data, byte_len, capacity_bits(data, byte_len)) {}

PacketReader::PacketReader(const uint8_t* data, size_t byte_len, size_t effective_bits)
    : data_(data), byte_len_(byte_len),
      effective_bits_(std::min(effective_bits, capacity_bits(data, byte_len))), pos_(0),
      overflowed_(effective_bits > capacity_bits(data, byte_len) || (!data && byte_len != 0) ||
                  byte_len > std::numeric_limits<size_t>::max() / 8) {}

uint64_t PacketReader::read_bits(int n_bits) {
    if (n_bits == 0) return 0;
    if (n_bits < 0 || n_bits > 64 || pos_ > effective_bits_ ||
        static_cast<size_t>(n_bits) > remaining_bits()) {
        overflowed_ = true;
        return 0;
    }
    uint64_t v = ::ue5::read_bits(data_, byte_len_, pos_, n_bits);
    return v;
}

uint64_t PacketReader::read_uint(int n_bytes) {
    if (n_bytes < 0 || n_bytes > 8) {
        overflowed_ = true;
        return 0;
    }
    return read_bits(n_bytes * 8);
}

uint32_t PacketReader::read_serialize_int(uint32_t max_val) {
    // A zero-bit range succeeds even at the end. Failed fields keep the
    // caller's cursor, as the captured-pkt78 overflow regression requires.
    size_t end = pos_;
    uint32_t value = 0;
    for (uint32_t mask = 1; mask != 0 && value + mask < max_val; mask <<= 1) {
        if (end >= effective_bits_) {
            overflowed_ = true;
            return 0;
        }
        if (::ue5::read_bits(data_, byte_len_, end, 1)) value |= mask;
    }
    pos_ = end;
    return value;
}

std::optional<uint64_t> PacketReader::read_sip() {
    const size_t before = pos_;
    uint64_t value = 0;
    for (int i = 0; i < 10; ++i) {
        if (remaining_bits() < 8) break;
        const uint8_t byte = read_uint8();
        // SIP writes seven payload bits per byte (docs/AOC-WIRE-FORMAT-RE-KNOWLEDGE.md:11-23).
        // Only bit 63 fits in the tenth byte of a uint64_t.
        if (i == 9 && (byte >> 1) > 1) break;
        value |= static_cast<uint64_t>(byte >> 1) << (i * 7);
        if ((byte & 1) == 0) return value;
    }
    pos_ = before;
    overflowed_ = true;
    return std::nullopt;
}

std::optional<std::string> PacketReader::read_fstring(int max_chars) {
    if (remaining_bits() < 32) { overflowed_ = true; return std::nullopt; }
    int32_t save_num = static_cast<int32_t>(read_uint32());
    if (save_num == 0) return std::string{};
    bool is_utf16 = save_num < 0;
    // -INT32_MIN does not fit an int32_t, so negating it is undefined; a length that large is no FString.
    if (save_num == INT32_MIN) return std::nullopt;
    int32_t count = is_utf16 ? -save_num : save_num;
    if (count < 1 || count > max_chars) return std::nullopt;
    const size_t char_bits = is_utf16 ? 16 : 8;
    if (static_cast<size_t>(count) > remaining_bits() / char_bits) {
        overflowed_ = true;
        return std::nullopt;
    }
    // The signed length includes the trailing NUL (docs/aoc-wire-format-decoded.md:217).
    // Consume the whole declared field, including embedded NULs, before the next field.
    std::string out;
    out.reserve(static_cast<size_t>(count - 1));
    for (int i = 0; i < count; ++i) {
        const uint16_t c = static_cast<uint16_t>(read_bits(static_cast<int>(char_bits)));
        if (i == count - 1) {
            if (c != 0) return std::nullopt;
        } else {
            out += is_utf16 && c >= 128 ? '?' : static_cast<char>(c);
        }
    }
    return out;
}

}}} // namespace aoc::protocol::wire
