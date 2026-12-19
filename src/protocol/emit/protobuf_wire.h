#pragma once
// The protobuf wire format (protobuf.dev, "Encoding"), for the messages this server writes or patches by hand: XClient's
// lobby replies, which have no .proto here for aoc_character (services/xclient/xclient_service.h pb_encode_*,
// decode_raw_proto), and Character Select's field 101 (CharacterListEquipmentCodec). No gRPC: a codec links this alone.
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::protocol::emit {

class ProtobufWire {
public:
    /// A varint field. A 0 is written too: leaving a default out is the caller's choice.
    static void put_uint(std::string& out, uint32_t field, uint64_t value);
    /// A length-delimited field (a string, bytes or a message). An empty value is written too.
    static void put_bytes(std::string& out, uint32_t field, std::string_view value);
    /// A fixed32 field holding a float's bits, little-endian.
    static void put_float(std::string& out, uint32_t field, float value);

    /// One field as read. The views point into the message that was read.
    struct Field {
        uint32_t number = 0;
        uint32_t wire = 0;
        uint64_t varint = 0;       // wire type 0
        std::string_view payload;  // wire types 1, 2 and 5: the 8 bytes, the declared length, the 4 bytes
        std::string_view raw;      // the tag and the value, as found
    };
    /// Appends `in`'s fields to `out`, in order. False at the first malformed byte (a varint cut off or past ten bytes,
    /// a length past the end, field number 0, a wire type other than 0, 1, 2 and 5); the fields before it stay in `out`.
    static bool read_fields(std::string_view in, std::vector<Field>& out);
};

}  // namespace aoc::protocol::emit
