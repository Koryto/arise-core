// The layout these edge cases run against is cited in src/tests/test_node_tax_codec.cpp
// (docs/node-taxes.md). The bit counts and values asserted below are this code's own
// output at the edges, pinned so that a change shows; they are not captured
// values, and where one disagrees with a capture the capture is right.

// Edge behaviors of the node tax table codec: field limits, DoS protection, empty edits, UE5 primitive decoding, and IEEE-754 floats.
#include "features/nodes/wire/node_tax_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#undef NDEBUG
#include <cassert>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::Callout;
using aoc::protocol::emit::NodeTaxCodec;
using aoc::protocol::emit::NodeTaxDetails;
using aoc::protocol::emit::NodeTaxEntry;

namespace {

// Reads each field of an FNodeTaxDetails archive block back using the independent ue5 readers.
struct DecodedRow {
    std::string tag;
    int64_t record_id = 0;
    int32_t flat = 0;
    float tax_percent = 0.0f;
    float owning_percent = 0.0f;
    uint32_t raw_unlocked = 0;
    uint32_t raw_use_override = 0;
};

struct DecodedArchive {
    uint64_t structure_bit = 0;
    int64_t node = 0;
    int32_t count = 0;
    std::vector<DecodedRow> rows;
    size_t total_bits = 0;
};

DecodedArchive decode_archive(const BunchWriter& block) {
    DecodedArchive d;
    const uint8_t* data = block.data();
    const size_t len = block.byte_size();
    size_t at = 0;

    d.structure_bit = ue5::read_bits(data, len, at, 1);
    d.node = static_cast<int64_t>(ue5::read_bits(data, len, at, 64));
    d.count = static_cast<int32_t>(ue5::read_bits(data, len, at, 32));

    if (d.count > 0) {
        d.rows.reserve(static_cast<size_t>(d.count));
        for (int32_t i = 0; i < d.count; ++i) {
            DecodedRow r;
            const auto str_len = static_cast<int32_t>(ue5::read_bits(data, len, at, 32));
            if (str_len > 0) {
                for (int32_t j = 0; j < str_len - 1; ++j) {
                    r.tag.push_back(static_cast<char>(ue5::read_bits(data, len, at, 8)));
                }
                const uint64_t nul = ue5::read_bits(data, len, at, 8);
                assert(nul == 0u);
            } else if (str_len < 0) {
                const int32_t wcount = -str_len;
                for (int32_t j = 0; j < wcount - 1; ++j) {
                    const auto ch = static_cast<uint16_t>(ue5::read_bits(data, len, at, 16));
                    if (ch < 0x80) r.tag.push_back(static_cast<char>(ch));
                }
                const uint64_t nul = ue5::read_bits(data, len, at, 16);
                assert(nul == 0u);
            }
            r.record_id = static_cast<int64_t>(ue5::read_bits(data, len, at, 64));
            r.flat = static_cast<int32_t>(ue5::read_bits(data, len, at, 32));
            const auto tax_bits = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
            r.tax_percent = std::bit_cast<float>(tax_bits);
            const auto own_bits = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
            r.owning_percent = std::bit_cast<float>(own_bits);
            r.raw_unlocked = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
            r.raw_use_override = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
            d.rows.push_back(std::move(r));
        }
    }
    d.total_bits = at;
    assert(at == block.bit_pos());
    return d;
}

void test_constants() {
    // Protocol RPC fields from net_function_table.inc row + 27 cited in node_tax_codec.h: ServerGetNodeTaxTable :503, ClientSetNodeTaxTable :232, ServerSetTaxOverride :891.
    assert(NodeTaxCodec::kRequestField == 530u);
    assert(NodeTaxCodec::kReplyField == 259u);
    assert(NodeTaxCodec::kSetOverrideField == 918u);

    // Defense-in-depth bounds cited in node_tax_codec.h: retail table has 78 rows, longest tag under 90 characters.
    assert(NodeTaxCodec::kMaxEntries == 128u);
    assert(NodeTaxCodec::kMaxTagChars == 128u);
    assert(NodeTaxCodec::kEntryMinBits == 256u);

    // Callout constants from client type layout (ECalloutType::Node) and :718 (EChatCategory::NODE).
    assert(NodeTaxCodec::kCalloutTypeNode == 3u);
    assert(NodeTaxCodec::kChatCategoryNode == 48u);
    assert(std::string_view(NodeTaxCodec::kRatesUpdatedNamespace) == "NODE");
    assert(std::string_view(NodeTaxCodec::kRatesUpdatedKey) == "TaxRatesUpdated");
    assert(std::string_view(NodeTaxCodec::kRatesUpdatedFormat) == "The mayor has altered {node_name}'s taxes!");
    assert(std::string_view(NodeTaxCodec::kRatesUpdatedArgument) == "node_name");
}

void test_530_request_edges() {
    // 530 ServerGetNodeTaxTable request encodes exactly 1 structure bit + 64 bits NodeGuid = 65 bits.
    const auto req = NodeTaxCodec::tax_request(0x123456789ABCDEF0LL);
    assert(req.bit_pos() == 65u);
    assert(req.byte_size() == 9u);

    // Read back field-by-field with independent ue5 primitive readers.
    size_t at = 0;
    assert(ue5::read_bits(req.data(), req.byte_size(), at, 1) == 1u);
    assert(static_cast<int64_t>(ue5::read_bits(req.data(), req.byte_size(), at, 64)) == 0x123456789ABCDEF0LL);
    assert(at == 65u);
    assert(at == req.bit_pos());

    // Successful round-trip for positive, zero, negative, and extreme node IDs.
    const auto dec_pos = NodeTaxCodec::read_tax_request(req.data(), 65, 0);
    assert((dec_pos.has_value() && *dec_pos == 0x123456789ABCDEF0LL));

    const auto req_zero = NodeTaxCodec::tax_request(0);
    const auto dec_zero = NodeTaxCodec::read_tax_request(req_zero.data(), 65, 0);
    assert((dec_zero.has_value() && *dec_zero == 0LL));

    const auto req_neg = NodeTaxCodec::tax_request(-42LL);
    const auto dec_neg = NodeTaxCodec::read_tax_request(req_neg.data(), 65, 0);
    assert((dec_neg.has_value() && *dec_neg == -42LL));

    const auto req_min = NodeTaxCodec::tax_request(std::numeric_limits<int64_t>::min());
    const auto dec_min = NodeTaxCodec::read_tax_request(req_min.data(), 65, 0);
    assert((dec_min.has_value() && *dec_min == std::numeric_limits<int64_t>::min()));

    const auto req_max = NodeTaxCodec::tax_request(std::numeric_limits<int64_t>::max());
    const auto dec_max = NodeTaxCodec::read_tax_request(req_max.data(), 65, 0);
    assert((dec_max.has_value() && *dec_max == std::numeric_limits<int64_t>::max()));

    // Structure bit clear (0) with exact length 1 returns default node 0.
    BunchWriter req_sb_clear;
    req_sb_clear.write_bit(0);
    const auto dec_sb_clear = NodeTaxCodec::read_tax_request(req_sb_clear.data(), 1, 0);
    assert((dec_sb_clear.has_value() && *dec_sb_clear == 0LL));

    // Structure bit clear with trailing bits is refused.
    assert((!NodeTaxCodec::read_tax_request(req_sb_clear.data(), 2, 0).has_value()));
    assert((!NodeTaxCodec::read_tax_request(req_sb_clear.data(), 8, 0).has_value()));

    // Truncated requests are refused.
    assert((!NodeTaxCodec::read_tax_request(req.data(), 0, 0).has_value()));
    assert((!NodeTaxCodec::read_tax_request(req.data(), 1, 0).has_value()));
    assert((!NodeTaxCodec::read_tax_request(req.data(), 64, 0).has_value()));

    // Request with extra trailing bits is refused.
    assert((!NodeTaxCodec::read_tax_request(req.data(), 66, 0).has_value()));
    assert((!NodeTaxCodec::read_tax_request(req.data(), 72, 0).has_value()));
}

void test_918_empty_edit() {
    // A 918 with the structure bit clear is an empty edit (node 0, 0 entries).
    BunchWriter w;
    w.write_bit(0);
    const auto empty_edit = NodeTaxCodec::read_set_tax_override(w.data(), 1, 0);
    assert(empty_edit.has_value());
    assert(empty_edit->node == 0LL);
    assert((empty_edit->entries.empty()));

    // Structure bit clear with trailing bits is refused.
    assert((!NodeTaxCodec::read_set_tax_override(w.data(), 2, 0).has_value()));
    assert((!NodeTaxCodec::read_set_tax_override(w.data(), 8, 0).has_value()));
}

void test_details_ue5_decoding_and_bit_lengths() {
    // Count zero: 1 structure bit + 64 bits NodeGuid + 32 bits Count(0) = exactly 97 bits.
    NodeTaxDetails d0;
    d0.node = 0x2233445566778899LL;
    const auto block0 = NodeTaxCodec::tax_details_reply(d0);
    assert(block0.bit_pos() == 97u);
    assert(block0.byte_size() == 13u);

    const auto dec0 = decode_archive(block0);
    assert(dec0.structure_bit == 1u);
    assert(dec0.node == 0x2233445566778899LL);
    assert(dec0.count == 0);
    assert((dec0.rows.empty()));
    assert(dec0.total_bits == 97u);

    const auto read0 = NodeTaxCodec::read_set_tax_override(block0.data(), 97, 0);
    assert(read0.has_value());
    assert(read0->node == 0x2233445566778899LL);
    assert((read0->entries.empty()));

    // 918 set_tax_override_request and 259 tax_details_reply carry the exact same wire format.
    const auto req0 = NodeTaxCodec::set_tax_override_request(d0);
    assert(req0.bit_pos() == block0.bit_pos());
    assert(std::memcmp(req0.data(), block0.data(), block0.byte_size()) == 0);

    // Count one with empty tag: 97 header bits + 256 bits entry = exactly 353 bits (kEntryMinBits).
    NodeTaxDetails d1_empty_tag;
    d1_empty_tag.node = 101LL;
    d1_empty_tag.entries.push_back(NodeTaxEntry{"", 555LL, 12, 0.0f, 0.0f, false, false});
    const auto block1_empty = NodeTaxCodec::tax_details_reply(d1_empty_tag);
    assert(block1_empty.bit_pos() == 97u + NodeTaxCodec::kEntryMinBits);
    assert(block1_empty.bit_pos() == 353u);

    const auto dec1_empty = decode_archive(block1_empty);
    assert(dec1_empty.count == 1);
    assert(dec1_empty.rows[0].tag.empty());
    assert(dec1_empty.rows[0].record_id == 555LL);
    assert(dec1_empty.rows[0].flat == 12);
    assert(dec1_empty.rows[0].tax_percent == 0.0f);
    assert(dec1_empty.rows[0].owning_percent == 0.0f);
    assert(dec1_empty.rows[0].raw_unlocked == 0u);
    assert(dec1_empty.rows[0].raw_use_override == 0u);
    assert(dec1_empty.total_bits == 353u);

    const auto read1_empty = NodeTaxCodec::read_set_tax_override(block1_empty.data(), 353, 0);
    assert(read1_empty.has_value());
    assert(read1_empty->entries.size() == 1u);
    assert(read1_empty->entries[0].tag.empty());

    // Count one with single-character tag "A": tag length 2 (32 bits) + 16 bits ('A', '\0') = 48 bits. Entry = 224 + 48 = 272 bits. Total = 369 bits.
    NodeTaxDetails d1_tag_a;
    d1_tag_a.node = 202LL;
    d1_tag_a.entries.push_back(NodeTaxEntry{"A", 1LL, 5, 0.0f, 0.0f, false, false});
    const auto block1_tag_a = NodeTaxCodec::tax_details_reply(d1_tag_a);
    assert(block1_tag_a.bit_pos() == 97u + 224u + 48u);
    assert(block1_tag_a.bit_pos() == 369u);

    const auto dec1_tag_a = decode_archive(block1_tag_a);
    assert(dec1_tag_a.rows[0].tag == "A");

    // Count one with maximum allowed tag length 128 (kMaxTagChars): tag bits = 32 + 129 * 8 = 1064. Entry = 224 + 1064 = 1288 bits. Total = 1385 bits.
    NodeTaxDetails d1_tag_128;
    d1_tag_128.node = 303LL;
    const std::string tag128(NodeTaxCodec::kMaxTagChars, 'M');
    d1_tag_128.entries.push_back(NodeTaxEntry{tag128, 2LL, 10, 0.0f, 0.0f, false, false});
    const auto block1_tag_128 = NodeTaxCodec::tax_details_reply(d1_tag_128);
    assert(block1_tag_128.bit_pos() == 97u + 224u + 32u + 129u * 8u);
    assert(block1_tag_128.bit_pos() == 1385u);

    const auto dec1_tag_128 = decode_archive(block1_tag_128);
    assert(dec1_tag_128.rows[0].tag == tag128);
    assert(dec1_tag_128.rows[0].tag.size() == 128u);

    const auto read1_tag_128 = NodeTaxCodec::read_set_tax_override(block1_tag_128.data(), 1385, 0);
    assert(read1_tag_128.has_value());
    assert(read1_tag_128->entries[0].tag == tag128);

    // Count three with diverse tags and fields traced sequentially.
    NodeTaxDetails d3;
    d3.node = 404LL;
    d3.entries = std::vector<NodeTaxEntry>{
        NodeTaxEntry{"tax.general", 10LL, 100, 0.05f, 0.02f, true, false},
        NodeTaxEntry{"tax.market", 20LL, 200, 0.10f, 0.04f, false, true},
        NodeTaxEntry{"tax.service", 30LL, 300, 0.20f, 0.08f, true, true},
    };
    const auto block3 = NodeTaxCodec::tax_details_reply(d3);
    const auto dec3 = decode_archive(block3);
    assert(dec3.count == 3);
    assert(dec3.rows.size() == 3u);
    assert(dec3.rows[0].tag == "tax.general");
    assert(dec3.rows[0].record_id == 10LL);
    assert(dec3.rows[0].flat == 100);
    assert(dec3.rows[0].raw_unlocked == 1u);
    assert(dec3.rows[0].raw_use_override == 0u);

    assert(dec3.rows[1].tag == "tax.market");
    assert(dec3.rows[1].record_id == 20LL);
    assert(dec3.rows[1].flat == 200);
    assert(dec3.rows[1].raw_unlocked == 0u);
    assert(dec3.rows[1].raw_use_override == 1u);

    assert(dec3.rows[2].tag == "tax.service");
    assert(dec3.rows[2].record_id == 30LL);
    assert(dec3.rows[2].flat == 300);
    assert(dec3.rows[2].raw_unlocked == 1u);
    assert(dec3.rows[2].raw_use_override == 1u);

    const auto read3 = NodeTaxCodec::read_set_tax_override(block3.data(), block3.bit_pos(), 0);
    assert(read3.has_value());
    assert(read3->entries.size() == 3u);
}

void test_float_percents() {
    // 0.0f is exact zero (0x00000000u), 1.0f has exponent 127 (0x3f800000u).
    NodeTaxDetails d_exact;
    d_exact.node = 1;
    d_exact.entries.push_back(NodeTaxEntry{"", 1, 0, 0.0f, 1.0f, false, false});
    const auto b_exact = NodeTaxCodec::tax_details_reply(d_exact);
    const auto dec_exact = decode_archive(b_exact);
    assert(dec_exact.rows[0].tax_percent == 0.0f);
    assert(std::bit_cast<uint32_t>(dec_exact.rows[0].tax_percent) == 0x00000000u);
    assert(dec_exact.rows[0].owning_percent == 1.0f);
    assert(std::bit_cast<uint32_t>(dec_exact.rows[0].owning_percent) == 0x3f800000u);

    // 0.5f has exponent 126 and zero mantissa (0x3f000000u).
    NodeTaxDetails d_half;
    d_half.node = 1;
    d_half.entries.push_back(NodeTaxEntry{"", 1, 0, 0.5f, 0.5f, false, false});
    const auto b_half = NodeTaxCodec::tax_details_reply(d_half);
    const auto dec_half = decode_archive(b_half);
    assert(dec_half.rows[0].tax_percent == 0.5f);
    assert(std::bit_cast<uint32_t>(dec_half.rows[0].tax_percent) == 0x3f000000u);

    // Inexact in IEEE-754: 0.1f (0x3dcccccd), 0.15f (0x3e19999a), and 1/3 (0x3eaaaaab).
    NodeTaxDetails d_inexact;
    d_inexact.node = 1;
    d_inexact.entries.push_back(NodeTaxEntry{"", 1, 0, 0.1f, 0.15f, false, false});
    d_inexact.entries.push_back(NodeTaxEntry{"", 2, 0, 1.0f / 3.0f, -0.0f, false, false});
    const auto b_inexact = NodeTaxCodec::tax_details_reply(d_inexact);
    const auto dec_inexact = decode_archive(b_inexact);

    assert(dec_inexact.rows[0].tax_percent == 0.1f);
    assert(std::bit_cast<uint32_t>(dec_inexact.rows[0].tax_percent) == 0x3dcccccd);

    assert(dec_inexact.rows[0].owning_percent == 0.15f);
    assert(std::bit_cast<uint32_t>(dec_inexact.rows[0].owning_percent) == 0x3e19999au);

    assert(dec_inexact.rows[1].tax_percent == (1.0f / 3.0f));
    assert(std::bit_cast<uint32_t>(dec_inexact.rows[1].tax_percent) == 0x3eaaaaabu);

    // Negative zero (-0.0f) preserves IEEE-754 sign bit (0x80000000u).
    assert(dec_inexact.rows[1].owning_percent == 0.0f);
    assert(std::signbit(dec_inexact.rows[1].owning_percent));
    assert(std::bit_cast<uint32_t>(dec_inexact.rows[1].owning_percent) == 0x80000000u);

    // Negative float -1.0f (0xbf800000u).
    NodeTaxDetails d_neg;
    d_neg.node = 1;
    d_neg.entries.push_back(NodeTaxEntry{"", 1, 0, -1.0f, 0.0f, false, false});
    const auto b_neg = NodeTaxCodec::tax_details_reply(d_neg);
    const auto dec_neg = decode_archive(b_neg);
    assert(dec_neg.rows[0].tax_percent == -1.0f);
    assert(std::bit_cast<uint32_t>(dec_neg.rows[0].tax_percent) == 0xbf800000u);

    const auto read_inexact = NodeTaxCodec::read_set_tax_override(b_inexact.data(), b_inexact.bit_pos(), 0);
    assert(read_inexact.has_value());
    assert(read_inexact->entries[0].tax_percent == 0.1f);
    assert(read_inexact->entries[0].owning_percent == 0.15f);
}

void test_bool_encodings_and_permissive_reader() {
    // Four combinations of bools emit 32-bit 0 or 1 on the wire.
    NodeTaxDetails d;
    d.node = 1;
    d.entries.push_back(NodeTaxEntry{"f_f", 1, 0, 0.0f, 0.0f, false, false});
    d.entries.push_back(NodeTaxEntry{"t_f", 2, 0, 0.0f, 0.0f, true, false});
    d.entries.push_back(NodeTaxEntry{"f_t", 3, 0, 0.0f, 0.0f, false, true});
    d.entries.push_back(NodeTaxEntry{"t_t", 4, 0, 0.0f, 0.0f, true, true});

    const auto b = NodeTaxCodec::tax_details_reply(d);
    const auto dec = decode_archive(b);
    assert(dec.rows[0].raw_unlocked == 0u && dec.rows[0].raw_use_override == 0u);
    assert(dec.rows[1].raw_unlocked == 1u && dec.rows[1].raw_use_override == 0u);
    assert(dec.rows[2].raw_unlocked == 0u && dec.rows[2].raw_use_override == 1u);
    assert(dec.rows[3].raw_unlocked == 1u && dec.rows[3].raw_use_override == 1u);

    const auto read_std = NodeTaxCodec::read_set_tax_override(b.data(), b.bit_pos(), 0);
    assert(read_std.has_value());
    assert(!read_std->entries[0].unlocked && !read_std->entries[0].use_override);
    assert(read_std->entries[1].unlocked && !read_std->entries[1].use_override);
    assert(!read_std->entries[2].unlocked && read_std->entries[2].use_override);
    assert(read_std->entries[3].unlocked && read_std->entries[3].use_override);

    // Permissive reader: the wire checks in.bits(32) != 0, so any non-zero uint32 (2, 0xFFFFFFFF) decodes as true.
    BunchWriter w_perm;
    w_perm.write_bit(1);
    w_perm.write_uint64(505);
    w_perm.write_int32(1);
    w_perm.write_int32(0); // empty tag
    w_perm.write_uint64(77);
    w_perm.write_int32(0);
    w_perm.write_uint32(0);
    w_perm.write_uint32(0);
    w_perm.write_uint32(2u); // unlocked = 2
    w_perm.write_uint32(0xFFFFFFFFu); // use_override = 0xFFFFFFFF
    const auto dec_perm = NodeTaxCodec::read_set_tax_override(w_perm.data(), w_perm.bit_pos(), 0);
    assert(dec_perm.has_value());
    assert(dec_perm->entries[0].unlocked == true);
    assert(dec_perm->entries[0].use_override == true);
}

void test_count_and_tag_limits() {
    // Exactly 128 entries (kMaxEntries) is accepted by writer and reader without throwing.
    NodeTaxDetails d128;
    d128.node = 1000;
    d128.entries.resize(NodeTaxCodec::kMaxEntries);
    for (size_t i = 0; i < NodeTaxCodec::kMaxEntries; ++i) {
        d128.entries[i].record_id = static_cast<int64_t>(i);
    }
    const auto b128 = NodeTaxCodec::tax_details_reply(d128);
    assert(b128.bit_pos() == 97u + NodeTaxCodec::kMaxEntries * NodeTaxCodec::kEntryMinBits);
    const auto dec128 = NodeTaxCodec::read_set_tax_override(b128.data(), b128.bit_pos(), 0);
    assert(dec128.has_value());
    assert(dec128->entries.size() == NodeTaxCodec::kMaxEntries);
    assert(dec128->entries[0].record_id == 0LL);
    assert(dec128->entries[127].record_id == 127LL);

    // 129 entries (kMaxEntries + 1) throws std::invalid_argument in tax_details_reply and set_tax_override_request.
    NodeTaxDetails d129 = d128;
    d129.entries.push_back(NodeTaxEntry{"", 128, 0, 0.0f, 0.0f, false, false});
    assert(d129.entries.size() == 129u);

    bool threw_reply = false;
    try {
        NodeTaxCodec::tax_details_reply(d129);
    } catch (const std::invalid_argument& e) {
        threw_reply = true;
        assert(std::string_view(e.what()) == "Too many tax entries");
    }
    assert(threw_reply);

    bool threw_request = false;
    try {
        NodeTaxCodec::set_tax_override_request(d129);
    } catch (const std::invalid_argument& e) {
        threw_request = true;
        assert(std::string_view(e.what()) == "Too many tax entries");
    }
    assert(threw_request);

    // Reader refuses wire with count = 129 even when all bits for 129 valid entries are present.
    BunchWriter w129;
    w129.write_bit(1);
    w129.write_uint64(1000);
    w129.write_int32(129);
    for (int i = 0; i < 129; ++i) {
        w129.write_int32(0);
        w129.write_uint64(i);
        w129.write_int32(0);
        w129.write_uint32(0);
        w129.write_uint32(0);
        w129.write_uint32(0);
        w129.write_uint32(0);
    }
    assert(w129.bit_pos() == 97u + 129u * 256u);
    assert((!NodeTaxCodec::read_set_tax_override(w129.data(), w129.bit_pos(), 0).has_value()));

    // Reader refuses negative counts (INT32_MIN and -1).
    BunchWriter w_int_min;
    w_int_min.write_bit(1);
    w_int_min.write_uint64(1000);
    w_int_min.write_int32(std::numeric_limits<int32_t>::min());
    for (int i = 0; i < 256; ++i) w_int_min.write_bit(0);
    assert((!NodeTaxCodec::read_set_tax_override(w_int_min.data(), w_int_min.bit_pos(), 0).has_value()));

    // Tag length 128 (kMaxTagChars) is accepted; tag length 129 (kMaxTagChars + 1) is refused.
    BunchWriter w_tag129;
    w_tag129.write_bit(1);
    w_tag129.write_uint64(1000);
    w_tag129.write_int32(1);
    w_tag129.write_int32(130); // length with NUL
    for (int i = 0; i < 129; ++i) w_tag129.write_uint8('Z');
    w_tag129.write_uint8(0);
    w_tag129.write_uint64(1);
    w_tag129.write_int32(0);
    w_tag129.write_uint32(0);
    w_tag129.write_uint32(0);
    w_tag129.write_uint32(0);
    w_tag129.write_uint32(0);
    assert((!NodeTaxCodec::read_set_tax_override(w_tag129.data(), w_tag129.bit_pos(), 0).has_value()));
}

void test_dos_guard_count_vs_bits_left() {
    // Line 67 DoS guard: count > (bit_count - in.pos) / kEntryMinBits refuses payload without reading rows.
    // For count = 1: 255 bits remaining yields 255 / 256 = 0 < 1 (refused).
    BunchWriter w1_255;
    w1_255.write_bit(1);
    w1_255.write_uint64(999);
    w1_255.write_int32(1);
    for (int i = 0; i < 255; ++i) w1_255.write_bit(0);
    assert(w1_255.bit_pos() == 97u + 255u);
    assert((!NodeTaxCodec::read_set_tax_override(w1_255.data(), w1_255.bit_pos(), 0).has_value()));

    // For count = 1: exactly 256 bits remaining yields 256 / 256 = 1 >= 1 (passes DoS guard and decodes).
    BunchWriter w1_256;
    w1_256.write_bit(1);
    w1_256.write_uint64(999);
    w1_256.write_int32(1);
    w1_256.write_int32(0); // empty tag
    w1_256.write_uint64(42);
    w1_256.write_int32(15);
    w1_256.write_uint32(0);
    w1_256.write_uint32(0);
    w1_256.write_uint32(1);
    w1_256.write_uint32(0);
    assert(w1_256.bit_pos() == 97u + 256u);
    const auto dec1_256 = NodeTaxCodec::read_set_tax_override(w1_256.data(), w1_256.bit_pos(), 0);
    assert(dec1_256.has_value());
    assert(dec1_256->entries.size() == 1u);
    assert(dec1_256->entries[0].record_id == 42LL);

    // For count = 2: 511 bits remaining yields 511 / 256 = 1 < 2 (refused).
    BunchWriter w2_511;
    w2_511.write_bit(1);
    w2_511.write_uint64(999);
    w2_511.write_int32(2);
    for (int i = 0; i < 511; ++i) w2_511.write_bit(0);
    assert(w2_511.bit_pos() == 97u + 511u);
    assert((!NodeTaxCodec::read_set_tax_override(w2_511.data(), w2_511.bit_pos(), 0).has_value()));

    // For count = 2: exactly 512 bits remaining yields 512 / 256 = 2 >= 2 (passes DoS guard).
    BunchWriter w2_512;
    w2_512.write_bit(1);
    w2_512.write_uint64(999);
    w2_512.write_int32(2);
    for (int i = 0; i < 2; ++i) {
        w2_512.write_int32(0);
        w2_512.write_uint64(i + 1);
        w2_512.write_int32(0);
        w2_512.write_uint32(0);
        w2_512.write_uint32(0);
        w2_512.write_uint32(0);
        w2_512.write_uint32(0);
    }
    assert(w2_512.bit_pos() == 97u + 512u);
    const auto dec2_512 = NodeTaxCodec::read_set_tax_override(w2_512.data(), w2_512.bit_pos(), 0);
    assert(dec2_512.has_value());
    assert(dec2_512->entries.size() == 2u);

    // For count = 128: 32767 bits remaining yields 32767 / 256 = 127 < 128 (refused).
    BunchWriter w128_short;
    w128_short.write_bit(1);
    w128_short.write_uint64(999);
    w128_short.write_int32(128);
    for (int i = 0; i < 32767; ++i) w128_short.write_bit(0);
    assert(w128_short.bit_pos() == 97u + 32767u);
    assert((!NodeTaxCodec::read_set_tax_override(w128_short.data(), w128_short.bit_pos(), 0).has_value()));
}

void test_918_truncation_sweep_and_malformed() {
    // Systematic truncation sweep across every bit offset from 0 to total_bits - 1 on a 441-bit payload.
    NodeTaxDetails d;
    d.node = 0x1122334455667788LL;
    d.entries.push_back(NodeTaxEntry{"tax.vendor", 1001LL, 250, 0.1f, 0.05f, true, false});
    const auto b = NodeTaxCodec::tax_details_reply(d);
    // 97 header bits + 32 len + (10+1)*8 chars + 224 leaves = 97 + 32 + 88 + 224 = 441 bits.
    assert(b.bit_pos() == 441u);

    for (size_t trunc = 0; trunc < b.bit_pos(); ++trunc) {
        assert((!NodeTaxCodec::read_set_tax_override(b.data(), trunc, 0).has_value()));
    }
    assert(NodeTaxCodec::read_set_tax_override(b.data(), b.bit_pos(), 0).has_value());

    // Payloads with extra bits beyond the end are refused.
    assert((!NodeTaxCodec::read_set_tax_override(b.data(), b.bit_pos() + 1u, 0).has_value()));
    assert((!NodeTaxCodec::read_set_tax_override(b.data(), b.bit_pos() + 7u, 0).has_value()));
    assert((!NodeTaxCodec::read_set_tax_override(b.data(), b.bit_pos() + 8u, 0).has_value()));

    // Malformed FString: missing NUL terminator byte throws in read_fstring and returns nullopt.
    BunchWriter w_nonul;
    w_nonul.write_bit(1);
    w_nonul.write_uint64(1);
    w_nonul.write_int32(1);
    w_nonul.write_int32(4); // length 4
    w_nonul.write_uint8('t');
    w_nonul.write_uint8('e');
    w_nonul.write_uint8('s');
    w_nonul.write_uint8('t'); // 't' != 0
    w_nonul.write_uint64(1);
    w_nonul.write_int32(0);
    w_nonul.write_uint32(0);
    w_nonul.write_uint32(0);
    w_nonul.write_uint32(0);
    w_nonul.write_uint32(0);
    assert((!NodeTaxCodec::read_set_tax_override(w_nonul.data(), w_nonul.bit_pos(), 0).has_value()));

    // Malformed FString: length exceeds ChatMessageCodec::kMaxStringChars (1024).
    BunchWriter w_huge;
    w_huge.write_bit(1);
    w_huge.write_uint64(1);
    w_huge.write_int32(1);
    w_huge.write_int32(1025);
    for (int i = 0; i < 1025; ++i) w_huge.write_uint8(0);
    w_huge.write_uint64(1);
    w_huge.write_int32(0);
    w_huge.write_uint32(0);
    w_huge.write_uint32(0);
    w_huge.write_uint32(0);
    w_huge.write_uint32(0);
    assert((!NodeTaxCodec::read_set_tax_override(w_huge.data(), w_huge.bit_pos(), 0).has_value()));

    // Wide UTF-16 tag path round-trips correctly through ChatMessageCodec::write_fstring / read_fstring.
    NodeTaxDetails d_wide;
    d_wide.node = 505LL;
    d_wide.entries.push_back(NodeTaxEntry{"T\xC3\xA1x", 123LL, 10, 0.0f, 0.0f, false, false});
    const auto b_wide = NodeTaxCodec::tax_details_reply(d_wide);
    const auto read_wide = NodeTaxCodec::read_set_tax_override(b_wide.data(), b_wide.bit_pos(), 0);
    assert(read_wide.has_value());
    assert(read_wide->entries[0].tag == "T\xC3\xA1x");
}

void test_signed_extremes_and_offsets() {
    // Extreme values for record_id (int64) and flat (int32) preserve exact sign and magnitude.
    NodeTaxDetails d_ext;
    d_ext.node = -1LL;
    d_ext.entries.push_back(NodeTaxEntry{"", std::numeric_limits<int64_t>::min(), std::numeric_limits<int32_t>::min(), 0.0f, 0.0f, false, false});
    d_ext.entries.push_back(NodeTaxEntry{"", std::numeric_limits<int64_t>::max(), std::numeric_limits<int32_t>::max(), 0.0f, 0.0f, false, false});
    d_ext.entries.push_back(NodeTaxEntry{"", -1LL, -1, 0.0f, 0.0f, false, false});

    const auto b_ext = NodeTaxCodec::tax_details_reply(d_ext);
    const auto dec_ext = decode_archive(b_ext);
    assert(dec_ext.node == -1LL);
    assert(dec_ext.rows[0].record_id == std::numeric_limits<int64_t>::min());
    assert(dec_ext.rows[0].flat == std::numeric_limits<int32_t>::min());
    assert(dec_ext.rows[1].record_id == std::numeric_limits<int64_t>::max());
    assert(dec_ext.rows[1].flat == std::numeric_limits<int32_t>::max());
    assert(dec_ext.rows[2].record_id == -1LL);
    assert(dec_ext.rows[2].flat == -1);

    const auto read_ext = NodeTaxCodec::read_set_tax_override(b_ext.data(), b_ext.bit_pos(), 0);
    assert(read_ext.has_value());
    assert(read_ext->node == -1LL);
    assert(read_ext->entries[0].record_id == std::numeric_limits<int64_t>::min());
    assert(read_ext->entries[0].flat == std::numeric_limits<int32_t>::min());

    // Non-zero pos offset: 5 bits prefix before 918 payload.
    BunchWriter w_off;
    w_off.write_bits(0x1F, 5); // 5 prefix bits
    w_off.write_bit_range(b_ext.data(), 0, b_ext.bit_pos());
    assert(w_off.bit_pos() == 5u + b_ext.bit_pos());

    const auto read_off = NodeTaxCodec::read_set_tax_override(w_off.data(), w_off.bit_pos(), 5);
    assert(read_off.has_value());
    assert(read_off->node == -1LL);
    assert(read_off->entries.size() == 3u);

    // Offset payload with 1 bit short or 1 bit extra is refused.
    assert((!NodeTaxCodec::read_set_tax_override(w_off.data(), w_off.bit_pos() - 1u, 5).has_value()));
    assert((!NodeTaxCodec::read_set_tax_override(w_off.data(), w_off.bit_pos() + 1u, 5).has_value()));
}

void test_callout_properties() {
    // Empty node name callout attributes.
    const std::array<uint32_t, 4> key1{0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u};
    const uint64_t ticks1 = 639057343523340000ULL;
    const auto c_empty = NodeTaxCodec::rates_updated_callout("", ticks1, key1);

    assert(c_empty.type == NodeTaxCodec::kCalloutTypeNode);
    assert(c_empty.chat_category == NodeTaxCodec::kChatCategoryNode);
    assert(c_empty.point_size == 32);
    assert(c_empty.node_level == 0u);
    assert(c_empty.creation_ticks == ticks1);
    assert((c_empty.key == key1));
    assert((c_empty.title.empty()));
    assert((c_empty.message.empty()));
    assert((c_empty.localized_table.empty()));
    assert((c_empty.localized_key.empty()));
    assert((c_empty.format_args.empty()));
    assert(c_empty.toast_record == 0u);

    assert(c_empty.text.has_value());
    assert(c_empty.text->ns == NodeTaxCodec::kRatesUpdatedNamespace);
    assert(c_empty.text->key == NodeTaxCodec::kRatesUpdatedKey);
    assert(c_empty.text->format == NodeTaxCodec::kRatesUpdatedFormat);
    assert(c_empty.text->arguments.size() == 1u);
    assert(c_empty.text->arguments[0].first == NodeTaxCodec::kRatesUpdatedArgument);
    assert(c_empty.text->arguments[0].second.empty());

    // Non-empty node name with special characters and distinct key/time.
    const std::array<uint32_t, 4> key2{0xAAAAAAAAu, 0xBBBBBBBBu, 0xCCCCCCCCu, 0xDDDDDDDDu};
    const uint64_t ticks2 = ticks1 + 1000000ULL;
    const std::string name = "Riverlands (Node #42)";
    const auto c_named = NodeTaxCodec::rates_updated_callout(name, ticks2, key2);

    assert(c_named.creation_ticks == ticks2);
    assert((c_named.key == key2));
    assert(c_named.text.has_value());
    assert(c_named.text->arguments[0].second == name);
    assert(c_named.text->arguments[0].second != c_empty.text->arguments[0].second);
}

void test_simulated_workflow_sequence() {
    // Step 1: Client queries tax rates for node 7001 via 530 request.
    const auto req = NodeTaxCodec::tax_request(7001LL);
    const auto dec_req = NodeTaxCodec::read_tax_request(req.data(), req.bit_pos(), 0);
    assert((dec_req.has_value() && *dec_req == 7001LL));

    // Step 2: Server replies with initial 259 tax table (2 entries).
    NodeTaxDetails server_table;
    server_table.node = *dec_req;
    server_table.entries = std::vector<NodeTaxEntry>{
        NodeTaxEntry{"tax.goods", 101LL, 50, 0.05f, 0.02f, true, false},
        NodeTaxEntry{"tax.housing", 102LL, 150, 0.10f, 0.03f, true, false},
    };
    const auto reply = NodeTaxCodec::tax_details_reply(server_table);
    const auto dec_reply = NodeTaxCodec::read_set_tax_override(reply.data(), reply.bit_pos(), 0);
    assert(dec_reply.has_value());
    assert(dec_reply->node == 7001LL);
    assert(dec_reply->entries.size() == 2u);
    assert(dec_reply->entries[0].tax_percent == 0.05f);

    // Step 3: Mayor sends 918 override with altered tax rate.
    NodeTaxDetails mayor_override = *dec_reply;
    mayor_override.entries[0].tax_percent = 0.12f;
    mayor_override.entries[0].use_override = true;
    const auto override_bunch = NodeTaxCodec::set_tax_override_request(mayor_override);
    const auto dec_override = NodeTaxCodec::read_set_tax_override(override_bunch.data(), override_bunch.bit_pos(), 0);
    assert(dec_override.has_value());
    assert(dec_override->entries[0].tax_percent == 0.12f);
    assert(dec_override->entries[0].use_override == true);

    // Step 4: Server broadcasts NODE/TaxRatesUpdated callout for field 115.
    const std::array<uint32_t, 4> key{1, 2, 3, 4};
    const auto callout = NodeTaxCodec::rates_updated_callout("Sunken Enclave", 1234567ULL, key);
    assert(callout.text.has_value());
    assert(callout.text->arguments[0].second == "Sunken Enclave");

    // Step 5: Mayor sends structure-bit-clear 918 (empty edit).
    BunchWriter empty_w;
    empty_w.write_bit(0);
    const auto dec_empty = NodeTaxCodec::read_set_tax_override(empty_w.data(), 1, 0);
    assert(dec_empty.has_value());
    assert(dec_empty->node == 0LL);
    assert((dec_empty->entries.empty()));
}

}  // namespace

int main() {
    test_constants();
    test_530_request_edges();
    test_918_empty_edit();
    test_details_ue5_decoding_and_bit_lengths();
    test_float_percents();
    test_bool_encodings_and_permissive_reader();
    test_count_and_tag_limits();
    test_dos_guard_count_vs_bits_left();
    test_918_truncation_sweep_and_malformed();
    test_signed_extremes_and_offsets();
    test_callout_properties();
    test_simulated_workflow_sequence();

    std::cout << "test_node_tax_codec_edges passed\n";
    return 0;
}
