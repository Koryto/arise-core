// ProtobufWire (protocol/emit/protobuf_wire.h) is the one protobuf writer and reader: XClient's lobby replies
// (services/xclient/xclient_service.h pb_encode_*, decode_raw_proto) and Character Select's field 101
// (CharacterListEquipmentCodec) both use it. The bytes are the protobuf encoding's own (protobuf.dev, "Encoding":
// 150 in field 1 is 08 96 01, "testing" in field 2 is 12 07 74 65 73 74 69 6e 67).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "protocol/emit/protobuf_wire.h"

#include <cassert>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <string>
#include <vector>

using aoc::protocol::emit::ProtobufWire;

namespace {

std::string bytes_of(std::initializer_list<uint8_t> v) { return std::string(v.begin(), v.end()); }

}  // namespace

int main() {
    // The writers.
    {
        std::string out;
        ProtobufWire::put_uint(out, 1, 150);
        assert(out == bytes_of({0x08, 0x96, 0x01}));
        out.clear();
        ProtobufWire::put_bytes(out, 2, "testing");
        assert(out == bytes_of({0x12, 0x07}) + "testing");
        // A 0 and an empty value are written: leaving a default out is the caller's (pb_encode_*).
        out.clear();
        ProtobufWire::put_uint(out, 1, 0);
        ProtobufWire::put_bytes(out, 2, "");
        assert(out == bytes_of({0x08, 0x00, 0x12, 0x00}));
        // The largest varint is ten bytes.
        out.clear();
        ProtobufWire::put_uint(out, 1, UINT64_MAX);
        assert(out == bytes_of({0x08, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01}));
        // A float is a fixed32 of its bits, little-endian: 1.0f is 0x3F800000.
        out.clear();
        ProtobufWire::put_float(out, 9, 1.0f);
        assert(out == bytes_of({0x4D, 0x00, 0x00, 0x80, 0x3F}));
    }

    // The reader gives every field with its raw bytes, so a patcher passes the ones it does not change through as they were.
    {
        std::string in;
        ProtobufWire::put_uint(in, 1, 150);
        ProtobufWire::put_bytes(in, 2, "testing");
        ProtobufWire::put_float(in, 9, 1.0f);
        const std::string fixed64 = bytes_of({0x19, 1, 2, 3, 4, 5, 6, 7, 8});  // field 3, wire type 1
        in += fixed64;
        std::vector<ProtobufWire::Field> fields;
        assert(ProtobufWire::read_fields(in, fields));
        assert(fields.size() == 4);
        assert(fields[0].number == 1 && fields[0].wire == 0 && fields[0].varint == 150 && fields[0].raw == bytes_of({0x08, 0x96, 0x01}));
        assert(fields[1].number == 2 && fields[1].wire == 2 && fields[1].payload == "testing" && fields[1].raw == bytes_of({0x12, 0x07}) + "testing");
        assert(fields[2].number == 9 && fields[2].wire == 5 && fields[2].payload == bytes_of({0x00, 0x00, 0x80, 0x3F}));
        assert(fields[3].number == 3 && fields[3].wire == 1 && fields[3].payload == fixed64.substr(1) && fields[3].raw == fixed64);
        std::string again;
        for (const auto& field : fields) again.append(field.raw);
        assert(again == in);
    }

    // Malformed input: false, and the field before the bad byte is kept.
    {
        const std::string good = bytes_of({0x08, 0x07});  // field 1, wire type 0, value 7
        const auto refused = [&](const std::string& bad) {
            std::vector<ProtobufWire::Field> fields;
            const bool read = ProtobufWire::read_fields(good + bad, fields);
            return !read && fields.size() == 1 && fields[0].varint == 7;
        };
        assert(refused(bytes_of({0x0A, 0x04}) + "abc"));                                                    // a length one past the end
        assert(refused(bytes_of({0x0A, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01}) + "x"));  // a length that wraps at + length
        assert(refused(bytes_of({0x08, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x01})));  // a varint past ten bytes
        assert(refused(bytes_of({0x08})));                                                                  // a varint cut off
        assert(refused(bytes_of({0x00, 0x01})));                                                            // field number 0
        assert(refused(bytes_of({0x0B})));                                                                  // wire type 3, a group
        assert(refused(bytes_of({0x0D, 0x00, 0x00})));                                                      // a fixed32 cut off
        assert(refused(bytes_of({0x09, 0x00})));                                                            // a fixed64 cut off
    }

    // The empty message is no fields.
    {
        std::vector<ProtobufWire::Field> fields;
        assert(ProtobufWire::read_fields("", fields) && fields.empty());
    }

    std::cout << "protobuf wire checks passed\n";
}
