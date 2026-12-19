#pragma once
// A shield, as the health bar draws it.
//
// `TempHealth` is not a number on the stat sheet. Its definition says
// `stat_type: "float_array"`, and the array is the point: two shields on one
// character are two entries, each spent in its own right, and the bar draws
// them stacked over the health. `StatSheet` only replicates stats whose type
// is `float`, so the shield this server grants reached nothing -- it
// absorbed damage correctly and the player could not see that they had one
// (reported live 2026-09-19).
//
// The client keeps them in four fast arrays on the stats component, split by
// who may see them:
//
//     StatRepFloatArrayOwner          field 7    the owner alone
//     StatRepFloatArrayProxyOnly      field 8
//     StatRepFloatArrayOwnerProxy     field 9
//     StatRepFloatArrayEveryoneProxy  field 10
//
// The numbering is derived, not guessed. Two of that component's fields are
// already known live -- `StatRepInt32Owner` is 3 and `CurrentEffects` is 11
// (protocol/emit/effect_instance_codec.h) -- and between them the class
// declares exactly the four Int32 arrays and these four, in that order:
// 3,4,5,6 then 7,8,9,10, and 11 lands on `CurrentEffects`. Both anchors
// agree, which leaves no room for an off-by-one.
//
// ## The item
//
// `FStatFloatArrayInstRep : FFastArraySerializerItem`, one per stat record,
// carrying every shield held under that stat:
//
//     Record   int64                          which stat -- TempHealth
//     Values   TArray<FStatFloatArrayRepValue>
//
//     FStatFloatArrayRepValue
//     Guid            FGuid, four uint32   the stat mod that granted it
//     Base            float
//     Value           float                what is left of this shield
//     EquipmentValue  float
//
// `design generator members StatFloatArrayInstRep` lists
// `Record` (gen 0x4) and `Values` (the array and its
// `StatFloatArrayRepValue` element) and nothing else. The three
// `FFastArraySerializerItem` fields, the item's only other members, carry
// `CPF_RepSkip` (0x80000000; client type layout),
// so the tool leaves them out, as this codec does and the effect codec does
// for its own item. The generations are the same ones the cooldown codec is
// measured against -- 0x4 is an int64, 0xa a float.
#include "protocol/emit/bunch_writer.h"
#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace aoc::protocol::emit {

// One shield under one stat.
struct StatFloatArrayValue {
    std::array<uint32_t, 4> guid{};  // the stat mod that granted it
    float base = 0;
    float value = 0;                 // what is left
    float equipment = 0;
};

// Everything held under one stat, which is what one item carries.
struct StatFloatArrayEntry {
    uint64_t record_id = 0;          // the stat definition -- TempHealth
    std::vector<StatFloatArrayValue> values;
};

class StatFloatArrayCodec {
public:
    static constexpr uint32_t kOwnerField = 7;
    // StatRepFloatArrayEveryoneProxy (the codec's own comment, above): the
    // array a shield must travel in for anyone but its holder to see it on
    // a health bar (#597 -- `kOwnerField` alone never reaches a
    // viewer, only the owning connection).
    static constexpr uint32_t kEveryoneProxyField = 10;
    // The same bound the effect and stat arrays on this component use: 13
    // replicated properties and 9 net functions, plus one.
    static constexpr uint32_t kFieldMax = 23;

    /// The shields a character holds under one stat, as a changed item.
    ///
    /// An empty `values` is a character whose shields are gone and is sent
    /// as such rather than deleted: the item stays, holding nothing, which
    /// is what the bar needs to stop drawing one.
    static BunchWriter stat_values(uint64_t component_guid, uint32_t array_key, uint32_t item_id,
                                   const StatFloatArrayEntry& entry) {
        return stat_values_at(component_guid, 0, 0, array_key, item_id, entry);
    }

    /// The same, on a component that is not the player's own, or through a
    /// field other than the owner's (`field`): a shield shown to everyone
    /// watching travels in `kEveryoneProxyField`, not `kOwnerField`.
    static BunchWriter stat_values_at(uint64_t component_guid, uint32_t server_id, uint32_t randomizer,
                                      uint32_t array_key, uint32_t item_id, const StatFloatArrayEntry& entry,
                                      uint32_t field = kOwnerField) {
        if (!component_guid || !array_key || array_key > 0x7fffffff || !item_id)
            throw std::invalid_argument("Invalid stat float array delta");
        if (!entry.record_id) throw std::invalid_argument("A stat array needs its stat");
        if (entry.values.size() > 0xffff)
            throw std::invalid_argument("Too many values for one stat");
        BunchWriter item;
        write_item(item, entry);
        return component(component_guid, server_id, randomizer, field, array_key, item_id, item, false);
    }

    /// The item removed altogether.
    static BunchWriter stat_ended(uint64_t component_guid, uint32_t array_key, uint32_t item_id) {
        if (!component_guid || !array_key || !item_id)
            throw std::invalid_argument("Invalid stat float array delta");
        BunchWriter empty;
        return component(component_guid, 0, 0, kOwnerField, array_key, item_id, empty, true);
    }

    /// One item, the way the FastArray carries it. Public so that a block that
    /// carries this field beside the stats component's others in one stream
    /// writes the item itself (features/caravans/wire/caravan_open_codec.cpp);
    /// `stat_values` wraps one field in a block of its own.
    static void write_item(BunchWriter& out, const StatFloatArrayEntry& entry) {
        out.write_uint64(entry.record_id);                                  // Record
        // A TArray inside a fast array item counts in sixteen bits, the way
        // `ActiveAbilityCodec` writes its target list against a retail
        // capture.
        out.write_uint16(static_cast<uint16_t>(entry.values.size()));
        for (const auto& value : entry.values) {
            for (const auto part : value.guid) out.write_uint32(part);      // Guid
            out.write_float(value.base);                                    // Base
            out.write_float(value.value);                                   // Value
            out.write_float(value.equipment);                               // EquipmentValue
        }
    }

private:
    static BunchWriter component(uint64_t component_guid, uint32_t server_id, uint32_t randomizer, uint32_t field,
                                 uint32_t array_key, uint32_t item_id,
                                 const BunchWriter& item, bool deleted) {
        BunchWriter delta;
        delta.write_uint32(array_key);
        // The key this one builds on, never -1: a receiver that cannot chain
        // a delta onto what it holds is entitled to ignore it, and this
        // client does (protocol/emit/effect_instance_codec.h).
        delta.write_uint32(array_key - 1);
        delta.write_uint32(deleted ? 1 : 0);
        delta.write_uint32(deleted ? 0 : 1);
        delta.write_uint32(item_id);
        if (!deleted) delta.write_bit_range(item.data(), 0, item.bit_pos());
        BunchWriter fields;
        fields.write_serialize_int(field, kFieldMax);
        fields.write_sip(1 + delta.bit_pos());
        fields.write_bit(0);                   // the legacy fast array path
        fields.write_bit_range(delta.data(), 0, delta.bit_pos());
        BunchWriter out;
        out.write_bit(0); out.write_bit(0);    // a custom delta on a subobject
        out.write_uint64(component_guid);
        out.write_uint32(server_id); out.write_uint32(randomizer);
        out.write_bit(1);                      // the component is stably named
        out.write_sip(fields.bit_pos());
        out.write_bit_range(fields.data(), 0, fields.bit_pos());
        return out;
    }
};
}
