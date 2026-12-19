// The edges of the ability trigger scan: the last record-id window a payload
// can hold, the window that does not fit inside it, the one-bit written-flag
// in front of a parameter, and the transform found by its own scale triple.
#include "protocol/emit/ability_trigger_codec.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

using aoc::protocol::emit::AbilityTriggerCodec;

namespace {

// The record id of the Tank_Wall trigger captured live on 2026-09-19 at
// 12:30:53, the same value the existing test decodes: the character may use
// it, and nothing else in the payloads below does.
constexpr uint64_t kRecordId = 0x5429e45cf5980001ULL;

// `aim_at` looks for three scale doubles, so a transform is 192 bits of tail
// and 192 bits of translation in front of it. Nothing of the module's is
// public, so the test carries its own copy of that width.
constexpr size_t kTransformTail = 192;

// The aimed payload is 500 bits long and holds, in this order: the record id
// at bit 0 (bits 0..63), a written-bit-free gap (bits 64..115), the three
// translation doubles (bits 116..307, the ground under where the player
// pointed) and the three scale doubles of (1.0, 1.0, 1.0) (bits 308..499).
//
// 308 + 192 == 500 == payload_bits, so the scale triple sits in the last
// window `aim_at` can reach, and 500 is above the 2 * 192 the guard asks for
// and below the 3 * 192 the guard is not allowed to ask for.
constexpr size_t kAimedBits = 500;
constexpr size_t kAimedBytes = 64;   // 512 bits of buffer for 500 bits of payload
constexpr size_t kScaleAt = kAimedBits - kTransformTail;          // 308
constexpr size_t kTranslationAt = kScaleAt - kTransformTail;      // 116

// The ground of the second of the two Magma Field casts the module's comment
// cites, seconds apart: (-782335.5, 619095.8, 15810.5), aimed at a goblin
// standing at (-782303.9, 619104.5, 15957.9).
constexpr double kCastX = -782335.5;
constexpr double kCastY = 619095.8;
constexpr double kCastZ = 15810.5;

class Bits {
public:
    explicit Bits(size_t bytes) : data_(bytes, 0) {}

    void put(size_t at, uint64_t value, int count) {
        ue5::write_bits(data_.data(), data_.size(), at, value, count);
    }
    void put_double(size_t at, double value) {
        uint64_t raw = 0;
        std::memcpy(&raw, &value, sizeof(raw));
        put(at, raw, 64);
    }

    const uint8_t* data() const { return data_.data(); }
    size_t size() const { return data_.size(); }

private:
    std::vector<uint8_t> data_;
};

// A double with a bit pattern of its own, so a case does not depend on which
// quiet NaN the standard library happens to hand out.
double from_bits(uint64_t raw) {
    double value = 0;
    std::memcpy(&value, &raw, sizeof(value));
    return value;
}

Bits aimed(double x, double y, double z) {
    Bits bits(kAimedBytes);
    bits.put(0, kRecordId, 64);
    bits.put_double(kTranslationAt, x);
    bits.put_double(kTranslationAt + 64, y);
    bits.put_double(kTranslationAt + 128, z);
    // Every trigger measured carries a scale of (1.0, 1.0, 1.0), and three
    // doubles of exactly one are the 192-bit tail the transform is found by.
    for (size_t i = 0; i < 3; ++i) bits.put_double(kScaleAt + i * 64, 1.0);
    return bits;
}

}  // namespace

