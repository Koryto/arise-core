// The bodies of caravan_ride_codec.h; the header's own comment says what a ride is and which blocks are other codecs'.
#include "features/caravans/wire/caravan_ride_codec.h"

#include "features/caravans/wire/caravan_open_codec.h"
#include "protocol/emit/ability_component_codec.h"
#include "protocol/emit/actor_movement_codec.h"
#include "protocol/emit/component_block.h"

#include <cmath>
#include <memory>
#include <numbers>
#include <utility>

namespace aoc::protocol::emit {

namespace {

// UInteractableComponent: InputEffectStatuses is handle 3, each element of FInputEffectStatusFlags three leaves --
// InputEffectStatus, bWasInteractedWith, InteractingPlayer (client type layout; the leaves are
// numbered continuously across the elements, as every array of structs on this wire is, docs/caravans-actor.md 2.4 row 9).
constexpr uint64_t kInputEffectStatuses = 3;
constexpr uint64_t kInputEffectLeaves = 3;

FIntrepidNetworkGUID guid_of(const MountLinkCodec::Reference& reference) {
    return {reference.object_id, reference.server_id, reference.randomizer};
}

}  // namespace

// ---- the controller -------------------------------------------------------------------------------------------

std::vector<ActionbarSlot> CaravanRideCodec::vehicle_bar() {
    return vehicle_bar({});
}

std::vector<ActionbarSlot> CaravanRideCodec::vehicle_bar(const std::vector<uint64_t>& extra_abilities) {
    constexpr int32_t kSlots[6] = {0, 2, 3, 4, 5, 6};
    std::vector<ActionbarSlot> out;
    out.reserve(CaravanOpenCodec::kAbilities.size() + extra_abilities.size());
    for (size_t i = 0; i < CaravanOpenCodec::kAbilities.size(); ++i) {
        ActionbarSlot slot;
        slot.bank = ActionbarCodec::kVehicleBar;
        slot.slot = kSlots[i];
        slot.use_type = 1;  // an ability
        slot.instigator = ActionbarCodec::kInstigatorVehicle;
        slot.ability_id = CaravanOpenCodec::kAbilities[i];
        out.push_back(slot);
    }
    for (size_t i = 0; i < extra_abilities.size(); ++i) {
        if (!extra_abilities[i]) continue;
        ActionbarSlot slot;
        slot.bank = ActionbarCodec::kVehicleBar;
        slot.slot = 7 + static_cast<int32_t>(i);
        slot.use_type = 1;
        slot.instigator = ActionbarCodec::kInstigatorVehicle;
        slot.ability_id = extra_abilities[i];
        out.push_back(slot);
    }
    return out;
}

BunchWriter CaravanRideCodec::interaction_animation(const Reference& rider, uint16_t input_index) {
    BunchWriter out;
    out.write_bit(1);  // InteractingCharacter is written
    write_intrepid_guid(out, guid_of(rider));
    out.write_bit(1);  // InputIndex is written
    out.write_uint16(input_index);
    return out;
}

FIntrepidNetworkGUID CaravanRideCodec::collision_cylinder(const FIntrepidNetworkGUID& actor) {
    return CaravanOpenCodec::component_at(actor, kCollisionCylinderOffset);
}

ExportEntry CaravanRideCodec::collision_cylinder_export(const FIntrepidNetworkGUID& actor,
                                                       std::optional<uint32_t> checksum) {
    return ExportEntry::subobject(collision_cylinder(actor), actor, "CollisionCylinder", checksum);
}

ExportEntry CaravanRideCodec::character_mesh_export(const FIntrepidNetworkGUID& actor, std::optional<uint32_t> checksum) {
    return ExportEntry::subobject(CaravanOpenCodec::character_mesh(actor), actor, "CharacterMesh0", checksum);
}

BunchWriter CaravanRideCodec::controller_attached(const FIntrepidNetworkGUID& actor) {
    return MountLinkCodec::controller_drives(CaravanOpenCodec::reference_of(actor), CaravanOpenCodec::reference_of(collision_cylinder(actor)),
                                             CaravanOpenCodec::reference_of(actor));
}

// ---- the wagon ------------------------------------------------------------------------------------------------

BunchWriter CaravanRideCodec::handed_over(const Reference& controller, const Reference& player_state) {
    BunchWriter properties;
    properties.write_bit(0);  // no checksum
    properties.write_sip(kAuthServerIdReplicated);
    properties.write_uint32(0);
    properties.write_sip(MountLinkCodec::kRemoteRole);
    properties.write_bits(kAutonomousProxy, 3);
    properties.write_sip(MountLinkCodec::kOwner);
    write_intrepid_guid(properties, guid_of(controller));
    properties.write_sip(MountLinkCodec::kPlayerState);
    write_intrepid_guid(properties, guid_of(player_state));
    properties.write_sip(MountLinkCodec::kController);
    write_intrepid_guid(properties, guid_of(controller));
    properties.write_sip(0);
    return CaravanOpenCodec::actor_state(properties);
}

namespace {

// The handles of a wagon that nobody drives any more, in the order the wire has them, with the vehicle's ReplicatedMovement between the first and the second when it is given: one writer for the hand-back
// (which says where the wagon was left) and the turn-in's release (which does not).
void write_handed_back(BunchWriter& properties, const ActorMovement* movement) {
    properties.write_sip(CaravanRideCodec::kAuthServerIdReplicated);
    properties.write_uint32(0);
    if (movement) {
        // Where it was left, standing unless told otherwise: the character quantization every wagon update is written at.
        properties.write_sip(MountLinkCodec::kReplicatedMovement);
        ActorMovementCodec::write(properties, *movement, MovementQuantization::character());
    }
    properties.write_sip(MountLinkCodec::kRemoteRole);
    properties.write_bits(CaravanRideCodec::kSimulatedProxy, 3);
    const FIntrepidNetworkGUID nobody;
    properties.write_sip(MountLinkCodec::kOwner);
    write_intrepid_guid(properties, nobody);
    properties.write_sip(MountLinkCodec::kPlayerState);
    write_intrepid_guid(properties, nobody);
    properties.write_sip(MountLinkCodec::kController);
    write_intrepid_guid(properties, nobody);
}

}  // namespace

void CaravanRideCodec::append_handed_back(BunchWriter& properties, double x_cm, double y_cm, double z_cm, double yaw_deg,
                                          const std::array<double, 3>& velocity_cm_s) {
    ActorMovement movement;
    movement.x = x_cm;
    movement.y = y_cm;
    movement.z = z_cm;
    movement.yaw = yaw_deg;
    movement.vx = velocity_cm_s[0];
    movement.vy = velocity_cm_s[1];
    movement.vz = velocity_cm_s[2];
    write_handed_back(properties, &movement);
}

BunchWriter CaravanRideCodec::handed_back_in_place() {
    BunchWriter properties;
    properties.write_bit(0);   // no checksum
    write_handed_back(properties, nullptr);
    properties.write_sip(0);   // end of the changed handles
    return CaravanOpenCodec::actor_state(properties);
}

BunchWriter CaravanRideCodec::handed_back(double x_cm, double y_cm, double z_cm, double yaw_deg) {
    BunchWriter properties;
    properties.write_bit(0);
    append_handed_back(properties, x_cm, y_cm, z_cm, yaw_deg);
    properties.write_sip(0);
    return CaravanOpenCodec::actor_state(properties);
}

BunchWriter CaravanRideCodec::rider_ptr(const FIntrepidNetworkGUID& actor, const Reference& rider) {
    constexpr uint64_t kRiderPtr = 7;  // UCharacterSecondaryInfo::RiderPtr (mount_link_codec.h, NpcEmitter::rider_block)
    BunchWriter properties;
    properties.write_bit(0);
    properties.write_sip(kRiderPtr);
    write_intrepid_guid(properties, guid_of(rider));
    properties.write_sip(0);
    return write_subobject_rep_layout_block(CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kInteractInfoOffset),
                                            properties);
}

