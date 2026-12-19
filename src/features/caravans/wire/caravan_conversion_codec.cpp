// The bodies of caravan_conversion_codec.h; the header's own comment says what a conversion is and where each block was read.
#include "features/caravans/wire/caravan_conversion_codec.h"

#include "features/caravans/wire/caravan_open_codec.h"
#include "features/caravans/wire/caravan_ride_codec.h"
#include "protocol/emit/actor_movement_codec.h"
#include "protocol/emit/mount_link_codec.h"
#include "protocol/wire/packet_reader.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <string>

namespace aoc::protocol::emit {

namespace {

// ---- the actor's handles (caravans-actor.md 2.5; client type layout and :13372-13390) --------------------
//
// The handles a conversion sets beyond the hand-back's (1, 7, 8, 15, 21, 22: CaravanRideCodec::append_handed_back): 23 and 28 the
// based movement (ACharacter, which the open writes under the same numbers), 31 the transform clock and 33 the movement mode,
// 67 CurrentMovementInput and 68 bIsSwimmingAtTop (ABaseCharacter), and ABaseTrailerVehicle's VehicleMode 131, PreviousVehicleMode
// 132, ConstructionTimer 133, ConstructionCountdownTime 134 and bHasConstructTimer 135. The numbers come from the installed client's
// class registration (design generator) and every block of the two captures reads to its last bit with them.
constexpr uint64_t kBasedMovementBaseId = 23, kBasedMovementBase = 28;
constexpr uint64_t kIsSwimmingAtTop = 68;
constexpr uint64_t kVehicleMode = 131, kPreviousVehicleMode = 132, kConstructionTimer = 133, kConstructionCountdownTime = 134,
                   kHasConstructTimer = 135;
// bIsTurningIn: L__Turn_in pkt46's block is [0][SIP 137][1][SIP 0] (docs/caravans-turn-in.md A.2, design generator `turning_in`).
constexpr uint64_t kIsTurningIn = 137;
constexpr int kVehicleModeBits = 3;

// ---- the trailer's box (UBoxComponent, caravans-actor.md 2.5) ---------------------------------------------------------------
constexpr uint64_t kAttachParent = 3, kAttachSocketName = 4, kRelativeLocation = 6, kRelativeScale3D = 8;
constexpr uint64_t kShouldSnapLocation = 14, kShouldSnapRotation = 15, kShouldSnapScale = 16;
// The capsule's socket the box is attached at while a vehicle is converted: "Root" in pkt358.
constexpr const char* kCapsuleSocket = "Root";

// The ride is input 2 of the interactable, the crate store input 0 (CaravanRideCodec::kRideInput, kCargoInput).
constexpr uint16_t kCargoInput = 0;

// The sizes of the pieces FDeployableComponentData is made of, in bits (read_state_change); an FTransform is nine doubles.
constexpr size_t kBoundsBits = 3 + 9 * 64 + 2 * 32;       // FBounds: Type (3), Rotation x y z, Origin, BoxHalfExtent, Radius, CapsuleHalfHeight
constexpr size_t kGuidBits = 128;                         // an FGuid: four words

void write_doubles(BunchWriter& out, const double* values, size_t count) {
    for (size_t i = 0; i < count; ++i) out.write_double(values[i]);
}

void check_finite(const double* values, size_t count, const char* what) {
    for (size_t i = 0; i < count; ++i)
        if (!std::isfinite(values[i])) throw std::invalid_argument(std::string(what) + " must be finite");
}

// A reader of the placement's parameters that cannot run past its block: a read the block cannot hold sets `failed` and returns 0,
// so a short block is a nullopt at the end and never an out-of-range read; counts are checked against what is left before anything
// is skipped over.
class Placement {
public:
    Placement(const uint8_t* data, size_t data_len, size_t pos, size_t bits)
        : in_(data, data_len, pos + bits), end_(pos + bits) {
        in_.set_pos(pos);
    }
    uint64_t take(int bits) { return in_.read_bits(bits); }
    bool bit() { return in_.read_bits(1) != 0; }
    uint32_t u32() { return in_.read_uint32(); }
    uint64_t u64() { return in_.read_uint64(); }
    double f64() { return std::bit_cast<double>(in_.read_uint64()); }
    float f32() { return std::bit_cast<float>(in_.read_uint32()); }
    void skip(size_t count) {
        if (count > in_.remaining_bits()) {
            in_.set_pos(end_);
            overflow_ = true;
            return;
        }
        in_.set_pos(in_.pos() + count);
    }
    // `n` elements of `each` bits, the count a u16 -- skipped only when they all fit, so a crafted count is no loop.
    void skip_counted(size_t each) {
        const size_t count = static_cast<size_t>(in_.read_uint16());
        skip(count * each);
    }
    DeployTransform transform() {
        DeployTransform out;
        for (auto& axis : out.rotation) axis = f64();
        for (auto& axis : out.translation) axis = f64();
        for (auto& axis : out.scale) axis = f64();
        return out;
    }
    bool ok() const { return !in_.overflowed() && !overflow_; }
    bool at_end() const { return in_.pos() == end_; }

private:
    aoc::protocol::wire::PacketReader in_;
    size_t end_;
    bool overflow_ = false;
};

}  // namespace

// ---- DeployTransform -----------------------------------------------------------------------------------------------------

double DeployTransform::yaw_deg() const {
    const double x = rotation[0], y = rotation[1], z = rotation[2];
    const double rest = 1.0 - (x * x + y * y + z * z);
    const double w = rest > 0.0 ? std::sqrt(rest) : 0.0;
    const double yaw = std::atan2(2.0 * (w * z + x * y), 1.0 - 2.0 * (y * y + z * z));
    return yaw * 180.0 / std::numbers::pi;
}

// ---- the controller's RPCs -----------------------------------------------------------------------------------------------------

BunchWriter CaravanConversionCodec::spawn_preview(const Preview& preview) {
    check_finite(preview.rotation.data(), preview.rotation.size(), "the preview's rotation");
    check_finite(preview.translation.data(), preview.translation.size(), "the preview's translation");
    check_finite(preview.scale.data(), preview.scale.size(), "the preview's scale");
    BunchWriter out;
    out.write_bit(1);   // the struct is written
    out.write_uint64(preview.record);
    write_doubles(out, preview.rotation.data(), preview.rotation.size());
    write_doubles(out, preview.translation.data(), preview.translation.size());
    write_doubles(out, preview.scale.data(), preview.scale.size());
    out.write_uint32(0);   // 32 bits that are zero in every conversion and unit of the six captures (docs/caravans-rpcs.md section 4, item 1)
    return out;
}

std::array<double, 4> CaravanConversionCodec::rotation_of_yaw(double yaw_deg) {
    // The yaw as the signed half-turn a quaternion's w >= 0 form carries, (-180, 180]: A's 313.26 is -46.74 in pkt1408 (the quaternion the reader gets w back for as a square root, so one that
    // says the same turn with a negative w is the one the client would read the other way round).
    double yaw = std::fmod(yaw_deg, 360.0);
    if (yaw > 180.0) yaw -= 360.0;
    else if (yaw <= -180.0) yaw += 360.0;
    const double half = yaw * std::numbers::pi / 360.0;
    return {0.0, 0.0, std::sin(half), std::cos(half)};
}

BunchWriter CaravanConversionCodec::clean_up_preview() {
    BunchWriter out;
    out.write_bit(0);   // Status is left at its default
    return out;
}

namespace {

// The parameters of a deployable RPC, from `pos` for `bits` bits: [InVehicleMode, only when `with_mode`][TargetTransform][DeployableData], each
// behind the bit that says it was written (docs/rpc-parameter-wire.md). The 683 has the mode and the 735 has none; the rest is the same two structs,
// read the same way, and the block must end where the struct does.
std::optional<DeployStateChange> read_deployable_parameters(const uint8_t* data, size_t data_len, size_t pos, size_t bits, bool with_mode) {
    if (pos > data_len * 8 || bits > data_len * 8 - pos) return std::nullopt;
    Placement in(data, data_len, pos, bits);
    DeployStateChange out;
    if (with_mode && in.bit()) out.mode = static_cast<VehicleMode>(in.take(kVehicleModeBits));
    if (in.bit()) out.target = in.transform();
    if (in.bit()) {
        in.skip(3);                    // DisplayMode
        in.skip(kBoundsBits);          // Bounds
        in.skip_counted(kBoundsBits);  // NoOverlaps
        in.skip_counted(kBoundsBits);  // MustOverlaps
        in.skip_counted(kBoundsBits);  // Footprints
        in.skip(kGuidBits);            // CharacterGuid
        out.record = in.u64();         // DeployableRecordGuid
        out.yaw_offset = in.f32();     // YawOffset
        in.skip(2);                    // bShouldSnapToFloor, bUseMouseToPlace
        out.placement_radius_cm = static_cast<int32_t>(in.u32());   // PlacementCylinderRadius
        out.placement_height_cm = static_cast<int32_t>(in.u32());   // PlacementCylinderHeight
        in.skip(1);                    // bShouldRotateAroundBoundsCenter
        in.skip(32);                   // PlacementRotationSnappingIncrements
        in.skip(3);                    // BoundaryType
        in.skip(3 * 64);               // BoundaryOverrideExtent
        in.skip(32 + 32);              // VerticalPenetrationStart, VerticalPenetrationEnd
        out.construct_seconds = static_cast<int32_t>(in.u32());   // ConstructTimeSeconds
        out.lifespan_seconds = static_cast<int32_t>(in.u32());    // LifespanSeconds
        in.skip(kGuidBits);            // DeployableGuid
        out.deployed = in.transform(); // DeployedTransform
        out.type = static_cast<uint8_t>(in.take(4));              // DeployableType
        in.skip(32);                   // DeployableDistanceOffset
        for (auto& axis : out.last_location) axis = in.f64();     // LastLocation
        if (in.bit()) return std::nullopt;   // ItemInstance: clear in all four captured placements (the conversions', the Unstuck's and the item's); a set one is in none and its layout is not read here
        in.skip(kGuidBits);            // AssociatedEventInstanceGuid
    }
    if (!in.ok() || !in.at_end()) return std::nullopt;
    return out;
}

}  // namespace

std::optional<DeployStateChange> CaravanConversionCodec::read_state_change(const uint8_t* data, size_t data_len, size_t pos,
                                                                           size_t bits) {
    return read_deployable_parameters(data, data_len, pos, bits, true);
}

std::optional<DeployStateChange> CaravanConversionCodec::read_place_deployable(const uint8_t* data, size_t data_len, size_t pos,
                                                                               size_t bits) {
    return read_deployable_parameters(data, data_len, pos, bits, false);
}

// ---- the wagon's blocks -----------------------------------------------------------------------------------------------------

BunchWriter CaravanConversionCodec::vehicle_state(const VehicleState& state) {
    if (state.handed_back && !state.place) throw std::invalid_argument("a wagon handed back stands somewhere");
    BunchWriter properties;
    properties.write_bit(0);   // no checksum
    if (state.handed_back) {
        const auto& at = *state.place;
        CaravanRideCodec::append_handed_back(properties, at.x_cm, at.y_cm, at.z_cm, at.yaw_deg, at.velocity_cm_s);
    } else if (state.place) {
        ActorMovement movement;
        movement.x = state.place->x_cm;
        movement.y = state.place->y_cm;
        movement.z = state.place->z_cm;
        movement.yaw = state.place->yaw_deg;
        movement.vx = state.place->velocity_cm_s[0];
        movement.vy = state.place->velocity_cm_s[1];
        movement.vz = state.place->velocity_cm_s[2];
        properties.write_sip(ActorMovementCodec::kReplicatedMovement);
        ActorMovementCodec::write(properties, movement, MovementQuantization::character());
    }
    if (state.base_id) {
        properties.write_sip(kBasedMovementBaseId);
        properties.write_uint16(*state.base_id);
        properties.write_sip(kBasedMovementBase);
        write_intrepid_guid(properties, FIntrepidNetworkGUID{});   // names nothing of the level
    }
    if (state.server_time) {
        properties.write_sip(MountLinkCodec::kTransformUpdateTime);
        properties.write_float(*state.server_time);
    }
    if (state.movement_mode) {
        properties.write_sip(MountLinkCodec::kReplicatedMovementMode);
        properties.write_uint8(*state.movement_mode);
    }
    if (state.input_cleared) {
        properties.write_sip(MountLinkCodec::kCurrentMovementInput);
        properties.write_bits(0, 4);
    }
    if (state.swimming_at_top) {
        properties.write_sip(kIsSwimmingAtTop);
        properties.write_bit(*state.swimming_at_top);
    }
    if (state.mode) {
        properties.write_sip(kVehicleMode);
        properties.write_bits(static_cast<uint8_t>(*state.mode), kVehicleModeBits);
    }
    if (state.previous_mode) {
        properties.write_sip(kPreviousVehicleMode);
        properties.write_bits(static_cast<uint8_t>(*state.previous_mode), kVehicleModeBits);
    }
    if (state.construction_timer) {
        properties.write_sip(kConstructionTimer);
        properties.write_float(*state.construction_timer);
    }
    if (state.countdown) {
        properties.write_sip(kConstructionCountdownTime);
        properties.write_float(*state.countdown);
    }
    if (state.has_construct_timer) {
        properties.write_sip(kHasConstructTimer);
        properties.write_bit(*state.has_construct_timer);
    }
    if (state.turning_in) {
        properties.write_sip(kIsTurningIn);
        properties.write_bit(*state.turning_in);
    }
    properties.write_sip(0);   // end of the changed handles
    return CaravanOpenCodec::actor_state(properties);
}

BunchWriter CaravanConversionCodec::cancel_offered(const FIntrepidNetworkGUID& actor, const std::array<uint32_t, 4>& owner) {
    using Mount = MountLinkCodec;
    BunchWriter properties;
    properties.write_bit(0);   // no checksum
    // h14: input 0's interaction is the cancel's, and nothing else of the four inputs says anything.
    properties.write_sip(Mount::kInteractionInputData);
    properties.write_uint16(Mount::kInteractionPoints);
    properties.write_sip(kCargoInput * Mount::kInteractionEntryStride + Mount::kInteractionGuid);
    properties.write_uint64(kCancelInteraction);
    properties.write_sip(0);   // end of the array's elements
    // h15: input 0 is Busy -- nothing is put in the crate store while the wagon is built -- with the Individual state cached for when it
    // is over, and the ride input's guids named again, the owner's alone (its Busy state, set when the owner got on, is left as it is).
    properties.write_sip(Mount::kCurrentInputStates);
    properties.write_uint16(Mount::kInteractionPoints);
    properties.write_sip(kCargoInput * Mount::kInteractionStateStride + Mount::kInteractionStateCurrent);
    properties.write_bits(CaravanOpenCodec::kBusyInteraction, 4);
    properties.write_sip(kCargoInput * Mount::kInteractionStateStride + Mount::kInteractionStateCached);
    properties.write_bits(Mount::kIndividualInteractionOnly, 4);
    properties.write_sip(CaravanRideCodec::kRideInput * Mount::kInteractionStateStride + Mount::kInteractionStateCurrentGuids);
    CaravanOpenCodec::write_one_guid(properties, owner);
    properties.write_sip(0);   // end of the input states
    properties.write_sip(0);   // end of the changed handles
    return write_subobject_rep_layout_block(CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kInteractableOffset), properties);
}

