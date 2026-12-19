// The bodies of caravan_turn_in_codec.h; the header's own comment says what is held against retail and what is not.
#include "features/caravans/wire/caravan_turn_in_codec.h"

#include "features/caravans/wire/caravan_cargo_codec.h"
#include "features/caravans/wire/caravan_conversion_codec.h"
#include "features/caravans/wire/caravan_ride_codec.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/mount_link_codec.h"

namespace aoc::protocol::emit {

namespace {

// The closing SIP 0 of a property stream is one byte: the join of two streams drops it from the first.
constexpr size_t kStreamEndBits = 8;

// Four bits, the width of EInteractionPointPermissionStates on the wire (the open's and the ride's own blocks write the same).
constexpr int kStateBits = 4;

}  // namespace

BunchWriter CaravanTurnInCodec::turning_in(bool turning) {
    VehicleState state;
    state.turning_in = turning;
    return CaravanConversionCodec::vehicle_state(state);
}

BunchWriter CaravanTurnInCodec::inputs_properties(const Inputs& states) {
    using Mount = MountLinkCodec;
    BunchWriter properties;
    properties.write_bit(0);   // no checksum
    properties.write_sip(Mount::kCurrentInputStates);
    properties.write_uint16(Mount::kInteractionPoints);
    // Each element has four handles (the state, its guids, the cached state, its guids): the ones a turn-in changes are the current state of the inputs 0, 1 and 3 and the cached state of the ride; the kill's block
    // adds the cached state of input 0 and the ride's guids. The handles go in ascending order, 1, 3, 5, 10, 11, 13.
    properties.write_sip(0 * Mount::kInteractionStateStride + Mount::kInteractionStateCurrent);
    properties.write_bits(states.cargo, kStateBits);
    if (states.cargo_cached) {
        properties.write_sip(0 * Mount::kInteractionStateStride + Mount::kInteractionStateCached);
        properties.write_bits(*states.cargo_cached, kStateBits);
    }
    properties.write_sip(1 * Mount::kInteractionStateStride + Mount::kInteractionStateCurrent);
    properties.write_bits(states.second, kStateBits);
    if (states.ride_guids) {
        properties.write_sip(CaravanRideCodec::kRideInput * Mount::kInteractionStateStride + Mount::kInteractionStateCurrentGuids);
        CaravanOpenCodec::write_one_guid(properties, *states.ride_guids);
    }
    properties.write_sip(CaravanRideCodec::kRideInput * Mount::kInteractionStateStride + Mount::kInteractionStateCached);
    properties.write_bits(states.ride_cached, kStateBits);
    properties.write_sip(3 * Mount::kInteractionStateStride + Mount::kInteractionStateCurrent);
    properties.write_bits(states.fourth, kStateBits);
    properties.write_sip(0);   // end of the array
    properties.write_sip(0);   // end of the changed handles
    return properties;
}

BunchWriter CaravanTurnInCodec::inputs(const FIntrepidNetworkGUID& actor, const Inputs& states) {
    return write_subobject_rep_layout_block(CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kInteractableOffset), inputs_properties(states));
}

BunchWriter CaravanTurnInCodec::all_busy(const FIntrepidNetworkGUID& actor) {
    const auto busy = CaravanOpenCodec::kBusyInteraction;
    return inputs(actor, Inputs{busy, busy, busy, busy});
}

BunchWriter CaravanTurnInCodec::inputs_restored(const FIntrepidNetworkGUID& actor) {
    const auto individual = MountLinkCodec::kIndividualInteractionOnly, open = MountLinkCodec::kPublicInteraction;
    return inputs(actor, Inputs{individual, open, individual, open});
}

BunchWriter CaravanTurnInCodec::ride_guids(const FIntrepidNetworkGUID& actor, const std::array<uint32_t, 4>& owner) {
    using Mount = MountLinkCodec;
    BunchWriter properties;
    properties.write_bit(0);   // no checksum
    properties.write_sip(Mount::kCurrentInputStates);
    properties.write_uint16(Mount::kInteractionPoints);
    properties.write_sip(CaravanRideCodec::kRideInput * Mount::kInteractionStateStride + Mount::kInteractionStateCurrentGuids);
    CaravanOpenCodec::write_one_guid(properties, owner);
    properties.write_sip(0);   // end of the input states
    properties.write_sip(0);   // end of the changed handles
    return write_subobject_rep_layout_block(CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kInteractableOffset), properties);
}

BunchWriter CaravanTurnInCodec::fade_start(const FIntrepidNetworkGUID& actor, double world_seconds) {
    BunchWriter properties;
    properties.write_bit(0);   // no checksum
    properties.write_sip(kFadeStart);
    properties.write_double(world_seconds);
    properties.write_sip(0);   // end of the changed handles
    BunchWriter out;
    append_dynamic_component_block(out, properties, CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kVehicleComponentOffset),
                                   FIntrepidNetworkGUID{CaravanOpenCodec::kVehicleComponentClass, 0, 0});
    return out;
}

BunchWriter CaravanTurnInCodec::owner_info_properties(uint64_t node, const std::vector<OwnerInfoCodec::StabledContainer>& containers, bool clear_active) {
    const BunchWriter cache = OwnerInfoCodec::stabled_cache_properties(node, containers);
    if (!clear_active) return cache;
    const BunchWriter cleared = CaravanCargoCodec::active_storage_properties(CaravanCargoCodec::ActiveStorage{});
    BunchWriter out;
    out.write_bit_range(cache.data(), 0, cache.bit_pos() - kStreamEndBits);   // the lead bit and h72, without the closing SIP 0
    out.write_bit_range(cleared.data(), 1, cleared.bit_pos() - 1);           // h75-80 and the closing SIP 0, without the lead bit
    return out;
}

}  // namespace aoc::protocol::emit
