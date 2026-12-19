// HeldItems replication codec: subobject block framing, FastArray delta encoding and element validation.
#include "protocol/emit/held_items_replication_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include "world/appearance.h"
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>
#undef NDEBUG
#include <cassert>

using aoc::protocol::emit::HeldItemsReplicationCodec;
using aoc::world::AppearanceEntry;
using aoc::world::HeldItemEntry;

namespace {

void verify_component_block(const std::vector<HeldItemEntry>& entries, uint64_t guid, uint32_t array_key) {
    const auto block = HeldItemsReplicationCodec::component(entries, guid, array_key);
    const auto* data = block.data();
    const size_t len = block.byte_size();
    size_t at = 0;

    // Component block header wraps subobject content (rep_layout=false, stably named subobject GUID).
    assert(ue5::read_bits(data, len, at, 1) == 0); // rep_layout = false
    assert(ue5::read_bits(data, len, at, 1) == 0); // subobject marker (not actor)
    assert(ue5::read_bits(data, len, at, 64) == guid);
    assert(ue5::read_bits(data, len, at, 32) == 0); // server_id default 0
    assert(ue5::read_bits(data, len, at, 32) == 0); // randomizer default 0
    assert(ue5::read_bits(data, len, at, 1) == 1); // stably named, exported at bootstrap
    const auto body_bits = ue5::read_sip(data, len, at);
    const size_t body_start = at;

    // Field index within UPlayerInfo FClassNetCache bounds (field 28, max 39).
    assert(ue5::read_serialize_int(data, len, at, HeldItemsReplicationCodec::kFieldMax) ==
           HeldItemsReplicationCodec::kFieldIndex);

    // Payload size SIP varint (1 legacy flag bit + delta bit count).
    const auto payload_size = ue5::read_sip(data, len, at);
    const size_t payload_start = at;

    // FastArray delta header (legacy path flag 0, array key, complete state -1, deleted count 0).
    assert(ue5::read_bits(data, len, at, 1) == 0); // legacy FastArray path
    assert(ue5::read_bits(data, len, at, 32) == array_key);
    assert(static_cast<int32_t>(ue5::read_bits(data, len, at, 32)) == -1); // complete state repairs loss
    assert(ue5::read_bits(data, len, at, 32) == 0); // deleted items count
    assert(ue5::read_bits(data, len, at, 32) == entries.size()); // entry count

    // FastArray elements decoded in order, each with stable ID = equip_slot + 1 and 7-bit slot enum.
    for (size_t i = 0; i < entries.size(); ++i) {
        const uint32_t stable_id = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
        assert(stable_id == entries[i].equip_slot + 1u);
        const uint8_t slot = static_cast<uint8_t>(
            ue5::read_bits(data, len, at, HeldItemsReplicationCodec::kEquipSlotBits));
        assert(slot == entries[i].equip_slot);
        const uint64_t record_guid = ue5::read_bits(data, len, at, 64);
        assert(record_guid == entries[i].record_guid);
        const uint8_t enchantment = static_cast<uint8_t>(ue5::read_bits(data, len, at, 8));
        assert(enchantment == entries[i].enchantment_level);
    }

    // Wire bit counts match payload header, body header, and total writer position.
    assert(at - payload_start == payload_size);
    assert(at - body_start == body_bits);
    assert(at == block.bit_pos());
}

} // namespace

