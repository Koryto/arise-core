// Holds the bodies moved out of bunch_builder.h.
// The header's own file comment explains the thing.
#include "protocol/bunch_builder.h"

namespace aoc { namespace protocol {

void BunchBuffer::write_bits(uint64_t value, int n) {
    // Ensure capacity: round up to the byte containing the last bit.
    const std::size_t needed = (bit_count_ + static_cast<std::size_t>(n) + 7) / 8;
    if (data_.size() < needed) data_.resize(needed, 0);
    for (int i = 0; i < n; ++i) {
        const uint64_t bit = (value >> i) & 1ULL;
        if (bit) {
            const std::size_t bp = bit_count_ + static_cast<std::size_t>(i);
            data_[bp >> 3] |= static_cast<uint8_t>(1u << (bp & 7));
        }
    }
    bit_count_ += static_cast<std::size_t>(n);
}

void BunchBuffer::write_raw_bits(const uint8_t* src, std::size_t src_byte_count,
                                 std::size_t n_bits) {
    for (std::size_t i = 0; i < n_bits; ++i) {
        const std::size_t sb = i >> 3;
        if (sb >= src_byte_count) break;
        const uint64_t bit = (src[sb] >> (i & 7)) & 1ULL;
        write_bits(bit, 1);
    }
}

void BunchBuffer::write_sip(uint64_t value) {
    do {
        uint8_t byte = static_cast<uint8_t>((value & 0x7F) << 1);
        value >>= 7;
        if (value > 0) byte |= 1; // continuation
        write_bits(byte, 8);
    } while (value > 0);
}

void BunchBuffer::write_serialize_int(uint32_t value, uint32_t max_val) {
    uint32_t mask = 1;
    uint32_t new_value = 0;
    while ((new_value + mask) < max_val && mask != 0) {
        const uint32_t bit = (value & mask) != 0 ? 1u : 0u;
        if (bit) new_value |= mask;
        write_bits(bit, 1);
        mask <<= 1;
    }
}

void BunchBuffer::write_fstring_ansi(const std::string& s) {
    if (s.empty()) {
        write_bits(0u, 32);
        return;
    }
    const int32_t save_num = static_cast<int32_t>(s.size() + 1); // +1 for NUL
    write_bits(static_cast<uint32_t>(save_num), 32);
    for (char c : s) write_bits(static_cast<uint8_t>(c), 8);
    write_bits(0u, 8); // NUL terminator
}

void BunchBuffer::write_compressed_rotator(uint16_t pitch, uint16_t yaw, uint16_t roll) {
    auto emit_axis = [&](uint16_t v) {
        const uint32_t flag = v != 0 ? 1u : 0u;
        write_bits(flag, 1);
        if (flag) write_bits(v, 16);
    };
    emit_axis(pitch);
    emit_axis(yaw);
    emit_axis(roll);
}

void BunchBuffer::write_conditional_vector_stub(bool was_serialized) {
    write_bits(was_serialized ? 1u : 0u, 1);
    // Full vector emission with quantization comes in Phase 3.7 —
    // this stub only supports the "not serialized" case which is
    // what the captured PlayerController uses for Location.
}

}}  // namespace aoc::protocol
