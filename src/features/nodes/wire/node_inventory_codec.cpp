#include "features/nodes/wire/node_inventory_codec.h"

#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter NodeInventoryCodec::encode(const NodeInventoryData& inventory) {
    BunchWriter out;
    RpcParameterWriter(out).structure([&](BunchWriter& w) {
        w.write_uint64(static_cast<uint64_t>(inventory.node));
        if (inventory.commodities.size() > 0x7FFFFFFFu)
            throw std::invalid_argument("Too many commodities for one NodeInventoryData");
        w.write_int32(static_cast<int32_t>(inventory.commodities.size()));
        for (const auto& entry : inventory.commodities) {
            w.write_uint64(static_cast<uint64_t>(entry.commodity_def));
            w.write_int32(entry.quantity);
        }
        w.write_uint64(static_cast<uint64_t>(inventory.copper));
    });
    return out;
}

std::optional<NodeInventoryData> NodeInventoryCodec::decode(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        RpcParameterReader in(data, bit_count, pos);
        NodeInventoryData out;
        if (!in.present()) return out;
        out.node = static_cast<int64_t>(in.leaf(64));
        const auto count = static_cast<int32_t>(in.leaf(32));
        if (count < 0) return std::nullopt;
        const auto position = in.position();
        const auto remaining = bit_count > position ? bit_count - position : size_t{0};
        if (static_cast<size_t>(count) > remaining / kEntryBits) return std::nullopt;
        out.commodities.reserve(static_cast<size_t>(count));
        for (int32_t i = 0; i < count; ++i) {
            NodeInventoryEntry entry;
            entry.commodity_def = static_cast<int64_t>(in.leaf(64));
            entry.quantity = static_cast<int32_t>(in.leaf(32));
            out.commodities.push_back(entry);
        }
        out.copper = static_cast<int64_t>(in.leaf(64));
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

}  // namespace aoc::protocol::emit
