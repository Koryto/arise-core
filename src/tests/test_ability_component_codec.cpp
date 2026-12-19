// AbilityComponentCodec writes the AoCAbilityComponent property stream
// bit-for-bit: every handle, every leaf handle across the RecordsToLoad
// elements, both array terminators, the subobject block header, and the two
// limits (kMaxAbilities, zero GUIDs) it refuses.
#include "protocol/emit/ability_component_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using aoc::protocol::emit::AbilityComponentCodec;
using aoc::protocol::emit::BunchWriter;
// An alias-declaration's name is a plain identifier, so this has to spell the
// class, not the namespace, on the left of the `=`.
using DesignRecord = aoc::protocol::emit::AbilityComponentCodec::DesignRecord;

// Bytes UE5::write_sip emits for `value`, derived from write_sip's own loop:
// one byte per 7 data bits, so a value below 2^7 is 1 byte, below 2^14 is 2,
// and so on up to the 10-byte 64-bit limit.
static size_t sip_width(uint64_t value) {
    size_t bytes = 1;
    while (bytes < 10 && value >= (uint64_t{1} << (7 * bytes))) ++bytes;
    return 8 * bytes;
}

// Bytes a reader may legally address: the writer always keeps a 4-byte slack
// past bit_pos(), so this never reads uninitialised memory.
static size_t cap_of(const BunchWriter& writer) { return writer.bit_pos() / 8 + 8; }

// [0][SIP 3][u16 count][SIP i+1][u64 guid]... [SIP 0]
static size_t known_prefix_bits(const std::vector<uint64_t>& abilities) {
    size_t bits = 1 + sip_width(AbilityComponentCodec::kKnownAbilities) + 16 + 8;
    for (size_t i = 0; i < abilities.size(); ++i) bits += sip_width(i + 1) + 64;
    return bits;
}

// known_abilities_properties = that prefix plus the "end of changed handles".
static size_t known_abilities_bits(const std::vector<uint64_t>& abilities) {
    return known_prefix_bits(abilities) + 8;
}

// [SIP 6][u16 count][SIP 3i+1][u64][SIP 3i+2][u64][SIP 3i+3][1][SIP 0]...
// [SIP 0] -- the array terminator, no element index and no per-element end.
static size_t records_bits(const std::vector<DesignRecord>& records) {
    size_t bits = sip_width(AbilityComponentCodec::kRecordsToLoad) + 16 + 8;
    for (size_t i = 0; i < records.size(); ++i) {
        const uint64_t base = AbilityComponentCodec::kRecordLeaves * static_cast<uint64_t>(i);
        bits += sip_width(base + 1) + 64;
        bits += sip_width(base + 2) + 64;
        bits += sip_width(base + 3) + 1 + sip_width(0);
    }
    return bits;
}

static std::string bits_of(const BunchWriter& writer) {
    std::string bits;
    bits.reserve(writer.bit_pos());
    for (size_t k = 0; k < writer.bit_pos(); ++k)
        bits += ((writer.data()[k / 8] >> (k % 8)) & 1) ? '1' : '0';
    return bits;
}

// Does `call` throw std::invalid_argument?
template <typename Callable>
static bool rejects(Callable call) {
    try { call(); } catch (const std::invalid_argument&) { return true; }
    return false;
}

