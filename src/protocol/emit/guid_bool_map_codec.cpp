// Holds the bodies moved out of guid_bool_map_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/guid_bool_map_codec.h"

namespace aoc::protocol::emit {

BunchWriter GuidBoolMapCodec::write_guid_bool_map(uint32_t field, uint32_t array_key, int64_t key,
                                                const std::vector<std::array<uint32_t, 4>>& guids,
                                                uint32_t replication_id) {
    BunchWriter payload;
    payload.write_bit(1);          // delta struct support (callout_codec.h:24-26), not the legacy FastArray path
    payload.write_uint32(array_key);
    payload.write_uint32(0);                                    // Base
    payload.write_uint32(0);                                    // NumDeleted
    payload.write_uint32(1);                                    // NumChanged: one item, always
    payload.write_uint32(replication_id);                       // the item's own ReplicationID
    payload.write_uint64(static_cast<uint64_t>(key));
    payload.write_uint32(static_cast<uint32_t>(guids.size()));
    for (const auto& guid : guids) {
        for (const auto word : guid) payload.write_uint32(word);
        payload.write_uint32(1);                                // bool true, as a u32
    }
    BunchWriter out;
    out.write_serialize_int(field, kFieldMax);
    out.write_sip(payload.bit_pos());
    out.write_bit_range(payload.data(), 0, payload.bit_pos());
    return out;
}

void GuidBoolMapCodec::append_guid_bool_maps(BunchWriter& out, int64_t key,
                                             const std::vector<std::array<uint32_t, 4>>& guids,
                                             uint32_t array_key) {
    const auto visible = write_guid_bool_map(kInteractVisibleStateMap, array_key, key, guids);
    const auto gameplay = write_guid_bool_map(kInteractGameplayStateMap, array_key, key, guids);
    out.write_bit_range(visible.data(), 0, visible.bit_pos());
    out.write_bit_range(gameplay.data(), 0, gameplay.bit_pos());
}

}  // namespace aoc::protocol::emit
