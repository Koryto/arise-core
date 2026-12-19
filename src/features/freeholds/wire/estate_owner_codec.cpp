#include "features/freeholds/wire/estate_owner_codec.h"

#include "protocol/wire/ue5_primitives.h"

namespace aoc::protocol::emit {

BunchWriter EstateOwnerCodec::delta(const std::vector<EstateOwner>& items, uint32_t array_key, int32_t base_key) {
    BunchWriter out;
    out.write_bit(1);  // The field record's flag (see the header).
    NodeTableCodec::write_array_header(out, array_key, base_key, {}, static_cast<uint32_t>(items.size()));
    for (const auto& item : items) write_item(out, item);
    return out;
}

std::optional<EstateOwnerCodec::Delta> EstateOwnerCodec::read_field(const uint8_t* data, size_t data_len,
                                                                   size_t position, size_t end) {
    if (end > data_len * 8 || position > end) return std::nullopt;
    size_t pos = position;
    const auto take = [&](int n) -> std::optional<uint64_t> {
        if (pos + static_cast<size_t>(n) > end) return std::nullopt;
        return ue5::read_bits(data, data_len, pos, n);
    };
    // The index takes 5 bits for 25 under a bound of 36 and 6 at the widest; the size is at least one byte.
    if (end - pos < 6 || ue5::read_serialize_int(data, data_len, pos, kFieldMax) != kFieldIndex) return std::nullopt;
    if (end - pos < 8) return std::nullopt;
    const uint64_t size = ue5::read_sip(data, data_len, pos);
    if (pos > end || size > end - pos) return std::nullopt;
    const size_t payload_end = pos + static_cast<size_t>(size);

    const auto flag = take(1);
    const auto key = take(32), base = take(32), deleted = take(32), changed = take(32);
    if (!flag || *flag != 1 || !key || !base || !deleted || *deleted != 0 || !changed) return std::nullopt;
    if (pos > payload_end) return std::nullopt;
    // The items fill the rest of the payload exactly: NumChanged of them, no bit over.
    const size_t items_bits = payload_end - pos;
    if (items_bits % kItemBits != 0 || items_bits / kItemBits != *changed) return std::nullopt;

    Delta out;
    out.array_key = static_cast<uint32_t>(*key);
    out.base_key = static_cast<int32_t>(static_cast<uint32_t>(*base));
    out.changed.reserve(static_cast<size_t>(*changed));
    for (uint64_t i = 0; i < *changed; ++i) {
        EstateOwner item;
        item.replication_id = static_cast<uint32_t>(ue5::read_bits(data, data_len, pos, 32));
        item.key = static_cast<int64_t>(ue5::read_bits(data, data_len, pos, 64));
        item.owner_a = static_cast<uint32_t>(ue5::read_bits(data, data_len, pos, 32));
        item.owner_b = static_cast<uint32_t>(ue5::read_bits(data, data_len, pos, 32));
        item.owner_c = static_cast<uint32_t>(ue5::read_bits(data, data_len, pos, 32));
        item.owner_d = static_cast<uint32_t>(ue5::read_bits(data, data_len, pos, 32));
        out.changed.push_back(item);
    }
    return out;
}

void EstateOwnerCodec::write_item(BunchWriter& out, const EstateOwner& item) {
    out.write_uint32(item.replication_id);
    out.write_uint64(static_cast<uint64_t>(item.key));
    out.write_uint32(item.owner_a);
    out.write_uint32(item.owner_b);
    out.write_uint32(item.owner_c);
    out.write_uint32(item.owner_d);
}

}  // namespace aoc::protocol::emit