BunchWriter CaravanConversionCodec::conversion_done(const FIntrepidNetworkGUID& actor) {
    using Mount = MountLinkCodec;
    BunchWriter properties;
    properties.write_bit(0);   // no checksum
    // h14: the crate store's interaction is back.
    properties.write_sip(Mount::kInteractionInputData);
    properties.write_uint16(Mount::kInteractionPoints);
    properties.write_sip(kCargoInput * Mount::kInteractionEntryStride + Mount::kInteractionGuid);
    properties.write_uint64(CaravanOpenCodec::kOpenInventoryInteraction);
    properties.write_sip(0);   // end of the array's elements
    // h15: the crate store and the ride are the owner's again (Individual), the state cached beside it is Busy.
    properties.write_sip(Mount::kCurrentInputStates);
    properties.write_uint16(Mount::kInteractionPoints);
    for (const uint64_t input : {static_cast<uint64_t>(kCargoInput), static_cast<uint64_t>(CaravanRideCodec::kRideInput)}) {
        properties.write_sip(input * Mount::kInteractionStateStride + Mount::kInteractionStateCurrent);
        properties.write_bits(Mount::kIndividualInteractionOnly, 4);
        properties.write_sip(input * Mount::kInteractionStateStride + Mount::kInteractionStateCached);
        properties.write_bits(CaravanOpenCodec::kBusyInteraction, 4);
    }
    properties.write_sip(0);   // end of the input states
    properties.write_sip(0);   // end of the changed handles
    return write_subobject_rep_layout_block(CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kInteractableOffset), properties);
}

