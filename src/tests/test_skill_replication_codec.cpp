// The skill purchase FastMap delta of ULevelingComponent: every guard clause
// at its exact edge, and the exact bit layout of the one item the codec lets
// through -- the five u32 header words, the tree and rank records, and the
// two length prefixes that must add up to the bits actually written.
#include "protocol/emit/skill_replication_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::SkillReplicationCodec;
using RecordKey = SkillReplicationCodec::RecordKey;

namespace {

// A record travels as [u64 Guid][u64 TypeId][FName NAME_None], the same
// shape write_record emits: 64 + 64 + 1 hardcoded-index bit + an 8-bit
// SerializeIntPacked index of 0. kRecordBits is that total, hand-traced.
constexpr size_t kRecordBits = 64 + 64 + 1 + 8;

// delta = five u32 words, the tree record, the u16 rank count, then one
// record per rank. Hand-traced from the writer calls in the header.
constexpr size_t kDeltaFixedBits = 5 * 32 + kRecordBits + 16;

// The block header before the outer length prefix: [custom delta bit]
// [subobject bit][u64 component GUID][u32 NetGUID class][u32 NetGUID
// outer][stably named bit]. Nothing here is byte-aligned, so the codec's
// own field block starts 131 bits in -- which is what makes the block
// length 131 mod 8 and not a multiple of a byte.
constexpr size_t kHeaderBits = 2 + 64 + 32 + 32 + 1;

// Bytes a SerializeIntPacked write of `v` costs: one for 0, then one more
// per 7-bit group, from ue5::write_sip's do/while.
size_t sip_bits(uint64_t v) {
    size_t bytes = 1;
    while (v > 0x7F) {
        v >>= 7;
        ++bytes;
    }
    return bytes * 8;
}

struct Decoded {
    uint64_t custom_delta = 0;
    uint64_t subobject = 0;
    uint64_t component_guid = 0;
    uint64_t netguid_class = 0;
    uint64_t netguid_outer = 0;
    uint64_t stable_name = 0;
    size_t outer_sip_start = 0;
    uint64_t outer_sip_value = 0;
    size_t outer_sip_bits = 0;
    size_t after_header = 0;
    uint32_t field = 0;
    size_t field_bit_count = 0;
    size_t payload_sip_start = 0;
    size_t payload_sip_bits = 0;
    uint64_t payload_bits = 0;
    size_t payload_start = 0;
    uint64_t legacy_path = 0;
    uint32_t array_key = 0;
    int32_t base_key = 0;
    uint32_t deleted = 0;
    uint32_t changed = 0;
    uint32_t item_id = 0;
    RecordKey tree;
    uint64_t tree_name_hardcoded = 0;
    uint64_t tree_name_index = 0;
    uint16_t rank_count = 0;
    std::vector<RecordKey> ranks;
    std::vector<uint64_t> rank_name_hardcoded;
    std::vector<uint64_t> rank_name_index;
    size_t end = 0;
};

Decoded decode(const BunchWriter& b) {
    const uint8_t* data = b.data();
    const size_t len = b.byte_size();
    Decoded d;
    size_t at = 0;
    d.custom_delta = ue5::read_bits(data, len, at, 1);
    d.subobject = ue5::read_bits(data, len, at, 1);
    d.component_guid = ue5::read_bits(data, len, at, 64);
    d.netguid_class = ue5::read_bits(data, len, at, 32);
    d.netguid_outer = ue5::read_bits(data, len, at, 32);
    d.stable_name = ue5::read_bits(data, len, at, 1);
    d.outer_sip_start = at;
    d.outer_sip_value = ue5::read_sip(data, len, at);
    d.outer_sip_bits = at - d.outer_sip_start;
    d.after_header = at;
    const size_t field_start = at;
    d.field = ue5::read_serialize_int(data, len, at, SkillReplicationCodec::kFieldMax);
    d.field_bit_count = at - field_start;
    d.payload_sip_start = at;
    d.payload_bits = ue5::read_sip(data, len, at);
    d.payload_sip_bits = at - d.payload_sip_start;
    d.payload_start = at;
    d.legacy_path = ue5::read_bits(data, len, at, 1);
    d.array_key = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
    d.base_key = static_cast<int32_t>(static_cast<uint32_t>(ue5::read_bits(data, len, at, 32)));
    d.deleted = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
    d.changed = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
    d.item_id = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
    d.tree.guid = ue5::read_bits(data, len, at, 64);
    d.tree.type_id = ue5::read_bits(data, len, at, 64);
    d.tree_name_hardcoded = ue5::read_bits(data, len, at, 1);
    d.tree_name_index = ue5::read_sip(data, len, at);
    d.rank_count = static_cast<uint16_t>(ue5::read_bits(data, len, at, 16));
    for (uint16_t i = 0; i < d.rank_count; ++i) {
        RecordKey rank;
        rank.guid = ue5::read_bits(data, len, at, 64);
        rank.type_id = ue5::read_bits(data, len, at, 64);
        d.ranks.push_back(rank);
        d.rank_name_hardcoded.push_back(ue5::read_bits(data, len, at, 1));
        d.rank_name_index.push_back(ue5::read_sip(data, len, at));
    }
    d.end = at;
    return d;
}

// `n` deterministic records, every GUID nonzero so none of them trips the
// record guard; the type ids are spread so a swapped field is visible.
std::vector<RecordKey> make_ranks(size_t n) {
    std::vector<RecordKey> out;
    for (size_t i = 0; i < n; ++i) {
        RecordKey rank;
        rank.guid = 0x5000ULL + i;
        rank.type_id = 0x0000abcd00000000ULL + i * 0x9e3779b97f4a7c15ULL;
        out.push_back(rank);
    }
    return out;
}

// The message skill_purchases throws with, or "" if it returned instead.
std::string thrown_by(uint64_t component_guid, uint32_t array_key, int32_t base_key, uint32_t item_id,
                      const RecordKey& tree, const std::vector<RecordKey>& ranks) {
    try {
        SkillReplicationCodec::skill_purchases(component_guid, array_key, base_key, item_id, tree, ranks);
    } catch (const std::invalid_argument& ex) {
        return ex.what();
    }
    return std::string();
}

} // namespace

