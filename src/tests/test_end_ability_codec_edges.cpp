// Edges of the end ability codec: refusal on zero component GUID, field bounds, parameter presence and instance ID boundary values.
#include "protocol/emit/end_ability_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::EndAbilityCodec;

namespace {

struct DecodedEndAbility {
    uint8_t has_rep_layout = 0;
    uint8_t is_actor = 0;
    uint64_t guid = 0;
    uint32_t server_id = 0;
    uint32_t randomizer = 0;
    uint8_t stably_named = 0;
    uint64_t fields_payload_bits = 0;
    uint32_t field_index = 0;
    size_t field_bits = 0;
    uint64_t params_payload_bits = 0;
    uint8_t presence_bit = 0;
    int32_t instance_id = 0;
    size_t total_bits = 0;
};

DecodedEndAbility decode_end_ability(const BunchWriter& block) {
    DecodedEndAbility d;
    const uint8_t* data = block.data();
    const size_t len = block.byte_size();
    size_t at = 0;

    d.has_rep_layout = static_cast<uint8_t>(ue5::read_bits(data, len, at, 1));
    d.is_actor = static_cast<uint8_t>(ue5::read_bits(data, len, at, 1));
    d.guid = ue5::read_bits(data, len, at, 64);
    d.server_id = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
    d.randomizer = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
    d.stably_named = static_cast<uint8_t>(ue5::read_bits(data, len, at, 1));

    d.fields_payload_bits = ue5::read_sip(data, len, at);
    const size_t fields_start = at;

    const size_t before_field = at;
    d.field_index = ue5::read_serialize_int(data, len, at, EndAbilityCodec::kFieldMax);
    d.field_bits = at - before_field;

    d.params_payload_bits = ue5::read_sip(data, len, at);
    const size_t params_start = at;

    d.presence_bit = static_cast<uint8_t>(ue5::read_bits(data, len, at, 1));
    // A parameter left at its default is the presence bit 0 and no value (docs/rpc-parameter-wire.md).
    if (d.presence_bit) d.instance_id = static_cast<int32_t>(ue5::read_bits(data, len, at, 32));

    assert(at - params_start == d.params_payload_bits);
    assert(at - fields_start == d.fields_payload_bits);
    d.total_bits = at;
    return d;
}

}  // namespace

