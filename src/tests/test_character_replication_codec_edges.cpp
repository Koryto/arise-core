// The edge branches the bootstrap golden never reaches: the equipment-stat
// vital filter, the appearance component's rep-layout flag and guid, the
// held-items component's guid, the experience map's negative-total skip, and
// the race/gender handles and widths on the identity stream.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "protocol/emit/character_replication_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include <algorithm>
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

using aoc::protocol::emit::CharacterReplicationCodec;
using aoc::protocol::emit::ExperienceReplicationCodec;

// Decodes a bunch the way the client's ReceiveProperties path consumes it:
// LSB-first, SerializeIntPacked handles. Every expected value below is a value
// the module wrote, read back off its own bits.
struct BitReader {
    const uint8_t* data = nullptr;
    size_t bytes = 0;
    size_t pos = 0;
    uint64_t bits(int count) { return ue5::read_bits(data, bytes, pos, count); }
    int bit() { return static_cast<int>(bits(1)); }
    uint64_t sip() { return ue5::read_sip(data, bytes, pos); }
    uint8_t u8() { return static_cast<uint8_t>(bits(8)); }
    uint16_t u16() { return static_cast<uint16_t>(bits(16)); }
    uint32_t u32() { return static_cast<uint32_t>(bits(32)); }
    uint64_t u64() { return bits(64); }
    uint32_t serialize_int(uint32_t max_value) { return ue5::read_serialize_int(data, bytes, pos, max_value); }
    void skip(size_t count) { pos += count; }
};

// One stably named content-block header (component_block.h): the rep-layout
// bit, the subobject bit, the 64-bit guid, the server id and randomizer, the
// stably-named bit, then a packed length and that many body bits.
static void skip_component(BitReader& reader) {
    reader.skip(1 + 1 + 64 + 32 + 32 + 1);
    reader.skip(reader.sip());
}

// The block body's end, from the packed length the header carries. The length
// is read into its own variable first: `reader.pos + reader.sip()` would read
// `pos` before `sip()` advances it, because the two operands of `+` are
// unsequenced.
static size_t body_end(BitReader& reader) {
    const size_t length = static_cast<size_t>(reader.sip());
    return reader.pos + length;
}

