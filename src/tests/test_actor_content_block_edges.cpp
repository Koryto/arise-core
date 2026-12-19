// Edge cases, limits, and wire invariants of actor_content_block and write_field_record.
#include "protocol/emit/actor_content_block.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <vector>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::FieldRecord;
using aoc::protocol::emit::actor_content_block;
using aoc::protocol::emit::write_field_record;

int main() {
    // Group 1: FieldRecord default member initialization
    FieldRecord default_rec;
    assert(default_rec.index == 0);
    assert(default_rec.payload == nullptr);
    assert(default_rec.max == 0);

    // Group 2: actor_content_block with zero records emits framing header [0][1][SIP 0] (10 bits)
    const auto empty_block = actor_content_block(std::vector<FieldRecord>{});
    assert(empty_block.bit_pos() == 10);
    const auto* empty_data = empty_block.data();
    const size_t empty_len = empty_block.byte_size();
    size_t empty_at = 0;
    assert(ue5::read_bits(empty_data, empty_len, empty_at, 1) == 0);
    assert(ue5::read_bits(empty_data, empty_len, empty_at, 1) == 1);
    assert(ue5::read_sip(empty_data, empty_len, empty_at) == 0);
    assert(empty_at == empty_block.bit_pos());

    // Group 3: write_field_record with max <= 1 early-returns in SerializeInt, emitting 0 index bits
    BunchWriter empty_payload;

    BunchWriter out_max0;
    const FieldRecord rec_max0{0, &empty_payload, 0};
    write_field_record(out_max0, rec_max0);
    assert(out_max0.bit_pos() == 8);
    size_t at_max0 = 0;
    assert(ue5::read_serialize_int(out_max0.data(), out_max0.byte_size(), at_max0, 0) == 0);
    assert(at_max0 == 0);
    assert(ue5::read_sip(out_max0.data(), out_max0.byte_size(), at_max0) == 0);
    assert(at_max0 == 8);
    assert(at_max0 == out_max0.bit_pos());

    BunchWriter out_max1;
    const FieldRecord rec_max1{0, &empty_payload, 1};
    write_field_record(out_max1, rec_max1);
    assert(out_max1.bit_pos() == 8);
    size_t at_max1 = 0;
    assert(ue5::read_serialize_int(out_max1.data(), out_max1.byte_size(), at_max1, 1) == 0);
    assert(at_max1 == 0);
    assert(ue5::read_sip(out_max1.data(), out_max1.byte_size(), at_max1) == 0);
    assert(at_max1 == 8);
    assert(at_max1 == out_max1.bit_pos());

    // Group 4: max = 2 emits exactly 1 bit for index at lower bound (0) and upper bound (1)
    BunchWriter payload_bit1;
    payload_bit1.write_bit(1);

    BunchWriter out_max2_0;
    const FieldRecord rec_max2_0{0, &payload_bit1, 2};
    write_field_record(out_max2_0, rec_max2_0);
    assert(out_max2_0.bit_pos() == 10);
    size_t at_max2_0 = 0;
    assert(ue5::read_serialize_int(out_max2_0.data(), out_max2_0.byte_size(), at_max2_0, 2) == 0);
    assert(at_max2_0 == 1);
    assert(ue5::read_sip(out_max2_0.data(), out_max2_0.byte_size(), at_max2_0) == 1);
    assert(at_max2_0 == 9);
    assert(ue5::read_bits(out_max2_0.data(), out_max2_0.byte_size(), at_max2_0, 1) == 1);
    assert(at_max2_0 == 10);
    assert(at_max2_0 == out_max2_0.bit_pos());

    BunchWriter payload_bit0;
    payload_bit0.write_bit(0);

    BunchWriter out_max2_1;
    const FieldRecord rec_max2_1{1, &payload_bit0, 2};
    write_field_record(out_max2_1, rec_max2_1);
    assert(out_max2_1.bit_pos() == 10);
    size_t at_max2_1 = 0;
    assert(ue5::read_serialize_int(out_max2_1.data(), out_max2_1.byte_size(), at_max2_1, 2) == 1);
    assert(at_max2_1 == 1);
    assert(ue5::read_sip(out_max2_1.data(), out_max2_1.byte_size(), at_max2_1) == 1);
    assert(at_max2_1 == 9);
    assert(ue5::read_bits(out_max2_1.data(), out_max2_1.byte_size(), at_max2_1, 1) == 0);
    assert(at_max2_1 == 10);
    assert(at_max2_1 == out_max2_1.bit_pos());

    // Group 5: non-power-of-2 bound max = 3 terminates early for index 1 (1 bit) vs index 0 and 2 (2 bits)
    BunchWriter out_m3_0;
    const FieldRecord rec_m3_0{0, &empty_payload, 3};
    write_field_record(out_m3_0, rec_m3_0);
    assert(out_m3_0.bit_pos() == 10);
    size_t at_m3_0 = 0;
    assert(ue5::read_serialize_int(out_m3_0.data(), out_m3_0.byte_size(), at_m3_0, 3) == 0);
    assert(at_m3_0 == 2);
    assert(ue5::read_sip(out_m3_0.data(), out_m3_0.byte_size(), at_m3_0) == 0);
    assert(at_m3_0 == 10);
    assert(at_m3_0 == out_m3_0.bit_pos());

    BunchWriter out_m3_1;
    const FieldRecord rec_m3_1{1, &empty_payload, 3};
    write_field_record(out_m3_1, rec_m3_1);
    assert(out_m3_1.bit_pos() == 9);
    size_t at_m3_1 = 0;
    assert(ue5::read_serialize_int(out_m3_1.data(), out_m3_1.byte_size(), at_m3_1, 3) == 1);
    assert(at_m3_1 == 1);
    assert(ue5::read_sip(out_m3_1.data(), out_m3_1.byte_size(), at_m3_1) == 0);
    assert(at_m3_1 == 9);
    assert(at_m3_1 == out_m3_1.bit_pos());

    BunchWriter out_m3_2;
    const FieldRecord rec_m3_2{2, &empty_payload, 3};
    write_field_record(out_m3_2, rec_m3_2);
    assert(out_m3_2.bit_pos() == 10);
    size_t at_m3_2 = 0;
    assert(ue5::read_serialize_int(out_m3_2.data(), out_m3_2.byte_size(), at_m3_2, 3) == 2);
    assert(at_m3_2 == 2);
    assert(ue5::read_sip(out_m3_2.data(), out_m3_2.byte_size(), at_m3_2) == 0);
    assert(at_m3_2 == 10);
    assert(at_m3_2 == out_m3_2.bit_pos());

    // Group 6: kControllerFieldMax = 1032 bound at lower limit 0 and upper limit 1031
    constexpr uint32_t kControllerFieldMax = 1032;

    BunchWriter out_ctrl_min;
    const FieldRecord rec_ctrl_min{0, &empty_payload, kControllerFieldMax};
    write_field_record(out_ctrl_min, rec_ctrl_min);
    assert(out_ctrl_min.bit_pos() == 19);
    size_t at_ctrl_min = 0;
    assert(ue5::read_serialize_int(out_ctrl_min.data(), out_ctrl_min.byte_size(), at_ctrl_min, kControllerFieldMax) == 0);
    assert(at_ctrl_min == 11);
    assert(ue5::read_sip(out_ctrl_min.data(), out_ctrl_min.byte_size(), at_ctrl_min) == 0);
    assert(at_ctrl_min == 19);
    assert(at_ctrl_min == out_ctrl_min.bit_pos());

    BunchWriter out_ctrl_max;
    const FieldRecord rec_ctrl_max{kControllerFieldMax - 1, &empty_payload, kControllerFieldMax};
    write_field_record(out_ctrl_max, rec_ctrl_max);
    assert(out_ctrl_max.bit_pos() == 19);
    size_t at_ctrl_max = 0;
    assert(ue5::read_serialize_int(out_ctrl_max.data(), out_ctrl_max.byte_size(), at_ctrl_max, kControllerFieldMax) == kControllerFieldMax - 1);
    assert(at_ctrl_max == 11);
    assert(ue5::read_sip(out_ctrl_max.data(), out_ctrl_max.byte_size(), at_ctrl_max) == 0);
    assert(at_ctrl_max == 19);
    assert(at_ctrl_max == out_ctrl_max.bit_pos());

    // Group 7: single-byte (127 bits) to two-byte (128 bits) SIP payload length transition
    BunchWriter payload_127;
    payload_127.write_uint64(0x0123456789abcdefULL);
    payload_127.write_bits(0x5555555555555555ULL, 63);
    assert(payload_127.bit_pos() == 127);

    BunchWriter out_sip127;
    const FieldRecord rec_sip127{0, &payload_127, 0};
    write_field_record(out_sip127, rec_sip127);
    assert(out_sip127.bit_pos() == 8 + 127);
    size_t at_sip127 = 0;
    assert(ue5::read_serialize_int(out_sip127.data(), out_sip127.byte_size(), at_sip127, 0) == 0);
    assert(at_sip127 == 0);
    assert(ue5::read_sip(out_sip127.data(), out_sip127.byte_size(), at_sip127) == 127);
    assert(at_sip127 == 8);
    assert(ue5::read_bits(out_sip127.data(), out_sip127.byte_size(), at_sip127, 64) == 0x0123456789abcdefULL);
    assert(at_sip127 == 72);
    assert(ue5::read_bits(out_sip127.data(), out_sip127.byte_size(), at_sip127, 63) == 0x5555555555555555ULL);
    assert(at_sip127 == 135);
    assert(at_sip127 == out_sip127.bit_pos());

    BunchWriter payload_128;
    payload_128.write_uint64(0x0123456789abcdefULL);
    payload_128.write_uint64(0xfedcba9876543210ULL);
    assert(payload_128.bit_pos() == 128);

    BunchWriter out_sip128;
    const FieldRecord rec_sip128{0, &payload_128, 0};
    write_field_record(out_sip128, rec_sip128);
    assert(out_sip128.bit_pos() == 16 + 128);
    size_t at_sip128 = 0;
    assert(ue5::read_serialize_int(out_sip128.data(), out_sip128.byte_size(), at_sip128, 0) == 0);
    assert(at_sip128 == 0);
    assert(ue5::read_sip(out_sip128.data(), out_sip128.byte_size(), at_sip128) == 128);
    assert(at_sip128 == 16);
    assert(ue5::read_bits(out_sip128.data(), out_sip128.byte_size(), at_sip128, 64) == 0x0123456789abcdefULL);
    assert(at_sip128 == 80);
    assert(ue5::read_bits(out_sip128.data(), out_sip128.byte_size(), at_sip128, 64) == 0xfedcba9876543210ULL);
    assert(at_sip128 == 144);
    assert(at_sip128 == out_sip128.bit_pos());

    // Group 8: actor_content_block outer SIP transition from 1 byte (127 field bits) to 2 bytes (128 field bits)
    BunchWriter payload_118;
    payload_118.write_uint64(0x1122334455667788ULL);
    payload_118.write_bits(0x3344556677ULL, 54);
    assert(payload_118.bit_pos() == 118);

    const FieldRecord rec_outer_127{0, &payload_118, 2};
    const auto block_outer_127 = actor_content_block(std::vector<FieldRecord>{rec_outer_127});
    assert(block_outer_127.bit_pos() == 137);
    size_t at_bo127 = 0;
    assert(ue5::read_bits(block_outer_127.data(), block_outer_127.byte_size(), at_bo127, 1) == 0);
    assert(ue5::read_bits(block_outer_127.data(), block_outer_127.byte_size(), at_bo127, 1) == 1);
    assert(ue5::read_sip(block_outer_127.data(), block_outer_127.byte_size(), at_bo127) == 127);
    assert(at_bo127 == 10);
    assert(ue5::read_serialize_int(block_outer_127.data(), block_outer_127.byte_size(), at_bo127, 2) == 0);
    assert(at_bo127 == 11);
    assert(ue5::read_sip(block_outer_127.data(), block_outer_127.byte_size(), at_bo127) == 118);
    assert(at_bo127 == 19);
    assert(ue5::read_bits(block_outer_127.data(), block_outer_127.byte_size(), at_bo127, 64) == 0x1122334455667788ULL);
    assert(at_bo127 == 83);
    assert(ue5::read_bits(block_outer_127.data(), block_outer_127.byte_size(), at_bo127, 54) == 0x3344556677ULL);
    assert(at_bo127 == 137);
    assert(at_bo127 == block_outer_127.bit_pos());

    BunchWriter payload_119;
    payload_119.write_uint64(0x1122334455667788ULL);
    payload_119.write_bits(0x7766554433ULL, 55);
    assert(payload_119.bit_pos() == 119);

    const FieldRecord rec_outer_128{0, &payload_119, 2};
    const auto block_outer_128 = actor_content_block(std::vector<FieldRecord>{rec_outer_128});
    assert(block_outer_128.bit_pos() == 146);
    size_t at_bo128 = 0;
    assert(ue5::read_bits(block_outer_128.data(), block_outer_128.byte_size(), at_bo128, 1) == 0);
    assert(ue5::read_bits(block_outer_128.data(), block_outer_128.byte_size(), at_bo128, 1) == 1);
    assert(ue5::read_sip(block_outer_128.data(), block_outer_128.byte_size(), at_bo128) == 128);
    assert(at_bo128 == 18);
    assert(ue5::read_serialize_int(block_outer_128.data(), block_outer_128.byte_size(), at_bo128, 2) == 0);
    assert(at_bo128 == 19);
    assert(ue5::read_sip(block_outer_128.data(), block_outer_128.byte_size(), at_bo128) == 119);
    assert(at_bo128 == 27);
    assert(ue5::read_bits(block_outer_128.data(), block_outer_128.byte_size(), at_bo128, 64) == 0x1122334455667788ULL);
    assert(at_bo128 == 91);
    assert(ue5::read_bits(block_outer_128.data(), block_outer_128.byte_size(), at_bo128, 55) == 0x7766554433ULL);
    assert(at_bo128 == 146);
    assert(at_bo128 == block_outer_128.bit_pos());

    // Group 9: sequential state accumulation through repeated write_field_record calls
    BunchWriter chained;
    assert(chained.bit_pos() == 0);

    BunchWriter p_ch1;
    p_ch1.write_bits(0x1a5, 13);
    const FieldRecord rec_ch1{5, &p_ch1, 16};
    write_field_record(chained, rec_ch1);
    assert(chained.bit_pos() == 25);

    BunchWriter p_ch2;
    const FieldRecord rec_ch2{0, &p_ch2, 16};
    write_field_record(chained, rec_ch2);
    assert(chained.bit_pos() == 37);

    BunchWriter p_ch3;
    p_ch3.write_bits(0x4b, 7);
    const FieldRecord rec_ch3{15, &p_ch3, 16};
    write_field_record(chained, rec_ch3);
    assert(chained.bit_pos() == 56);

    size_t at_ch = 0;
    assert(ue5::read_serialize_int(chained.data(), chained.byte_size(), at_ch, 16) == 5);
    assert(at_ch == 4);
    assert(ue5::read_sip(chained.data(), chained.byte_size(), at_ch) == 13);
    assert(at_ch == 12);
    assert(ue5::read_bits(chained.data(), chained.byte_size(), at_ch, 13) == 0x1a5);
    assert(at_ch == 25);

    assert(ue5::read_serialize_int(chained.data(), chained.byte_size(), at_ch, 16) == 0);
    assert(at_ch == 29);
    assert(ue5::read_sip(chained.data(), chained.byte_size(), at_ch) == 0);
    assert(at_ch == 37);

    assert(ue5::read_serialize_int(chained.data(), chained.byte_size(), at_ch, 16) == 15);
    assert(at_ch == 41);
    assert(ue5::read_sip(chained.data(), chained.byte_size(), at_ch) == 7);
    assert(at_ch == 49);
    assert(ue5::read_bits(chained.data(), chained.byte_size(), at_ch, 7) == 0x4b);
    assert(at_ch == 56);
    assert(at_ch == chained.bit_pos());

    // Group 10: write_field_record appends correctly onto an unaligned writer
    BunchWriter out_unaligned;
    out_unaligned.write_bits(0x15, 5);
    assert(out_unaligned.bit_pos() == 5);

    BunchWriter p_un;
    p_un.write_bits(0x6, 3);
    const FieldRecord rec_un{2, &p_un, 4};
    write_field_record(out_unaligned, rec_un);
    assert(out_unaligned.bit_pos() == 18);

    size_t at_un = 0;
    assert(ue5::read_bits(out_unaligned.data(), out_unaligned.byte_size(), at_un, 5) == 0x15);
    assert(at_un == 5);
    assert(ue5::read_serialize_int(out_unaligned.data(), out_unaligned.byte_size(), at_un, 4) == 2);
    assert(at_un == 7);
    assert(ue5::read_sip(out_unaligned.data(), out_unaligned.byte_size(), at_un) == 3);
    assert(at_un == 15);
    assert(ue5::read_bits(out_unaligned.data(), out_unaligned.byte_size(), at_un, 3) == 0x6);
    assert(at_un == 18);
    assert(at_un == out_unaligned.bit_pos());

    // Group 11: actor_content_block preserves exact record order with decreasing indices
    BunchWriter p_ord1;
    p_ord1.write_bits(0x1, 1);
    BunchWriter p_ord2;
    p_ord2.write_bits(0x2, 2);
    BunchWriter p_ord3;
    p_ord3.write_bits(0x3, 3);

    const FieldRecord rec_ord1{25, &p_ord1, 32};
    const FieldRecord rec_ord2{10, &p_ord2, 32};
    const FieldRecord rec_ord3{2, &p_ord3, 32};

    const auto block_order = actor_content_block(std::vector<FieldRecord>{rec_ord1, rec_ord2, rec_ord3});
    size_t at_ord = 0;
    assert(ue5::read_bits(block_order.data(), block_order.byte_size(), at_ord, 1) == 0);
    assert(ue5::read_bits(block_order.data(), block_order.byte_size(), at_ord, 1) == 1);
    const uint64_t ord_payload_bits = ue5::read_sip(block_order.data(), block_order.byte_size(), at_ord);
    assert(ord_payload_bits == 45);
    assert(block_order.bit_pos() == at_ord + 45);

    assert(ue5::read_serialize_int(block_order.data(), block_order.byte_size(), at_ord, 32) == 25);
    assert(ue5::read_sip(block_order.data(), block_order.byte_size(), at_ord) == 1);
    assert(ue5::read_bits(block_order.data(), block_order.byte_size(), at_ord, 1) == 0x1);

    assert(ue5::read_serialize_int(block_order.data(), block_order.byte_size(), at_ord, 32) == 10);
    assert(ue5::read_sip(block_order.data(), block_order.byte_size(), at_ord) == 2);
    assert(ue5::read_bits(block_order.data(), block_order.byte_size(), at_ord, 2) == 0x2);

    assert(ue5::read_serialize_int(block_order.data(), block_order.byte_size(), at_ord, 32) == 2);
    assert(ue5::read_sip(block_order.data(), block_order.byte_size(), at_ord) == 3);
    assert(ue5::read_bits(block_order.data(), block_order.byte_size(), at_ord, 3) == 0x3);

    assert(at_ord == block_order.bit_pos());

    // Group 12: duplicate index and bound preserved in sequence without collapsing
    BunchWriter p_tie1;
    p_tie1.write_bits(0xa, 4);
    BunchWriter p_tie2;
    p_tie2.write_bits(0x2b, 6);

    const FieldRecord rec_tie1{7, &p_tie1, 20};
    const FieldRecord rec_tie2{7, &p_tie2, 20};

    const auto block_tie = actor_content_block(std::vector<FieldRecord>{rec_tie1, rec_tie2});
    size_t at_tie = 0;
    assert(ue5::read_bits(block_tie.data(), block_tie.byte_size(), at_tie, 1) == 0);
    assert(ue5::read_bits(block_tie.data(), block_tie.byte_size(), at_tie, 1) == 1);
    const uint64_t tie_payload_bits = ue5::read_sip(block_tie.data(), block_tie.byte_size(), at_tie);
    assert(tie_payload_bits == 34);
    assert(block_tie.bit_pos() == at_tie + 34);

    assert(ue5::read_serialize_int(block_tie.data(), block_tie.byte_size(), at_tie, 20) == 7);
    assert(ue5::read_sip(block_tie.data(), block_tie.byte_size(), at_tie) == 4);
    assert(ue5::read_bits(block_tie.data(), block_tie.byte_size(), at_tie, 4) == 0xa);

    assert(ue5::read_serialize_int(block_tie.data(), block_tie.byte_size(), at_tie, 20) == 7);
    assert(ue5::read_sip(block_tie.data(), block_tie.byte_size(), at_tie) == 6);
    assert(ue5::read_bits(block_tie.data(), block_tie.byte_size(), at_tie, 6) == 0x2b);

    assert(at_tie == block_tie.bit_pos());

    // Group 13: multiple records each carrying zero payload bits
    BunchWriter p_empty1;
    BunchWriter p_empty2;
    const FieldRecord rec_empty1{1, &p_empty1, 4};
    const FieldRecord rec_empty2{3, &p_empty2, 4};

    const auto block_empty_recs = actor_content_block(std::vector<FieldRecord>{rec_empty1, rec_empty2});
    assert(block_empty_recs.bit_pos() == 30);

    size_t at_empty_recs = 0;
    assert(ue5::read_bits(block_empty_recs.data(), block_empty_recs.byte_size(), at_empty_recs, 1) == 0);
    assert(ue5::read_bits(block_empty_recs.data(), block_empty_recs.byte_size(), at_empty_recs, 1) == 1);
    assert(ue5::read_sip(block_empty_recs.data(), block_empty_recs.byte_size(), at_empty_recs) == 20);
    assert(at_empty_recs == 10);

    assert(ue5::read_serialize_int(block_empty_recs.data(), block_empty_recs.byte_size(), at_empty_recs, 4) == 1);
    assert(at_empty_recs == 12);
    assert(ue5::read_sip(block_empty_recs.data(), block_empty_recs.byte_size(), at_empty_recs) == 0);
    assert(at_empty_recs == 20);

    assert(ue5::read_serialize_int(block_empty_recs.data(), block_empty_recs.byte_size(), at_empty_recs, 4) == 3);
    assert(at_empty_recs == 22);
    assert(ue5::read_sip(block_empty_recs.data(), block_empty_recs.byte_size(), at_empty_recs) == 0);
    assert(at_empty_recs == 30);
    assert(at_empty_recs == block_empty_recs.bit_pos());

    // Group 14: actor_content_block payload bits match sequential write_field_record output bit for bit
    BunchWriter p_eq1;
    p_eq1.write_uint32(0xaabbccdd);
    BunchWriter p_eq2;
    p_eq2.write_bits(0x2f, 6);
    BunchWriter p_eq3;
    p_eq3.write_uint16(0x1234);

    const std::vector<FieldRecord> eq_records{
        {12, &p_eq1, 64},
        {0, &p_eq2, 8},
        {7, &p_eq3, 10}
    };

    const auto eq_block = actor_content_block(eq_records);
    BunchWriter direct_fields;
    for (const auto& rec : eq_records) write_field_record(direct_fields, rec);

    size_t at_eq = 0;
    assert(ue5::read_bits(eq_block.data(), eq_block.byte_size(), at_eq, 1) == 0);
    assert(ue5::read_bits(eq_block.data(), eq_block.byte_size(), at_eq, 1) == 1);
    const uint64_t eq_payload_bits = ue5::read_sip(eq_block.data(), eq_block.byte_size(), at_eq);
    assert(eq_payload_bits == static_cast<uint64_t>(direct_fields.bit_pos()));
    assert(eq_block.bit_pos() == at_eq + direct_fields.bit_pos());

    for (size_t bit = 0; bit < direct_fields.bit_pos(); ++bit) {
        const uint64_t block_bit = ue5::read_bits_at(eq_block.data(), eq_block.byte_size(), at_eq + bit, 1);
        const uint64_t field_bit = ue5::read_bits_at(direct_fields.data(), direct_fields.byte_size(), bit, 1);
        assert(block_bit == field_bit);
    }

    std::cout << "test_actor_content_block_edges: ok\n";
    return 0;
}