int main() {
    // ---- The constants, traced to the header and to what it cites ----------
    // The live FRepLayout of AoCAbilityComponent (design generator), as
    // the header's own comment lists it: 3 KnownAbilities, 6 RecordsToLoad.
    assert(AbilityComponentCodec::kKnownAbilities == 3);
    assert(AbilityComponentCodec::kRecordsToLoad == 6);
    // Guid, TypeId, Name -- three leaves per element, so element i owns
    // handles 3i+1 .. 3i+3.
    assert(AbilityComponentCodec::kRecordLeaves == 3);
    assert(AbilityComponentCodec::kMaxAbilities == 512);
    // "0x198cb7f1dd552cb7" is the value the header's comment writes out; the
    // decimal beside it is the same number.
    assert(AbilityComponentCodec::kAbilityTypeId == 1841048597116038327ULL);
    assert(AbilityComponentCodec::kAbilityTypeId == 0x198cb7f1dd552cb7ULL);
    assert(AbilityComponentCodec::kEffectTypeId == 3377240744094973029ULL);
    assert(AbilityComponentCodec::kEffectTypeId != AbilityComponentCodec::kAbilityTypeId);
    assert(AbilityComponentCodec::kAbilityHitTypeId == 0x32f75d59d9dba70dULL);
    assert(AbilityComponentCodec::kAbilityHitTypeId != AbilityComponentCodec::kAbilityTypeId);
    assert(AbilityComponentCodec::kAbilityHitTypeId != AbilityComponentCodec::kEffectTypeId);
    // Not the skill tree type the client refuses to use.
    assert(AbilityComponentCodec::kAbilityTypeId != 4146438674247114715ULL);

    // ---- DesignRecord: the default type is the ability type ---------------
    {
        const DesignRecord record;
        assert(record.guid == 0);
        assert(record.type_id == AbilityComponentCodec::kAbilityTypeId);
        const DesignRecord partial{0x7f};
        assert(partial.guid == 0x7f);
        assert(partial.type_id == AbilityComponentCodec::kAbilityTypeId);
    }

    // ---- ability_records: one record per ability, all ability-typed -------
    {
        const std::vector<uint64_t> abilities{0x5429e58582910003ULL, 0x5429e5a7e0470001ULL};
        const auto records = AbilityComponentCodec::ability_records(abilities);
        assert(records.size() == abilities.size());
        for (size_t i = 0; i < records.size(); ++i) {
            assert(records[i].guid == abilities[i]);
            assert(records[i].type_id == AbilityComponentCodec::kAbilityTypeId);
        }
        // Nothing is filtered and nothing is invented: no duplicates, no
        // sorting, no zero-guid rejection on this path.
        const auto same = AbilityComponentCodec::ability_records({7, 7});
        assert(same.size() == 2 && same[0].guid == 7u && same[1].guid == 7u);
        const auto zeroed = AbilityComponentCodec::ability_records({0});
        assert(zeroed.size() == 1 && zeroed[0].guid == 0 &&
               zeroed[0].type_id == AbilityComponentCodec::kAbilityTypeId);
        assert(AbilityComponentCodec::ability_records({}).empty());
    }

    // ---- append_records_to_load -------------------------------------------
    {
        // Empty: the handle, a zero count and the one terminator. Nothing
        // else -- no element stream, no second terminator.
        BunchWriter none;
        AbilityComponentCodec::append_records_to_load(none, {});
        assert(none.bit_pos() == 8 + 16 + 8);
        {
            size_t pos = 0;
            const size_t cap = cap_of(none);
            assert(ue5::read_sip(none.data(), cap, pos) == AbilityComponentCodec::kRecordsToLoad);
            assert(ue5::read_bits(none.data(), cap, pos, 16) == 0);
            assert(ue5::read_sip(none.data(), cap, pos) == 0);
            assert(pos == none.bit_pos());
        }

        // One element: leaves 1, 2, 3 and then the single array terminator.
        BunchWriter one;
        AbilityComponentCodec::append_records_to_load(one, {DesignRecord{0xabc}});
        assert(one.bit_pos() == 8 + 16 + (8 + 64) + (8 + 64) + (8 + 1 + 8) + 8);
        {
            size_t pos = 0;
            const size_t cap = cap_of(one);
            assert(ue5::read_sip(one.data(), cap, pos) == 6);
            assert(ue5::read_bits(one.data(), cap, pos, 16) == 1);
            assert(ue5::read_sip(one.data(), cap, pos) == 1);
            assert(ue5::read_bits(one.data(), cap, pos, 64) == 0xabc);
            assert(ue5::read_sip(one.data(), cap, pos) == 2);
            assert(ue5::read_bits(one.data(), cap, pos, 64) == AbilityComponentCodec::kAbilityTypeId);
            assert(ue5::read_sip(one.data(), cap, pos) == 3);
            assert(ue5::read_bits(one.data(), cap, pos, 1) == 1);  // hard FName
            assert(ue5::read_sip(one.data(), cap, pos) == 0);      // NAME_None
            assert(ue5::read_sip(one.data(), cap, pos) == 0);      // end of the array
            assert(pos == one.bit_pos());
        }

        // Three elements: the leaves run 1..9 with nothing between them --
        // no element index and no per-element terminator. An effect record
        // keeps its own type id, and a zero GUID is written, not refused.
        const std::vector<DesignRecord> three{DesignRecord{0x11, AbilityComponentCodec::kAbilityTypeId},
                                              DesignRecord{0x22, AbilityComponentCodec::kEffectTypeId},
                                              DesignRecord{0, 0}};
        BunchWriter many;
        AbilityComponentCodec::append_records_to_load(many, three);
        assert(many.bit_pos() == records_bits(three));
        {
            size_t pos = 0;
            const size_t cap = cap_of(many);
            assert(ue5::read_sip(many.data(), cap, pos) == 6);
            assert(ue5::read_bits(many.data(), cap, pos, 16) == 3);
            for (size_t i = 0; i < three.size(); ++i) {
                const uint64_t base = AbilityComponentCodec::kRecordLeaves * static_cast<uint64_t>(i);
                assert(ue5::read_sip(many.data(), cap, pos) == base + 1);
                assert(ue5::read_bits(many.data(), cap, pos, 64) == three[i].guid);
                assert(ue5::read_sip(many.data(), cap, pos) == base + 2);
                assert(ue5::read_bits(many.data(), cap, pos, 64) == three[i].type_id);
                assert(ue5::read_sip(many.data(), cap, pos) == base + 3);
                assert(ue5::read_bits(many.data(), cap, pos, 1) == 1);
                assert(ue5::read_sip(many.data(), cap, pos) == 0);
            }
            assert(ue5::read_sip(many.data(), cap, pos) == 0);
            assert(pos == many.bit_pos());
        }
        // The third element's last leaf handle is exactly kRecordLeaves*n: no
        // spare handle is burned and the count does not start at 2.
        {
            const std::vector<DesignRecord> nine(9, DesignRecord{1});
            BunchWriter wide;
            AbilityComponentCodec::append_records_to_load(wide, nine);
            assert(wide.bit_pos() == records_bits(nine));
            size_t pos = 0;
            const size_t cap = cap_of(wide);
            assert(ue5::read_sip(wide.data(), cap, pos) == 6);
            assert(ue5::read_bits(wide.data(), cap, pos, 16) == 9);
            for (size_t i = 0; i < nine.size(); ++i) {
                assert(ue5::read_sip(wide.data(), cap, pos) == 3 * i + 1);
                assert(ue5::read_bits(wide.data(), cap, pos, 64) == 1);
                assert(ue5::read_sip(wide.data(), cap, pos) == 3 * i + 2);
                assert(ue5::read_bits(wide.data(), cap, pos, 64) == AbilityComponentCodec::kAbilityTypeId);
                assert(ue5::read_sip(wide.data(), cap, pos) == 3 * i + 3);
                assert(ue5::read_bits(wide.data(), cap, pos, 1) == 1);
                assert(ue5::read_sip(wide.data(), cap, pos) == 0);
            }
            assert(ue5::read_sip(wide.data(), cap, pos) == 0);
            assert(pos == wide.bit_pos());
        }

        // It appends: whatever was already in the writer survives, byte for
        // byte, and the array starts after it.
        BunchWriter seeded;
        seeded.write_bit(1);
        seeded.write_uint32(0xdeadbeefu);
        const std::string head = bits_of(seeded);
        AbilityComponentCodec::append_records_to_load(seeded, {DesignRecord{5}});
        const std::string whole = bits_of(seeded);
        assert(whole.compare(0, head.size(), head) == 0);
        assert(whole.size() == head.size() + records_bits({DesignRecord{5}}));
        {
            size_t pos = head.size();
            const size_t cap = cap_of(seeded);
            assert(ue5::read_sip(seeded.data(), cap, pos) == 6);
            assert(ue5::read_bits(seeded.data(), cap, pos, 16) == 1);
        }
    }

    // ---- known_abilities_properties ---------------------------------------
    const std::vector<uint64_t> abilities{0x5429e58582910003ULL, 0x5429e5a7e0470001ULL};
    {
        const auto properties = AbilityComponentCodec::known_abilities_properties(abilities);
        assert(properties.bit_pos() == 185);  // 1 + 8 + 16 + 2*(8 + 64) + 8 + 8
        assert(properties.bit_pos() == known_abilities_bits(abilities));
        size_t pos = 0;
        const size_t cap = cap_of(properties);
        assert(ue5::read_bits(properties.data(), cap, pos, 1) == 0);  // checksums off
        assert(ue5::read_sip(properties.data(), cap, pos) == AbilityComponentCodec::kKnownAbilities);
        assert(ue5::read_bits(properties.data(), cap, pos, 16) == 2);
        for (size_t i = 0; i < abilities.size(); ++i) {
            assert(ue5::read_sip(properties.data(), cap, pos) == i + 1);
            assert(ue5::read_bits(properties.data(), cap, pos, 64) == abilities[i]);
        }
        assert(ue5::read_sip(properties.data(), cap, pos) == 0);  // end of the array
        assert(ue5::read_sip(properties.data(), cap, pos) == 0);  // end of the handles
        assert(pos == properties.bit_pos());

        // An empty list clears the array: 1 + 8 + 16 + 8 + 8, and the two
        // terminators are still both there.
        const auto cleared = AbilityComponentCodec::known_abilities_properties({});
        assert(cleared.bit_pos() == 41);
        {
            size_t empty_pos = 0;
            const size_t empty_cap = cap_of(cleared);
            assert(ue5::read_bits(cleared.data(), empty_cap, empty_pos, 1) == 0);
            assert(ue5::read_sip(cleared.data(), empty_cap, empty_pos) == 3);
            assert(ue5::read_bits(cleared.data(), empty_cap, empty_pos, 16) == 0);
            assert(ue5::read_sip(cleared.data(), empty_cap, empty_pos) == 0);
            assert(ue5::read_sip(cleared.data(), empty_cap, empty_pos) == 0);
            assert(empty_pos == cleared.bit_pos());
        }
        // One ability is not two: the count and the stream both shrink.
        {
            const auto single = AbilityComponentCodec::known_abilities_properties({0x5a5a5a5aULL});
            assert(single.bit_pos() == 1 + 8 + 16 + 8 + 64 + 8 + 8);
            size_t p = 0;
            const size_t c = cap_of(single);
            // Bit 0 is known_abilities_properties' own "checksums disabled"
            // bit, so the handle SIP starts at bit 1 -- the same offset the
            // two-ability and kMaxAbilities readers above use.
            assert(ue5::read_bits(single.data(), c, p, 1) == 0);
            assert(ue5::read_sip(single.data(), c, p) == 3);
            assert(ue5::read_bits(single.data(), c, p, 16) == 1);
            assert(ue5::read_sip(single.data(), c, p) == 1);
            assert(ue5::read_bits(single.data(), c, p, 64) == 0x5a5a5a5aULL);
            assert(ue5::read_sip(single.data(), c, p) == 0);
            assert(ue5::read_sip(single.data(), c, p) == 0);
            assert(p == single.bit_pos());
        }
        // Every 64-bit GUID survives, top bit included.
        {
            const std::vector<uint64_t> edges{~uint64_t{0}, uint64_t{1}, 0x8000000000000000ULL};
            const auto stream = AbilityComponentCodec::known_abilities_properties(edges);
            assert(stream.bit_pos() == known_abilities_bits(edges));
            size_t p = 1;
            const size_t c = cap_of(stream);
            assert(ue5::read_sip(stream.data(), c, p) == 3);
            assert(ue5::read_bits(stream.data(), c, p, 16) == 3);
            for (size_t i = 0; i < edges.size(); ++i) {
                assert(ue5::read_sip(stream.data(), c, p) == i + 1);
                assert(ue5::read_bits(stream.data(), c, p, 64) == edges[i]);
            }
            assert(ue5::read_sip(stream.data(), c, p) == 0);
            assert(ue5::read_sip(stream.data(), c, p) == 0);
            assert(p == stream.bit_pos());
        }
    }

    // ---- the kMaxAbilities edge, from both sides --------------------------
    {
        std::vector<uint64_t> at_limit(AbilityComponentCodec::kMaxAbilities);
        for (size_t i = 0; i < at_limit.size(); ++i) at_limit[i] = 0x1000 + i;
        // Exactly kMaxAbilities is allowed: the test is `>`, not `>=`.
        const auto full = AbilityComponentCodec::known_abilities_properties(at_limit);
        assert(full.bit_pos() == 39985);
        assert(full.bit_pos() == known_abilities_bits(at_limit));
        {
            size_t pos = 0;
            const size_t cap = cap_of(full);
            assert(ue5::read_bits(full.data(), cap, pos, 1) == 0);
            assert(ue5::read_sip(full.data(), cap, pos) == 3);
            assert(ue5::read_bits(full.data(), cap, pos, 16) == AbilityComponentCodec::kMaxAbilities);
            for (size_t i = 0; i < at_limit.size(); ++i) {
                // 128 is the first handle that needs a second SIP byte, so
                // the loop crosses the varint width boundary at i == 127.
                assert(ue5::read_sip(full.data(), cap, pos) == i + 1);
                assert(ue5::read_bits(full.data(), cap, pos, 64) == at_limit[i]);
            }
            assert(ue5::read_sip(full.data(), cap, pos) == 0);
            assert(ue5::read_sip(full.data(), cap, pos) == 0);
            assert(pos == full.bit_pos());
        }
        // One more than the limit is refused, before anything is written.
        at_limit.push_back(0x2000);
        assert(rejects([&] { AbilityComponentCodec::known_abilities_properties(at_limit); }));
        // The same limit, on the two-array overload.
        std::vector<uint64_t> at_limit_two(AbilityComponentCodec::kMaxAbilities, 7);
        assert(!rejects([&] { AbilityComponentCodec::abilities_properties(at_limit_two); }));
        at_limit_two.push_back(7);
        assert(rejects([&] { AbilityComponentCodec::abilities_properties(at_limit_two); }));
        // The records-to-load paths carry no limit of their own: 513 records
        // are written, not refused.
        const std::vector<uint64_t> many(AbilityComponentCodec::kMaxAbilities + 1, 9);
        const auto records = AbilityComponentCodec::records_to_load_properties(many);
        assert(records.bit_pos() == 1 + records_bits(AbilityComponentCodec::ability_records(many)) + 8);
    }

    // ---- a zero GUID is refused on both known-abilities paths --------------
    {
        assert(rejects([] { AbilityComponentCodec::known_abilities_properties({0}); }));
        assert(rejects([] { AbilityComponentCodec::known_abilities_properties({0x11, 0}); }));
        assert(rejects([] { AbilityComponentCodec::known_abilities_properties({0x11, 0x22, 0x33, 0}); }));
        assert(rejects([] { AbilityComponentCodec::abilities_properties({0x11, 0}); }));
        // The valid neighbours of zero are accepted: 1 is fine, and so is the
        // maximum uint64.
        assert(!rejects([] { AbilityComponentCodec::known_abilities_properties({1, ~uint64_t{0}}); }));
    }

    // ---- records_to_load_properties: the array on its own -----------------
    const auto records_properties = AbilityComponentCodec::records_to_load_properties(abilities);
    {
        const auto records = AbilityComponentCodec::ability_records(abilities);
        assert(records_properties.bit_pos() == 1 + records_bits(records) + 8);
        size_t pos = 0;
        const size_t cap = cap_of(records_properties);
        assert(ue5::read_bits(records_properties.data(), cap, pos, 1) == 0);
        assert(ue5::read_sip(records_properties.data(), cap, pos) == 6);
        assert(ue5::read_bits(records_properties.data(), cap, pos, 16) == 2);
        for (size_t i = 0; i < abilities.size(); ++i) {
            const uint64_t base = AbilityComponentCodec::kRecordLeaves * static_cast<uint64_t>(i);
            assert(ue5::read_sip(records_properties.data(), cap, pos) == base + 1);
            assert(ue5::read_bits(records_properties.data(), cap, pos, 64) == abilities[i]);
            assert(ue5::read_sip(records_properties.data(), cap, pos) == base + 2);
            assert(ue5::read_bits(records_properties.data(), cap, pos, 64) == AbilityComponentCodec::kAbilityTypeId);
            assert(ue5::read_sip(records_properties.data(), cap, pos) == base + 3);
            assert(ue5::read_bits(records_properties.data(), cap, pos, 1) == 1);
            assert(ue5::read_sip(records_properties.data(), cap, pos) == 0);
        }
        assert(ue5::read_sip(records_properties.data(), cap, pos) == 0);
        assert(ue5::read_sip(records_properties.data(), cap, pos) == 0);
        assert(pos == records_properties.bit_pos());

        // Empty: the stream is the handle, a zero count and two terminators.
        const auto empty = AbilityComponentCodec::records_to_load_properties({});
        assert(empty.bit_pos() == 41);
        assert(bits_of(AbilityComponentCodec::design_records_to_load_properties({})) == bits_of(empty));
        {
            size_t p = 0;
            const size_t c = cap_of(empty);
            assert(ue5::read_bits(empty.data(), c, p, 1) == 0);
            assert(ue5::read_sip(empty.data(), c, p) == 6);
            assert(ue5::read_bits(empty.data(), c, p, 16) == 0);
            assert(ue5::read_sip(empty.data(), c, p) == 0);
            assert(ue5::read_sip(empty.data(), c, p) == 0);
            assert(p == empty.bit_pos());
        }
        // Typed DesignRecord overload preserves mixed Ability + AbilityHit record types
        // (e.g. Firebrand's ElderDragon_Fire_FlameBarrage_FXPDisplay_Hit).
        {
            const std::vector<DesignRecord> mixed{
                DesignRecord{0x5429e6339ff60082ULL, AbilityComponentCodec::kAbilityTypeId},
                DesignRecord{0x5429e650cf40054aULL, AbilityComponentCodec::kAbilityHitTypeId},
            };
            const auto mixed_props = AbilityComponentCodec::design_records_to_load_properties(mixed);
            assert(mixed_props.bit_pos() == 1 + records_bits(mixed) + 8);
            size_t p = 0;
            const size_t c = cap_of(mixed_props);
            assert(ue5::read_bits(mixed_props.data(), c, p, 1) == 0);
            assert(ue5::read_sip(mixed_props.data(), c, p) == 6);
            assert(ue5::read_bits(mixed_props.data(), c, p, 16) == 2);
            for (size_t i = 0; i < mixed.size(); ++i) {
                const uint64_t base = AbilityComponentCodec::kRecordLeaves * static_cast<uint64_t>(i);
                assert(ue5::read_sip(mixed_props.data(), c, p) == base + 1);
                assert(ue5::read_bits(mixed_props.data(), c, p, 64) == mixed[i].guid);
                assert(ue5::read_sip(mixed_props.data(), c, p) == base + 2);
                assert(ue5::read_bits(mixed_props.data(), c, p, 64) == mixed[i].type_id);
                assert(ue5::read_sip(mixed_props.data(), c, p) == base + 3);
                assert(ue5::read_bits(mixed_props.data(), c, p, 1) == 1);
                assert(ue5::read_sip(mixed_props.data(), c, p) == 0);
            }
            assert(ue5::read_sip(mixed_props.data(), c, p) == 0);
            assert(ue5::read_sip(mixed_props.data(), c, p) == 0);
            assert(p == mixed_props.bit_pos());

            const aoc::protocol::emit::FIntrepidNetworkGUID comp{0x440010ULL, 12, 34};
            const auto mixed_block = AbilityComponentCodec::design_records_to_load_block_at(comp, mixed);
            assert(mixed_block.bit_pos() == 2 + 128 + 1 + sip_width(mixed_props.bit_pos()) + mixed_props.bit_pos());
        }
        // Nothing here refuses a zero GUID: only the KnownAbilities writers
        // do, and a record with a zero GUID would still carry three handles.
        const auto with_zero = AbilityComponentCodec::records_to_load_properties({0});
        assert(with_zero.bit_pos() == 1 + records_bits({DesignRecord{0}}) + 8);
    }

    // ---- abilities_properties: handle 3 then handle 6 in one stream --------
    {
        const auto both = AbilityComponentCodec::abilities_properties(abilities);
        const auto records = AbilityComponentCodec::ability_records(abilities);
        assert(both.bit_pos() == known_prefix_bits(abilities) + records_bits(records) + 8);
        size_t pos = 0;
        const size_t cap = cap_of(both);
        assert(ue5::read_bits(both.data(), cap, pos, 1) == 0);
        assert(ue5::read_sip(both.data(), cap, pos) == 3);   // ascending: 3 before 6
        assert(ue5::read_bits(both.data(), cap, pos, 16) == 2);
        for (size_t i = 0; i < abilities.size(); ++i) {
            assert(ue5::read_sip(both.data(), cap, pos) == i + 1);
            assert(ue5::read_bits(both.data(), cap, pos, 64) == abilities[i]);
        }
        assert(ue5::read_sip(both.data(), cap, pos) == 0);
        assert(ue5::read_sip(both.data(), cap, pos) == 6);
        assert(ue5::read_bits(both.data(), cap, pos, 16) == 2);
        for (size_t i = 0; i < abilities.size(); ++i) {
            const uint64_t base = AbilityComponentCodec::kRecordLeaves * static_cast<uint64_t>(i);
            assert(ue5::read_sip(both.data(), cap, pos) == base + 1);
            assert(ue5::read_bits(both.data(), cap, pos, 64) == abilities[i]);
            assert(ue5::read_sip(both.data(), cap, pos) == base + 2);
            assert(ue5::read_bits(both.data(), cap, pos, 64) == AbilityComponentCodec::kAbilityTypeId);
            assert(ue5::read_sip(both.data(), cap, pos) == base + 3);
            assert(ue5::read_bits(both.data(), cap, pos, 1) == 1);
            assert(ue5::read_sip(both.data(), cap, pos) == 0);
        }
        assert(ue5::read_sip(both.data(), cap, pos) == 0);
        assert(ue5::read_sip(both.data(), cap, pos) == 0);
        assert(pos == both.bit_pos());

        // Both empty: handle 3 with a zero count, then handle 6 with a zero
        // count, and two terminators per array plus the closing one --
        // 1 + 8 + 16 + 8 + 8 + 16 + 8 + 8.
        const auto none = AbilityComponentCodec::abilities_properties({});
        assert(none.bit_pos() == 73);
        {
            size_t p = 0;
            const size_t c = cap_of(none);
            assert(ue5::read_bits(none.data(), c, p, 1) == 0);
            assert(ue5::read_sip(none.data(), c, p) == 3);
            assert(ue5::read_bits(none.data(), c, p, 16) == 0);
            assert(ue5::read_sip(none.data(), c, p) == 0);
            assert(ue5::read_sip(none.data(), c, p) == 6);
            assert(ue5::read_bits(none.data(), c, p, 16) == 0);
            assert(ue5::read_sip(none.data(), c, p) == 0);
            assert(ue5::read_sip(none.data(), c, p) == 0);
            assert(p == none.bit_pos());
        }

        // The KnownAbilities half is exactly the prefix of this stream: it
        // is known_abilities_properties without its closing "end of changed
        // handles". What follows is records_to_load_properties of the same
        // abilities from its second bit onward -- the array the second handle
        // carries is that call verbatim, minus its own checksum bit, which
        // the combined stream already spent at bit 0.
        const std::string known_prefix = bits_of(AbilityComponentCodec::known_abilities_properties(abilities));
        const std::string combined = bits_of(both);
        const std::string tail = bits_of(AbilityComponentCodec::records_to_load_properties(abilities));
        assert(known_prefix.size() == known_prefix_bits(abilities) + 8);
        assert(tail.size() == 1 + records_bits(records) + 8);
        assert(tail[0] == '0');   // records_to_load_properties' checksum bit
        assert(combined.size() == known_prefix.size() - 8 + tail.size() - 1);
        assert(combined.compare(0, known_prefix.size() - 8, known_prefix, 0, known_prefix.size() - 8) == 0);
        assert(combined == known_prefix.substr(0, known_prefix.size() - 8) + tail.substr(1));
        assert(combined.compare(known_prefix.size() - 8, tail.size() - 1, tail, 1) == 0);

        // The extra records land after the ability records, so the first
        // extra element owns handles 3n+1 .. 3n+3 with n the ability count,
        // and the KnownAbilities half does not move.
        const std::vector<DesignRecord> extra{DesignRecord{0xee, AbilityComponentCodec::kEffectTypeId},
                                              DesignRecord{0xff, 0x1234}};
        const auto with_extra = AbilityComponentCodec::abilities_properties(abilities, extra);
        std::vector<DesignRecord> all = records;
        all.insert(all.end(), extra.begin(), extra.end());
        assert(with_extra.bit_pos() == known_prefix_bits(abilities) + records_bits(all) + 8);
        {
            size_t p = 1;
            const size_t c = cap_of(with_extra);
            assert(ue5::read_sip(with_extra.data(), c, p) == 3);
            assert(ue5::read_bits(with_extra.data(), c, p, 16) == 2);
            for (size_t i = 0; i < abilities.size(); ++i) {
                assert(ue5::read_sip(with_extra.data(), c, p) == i + 1);
                assert(ue5::read_bits(with_extra.data(), c, p, 64) == abilities[i]);
            }
            assert(ue5::read_sip(with_extra.data(), c, p) == 0);
            assert(ue5::read_sip(with_extra.data(), c, p) == 6);
            assert(ue5::read_bits(with_extra.data(), c, p, 16) == 4);
            for (size_t i = 0; i < all.size(); ++i) {
                const uint64_t base = AbilityComponentCodec::kRecordLeaves * static_cast<uint64_t>(i);
                assert(ue5::read_sip(with_extra.data(), c, p) == base + 1);
                assert(ue5::read_bits(with_extra.data(), c, p, 64) == all[i].guid);
                assert(ue5::read_sip(with_extra.data(), c, p) == base + 2);
                assert(ue5::read_bits(with_extra.data(), c, p, 64) == all[i].type_id);
                assert(ue5::read_sip(with_extra.data(), c, p) == base + 3);
                assert(ue5::read_bits(with_extra.data(), c, p, 1) == 1);
                assert(ue5::read_sip(with_extra.data(), c, p) == 0);
            }
            // The two ability records keep the ability type; only the extras
            // brought their own.
            assert(all[0].type_id == AbilityComponentCodec::kAbilityTypeId);
            assert(all[1].type_id == AbilityComponentCodec::kAbilityTypeId);
            assert(all[2].type_id == AbilityComponentCodec::kEffectTypeId);
            assert(all[3].type_id == 0x1234);
            assert(ue5::read_sip(with_extra.data(), c, p) == 0);
            assert(ue5::read_sip(with_extra.data(), c, p) == 0);
            assert(p == with_extra.bit_pos());
        }
        // Passing an empty extra list is the same stream as the default.
        assert(AbilityComponentCodec::abilities_properties(abilities, {}).bit_pos() == both.bit_pos());
        assert(bits_of(AbilityComponentCodec::abilities_properties(abilities, {})) == bits_of(both));
    }

    // ---- the subobject block header ---------------------------------------
    // write_subobject_rep_layout_block: [1][0][u64 ObjectId][u32 ServerId]
    // [u32 Randomizer][1][SIP payload bits][payload].
    {
        const uint64_t component_guid = 0x1000020ULL;
        const auto properties = AbilityComponentCodec::known_abilities_properties(abilities);
        const auto block = AbilityComponentCodec::known_abilities_block(component_guid, abilities);
        assert(block.bit_pos() == 2 + 128 + 1 + sip_width(properties.bit_pos()) + properties.bit_pos());
        assert(block.bit_pos() == 2 + 128 + 1 + 16 + properties.bit_pos());  // 185 bits -> 2 SIP bytes
        size_t pos = 0;
        const size_t cap = cap_of(block);
        assert(ue5::read_bits(block.data(), cap, pos, 1) == 1);  // a rep layout stream
        assert(ue5::read_bits(block.data(), cap, pos, 1) == 0);  // addressed to a subobject
        const auto guid = aoc::protocol::emit::read_intrepid_guid(block.data(), cap, pos);
        assert(guid.ObjectId == component_guid);
        assert(guid.ServerId == 0);
        assert(guid.Randomizer == 0);
        assert(guid.is_valid() && !guid.is_default());
        assert(ue5::read_bits(block.data(), cap, pos, 1) == 1);  // stably named
        const auto payload_bits = ue5::read_sip(block.data(), cap, pos);
        assert(payload_bits == properties.bit_pos());
        const size_t payload_start = pos;
        for (size_t k = 0; k < properties.bit_pos(); ++k) {
            const size_t here = payload_start + k;
            const size_t there = k;
            assert(ue5::read_bits_at(block.data(), cap, here, 1) ==
                   ue5::read_bits_at(properties.data(), cap_of(properties), there, 1));
        }
        pos = payload_start + properties.bit_pos();
        assert(pos == block.bit_pos());
    }

    // ---- all four block entry points, and the GUID-zero limit -------------
    {
        const uint64_t component_guid = 0xdeadbeef01234567ULL;
        const auto known = AbilityComponentCodec::known_abilities_block(component_guid, abilities);
        const auto two_arg = AbilityComponentCodec::records_to_load_block(component_guid, abilities);
        const auto three_arg = AbilityComponentCodec::records_to_load_block(component_guid, abilities, {});
        const auto both_block = AbilityComponentCodec::abilities_block(component_guid, abilities);

        // The payload of each block is the matching property stream, verbatim,
        // and each block's header names the component GUID it was handed.
        const auto decode_payload = [](const BunchWriter& block, uint64_t expect_guid, size_t* out_bits) -> std::string {
            size_t pos = 0;
            const size_t cap = cap_of(block);
            assert(ue5::read_bits(block.data(), cap, pos, 1) == 1);
            assert(ue5::read_bits(block.data(), cap, pos, 1) == 0);
            const auto guid = aoc::protocol::emit::read_intrepid_guid(block.data(), cap, pos);
            assert(guid.ObjectId == expect_guid);
            assert(guid.ServerId == 0 && guid.Randomizer == 0);
            assert(ue5::read_bits(block.data(), cap, pos, 1) == 1);
            const auto bits = ue5::read_sip(block.data(), cap, pos);
            const size_t start = pos;
            assert(pos + bits == block.bit_pos());
            std::string payload;
            for (size_t k = 0; k < bits; ++k)
                payload += ((block.data()[(start + k) / 8] >> ((start + k) % 8)) & 1) ? '1' : '0';
            if (out_bits) *out_bits = static_cast<size_t>(bits);
            return payload;
        };

        size_t known_bits = 0, two_bits = 0, three_bits = 0, both_bits = 0;
        const std::string known_payload = decode_payload(known, component_guid, &known_bits);
        const std::string two_payload = decode_payload(two_arg, component_guid, &two_bits);
        const std::string three_payload = decode_payload(three_arg, component_guid, &three_bits);
        const std::string both_payload = decode_payload(both_block, component_guid, &both_bits);
        assert(known.bit_pos() == 2 + 128 + 1 + sip_width(known_bits) + known_bits);
        assert(two_arg.bit_pos() == 2 + 128 + 1 + sip_width(two_bits) + two_bits);
        assert(three_arg.bit_pos() == 2 + 128 + 1 + sip_width(three_bits) + three_bits);
        assert(both_block.bit_pos() == 2 + 128 + 1 + sip_width(both_bits) + both_bits);

        assert(known_payload == bits_of(AbilityComponentCodec::known_abilities_properties(abilities)));
        assert(two_payload == bits_of(AbilityComponentCodec::records_to_load_properties(abilities)));
        assert(three_payload == two_payload);
        assert(three_bits == two_bits);
        assert(both_payload == bits_of(AbilityComponentCodec::abilities_properties(abilities)));
        assert(known_bits < two_bits && two_bits < both_bits);
        assert(three_arg.bit_pos() == two_arg.bit_pos());

        // An empty ability list still produces a well-formed block: the
        // payload is 41 bits, one SIP byte of size, so the block is 2 + 128
        // + 1 + 8 + 41.
        const auto empty_block = AbilityComponentCodec::known_abilities_block(7, {});
        assert(empty_block.bit_pos() == 2 + 128 + 1 + 8 + 41);
        assert(decode_payload(empty_block, 7, nullptr) == bits_of(AbilityComponentCodec::known_abilities_properties({})));

        // A component GUID of zero is refused by every entry point that goes
        // through subobject_block, and the exception escapes unchanged.
        assert(rejects([&] { AbilityComponentCodec::known_abilities_block(0, abilities); }));
        assert(rejects([&] { AbilityComponentCodec::records_to_load_block(0, abilities); }));
        assert(rejects([&] { AbilityComponentCodec::records_to_load_block(0, abilities, {}); }));
        assert(rejects([&] { AbilityComponentCodec::abilities_block(0, abilities); }));
        assert(rejects([&] { AbilityComponentCodec::abilities_block(0, abilities, {DesignRecord{1}}); }));
        // One is the smallest GUID that is accepted.
        assert(!rejects([&] { AbilityComponentCodec::known_abilities_block(1, {}); }));
        // The GUID-zero limit is checked after the abilities are written, so
        // an invalid ability is still refused on the zero-GUID path.
        assert(rejects([&] { AbilityComponentCodec::known_abilities_block(0, {0}); }));
    }

    // ---- records_to_load_block with effects appended ----------------------
    {
        const uint64_t component_guid = 0x2000030ULL;
        const std::vector<uint64_t> effects{0x0d982bf662f617afULL, 0x0d982bf662f617b0ULL};
        const auto block = AbilityComponentCodec::records_to_load_block(component_guid, abilities, effects);

        std::vector<DesignRecord> all = AbilityComponentCodec::ability_records(abilities);
        all.push_back(DesignRecord{0x0d982bf662f617afULL, AbilityComponentCodec::kEffectTypeId});
        all.push_back(DesignRecord{0x0d982bf662f617b0ULL, AbilityComponentCodec::kEffectTypeId});

        size_t pos = 0;
        const size_t cap = cap_of(block);
        assert(ue5::read_bits(block.data(), cap, pos, 1) == 1);
        assert(ue5::read_bits(block.data(), cap, pos, 1) == 0);
        const auto guid = aoc::protocol::emit::read_intrepid_guid(block.data(), cap, pos);
        assert(guid.ObjectId == component_guid && guid.ServerId == 0 && guid.Randomizer == 0);
        assert(ue5::read_bits(block.data(), cap, pos, 1) == 1);
        const auto payload_bits = ue5::read_sip(block.data(), cap, pos);
        assert(payload_bits == 1 + records_bits(all) + 8);
        assert(pos + payload_bits == block.bit_pos());
        assert(block.bit_pos() == 2 + 128 + 1 + sip_width(payload_bits) + payload_bits);

        assert(ue5::read_bits(block.data(), cap, pos, 1) == 0);  // checksums off
        assert(ue5::read_sip(block.data(), cap, pos) == 6);
        assert(ue5::read_bits(block.data(), cap, pos, 16) == 4);
        for (size_t i = 0; i < all.size(); ++i) {
            const uint64_t base = AbilityComponentCodec::kRecordLeaves * static_cast<uint64_t>(i);
            assert(ue5::read_sip(block.data(), cap, pos) == base + 1);
            assert(ue5::read_bits(block.data(), cap, pos, 64) == all[i].guid);
            assert(ue5::read_sip(block.data(), cap, pos) == base + 2);
            assert(ue5::read_bits(block.data(), cap, pos, 64) == all[i].type_id);
            assert(ue5::read_sip(block.data(), cap, pos) == base + 3);
            assert(ue5::read_bits(block.data(), cap, pos, 1) == 1);
            assert(ue5::read_sip(block.data(), cap, pos) == 0);
        }
        // The effects come after the abilities and are typed as effects; the
        // abilities keep the ability type. (The comment above records that
        // retail only ever sends ability records here -- 0x0d982bf662f617af
        // is the projectile type the header names, not one this codec emits
        // for abilities.)
        assert(all[0].type_id == AbilityComponentCodec::kAbilityTypeId);
        assert(all[1].type_id == AbilityComponentCodec::kAbilityTypeId);
        assert(all[2].type_id == AbilityComponentCodec::kEffectTypeId);
        assert(all[3].type_id == AbilityComponentCodec::kEffectTypeId);
        assert(ue5::read_sip(block.data(), cap, pos) == 0);
        assert(ue5::read_sip(block.data(), cap, pos) == 0);
        assert(pos == block.bit_pos());

        // No effects is the two-argument overload's stream exactly.
        const auto without = AbilityComponentCodec::records_to_load_block(component_guid, abilities, {});
        assert(without.bit_pos() == AbilityComponentCodec::records_to_load_block(component_guid, abilities).bit_pos());
        assert(bits_of(without) == bits_of(AbilityComponentCodec::records_to_load_block(component_guid, abilities)));
        // An empty effect list with no abilities at all is 1 + 8 + 16 + 8 + 8.
        const auto bare = AbilityComponentCodec::records_to_load_block(component_guid, {}, {});
        assert(bare.bit_pos() == 2 + 128 + 1 + 8 + 41);
    }

    // ---- abilities_block forwards its extra records -----------------------
    {
        const uint64_t component_guid = 0x3000040ULL;
        const std::vector<DesignRecord> extra{DesignRecord{0xabcd, AbilityComponentCodec::kEffectTypeId}};
        const auto block = AbilityComponentCodec::abilities_block(component_guid, abilities, extra);
        const auto properties = AbilityComponentCodec::abilities_properties(abilities, extra);
        assert(block.bit_pos() == 2 + 128 + 1 + sip_width(properties.bit_pos()) + properties.bit_pos());
        size_t pos = 2 + 128 + 1;
        const size_t cap = cap_of(block);
        assert(ue5::read_sip(block.data(), cap, pos) == properties.bit_pos());
        const size_t start = pos;
        for (size_t k = 0; k < properties.bit_pos(); ++k)
            assert(ue5::read_bits_at(block.data(), cap, start + k, 1) ==
                   ue5::read_bits_at(properties.data(), cap_of(properties), k, 1));
        assert(start + properties.bit_pos() == block.bit_pos());
    }

    std::cout << "test_ability_component_codec: ok\n";
    return 0;
}
