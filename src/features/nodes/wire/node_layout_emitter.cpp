// ============================================================================
//  features/nodes/wire/node_layout_emitter.cpp -- see node_layout_emitter.h and
//  docs/node-layout-wire.md for the wire layout and where each bit comes
//  from.
// ============================================================================
#include "features/nodes/wire/node_layout_emitter.h"
#include "net/bootstrap/netguid_allocator.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/actor_movement_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/package_map_exporter.h"

#include <cmath>
#include <memory>
#include <stdexcept>

namespace aoc { namespace net {

using protocol::emit::ActorMovement;
using protocol::emit::ActorMovementCodec;
using protocol::emit::BunchWriter;
using protocol::emit::ExportEntry;
using protocol::emit::PackageMapExporter;
using protocol::emit::write_intrepid_guid;

namespace {

void check(const NodeLayoutPlacement& placement) {
    if (!placement.actor.ObjectId || (placement.actor.ObjectId & 1))
        throw std::invalid_argument("a NodeLayoutReplicator needs a dynamic (even, non-zero) actor NetGUID");
    for (const double v : {placement.x_cm, placement.y_cm, placement.z_cm, placement.yaw_deg})
        if (!std::isfinite(v) || std::abs(v) > 10000000.0)
            throw std::invalid_argument("a NodeLayoutReplicator needs a finite transform inside the world");
}

} // namespace

BunchWriter NodeLayoutEmitter::actor_state(const NodeLayoutPlacement& placement, const BunchWriter* record) {
    BunchWriter out;
    out.write_bit(0);                                        // no checksum
    out.write_sip(kAuthServerIdHandle);
    out.write_uint32(placement.auth_server_id);
    out.write_sip(kReplicatedMovementHandle);
    // ActorMovementCodec::write with default MovementQuantization, not
    // NpcEmitter::rep_movement, which drops the trailing bRepAcceleration
    // bit -- exactly the distinction docs/node-layout-wire.md's own
    // grammar section draws (retail's FRepMovement here is 99 bits at
    // whole-centimetre width, and the accel bit is one of them).
    ActorMovement movement;
    movement.x = placement.x_cm;
    movement.y = placement.y_cm;
    movement.z = placement.z_cm;
    movement.yaw = placement.yaw_deg;
    ActorMovementCodec::write(out, movement);
    out.write_sip(kRemoteRoleHandle);
    out.write_bits(kSimulatedProxy, 3);
    out.write_sip(kRoleHandle);
    out.write_bits(kAuthority, 3);
    out.write_sip(kNodeGuidHandle);
    out.write_uint64(static_cast<uint64_t>(placement.node_guid));
    out.write_sip(0);
    if (record) out.write_bit_range(record->data(), 0, record->bit_pos());
    return out;
}

size_t NodeLayoutEmitter::build_payload(const NodeLayoutPlacement& placement, const BunchWriter* record,
                                       bool with_exports, BunchWriter& payload) {
    check(placement);
    size_t split = 0;
    if (with_exports) {
        // bHasNetworkChecksum is set on both entries, even the plugin's own
        // zero (docs/node-layout-wire.md, "Class defaults"); the level chain
        // is NpcEmitter::level_export(), the same three exports and flags
        // every dynamic world actor names.
        std::vector<ExportEntry> exports;
        ExportEntry cdo = NpcEmitter::asset_entry(
            {kCdoPath, kCdoId, kCdoChecksum, /*has_checksum=*/true, /*no_load=*/false});
        cdo.outer = std::make_unique<ExportEntry>(NpcEmitter::asset_entry(
            {kPluginPath, bootstrap::NetGUIDAllocator::kGameSystemsPlugin, 0, /*has_checksum=*/true,
             /*no_load=*/false}));
        exports.push_back(std::move(cdo));
        exports.push_back(NpcEmitter::level_export());
        PackageMapExporter::write_export_section(payload, exports);
        split = payload.bit_pos();
    }

    write_intrepid_guid(payload, placement.actor);
    write_intrepid_guid(payload, {kCdoId, 0, 0});             // archetype: the class default
    write_intrepid_guid(payload, {bootstrap::NetGUIDAllocator::kPersistentLevel, 0, 0});
    // ZeroRotation::Omitted: retail writes the has-rotation bit 0 outright
    // when yaw compresses to zero, on every one of the 8 pcap opens and all
    // 3 replay opens (docs/node-layout-wire.md, "SerializeNewActor and the
    // actor's own properties").
    NpcEmitter::write_spawn_transform(payload, placement.x_cm, placement.y_cm, placement.z_cm, placement.yaw_deg,
                                      /*scale=*/1.0, NpcEmitter::ZeroRotation::Omitted);

    const BunchWriter state = actor_state(placement, record);
    payload.write_bit(1);                                     // a rep layout stream
    payload.write_bit(1);                                     // the channel's actor itself
    payload.write_sip(state.bit_pos());
    payload.write_bit_range(state.data(), 0, state.bit_pos());
    return split;
}

std::vector<BunchWriter> NodeLayoutEmitter::build_open(const NodeLayoutPlacement& placement,
                                                       const BunchWriter* record, bool with_exports,
                                                       uint32_t channel, uint32_t ch_sequence) {
    if (!channel || channel > 32767) throw std::invalid_argument("invalid NodeLayoutReplicator channel");
    BunchWriter payload;
    const size_t split = build_payload(placement, record, with_exports, payload);
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

}} // namespace aoc::net
