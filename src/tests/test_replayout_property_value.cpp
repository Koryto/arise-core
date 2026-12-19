// Tagged-union PropertyValue, type discriminant, convenience factories, and GUID wire format.
#include "protocol/emit/replayout/property_value.h"
#include "protocol/wire/ue5_primitives.h"
#include "protocol/emit/bunch_writer.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using aoc::protocol::emit::replayout::PropertyValue;
using aoc::protocol::emit::replayout::ValuePayload;
using aoc::protocol::emit::replayout::RawBits;
using aoc::protocol::emit::replayout::StructValue;
using aoc::protocol::emit::replayout::ArrayValue;
using aoc::protocol::emit::replayout::ObjectRef;
using aoc::protocol::emit::replayout::FPropertyType;
using aoc::protocol::emit::replayout::to_string;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::write_intrepid_guid;
using aoc::protocol::emit::read_intrepid_guid;
using aoc::protocol::emit::write_subobject_rep_layout_block;

int main() {
    // FPropertyType enum values match the underlying CoreUObject discriminant order.
    assert(static_cast<uint8_t>(FPropertyType::Unknown) == 0);
    assert(static_cast<uint8_t>(FPropertyType::Bool) == 1);
    assert(static_cast<uint8_t>(FPropertyType::Byte) == 2);
    assert(static_cast<uint8_t>(FPropertyType::Int) == 3);
    assert(static_cast<uint8_t>(FPropertyType::Int64) == 4);
    assert(static_cast<uint8_t>(FPropertyType::Float) == 5);
    assert(static_cast<uint8_t>(FPropertyType::Double) == 6);
    assert(static_cast<uint8_t>(FPropertyType::Name) == 7);
    assert(static_cast<uint8_t>(FPropertyType::String) == 8);
    assert(static_cast<uint8_t>(FPropertyType::Text) == 9);
    assert(static_cast<uint8_t>(FPropertyType::Object) == 10);
    assert(static_cast<uint8_t>(FPropertyType::SoftObject) == 11);
    assert(static_cast<uint8_t>(FPropertyType::Struct) == 12);
    assert(static_cast<uint8_t>(FPropertyType::Array) == 13);
    assert(static_cast<uint8_t>(FPropertyType::Map) == 14);
    assert(static_cast<uint8_t>(FPropertyType::Set) == 15);
    assert(static_cast<uint8_t>(FPropertyType::Enum) == 16);

    // to_string() covers all 17 enum branches and the invalid-type fallback.
    assert(to_string(FPropertyType::Unknown) == "Unknown");
    assert(to_string(FPropertyType::Bool) == "Bool");
    assert(to_string(FPropertyType::Byte) == "Byte");
    assert(to_string(FPropertyType::Int) == "Int");
    assert(to_string(FPropertyType::Int64) == "Int64");
    assert(to_string(FPropertyType::Float) == "Float");
    assert(to_string(FPropertyType::Double) == "Double");
    assert(to_string(FPropertyType::Name) == "Name");
    assert(to_string(FPropertyType::String) == "String");
    assert(to_string(FPropertyType::Text) == "Text");
    assert(to_string(FPropertyType::Object) == "Object");
    assert(to_string(FPropertyType::SoftObject) == "SoftObject");
    assert(to_string(FPropertyType::Struct) == "Struct");
    assert(to_string(FPropertyType::Array) == "Array");
    assert(to_string(FPropertyType::Map) == "Map");
    assert(to_string(FPropertyType::Set) == "Set");
    assert(to_string(FPropertyType::Enum) == "Enum");
    assert(to_string(static_cast<FPropertyType>(17)) == "Invalid");
    assert(to_string(static_cast<FPropertyType>(255)) == "Invalid");

    // FIntrepidNetworkGUID default state, valid/default predicate branches, and from_u64 factory.
    ObjectRef g_def;
    assert(g_def.ObjectId == 0);
    assert(g_def.ServerId == 0);
    assert(g_def.Randomizer == 0);
    assert(!g_def.is_valid());
    assert(g_def.is_default());

    ObjectRef g_z = ObjectRef::from_u64(0);
    assert(g_z.ObjectId == 0);
    assert(g_z.ServerId == 0);
    assert(g_z.Randomizer == 0);
    assert(!g_z.is_valid());
    assert(g_z.is_default());

    ObjectRef g_u = ObjectRef::from_u64(42);
    assert(g_u.ObjectId == 42);
    assert(g_u.ServerId == 0);
    assert(g_u.Randomizer == 0);
    assert(g_u.is_valid());
    assert(!g_u.is_default());

    ObjectRef g_max = ObjectRef::from_u64(UINT64_MAX);
    assert(g_max.ObjectId == UINT64_MAX);
    assert(g_max.ServerId == 0);
    assert(g_max.Randomizer == 0);
    assert(g_max.is_valid());
    assert(!g_max.is_default());

    ObjectRef g_srv;
    g_srv.ServerId = 1;
    assert(!g_srv.is_valid());
    assert(!g_srv.is_default());

    ObjectRef g_rnd;
    g_rnd.Randomizer = 1;
    assert(!g_rnd.is_valid());
    assert(!g_rnd.is_default());

    ObjectRef g_both;
    g_both.ServerId = 2;
    g_both.Randomizer = 3;
    assert(!g_both.is_valid());
    assert(!g_both.is_default());

    ObjectRef g_all;
    g_all.ObjectId = 10;
    g_all.ServerId = 20;
    g_all.Randomizer = 30;
    assert(g_all.is_valid());
    assert(!g_all.is_default());

    // write_intrepid_guid and read_intrepid_guid round-trip 128-bit wire layout with exact DWORD order.
    ObjectRef g_wire;
    g_wire.ObjectId = (static_cast<uint64_t>(0x12345678u) << 32) | 0x9ABCDEF0u;
    g_wire.ServerId = 0xAABBCCDDu;
    g_wire.Randomizer = 0xEEFF0011u;

    BunchWriter bw_guid;
    write_intrepid_guid(bw_guid, g_wire);
    assert(bw_guid.bit_pos() == 128);
    assert(bw_guid.byte_size() == 16);

    size_t at_guid = 0;
    const uint8_t* guid_data = bw_guid.data();
    const size_t guid_len = bw_guid.byte_size();

    uint32_t read_lo = static_cast<uint32_t>(ue5::read_bits(guid_data, guid_len, at_guid, 32));
    assert(read_lo == 0x9ABCDEF0u);
    uint32_t read_hi = static_cast<uint32_t>(ue5::read_bits(guid_data, guid_len, at_guid, 32));
    assert(read_hi == 0x12345678u);
    uint32_t read_srv = static_cast<uint32_t>(ue5::read_bits(guid_data, guid_len, at_guid, 32));
    assert(read_srv == 0xAABBCCDDu);
    uint32_t read_rnd = static_cast<uint32_t>(ue5::read_bits(guid_data, guid_len, at_guid, 32));
    assert(read_rnd == 0xEEFF0011u);
    assert(at_guid == 128);
    assert(at_guid == bw_guid.bit_pos());

    size_t at_guid_direct = 0;
    ObjectRef g_decoded = read_intrepid_guid(guid_data, guid_len, at_guid_direct);
    assert(at_guid_direct == 128);
    assert(g_decoded.ObjectId == g_wire.ObjectId);
    assert(g_decoded.ServerId == g_wire.ServerId);
    assert(g_decoded.Randomizer == g_wire.Randomizer);

    // write_subobject_rep_layout_block emits rep-layout subobject framing and property bitstream.
    BunchWriter prop_bw;
    prop_bw.write_bits(0x3B, 6);

    BunchWriter sub_block = write_subobject_rep_layout_block(g_wire, prop_bw);
    assert(sub_block.bit_pos() == 1 + 1 + 128 + 1 + 8 + 6);

    size_t sub_at = 0;
    const uint8_t* sub_data = sub_block.data();
    const size_t sub_len = sub_block.byte_size();

    assert(ue5::read_bits(sub_data, sub_len, sub_at, 1) == 1);
    assert(ue5::read_bits(sub_data, sub_len, sub_at, 1) == 0);
    ObjectRef sub_guid = read_intrepid_guid(sub_data, sub_len, sub_at);
    assert(sub_guid.ObjectId == g_wire.ObjectId);
    assert(sub_guid.ServerId == g_wire.ServerId);
    assert(sub_guid.Randomizer == g_wire.Randomizer);
    assert(sub_at == 130);
    assert(ue5::read_bits(sub_data, sub_len, sub_at, 1) == 1);
    assert(sub_at == 131);
    uint64_t sub_payload_bits = ue5::read_sip(sub_data, sub_len, sub_at);
    assert(sub_payload_bits == 6);
    assert(sub_at == 139);
    uint64_t sub_payload_data = ue5::read_bits(sub_data, sub_len, sub_at, 6);
    assert(sub_payload_data == 0x3B);
    assert(sub_at == sub_block.bit_pos());

    // RawBits structure defaults, initialization, copy and move semantics.
    RawBits rb0;
    assert(rb0.bytes.empty());
    assert(rb0.bit_len == 0);

    std::vector<uint8_t> rb_vec = {0xAA, 0x55, 0xF0};
    RawBits rb1{rb_vec, 20};
    assert(rb1.bytes.size() == 3);
    assert(rb1.bytes[0] == 0xAA);
    assert(rb1.bytes[1] == 0x55);
    assert(rb1.bytes[2] == 0xF0);
    assert(rb1.bit_len == 20);

    RawBits rb_copy = rb1;
    assert(rb_copy.bytes.size() == 3);
    assert(rb_copy.bytes[0] == 0xAA);
    assert(rb_copy.bit_len == 20);
    rb_copy.bytes[0] = 0x00;
    rb_copy.bit_len = 16;
    assert(rb1.bytes[0] == 0xAA);
    assert(rb1.bit_len == 20);

    RawBits rb_assign;
    rb_assign = rb1;
    assert(rb_assign.bytes.size() == 3);
    assert(rb_assign.bit_len == 20);
    rb_assign.bytes.clear();
    rb_assign.bit_len = 0;
    assert(rb1.bytes.size() == 3);
    assert(rb1.bit_len == 20);

    RawBits rb_move_src{std::vector<uint8_t>{0x12, 0x34}, 11};
    RawBits rb_moved(std::move(rb_move_src));
    assert(rb_moved.bytes.size() == 2);
    assert(rb_moved.bytes[0] == 0x12);
    assert(rb_moved.bytes[1] == 0x34);
    assert(rb_moved.bit_len == 11);

    RawBits rb_move_assign;
    rb_move_assign = std::move(rb_moved);
    assert(rb_move_assign.bytes.size() == 2);
    assert(rb_move_assign.bytes[0] == 0x12);
    assert(rb_move_assign.bytes[1] == 0x34);
    assert(rb_move_assign.bit_len == 11);

    // StructValue and ArrayValue default construction and member collection access.
    StructValue sv0;
    assert(sv0.fields.empty());

    ArrayValue av0;
    assert(av0.elements.empty());

    // PropertyValue default constructor initializes type Unknown and payload monostate.
    PropertyValue pv_def;
    assert(pv_def.type == FPropertyType::Unknown);
    assert(pv_def.payload.index() == 0);
    assert(std::holds_alternative<std::monostate>(pv_def.payload));

    // Parameterized constructor pins each of the 12 ValuePayload variant alternatives.
    PropertyValue pv_0(FPropertyType::Unknown, ValuePayload{std::monostate{}});
    assert(pv_0.type == FPropertyType::Unknown);
    assert(pv_0.payload.index() == 0);
    assert(std::holds_alternative<std::monostate>(pv_0.payload));

    PropertyValue pv_1(FPropertyType::Bool, ValuePayload{true});
    assert(pv_1.type == FPropertyType::Bool);
    assert(pv_1.payload.index() == 1);
    assert(std::holds_alternative<bool>(pv_1.payload));
    assert(std::get<bool>(pv_1.payload) == true);

    PropertyValue pv_2_byte(FPropertyType::Byte, ValuePayload{uint8_t(250)});
    assert(pv_2_byte.type == FPropertyType::Byte);
    assert(pv_2_byte.payload.index() == 2);
    assert(std::holds_alternative<uint8_t>(pv_2_byte.payload));
    assert(std::get<uint8_t>(pv_2_byte.payload) == 250);

    PropertyValue pv_2_enum(FPropertyType::Enum, ValuePayload{uint8_t(14)});
    assert(pv_2_enum.type == FPropertyType::Enum);
    assert(pv_2_enum.payload.index() == 2);
    assert(std::get<uint8_t>(pv_2_enum.payload) == 14);

    PropertyValue pv_3(FPropertyType::Int, ValuePayload{int32_t(-98765)});
    assert(pv_3.type == FPropertyType::Int);
    assert(pv_3.payload.index() == 3);
    assert(std::holds_alternative<int32_t>(pv_3.payload));
    assert(std::get<int32_t>(pv_3.payload) == -98765);

    PropertyValue pv_4(FPropertyType::Int64, ValuePayload{int64_t(-9876543210123LL)});
    assert(pv_4.type == FPropertyType::Int64);
    assert(pv_4.payload.index() == 4);
    assert(std::holds_alternative<int64_t>(pv_4.payload));
    assert(std::get<int64_t>(pv_4.payload) == -9876543210123LL);

    PropertyValue pv_5(FPropertyType::Float, ValuePayload{1.25f});
    assert(pv_5.type == FPropertyType::Float);
    assert(pv_5.payload.index() == 5);
    assert(std::holds_alternative<float>(pv_5.payload));
    assert(std::get<float>(pv_5.payload) == 1.25f);

    PropertyValue pv_6(FPropertyType::Double, ValuePayload{-3.141592653589793});
    assert(pv_6.type == FPropertyType::Double);
    assert(pv_6.payload.index() == 6);
    assert(std::holds_alternative<double>(pv_6.payload));
    assert(std::get<double>(pv_6.payload) == -3.141592653589793);

    PropertyValue pv_7(FPropertyType::String, ValuePayload{std::string("IntrepidPayload")});
    assert(pv_7.type == FPropertyType::String);
    assert(pv_7.payload.index() == 7);
    assert(std::holds_alternative<std::string>(pv_7.payload));
    assert(std::get<std::string>(pv_7.payload) == "IntrepidPayload");

    PropertyValue pv_8(FPropertyType::Object, ValuePayload{ObjectRef{555, 666, 777}});
    assert(pv_8.type == FPropertyType::Object);
    assert(pv_8.payload.index() == 8);
    assert(std::holds_alternative<ObjectRef>(pv_8.payload));
    assert(std::get<ObjectRef>(pv_8.payload).ObjectId == 555);
    assert(std::get<ObjectRef>(pv_8.payload).ServerId == 666);
    assert(std::get<ObjectRef>(pv_8.payload).Randomizer == 777);

    PropertyValue pv_9(FPropertyType::Struct, ValuePayload{StructValue{}});
    assert(pv_9.type == FPropertyType::Struct);
    assert(pv_9.payload.index() == 9);
    assert(std::holds_alternative<StructValue>(pv_9.payload));
    assert(std::get<StructValue>(pv_9.payload).fields.empty());

    PropertyValue pv_10(FPropertyType::Array, ValuePayload{ArrayValue{}});
    assert(pv_10.type == FPropertyType::Array);
    assert(pv_10.payload.index() == 10);
    assert(std::holds_alternative<ArrayValue>(pv_10.payload));
    assert(std::get<ArrayValue>(pv_10.payload).elements.empty());

    PropertyValue pv_11(FPropertyType::Unknown, ValuePayload{RawBits{std::vector<uint8_t>{0x33, 0x44}, 12}});
    assert(pv_11.type == FPropertyType::Unknown);
    assert(pv_11.payload.index() == 11);
    assert(std::holds_alternative<RawBits>(pv_11.payload));
    assert(std::get<RawBits>(pv_11.payload).bytes.size() == 2);
    assert(std::get<RawBits>(pv_11.payload).bytes[0] == 0x33);
    assert(std::get<RawBits>(pv_11.payload).bytes[1] == 0x44);
    assert(std::get<RawBits>(pv_11.payload).bit_len == 12);

    // Convenience factory make_bool sets Bool type and exact boolean payload.
    auto f_bool_t = PropertyValue::make_bool(true);
    assert(f_bool_t.type == FPropertyType::Bool);
    assert(f_bool_t.payload.index() == 1);
    assert(std::get<bool>(f_bool_t.payload) == true);

    auto f_bool_f = PropertyValue::make_bool(false);
    assert(f_bool_f.type == FPropertyType::Bool);
    assert(f_bool_f.payload.index() == 1);
    assert(std::get<bool>(f_bool_f.payload) == false);

    // Convenience factory make_int covers zero, positive, negative, and INT32 extremes.
    auto f_int_0 = PropertyValue::make_int(0);
    assert(f_int_0.type == FPropertyType::Int);
    assert(f_int_0.payload.index() == 3);
    assert(std::get<int32_t>(f_int_0.payload) == 0);

    auto f_int_1 = PropertyValue::make_int(1);
    assert(std::get<int32_t>(f_int_1.payload) == 1);

    auto f_int_neg1 = PropertyValue::make_int(-1);
    assert(std::get<int32_t>(f_int_neg1.payload) == -1);

    auto f_int_max = PropertyValue::make_int(2147483647);
    assert(std::get<int32_t>(f_int_max.payload) == 2147483647);

    auto f_int_min = PropertyValue::make_int(-2147483647 - 1);
    assert(std::get<int32_t>(f_int_min.payload) == -2147483647 - 1);

    // Convenience factory make_string preserves empty, single-character, and multi-word strings.
    auto f_str_empty = PropertyValue::make_string("");
    assert(f_str_empty.type == FPropertyType::String);
    assert(f_str_empty.payload.index() == 7);
    assert(std::get<std::string>(f_str_empty.payload).empty());

    auto f_str_char = PropertyValue::make_string("Z");
    assert(f_str_char.type == FPropertyType::String);
    assert(std::get<std::string>(f_str_char.payload) == "Z");

    auto f_str_text = PropertyValue::make_string("AOC Replayout Pipeline");
    assert(f_str_text.type == FPropertyType::String);
    assert(std::get<std::string>(f_str_text.payload) == "AOC Replayout Pipeline");
    assert(std::get<std::string>(f_str_text.payload).size() == 22);

    // Convenience factory make_object wraps FIntrepidNetworkGUID with Object type.
    auto f_obj_def = PropertyValue::make_object(ObjectRef{});
    assert(f_obj_def.type == FPropertyType::Object);
    assert(f_obj_def.payload.index() == 8);
    assert(std::get<ObjectRef>(f_obj_def.payload).is_default());

    auto f_obj_val = PropertyValue::make_object(ObjectRef{123456789ULL, 12, 34});
    assert(f_obj_val.type == FPropertyType::Object);
    assert(f_obj_val.payload.index() == 8);
    assert(std::get<ObjectRef>(f_obj_val.payload).ObjectId == 123456789ULL);
    assert(std::get<ObjectRef>(f_obj_val.payload).ServerId == 12);
    assert(std::get<ObjectRef>(f_obj_val.payload).Randomizer == 34);
    assert(std::get<ObjectRef>(f_obj_val.payload).is_valid());

    // Convenience factory make_struct wraps StructValue with Struct type.
    StructValue sv_f;
    sv_f.fields.push_back(PropertyValue::make_int(77));
    auto f_struct = PropertyValue::make_struct(std::move(sv_f));
    assert(f_struct.type == FPropertyType::Struct);
    assert(f_struct.payload.index() == 9);
    assert(std::get<StructValue>(f_struct.payload).fields.size() == 1);
    assert(std::get<int32_t>(std::get<StructValue>(f_struct.payload).fields[0].payload) == 77);

    // Convenience factory make_array wraps ArrayValue with Array type.
    ArrayValue av_e;
    av_e.elements.push_back(PropertyValue::make_string("first"));
    av_e.elements.push_back(PropertyValue::make_string("second"));
    auto f_array = PropertyValue::make_array(std::move(av_e));
    assert(f_array.type == FPropertyType::Array);
    assert(f_array.payload.index() == 10);
    assert(std::get<ArrayValue>(f_array.payload).elements.size() == 2);
    assert(std::get<std::string>(std::get<ArrayValue>(f_array.payload).elements[0].payload) == "first");
    assert(std::get<std::string>(std::get<ArrayValue>(f_array.payload).elements[1].payload) == "second");

    // Convenience factory make_raw assigns Unknown type and preserves exact bit count.
    auto f_raw_empty = PropertyValue::make_raw(std::vector<uint8_t>{}, 0);
    assert(f_raw_empty.type == FPropertyType::Unknown);
    assert(f_raw_empty.payload.index() == 11);
    assert(std::get<RawBits>(f_raw_empty.payload).bytes.empty());
    assert(std::get<RawBits>(f_raw_empty.payload).bit_len == 0);

    std::vector<uint8_t> raw_payload_bytes = {0x0F, 0xF0, 0x55};
    auto f_raw_val = PropertyValue::make_raw(raw_payload_bytes, 19);
    assert(f_raw_val.type == FPropertyType::Unknown);
    assert(f_raw_val.payload.index() == 11);
    assert(std::get<RawBits>(f_raw_val.payload).bytes.size() == 3);
    assert(std::get<RawBits>(f_raw_val.payload).bytes[0] == 0x0F);
    assert(std::get<RawBits>(f_raw_val.payload).bytes[1] == 0xF0);
    assert(std::get<RawBits>(f_raw_val.payload).bytes[2] == 0x55);
    assert(std::get<RawBits>(f_raw_val.payload).bit_len == 19);

    // Variant std::get_if and std::get refusal throw path for mismatched payload access.
    PropertyValue pv_probe = PropertyValue::make_int(1234);
    assert(std::get_if<int32_t>(&pv_probe.payload) != nullptr);
    assert(*std::get_if<int32_t>(&pv_probe.payload) == 1234);
    assert(std::get_if<bool>(&pv_probe.payload) == nullptr);
    assert(std::get_if<double>(&pv_probe.payload) == nullptr);
    assert(std::get_if<std::string>(&pv_probe.payload) == nullptr);

    bool caught_bad_double = false;
    try {
        [[maybe_unused]] double d = std::get<double>(pv_probe.payload);
    } catch (const std::bad_variant_access&) {
        caught_bad_double = true;
    }
    assert(caught_bad_double);

    bool caught_bad_str = false;
    try {
        [[maybe_unused]] const auto& s = std::get<std::string>(pv_probe.payload);
    } catch (const std::bad_variant_access&) {
        caught_bad_str = true;
    }
    assert(caught_bad_str);

    bool caught_valid_int = false;
    try {
        [[maybe_unused]] int32_t i = std::get<int32_t>(pv_probe.payload);
    } catch (const std::bad_variant_access&) {
        caught_valid_int = true;
    }
    assert(!caught_valid_int);

    // Nested StructValue construction supports hierarchical nesting two levels deep.
    StructValue level2_struct;
    level2_struct.fields.push_back(PropertyValue::make_int(404));
    level2_struct.fields.push_back(PropertyValue(FPropertyType::Float, 0.75f));

    StructValue level1_struct;
    level1_struct.fields.push_back(PropertyValue::make_struct(std::move(level2_struct)));
    level1_struct.fields.push_back(PropertyValue::make_string("level1_item"));

    PropertyValue nested_struct_val = PropertyValue::make_struct(std::move(level1_struct));
    assert(nested_struct_val.type == FPropertyType::Struct);
    const auto& outer_s = std::get<StructValue>(nested_struct_val.payload);
    assert(outer_s.fields.size() == 2);
    assert(outer_s.fields[0].type == FPropertyType::Struct);
    assert(outer_s.fields[1].type == FPropertyType::String);
    assert(std::get<std::string>(outer_s.fields[1].payload) == "level1_item");

    const auto& inner_s = std::get<StructValue>(outer_s.fields[0].payload);
    assert(inner_s.fields.size() == 2);
    assert(inner_s.fields[0].type == FPropertyType::Int);
    assert(std::get<int32_t>(inner_s.fields[0].payload) == 404);
    assert(inner_s.fields[1].type == FPropertyType::Float);
    assert(std::get<float>(inner_s.fields[1].payload) == 0.75f);

    // Nested ArrayValue construction supports array-of-arrays nesting two levels deep.
    ArrayValue level2_arr0;
    level2_arr0.elements.push_back(PropertyValue(FPropertyType::Int64, int64_t(1001LL)));
    level2_arr0.elements.push_back(PropertyValue(FPropertyType::Int64, int64_t(1002LL)));

    ArrayValue level2_arr1;
    level2_arr1.elements.push_back(PropertyValue(FPropertyType::Int64, int64_t(2001LL)));

    ArrayValue level1_arr;
    level1_arr.elements.push_back(PropertyValue::make_array(std::move(level2_arr0)));
    level1_arr.elements.push_back(PropertyValue::make_array(std::move(level2_arr1)));

    PropertyValue nested_arr_val = PropertyValue::make_array(std::move(level1_arr));
    assert(nested_arr_val.type == FPropertyType::Array);
    const auto& outer_a = std::get<ArrayValue>(nested_arr_val.payload);
    assert(outer_a.elements.size() == 2);
    assert(outer_a.elements[0].type == FPropertyType::Array);
    assert(outer_a.elements[1].type == FPropertyType::Array);

    const auto& inner_a0 = std::get<ArrayValue>(outer_a.elements[0].payload);
    assert(inner_a0.elements.size() == 2);
    assert(std::get<int64_t>(inner_a0.elements[0].payload) == 1001LL);
    assert(std::get<int64_t>(inner_a0.elements[1].payload) == 1002LL);

    const auto& inner_a1 = std::get<ArrayValue>(outer_a.elements[1].payload);
    assert(inner_a1.elements.size() == 1);
    assert(std::get<int64_t>(inner_a1.elements[0].payload) == 2001LL);

    // Deep copy independence: modifying a copied nested struct leaves the source unmodified.
    PropertyValue nested_copy = nested_struct_val;
    assert(nested_copy.type == FPropertyType::Struct);

    auto& copy_outer = std::get<StructValue>(nested_copy.payload);
    auto& copy_inner = std::get<StructValue>(copy_outer.fields[0].payload);
    std::get<int32_t>(copy_inner.fields[0].payload) = 9999;
    std::get<std::string>(copy_outer.fields[1].payload) = "mutated_copy_item";

    assert(std::get<int32_t>(copy_inner.fields[0].payload) == 9999);
    assert(std::get<std::string>(copy_outer.fields[1].payload) == "mutated_copy_item");

    const auto& source_outer = std::get<StructValue>(nested_struct_val.payload);
    const auto& source_inner = std::get<StructValue>(source_outer.fields[0].payload);
    assert(std::get<int32_t>(source_inner.fields[0].payload) == 404);
    assert(std::get<std::string>(source_outer.fields[1].payload) == "level1_item");

    // Deep copy independence: modifying a copied nested array leaves the source unmodified.
    PropertyValue nested_arr_copy = nested_arr_val;
    assert(nested_arr_copy.type == FPropertyType::Array);

    auto& copy_outer_a = std::get<ArrayValue>(nested_arr_copy.payload);
    auto& copy_inner_a = std::get<ArrayValue>(copy_outer_a.elements[0].payload);
    copy_inner_a.elements.push_back(PropertyValue(FPropertyType::Int64, int64_t(1003LL)));
    assert(copy_inner_a.elements.size() == 3);

    const auto& src_outer_a = std::get<ArrayValue>(nested_arr_val.payload);
    const auto& src_inner_a = std::get<ArrayValue>(src_outer_a.elements[0].payload);
    assert(src_inner_a.elements.size() == 2);

    // Move constructor and move assignment transfer nested payload and preserve values.
    PropertyValue moved_target(std::move(nested_copy));
    assert(moved_target.type == FPropertyType::Struct);
    const auto& moved_outer = std::get<StructValue>(moved_target.payload);
    assert(moved_outer.fields.size() == 2);
    const auto& moved_inner = std::get<StructValue>(moved_outer.fields[0].payload);
    assert(std::get<int32_t>(moved_inner.fields[0].payload) == 9999);
    assert(std::get<std::string>(moved_outer.fields[1].payload) == "mutated_copy_item");

    PropertyValue move_assigned_target;
    move_assigned_target = std::move(moved_target);
    assert(move_assigned_target.type == FPropertyType::Struct);
    const auto& ma_outer = std::get<StructValue>(move_assigned_target.payload);
    assert(ma_outer.fields.size() == 2);
    const auto& ma_inner = std::get<StructValue>(ma_outer.fields[0].payload);
    assert(std::get<int32_t>(ma_inner.fields[0].payload) == 9999);

    // Driving a PropertyValue through a multi-step sequence verifies state transitions.
    PropertyValue seq;
    assert(seq.type == FPropertyType::Unknown);
    assert(seq.payload.index() == 0);

    seq = PropertyValue::make_bool(true);
    assert(seq.type == FPropertyType::Bool);
    assert(seq.payload.index() == 1);
    assert(std::get<bool>(seq.payload) == true);

    seq = PropertyValue::make_int(-12345);
    assert(seq.type == FPropertyType::Int);
    assert(seq.payload.index() == 3);
    assert(std::get<int32_t>(seq.payload) == -12345);

    seq = PropertyValue::make_string("active_session");
    assert(seq.type == FPropertyType::String);
    assert(seq.payload.index() == 7);
    assert(std::get<std::string>(seq.payload) == "active_session");

    seq = PropertyValue::make_raw(std::vector<uint8_t>{0xCA, 0xFE}, 15);
    assert(seq.type == FPropertyType::Unknown);
    assert(seq.payload.index() == 11);
    assert(std::get<RawBits>(seq.payload).bit_len == 15);
    assert(std::get<RawBits>(seq.payload).bytes.size() == 2);

    StructValue evolving_sv;
    seq = PropertyValue::make_struct(std::move(evolving_sv));
    assert(seq.type == FPropertyType::Struct);
    assert(std::get<StructValue>(seq.payload).fields.empty());

    std::get<StructValue>(seq.payload).fields.push_back(PropertyValue::make_int(101));
    assert(std::get<StructValue>(seq.payload).fields.size() == 1);
    assert(std::get<int32_t>(std::get<StructValue>(seq.payload).fields[0].payload) == 101);

    std::get<StructValue>(seq.payload).fields.push_back(PropertyValue::make_bool(false));
    assert(std::get<StructValue>(seq.payload).fields.size() == 2);
    assert(std::get<bool>(std::get<StructValue>(seq.payload).fields[1].payload) == false);

    std::get<StructValue>(seq.payload).fields.clear();
    assert(std::get<StructValue>(seq.payload).fields.empty());

    std::cout << "replayout property value tests passed\n";
    return 0;
}
