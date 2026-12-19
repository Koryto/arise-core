#include "features/nodes/wire/node_table_codec.h"

#include <bit>
#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter NodeTableCodec::delta(const std::vector<ClientNodeData>& items, uint32_t array_key, int32_t base_key) {
    BunchWriter out;
    out.write_bit(1); // The field record's flag (see the header).
    write_array_header(out, array_key, base_key, {}, static_cast<uint32_t>(items.size()));
    for (const auto& item : items) write_item(out, item);
    return out;
}

BunchWriter NodeTableCodec::percent_delta(const std::vector<NodePercentEntry>& items, uint32_t array_key,
                                      int32_t base_key, const std::vector<uint32_t>& deleted_ids) {
    BunchWriter out;
    out.write_bit(1); // The field record's flag (see the header).
    write_array_header(out, array_key, base_key, deleted_ids, static_cast<uint32_t>(items.size()));
    for (const auto& item : items) write_percent_item(out, item);
    return out;
}

BunchWriter NodeTableCodec::citizens_delta(const std::vector<NodeCitizensEntry>& items, uint32_t array_key,
                                       int32_t base_key, const std::vector<uint32_t>& deleted_ids) {
    BunchWriter out;
    out.write_bit(1); // The field record's flag (see the header).
    write_array_header(out, array_key, base_key, deleted_ids, static_cast<uint32_t>(items.size()));
    for (const auto& item : items) write_citizens_item(out, item);
    return out;
}

std::vector<ClientNodeData> NodeTableCodec::wilderness_defaults(const std::vector<int64_t>& keys) {
    std::vector<ClientNodeData> items;
    items.reserve(keys.size());
    uint32_t id = 1;
    for (const auto key : keys) {
        ClientNodeData item;
        item.replication_id = id++;
        item.key = key;
        item.player_commodity_on_bounty = retail_bounty(key);
        items.push_back(item);
    }
    return items;
}

void NodeTableCodec::write_array_header(BunchWriter& out, uint32_t array_key, int32_t base_key,
                                    const std::vector<uint32_t>& deleted_ids, uint32_t num_changed) {
    if (array_key == 0 || array_key > 0x7fffffff)
        throw std::invalid_argument("FastArray key must be positive int32");
    out.write_uint32(array_key);
    out.write_int32(base_key);
    out.write_uint32(static_cast<uint32_t>(deleted_ids.size()));
    out.write_uint32(num_changed);
    for (const auto id : deleted_ids) out.write_uint32(id);
}

void NodeTableCodec::write_tag_container(BunchWriter& out) {
    out.write_bit(0);
    out.write_bits(1, 6);
    out.write_fname_string(kTag);
}

void NodeTableCodec::write_item(BunchWriter& out, const ClientNodeData& item) {
    out.write_uint32(item.replication_id);
    out.write_uint64(static_cast<uint64_t>(item.key));
    out.write_bits(item.current_level, 4);
    out.write_bits(item.current_culture, 4);
    out.write_uint32(item.mayor_guid_a);
    out.write_uint32(item.mayor_guid_b);
    out.write_uint32(item.mayor_guid_c);
    out.write_uint32(item.mayor_guid_d);
    // Empty FString: SaveNum 0 only (32 bits), item_storage_codec.h:70-71's
    // convention -- NOT write_fstring_ansi(""), which writes 40 bits.
    if (item.mayor_name.empty()) out.write_uint32(0);
    else out.write_fstring_ansi(item.mayor_name);
    out.write_uint64(static_cast<uint64_t>(item.parent_node_guid));
    out.write_uint64(static_cast<uint64_t>(item.player_commodity_on_bounty));
    write_tag_container(out);
    out.write_uint32(std::bit_cast<uint32_t>(item.vehicle_deploy_radius));
}

void NodeTableCodec::write_percent_item(BunchWriter& out, const NodePercentEntry& item) {
    out.write_uint32(item.replication_id);
    out.write_bits(item.percent, 8);
    out.write_bits(item.alias, 8);
}

void NodeTableCodec::write_citizens_item(BunchWriter& out, const NodeCitizensEntry& item) {
    out.write_uint32(item.replication_id);
    out.write_bits(item.citizens, 8);
    out.write_uint32(item.alias);
}
}