BunchWriter CaravanRideCodec::known_abilities(const FIntrepidNetworkGUID& actor) {
    return known_abilities(actor, {});
}

BunchWriter CaravanRideCodec::known_abilities(const FIntrepidNetworkGUID& actor,
                                              const std::vector<uint64_t>& extra_abilities) {
    std::vector<uint64_t> ids(CaravanOpenCodec::kAbilities.begin(), CaravanOpenCodec::kAbilities.end());
    for (const uint64_t id : extra_abilities)
        if (id) ids.push_back(id);
    return AbilityComponentCodec::known_abilities_block_at(
        CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kAbilityOffset), ids);
}

BunchWriter CaravanRideCodec::owner_stats(const FIntrepidNetworkGUID& actor,
                                          const std::vector<aoc::wire::StatArrayItem>& owner, uint32_t owner_key,
                                          const std::vector<aoc::wire::StatArrayItem>& owner_proxy,
                                          uint32_t proxy_key) {
    BunchWriter fields;
    const auto field = [&fields](uint32_t number, uint32_t key, const std::vector<aoc::wire::StatArrayItem>& items) {
        const auto bytes = aoc::wire::stat_array_delta(key, 0, items);
        BunchWriter delta;
        delta.write_bit_range(bytes.data(), 0, bytes.size() * 8);
        CaravanOpenCodec::append_stats_field(fields, number, delta);
    };
    field(kStatRepInt32Owner, owner_key, owner);
    if (!owner_proxy.empty()) field(kStatRepInt32OwnerProxy, proxy_key, owner_proxy);
    const auto stats = CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kStatsOffset);
    BunchWriter out;
    append_component_block(out, fields, stats.ObjectId, false, stats.ServerId, stats.Randomizer);
    return out;
}

