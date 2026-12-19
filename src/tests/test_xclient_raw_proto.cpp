// decode_raw_proto (services/xclient/xclient_service.h) reads the raw bytes of a client's CreateCharacterRequest for the log. A length-delimited field whose declared length is
// near 2^64 wrapped `pos + len > size`: the field was accepted with bytes the message did not have, and `pos += len` moved the read position by the wrapped amount -- for some
// lengths back to the start, so the loop read the same bytes again for ever and the vector grew until memory ran out (nine of Hermes' audit rounds named it). This pins the reader
// on both sides of the buffer's end and on the lengths that wrap. (The lengths that loop for ever are not fed to it: on the old code that would be a hang and a growing vector, not a
// failed assertion.)
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "services/xclient/xclient_service.h"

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
    // A length that fits: one field, the bytes as they were.
    {
        const auto fields = decode_raw_proto(field_one({0x03}, "abc"));
        assert(fields.size() == 1);
        assert(fields[0].field_num == 1 && fields[0].wire_type == 2 && fields[0].bytes_val == "abc");
    }

    // A length one past what is left ends the decode with what came before it: here nothing.
    assert(decode_raw_proto(field_one({0x04}, "abc")).empty());

    // A varint field before it is kept when the length after it is refused.
    {
        const std::string prefix("\x08\x07", 2);   // field 1, wire type 0, value 7
        const auto fields = decode_raw_proto(prefix + field_one({0x09}, "abc"));
        assert(fields.size() == 1);
        assert(fields[0].wire_type == 0 && fields[0].varint_val == 7);
    }

    // The lengths that were the defect: `pos + len` wraps below the message's size. Each is refused, and what came before it survives, whatever follows it.
    for (const auto& hostile : {kAllOnes, kMinusFive}) {
        for (const std::string payload : {std::string(), std::string("x"), std::string(40, 'y')}) {
            assert(decode_raw_proto(field_one(hostile, payload)).empty());
            const std::string prefix("\x08\x07", 2);
            const auto kept = decode_raw_proto(prefix + field_one(hostile, payload));
            assert(kept.size() == 1 && kept[0].varint_val == 7);
        }
    }

    // #2027: extract_customization_json reads "CustomizationDataKey" blobs regardless of JSON key order
    // (e.g. CreateInfoPatcher alphabetical dumps where bIsCapeVisible precedes presetGuid) and handles
    // braces inside JSON string values as well as fallback blobs without CustomizationDataKey.
    {
        const std::string sorted_json =
            "{\"bIsCapeVisible\":true,\"class\":\"Rogue\",\"gender\":\"Female\","
            "\"note\":\"escaped}brace\",\"presetGuid\":\"0\",\"race\":\"Dunir\"}";
        std::string entry;
        pb_encode_bytes(entry, 1, "CustomizationDataKey");
        pb_encode_bytes(entry, 2, sorted_json);
        std::string wrapper;
        pb_encode_bytes(wrapper, 2, entry);
        std::string create_info;
        pb_encode_bytes(create_info, 1, wrapper);
        pb_encode_uint64(create_info, 4, 17752);
        pb_encode_bytes(create_info, 5, "Riverlands");

        const std::string got = extract_customization_json(create_info);
        assert(got == sorted_json);

        StoredCharacter sc;
        extract_create_info(create_info, sc);
        assert(sc.class_name == "Rogue");
        assert(sc.race_name == "Dunir");
        assert(sc.gender_name == "Female");
        assert(sc.archetype_id == 17752);

        // Fallback without CustomizationDataKey wrapping.
        const std::string got_fallback = extract_customization_json("PREFIX" + sorted_json + "TAIL");
        assert(got_fallback == sorted_json);
    }

    std::cout << "xclient raw proto checks passed\n";
}
