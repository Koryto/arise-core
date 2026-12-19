// Holds the bodies moved out of skill_replication_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/skill_replication_codec.h"

#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter SkillReplicationCodec::skill_purchases(uint64_t component_guid, uint32_t array_key, int32_t base_key,
                                                  uint32_t item_id, const RecordKey& skill_tree,
                                                  const std::vector<RecordKey>& ranks) {
    if (ranks.size() > kMaxRanks) throw std::invalid_argument("Too many purchased skill ranks");
    if (!component_guid || array_key == 0 || array_key > 0x7fffffff)
        throw std::invalid_argument("Invalid skill delta");
    if (base_key < -1 || (base_key >= 0 && static_cast<uint32_t>(base_key) >= array_key))
        throw std::invalid_argument("Invalid skill delta base");
    if (item_id == 0 || item_id > 0x7fffffff) throw std::invalid_argument("Invalid skill delta item id");
    BunchWriter delta;
    delta.write_uint32(array_key);
    delta.write_int32(base_key);
    delta.write_uint32(0); // deleted items
    delta.write_uint32(1); // changed items
    delta.write_uint32(item_id); // the item's stable replication id
    write_record(delta, skill_tree);
    delta.write_uint16(static_cast<uint16_t>(ranks.size()));
    for (const auto& rank : ranks) write_record(delta, rank);
    BunchWriter fields;
    fields.write_serialize_int(kSkillPurchaseField, kFieldMax);
    fields.write_sip(1 + delta.bit_pos());
    fields.write_bit(0); // legacy FastArray path
    fields.write_bit_range(delta.data(), 0, delta.bit_pos());
    BunchWriter out;
    out.write_bit(0); out.write_bit(0); // custom delta, subobject
    out.write_uint64(component_guid); out.write_uint32(0); out.write_uint32(0);
    out.write_bit(1); // stably named, exported at bootstrap
    out.write_sip(fields.bit_pos());
    out.write_bit_range(fields.data(), 0, fields.bit_pos());
    return out;
}

void SkillReplicationCodec::write_record(BunchWriter& out, const RecordKey& record) {
    if (!record.guid) throw std::invalid_argument("A record key needs a GUID");
    out.write_uint64(record.guid);
    out.write_uint64(record.type_id);
    out.write_bit(1); out.write_sip(0);
}

}  // namespace aoc::protocol::emit
