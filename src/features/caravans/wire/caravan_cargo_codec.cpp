// The bodies of caravan_cargo_codec.h; the header's own comment says what is held against retail and what is inferred.
#include "features/caravans/wire/caravan_cargo_codec.h"

#include "features/caravans/wire/caravan_open_codec.h"
#include "features/caravans/wire/caravan_ride_codec.h"
#include "features/warehouse/wire/warehouse_component_codec.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/item_instance_codec.h"
#include "protocol/emit/item_storage_codec.h"
#include "protocol/emit/resource_storage_replication_codec.h"
#include "protocol/emit/saddle_bag_codec.h"
#include "protocol/emit/storage_event_replies.h"
#include "protocol/wire/ue5_primitives.h"

#include <stdexcept>

namespace aoc::protocol::emit {

namespace {

// The store as the wire states it: the grid as Dimension, every slot a crate holds as the whole item. A crate with no creation state cannot be
// described (ItemInstanceCodec::from_owned throws), which no crate that was ever on a player's back is.
PlainStorageWireState wire_state(const aoc::net::CrateStore& store) {
    if (store.slots.empty() || store.slots.size() > 0xffff) throw std::invalid_argument("a crate store has slots");
    PlainStorageWireState state{static_cast<uint16_t>(store.slots.size()), {}, "", {static_cast<double>(store.width),
                                                                                 static_cast<double>(store.height)}};
    // A warehouse-class container leaves the Slot of an empty entry at 0 (PlainStorageWireState::empty_slot_index_zero).
    state.empty_slot_index_zero = true;
    for (size_t slot = 0; slot < store.slots.size(); ++slot)
        if (store.slots[slot]) state.occupied_slots.emplace(static_cast<uint32_t>(slot), ItemInstanceCodec::from_owned(*store.slots[slot]));
    return state;
}

}  // namespace

FIntrepidNetworkGUID CaravanCargoCodec::container_guid(const FIntrepidNetworkGUID& actor) {
    return CaravanOpenCodec::component_at(actor, kContainerOffset);
}

ExportEntry CaravanCargoCodec::class_export() {
    // No checksum: no capture holds this class's export, and the mount emitter's carry none (the header says why that is taken to be enough). Under the package the resource bags'
    // class is exported under, as it is captured -- the builder the warehouse's classes are exported with. The no-load flag stays clear, as this export was built before the builder
    // was shared; the warehouse sets it (test_component_class_export pins the one bit between the two, and docs/caravans.md M7.4 says why it is left).
    return ResourceStorageReplicationCodec::component_class_export(WarehouseComponentCodec::kTabClassGuid, WarehouseComponentCodec::kTabClassName, false);
}

BunchWriter CaravanCargoCodec::container_properties(const std::array<uint32_t, 4>& owner) {
    BunchWriter out;
    out.write_bit(0);  // no checksum
    out.write_sip(ResourceStorageReplicationCodec::kItemLocationType);
    out.write_bits(kCaravanLocation, ResourceStorageReplicationCodec::kLocationBits);
    for (size_t word = 0; word < owner.size(); ++word) {
        out.write_sip(kPlayerGuid + word);
        out.write_uint32(owner[word]);
    }
    out.write_sip(kStorageType);
    out.write_bits(kCratesStorage, kStorageTypeBits);
    out.write_sip(0);  // end of the rep layout
    return out;
}

BunchWriter CaravanCargoCodec::container_creation(const FIntrepidNetworkGUID& container, const std::array<uint32_t, 4>& owner) {
    if (!container.ObjectId || (container.ObjectId & 1)) throw std::invalid_argument("The container must be a dynamic (even) NetGUID");
    // A subobject of the pawn this bunch creates, the pawn its outer: the block every dynamic component's creation is (the warehouse writes its tab and chunk with it), of the warehouse tab's class.
    BunchWriter out;
    append_dynamic_component_block(out, container_properties(owner), container, {WarehouseComponentCodec::kTabClassGuid, 0, 0}, true);
    return out;
}

BunchWriter CaravanCargoCodec::active_storage_properties(const ActiveStorage& active) {
    BunchWriter out;
    out.write_bit(0);  // no checksum
    out.write_sip(kActiveNode);
    out.write_uint64(active.node);
    for (size_t word = 0; word < active.vehicle.size(); ++word) {
        out.write_sip(kActiveVehicleGuid + word);
        out.write_uint32(active.vehicle[word]);
    }
    out.write_sip(kActiveContainer);
    write_intrepid_guid(out, active.container);
    out.write_sip(0);  // end of the rep layout
    return out;
}

BunchWriter CaravanCargoCodec::menu(const FIntrepidNetworkGUID& container, const aoc::net::CrateStore& store, const std::array<uint32_t, 4>& vehicle,
                                    const std::string& owner_name) {
    // [1][container][1][FItemStorageData] is the storage payload's own shape (ClientReceiveStoragePayload's TargetStorage and NewStorageData).
    auto out = ItemStorageCodec::parameters(container, wire_state(store), ItemStorageCodec::VectorFormat::Float64);
    out.write_bit(1);  // StabledVehicleGuid
    for (const auto word : vehicle) out.write_uint32(word);
    out.write_bit(1);  // VehicleOwnerName
    out.write_fstring_ansi(owner_name);
    return out;
}

BunchWriter CaravanCargoCodec::storage_payload(const FIntrepidNetworkGUID& container, const aoc::net::CrateStore& store) {
    return ItemStorageCodec::parameters(container, wire_state(store), ItemStorageCodec::VectorFormat::Float64);
}

BunchWriter CaravanCargoCodec::input_used(const FIntrepidNetworkGUID& actor, uint32_t uses, const std::optional<FIntrepidNetworkGUID>& player) {
    return SaddleBagCodec::input_effect_block(CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kInteractableOffset),
                                              CaravanRideCodec::kCargoInput, SaddleBagCodec::effect_status(uses), player);
}

ItemStorageEventWire CaravanCargoCodec::added(const FIntrepidNetworkGUID& container, uint32_t slot, const items::ItemInstance& crate,
                                              const std::string& instigator) {
    // The player's own containers' reply, with the wagon's container as the storage: the same two events retail sends for a crate (the source unset --
    // guid 0, no slots, status 14 -- in the Add and in the Remove of every capture).
    return StorageEventReplies::event(ItemStorageEventCodec::EventType::Add, container, slot, crate, crate.quantity, instigator);
}

ItemStorageEventWire CaravanCargoCodec::removed(const FIntrepidNetworkGUID& container, uint32_t slot, const items::ItemInstance& crate,
                                                const std::string& instigator) {
    return StorageEventReplies::event(ItemStorageEventCodec::EventType::Remove, container, slot, crate, crate.quantity, instigator);
}

std::optional<FIntrepidNetworkGUID> CaravanCargoCodec::read_storage_request(const uint8_t* data, size_t data_len, size_t pos,
                                                                            uint64_t payload_bits) {
    constexpr size_t kBits = 129;   // the presence bit and the guid
    if (!data || payload_bits < kBits || pos > data_len * 8 || data_len * 8 - pos < kBits) return std::nullopt;
    if (ue5::read_bits(data, data_len, pos, 1) == 0) return std::nullopt;
    FIntrepidNetworkGUID out;
    out.ObjectId = ue5::read_bits(data, data_len, pos, 64);
    out.ServerId = static_cast<uint32_t>(ue5::read_bits(data, data_len, pos, 32));
    out.Randomizer = static_cast<uint32_t>(ue5::read_bits(data, data_len, pos, 32));
    return out;
}

}  // namespace aoc::protocol::emit
