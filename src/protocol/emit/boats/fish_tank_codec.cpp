// A fish holding tank's storage (protocol/emit/boats/fish_tank_codec.h).
#include "protocol/emit/boats/fish_tank_codec.h"

#include <cmath>
#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter FishTankCodec::storage_data(const Storage& storage) {
    if (!storage.capacity || storage.capacity > 64) throw std::invalid_argument("a fish tank holds 1 to 64");
    if (!std::isfinite(storage.width) || !std::isfinite(storage.height) || storage.width < 0 || storage.height < 0)
        throw std::invalid_argument("a fish tank's dimension is two finite numbers");
    BunchWriter out;
    out.write_uint32(0);                            // the container's name: empty
    out.write_uint32(0);                            // Weight
    out.write_uint32(storage.capacity);             // MaximumItems
    out.write_bit(0);                               // bLootFountainOnDeath
    out.write_uint32(0);                            // the two drop percentages
    out.write_uint32(0);
    for (int i = 0; i < 6; ++i) out.write_double(0.0);   // the impulses
    out.write_bit(0);                               // bRandomizeAngular
    out.write_uint16(static_cast<uint16_t>(storage.capacity));
    for (uint32_t slot = 0; slot < storage.capacity; ++slot) {
        const auto held = storage.slots.find(slot);
        if (held == storage.slots.end()) {
            out.write_bit(0);                       // no item
            out.write_uint32(0);                    // and SlotIndex 0, as retail's empty slots carry
        } else {
            const auto item = ItemInstanceCodec::encode_plain(held->second);
            out.write_bit_range(item.data(), 0, item.bit_pos());
            out.write_uint32(slot);
        }
        out.write_uint64(0);                        // TransactionIDLock
        out.write_uint64(0);
        out.write_bit(0);                           // bCheckItemLootPermission
        out.write_uint16(0);                        // and no permission
    }
    for (const auto& [slot, item] : storage.slots)
        if (slot >= storage.capacity) throw std::invalid_argument("a crate past the tank's slots");
    out.write_bit(0);                               // bClientRetrieveOnly
    out.write_double(storage.width);                // Dimension
    out.write_double(storage.height);
    out.write_uint16(0);                            // OverrideMatrix: none
    return out;
}

BunchWriter FishTankCodec::open_menu(const FIntrepidNetworkGUID& tank, const Storage& storage) {
    if (!tank.ObjectId) throw std::invalid_argument("203 names its tank");
    BunchWriter out;
    out.write_bit(1);
    write_intrepid_guid(out, tank);
    out.write_bit(1);
    const auto data = storage_data(storage);
    out.write_bit_range(data.data(), 0, data.bit_pos());
    return out;
}

BunchWriter FishTankCodec::multicast_parameters(const Storage& storage) {
    BunchWriter out;
    out.write_bit(1);
    const auto data = storage_data(storage);
    out.write_bit_range(data.data(), 0, data.bit_pos());
    return out;
}

BunchWriter FishTankCodec::multicast_fields(const Storage& storage) {
    const auto parameters = multicast_parameters(storage);
    BunchWriter out;
    out.write_serialize_int(kMulticastUpdateFishStorage, kTankFields);
    out.write_sip(parameters.bit_pos());
    out.write_bit_range(parameters.data(), 0, parameters.bit_pos());
    return out;
}

BunchWriter FishTankCodec::multicast_block(const Storage& storage) {
    const auto fields = multicast_fields(storage);
    BunchWriter out;
    out.write_bit(0);                               // an RPC, not a rep layout stream
    out.write_bit(1);                               // on the channel's actor itself
    out.write_sip(fields.bit_pos());
    out.write_bit_range(fields.data(), 0, fields.bit_pos());
    return out;
}

}  // namespace aoc::protocol::emit