BunchWriter CaravanRideCodec::ride_interaction(const FIntrepidNetworkGUID& actor, const Reference& rider) {
    BunchWriter properties;
    properties.write_bit(0);
    // InputEffectStatuses: the four-element array, of which only input 2 says anything.
    properties.write_sip(kInputEffectStatuses);
    properties.write_uint16(MountLinkCodec::kInteractionPoints);
    const uint64_t status = kRideInput * kInputEffectLeaves;
    properties.write_sip(status + 1);
    properties.write_uint32(kRideInputEffectStatus);
    properties.write_sip(status + 2);
    properties.write_bit(1);  // bWasInteractedWith
    properties.write_sip(status + 3);
    write_intrepid_guid(properties, guid_of(rider));
    properties.write_sip(0);  // end of the array
    // CurrentInputStates[2]: Busy, no guids, the cached state left Individual to the owner.
    properties.write_sip(MountLinkCodec::kCurrentInputStates);
    properties.write_uint16(MountLinkCodec::kInteractionPoints);
    const uint64_t base = kRideInput * MountLinkCodec::kInteractionStateStride;
    properties.write_sip(base + MountLinkCodec::kInteractionStateCurrent);
    properties.write_bits(CaravanOpenCodec::kBusyInteraction, 4);
    properties.write_sip(base + MountLinkCodec::kInteractionStateCurrentGuids);
    properties.write_uint16(0);
    properties.write_sip(0);  // end of the empty guid array
    properties.write_sip(base + MountLinkCodec::kInteractionStateCached);
    properties.write_bits(MountLinkCodec::kIndividualInteractionOnly, 4);
    properties.write_sip(0);  // end of the array
    properties.write_sip(0);  // end of the changed handles
    return write_subobject_rep_layout_block(
        CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kInteractableOffset), properties);
}

BunchWriter CaravanRideCodec::ride_input_reopened(const FIntrepidNetworkGUID& actor, const Guid& owner) {
    return MountLinkCodec::interaction_state(
        CaravanOpenCodec::reference_of(CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kInteractableOffset)), kRideInput,
        MountLinkCodec::kIndividualInteractionOnly, owner);
}

// ---- the rider ------------------------------------------------------------------------------------------------

BunchWriter CaravanRideCodec::seat(const FIntrepidNetworkGUID& actor) {
    return MountLinkCodec::seated_on(actor.ObjectId, actor.ServerId, actor.Randomizer, kSeatSocket,
                                     CaravanOpenCodec::reference_of(CaravanOpenCodec::trailer_mesh(actor)), kRideInput);
}

BunchWriter CaravanRideCodec::raft_seat(const FIntrepidNetworkGUID& actor) {
    return MountLinkCodec::seated_on(actor.ObjectId, actor.ServerId, actor.Randomizer, kSeatSocket,
                                     CaravanOpenCodec::reference_of(CaravanOpenCodec::character_mesh(actor)), kRideInput);
}

BunchWriter CaravanRideCodec::unseat(const std::array<double, 3>& at, double yaw_deg, const Reference& controller,
                                     const Reference& player_state) {
    return MountLinkCodec::unseated(at[0], at[1], at[2], yaw_deg, controller, player_state);
}

std::array<double, 3> CaravanRideCodec::detach_point(const std::array<double, 3>& wagon, double yaw_deg,
                                                     const std::array<double, 3>& offset) {
    const double radians = yaw_deg * std::numbers::pi / 180.0;
    const double cosine = std::cos(radians), sine = std::sin(radians);
    return {wagon[0] + offset[0] * cosine - offset[1] * sine, wagon[1] + offset[0] * sine + offset[1] * cosine,
            wagon[2] + offset[2]};
}

}  // namespace aoc::protocol::emit