int main() {
    // ── the constants the delta is named by ─────────────────────────────────
    // Field 6 is SkillTreePurchasesFastMap in the class's own net cache
    // (skill_replication_codec.h), and the class's live maximum is 11.
    assert(SkillReplicationCodec::kSkillPurchaseField == 6);
    assert(SkillReplicationCodec::kFieldMax == 11);
    assert(SkillReplicationCodec::kMaxRanks == 256);
    RecordKey blank;
    assert(blank.guid == 0 && blank.type_id == 0);

    // ── one canonical delta, laid out bit for bit ───────────────────────────
    // Key 72 / base 70 / item id 1 are what retail's own answer to a Tank
    // skill purchase carries: aoc_tank_skill_tree_assign_abilities.pcap
    // packet 225, cited in skill_replication_codec.h. The tree and rank
    // records are this test's own values; they are checked by round trip.
    const uint64_t kComponent = 0x0102030405060708ULL;
    const RecordKey kTree{0x6192820256aeULL, 297887639323616934ULL};
    const auto ranks3 = make_ranks(3);
    const auto block = SkillReplicationCodec::skill_purchases(kComponent, 72, 70, 1, kTree, ranks3);

    const uint8_t* data = block.data();
    const size_t len = block.byte_size();
    const Decoded d = decode(block);

    // The two leading bits: a custom delta on a subobject, not the legacy
    // FFastArraySerializer path and not an actor.
    assert(d.custom_delta == 0);
    assert(d.subobject == 0);
    assert(d.component_guid == kComponent);
    // The two u32 words after the GUID are the NetGUID's class and outer,
    // both zero here, followed by the stably-named bit.
    assert(d.netguid_class == 0);
    assert(d.netguid_outer == 0);
    assert(d.stable_name == 1);

    // Field 6 as a SerializeInt against the class maximum of 11 takes three
    // bits: mask 1, 2 and 4 are tried (0+1, 0+2 and 2+4 are all < 11) and
    // mask 8 stops the loop, since 6+8 is not below 11.
    assert(d.field == 6);
    assert(d.field == SkillReplicationCodec::kSkillPurchaseField);
    assert(d.field_bit_count == 3);
    // The raw three bits are 0, 1, 1 -- the low three of 6.
    assert(ue5::read_bits_at(data, len, d.after_header, 3) == 0x6);

    // Every field the codec names, at the exact bit offset it names it at.
    // Nothing is byte-aligned: the header is 2 + 64 + 32 + 32 + 1 = 131 bits
    // and the outer length prefix is a 2-byte SerializeIntPacked for 744.
    assert(d.outer_sip_start == 2 + 64 + 32 + 32 + 1);
    assert(d.outer_sip_start == 131);

    // The delta is 5*32 + 137 + 16 + 3*137 = 724 bits. The payload
    // prefix counts the legacy bit plus the delta, 1 + 724 = 725; the
    // outer prefix counts the whole field block, 3 + 16 + 1 + 724 = 744.
    // Both fit in two 7-bit SIP bytes, so both cost 16 bits.
    const size_t delta_bits = kDeltaFixedBits + kRecordBits * ranks3.size();
    assert(delta_bits == 724);
    assert(d.payload_bits == 1 + delta_bits);
    assert(d.payload_bits == 725);
    assert(d.payload_sip_bits == sip_bits(d.payload_bits));
    assert(d.payload_sip_bits == 16); // two bytes at this size
    // The outer prefix has to cover exactly the field block, and be wide
    // enough for its own value: 744 < 2^14, so two bytes.
    assert(d.end - d.after_header == 744);
    assert(d.outer_sip_bits == sip_bits(d.end - d.after_header));
    assert(d.outer_sip_bits == 16);

    // The item itself, from the legacy-path bit onwards.
    assert(d.legacy_path == 0);
    assert(d.array_key == 72);
    assert(d.base_key == 70);
    assert(d.deleted == 0);
    assert(d.changed == 1);
    assert(d.item_id == 1);

    // Exact offsets of every one of those words inside the block, from the
    // hand trace: 166 legacy bit, 167 array key, 199 base, 231 deleted,
    // 263 changed, 295 item id, 327 tree guid, 391 tree type, 455 the
    // NAME_None bit, 464 the rank count, then 480 / 617 / 754 per rank.
    assert(ue5::read_bits_at(data, len, 166, 1) == 0);
    assert(ue5::read_bits_at(data, len, 167, 32) == 72);
    assert(ue5::read_bits_at(data, len, 199, 32) == 70);
    assert(ue5::read_bits_at(data, len, 231, 32) == 0);
    assert(ue5::read_bits_at(data, len, 263, 32) == 1);
    assert(ue5::read_bits_at(data, len, 295, 32) == 1);
    assert(ue5::read_bits_at(data, len, 327, 64) == kTree.guid);
    assert(ue5::read_bits_at(data, len, 391, 64) == kTree.type_id);
    // The name travels as NAME_None: a 1 in the hardcoded-index bit, then
    // a one-byte SerializeIntPacked index of 0 -- nine bits that read 1.
    assert(d.tree_name_hardcoded == 1);
    assert(d.tree_name_index == 0);
    assert(ue5::read_bits_at(data, len, 455, 9) == 1);
    assert(ue5::read_bits_at(data, len, 464, 16) == 3);
    for (size_t i = 0; i < ranks3.size(); ++i) {
        const size_t at_rank = 480 + i * kRecordBits;
        assert(ue5::read_bits_at(data, len, at_rank, 64) == ranks3[i].guid);
        assert(ue5::read_bits_at(data, len, at_rank + 64, 64) == ranks3[i].type_id);
        assert(ue5::read_bits_at(data, len, at_rank + 128, 9) == 1);
    }

    // Nothing was written past what the block says, and the two prefixes
    // agree with the bits they cover. The outer prefix's *value* counts the
    // field block; its *width* is what it costs to write that value.
    assert(d.end == block.bit_pos());
    assert(d.outer_sip_value == d.end - d.after_header);
    assert(d.outer_sip_value == 744);
    assert(d.end - d.payload_start == d.payload_bits);
    // The trailing partial byte is zero-padding, not payload: 891 bits stop
    // five bits into byte 111, and those five bits are never written.
    assert(block.byte_size() == 112);
    assert(ue5::read_bits_at(data, len, block.bit_pos(), 1) == 0);
    assert(ue5::read_bits_at(data, len, block.bit_pos(), 5) == 0);

    // The decoded delta is the delta that went in: same key, base, id,
    // tree and every rank, in the order they were given.
    assert(d.tree.guid == kTree.guid && d.tree.type_id == kTree.type_id);
    assert(static_cast<size_t>(d.rank_count) == ranks3.size());
    assert(d.ranks.size() == ranks3.size());
    for (size_t i = 0; i < ranks3.size(); ++i) {
        assert(d.ranks[i].guid == ranks3[i].guid);
        assert(d.ranks[i].type_id == ranks3[i].type_id);
        assert(d.rank_name_hardcoded[i] == 1);
        assert(d.rank_name_index[i] == 0);
    }

    // ── block size: exact, and one record wider per rank ───────────────────
    // 131 bits of header, then the outer prefix (as wide as the field
    // block it counts), the 3-bit field, the payload prefix, the legacy
    // bit, and the delta itself.
    auto expected_bits = [](size_t n) {
        const size_t delta = kDeltaFixedBits + kRecordBits * n;
        const size_t fields = 3 + sip_bits(1 + delta) + 1 + delta;
        return kHeaderBits + sip_bits(fields) + fields;
    };
    // The lambda is the independent total; the decoded layout agrees with it.
    assert(d.outer_sip_start == kHeaderBits);
    assert(block.bit_pos() == 891);
    assert(block.bit_pos() == expected_bits(3));

    for (size_t n = 0; n <= 20; ++n) {
        const auto b = SkillReplicationCodec::skill_purchases(kComponent, 72, 70, 1, kTree, make_ranks(n));
        assert(b.bit_pos() == expected_bits(n));
        const Decoded dn = decode(b);
        assert(static_cast<size_t>(dn.rank_count) == n);
        assert(dn.ranks.size() == n);
        assert(dn.end == b.bit_pos());
        // Every extra rank costs exactly its 137-bit record, and nothing
        // else moves: the prefixes still cover the whole block.
        if (n > 0) {
            const BunchWriter wider = SkillReplicationCodec::skill_purchases(kComponent, 72, 70, 1, kTree,
                                                                            make_ranks(n + 1));
            assert(wider.bit_pos() - b.bit_pos() == kRecordBits);
            assert(wider.bit_pos() == expected_bits(n + 1));
        }
    }
    // No ranks at all is a legal delta, and the smallest one: 480 bits.
    const auto empty = SkillReplicationCodec::skill_purchases(kComponent, 72, 70, 1, kTree, std::vector<RecordKey>());
    assert(empty.bit_pos() == 480);
    assert(empty.bit_pos() == expected_bits(0));
    const Decoded de = decode(empty);
    assert(de.rank_count == 0 && de.ranks.empty());
    assert(de.end == empty.bit_pos());
    assert(de.tree.guid == kTree.guid);
    // The count is the only thing that changes between an empty delta and a
    // one-rank delta, and the tree sits at the same offset in both.
    const auto one = SkillReplicationCodec::skill_purchases(kComponent, 72, 70, 1, kTree, make_ranks(1));
    assert(one.bit_pos() == 617);
    assert(one.bit_pos() - empty.bit_pos() == kRecordBits);
    {
        const Decoded d1 = decode(one);
        assert(d1.ranks.size() == 1 && d1.ranks[0].guid == 0x5000ULL);
        assert(d1.ranks[0].type_id == 0x0000abcd00000000ULL);
    }

    // The limit itself, from just outside to exactly on it: at 256 ranks
    // the u16 count still fits and the block is 35568 bits; 257 is refused.
    const auto full = SkillReplicationCodec::skill_purchases(kComponent, 72, 70, 1, kTree,
                                                             make_ranks(SkillReplicationCodec::kMaxRanks));
    assert(SkillReplicationCodec::kMaxRanks == 256u);
    assert(full.bit_pos() == 35568);
    {
        const Decoded df = decode(full);
        assert(df.rank_count == 256);
        assert(static_cast<size_t>(df.rank_count) == SkillReplicationCodec::kMaxRanks);
        assert(df.ranks.size() == 256);
        assert(df.ranks.back().guid == 0x5000ULL + 255);
        assert(df.end == full.bit_pos());
        assert(df.payload_bits == 1 + kDeltaFixedBits + kRecordBits * 256);
        assert(df.payload_bits == 35386);
        assert(df.end - df.payload_start == df.payload_bits);
    }

    // ── guard 1: too many ranks ─────────────────────────────────────────────
    assert(thrown_by(kComponent, 72, 70, 1, kTree, make_ranks(257)) == "Too many purchased skill ranks");
    // ...and it is the first thing looked at: 257 ranks with a zero
    // component GUID still reports the rank limit, not the GUID.
    assert(thrown_by(0, 72, 70, 1, kTree, make_ranks(257)) == "Too many purchased skill ranks");
    assert(thrown_by(0, 0, -1, 0, RecordKey{}, make_ranks(257)) == "Too many purchased skill ranks");

    // ── guard 2: the component GUID and the array key ───────────────────────
    assert(thrown_by(0, 72, 70, 1, kTree, ranks3) == "Invalid skill delta");
    assert(thrown_by(kComponent, 0, -1, 1, kTree, ranks3) == "Invalid skill delta");
    assert(thrown_by(kComponent, 0x80000000u, -1, 1, kTree, ranks3) == "Invalid skill delta");
    assert(thrown_by(kComponent, 0xffffffffu, -1, 1, kTree, ranks3) == "Invalid skill delta");
    // Just inside both limits the same call goes through.
    {
        const auto top = SkillReplicationCodec::skill_purchases(kComponent, 0x7fffffffu, 0x7ffffffe,
                                                                 0x7fffffffu, kTree, ranks3);
        const Decoded dt = decode(top);
        assert(dt.array_key == 0x7fffffffu);
        assert(dt.base_key == 0x7ffffffe);
        assert(dt.item_id == 0x7fffffffu);
        assert(dt.end == top.bit_pos());
    }
    // The zero GUID is checked before the base key, so a bad base under a
    // zero GUID still reports the delta, not the base.
    assert(thrown_by(0, 1, -2, 1, kTree, ranks3) == "Invalid skill delta");

    // ── guard 3: the base key ───────────────────────────────────────────────
    // -1 is the whole-array reset and is always allowed; -2 is not.
    {
        const auto reset = SkillReplicationCodec::skill_purchases(kComponent, 1, -1, 1, kTree, ranks3);
        const Decoded dr = decode(reset);
        assert(dr.base_key == -1);
        // -1 travels as the full 32-bit two's complement, not as a 1.
        assert(ue5::read_bits_at(reset.data(), reset.byte_size(), 199, 32) == 0xffffffffULL);
        assert(dr.end == reset.bit_pos());
    }
    assert(thrown_by(kComponent, 72, -2, 1, kTree, ranks3) == "Invalid skill delta base");
    assert(thrown_by(kComponent, 72, -100, 1, kTree, ranks3) == "Invalid skill delta base");
    assert(thrown_by(kComponent, 72, static_cast<int32_t>(0x80000000u), 1, kTree, ranks3) ==
           "Invalid skill delta base");
    // At or past this delta's own key is refused: a base of 72 on key 72
    // would put the key itself in the "missing, so removed" range.
    for (uint32_t key = 1; key <= 6; ++key) {
        for (int32_t base = 0; base <= 8; ++base) {
            const bool allowed = static_cast<uint32_t>(base) < key;
            const std::string got = thrown_by(kComponent, key, base, 1, kTree, ranks3);
            if (allowed) {
                assert(got.empty());
                const auto b = SkillReplicationCodec::skill_purchases(kComponent, key, base, 1, kTree, ranks3);
                const Decoded dk = decode(b);
                assert(dk.array_key == key);
                assert(dk.base_key == base);
            } else {
                assert(got == "Invalid skill delta base");
            }
        }
    }
    // The base is checked before the item id.
    assert(thrown_by(kComponent, 5, 5, 0, kTree, ranks3) == "Invalid skill delta base");

    // ── guard 4: the item id ────────────────────────────────────────────────
    assert(thrown_by(kComponent, 72, 70, 0, kTree, ranks3) == "Invalid skill delta item id");
    assert(thrown_by(kComponent, 72, 70, 0x80000000u, kTree, ranks3) == "Invalid skill delta item id");
    assert(thrown_by(kComponent, 72, 70, 0xffffffffu, kTree, ranks3) == "Invalid skill delta item id");
    // The item id is checked before the records are written, so a zero
    // GUID on the tree under a zero item id still reports the item id.
    assert(thrown_by(kComponent, 72, 70, 0, RecordKey{}, ranks3) == "Invalid skill delta item id");

    // ── guard 5: a record without a GUID ────────────────────────────────────
    // The tree is written first, so a GUID-less tree is refused before the
    // count and before any rank is touched.
    assert(thrown_by(kComponent, 72, 70, 1, RecordKey{}, ranks3) == "A record key needs a GUID");
    assert(thrown_by(kComponent, 72, 70, 1, RecordKey{0, 42}, ranks3) == "A record key needs a GUID");
    // ...even when a later rank is the one without a GUID: the tree's own
    // GUID is what is checked first.
    {
        std::vector<RecordKey> with_bad_rank = make_ranks(3);
        with_bad_rank[2].guid = 0;
        assert(thrown_by(kComponent, 72, 70, 1, RecordKey{}, with_bad_rank) == "A record key needs a GUID");
        assert(thrown_by(kComponent, 72, 70, 1, kTree, with_bad_rank) == "A record key needs a GUID");
        // A type id of zero is fine: only the GUID is required.
        with_bad_rank[2].guid = 7;
        with_bad_rank[0].type_id = 0;
        assert(thrown_by(kComponent, 72, 70, 1, kTree, with_bad_rank).empty());
    }
    // A rank of GUID 1 is the smallest that goes through.
    {
        const std::vector<RecordKey> one_rank{{1, 0}};
        const auto b = SkillReplicationCodec::skill_purchases(kComponent, 72, 70, 1, kTree, one_rank);
        const Decoded db = decode(b);
        assert(db.ranks.size() == 1);
        assert(db.ranks[0].guid == 1);
        assert(db.ranks[0].type_id == 0);
    }
    // The extremes of both u64 fields survive the round trip unchanged, so
    // neither is truncated, signed or byte-swapped on the way.
    {
        const RecordKey wide{0xffffffffffffffffULL, 0x8000000000000000ULL};
        const std::vector<RecordKey> wide_ranks{{0xfffffffffffffffeULL, 0x0000000000000001ULL}};
        const auto b = SkillReplicationCodec::skill_purchases(0xffffffffffffffffULL, 0x7fffffffu, -1,
                                                               0x7fffffffu, wide, wide_ranks);
        const Decoded dw = decode(b);
        assert(dw.component_guid == 0xffffffffffffffffULL);
        assert(dw.tree.guid == 0xffffffffffffffffULL);
        assert(dw.tree.type_id == 0x8000000000000000ULL);
        assert(dw.ranks[0].guid == 0xfffffffffffffffeULL);
        assert(dw.ranks[0].type_id == 1);
        assert(dw.end == b.bit_pos());
    }

    // ── two trees in one session, the way send_skill_purchases chains them ──
    // game_server.h hands out the next key and bases this call on the key
    // the last one used, and gives each tree its own item id, because a
    // base of -1 on the second tree dropped the first (found live
    // 2026-09-25, cited in skill_replication_codec.h).
    {
        const RecordKey tree2{0x5429e5c63105001aULL, 297887639323616934ULL};
        const auto ranks2 = make_ranks(1);
        const auto first = SkillReplicationCodec::skill_purchases(kComponent, 1, -1, 1, kTree, ranks3);
        const auto second = SkillReplicationCodec::skill_purchases(kComponent, 2, 1, 2, tree2, ranks2);
        const Decoded df = decode(first);
        const Decoded ds = decode(second);
        assert(df.array_key == 1 && df.base_key == -1 && df.item_id == 1);
        assert(ds.array_key == 2 && ds.base_key == 1 && ds.item_id == 2);
        // Distinct FastMap elements, not one overwriting the other.
        assert(ds.item_id != df.item_id);
        assert(ds.tree.guid == tree2.guid);
        assert(ds.ranks.size() == 1 && ds.ranks[0].guid == 0x5000ULL);
        assert(second.bit_pos() == 2 + 64 + 32 + 32 + 1 + 16 + 3 + 16 + 1 +
                                      kDeltaFixedBits + kRecordBits * 1);
        assert(second.bit_pos() == 617);
        // Only the first block's byte count is used, so the comparison is
        // clamped to the shorter of the two -- and they are not the same
        // tree, so the bytes differ before the shorter one runs out.
        const size_t common = first.byte_size() < second.byte_size() ? first.byte_size()
                                                                    : second.byte_size();
        assert(std::memcmp(first.data(), second.data(), common) != 0);
    }

    // The same inputs give the same bytes every time, and changing one
    // input changes the block.
    {
        const auto a = SkillReplicationCodec::skill_purchases(kComponent, 72, 70, 1, kTree, ranks3);
        const auto b = SkillReplicationCodec::skill_purchases(kComponent, 72, 70, 1, kTree, ranks3);
        assert(a.bit_pos() == b.bit_pos());
        assert(std::memcmp(a.data(), b.data(), a.byte_size()) == 0);
        const auto moved = SkillReplicationCodec::skill_purchases(kComponent, 73, 70, 1, kTree, ranks3);
        assert(moved.bit_pos() == a.bit_pos());
        assert(std::memcmp(a.data(), moved.data(), a.byte_size()) != 0);
        assert(decode(moved).array_key == 73);
        const auto reid = SkillReplicationCodec::skill_purchases(kComponent, 72, 70, 2, kTree, ranks3);
        assert(std::memcmp(a.data(), reid.data(), a.byte_size()) != 0);
        assert(decode(reid).item_id == 2);
    }

    std::cout << "test_skill_replication_codec: ok\n";
    return 0;
}
