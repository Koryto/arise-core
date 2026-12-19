#include "features/nodes/wire/node_reputation_codec.h"

#include "protocol/emit/component_block.h"
#include "protocol/wire/ue5_primitives.h"

#include <cstring>
#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter NodeReputationCodec::field(uint32_t array_key, int32_t base_key, const std::vector<Entry>& changed) {
    if (!array_key || array_key > 0x7fffffff) throw std::invalid_argument("A reputation key must be a positive int32");
    if (changed.empty()) throw std::invalid_argument("A reputation delta carries at least one node");
    BunchWriter payload;
    payload.write_bit(1);  // delta struct support, as every Intrepid fast map writes it
    payload.write_uint32(array_key);
    payload.write_int32(base_key);
    payload.write_uint32(0);  // nothing deleted
    payload.write_uint32(static_cast<uint32_t>(changed.size()));
    for (const auto& entry : changed) {
        if (!entry.replication_id || !entry.node)
            throw std::invalid_argument("A reputation entry needs a ReplicationID and a node");
        payload.write_uint32(entry.replication_id);
        payload.write_uint64(static_cast<uint64_t>(entry.node));  // Value.NodeGuid
        payload.write_float(entry.reputation);                    // Value.Reputation
        payload.write_uint64(static_cast<uint64_t>(entry.last_decay_time));
        payload.write_uint64(static_cast<uint64_t>(entry.node));  // Key
    }
    BunchWriter out;
    out.write_serialize_int(kField, kFieldMax);
    out.write_sip(payload.bit_pos());
    out.write_bit_range(payload.data(), 0, payload.bit_pos());
    return out;
}

BunchWriter NodeReputationCodec::block(uint64_t owner_info_guid, uint32_t array_key, int32_t base_key,
                                       const std::vector<Entry>& changed) {
    if (!owner_info_guid) throw std::invalid_argument("OwnerInfo GUID must be set");
    BunchWriter out;
    // The wallet's block exactly (WalletCodec::block): a custom delta stream on a stably named sub-object.
    append_component_block(out, field(array_key, base_key, changed), owner_info_guid, false);
    return out;
}

std::optional<NodeReputationCodec::Delta> NodeReputationCodec::read_field(const uint8_t* data, size_t data_len,
                                                                         size_t position, size_t end) {
    size_t pos = position;
    const auto take = [&](int n) -> std::optional<uint64_t> {
        if (pos + static_cast<size_t>(n) > end) return std::nullopt;
        return ue5::read_bits(data, data_len, pos, n);
    };
    const auto index = take(5);
    if (!index || *index != kField || pos + 8 > end) return std::nullopt;
    const auto size = ue5::read_sip(data, data_len, pos);
    const size_t payload_end = pos + static_cast<size_t>(size);
    if (payload_end > end) return std::nullopt;
    Delta out;
    const auto lead = take(1);
    const auto key = take(32), base = take(32), deleted = take(32), changed = take(32);
    if (!lead || *lead != 1 || !key || !base || !deleted || *deleted || !changed || *changed > 1024) return std::nullopt;
    out.array_key = static_cast<uint32_t>(*key);
    out.base_key = static_cast<int32_t>(static_cast<uint32_t>(*base));
    for (uint64_t i = 0; i < *changed; ++i) {
        const auto id = take(32), node = take(64), reputation = take(32), decay = take(64), map_key = take(64);
        if (!id || !node || !reputation || !decay || !map_key || *map_key != *node) return std::nullopt;
        Entry entry;
        entry.replication_id = static_cast<uint32_t>(*id);
        entry.node = static_cast<int64_t>(*node);
        const auto raw = static_cast<uint32_t>(*reputation);
        std::memcpy(&entry.reputation, &raw, sizeof(raw));
        entry.last_decay_time = static_cast<int64_t>(*decay);
        out.changed.push_back(entry);
    }
    if (pos != payload_end) return std::nullopt;
    return out;
}

}  // namespace aoc::protocol::emit
