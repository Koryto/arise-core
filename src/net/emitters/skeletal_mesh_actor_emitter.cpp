// ============================================================================
//  net/emitters/skeletal_mesh_actor_emitter.cpp -- see
//  skeletal_mesh_actor_emitter.h and docs/skeletal-mesh-actors.md.
// ============================================================================
#include "net/emitters/skeletal_mesh_actor_emitter.h"
#include "net/npc/npc_emitter.h"

#include <stdexcept>

namespace aoc { namespace net {

using protocol::emit::BunchWriter;
using protocol::emit::write_intrepid_guid;

BunchWriter SkeletalMeshActorEmitter::properties(uint64_t mesh_object_id) {
    BunchWriter out;
    out.write_bit(0);                     // no checksum
    out.write_sip(kRemoteRoleHandle);
    out.write_bits(kSimulatedProxy, 3);
    out.write_sip(kRoleHandle);
    out.write_bits(kAuthority, 3);
    out.write_sip(kReplicatedMeshHandle);
    write_intrepid_guid(out, {mesh_object_id, 0, 0});
    out.write_sip(0);
    return out;
}

size_t SkeletalMeshActorEmitter::build_payload(const SkeletalMeshActorPlacement& placement, BunchWriter& out,
                                               size_t* exports_end_bit) {
    if (!placement.actor.ObjectId) throw std::invalid_argument("a SkeletalMeshActor needs its actor GUID");
    ClassSpawnOptions options;
    options.scale = placement.scale;
    options.assets.push_back(placement.mesh);
    const BunchWriter state = properties(NpcEmitter::asset_path_object_id(placement.mesh));
    return NpcEmitter::build_class_payload(kClassPath, placement.actor, placement.x_cm, placement.y_cm,
                                           placement.z_cm, placement.yaw_deg, out, exports_end_bit, &state,
                                           &options);
}

std::vector<BunchWriter> SkeletalMeshActorEmitter::build_open(const SkeletalMeshActorPlacement& placement,
                                                              uint32_t channel, uint32_t ch_sequence) {
    if (!channel || channel > 32767) throw std::invalid_argument("invalid SkeletalMeshActor channel");
    BunchWriter payload;
    size_t split = 0;
    build_payload(placement, payload, &split);
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

}} // namespace aoc::net
