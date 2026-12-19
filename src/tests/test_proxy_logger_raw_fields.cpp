// ProxyLogger::decode_raw_fields turns any protobuf blob into JSON for the proxy log, and CreateCharacterRequest's raw character info reaches it from the network. A
// length-delimited field whose declared length is near 2^64 wrapped `pos + len > size`: the field was accepted with bytes the message did not have, and `pos += len` moved the read
// position by the wrapped amount -- for some lengths back to the start, so the loop read the same bytes again for ever and the JSON array grew until memory ran out (nine of
// Hermes' audit rounds named it; proxy_logger.cpp). This pins the reader on both sides of the buffer's end and on the lengths that wrap. (The lengths that loop for ever are
// not fed to it: on the old code that would be a hang and a growing array, not a failed assertion.)
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "util/proxy_logger.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {

std::string bytes_of(const std::vector<uint8_t>& v) { return std::string(v.begin(), v.end()); }

/// The 10-byte varint of 2^64 - 1, and of 2^64 - 5.
const std::vector<uint8_t> kAllOnes{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01};
const std::vector<uint8_t> kMinusFive{0xFB, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01};

/// Field 1 of wire type 2: its tag, the length as the given bytes, the payload.
std::string field_one(const std::vector<uint8_t>& length_varint, const std::string& payload) {
    std::string out(1, '\x0A');
    out += bytes_of(length_varint);
    return out + payload;
}

}  // namespace

int main() {
    // A length that fits: one element, the text as it was.
    {
        const auto fields = ProxyLogger::decode_raw_fields(field_one({0x03}, "abc"));
        assert(fields.is_array() && fields.size() == 1);
        assert(fields[0]["f"] == 1 && fields[0]["w"] == "bytes" && fields[0]["len"] == 3 && fields[0]["text"] == "abc");
    }

    // A length one past what is left ends the decode with what came before it: here nothing.
    assert(ProxyLogger::decode_raw_fields(field_one({0x04}, "abc")).empty());

    // A varint field before it is kept when the length after it is refused.
    {
        const std::string prefix("\x08\x07", 2);   // field 1, wire type 0, value 7
        const auto fields = ProxyLogger::decode_raw_fields(prefix + field_one({0x09}, "abc"));
        assert(fields.is_array() && fields.size() == 1);
        assert(fields[0]["f"] == 1 && fields[0]["w"] == "varint" && fields[0]["v"] == 7);
    }

    // The lengths that were the defect: `pos + len` wraps below the message's size. Each is refused, and what came before it survives, whatever follows it.
    for (const auto& hostile : {kAllOnes, kMinusFive}) {
        for (const std::string payload : {std::string(), std::string("x"), std::string(40, 'y')}) {
            const auto bare = ProxyLogger::decode_raw_fields(field_one(hostile, payload));
            assert(bare.is_array() && bare.empty());
            const std::string prefix("\x08\x07", 2);
            const auto kept = ProxyLogger::decode_raw_fields(prefix + field_one(hostile, payload));
            assert(kept.is_array() && kept.size() == 1 && kept[0]["v"] == 7);
        }
    }

    std::cout << "proxy logger raw field checks passed\n";
}
