// A deployable's preview, placement and actor (protocol/emit/boats/deployable_codec.h).
#include "protocol/emit/boats/deployable_codec.h"

#include "protocol/emit/actor_movement_codec.h"
#include "protocol/emit/rpc_parameters.h"
#include "protocol/wire/ue5_primitives.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace aoc::protocol::emit {
namespace {

constexpr double kPi = 3.14159265358979323846;

double f64(RpcParameterReader& in) { return std::bit_cast<double>(in.leaf(64)); }
float f32(RpcParameterReader& in) { return std::bit_cast<float>(static_cast<uint32_t>(in.leaf(32))); }

// FQuat NetSerialize: X, Y, Z as doubles, W derived.
double quat3(RpcParameterReader& in) {
    const double x = f64(in), y = f64(in), z = f64(in);
    return DeployableCodec::quat_yaw(x, y, z);
}
std::array<double, 3> vector3(RpcParameterReader& in) {
    const double x = f64(in), y = f64(in), z = f64(in);
    return {x, y, z};
}
DeployableCodec::Transform transform(RpcParameterReader& in) {
    DeployableCodec::Transform out;
    out.yaw = quat3(in);
    out.location = vector3(in);
    out.scale = vector3(in);
    return out;
}
// FDeployableBounds: [3 Type][FQuat][Origin][BoxHalfExtent][f32 Radius][f32 CapsuleHalfHeight].
void skip_bounds(RpcParameterReader& in) {
    (void)in.leaf(3);
    for (int i = 0; i < 3 + 3 + 3; ++i) (void)in.leaf(64);
    (void)in.leaf(32);
    (void)in.leaf(32);
}
void skip_bounds_array(RpcParameterReader& in) {
    const auto count = in.leaf(16);
    if (count > 256) throw std::invalid_argument("too many deployable bounds");
    for (uint64_t i = 0; i < count; ++i) skip_bounds(in);
}
// Pawn 151's EItemActivationAction: [1 present][kItemActivationBits], 0 (Noop) when not written.
uint8_t item_activation_action(RpcParameterReader& in) {
    if (!in.present()) return 0;
    return static_cast<uint8_t>(in.leaf(DeployableCodec::kItemActivationBits));
}

}  // namespace

std::array<double, 4> DeployableCodec::yaw_quat(double yaw_deg) {
    const double half = yaw_deg * kPi / 360.0;
    return {0.0, 0.0, std::sin(half), std::cos(half)};
}

double DeployableCodec::quat_yaw(double x, double y, double z) {
    const double w = std::sqrt(std::max(0.0, 1.0 - (x * x + y * y + z * z)));
    return 2.0 * std::atan2(z, w) * 180.0 / kPi;
}

BunchWriter DeployableCodec::spawn_deployable(uint64_t record, const std::array<double, 4>& quat,
                                              const std::array<double, 3>& location,
                                              const std::array<double, 3>& scale, const Guid& item,
                                              int32_t quantity, uint8_t location_kind, int32_t kind) {
    for (const double value : location)
        if (!std::isfinite(value)) throw std::invalid_argument("a deployable's location is finite");
    BunchWriter out;
    out.write_bit(1);                                // the struct parameter is written
    out.write_uint64(record);
    for (const double value : quat) out.write_double(value);
    for (const double value : location) out.write_double(value);
    for (const double value : scale) out.write_double(value);
    out.write_int32(kind);
    for (const auto word : item) out.write_uint32(word);
    out.write_int32(quantity);
    out.write_uint8(location_kind);
    return out;
}

