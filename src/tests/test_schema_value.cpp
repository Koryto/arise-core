// SchemaValue is a keyed sum-type: every factory stamps the PropType naming the ONE storage it
// populates, writes only that storage, and leaves the rest at their declared defaults; ActorRuntime
// then packs (component_index, handle) into one 64-bit key so root and component values never collide.
#include "protocol/emit/schema_value.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

using aoc::protocol::emit::ActorRuntime;
using aoc::protocol::emit::FRotator;
using aoc::protocol::emit::FVector3;
using aoc::protocol::emit::SchemaValue;
using aoc::protocol::schema::ActorType;
using aoc::protocol::schema::PropType;

namespace {

// Which single storage a factory is documented to populate.  `Scalar` covers the five
// arithmetic members (b/u/i/f) — only one of which is ever meaningful.
enum class Slot { Scalar, Str, Bytes, Vec, Rot, NetGUID };

// The type tag must name the expected PropType, and every storage OTHER than `slot`
// must still read as its declared default (traced from the member initialisers in
// schema_value.h, which set each factory's SchemaValue v; to the member defaults).
void assert_only(const SchemaValue& v, PropType t, Slot slot) {
    assert(v.type == t);
    if (slot != Slot::Str)     assert(v.str.empty());
    if (slot != Slot::Bytes)   assert(v.bytes.empty());
    if (slot != Slot::Vec)
        assert(v.vec.x == 0.0f && v.vec.y == 0.0f && v.vec.z == 0.0f);
    if (slot != Slot::Rot)     assert(v.rot.pitch == 0 && v.rot.yaw == 0 && v.rot.roll == 0);
    if (slot != Slot::NetGUID) assert(v.netguid == 0);
    if (slot != Slot::Scalar)
        assert(v.b == false && v.u == 0 && v.i == 0 && v.f == 0.0);
}

}  // namespace