int main() {
    // `known` decides whether a record id is one this character may use; only
    // the one captured id below is.
    const auto known = [](uint64_t id) { return id == kRecordId; };

    // A 128-bit payload opens 64-bit windows at offsets 0 through 64: the last
    // one ends on the payload's last bit. Put the record id at bit 64, so it
    // fills exactly that last window and nothing else.
    {
        Bits bits(32);
        bits.put(64, kRecordId, 64);
        const auto trigger =
            AbilityTriggerCodec::decode(bits.data(), bits.size(), 0, 128, known);
        assert(trigger);
        assert(trigger->ability_id == kRecordId);
        // 64 == payload_bits - 64, the last window the scan opens.
        assert(trigger->guid_offset == size_t(64));
        // The record id ends where the payload ends, so both parameters sit
        // behind the tail and stay at their default.
        assert(trigger->client_instance_id == 0);
        assert(trigger->animation_index == 0);
        // 128 bits hold no transform: two scale tails would need 384.
        assert(!trigger->has_location);
    }

    // The same payload, with the record id 32 bits past its end. A window that
    // is not wholly inside the payload is not a record id: the codec only reads
    // what the payload contains. The 32 bits of record id that follow are real
    // bytes of the packet, which is exactly what the module's comment is about
    // -- "reading past its end returns whatever follows in the packet -- which
    // was echoed straight back to the client as an `AnimationCounter` of
    // 0xFF800000".
    {
        Bits bits(32);
        bits.put(96, kRecordId, 64);
        assert(!AbilityTriggerCodec::decode(bits.data(), bits.size(), 0, 128, known));
    }

    // A payload that is nothing but the record id: the two parameters are
    // behind its end, and 42 sits in the packet right after it, waiting.
    {
        Bits bits(32);
        bits.put(0, kRecordId, 64);
        bits.put(64, 1, 1);    // the written-bit of ClientInstanceId
        bits.put(65, 42, 32);  // its value
        const auto trigger =
            AbilityTriggerCodec::decode(bits.data(), bits.size(), 0, 64, known);
        assert(trigger);
        assert(trigger->ability_id == kRecordId);
        assert(trigger->guid_offset == 0);
        // Both parameters are read only from what the payload holds, so 42 is
        // not a ClientInstanceId and the bit after it is not a written-bit.
        assert(trigger->client_instance_id == 0);
        assert(trigger->animation_index == 0);
    }

    // The written-bit in front of a parameter is one bit, and the value starts
    // on the next one. Here that next bit is 1 and the 31 value bits behind it
    // are 0, so a ClientInstanceId of 1 was sent -- the first of the three the
    // module's comment names ("three captured triggers read 3, 5 and 7 where
    // the client had sent 1, 2 and 3"). Reading a second bit as part of the
    // flag would shift the field by one and read 0.
    {
        Bits bits(32);
        bits.put(0, kRecordId, 64);
        bits.put(64, 1, 1);  // ClientInstanceId was written
        bits.put(65, 1, 1);  // bit 0 of its value
        const auto trigger =
            AbilityTriggerCodec::decode(bits.data(), bits.size(), 0, 200, known);
        assert(trigger);
        assert(trigger->ability_id == kRecordId);
        assert(trigger->guid_offset == 0);
        assert(trigger->client_instance_id == 1);
        // AnimationIndex was left at its default: its written-bit, at bit 97,
        // is 0.
        assert(trigger->animation_index == 0);
    }

    // The aimed payload, at exactly the length that puts its scale triple in
    // the last window `aim_at` reaches. 500 is past the 2 * 192 the guard
    // demands, so the scan runs, and the transform is the one the module's
    // comment cites for the second Magma Field cast.
    {
        const Bits bits = aimed(kCastX, kCastY, kCastZ);
        const auto trigger = AbilityTriggerCodec::decode(
            bits.data(), bits.size(), 0, kAimedBits, known);
        assert(trigger);
        assert(trigger->ability_id == kRecordId);
        assert(trigger->guid_offset == 0);
        // The written-bit at bit 64 is 0, so neither parameter is sent.
        assert(trigger->client_instance_id == 0);
        assert(trigger->animation_index == 0);
        assert(trigger->has_location);
        // Ground, not the goblin: thirty centimetres across, a metre and a half
        // below (-782303.9, 619104.5, 15957.9).
        assert(trigger->x == kCastX);
        assert(trigger->y == kCastY);
        assert(trigger->z == kCastZ);
    }

    // The same payload with a translation of negative infinity in x. "Three
    // coordinates that are not numbers is not this": the one non-finite
    // coordinate rejects the window, and there is no second scale triple in
    // the payload, so no aim is reported at all.
    {
        const double infinity = from_bits(0xFFF0000000000000ULL);
        const Bits bits = aimed(infinity, kCastY, kCastZ);
        const auto trigger = AbilityTriggerCodec::decode(
            bits.data(), bits.size(), 0, kAimedBits, known);
        assert(trigger);
        assert(trigger->ability_id == kRecordId);
        assert(!trigger->has_location);
    }

    // And with a ground height of 0. A coordinate that is zero is not a
    // coordinate that is not a number: the guard is against the origin, and
    // only when all three are the origin. So the aim is reported, with z 0.
    {
        const Bits bits = aimed(kCastX, kCastY, 0.0);
        const auto trigger = AbilityTriggerCodec::decode(
            bits.data(), bits.size(), 0, kAimedBits, known);
        assert(trigger);
        assert(trigger->ability_id == kRecordId);
        assert(trigger->has_location);
        assert(trigger->x == kCastX);
        assert(trigger->y == kCastY);
        assert(trigger->z == 0.0);
    }

    std::cout << "test_ability_trigger_codec_edges: ok\n";
    return 0;
}