int main() {
    // CharacterIdentity(id, world_id, name, class_name, archetype_id, level):
    // the level is the sixth member, so this bard is level 1 -- the vitals the
    // constructor was handed are its health/mana/stamina only.
    aoc::world::Character bard({"id", "world", "LegaBard", "Bard", 17747, 1}, 90, 90, 100);

    // stat_items: without a sheet the fixed eight carry the vitals themselves,
    // so a worn stat whose id is one of world::kVitalStatIds is skipped (item 3
    // already carries the pool's own maximum) while every other id is appended
    // as the next item. A copy that filters the other way round drops the
    // MagicalPower grant and appends a second MaxHealth item instead.
    {
        auto state = bard.snapshot();
        state.attributes.reset();
        state.equipment_stats_declared = true;
        state.equipment_stats.push_back(aoc::world::EquipmentStat{aoc::world::kMaxHealthStat, 500.0f});
        state.equipment_stats.push_back(aoc::world::EquipmentStat{aoc::world::kMagicalPowerStat, 7.0f});
        const auto items = CharacterReplicationCodec::stat_items(state);
        assert(items.size() == 9);
        assert(items[2].replication_id == 3);
        assert(items[2].record == aoc::world::kMaxHealthStat);
        assert(items[2].value == state.health.maximum);
        assert(items[8].replication_id == 9);
        assert(items[8].record == aoc::world::kMagicalPowerStat);
        assert(items[8].value == 7.0f);
        for (size_t i = 8; i < items.size(); ++i)
            assert(std::find(std::begin(aoc::world::kVitalStatIds), std::end(aoc::world::kVitalStatIds),
                             items[i].record) == std::end(aoc::world::kVitalStatIds));
    }

    // pawn_components: the appearance component is a rep-layout subobject
    // addressed to appearance_guid(binding) == base+24. Held back, with the
    // stat block out of the way, the appearance header is the only thing after
    // the identity component, so its first bit and guid pin the call exactly.
    {
        auto state = bard.snapshot();
        aoc::world::AppearanceEntry worn;
        worn.record_guid = 0x1111222233334444ULL;
        worn.type_id = 0x5555666677778888ULL;
        worn.enchantment_level = 7;
        worn.equip_slot = 3;
        state.appearance.push_back(worn);
        state.appearance_declared = true;
        const auto bunch = CharacterReplicationCodec::pawn_components(
            state, CharacterReplicationCodec::Binding{0x1000000u}, 1, /*with_stats=*/false);
        BitReader reader{bunch.data(), (bunch.bit_pos() + 7) / 8, 0};
        // The identity component comes first, on base+21.
        assert(reader.bit() == 1);
        assert(reader.bit() == 0);
        assert(reader.u64() == 0x1000000u + 21);
        assert(reader.u32() == 0);
        assert(reader.u32() == 0);
        assert(reader.bit() == 1);
        reader.skip(reader.sip());
        // The appearance component: rep layout set, guid base+24.
        assert(reader.bit() == 1);
        assert(reader.bit() == 0);
        assert(reader.u64() == 0x1000000u + 24);
        assert(reader.u32() == 0);
        assert(reader.u32() == 0);
        assert(reader.bit() == 1);
        const size_t end = body_end(reader);
        assert(end == bunch.bit_pos());
        assert(reader.bit() == 0);                 // checksums disabled
        assert(reader.sip() == 3);                 // AppearanceIDs handle
        assert(reader.u16() == 1);
        assert(reader.sip() == 1);                 // element index + 1
        assert(reader.u64() == 0x5555666677778888ULL);  // TypeId before RecordGuid
        assert(reader.u64() == 0x1111222233334444ULL);
        assert(reader.u8() == 7);
        assert(reader.u8() == 3);
        assert(reader.sip() == 0);                 // array terminator
        assert(reader.sip() == 0);                 // end of the property stream
        assert(reader.pos == end);
    }

    // The held-items component is a plain (non rep-layout) subobject on the
    // same BaseCharacterInfo guid as the identity component, base+21, and its
    // body is the confirmed field 28 of 39 with a complete-array delta.
    {
        auto state = bard.snapshot();
        aoc::world::HeldItemEntry held;
        held.equip_slot = 1;
        held.record_guid = 0x9999aaaabbbbccccULL;
        held.enchantment_level = 4;
        state.held_items.push_back(held);
        state.held_items_declared = true;
        const auto bunch = CharacterReplicationCodec::pawn_components(
            state, CharacterReplicationCodec::Binding{0x1000000u}, 1, /*with_stats=*/false);
        BitReader reader{bunch.data(), (bunch.bit_pos() + 7) / 8, 0};
        skip_component(reader);
        assert(reader.bit() == 0);
        assert(reader.bit() == 0);
        assert(reader.u64() == 0x1000000u + 21);
        assert(reader.u32() == 0);
        assert(reader.u32() == 0);
        assert(reader.bit() == 1);
        const size_t end = body_end(reader);
        assert(end == bunch.bit_pos());
        assert(reader.serialize_int(39) == 28);
        reader.sip();
        assert(reader.bit() == 0);                 // legacy FastArray path
        assert(reader.u32() == 1);                 // the array key it was given
        assert(reader.u32() == 0xffffffffu);       // base key -1: complete array
        assert(reader.u32() == 0);                 // deleted items
        assert(reader.u32() == 1);                 // changed items
        assert(reader.u32() == 2);                 // slot 1 -> replication id 2
        assert(reader.bits(7) == 1);               // the enum key, seven bits
        assert(reader.u64() == 0x9999aaaabbbbccccULL);
        assert(reader.u8() == 4);
        assert(reader.pos == end);
    }

    // experience_items: adventuring first under its own id 1, then every other
    // clock whose total is nonnegative. A negative total is dropped, so the
    // second item is the earned weapon clock and never the -5.
    {
        auto state = bard.snapshot();
        state.leveling_experience[0x1000] = 500;
        state.leveling_experience[0x2000] = -5;
        const auto items = CharacterReplicationCodec::experience_items(state);
        assert(items.size() == 2);
        assert(items[0].replication_id == 1);
        assert(items[0].leveling_type == ExperienceReplicationCodec::kAdventuring);
        assert(items[0].total == state.experience.total);
        assert(items[1].replication_id == 2);
        assert(items[1].leveling_type == 0x1000);
        assert(items[1].total == 500);
    }

    // identity_properties with a declared race: the run of Race (10) and Gender
    // (11) that lands between CharacterName and Level, packed into four and two
    // bits. ECharacterRace_MAX is 10 and ECharacterGender_MAX is 3
    // (docs/character-customization-wire.md, cited by the module), so a race of
    // 30 keeps only its low four bits on the wire. The handle of the field
    // after Race is what pins the width from there on: a fifth bit shifts every
    // later field, so the Gender handle is read off a misaligned cursor.
    {
        struct RaceCase { uint8_t race, gender, expected_race; };
        const RaceCase cases[] = {{9, 1, 9}, {10, 3, 10}, {30, 2, 14}};
        for (const auto& one : cases) {
            auto state = bard.snapshot();
            state.race_declared = true;
            state.customization.race = one.race;
            state.customization.gender = one.gender;
            const auto properties = CharacterReplicationCodec::identity_properties(state);
            BitReader reader{properties.data(), (properties.bit_pos() + 7) / 8, 0};
            assert(reader.bit() == 0);              // checksums disabled
            assert(reader.sip() == 8);              // CharacterName
            assert(reader.u32() == 9);              // FString length, NUL included
            for (char ch : std::string("LegaBard")) assert(reader.u8() == static_cast<unsigned char>(ch));
            assert(reader.u8() == 0);               // FString terminator
            assert(reader.sip() == 10);             // Race
            assert(reader.bits(4) == one.expected_race);
            assert(reader.sip() == 11);             // Gender
            assert(reader.bits(2) == one.gender);
            assert(reader.sip() == 13);             // Level
            assert(reader.u32() == 1);              // the identity's own level
            assert(reader.sip() == 23);             // the GM tag handle
            assert(reader.bit() == 0);
            assert(reader.sip() == 0);              // end of the property stream
            assert(reader.pos == properties.bit_pos());
        }
    }

    std::cout << "Character replication edge branches: vital-stat filter, appearance guid/flag, "
                 "held-items guid, negative experience total, race/gender handles and widths\n";
    return 0;
}