int main() {
    // ── The POD helpers and the value they are documented to hold ──
    const FVector3 zero_vec;
    assert(zero_vec.x == 0.0f && zero_vec.y == 0.0f && zero_vec.z == 0.0f);
    const FRotator zero_rot;
    assert(zero_rot.pitch == 0 && zero_rot.yaw == 0 && zero_rot.roll == 0);

    // A default-constructed SchemaValue carries the members' defaults: type is the
    // PropType::UInt32 declared on the `type` member, and it is usable with no factory.
    const SchemaValue defaulted;
    assert_only(defaulted, PropType::UInt32, Slot::Scalar);
    assert(defaulted.b == false);
    assert(defaulted.u == 0);
    assert(defaulted.i == 0);
    assert(defaulted.f == 0.0);
    assert(defaulted.netguid == 0);

    // ── Bool: the bit lives in `b` and never in `u` ──
    for (int raw = 0; raw <= 1; ++raw) {
        const bool bit = raw != 0;
        const SchemaValue v = SchemaValue::make_bool(bit);
        assert_only(v, PropType::Bool, Slot::Scalar);
        assert(v.b == bit);
        assert(v.u == 0 && v.i == 0 && v.f == 0.0);
    }

    // ── Unsigned integers: extremes of each width, all widened into `u` ──
    {
        const SchemaValue v = SchemaValue::make_u8(0);
        assert_only(v, PropType::UInt8, Slot::Scalar);
        assert(v.u == 0);
    }
    {
        const SchemaValue v = SchemaValue::make_u8(0xFF);
        assert_only(v, PropType::UInt8, Slot::Scalar);
        assert(v.u == 255);
        assert(v.b == false && v.i == 0 && v.f == 0.0);
    }
    {
        const SchemaValue v = SchemaValue::make_u16(0);
        assert_only(v, PropType::UInt16, Slot::Scalar);
        assert(v.u == 0);
    }
    {
        const SchemaValue v = SchemaValue::make_u16(0xFFFF);
        assert_only(v, PropType::UInt16, Slot::Scalar);
        assert(v.u == 65535);
    }
    {
        const SchemaValue v = SchemaValue::make_u32(0);
        assert_only(v, PropType::UInt32, Slot::Scalar);
        assert(v.u == 0);
    }
    {
        // e.g. PrimaryArchetype, the value the header's own example names.
        const SchemaValue v = SchemaValue::make_u32(17747);
        assert_only(v, PropType::UInt32, Slot::Scalar);
        assert(v.u == 17747);
    }
    {
        const SchemaValue v = SchemaValue::make_u32(0xFFFFFFFFu);
        assert_only(v, PropType::UInt32, Slot::Scalar);
        assert(v.u == 4294967295ull);
    }
    {
        const SchemaValue v = SchemaValue::make_u64(0);
        assert_only(v, PropType::UInt64, Slot::Scalar);
        assert(v.u == 0);
    }
    {
        const SchemaValue v = SchemaValue::make_u64(0xFFFFFFFFFFFFFFFFull);
        assert_only(v, PropType::UInt64, Slot::Scalar);
        assert(v.u == 18446744073709551615ull);
    }
    // Adjacent widths are distinct tags over the same `u` storage.
    assert(SchemaValue::make_u8(1).type != SchemaValue::make_u16(1).type);
    assert(SchemaValue::make_u16(1).type != SchemaValue::make_u32(1).type);
    assert(SchemaValue::make_u32(1).type != SchemaValue::make_u64(1).type);
    // …and the value never gets reinterpreted as a signed one.
    assert(SchemaValue::make_u32(0xFFFFFFFFu).i == 0);
    assert(SchemaValue::make_u32(0xFFFFFFFFu).u == 0xFFFFFFFFu);
    assert(SchemaValue::make_u64(0xFFFFFFFFFFFFFFFFull).i == 0);

    // ── Int32: the sign lives in `i`; `u` stays zero even for a negative value ──
    {
        const SchemaValue v = SchemaValue::make_i32(0);
        assert_only(v, PropType::Int32, Slot::Scalar);
        assert(v.i == 0 && v.u == 0);
    }
    {
        const SchemaValue v = SchemaValue::make_i32(-1);
        assert_only(v, PropType::Int32, Slot::Scalar);
        assert(v.i == -1);
        assert(v.u == 0);                    // not sign-extended into the unsigned field
    }
    {
        const SchemaValue v = SchemaValue::make_i32(1);
        assert_only(v, PropType::Int32, Slot::Scalar);
        assert(v.i == 1 && v.u == 0);
    }
    {
        const int32_t most_negative = static_cast<int32_t>(-2147483647 - 1);
        const SchemaValue v = SchemaValue::make_i32(most_negative);
        assert_only(v, PropType::Int32, Slot::Scalar);
        assert(v.i == most_negative);
        assert(v.u == 0);
    }
    {
        const SchemaValue v = SchemaValue::make_i32(2147483647);
        assert_only(v, PropType::Int32, Slot::Scalar);
        assert(v.i == 2147483647);
        assert(v.u == 0);
    }

    // ── Float: a float widened to the `double` member without loss ──
    {
        const SchemaValue v = SchemaValue::make_float(0.0f);
        assert_only(v, PropType::Float, Slot::Scalar);
        assert(v.f == 0.0);
    }
    {
        const SchemaValue v = SchemaValue::make_float(100.0f);
        assert_only(v, PropType::Float, Slot::Scalar);
        assert(v.f == 100.0);
    }
    {
        const float third = 1.0f / 3.0f;
        const SchemaValue v = SchemaValue::make_float(third);
        assert_only(v, PropType::Float, Slot::Scalar);
        // Widening float -> double is exact, so the double is bit-identical.
        assert(v.f == static_cast<double>(third));
    }
    {
        const SchemaValue v = SchemaValue::make_float(-0.5f);
        assert_only(v, PropType::Float, Slot::Scalar);
        assert(v.f == -0.5);
    }
    // A float is not copied into the integer storages.
    assert(SchemaValue::make_float(100.0f).u == 0);
    assert(SchemaValue::make_float(100.0f).i == 0);
    assert(SchemaValue::make_float(100.0f).b == false);
    assert(SchemaValue::make_float(100.0f).type != SchemaValue::make_i32(100).type);

    // ── FString: the string is stored verbatim (a handle is a std::string too) ──
    {
        const SchemaValue v = SchemaValue::make_fstring(std::string("Hatemost"));
        assert_only(v, PropType::FString, Slot::Str);
        assert(v.str == "Hatemost");
        assert(v.str.size() == 8);
    }
    {
        const SchemaValue v = SchemaValue::make_fstring(std::string());
        assert_only(v, PropType::FString, Slot::Str);
        assert(v.str.empty());
    }
    {
        // Every character survives, including the one that a C-string would truncate at.
        const SchemaValue v = SchemaValue::make_fstring(std::string("a\0b", 3));
        assert_only(v, PropType::FString, Slot::Str);
        assert(v.str.size() == 3);
        assert(v.str[0] == 'a' && v.str[1] == '\0' && v.str[2] == 'b');
    }
    {
        // The argument is taken by value and moved in: the payload is byte-identical.
        std::string source = "CharacterName";
        const std::string& alias = source;
        const SchemaValue v = SchemaValue::make_fstring(alias);
        assert_only(v, PropType::FString, Slot::Str);
        assert(v.str == "CharacterName");
        assert(v.str.size() == alias.size());
    }
    // A string is not copied into the byte storage and vice versa.
    assert(SchemaValue::make_fstring(std::string("x")).bytes.empty());
    assert(SchemaValue::make_fstring(std::string("x")).type != PropType::ByteArray);

    // ── NetGUID: its own field, not `u` ──
    {
        const SchemaValue v = SchemaValue::make_netguid(0);
        assert_only(v, PropType::NetGUID, Slot::NetGUID);
        assert(v.netguid == 0);
    }
    {
        const SchemaValue v = SchemaValue::make_netguid(0x01000001ull);
        assert_only(v, PropType::NetGUID, Slot::NetGUID);
        assert(v.netguid == 0x01000001ull);
        assert(v.u == 0);
    }
    {
        const SchemaValue v = SchemaValue::make_netguid(0xFFFFFFFFFFFFFFFFull);
        assert_only(v, PropType::NetGUID, Slot::NetGUID);
        assert(v.netguid == 18446744073709551615ull);
    }
    // A NetGUID is a distinct tag from the same number as a UInt64.
    assert(SchemaValue::make_netguid(7).netguid == 7);
    assert(SchemaValue::make_netguid(7).type != SchemaValue::make_u64(7).type);
    assert(SchemaValue::make_u64(7).netguid == 0);

    // ── FVector: argument order is (x, y, z) ──
    {
        const SchemaValue v = SchemaValue::make_fvector(1.5f, -2.25f, 3.125f);
        assert_only(v, PropType::FVector, Slot::Vec);
        assert(v.vec.x == 1.5f);
        assert(v.vec.y == -2.25f);
        assert(v.vec.z == 3.125f);
    }
    {
        const SchemaValue v = SchemaValue::make_fvector(0.0f, 0.0f, 0.0f);
        assert_only(v, PropType::FVector, Slot::Vec);
        assert(v.vec.x == 0.0f && v.vec.y == 0.0f && v.vec.z == 0.0f);
    }
    {
        // Non-square components, so a permuted argument order cannot pass.
        const SchemaValue v = SchemaValue::make_fvector(1.0f, 2.0f, 4.0f);
        assert_only(v, PropType::FVector, Slot::Vec);
        assert(v.vec.x == 1.0f && v.vec.y == 2.0f && v.vec.z == 4.0f);
    }
    assert(SchemaValue::make_fvector(1.0f, 2.0f, 4.0f).type != PropType::FRotator);

    // ── FRotator: compressed int16s, argument order is (pitch, yaw, roll), and the
    //    limits of int16_t round-trip unchanged ──
    {
        const SchemaValue v = SchemaValue::make_frotator(90, 180, -90);
        assert_only(v, PropType::FRotator, Slot::Rot);
        assert(v.rot.pitch == 90);
        assert(v.rot.yaw == 180);
        assert(v.rot.roll == -90);
    }
    {
        const SchemaValue v = SchemaValue::make_frotator(0, 0, 0);
        assert_only(v, PropType::FRotator, Slot::Rot);
        assert(v.rot.pitch == 0 && v.rot.yaw == 0 && v.rot.roll == 0);
    }
    {
        // All three distinct so a permuted (pitch, yaw, roll) cannot pass.
        const SchemaValue v = SchemaValue::make_frotator(11, 22, 33);
        assert_only(v, PropType::FRotator, Slot::Rot);
        assert(v.rot.pitch == 11);
        assert(v.rot.yaw == 22);
        assert(v.rot.roll == 33);
    }
    {
        const int16_t low = -32768, high = 32767;
        const SchemaValue v = SchemaValue::make_frotator(low, high, low);
        assert_only(v, PropType::FRotator, Slot::Rot);
        assert(v.rot.pitch == -32768);
        assert(v.rot.yaw == 32767);
        assert(v.rot.roll == -32768);
    }
    {
        const SchemaValue v = SchemaValue::make_frotator(-1, 1, -1);
        assert_only(v, PropType::FRotator, Slot::Rot);
        assert(v.rot.pitch == -1 && v.rot.yaw == 1 && v.rot.roll == -1);
    }

    // ── ByteArray and CustomDelta share `bytes` but must not share a PropType ──
    {
        const std::vector<uint8_t> payload{0x00, 0x7F, 0x80, 0xFF};
        const SchemaValue v = SchemaValue::make_bytes(payload);
        assert_only(v, PropType::ByteArray, Slot::Bytes);
        assert(v.bytes.size() == 4);
        assert(v.bytes[0] == 0x00 && v.bytes[1] == 0x7F);
        assert(v.bytes[2] == 0x80 && v.bytes[3] == 0xFF);
    }
    {
        const SchemaValue v = SchemaValue::make_bytes(std::vector<uint8_t>());
        assert_only(v, PropType::ByteArray, Slot::Bytes);
        assert(v.bytes.empty());
    }
    {
        const SchemaValue v = SchemaValue::make_custom_delta(std::vector<uint8_t>{1, 2, 3});
        assert_only(v, PropType::CustomDelta, Slot::Bytes);
        assert(v.bytes.size() == 3);
        assert(v.bytes[0] == 1 && v.bytes[1] == 2 && v.bytes[2] == 3);
    }
    {
        const SchemaValue v = SchemaValue::make_custom_delta(std::vector<uint8_t>());
        assert_only(v, PropType::CustomDelta, Slot::Bytes);
        assert(v.bytes.empty());
    }
    {
        // 0xFF alone still round-trips (no sign extension, no truncation).
        const SchemaValue v = SchemaValue::make_bytes(std::vector<uint8_t>{0xFF});
        assert_only(v, PropType::ByteArray, Slot::Bytes);
        assert(v.bytes.size() == 1 && v.bytes[0] == 0xFF);
    }
    // The two byte-carrying factories are distinct types over the same storage.
    assert(SchemaValue::make_bytes({9}).type !=
           SchemaValue::make_custom_delta({9}).type);
    // The payload itself is identical whichever factory stored it.
    assert(SchemaValue::make_bytes({9}).bytes == SchemaValue::make_custom_delta({9}).bytes);
    assert(SchemaValue::make_bytes({9}).bytes.size() == 1 && SchemaValue::make_bytes({9}).bytes[0] == 9);

    // ── ActorRuntime defaults ──
    ActorRuntime rt;
    assert(rt.netguid == 0);
    assert(rt.type == ActorType::StaticWorld);
    assert(rt.root_values.empty());
    assert(rt.component_values.empty());
    assert(rt.actor_netguid == 0);
    assert(rt.archetype_netguid == 0);
    assert(rt.level_netguid == 0);
    assert(rt.actor_server_id == 0 && rt.actor_randomizer == 0);
    assert(rt.archetype_server_id == 0 && rt.archetype_randomizer == 0);
    assert(rt.level_server_id == 0 && rt.level_randomizer == 0);
    assert(rt.spawn_location.x == 0.0f && rt.spawn_location.y == 0.0f &&
           rt.spawn_location.z == 0.0f);
    assert(rt.spawn_rotation.pitch == 0 && rt.spawn_rotation.yaw == 0 &&
           rt.spawn_rotation.roll == 0);
    // Transform headers are decided by the builder until asked otherwise.
    assert(rt.serialize_location == false);
    assert(rt.serialize_rotation == false);
    assert(rt.serialize_scale == false);
    assert(rt.serialize_velocity == false);
    assert(rt.quantize_location == false);
    assert(rt.location_scaled_x == 0 && rt.location_scaled_y == 0 &&
           rt.location_scaled_z == 0);
    // "Stock UE5 uses 24 for actor-spawn location (matches captured BitsNeeded=24 in
    // pkt#22)" — the value the comment on the field cites.
    assert(rt.location_max_bits == 24);

    // A missing root handle is nullptr, not a default-constructed value.
    assert(rt.get_root(0) == nullptr);
    assert(rt.get_root(0xFFFFFFFFu) == nullptr);
    assert(rt.get_component(0, 0) == nullptr);
    assert(rt.get_component(-1, 0) == nullptr);
    assert(rt.root_values.size() == 0);
    assert(rt.component_values.size() == 0);

    // ── Root properties: set → get round trip, and the value is not copied away ──
    rt.set_root(3, SchemaValue::make_bool(false));
    assert(rt.root_values.size() == 1);
    assert(rt.get_root(3) != nullptr);
    assert(rt.get_root(3)->type == PropType::Bool);
    assert(rt.get_root(3)->b == false);
    assert(rt.get_root(4) == nullptr);          // neighbouring handle stays absent
    assert(rt.get_root(2) == nullptr);

    // Writing the same handle again replaces, it does not append.
    rt.set_root(3, SchemaValue::make_bool(true));
    assert(rt.root_values.size() == 1);
    assert(rt.get_root(3)->b == true);

    rt.set_root(13, SchemaValue::make_u32(17747));
    rt.set_root(0, SchemaValue::make_u32(0));
    rt.set_root(0xFFFFFFFFu, SchemaValue::make_u64(0xFFFFFFFFFFFFFFFFull));
    assert(rt.root_values.size() == 4);
    assert(rt.get_root(0)->u == 0);
    assert(rt.get_root(0)->type == PropType::UInt32);
    assert(rt.get_root(13)->u == 17747);
    assert(rt.get_root(13)->type == PropType::UInt32);
    assert(rt.get_root(0xFFFFFFFFu)->u == 18446744073709551615ull);
    assert(rt.get_root(0xFFFFFFFFu)->type == PropType::UInt64);

    // The getters are const, so a const view sees the same values.
    const ActorRuntime& crt = rt;
    assert(crt.get_root(3) != nullptr);
    assert(crt.get_root(3)->type == PropType::Bool && crt.get_root(3)->b == true);
    assert(crt.get_root(13) != nullptr && crt.get_root(13)->u == 17747);
    assert(crt.get_root(999) == nullptr);
    assert(crt.root_values.size() == 4);

    // ── Component properties: key = (component_index << 32) | handle ──
    rt.set_component(2, 1, SchemaValue::make_fstring("Hatemost"));
    assert(rt.component_values.size() == 1);
    assert(rt.component_values.count(0x200000001ull) == 1);
    assert(rt.get_component(2, 1) != nullptr);
    assert(rt.get_component(2, 1)->type == PropType::FString);
    assert(rt.get_component(2, 1)->str == "Hatemost");
    // Same handle, different component: a different key, a different value.
    assert(rt.get_component(3, 1) == nullptr);
    assert(rt.get_component(1, 1) == nullptr);
    // Same component, different handle: also distinct.
    assert(rt.get_component(2, 2) == nullptr);
    assert(rt.get_component(2, 0) == nullptr);
    // Root and component spaces never alias each other.
    assert(rt.get_root(1) == nullptr);
    assert(rt.root_values.size() == 4);

    // Each stored key decomposes back to its (component_index, handle) parts, which
    // is the same number as the documented `component_index * (1<<32) + handle`.
    {
        const uint64_t key = 0x300000002ull;
        assert(key >> 32 == 3);
        assert((key & 0xFFFFFFFFull) == 2);
        assert(key == static_cast<uint64_t>(3) * (1ull << 32) + 2u);
    }

    // The 32-bit halves are used independently, including at their limits.
    rt.set_component(0, 0xFFFFFFFFu, SchemaValue::make_u8(255));
    assert(rt.component_values.size() == 2);
    assert(rt.get_component(0, 0xFFFFFFFFu) != nullptr);
    assert(rt.get_component(0, 0xFFFFFFFFu)->u == 255);
    assert(rt.get_component(0, 0xFFFFFFFFu)->type == PropType::UInt8);
    assert(rt.get_component(1, 0) == nullptr);
    assert(rt.get_component(0, 0xFFFFFFFEu) == nullptr);
    assert(rt.component_values.count(0xFFFFFFFFull) == 1);

    rt.set_component(1, 0, SchemaValue::make_u8(1));
    assert(rt.component_values.size() == 3);
    assert(rt.component_values.count(0x100000000ull) == 1);
    assert(rt.get_component(0, 0xFFFFFFFFu) != nullptr);   // still 0xFFFFFFFF
    assert(rt.get_component(0, 0xFFFFFFFFu)->u == 255);
    assert(rt.get_component(1, 0) != nullptr);
    assert(rt.get_component(1, 0)->u == 1);
    assert(rt.get_component(1, 0xFFFFFFFFu) == nullptr);
    // component_index 0 with an all-ones handle is a different key from
    // component_index 1 with a zero handle: the two halves are independent.
    assert(rt.get_component(0, 0) == nullptr);
    assert(rt.component_values.count(0ull) == 0);
    assert(rt.component_values.count(0x100000000ull) == 1);
    assert(rt.component_values.count(0xFFFFFFFFull) == 1);

    // Overwrite by (component, handle) replaces in place.
    rt.set_component(2, 1, SchemaValue::make_fstring("Hatemost2"));
    assert(rt.component_values.size() == 3);
    assert(rt.get_component(2, 1)->str == "Hatemost2");
    assert(rt.get_component(2, 1)->str.size() == 9);
    assert(rt.get_component(2, 1)->type == PropType::FString);

    // component_index is a signed int widened to 64 bits: -1 fills the high half and
    // is a distinct, findable key (0xFFFFFFFF00000000 | handle).
    rt.set_component(-1, 7, SchemaValue::make_u16(65535));
    assert(rt.component_values.size() == 4);
    assert(rt.component_values.count(0xFFFFFFFF00000007ull) == 1);
    assert(rt.get_component(-1, 7) != nullptr);
    assert(rt.get_component(-1, 7)->type == PropType::UInt16);
    assert(rt.get_component(-1, 7)->u == 65535);
    assert(rt.get_component(-1, 8) == nullptr);
    assert(rt.get_component(0, 7) == nullptr);
    // That key must NOT collide with component 0 / handle 0xFFFFFFFF (key 0xFFFFFFFF),
    // which still holds its own value — a << to >> flip would merge them.
    assert(rt.get_component(0, 0xFFFFFFFFu) != nullptr);
    assert(rt.get_component(0, 0xFFFFFFFFu)->u == 255);
    assert(rt.get_component(0, 0xFFFFFFFFu)->type == PropType::UInt8);

    // The widest key: high half all-ones AND handle all-ones.
    rt.set_component(-1, 0xFFFFFFFFu, SchemaValue::make_u32(4294967295u));
    assert(rt.component_values.size() == 5);
    assert(rt.component_values.count(0xFFFFFFFFFFFFFFFFull) == 1);
    assert(rt.get_component(-1, 0xFFFFFFFFu) != nullptr);
    assert(rt.get_component(-1, 0xFFFFFFFFu)->u == 4294967295u);
    assert(rt.get_component(-1, 0xFFFFFFFFu)->type == PropType::UInt32);
    assert(rt.get_component(0, 0xFFFFFFFFu)->u == 255);
    // The set/get pair agrees: whatever the module stored is what it finds.
    for (int ci = -2; ci <= 2; ++ci) {
        for (uint32_t h = 0; h < 3; ++h) {
            const uint64_t key = (static_cast<uint64_t>(ci) << 32) | h;
            const bool present = rt.component_values.count(key) == 1;
            assert(present == (rt.get_component(ci, h) != nullptr));
        }
    }

    // The two maps are independent: root lookups never find component values.
    assert(rt.get_root(1) == nullptr);
    assert(rt.get_root(0xFFFFFFFFu) != nullptr);
    assert(rt.get_root(0xFFFFFFFFu)->u == 18446744073709551615ull);
    assert(rt.get_root(0xFFFFFFFFu)->type == PropType::UInt64);
    assert(rt.root_values.size() == 4);
    assert(rt.component_values.size() == 5);

    // Writing a component does not disturb the root map, and vice versa.
    rt.set_root(0xFFFFFFFFu, SchemaValue::make_u64(42));
    assert(rt.root_values.size() == 4);
    assert(rt.get_root(0xFFFFFFFFu)->u == 42);
    assert(rt.get_component(-1, 0xFFFFFFFFu)->u == 4294967295u);
    rt.set_root(0xFFFFFFFFu, SchemaValue::make_u64(0xFFFFFFFFFFFFFFFFull));

    // A copy of the runtime carries the same values, and mutating the copy leaves the
    // original alone (SchemaValue is a value, not a shared reference).
    ActorRuntime copy = rt;
    assert(copy.get_root(13)->u == 17747);
    assert(copy.get_root(13)->type == PropType::UInt32);
    assert(copy.get_component(2, 1)->str == "Hatemost2");
    assert(copy.get_component(2, 1)->type == PropType::FString);
    assert(copy.component_values.size() == 5);
    assert(copy.root_values.size() == 4);
    copy.set_root(13, SchemaValue::make_u32(17748));
    assert(copy.get_root(13)->u == 17748);
    assert(rt.get_root(13)->u == 17747);
    assert(rt.get_root(13)->type == PropType::UInt32);
    // The copied value is a deep copy, not a shared reference to the same SchemaValue.
    copy.set_component(2, 1, SchemaValue::make_fstring("other"));
    assert(copy.get_component(2, 1)->str == "other");
    assert(rt.get_component(2, 1)->str == "Hatemost2");
    assert(rt.component_values.size() == 5);

    // Fields copied verbatim: the spawn/deserialisation state travels with the copy.
    ActorRuntime staged;
    staged.netguid = 0x1122334455667788ull;
    staged.type = ActorType::Pawn;
    staged.actor_netguid = 0x1122334455667788ull;
    staged.actor_server_id = 7;
    staged.actor_randomizer = 9;
    staged.archetype_netguid = 0xAABBCCDDEEFF0011ull;
    staged.archetype_server_id = 3;
    staged.archetype_randomizer = 4;
    staged.level_netguid = 0x00000000DEADBEEFull;
    staged.level_server_id = 5;
    staged.level_randomizer = 6;
    staged.spawn_location = FVector3{10.0f, -20.0f, 30.0f};
    staged.spawn_rotation = FRotator{45, 90, 135};
    staged.serialize_location = true;
    staged.serialize_rotation = true;
    staged.serialize_scale = true;
    staged.serialize_velocity = true;
    staged.quantize_location = true;
    staged.location_scaled_x = -1;
    staged.location_scaled_y = 0;
    staged.location_scaled_z = 1;
    staged.location_max_bits = 20;
    staged.set_root(1, SchemaValue::make_u8(7));
    staged.set_component(0, 0, SchemaValue::make_bytes({1, 2}));
    const ActorRuntime& mirror = staged;
    assert(mirror.netguid == 0x1122334455667788ull);
    assert(mirror.type == ActorType::Pawn);
    assert(mirror.actor_netguid == 0x1122334455667788ull);
    assert(mirror.actor_server_id == 7 && mirror.actor_randomizer == 9);
    assert(mirror.archetype_netguid == 0xAABBCCDDEEFF0011ull);
    assert(mirror.archetype_server_id == 3 && mirror.archetype_randomizer == 4);
    assert(mirror.level_netguid == 0x00000000DEADBEEFull);
    assert(mirror.level_server_id == 5 && mirror.level_randomizer == 6);
    assert(mirror.spawn_location.x == 10.0f && mirror.spawn_location.y == -20.0f &&
           mirror.spawn_location.z == 30.0f);
    assert(mirror.spawn_rotation.pitch == 45 && mirror.spawn_rotation.yaw == 90 &&
           mirror.spawn_rotation.roll == 135);
    assert(mirror.serialize_location == true);
    assert(mirror.serialize_rotation == true);
    assert(mirror.serialize_scale == true);
    assert(mirror.serialize_velocity == true);
    assert(mirror.quantize_location == true);
    assert(mirror.location_scaled_x == -1 && mirror.location_scaled_y == 0 &&
           mirror.location_scaled_z == 1);
    assert(mirror.location_max_bits == 20);
    assert(mirror.get_root(1) != nullptr && mirror.get_root(1)->u == 7);
    assert(mirror.get_component(0, 0) != nullptr);
    assert(mirror.get_component(0, 0)->type == PropType::ByteArray);
    assert(mirror.get_component(0, 0)->bytes.size() == 2);
    assert(mirror.root_values.size() == 1 && mirror.component_values.size() == 1);
    // ActorType::Pawn and ActorType::StaticWorld are different enumerators.
    assert(static_cast<int>(ActorType::Pawn) != static_cast<int>(ActorType::StaticWorld));
    assert(static_cast<int>(ActorType::PlayerController) < static_cast<int>(ActorType::Pawn));
    assert(static_cast<int>(ActorType::StaticWorld) < static_cast<int>(ActorType::GameState));
    // PropType ordering, traced from the enum in protocol/schema/actor_schema.h.
    assert(static_cast<int>(PropType::Bool) == 0);
    assert(static_cast<int>(PropType::UInt8) == 1);
    assert(static_cast<int>(PropType::UInt16) == 2);
    assert(static_cast<int>(PropType::UInt32) == 3);
    assert(static_cast<int>(PropType::UInt64) == 4);
    assert(static_cast<int>(PropType::Int8) == 5);
    assert(static_cast<int>(PropType::Int16) == 6);
    assert(static_cast<int>(PropType::Int32) == 7);
    assert(static_cast<int>(PropType::Int64) == 8);
    assert(static_cast<int>(PropType::Float) == 9);
    assert(static_cast<int>(PropType::Double) == 10);
    assert(static_cast<int>(PropType::FString) == 11);
    assert(static_cast<int>(PropType::FName) == 12);
    assert(static_cast<int>(PropType::FVector) == 13);
    assert(static_cast<int>(PropType::FRotator) == 14);
    assert(static_cast<int>(PropType::FQuat) == 15);
    assert(static_cast<int>(PropType::NetGUID) == 16);
    assert(static_cast<int>(PropType::ByteArray) == 17);
    assert(static_cast<int>(PropType::CustomDelta) == 18);

    std::cout << "schema_value: 13 factories over "
              << rt.root_values.size() << " root + " << rt.component_values.size()
              << " component values, location_max_bits=" << rt.location_max_bits
              << "\n";
    return 0;
}