std::optional<DeployableCodec::Placement> DeployableCodec::read_place(const uint8_t* data, size_t end, size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        Placement placement;
        if (!in.present()) return std::nullopt;      // TargetTransform
        placement.target = transform(in);
        if (!in.present()) return placement;         // FDeployableComponentData left at its default
        (void)in.leaf(3);                            // DisplayMode
        skip_bounds(in);                             // Bounds
        skip_bounds_array(in);                       // NoOverlaps
        skip_bounds_array(in);                       // MustOverlaps
        skip_bounds_array(in);                       // Footprints
        for (auto& word : placement.character) word = static_cast<uint32_t>(in.leaf(32));
        placement.record = in.leaf(64);              // DeployableRecordGuid
        (void)f32(in);                               // YawOffset
        (void)in.leaf(1);                            // bShouldSnapToFloor
        (void)in.leaf(1);                            // bUseMouseToPlace
        (void)in.leaf(32);                           // PlacementCylinderRadius
        (void)in.leaf(32);                           // PlacementCylinderHeight
        (void)in.leaf(1);                            // bShouldRotateAroundBoundsCenter
        (void)in.leaf(32);                           // PlacementRotationSnappingIncrements
        (void)in.leaf(3);                            // BoundaryType
        (void)vector3(in);                           // BoundaryOverrideExtent
        (void)f32(in);                               // VerticalPenetrationStart
        (void)f32(in);                               // VerticalPenetrationEnd
        (void)in.leaf(32);                           // ConstructTimeSeconds
        (void)in.leaf(32);                           // LifespanSeconds
        for (int i = 0; i < 4; ++i) (void)in.leaf(32);   // DeployableGuid
        placement.deployed = transform(in);          // DeployedTransform
        placement.has_data = true;
        return placement;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

BunchWriter DeployableCodec::cleanup_preview(uint8_t status) {
    BunchWriter out;
    if (status == kSuccess) {
        out.write_bit(0);                            // the enum's default: not written
        return out;
    }
    out.write_bit(1);
    out.write_bits(status, kStatusBits);
    return out;
}

std::optional<uint8_t> DeployableCodec::read_cancel(const uint8_t* data, size_t end, size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        return item_activation_action(in);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<uint8_t> DeployableCodec::read_cancel_exact(const uint8_t* data, size_t end, size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        const uint8_t action = item_activation_action(in);
        if (in.position() != end) return std::nullopt;   // bits to spare: not a cancel
        return action;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

BunchWriter DeployableCodec::actor_state(const ActorState& state) {
    BunchWriter out;
    out.write_bit(0);                                // no checksum
    out.write_sip(1);                                // AuthServerIDReplicated
    out.write_uint32(0);
    if (state.movement) {
        out.write_sip(ActorMovementCodec::kReplicatedMovement);
        ActorMovement movement;
        movement.x = (*state.movement)[0];
        movement.y = (*state.movement)[1];
        movement.z = (*state.movement)[2];
        movement.yaw = state.movement_yaw;
        // A plain actor's: whole centimetres (row_open_deployable_pkt517,
        // 21-bit components), a byte of yaw, the acceleration bit.
        ActorMovementCodec::write(out, movement, MovementQuantization{});
    }
    out.write_sip(8);                                // RemoteRole
    out.write_bits(1, 3);                            // ROLE_SimulatedProxy
    out.write_sip(16);                               // Role
    out.write_bits(4, 3);                            // ROLE_Authority
    if (state.enable_zone) {
        out.write_sip(19);                           // bShouldEnableDeploymentZone
        out.write_bit(1);
    }
    out.write_sip(20);                               // OwnerName
    if (state.owner_name.empty()) out.write_uint32(0);
    else out.write_fstring_ansi(state.owner_name);
    for (uint64_t word = 0; word < 4; ++word) {     // OwnerGuid
        out.write_sip(21 + word);
        out.write_uint32(state.owner[word]);
    }
    out.write_sip(25);                               // ActivationTime
    out.write_float(state.activation_time);
    if (state.lifetime) {
        out.write_sip(26);                           // DeployLifetime
        out.write_float(*state.lifetime);
    }
    out.write_sip(0);                                // end of the changed handles
    return out;
}

std::optional<DeployableCodec::Transform> DeployableCodec::trigger_transform(const uint8_t* data, size_t data_len,
                                                                             size_t payload_start,
                                                                             size_t payload_bits) {
    const size_t end = payload_start + payload_bits;
    const auto value = [&](size_t bit) { return std::bit_cast<double>(ue5::read_bits_at(data, data_len, bit, 64)); };
    // Near one, not one: the client's scale has been through a float, and
    // the Rowboat's deploy carries (0.99999976, 0.99999994, 1.00000036)
    // (row_trigger_deploy_pkt204 bits 652..844).
    const auto near_one = [&](size_t bit) {
        const double v = value(bit);
        return std::isfinite(v) && std::abs(v - 1.0) < 1e-3;
    };
    // The scale's three doubles, with the FQuat's three and the translation's
    // three in front of them: 384 bits before the scale.
    for (size_t at = payload_start + 384; at + 192 <= end; ++at) {
        if (!near_one(at) || !near_one(at + 64) || !near_one(at + 128)) continue;
        Transform out;
        out.location = {value(at - 192), value(at - 128), value(at - 64)};
        const double qx = value(at - 384), qy = value(at - 320), qz = value(at - 256);
        if (!std::isfinite(qx) || !std::isfinite(qy) || !std::isfinite(qz) || std::abs(qx) > 1 || std::abs(qy) > 1 ||
            std::abs(qz) > 1)
            continue;
        bool sane = true;
        for (const double axis : out.location) sane = sane && std::isfinite(axis) && std::abs(axis) < 1e7;
        if (!sane) continue;
        out.yaw = quat_yaw(qx, qy, qz);
        out.scale = {value(at), value(at + 64), value(at + 128)};
        return out;
    }
    return std::nullopt;
}

}  // namespace aoc::protocol::emit
