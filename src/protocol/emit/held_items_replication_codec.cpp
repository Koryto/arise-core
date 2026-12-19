// Holds the bodies moved out of held_items_replication_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/held_items_replication_codec.h"

#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter HeldItemsReplicationCodec::fields(const std::vector<world::HeldItemEntry>& entries, uint32_t array_key) {
    if (array_key == 0 || array_key > 0x7fffffff) throw std::invalid_argument("FastArray key must be positive int32");
    for (const auto& entry : entries) entry.validate();
    BunchWriter delta;
    delta.write_uint32(array_key);
    delta.write_int32(-1); // Complete state; independently repairs packet loss.
    delta.write_uint32(0); // Deleted items.
    delta.write_uint32(static_cast<uint32_t>(entries.size()));
    for (const auto& entry : entries) {
        delta.write_uint32(entry.equip_slot + 1u); // Stable replication ID per slot.
        // Plain element struct serialization, no handles: Key, then Value.
        // The EEquipSlot key goes through the enum property's own
        // NetSerializeItem, which packs the value into the bits needed for
        // the enum's largest value (cCount = 83): seven, not eight. Eight
        // bits produced "NetDeltaSerialize - Mismatch read" live.
        delta.write_bits(entry.equip_slot, kEquipSlotBits);
        delta.write_uint64(entry.record_guid);
        delta.write_uint8(entry.enchantment_level);
    }
    BunchWriter fields;
    fields.write_serialize_int(kFieldIndex, kFieldMax);
    fields.write_sip(1 + delta.bit_pos());
    fields.write_bit(0); // Legacy FastArray path.
    fields.write_bit_range(delta.data(), 0, delta.bit_pos());
    return fields;
}

BunchWriter HeldItemsReplicationCodec::component(const std::vector<world::HeldItemEntry>& entries, uint64_t guid,
                                                 uint32_t array_key) {
    BunchWriter out;
    append_component_block(out, fields(entries, array_key), guid, /*rep_layout=*/false); // BaseCharacterInfo, exported by bootstrap
    return out;
}

}  // namespace aoc::protocol::emit
