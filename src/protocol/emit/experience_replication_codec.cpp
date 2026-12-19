// Holds the bodies moved out of experience_replication_codec.h.
#include "protocol/emit/experience_replication_codec.h"

#include <stdexcept>
#include <vector>

namespace aoc::protocol::emit {

BunchWriter ExperienceReplicationCodec::component(const std::vector<ExperienceItem>& items, uint64_t guid, uint32_t array_key,
                                                  uint32_t field, int32_t base_key, bool leading_bit) {
    if (items.empty() || array_key == 0 || array_key > 0x7fffffff)
        throw std::invalid_argument("Invalid experience delta");
    for (const auto& item : items)
        if (item.total < 0 || !item.replication_id || !item.leveling_type)
            throw std::invalid_argument("Invalid experience item");
    BunchWriter delta;
    delta.write_uint32(array_key);
    delta.write_int32(base_key); // -1: complete state, independently repairs packet loss.
    delta.write_uint32(0); // Deleted items.
    delta.write_uint32(static_cast<uint32_t>(items.size())); // Changed items.
    for (const auto& item : items) {
        delta.write_uint32(item.replication_id);
        // Ordinary struct serialization visits Guid, TypeId, Name, Value.
        delta.write_uint64(item.leveling_type);
        delta.write_uint64(kLevelingTypeRecordType);
        delta.write_bit(1); delta.write_sip(0); // Hardcoded FName: NAME_None.
        delta.write_uint64(static_cast<uint64_t>(item.total));
    }
    BunchWriter fields;
    fields.write_serialize_int(field, 11); // Confirmed FClassNetCache field/max.
    fields.write_sip(1 + delta.bit_pos());
    fields.write_bit(leading_bit ? 1 : 0); // Legacy FastArray path (0) or retail's 1; see the header.
    fields.write_bit_range(delta.data(), 0, delta.bit_pos());
    BunchWriter out;
    out.write_bit(0); out.write_bit(0); // Custom delta, subobject.
    out.write_uint64(guid); out.write_uint32(0); out.write_uint32(0);
    out.write_bit(1); // Stably named XPTracker, exported by bootstrap.
    out.write_sip(fields.bit_pos());
    out.write_bit_range(fields.data(), 0, fields.bit_pos());
    return out;
}

}  // namespace aoc::protocol::emit