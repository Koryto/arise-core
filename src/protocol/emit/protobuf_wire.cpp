#include "protocol/emit/protobuf_wire.h"

#include <cstring>

namespace aoc::protocol::emit {
namespace {

void put_varint(std::string& out, uint64_t value) {
    while (value >= 0x80) { out.push_back(static_cast<char>(value | 0x80)); value >>= 7; }
    out.push_back(static_cast<char>(value));
}

void put_tag(std::string& out, uint32_t field, uint32_t wire) { put_varint(out, (uint64_t(field) << 3) | wire); }

// At most ten bytes; false past them or past the end of `in`.
bool read_varint(std::string_view in, size_t& at, uint64_t& out) {
    out = 0;
    for (int shift = 0; shift < 64 && at < in.size(); shift += 7) {
        const auto byte = static_cast<uint8_t>(in[at++]);
        out |= uint64_t(byte & 0x7f) << shift;
        if (!(byte & 0x80)) return true;
    }
    return false;
}

}  // namespace

void ProtobufWire::put_uint(std::string& out, uint32_t field, uint64_t value) {
    put_tag(out, field, 0);
    put_varint(out, value);
}

void ProtobufWire::put_bytes(std::string& out, uint32_t field, std::string_view value) {
    put_tag(out, field, 2);
    put_varint(out, value.size());
    out.append(value);
}

void ProtobufWire::put_float(std::string& out, uint32_t field, float value) {
    put_tag(out, field, 5);
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>(bits >> (8 * i)));
}

bool ProtobufWire::read_fields(std::string_view in, std::vector<Field>& out) {
    size_t at = 0;
    while (at < in.size()) {
        const size_t begin = at;
        uint64_t tag = 0;
        if (!read_varint(in, at, tag)) return false;
        Field field;
        field.number = static_cast<uint32_t>(tag >> 3);
        field.wire = static_cast<uint32_t>(tag & 7);
        if (field.number == 0) return false;
        if (field.wire == 0) {
            if (!read_varint(in, at, field.varint)) return false;
        } else if (field.wire == 1 || field.wire == 5) {
            const size_t width = field.wire == 1 ? 8 : 4;
            if (in.size() - at < width) return false;
            field.payload = in.substr(at, width);
            at += width;
        } else if (field.wire == 2) {
            // `length > size - at`, not `at + length > size`: a length near 2^64 wraps that sum, and `at += length`
            // then moves back, so the loop would read the same bytes again for ever.
            uint64_t length = 0;
            if (!read_varint(in, at, length) || length > in.size() - at) return false;
            field.payload = in.substr(at, static_cast<size_t>(length));
            at += static_cast<size_t>(length);
        } else {
            return false;  // 3 and 4 are groups, which nothing here sends; 6 and 7 are no wire type
        }
        field.raw = in.substr(begin, at - begin);
        out.push_back(field);
    }
    return true;
}

}  // namespace aoc::protocol::emit