int main() {
    // Zero component GUID refusal: build throws std::invalid_argument when component_guid is 0.
    {
        bool refused = false;
        std::string err_msg;
        try {
            EndAbilityCodec::client_end_ability(0, 100);
        } catch (const std::invalid_argument& ex) {
            refused = true;
            err_msg = ex.what();
        }
        assert(refused);
        assert(err_msg == "An end needs a component");
    }

    // Refusal across instance ID boundaries: zero GUID is refused regardless of instance ID sign or magnitude.
    {
        bool refused_min = false;
        try {
            EndAbilityCodec::client_end_ability(0, std::numeric_limits<int32_t>::min());
        } catch (const std::invalid_argument&) {
            refused_min = true;
        }
        assert(refused_min);

        bool refused_max = false;
        try {
            EndAbilityCodec::client_end_ability(0, std::numeric_limits<int32_t>::max());
        } catch (const std::invalid_argument&) {
            refused_max = true;
        }
        assert(refused_max);

        bool refused_zero = false;
        try {
            EndAbilityCodec::client_end_ability(0, 0);
        } catch (const std::invalid_argument&) {
            refused_zero = true;
        }
        assert(refused_zero);

        bool refused_neg = false;
        try {
            EndAbilityCodec::client_end_ability(0, -1);
        } catch (const std::invalid_argument&) {
            refused_neg = true;
        }
        assert(refused_neg);
    }

    // Just inside the limit: component GUID 1 is accepted, encoding all fields and 185 total bits.
    {
        const auto block = EndAbilityCodec::client_end_ability(1ULL, 42);
        assert(block.bit_pos() == 185);
        assert(block.byte_size() == 24);
        const auto d = decode_end_ability(block);
        assert(d.has_rep_layout == 0);
        assert(d.is_actor == 0);
        assert(d.guid == 1ULL);
        assert(d.server_id == 0);
        assert(d.randomizer == 0);
        assert(d.stably_named == 1);
        assert(d.fields_payload_bits == 46);
        assert(d.field_index == 16);
        assert(d.field_bits == 5);
        assert(d.params_payload_bits == 33);
        assert(d.presence_bit == 1);
        assert(d.instance_id == 42);
        assert(d.total_bits == 185);
    }

    // Upper limit of component GUID: UINT64_MAX encodes all 64 bits of GUID without overflow.
    {
        const uint64_t max_guid = std::numeric_limits<uint64_t>::max();
        const auto block = EndAbilityCodec::client_end_ability(max_guid, 42);
        assert(block.bit_pos() == 185);
        const auto d = decode_end_ability(block);
        assert(d.guid == max_guid);
        assert(d.instance_id == 42);
    }

    // Header constants: field 16 bounded by component cache limit 31.
    assert(EndAbilityCodec::kClientEndAbilityField == 16u);
    assert(EndAbilityCodec::kFieldMax == 31u);
    assert(EndAbilityCodec::kClientEndAbilityField < EndAbilityCodec::kFieldMax);

    // Adaptive SerializeInt width: 16 bounded by 31 consumes exactly 5 bits (masks 1, 2, 4, 8, 16).
    assert(ue5::serialize_int_bit_count(EndAbilityCodec::kClientEndAbilityField, EndAbilityCodec::kFieldMax) == 5);

    // Instance ID boundary: zero (a character's first use, KEMWAYSE's Whirlwind of 2026-10-01) is the parameter's default, which a
    // sender leaves out: the presence bit 0 and no value (a4d9563b, docs/rpc-parameter-wire.md). 153 bits, 32 fewer than any other id.
    {
        const auto block = EndAbilityCodec::client_end_ability(0xABCDULL, 0);
        assert(block.bit_pos() == 153);
        assert(block.byte_size() == 20);
        const auto d = decode_end_ability(block);
        assert(d.presence_bit == 0);
        assert(d.instance_id == 0);
        assert(d.params_payload_bits == 1);
        assert(d.fields_payload_bits == 14);   // SerializeInt 5 + SIP 8 + the one parameter bit
        assert(d.total_bits == 153);
    }

    // Instance ID boundary: INT32_MIN (-2147483648) preserves sign across 32 bits.
    {
        const int32_t min_id = std::numeric_limits<int32_t>::min();
        const auto block = EndAbilityCodec::client_end_ability(0xABCDULL, min_id);
        assert(block.bit_pos() == 185);
        const auto d = decode_end_ability(block);
        assert(d.presence_bit == 1);
        assert(d.instance_id == min_id);
    }

    // Instance ID boundary: INT32_MAX (2147483647) preserves maximum positive 32-bit integer.
    {
        const int32_t max_id = std::numeric_limits<int32_t>::max();
        const auto block = EndAbilityCodec::client_end_ability(0xABCDULL, max_id);
        assert(block.bit_pos() == 185);
        const auto d = decode_end_ability(block);
        assert(d.presence_bit == 1);
        assert(d.instance_id == max_id);
    }

    // Instance ID boundary: -1 (all 32 bits set in two's complement).
    {
        const auto block = EndAbilityCodec::client_end_ability(0xABCDULL, -1);
        assert(block.bit_pos() == 185);
        const auto d = decode_end_ability(block);
        assert(d.presence_bit == 1);
        assert(d.instance_id == -1);
    }

    // Instance ID boundary: 1 (smallest positive instance id).
    {
        const auto block = EndAbilityCodec::client_end_ability(0xABCDULL, 1);
        assert(block.bit_pos() == 185);
        const auto d = decode_end_ability(block);
        assert(d.presence_bit == 1);
        assert(d.instance_id == 1);
    }

    // Exact raw bit offsets and framing across the 185-bit block.
    {
        const uint64_t guid = 0x1234567890ABCDEFULL;
        const int32_t instance = 0x55AA55AA;
        const auto block = EndAbilityCodec::client_end_ability(guid, instance);
        const uint8_t* data = block.data();
        const size_t len = block.byte_size();

        assert(ue5::read_bits_at(data, len, 0, 1) == 0);
        assert(ue5::read_bits_at(data, len, 1, 1) == 0);
        assert(ue5::read_bits_at(data, len, 2, 64) == guid);
        assert(ue5::read_bits_at(data, len, 66, 32) == 0);
        assert(ue5::read_bits_at(data, len, 98, 32) == 0);
        assert(ue5::read_bits_at(data, len, 130, 1) == 1);
        assert(ue5::read_bits_at(data, len, 131, 8) == 0x5Cu);
        assert(ue5::read_bits_at(data, len, 139, 1) == 0);
        assert(ue5::read_bits_at(data, len, 140, 1) == 0);
        assert(ue5::read_bits_at(data, len, 141, 1) == 0);
        assert(ue5::read_bits_at(data, len, 142, 1) == 0);
        assert(ue5::read_bits_at(data, len, 143, 1) == 1);
        assert(ue5::read_bits_at(data, len, 139, 5) == 16u);
        assert(ue5::read_bits_at(data, len, 144, 8) == 0x42u);
        assert(ue5::read_bits_at(data, len, 152, 1) == 1);
        assert(ue5::read_bits_at(data, len, 153, 32) == static_cast<uint32_t>(instance));
    }

    // Orthogonality: changing a non-default instance ID leaves header, field index and lengths identical.
    {
        const uint64_t guid = 0xCAFEBABEULL;
        const auto b_one = EndAbilityCodec::client_end_ability(guid, 1);
        const auto b_neg = EndAbilityCodec::client_end_ability(guid, -1);
        assert(b_one.bit_pos() == 185 && b_neg.bit_pos() == 185);

        assert(ue5::read_bits_at(b_one.data(), b_one.byte_size(), 0, 64) ==
               ue5::read_bits_at(b_neg.data(), b_neg.byte_size(), 0, 64));
        assert(ue5::read_bits_at(b_one.data(), b_one.byte_size(), 64, 64) ==
               ue5::read_bits_at(b_neg.data(), b_neg.byte_size(), 64, 64));
        assert(ue5::read_bits_at(b_one.data(), b_one.byte_size(), 128, 25) ==
               ue5::read_bits_at(b_neg.data(), b_neg.byte_size(), 128, 25));
        assert(ue5::read_bits_at(b_one.data(), b_one.byte_size(), 153, 32) !=
               ue5::read_bits_at(b_neg.data(), b_neg.byte_size(), 153, 32));
    }

    // Instance zero against a non-default id: the same 131-bit prologue and field index, then lengths that count one parameter bit, not 33,
    // and the presence bit 0 where the other has 1 and a value.
    {
        const uint64_t guid = 0xCAFEBABEULL;
        const auto b_zero = EndAbilityCodec::client_end_ability(guid, 0);
        const auto b_one = EndAbilityCodec::client_end_ability(guid, 1);
        assert(b_zero.bit_pos() + 32 == b_one.bit_pos());

        const uint8_t* zero = b_zero.data();
        const size_t zero_len = b_zero.byte_size();
        const uint8_t* one = b_one.data();
        const size_t one_len = b_one.byte_size();
        assert(ue5::read_bits_at(zero, zero_len, 0, 64) == ue5::read_bits_at(one, one_len, 0, 64));
        assert(ue5::read_bits_at(zero, zero_len, 64, 64) == ue5::read_bits_at(one, one_len, 64, 64));
        assert(ue5::read_bits_at(zero, zero_len, 128, 3) == ue5::read_bits_at(one, one_len, 128, 3));
        assert(ue5::read_bits_at(zero, zero_len, 139, 5) == ue5::read_bits_at(one, one_len, 139, 5));

        // Exact raw bits of the zero block: the two SIP length prefixes (14 and 1), the field, the one parameter bit.
        assert(ue5::read_bits_at(zero, zero_len, 130, 1) == 1);
        assert(ue5::read_bits_at(zero, zero_len, 131, 8) == 0x1Cu);
        assert(ue5::read_bits_at(zero, zero_len, 139, 5) == 16u);
        assert(ue5::read_bits_at(zero, zero_len, 144, 8) == 0x02u);
        assert(ue5::read_bits_at(zero, zero_len, 152, 1) == 0);
        assert(ue5::read_bits_at(one, one_len, 152, 1) == 1);
    }

    // Orthogonality: changing component GUID leaves header flags, server/randomizer, stably-named and payload identical.
    {
        const auto b_g1 = EndAbilityCodec::client_end_ability(0x11111111ULL, 777);
        const auto b_g2 = EndAbilityCodec::client_end_ability(0x22222222ULL, 777);
        assert(b_g1.bit_pos() == 185 && b_g2.bit_pos() == 185);

        assert(ue5::read_bits_at(b_g1.data(), b_g1.byte_size(), 0, 2) ==
               ue5::read_bits_at(b_g2.data(), b_g2.byte_size(), 0, 2));
        assert(ue5::read_bits_at(b_g1.data(), b_g1.byte_size(), 2, 64) !=
               ue5::read_bits_at(b_g2.data(), b_g2.byte_size(), 2, 64));
        assert(ue5::read_bits_at(b_g1.data(), b_g1.byte_size(), 66, 32) ==
               ue5::read_bits_at(b_g2.data(), b_g2.byte_size(), 66, 32));
        assert(ue5::read_bits_at(b_g1.data(), b_g1.byte_size(), 98, 32) ==
               ue5::read_bits_at(b_g2.data(), b_g2.byte_size(), 98, 32));
        assert(ue5::read_bits_at(b_g1.data(), b_g1.byte_size(), 130, 55) ==
               ue5::read_bits_at(b_g2.data(), b_g2.byte_size(), 130, 55));
    }

    // Sum of parts: fixed structural widths account for all 185 bits.
    {
        constexpr size_t kPrologueBits = 1 + 1 + 64 + 32 + 32 + 1; // 131 bits
        constexpr size_t kFieldsSipBits = 8;                       // SIP for 46
        constexpr size_t kFieldBits = 5;                           // SerializeInt(16, 31)
        constexpr size_t kParamsSipBits = 8;                       // SIP for 33
        constexpr size_t kPresenceBits = 1;                        // ClientInstanceId presence
        constexpr size_t kInstanceIdBits = 32;                     // int32 value
        constexpr size_t kParamsTotal = kPresenceBits + kInstanceIdBits; // 33 bits
        constexpr size_t kFieldsTotal = kFieldBits + kParamsSipBits + kParamsTotal; // 46 bits
        constexpr size_t kTotalExpected = kPrologueBits + kFieldsSipBits + kFieldsTotal; // 185 bits

        const auto block = EndAbilityCodec::client_end_ability(0x999ULL, 123);
        assert(block.bit_pos() == kTotalExpected);
        assert(block.byte_size() == (kTotalExpected + 7) / 8);
    }

    std::cout << "test_end_ability_codec_edges: ok\n";
    return 0;
}
