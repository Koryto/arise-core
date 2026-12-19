// The tether server's protobuf field reader (tether::proto::decode) takes bytes from any UDP peer. A length-delimited field whose declared length is near 2^64 made
// `off + sz <= len` wrap and pass, and the field's bytes were then taken from a range that ends before it starts: std::vector::assign threw out of the receive
// thread and the process ended (nine of Hermes' audit rounds named it; tether_service.cpp, `decode`). This checks the reader against lengths on both sides of the
// buffer's end and lengths that wrap, and that it always returns.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "services/tether/tether_service.h"

#include <cassert>
#include <cstdint>
#include <exception>
#include <iostream>
#include <string>
#include <vector>

using tether::proto::Field;

namespace {

/// The 10-byte varint of 2^64 - 1, the longest a varint gets.
const std::vector<uint8_t> kAllOnes{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01};
/// The 10-byte varint of 2^64 - 5.
const std::vector<uint8_t> kMinusFive{0xFB, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01};

/// Field 1, wire type 2 (a length-delimited field): its tag, the length as the given bytes, then the payload.
std::vector<uint8_t> field_one(const std::vector<uint8_t>& length_varint, const std::string& payload) {
    std::vector<uint8_t> out{0x0A};
    out.insert(out.end(), length_varint.begin(), length_varint.end());
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

/// decode() has to return for every input; an exception out of it ends the receive thread and with it the server.
std::vector<Field> decoded(const std::vector<uint8_t>& bytes) {
    try {
        return tether::proto::decode(bytes.data(), bytes.size());
    } catch (const std::exception& e) {
        std::cerr << "decode threw: " << e.what() << "\n";
        assert(false && "tether::proto::decode threw on a hostile length");
    }
    return {};
}

}  // namespace

int main() {
    // A length that fits: the payload comes back whole, as field 1 of wire type 2.
    {
        const auto fields = decoded(field_one({0x03}, "abc"));
        assert(fields.size() == 1);
        assert(fields[0].field_number == 1 && fields[0].wire_type == 2);
        assert(fields[0].as_string() == "abc");
    }
    // A length of exactly what is left is a length that fits; an empty payload with a length of 0 is a field with no bytes.
    assert(decoded(field_one({0x00}, ""))[0].bytes_value.empty());

    // A length one past what is left is refused: the field is reported without bytes, never with a read past the buffer.
    {
        const auto fields = decoded(field_one({0x04}, "abc"));
        assert(!fields.empty());
        assert(fields[0].wire_type == 2 && fields[0].bytes_value.empty());
    }

    // The lengths that were the defect: near 2^64 the sum `offset + length` wraps below the buffer's size. Every one of them has to return, and none may hand
    // out bytes the packet did not carry.
    for (const auto& hostile : {kAllOnes, kMinusFive}) {
        for (const std::string payload : {std::string(), std::string("x"), std::string(40, 'y')}) {
            for (const std::string prefix : {std::string(), std::string("\x10\x07", 2), std::string("\x10\x07\x10\x07\x10\x07", 6)}) {
                std::vector<uint8_t> packet(prefix.begin(), prefix.end());
                const auto field = field_one(hostile, payload);
                packet.insert(packet.end(), field.begin(), field.end());
                const auto fields = decoded(packet);
                for (const Field& f : fields) assert(f.bytes_value.size() <= packet.size());
                // the varint field before it, when there is one, is still read
                if (!prefix.empty()) {
                    assert(!fields.empty());
                    assert(fields[0].field_number == 2 && fields[0].wire_type == 0 && fields[0].varint_value == 7);
                }
            }
        }
    }

    // Large lengths that do not wrap (2^32, 2^63) are refused the same way as a length one past the end.
    for (const std::vector<uint8_t>& big : {std::vector<uint8_t>{0x80, 0x80, 0x80, 0x80, 0x10},
                                            std::vector<uint8_t>{0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x01}}) {
        const auto fields = decoded(field_one(big, "abc"));
        assert(!fields.empty() && fields[0].bytes_value.empty());
    }

    std::cout << "tether proto decode checks passed\n";
}
