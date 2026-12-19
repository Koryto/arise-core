// NPC appearance codec: replicates modular body records, outfits, and definition GUIDs.
#include "protocol/emit/npc_appearance_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>
#undef NDEBUG
#include <cassert>

using aoc::protocol::emit::NpcAppearanceCodec;
using aoc::protocol::emit::AppearanceReplicationCodec;
using aoc::world::AppearanceEntry;

int main() {
    // Constants: handle 9 for appearance id, handle 12 for definition guid, handle 3 for gear
    assert(NpcAppearanceCodec::kAppearanceGuid == 9);
    assert(NpcAppearanceCodec::kDefinitionGuid == 12);
    assert(AppearanceReplicationCodec::kAppearanceIds == 3);

    // Guard_Soldier_C NPCAppearanceRecordId from Blueprint (docs/re/npc-appearance.md:13)
    const uint64_t record = 6064631283817788105ULL;
    // PopulationAssetRecord asset_guid from population data (src/tests/test_npc_appearance.cpp:52)
    const uint64_t definition = 6064632156894134923ULL;

    // Bare appearance: default definition_guid=0, empty gear, default handle=kAppearanceGuid
    const auto bare = NpcAppearanceCodec::properties(record);
    // Bare bitstream length: 1 checksum bit + 8 handle bits (SIP 9) + 64 guid bits + 8 term bits (SIP 0)
    assert(bare.bit_pos() == 1 + 8 + 64 + 8);
    assert(bare.bit_pos() == 81);

    const auto* bare_data = bare.data();
    const size_t bare_len = bare.byte_size() + 1;
    size_t bare_at = 0;
    // Checksum bit is disabled (0)
    assert(ue5::read_bits(bare_data, bare_len, bare_at, 1) == 0);
    // Appearance handle matches kAppearanceGuid (9)
    assert(ue5::read_sip(bare_data, bare_len, bare_at) == NpcAppearanceCodec::kAppearanceGuid);
    // Record GUID matches input
    assert(ue5::read_bits(bare_data, bare_len, bare_at, 64) == record);
    // Property stream terminator is 0
    assert(ue5::read_sip(bare_data, bare_len, bare_at) == 0);
    // Read position exactly equals writer bit_pos()
    assert(bare_at == bare.bit_pos());

    // Appearance with definition GUID: non-zero definition_guid adds handle 12 and 64-bit GUID
    const auto with_def = NpcAppearanceCodec::properties(record, definition);
    // Definition adds 8 bits (SIP 12) + 64 bits (uint64) = 72 bits to the bare stream
    assert(with_def.bit_pos() == bare.bit_pos() + 72);
    assert(with_def.bit_pos() == 153);

    const auto* def_data = with_def.data();
    const size_t def_len = with_def.byte_size() + 1;
    size_t def_at = 0;
    // Stream framing and appearance record precede definition
    assert(ue5::read_bits(def_data, def_len, def_at, 1) == 0);
    assert(ue5::read_sip(def_data, def_len, def_at) == 9);
    assert(ue5::read_bits(def_data, def_len, def_at, 64) == record);
    // Definition handle matches kDefinitionGuid (12)
    assert(ue5::read_sip(def_data, def_len, def_at) == NpcAppearanceCodec::kDefinitionGuid);
    // Definition GUID matches input
    assert(ue5::read_bits(def_data, def_len, def_at, 64) == definition);
    // Stream terminator and end-of-stream alignment
    assert(ue5::read_sip(def_data, def_len, def_at) == 0);
    assert(def_at == with_def.bit_pos());

    // Minimal non-zero definition GUID boundary: definition_guid=1 emits definition field
    {
        const auto def_one = NpcAppearanceCodec::properties(record, 1);
        assert(def_one.bit_pos() == 153);
        const auto* d = def_one.data();
        const size_t l = def_one.byte_size() + 1;
        size_t at = 1 + 8 + 64; // skip checksum, handle 9, and record guid
        assert(ue5::read_sip(d, l, at) == 12);
        assert(ue5::read_bits(d, l, at, 64) == 1);
        assert(ue5::read_sip(d, l, at) == 0);
        assert(at == def_one.bit_pos());
    }

    // Zero definition GUID boundary: definition_guid=0 completely omits definition field
    {
        const auto def_zero = NpcAppearanceCodec::properties(record, 0);
        assert(def_zero.bit_pos() == bare.bit_pos());
        assert(std::memcmp(def_zero.data(), bare.data(), bare.byte_size()) == 0);
    }

    // Custom handle: alternate candidate 10 from candidate reasoning (docs/re/npc-appearance.md:94)
    {
        const uint32_t alt_handle = 10;
        const auto out_alt = NpcAppearanceCodec::properties(record, 0, std::vector<AppearanceEntry>{}, alt_handle);
        assert(out_alt.bit_pos() == 81);
        const auto* d = out_alt.data();
        const size_t l = out_alt.byte_size() + 1;
        size_t at = 0;
        assert(ue5::read_bits(d, l, at, 1) == 0);
        // Custom handle 10 is emitted instead of default 9
        assert(ue5::read_sip(d, l, at) == alt_handle);
        assert(ue5::read_bits(d, l, at, 64) == record);
        assert(ue5::read_sip(d, l, at) == 0);
        assert(at == out_alt.bit_pos());
        // Payload differs from default handle 9
        assert(std::memcmp(out_alt.data(), bare.data(), bare.byte_size()) != 0);
    }

    // Custom handle: multi-byte varint handle 130 (requires 2 bytes in SIP)
    {
        const uint32_t wide_handle = 130;
        const auto out_wide = NpcAppearanceCodec::properties(record, 0, std::vector<AppearanceEntry>{}, wide_handle);
        // 1 checksum + 16 handle (SIP 130 is 2 bytes) + 64 guid + 8 term = 89 bits
        assert(out_wide.bit_pos() == 1 + 16 + 64 + 8);
        assert(out_wide.bit_pos() == 89);
        const auto* d = out_wide.data();
        const size_t l = out_wide.byte_size() + 1;
        size_t at = 0;
        assert(ue5::read_bits(d, l, at, 1) == 0);
        assert(ue5::read_sip(d, l, at) == wide_handle);
        assert(ue5::read_bits(d, l, at, 64) == record);
        assert(ue5::read_sip(d, l, at) == 0);
        assert(at == out_wide.bit_pos());
    }

    // Gear outfit entry: design type 0x6e7cf7f8ad5a0991 (docs/re/npc-appearance.md:134), Chest slot 2
    const AppearanceEntry chest_gear{0x5429e50c59040156ULL, 0x6e7cf7f8ad5a0991ULL, 3, 2};
    const std::vector<AppearanceEntry> single_gear{chest_gear};

    // Gear array precedes appearance record in stream: handle 3 < handle 9
    const auto dressed = NpcAppearanceCodec::properties(record, 0, single_gear);
    // Gear block: 8 handle (SIP 3) + 16 count + 8 nested handle (SIP 1) + 64 TypeId + 64 Guid + 8 ench + 8 slot + 8 term (SIP 0) = 184 bits
    assert(dressed.bit_pos() == 1 + 184 + 8 + 64 + 8);
    assert(dressed.bit_pos() == 265);

    const auto* dressed_data = dressed.data();
    const size_t dressed_len = dressed.byte_size() + 1;
    size_t dressed_at = 0;
    // Checksums disabled
    assert(ue5::read_bits(dressed_data, dressed_len, dressed_at, 1) == 0);
    // Gear array starts with handle 3
    assert(ue5::read_sip(dressed_data, dressed_len, dressed_at) == AppearanceReplicationCodec::kAppearanceIds);
    // Dynamic array element count is 1
    assert(ue5::read_bits(dressed_data, dressed_len, dressed_at, 16) == 1);
    // Nested handle for element 0 is i + 1 = 1
    assert(ue5::read_sip(dressed_data, dressed_len, dressed_at) == 1);
    // TypeId precedes RecordGuid on wire
    assert(ue5::read_bits(dressed_data, dressed_len, dressed_at, 64) == chest_gear.type_id);
    assert(ue5::read_bits(dressed_data, dressed_len, dressed_at, 64) == chest_gear.record_guid);
    // Enchantment level and equip slot
    assert(ue5::read_bits(dressed_data, dressed_len, dressed_at, 8) == chest_gear.enchantment_level);
    assert(ue5::read_bits(dressed_data, dressed_len, dressed_at, 8) == chest_gear.equip_slot);
    // Array terminator is SIP 0
    assert(ue5::read_sip(dressed_data, dressed_len, dressed_at) == 0);
    // Appearance record follows gear array at handle 9
    assert(ue5::read_sip(dressed_data, dressed_len, dressed_at) == 9);
    assert(ue5::read_bits(dressed_data, dressed_len, dressed_at, 64) == record);
    // Stream terminator and end-of-stream alignment
    assert(ue5::read_sip(dressed_data, dressed_len, dressed_at) == 0);
    assert(dressed_at == dressed.bit_pos());

    // Multiple gear entries and definition GUID combined
    const AppearanceEntry legs_gear{0x5429e50c5907017cULL, 0x6e7cf7f8ad5a0991ULL, 0, 5};
    const std::vector<AppearanceEntry> full_gear{chest_gear, legs_gear};
    const auto full_out = NpcAppearanceCodec::properties(record, definition, full_gear);
    // Full bitstream: 1 checksum + 8 handle3 + 16 count + 2*(8+64+64+8+8) + 8 term + 8 handle9 + 64 guid + 8 handle12 + 64 def + 8 term = 489 bits
    assert(full_out.bit_pos() == 1 + (8 + 16 + 2 * 152 + 8) + 72 + 72 + 8);
    assert(full_out.bit_pos() == 489);

    const auto* full_data = full_out.data();
    const size_t full_len = full_out.byte_size() + 1;
    size_t full_at = 0;
    assert(ue5::read_bits(full_data, full_len, full_at, 1) == 0);
    assert(ue5::read_sip(full_data, full_len, full_at) == 3);
    assert(ue5::read_bits(full_data, full_len, full_at, 16) == 2);
    // Element 0: Chest
    assert(ue5::read_sip(full_data, full_len, full_at) == 1);
    assert(ue5::read_bits(full_data, full_len, full_at, 64) == chest_gear.type_id);
    assert(ue5::read_bits(full_data, full_len, full_at, 64) == chest_gear.record_guid);
    assert(ue5::read_bits(full_data, full_len, full_at, 8) == chest_gear.enchantment_level);
    assert(ue5::read_bits(full_data, full_len, full_at, 8) == chest_gear.equip_slot);
    // Element 1: Legs
    assert(ue5::read_sip(full_data, full_len, full_at) == 2);
    assert(ue5::read_bits(full_data, full_len, full_at, 64) == legs_gear.type_id);
    assert(ue5::read_bits(full_data, full_len, full_at, 64) == legs_gear.record_guid);
    assert(ue5::read_bits(full_data, full_len, full_at, 8) == legs_gear.enchantment_level);
    assert(ue5::read_bits(full_data, full_len, full_at, 8) == legs_gear.equip_slot);
    // Array terminator
    assert(ue5::read_sip(full_data, full_len, full_at) == 0);
    // Appearance record
    assert(ue5::read_sip(full_data, full_len, full_at) == 9);
    assert(ue5::read_bits(full_data, full_len, full_at, 64) == record);
    // Definition record
    assert(ue5::read_sip(full_data, full_len, full_at) == 12);
    assert(ue5::read_bits(full_data, full_len, full_at, 64) == definition);
    // Stream terminator
    assert(ue5::read_sip(full_data, full_len, full_at) == 0);
    assert(full_at == full_out.bit_pos());

    // Refusal: equip_slot 83 is at or above the client limit of 83 (world/appearance.h:20)
    bool rejected_slot83 = false;
    try {
        const std::vector<AppearanceEntry> invalid_slot{
            AppearanceEntry{chest_gear.record_guid, chest_gear.type_id, 0, 83}};
        NpcAppearanceCodec::properties(record, 0, invalid_slot);
    } catch (const std::invalid_argument&) {
        rejected_slot83 = true;
    }
    assert(rejected_slot83);

    // Boundary: equip_slot 82 is just inside the client limit (< 83)
    {
        const std::vector<AppearanceEntry> valid_edge_slot{
            AppearanceEntry{chest_gear.record_guid, chest_gear.type_id, 0, 82}};
        const auto edge_out = NpcAppearanceCodec::properties(record, 0, valid_edge_slot);
        assert(edge_out.bit_pos() == 265);
        const auto* d = edge_out.data();
        const size_t l = edge_out.byte_size() + 1;
        size_t at = 1 + 8 + 16 + 8 + 64 + 64 + 8; // offset of equip_slot
        assert(ue5::read_bits(d, l, at, 8) == 82);
    }

    // Refusal: record_guid 0 violates required design ID (world/appearance.h:19)
    bool rejected_zero_record = false;
    try {
        const std::vector<AppearanceEntry> invalid_record{
            AppearanceEntry{0, chest_gear.type_id, 0, 1}};
        NpcAppearanceCodec::properties(record, 0, invalid_record);
    } catch (const std::invalid_argument&) {
        rejected_zero_record = true;
    }
    assert(rejected_zero_record);

    // Refusal: type_id 0 violates required design ID (world/appearance.h:19)
    bool rejected_zero_type = false;
    try {
        const std::vector<AppearanceEntry> invalid_type{
            AppearanceEntry{chest_gear.record_guid, 0, 0, 1}};
        NpcAppearanceCodec::properties(record, 0, invalid_type);
    } catch (const std::invalid_argument&) {
        rejected_zero_type = true;
    }
    assert(rejected_zero_type);

    // Refusal: entries count 0x10000 exceeds uint16 maximum (appearance_replication_codec.h:35)
    bool rejected_overflow = false;
    try {
        const std::vector<AppearanceEntry> overflow_gear(
            0x10000, AppearanceEntry{chest_gear.record_guid, chest_gear.type_id, 0, 1});
        NpcAppearanceCodec::properties(record, 0, overflow_gear);
    } catch (const std::invalid_argument&) {
        rejected_overflow = true;
    }
    assert(rejected_overflow);

    // Wide 64-bit values with high bit set (ensuring unsigned 64-bit preservation)
    {
        const uint64_t msb_record = 0x8000000000000001ULL;
        const uint64_t msb_def = 0xffffffffffffffffULL;
        const auto out_msb = NpcAppearanceCodec::properties(msb_record, msb_def);
        assert(out_msb.bit_pos() == 153);
        const auto* d = out_msb.data();
        const size_t l = out_msb.byte_size() + 1;
        size_t at = 0;
        assert(ue5::read_bits(d, l, at, 1) == 0);
        assert(ue5::read_sip(d, l, at) == 9);
        assert(ue5::read_bits(d, l, at, 64) == msb_record);
        assert(ue5::read_sip(d, l, at) == 12);
        assert(ue5::read_bits(d, l, at, 64) == msb_def);
        assert(ue5::read_sip(d, l, at) == 0);
        assert(at == out_msb.bit_pos());
    }

    // Determinism / idempotence: identical inputs produce identical bitstreams
    {
        const auto second = NpcAppearanceCodec::properties(record);
        assert(second.bit_pos() == bare.bit_pos());
        assert(std::memcmp(second.data(), bare.data(), bare.byte_size()) == 0);
    }

    std::cout << "test_npc_appearance_codec: ok\n";
    return 0;
}