int main() {
    // 0 entries: empty held-items map encodes complete state with zero elements.
    const uint64_t guid_0 = 0x12345678ULL;
    const uint32_t key_0 = 50;
    const auto block_0 = HeldItemsReplicationCodec::component({}, guid_0, key_0);
    // Traced bit size for 0 entries: 131 header bits + 16 SIP(150) bits + 150 body bits = 297 bits.
    assert(block_0.bit_pos() == 297);
    verify_component_block({}, guid_0, key_0);
    // `fields` is the component's body: the 150 bits above, and 111 more per entry.
    assert(HeldItemsReplicationCodec::fields({}, key_0).bit_pos() == 150);
    assert(HeldItemsReplicationCodec::fields({HeldItemEntry{15, 0x5429e5d3ff670001ULL, 0}}, key_0).bit_pos() == 150 + 111);

    // 1 entry: single held item encodes stable ID, 7-bit slot, GUID and enchantment.
    const uint64_t guid_1 = 0x87654321ULL;
    const uint32_t key_1 = 51;
    HeldItemEntry item_1;
    item_1.equip_slot = 15;
    item_1.record_guid = 0x5429e5d3ff670001ULL;
    item_1.enchantment_level = 0;
    const auto block_1 = HeldItemsReplicationCodec::component({item_1}, guid_1, key_1);
    // Traced bit size for 1 entry: 297 base bits + 111 bits per entry = 408 bits.
    assert(block_1.bit_pos() == 408);
    assert(block_1.bit_pos() - block_0.bit_pos() == 32 + HeldItemsReplicationCodec::kEquipSlotBits + 64 + 8);
    verify_component_block({item_1}, guid_1, key_1);

    // 3 entries: multiple items preserve input order, each with stable ID = equip_slot + 1.
    const uint64_t guid_3 = 0xFEDCBA9876543210ULL;
    const uint32_t key_3 = 52;
    HeldItemEntry item_3a;
    item_3a.equip_slot = 16;
    item_3a.record_guid = 0x5429e5d3ff670002ULL;
    item_3a.enchantment_level = 3;
    HeldItemEntry item_3b;
    item_3b.equip_slot = 15;
    item_3b.record_guid = 0x5429e5d3ff670003ULL;
    item_3b.enchantment_level = 0;
    HeldItemEntry item_3c;
    item_3c.equip_slot = 17;
    item_3c.record_guid = 0x5429e5d3ff670004ULL;
    item_3c.enchantment_level = 7;
    const std::vector<HeldItemEntry> entries_3 = {item_3a, item_3b, item_3c};
    const auto block_3 = HeldItemsReplicationCodec::component(entries_3, guid_3, key_3);
    // Traced bit size for 3 entries: 297 base bits + 3 * 111 bits = 630 bits; preserves input order.
    assert(block_3.bit_pos() == 630);
    assert(block_3.bit_pos() - block_1.bit_pos() == 2 * (32 + HeldItemsReplicationCodec::kEquipSlotBits + 64 + 8));
    verify_component_block(entries_3, guid_3, key_3);

    // Refusal: array_key == 0 throws std::invalid_argument ("FastArray key must be positive int32").
    {
        bool threw = false;
        try {
            HeldItemsReplicationCodec::component({}, 0x100ULL, 0);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // Refusal: array_key > 0x7fffffff (e.g. 0x80000000 and 0xFFFFFFFF) throws std::invalid_argument.
    {
        bool threw = false;
        try {
            HeldItemsReplicationCodec::component({}, 0x100ULL, 0x80000000u);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            HeldItemsReplicationCodec::component({}, 0x100ULL, 0xFFFFFFFFu);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // Boundary: array_key == 0x7fffffff (max int32) does not throw.
    {
        bool threw = false;
        try {
            const auto block = HeldItemsReplicationCodec::component({}, 0x100ULL, 0x7FFFFFFFu);
            assert(block.bit_pos() == 297);
        } catch (...) {
            threw = true;
        }
        assert(!threw);
    }

    // Boundary: array_key == 1 (min positive int32) does not throw.
    {
        bool threw = false;
        try {
            const auto block = HeldItemsReplicationCodec::component({}, 0x100ULL, 1u);
            assert(block.bit_pos() == 297);
        } catch (...) {
            threw = true;
        }
        assert(!threw);
    }

    // A zero record_guid is an empty held slot, as retail sends every held slot it does not fill (fixture sf45,
    // the Bucktail capture's PlayerInfo.HeldItems: 23 elements, 15 of them 0 -- tool slots 27, 28, 30-32, 34,
    // 36, 37, 39, 41, slot 18 and the four skins): the element goes out with its slot and a record of 0.
    {
        HeldItemEntry empty_slot;
        empty_slot.equip_slot = 36;
        empty_slot.record_guid = 0;
        empty_slot.enchantment_level = 0;
        HeldItemEntry rod;
        rod.equip_slot = 35;
        rod.record_guid = 0x5429e6e32ee30019ULL;   // sf45's slot 35: the Journeyman Fishing Pole
        const auto block = HeldItemsReplicationCodec::component({rod, empty_slot}, 0x100ULL, 1);
        assert(block.bit_pos() == 297 + 2 * (32 + HeldItemsReplicationCodec::kEquipSlotBits + 64 + 8));
        verify_component_block({rod, empty_slot}, 0x100ULL, 1);
    }

    // Refusal: entry with equip_slot == 83 causes component() to throw std::invalid_argument.
    {
        HeldItemEntry bad_entry;
        bad_entry.equip_slot = 83;
        bad_entry.record_guid = 0x5429e5d3ff670001ULL;
        bad_entry.enchantment_level = 0;
        bool threw = false;
        try {
            HeldItemsReplicationCodec::component({bad_entry}, 0x100ULL, 1);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // Boundary: entry with equip_slot == 82 and record_guid == 1 is accepted by component().
    {
        HeldItemEntry boundary_entry;
        boundary_entry.equip_slot = 82;
        boundary_entry.record_guid = 1;
        boundary_entry.enchantment_level = 0;
        bool threw = false;
        try {
            const auto block = HeldItemsReplicationCodec::component({boundary_entry}, 0x100ULL, 1);
            assert(block.bit_pos() == 408);
        } catch (...) {
            threw = true;
        }
        assert(!threw);
    }

    // AppearanceEntry::validate directly: zero record_guid throws std::invalid_argument.
    {
        AppearanceEntry entry;
        entry.record_guid = 0;
        entry.type_id = 1;
        entry.equip_slot = 15;
        bool threw = false;
        try {
            entry.validate();
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // AppearanceEntry::validate directly: zero type_id throws std::invalid_argument.
    {
        AppearanceEntry entry;
        entry.record_guid = 0x5429e5d3ff670001ULL;
        entry.type_id = 0;
        entry.equip_slot = 15;
        bool threw = false;
        try {
            entry.validate();
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // AppearanceEntry::validate directly: zero record_guid and zero type_id throws std::invalid_argument.
    {
        AppearanceEntry entry;
        entry.record_guid = 0;
        entry.type_id = 0;
        entry.equip_slot = 15;
        bool threw = false;
        try {
            entry.validate();
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // AppearanceEntry::validate directly: equip_slot == 83 throws std::invalid_argument.
    {
        AppearanceEntry entry;
        entry.record_guid = 0x5429e5d3ff670001ULL;
        entry.type_id = 1;
        entry.equip_slot = 83;
        bool threw = false;
        try {
            entry.validate();
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // AppearanceEntry::validate directly: equip_slot == 82 passes validation.
    {
        AppearanceEntry entry;
        entry.record_guid = 0x5429e5d3ff670001ULL;
        entry.type_id = 1;
        entry.equip_slot = 82;
        bool threw = false;
        try {
            entry.validate();
        } catch (...) {
            threw = true;
        }
        assert(!threw);
    }

    // HeldItemEntry::validate directly: a zero record_guid is an empty slot and passes.
    {
        HeldItemEntry entry;
        entry.record_guid = 0;
        entry.equip_slot = 15;
        bool threw = false;
        try {
            entry.validate();
        } catch (...) {
            threw = true;
        }
        assert(!threw);
    }

    // HeldItemEntry::validate directly: equip_slot == 83 throws std::invalid_argument.
    {
        HeldItemEntry entry;
        entry.record_guid = 0x5429e5d3ff670001ULL;
        entry.equip_slot = 83;
        bool threw = false;
        try {
            entry.validate();
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // HeldItemEntry::validate directly: equip_slot == 82 with non-zero record_guid passes validation.
    {
        HeldItemEntry entry;
        entry.record_guid = 0x5429e5d3ff670001ULL;
        entry.equip_slot = 82;
        bool threw = false;
        try {
            entry.validate();
        } catch (...) {
            threw = true;
        }
        assert(!threw);
    }

    // Code constants cited to UPlayerInfo FClassNetCache (field 28, max 39) and EEquipSlot::cCount (83 -> 7 bits).
    assert(HeldItemsReplicationCodec::kFieldIndex == 28);
    assert(HeldItemsReplicationCodec::kFieldMax == 39);
    assert(HeldItemsReplicationCodec::kEquipSlotBits == 7);

    std::cout << "test_held_items_replication_codec: ok\n";
    return 0;
}
