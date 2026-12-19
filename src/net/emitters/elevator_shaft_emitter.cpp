// ============================================================================
//  net/emitters/elevator_shaft_emitter.cpp -- see elevator_shaft_emitter.h
//  and docs/elevators.md "The lifts" for where each bit comes from.
// ============================================================================
#include "net/emitters/elevator_shaft_emitter.h"
#include "net/npc/npc_emitter.h"

#include <cmath>
#include <stdexcept>

namespace aoc { namespace net {

using protocol::emit::BunchWriter;
using protocol::emit::FIntrepidNetworkGUID;

namespace {

void check(const ElevatorShaftPlacement& shaft) {
    if (!shaft.actor.ObjectId || (shaft.actor.ObjectId & 1))
        throw std::invalid_argument("a lift shaft needs a dynamic (even, non-zero) actor NetGUID");
    for (const double v : {shaft.x_cm, shaft.y_cm, shaft.z_cm, shaft.yaw_deg})
        if (!std::isfinite(v) || std::abs(v) > 10000000.0)
            throw std::invalid_argument("a lift shaft needs a finite transform inside the world");
    for (const double v : shaft.scale)
        if (!std::isfinite(v) || v <= 0 || v > 100) throw std::invalid_argument("a lift shaft's scale is no size");
    const auto dot = shaft.class_path.rfind('.');
    if (shaft.class_path.rfind("/Game/", 0) != 0 || dot == std::string::npos || dot + 3 > shaft.class_path.size())
        throw std::invalid_argument("a lift shaft's class is /Game/<package>.<Class>_C");
}

void check(double z_cm) {
    if (!std::isfinite(z_cm) || std::abs(z_cm) > 100000.0)
        throw std::invalid_argument("a lift platform's height is no height");
}

void check(const ElevatorShaftReplicated& state) {
    check(state.platform_z_cm);
    if (state.move_state < 0 || state.move_state > 2) throw std::invalid_argument("MoveState is 0, 1 or 2");
}

void write_variables(BunchWriter& out, const ElevatorShaftReplicated& was, const ElevatorShaftReplicated& now) {
    if (now.top_gate_open != was.top_gate_open) {
        out.write_sip(ElevatorShaftEmitter::kTopGateOpen);
        out.write_bit(now.top_gate_open);
    }
    if (now.bottom_gate_open != was.bottom_gate_open) {
        out.write_sip(ElevatorShaftEmitter::kBottomGateOpen);
        out.write_bit(now.bottom_gate_open);
    }
    if (now.move_state != was.move_state) {
        out.write_sip(ElevatorShaftEmitter::kMoveState);
        out.write_int32(now.move_state);
    }
}

}  // namespace

FIntrepidNetworkGUID ElevatorShaftEmitter::mint(const protocol::PlayerNetGuidBlock& block) {
    return NpcEmitter::mint(block, 0, false).actor;
}

FIntrepidNetworkGUID ElevatorShaftEmitter::platform_bottom(const FIntrepidNetworkGUID& actor) {
    return {actor.ObjectId + kPlatformBottomOffset, actor.ServerId, actor.Randomizer};
}

BunchWriter ElevatorShaftEmitter::actor_properties(const ElevatorShaftReplicated& state, bool gates,
                                                   uint32_t remote_role) {
    check(state);
    if (remote_role != kSimulatedProxy && remote_role != kAuthority)
        throw std::invalid_argument("a lift's RemoteRole is SimulatedProxy or Authority");
    BunchWriter out;
    out.write_bit(0);                 // no checksum
    out.write_sip(kAuthServerId);
    out.write_uint32(0);              // AuthServerIDReplicated: this server's own
    out.write_sip(kRemoteRole);
    out.write_bits(remote_role, 3);
    out.write_sip(kRole);
    out.write_bits(kAuthority, 3);
    // The class default's false / false / 0, so only what differs, as an
    // initial bunch compares against the archetype.
    if (gates) write_variables(out, ElevatorShaftReplicated{}, state);
    out.write_sip(0);
    return out;
}

BunchWriter ElevatorShaftEmitter::changed_properties(const ElevatorShaftReplicated& was,
                                                     const ElevatorShaftReplicated& now) {
    check(was);
    check(now);
    BunchWriter variables;
    write_variables(variables, was, now);
    if (!variables.bit_pos()) return BunchWriter();
    BunchWriter out;
    out.write_bit(0);                 // no checksum
    out.write_bit_range(variables.data(), 0, variables.bit_pos());
    out.write_sip(0);
    return out;
}

BunchWriter ElevatorShaftEmitter::platform_properties(double z_cm) {
    check(z_cm);
    BunchWriter out;
    out.write_bit(0);                 // no checksum
    out.write_sip(kRelativeLocation);
    out.write_double(0.0);
    out.write_double(0.0);
    out.write_double(z_cm);
    out.write_sip(0);
    return out;
}

BunchWriter ElevatorShaftEmitter::actor_block(const BunchWriter& stream) {
    BunchWriter out;
    out.write_bit(1);                 // a rep layout stream
    out.write_bit(1);                 // the channel's actor itself
    out.write_sip(stream.bit_pos());
    out.write_bit_range(stream.data(), 0, stream.bit_pos());
    return out;
}

BunchWriter ElevatorShaftEmitter::platform_block(const FIntrepidNetworkGUID& actor, double z_cm) {
    return protocol::emit::write_subobject_rep_layout_block(platform_bottom(actor), platform_properties(z_cm));
}

size_t ElevatorShaftEmitter::build_payload(const ElevatorShaftPlacement& placement, const ElevatorShaftReplicated& state,
                                           const ElevatorShaftOpenOptions& options, BunchWriter& out,
                                           size_t* exports_end_bit) {
    check(placement);
    check(state);
    ClassSpawnOptions spawn;
    if (placement.scale[0] != placement.scale[1] || placement.scale[1] != placement.scale[2])
        spawn.scale3 = placement.scale;
    else
        spawn.scale = placement.scale[0];
    // Exported whether or not its height is sent: it is what a rider's moves
    // name as their base, and the client can only name it by a GUID it was
    // given.
    ClassSpawnOptions::Component platform;
    platform.name = kPlatformBottom;
    platform.guid = platform_bottom(placement.actor);
    spawn.components.push_back(platform);
    if (options.platform && !options.client_cycle) spawn.blocks = platform_block(placement.actor, state.platform_z_cm);
    const BunchWriter actor = options.client_cycle ? actor_properties(state, false, kAuthority)
                                                   : actor_properties(state, options.gates);
    return NpcEmitter::build_class_payload(placement.class_path, placement.actor, placement.x_cm, placement.y_cm,
                                           placement.z_cm, placement.yaw_deg, out, exports_end_bit, &actor, &spawn);
}

std::vector<BunchWriter> ElevatorShaftEmitter::build_open(const ElevatorShaftPlacement& placement,
                                                          const ElevatorShaftReplicated& state,
                                                          const ElevatorShaftOpenOptions& options, uint32_t channel,
                                                          uint32_t ch_sequence) {
    if (!channel || channel > 32767) throw std::invalid_argument("invalid lift shaft channel");
    BunchWriter payload;
    size_t split = 0;
    build_payload(placement, state, options, payload, &split);
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

}}  // namespace aoc::net
