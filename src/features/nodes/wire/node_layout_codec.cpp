#include "features/nodes/wire/node_layout_codec.h"

#include "protocol/emit/actor_content_block.h"
#include "features/nodes/wire/node_table_codec.h"

#include <cstdint>
#include <vector>

namespace aoc::protocol::emit {

BunchWriter NodeLayoutCodec::record(const NodeLayoutHeader& header, uint32_t array_key, int32_t base_key,
                                const std::vector<uint32_t>& deleted, const std::vector<NodeLayoutItem>& changed) {
    BunchWriter payload;
    payload.write_bit(1); // the delta-struct flag (see the header)
    payload.write_bits(header.level, 8);
    payload.write_bits(header.culture, 8);
    payload.write_bits(header.season, 8);
    NodeTableCodec::write_tag_container(payload);
    payload.write_bits(header.plot_change_version, 8);
    NodeTableCodec::write_array_header(payload, array_key, base_key, deleted,
                                       static_cast<uint32_t>(changed.size()));
    for (const auto& item : changed) write_item(payload, item);
    BunchWriter out;
    write_field_record(out, {kFieldIndex, &payload, kFieldMax});
    return out;
}

void NodeLayoutCodec::write_item(BunchWriter& out, const NodeLayoutItem& item) {
    out.write_uint32(item.replication_id);
    out.write_uint64(static_cast<uint64_t>(item.owner));
    out.write_int32(item.secondary);
    out.write_int32(item.array_index);
    out.write_uint64(static_cast<uint64_t>(item.asset_set));
    for (const double component : item.transform) out.write_double(component);
}

}