BunchWriter CaravanConversionCodec::trailer_on_capsule(const FIntrepidNetworkGUID& actor) {
    BunchWriter properties;
    properties.write_bit(0);   // no checksum
    properties.write_sip(kAttachParent);
    write_intrepid_guid(properties, CaravanRideCodec::collision_cylinder(actor));
    properties.write_sip(kAttachSocketName);
    properties.write_fname_string(kCapsuleSocket);
    properties.write_sip(kRelativeLocation);
    const double nowhere[3] = {0.0, 0.0, 0.0};
    write_doubles(properties, nowhere, 3);
    for (const uint64_t flag : {kShouldSnapLocation, kShouldSnapRotation, kShouldSnapScale}) {
        properties.write_sip(flag);
        properties.write_bit(1);
    }
    properties.write_sip(0);   // end of the changed handles
    return write_subobject_rep_layout_block(CaravanOpenCodec::trailer_target_collision(actor), properties);
}

BunchWriter CaravanConversionCodec::trailer_on_mesh(const FIntrepidNetworkGUID& actor,
                                                    const std::array<double, 3>& relative_location,
                                                    const std::array<double, 3>& relative_scale) {
    check_finite(relative_location.data(), relative_location.size(), "the trailer's location");
    check_finite(relative_scale.data(), relative_scale.size(), "the trailer's scale");
    BunchWriter properties;
    properties.write_bit(0);   // no checksum
    properties.write_sip(kAttachParent);
    write_intrepid_guid(properties, CaravanOpenCodec::trailer_mesh(actor));
    properties.write_sip(kRelativeLocation);
    write_doubles(properties, relative_location.data(), relative_location.size());
    properties.write_sip(kRelativeScale3D);
    write_doubles(properties, relative_scale.data(), relative_scale.size());
    properties.write_sip(0);   // end of the changed handles
    return write_subobject_rep_layout_block(CaravanOpenCodec::trailer_target_collision(actor), properties);
}

}  // namespace aoc::protocol::emit
