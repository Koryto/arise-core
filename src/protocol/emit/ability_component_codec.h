#pragma once
// UAoCAbilityComponent, the "AbilityComponent" subobject every character
// carries (docs/abilities.md). The abilities a character knows are a plain
// array of design record GUIDs; the client's hotbar, skill book and the
// ability activation all read from it.
//
// The live FRepLayout of the component (design generator
// AoCAbilityComponent) gives the handles:
//
//   1 bReplicates, 2 bIsActive, 3 KnownAbilities (TArray<int64>),
//   4 Cooldowns.Items, 5 ReplicatedActiveAbilities.Items
//
// The array's element command is a plain property (type word 0x0102), so each
// entry is 64 raw bits, and the array itself uses the standard RepLayout
// shape: [u16 count][per element: SIP index+1, element][SIP 0].
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace aoc::protocol::emit {

class AbilityComponentCodec {
public:
    static constexpr uint32_t kKnownAbilities = 3;
    static constexpr uint32_t kRecordsToLoad = 6;
    static constexpr size_t kMaxAbilities = 512; // a class has well under a hundred
    // The design type of a castable ability record (docs/abilities.md). Not
    // the skill tree type 4146438674247114715, whose GUIDs the client shows
    // in the skill book but refuses to use.
    // The design type every effect record belongs to, read from an
    // ability's EffectsIds (design generator).
    static constexpr uint64_t kEffectTypeId = 3377240744094973029ULL;
    // 0x198cb7f1dd552cb7. What a record of this type *is*, and not a general
    // "this came from an ability": a hit confirmation's SourceRecordType names
    // the kind of record that caused it, and a captured projectile hit carries
    // 0x0d982bf662f617af instead -- the projectile's type (docs/abilities.md).
    static constexpr uint64_t kAbilityTypeId = 1841048597116038327ULL;
    // CacheDB t2 FAbilityHitRecord type ID (design generator HIT_TYPE).
    // Used to preload Blueprint-only hit records whose Niagara FX are never referenced by
    // any FAbilityRecord::HitsIds (e.g. ElderDragon_Fire_FlameBarrage_FXPDisplay_Hit).
    static constexpr uint64_t kAbilityHitTypeId = 0x32f75d59d9dba70dULL;

    // Property stream: [0][SIP 3][u16 count][per ability: SIP index+1, 64-bit
    // record GUID][SIP 0][SIP 0]. An empty list clears the array, which is
    // how the client is told a character knows nothing.
    static BunchWriter known_abilities_properties(const std::vector<uint64_t>& abilities) {
        if (abilities.size() > kMaxAbilities) throw std::invalid_argument("Too many abilities for one block");
        BunchWriter out;
        out.write_bit(0); // property checksums disabled
        out.write_sip(kKnownAbilities);
        out.write_uint16(static_cast<uint16_t>(abilities.size()));
        for (size_t i = 0; i < abilities.size(); ++i) {
            if (!abilities[i]) throw std::invalid_argument("An ability record GUID must not be zero");
            out.write_sip(static_cast<uint64_t>(i + 1));
            out.write_uint64(abilities[i]);
        }
        out.write_sip(0); // end of the array
        out.write_sip(0); // end of the changed handles
        return out;
    }
    // ReplicatedRecordsToLoad (handle 6), the records the client has to stream
    // in before it can use an ability: without them it refuses with "ability
    // not loaded" even though the ability is in KnownAbilities.
    //
    // Array elements are a flat handle stream: every leaf of every element
    // carries its own handle, numbered continuously across the elements, so
    // element i uses leaves * i + 1 .. leaves * i + leaves. There is no
    // element index and no per-element terminator; one zero handle ends the
    // array. The live-verified bag modifiers write their three-field structs
    // exactly that way (protocol/emit/resource_storage_replication_codec.h),
    // and the retail resource container array is the same rule with a single
    // leaf per element.
    //
    //   [SIP 3i+1][u64 Guid][SIP 3i+2][u64 TypeId][SIP 3i+3][FName NAME_None]
    static constexpr uint64_t kRecordLeaves = 3; // Guid, TypeId, Name
    // A record the client has to stream: its GUID and which design type it
    // belongs to. Abilities are one type; the effects they apply are
    // another, but retail never puts an effect record here -- across 402
    // captures the 1162 ReplicatedRecordsToLoad arrays are ability records
    // only (docs/abilities.md, "What RecordsToLoad holds in retail") -- so
    // whether the client needs one loaded for anything, a buff icon
    // included, is open, not settled (docs/open-defects.md, "Starting
    // alignments and ability effects").
    struct DesignRecord {
        uint64_t guid = 0;
        uint64_t type_id = kAbilityTypeId;
        bool operator==(const DesignRecord&) const = default;
    };
    static void append_records_to_load(BunchWriter& out, const std::vector<DesignRecord>& records) {
        out.write_sip(kRecordsToLoad);
        out.write_uint16(static_cast<uint16_t>(records.size()));
        for (size_t i = 0; i < records.size(); ++i) {
            const uint64_t base = kRecordLeaves * static_cast<uint64_t>(i);
            out.write_sip(base + 1); out.write_uint64(records[i].guid);
            out.write_sip(base + 2); out.write_uint64(records[i].type_id);
            out.write_sip(base + 3); out.write_bit(1); out.write_sip(0); // FName NAME_None
        }
        out.write_sip(0); // end of the array
    }
    static std::vector<DesignRecord> ability_records(const std::vector<uint64_t>& abilities) {
        std::vector<DesignRecord> out;
        out.reserve(abilities.size());
        for (const auto ability : abilities) out.push_back({ability, kAbilityTypeId});
        return out;
    }
    // Both arrays in one property stream: what the character knows and which
    // records the client must load for them. Handles ascend, 3 before 6.
    static BunchWriter abilities_properties(const std::vector<uint64_t>& abilities,
                                           const std::vector<DesignRecord>& extra_records = {}) {
        if (abilities.size() > kMaxAbilities) throw std::invalid_argument("Too many abilities for one block");
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(kKnownAbilities);
        out.write_uint16(static_cast<uint16_t>(abilities.size()));
        for (size_t i = 0; i < abilities.size(); ++i) {
            if (!abilities[i]) throw std::invalid_argument("An ability record GUID must not be zero");
            out.write_sip(static_cast<uint64_t>(i + 1));
            out.write_uint64(abilities[i]);
        }
        out.write_sip(0); // end of the array
        auto records = ability_records(abilities);
        records.insert(records.end(), extra_records.begin(), extra_records.end());
        append_records_to_load(out, records);
        out.write_sip(0); // end of the changed handles
        return out;
    }
    // ReplicatedRecordsToLoad on its own, so its format can be tested apart
    // from the known-abilities array.
    static BunchWriter design_records_to_load_properties(const std::vector<DesignRecord>& records) {
        BunchWriter out;
        out.write_bit(0);
        append_records_to_load(out, records);
        out.write_sip(0);
        return out;
    }
    static BunchWriter records_to_load_properties(const std::vector<uint64_t>& abilities) {
        return design_records_to_load_properties(ability_records(abilities));
    }
    static BunchWriter records_to_load_block(uint64_t component_guid, const std::vector<uint64_t>& abilities) {
        return subobject_block(component_guid, records_to_load_properties(abilities));
    }
    // The same array with the effects those abilities apply appended.
    // Retail never sends an effect record here -- across 402 captures the
    // 1162 ReplicatedRecordsToLoad arrays are ability records only, and
    // fixtures/reference trace has no effect type id at any bit offset
    // (docs/abilities.md, "What RecordsToLoad holds in retail") -- so this
    // overload is this server's own addition, used only at login
    // (game_server.h send_known_abilities) and after a loadout change
    // (send_changed_abilities); the 3 s refresh calls the two-argument
    // overload above, which already matches retail
    // (docs/open-defects.md, "Starting alignments and ability effects").
    static BunchWriter records_to_load_block(uint64_t component_guid, const std::vector<uint64_t>& abilities,
                                             const std::vector<uint64_t>& effects) {
        auto records = ability_records(abilities);
        for (const auto effect : effects) records.push_back({effect, kEffectTypeId});
        BunchWriter properties;
        properties.write_bit(0);
        append_records_to_load(properties, records);
        properties.write_sip(0);
        return subobject_block(component_guid, properties);
    }
    static BunchWriter abilities_block(uint64_t component_guid, const std::vector<uint64_t>& abilities,
                                       const std::vector<DesignRecord>& extra_records = {}) {
        return subobject_block(component_guid, abilities_properties(abilities, extra_records));
    }
    // The stably named subobject block carrying that stream.
    static BunchWriter known_abilities_block(uint64_t component_guid, const std::vector<uint64_t>& abilities) {
        return subobject_block(component_guid, known_abilities_properties(abilities));
    }
    // The same blocks for a component with a whole GUID: a spawned mount's
    // AbilityComponent carries its actor's server id and randomizer. Retail's
    // mount open loads its one ability this way (mount_summon_raptor #207:
    // ReplicatedRecordsToLoad = [MountAbility_Sprint], 202 bits), and knows it
    // once ridden.
    static BunchWriter design_records_to_load_block_at(const FIntrepidNetworkGUID& component,
                                                       const std::vector<DesignRecord>& records) {
        return subobject_block_at(component, design_records_to_load_properties(records));
    }
    static BunchWriter records_to_load_block_at(const FIntrepidNetworkGUID& component,
                                                const std::vector<uint64_t>& abilities) {
        return subobject_block_at(component, records_to_load_properties(abilities));
    }
    static BunchWriter known_abilities_block_at(const FIntrepidNetworkGUID& component,
                                                const std::vector<uint64_t>& abilities) {
        return subobject_block_at(component, known_abilities_properties(abilities));
    }

private:
    // The whole triple: a stably named subobject exported with its actor.
    // The same block shape as `subobject_block` below, which is the pawn's
    // component with a server id and randomizer of zero.
    static BunchWriter subobject_block_at(const FIntrepidNetworkGUID& component, const BunchWriter& properties) {
        if (!component.ObjectId) throw std::invalid_argument("AbilityComponent GUID must be set");
        return write_subobject_rep_layout_block(component, properties);
    }
    static BunchWriter subobject_block(uint64_t component_guid, const BunchWriter& properties) {
        if (!component_guid) throw std::invalid_argument("AbilityComponent GUID must be set");
        return write_subobject_rep_layout_block({component_guid, 0, 0}, properties);
    }
};
}
