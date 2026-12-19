#pragma once
// ============================================================================
//  net/emitters/skeletal_mesh_actor_emitter.h
//
//  The open of an engine `ASkeletalMeshActor` wearing a mesh the server
//  names: how a creature whose mesh no Blueprint class in the client uses --
//  the Kraken, SK_NPC_Kraken_A_0 -- is put into the world
//  (docs/skeletal-mesh-actors.md).
//
//  The class replicates four properties of its own after AActor's eighteen
//  commands, all Net, in offset order (client type layout
//  client type layout):
//
//      ReplicatedMesh        19   USkeletalMesh*, RepNotify
//      ReplicatedPhysAsset   20
//      ReplicatedMaterial0   21
//      ReplicatedMaterial1   22
//
//  AActor is eighteen commands by the client's own error report
//  (protocol/emit/lingering_effect_codec.h), and 19 as the first handle of a
//  direct AActor subclass is what retail's WorldDataLayers open carries
//  (world_data_layers_emitter.h: RepActiveDataLayerNames 19).
//  `OnRep_ReplicatedMesh` hands the mesh to the actor's SkeletalMeshComponent,
//  and the mesh brings its own physics asset and materials, so 20-22 are not
//  sent.
//
//  The actor's stream, its roles as retail's Emberspring open has them
//  (emberspring_emitter.cpp: RemoteRole 8 = SimulatedProxy, Role 16 =
//  Authority) and the mesh as a 128-bit reference to an asset exported in
//  the same open, the way a rider's animation class travels
//  (MountLinkCodec::rider_interaction):
//
//      0 | SIP 8, 3 bits 1 | SIP 16, 3 bits 4 | SIP 19, GUID{mesh, 0, 0} | SIP 0
//
//  No animation travels. The class replicates none, and every replicated
//  property of this client that can animate a mesh needs a montage, a
//  character with an animation Blueprint, or a level sequence -- the Kraken
//  has two swim sequences and none of those (docs/skeletal-mesh-actors.md,
//  "No animation"). So the mesh stands in its reference pose, with no
//  health or target, and nothing of it the server tracks but where it is.
//
//  Pure static builders, so a test can take the bits apart
//  (test_skeletal_mesh_actor_emitter).
// ============================================================================
#include "net/emitters/actor_replication_constants.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace aoc { namespace net {

/// One actor: the GUID it goes out under, the mesh it wears as
/// "<package>.<object>", and where it stands.
struct SkeletalMeshActorPlacement {
    protocol::emit::FIntrepidNetworkGUID actor;
    std::string mesh;
    double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
    double scale = 1.0;
};

class SkeletalMeshActorEmitter {
public:
    static constexpr const char* kClassPath = "/Script/Engine.SkeletalMeshActor";

    static constexpr uint32_t kRemoteRoleHandle = ActorReplicationConstants::kRemoteRoleHandle;
    static constexpr uint32_t kRoleHandle = ActorReplicationConstants::kRoleHandle;
    static constexpr uint32_t kReplicatedMeshHandle = 19;
    static constexpr uint32_t kSimulatedProxy = ActorReplicationConstants::kSimulatedProxy;
    static constexpr uint32_t kAuthority = ActorReplicationConstants::kAuthority;

    /// The actor's rep-layout stream: the roles, then the mesh by its id.
    static protocol::emit::BunchWriter properties(uint64_t mesh_object_id);

    /// The open's payload, bunch headers aside: the export section (the
    /// class default, the level, the mesh; `exports_end_bit` bits), then
    /// SerializeNewActor with the placement's transform and scale, then the
    /// stream above. Returns its length in bits.
    static size_t build_payload(const SkeletalMeshActorPlacement& placement, protocol::emit::BunchWriter& out,
                                size_t* exports_end_bit);

    /// That payload as the open's fragments, split after the export section
    /// like every open here. `ch_sequence` is the first fragment's.
    static std::vector<protocol::emit::BunchWriter> build_open(const SkeletalMeshActorPlacement& placement,
                                                               uint32_t channel, uint32_t ch_sequence);
};

}} // namespace aoc::net
