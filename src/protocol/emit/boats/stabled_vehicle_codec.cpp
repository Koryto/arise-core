// The Harbor Master's list and launch (protocol/emit/boats/stabled_vehicle_codec.h).
#include "protocol/emit/boats/stabled_vehicle_codec.h"

#include "protocol/emit/rpc_parameters.h"

#include <stdexcept>

namespace aoc::protocol::emit {
namespace {

void write_guid(BunchWriter& out, const StabledVehicleCodec::Guid& guid) {
    for (const auto word : guid) out.write_uint32(word);
}

StabledVehicleCodec::Guid read_guid(RpcParameterReader& in) {
    StabledVehicleCodec::Guid guid{};
    for (auto& word : guid) word = static_cast<uint32_t>(in.leaf(32));
    return guid;
}

}  // namespace

BunchWriter StabledVehicleCodec::vehicle_list(const std::vector<Vehicle>& vehicles, bool has_active) {
    if (vehicles.size() > 0xFFFF) throw std::invalid_argument("Too many stabled vehicles for one list");
    BunchWriter out;
    out.write_bit(1);                                         // the array is written
    out.write_uint16(static_cast<uint16_t>(vehicles.size()));
    for (const auto& vehicle : vehicles) {
        if (vehicle.components.size() > 0xFFFF) throw std::invalid_argument("Too many components on a vehicle");
        write_guid(out, vehicle.guid);
        out.write_uint16(static_cast<uint16_t>(vehicle.components.size()));
        for (const auto& component : vehicle.components) {
            if (component.slot >= 84) throw std::invalid_argument("An EEquipSlot is below 84");
            out.write_bits(component.slot, kSlotBits);
            const auto item = ItemInstanceCodec::encode_plain(component.item);
            out.write_bit_range(item.data(), 0, item.bit_pos());
            out.write_bit(component.base);
        }
        out.write_uint64(vehicle.stabled_node);
        out.write_uint64(vehicle.base_record);
        out.write_bits(vehicle.state, kStateBits);
        out.write_bits(vehicle.type, kTypeBits);
        out.write_bit(vehicle.empty);
    }
    out.write_bit(has_active);                                // bHasActive, a bool: its value alone
    return out;
}

std::optional<StabledVehicleCodec::Launch> StabledVehicleCodec::read_launch(const uint8_t* data, size_t end,
                                                                            size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        Launch launch;
        if (!in.present()) return std::nullopt;
        launch.guid = read_guid(in);
        if (in.present()) launch.type = static_cast<uint8_t>(in.leaf(kTypeBits));
        return launch;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<StabledVehicleCodec::Purchase> StabledVehicleCodec::read_purchase(const uint8_t* data, size_t end,
                                                                                size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        Purchase purchase;
        if (!in.present()) return std::nullopt;
        purchase.record = in.leaf(64);
        if (in.present()) purchase.type = static_cast<uint8_t>(in.leaf(kTypeBits));
        return purchase;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<uint64_t> StabledVehicleCodec::read_fetch_inventories(const uint8_t* data, size_t end, size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        if (!in.present()) return std::nullopt;
        return in.leaf(64);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<StabledVehicleCodec::Install> StabledVehicleCodec::read_install(const uint8_t* data, size_t end,
                                                                              size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        Install install;
        if (!in.present()) return std::nullopt;
        install.vehicle = read_guid(in);
        if (!in.present()) return std::nullopt;
        install.item = read_guid(in);
        if (in.present()) install.slot = static_cast<uint8_t>(in.leaf(kSlotBits));
        return install;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

BunchWriter StabledVehicleCodec::caravan_install_refusal(const Guid& caravan) {
    return install_response(caravan, false);
}

BunchWriter StabledVehicleCodec::install_response(const Guid& vehicle, bool success, uint16_t dim_width, uint16_t dim_height) {
    BunchWriter out;
    RpcParameterWriter params(out);
    params.structure([&](BunchWriter& w) { write_guid(w, vehicle); });  // FGuid caravan (the ship's on a ship's install)
    if (dim_width != 0 || dim_height != 0) {
        params.structure([&](BunchWriter& w) {
            w.write_double(static_cast<double>(dim_width));
            w.write_double(static_cast<double>(dim_height));
        });
    } else {
        params.skipped();                                               // FVector2D InventoryDim: default (0, 0) when skipped
    }
    params.boolean(success);                                            // bSuccess: false protocol-ref -> protocol-ref, true -> protocol-ref
    return out;
}

BunchWriter StabledVehicleCodec::turn_in_toast(uint64_t record) {
    BunchWriter out;
    out.write_bit(1);
    out.write_uint64(record);
    return out;
}

BunchWriter StabledVehicleCodec::launch_node_properties(uint64_t node) {
    BunchWriter properties;
    properties.write_bit(0);                                  // no checksum
    properties.write_sip(kCaravanLaunchNode);
    properties.write_uint64(node);
    properties.write_sip(0);                                  // end of the changed handles
    return properties;
}

BunchWriter StabledVehicleCodec::launch_node_block(uint64_t node) {
    const auto properties = launch_node_properties(node);
    BunchWriter out;
    out.write_bit(1);                                         // a rep layout stream
    out.write_bit(1);                                         // the channel's actor itself
    out.write_sip(properties.bit_pos());
    out.write_bit_range(properties.data(), 0, properties.bit_pos());
    return out;
}

}  // namespace aoc::protocol::emit
