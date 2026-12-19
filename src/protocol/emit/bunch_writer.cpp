// Holds the bodies moved out of bunch_writer.h.
// The header's own file comment explains the thing.
#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/bit_copy.h"

#include <algorithm>
#include <cstring>

namespace aoc { namespace protocol { namespace emit {

void BunchWriter::write_bits(uint64_t value, int n_bits) {
    ensure_capacity(bit_pos_ + n_bits);
    ::ue5::write_bits(buffer_.data(), buffer_.capacity(), bit_pos_, value, n_bits);
    // Track logical size (bytes).  bit_pos_ was advanced by write_bits.
    update_size();
}

void BunchWriter::write_float(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    write_uint32(bits);
}

void BunchWriter::write_double(double v) {
    uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    write_uint64(bits);
}

void BunchWriter::write_sip(uint64_t value) {
    ensure_capacity(bit_pos_ + 80);  // up to 10 bytes
    ::ue5::write_sip(buffer_.data(), buffer_.capacity(), bit_pos_, value);
    update_size();
}

void BunchWriter::write_serialize_int(uint32_t value, uint32_t max_val) {
    ensure_capacity(bit_pos_ + 32);
    ::ue5::write_serialize_int(buffer_.data(), buffer_.capacity(), bit_pos_, value, max_val);
    update_size();
}

void BunchWriter::write_fstring_ansi(const std::string& s) {
    if (std::any_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; })) {
        const auto wide = utf16(s);
        write_int32(-static_cast<int32_t>(wide.size() + 1));
        for (const auto unit : wide) write_uint16(unit);
        write_uint16(0);
        return;
    }
    int32_t save_num = static_cast<int32_t>(s.size()) + 1;  // +1 for NUL
    write_int32(save_num);
    for (char c : s) write_uint8(static_cast<uint8_t>(c));
    write_uint8(0);  // NUL terminator
}

std::u16string BunchWriter::utf16(const std::string& utf8) {
    std::u16string out;
    for (size_t i = 0; i < utf8.size();) {
        const unsigned char c = utf8[i];
        uint32_t code; size_t extra;
        if (c < 0x80) { code = c; extra = 0; }
        else if ((c & 0xe0) == 0xc0) { code = c & 0x1f; extra = 1; }
        else if ((c & 0xf0) == 0xe0) { code = c & 0x0f; extra = 2; }
        else { code = c & 0x07; extra = 3; }
        for (size_t k = 0; k < extra && i + 1 + k < utf8.size(); ++k) code = (code << 6) | (utf8[i + 1 + k] & 0x3f);
        i += extra + 1;
        if (code < 0x10000) out.push_back(static_cast<char16_t>(code));
        else { code -= 0x10000; out.push_back(static_cast<char16_t>(0xd800 + (code >> 10))); out.push_back(static_cast<char16_t>(0xdc00 + (code & 0x3ff))); }
    }
    return out;
}

void BunchWriter::write_fname_string(const std::string& name, int32_t number) {
    write_bit(0);
    write_fstring_ansi(name);
    write_int32(number);
}

void BunchWriter::write_bit_range(const uint8_t* src, size_t src_bit_off, size_t n_bits) {
    // One growth and one size update for the whole run; the bits land as the n_bits write_bit calls this was
    // (ue5::copy_bits, fuzzed against that loop in test_bit_copy.cpp).
    if (n_bits == 0) return;
    ensure_capacity(bit_pos_ + n_bits);
    ::ue5::copy_bits(buffer_.data(), buffer_.capacity(), bit_pos_, src, src_bit_off, n_bits);
    update_size();
}

void BunchWriter::ensure_capacity(size_t required_bits) {
    size_t needed_bytes = (required_bits + 7) / 8 + 4;  // +4 slack
    if (buffer_.size() < needed_bytes) {
        buffer_.resize(needed_bytes, 0);
    }
}

}}} // namespace aoc::protocol::emit
