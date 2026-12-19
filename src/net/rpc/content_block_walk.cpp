// Holds the bodies moved out of content_block_walk.h.
// The header's own file comment explains the thing.
#include "net/rpc/content_block_walk.h"

namespace aoc::net::rpc {

size_t read_object_reference(const uint8_t* data, size_t data_len,
                             size_t pos, size_t end, int depth) {
    // client_routine.txt:66 (`a5 > 16`) is the recursion depth the client
    // itself gives up at.
    constexpr int kMaxDepth = 16;
    constexpr size_t kBad = std::numeric_limits<size_t>::max();
    if (depth > kMaxDepth) return kBad;
    if (pos + 128 > end) return kBad;

    size_t p = pos;
    const uint64_t object_id = ue5::read_bits(data, data_len, p, 64);
    ue5::read_bits(data, data_len, p, 32); // ServerId
    ue5::read_bits(data, data_len, p, 32); // Randomizer

    if (object_id != 1) return p; // 0 = null (:106); else already known, no more bits

    if (p + 8 > end) return kBad;
    const uint8_t flags = static_cast<uint8_t>(ue5::read_bits(data, data_len, p, 8));
    if ((flags & 1) == 0) return p; // :220

    p = read_object_reference(data, data_len, p, end, depth + 1); // outer object, :273
    if (p == kBad) return kBad;

    // FString path/name, :277.
    if (p + 32 > end) return kBad;
    const int32_t save_num = static_cast<int32_t>(ue5::read_bits(data, data_len, p, 32));
    const size_t char_count = save_num >= 0
        ? static_cast<size_t>(save_num)
        : static_cast<size_t>(-static_cast<int64_t>(save_num));
    const size_t char_bits = save_num >= 0 ? 8 : 16;
    const size_t string_bits = char_count * char_bits;
    if (p + string_bits > end) return kBad;
    p += string_bits;

    if (flags & 4) { // :278-292
        if (p + 32 > end) return kBad;
        p += 32;
    }
    return p;
}

size_t skip_subobject_block(const uint8_t* data, size_t data_len, size_t pos, size_t end) {
    const size_t after_ref = read_object_reference(data, data_len, pos, end);
    if (after_ref == std::numeric_limits<size_t>::max()) return pos;
    size_t sip_pos = after_ref;
    const uint64_t payload_bits = ue5::read_sip(data, data_len, sip_pos);
    // By subtraction: a crafted SIP claims up to 2^64 bits, and
    // `sip_pos + payload_bits` would wrap back inside the block itself,
    // the size_t wrap docs/open-defects.md "A crafted RPC block length
    // wrapped size_t and hung the server" names for the actor block.
    if (payload_bits == 0 || sip_pos > end || payload_bits > end - sip_pos) return pos;
    return sip_pos + payload_bits;
}

std::optional<ComponentCall> read_component_call(const uint8_t* data, size_t data_len, size_t pos, size_t end,
                                                 uint32_t field_bound) {
    // `end` is a bit position inside the packet, and the header (the object, then two lengths) must fit before it.
    if (end > data_len * 8 || pos > end || end - pos < 128) return std::nullopt;
    ComponentCall call;
    size_t at = pos;
    call.object_id = ue5::read_bits(data, data_len, at, 64);
    // Null is no component and 1 is the default GUID, whose export record follows the reference (read_object_reference): neither
    // is the plain reference this header is read for.
    if (call.object_id <= 1) return std::nullopt;
    at += 64;  // the server id and the randomizer
    const uint64_t payload_bits = ue5::read_sip(data, data_len, at);
    if (at > end || payload_bits > end - at) return std::nullopt;
    const size_t block_end = at + static_cast<size_t>(payload_bits);
    call.field = ue5::read_serialize_int(data, data_len, at, field_bound);
    call.parameter_bits = ue5::read_sip(data, data_len, at);
    if (at > block_end || call.parameter_bits > block_end - at) return std::nullopt;
    call.parameters = at;
    return call;
}

std::optional<uint64_t> read_triggered_ability(const uint8_t* data, size_t data_len, const ComponentCall& call,
                                               size_t end) {
    // [1 written][int64 AbilityGuid] is the first parameter; a trigger that stops short has none to read.
    if (call.parameter_bits < 65 || call.parameters > end || end - call.parameters < 65) return std::nullopt;
    size_t at = call.parameters;
    if (!ue5::read_bits(data, data_len, at, 1)) return std::nullopt;   // left at its default
    const uint64_t record = ue5::read_bits(data, data_len, at, 64);
    if (!record) return std::nullopt;   // a record of zero names no ability
    return record;
}

int32_t read_triggered_instance(const uint8_t* data, size_t data_len, const ComponentCall& call, size_t end) {
    // The parameter behind the record: [1 written][int32 ClientInstanceId], from the 65th bit on. Each read is checked against the call's own length
    // and the packet's by subtraction, so a call that stops short -- or a crafted one -- reads the default and never a bit of what follows it.
    constexpr size_t kRecordBits = 1 + 64;
    constexpr size_t kInstanceBits = 1 + 32;
    const auto holds = [&](size_t bits) { return call.parameter_bits >= bits && call.parameters <= end && end - call.parameters >= bits; };
    if (!holds(kRecordBits + 1)) return 0;
    size_t at = call.parameters + kRecordBits;
    if (!ue5::read_bits(data, data_len, at, 1)) return 0;   // left at its default
    if (!holds(kRecordBits + kInstanceBits)) return 0;
    return static_cast<int32_t>(ue5::read_bits(data, data_len, at, 32));
}

}  // namespace aoc::net::rpc
