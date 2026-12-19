// ============================================================================
//  features/nodes/wire/node_layout_emitter.h
//
//  The open of one node's `ANodeLayoutReplicator`: the actor that carries a
//  node's buildings and the `Landscape_Platforms` level instance that fills
//  the hole every node town has in the main landscape at every level.
//  Without it the client never instantiates that level and the hole stays
//  empty (docs/node-layout-wire.md).
//
//  What goes on the wire, as retail sent it (docs/node-layout-wire.md,
//  "Grammar" and "Evidence index" -- 8 pcap opens, all first opens with
//  exports, plus 4 more of a dormancy-wake reopen itself
//  (protocol notes, design generator's
//  `process_mayor_reopen`): `with_exports=false` is exactly what retail's own
//  reopen sends -- no export section, but still a full SerializeNewActor and
//  actor content block, all five handles resent -- confirmed live rather than
//  extrapolated as this comment used to say):
//
//    fragment 0  [open bunch header, bPartialInitial, bHasPackageMapExports]
//                [export section: Default__NodeLayoutReplicator <- its
//                 package, PersistentLevel <- Verra_World_Master <- its
//                 package (NpcEmitter::level_export)]
//    fragment 1+ [continuation header(s)]
//                [SerializeNewActor: actor / archetype (the CDO) / level
//                 GUIDs, quantized location, compressed rotation --
//                 ZeroRotation::Omitted, retail's own convention on every
//                 capture with yaw 0]
//                [actor block: AuthServerIDReplicated, ReplicatedMovement,
//                 RemoteRole, Role, NodeGuid, then the one
//                 LayoutAssetSetGuids field record when there is one --
//                 features/nodes/wire/node_layout_codec.h builds it, this file
//                 only splices it in]
//
//  Large opens (Wildport's is 68 items, ~58 Kbits) go through
//  NpcEmitter::open_fragments the same as everything else that can outgrow
//  two fragments (docs/gathering-wire.md "N-fragment opens").
//
//  Everything here is a pure static builder, so the test can build the bits
//  from a fixture's own semantic values and hold them against the capture
//  (test_node_layout_emitter).
// ============================================================================
#pragma once

#include "net/emitters/actor_replication_constants.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <cstdint>
#include <vector>

namespace aoc { namespace net {

/// Everything that makes one node's open different from another's.
struct NodeLayoutPlacement {
    /// Dynamic; this actor carries no sub-object.
    protocol::emit::FIntrepidNetworkGUID actor;
    /// `NodeGuid`, handle 25: the `CityNodeRecord` this replicator is for.
    int64_t node_guid = 0;
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double yaw_deg = 0;
    /// `AuthServerIDReplicated`, handle 1. Kept a field, not a constant zero:
    /// retail's own captures split 8/11 non-zero to 3/11 zero (this server's
    /// own extraction found 24 and 52 among the non-zero ones,
    /// docs/node-layout-wire.md's own risk list undersold it as "untested"
    /// rather than "seen and not yet explained"); which value this server's
    /// own connections should send is step 7's decision, not this file's.
    uint32_t auth_server_id = 0;
};

class NodeLayoutEmitter {
public:
    // ── The class, as retail exports it in every one of the 8 pcap opens
    //    this repo has (docs/node-layout-wire.md, "Class defaults"); its
    //    outer's NetGUID is bootstrap::NetGUIDAllocator::kGameSystemsPlugin ──
    static constexpr const char* kCdoPath = "Default__NodeLayoutReplicator";
    static constexpr uint64_t    kCdoId = 1074022900247277291ULL;
    static constexpr uint32_t    kCdoChecksum = 4242000812u;
    static constexpr const char* kPluginPath = "/Script/GameSystemsPlugin";

    // ── AActor's own handles this class sends, none of AttachmentReplication/
    //    Owner/Instigator among them (design generator derives
    //    them from the client's registration; docs/node-layout-wire.md,
    //    "SerializeNewActor and the actor's own properties"), and the one
    //    handle that is this class's own (fields LayoutAssetSetGuids next to
    //    it, field 13 of 16 after the CPF_REP_SKIP fix -- docs/node-layout-wire.md
    //    "The one custom-delta record: header") ──
    static constexpr uint32_t kAuthServerIdHandle = ActorReplicationConstants::kAuthServerIdHandle;
    static constexpr uint32_t kReplicatedMovementHandle = 7;
    static constexpr uint32_t kRemoteRoleHandle = ActorReplicationConstants::kRemoteRoleHandle;
    static constexpr uint32_t kRoleHandle = ActorReplicationConstants::kRoleHandle;
    static constexpr uint32_t kNodeGuidHandle = 25;
    /// ENetRole as this client numbers it: RemoteRole is a simulated proxy
    /// (the server's authority), Role is the authority itself -- retail's 1
    /// and 4 on every capture.
    static constexpr uint32_t kSimulatedProxy = ActorReplicationConstants::kSimulatedProxy;
    static constexpr uint32_t kAuthority = ActorReplicationConstants::kAuthority;

    /// The actor's own rep-layout stream -- the five handles above, then
    /// `*record`'s own bits spliced straight in when it is not null (a field
    /// record is already `[SerializeInt(13,16)][SIP len][flag][body]`
    /// complete in itself; there is nothing to wrap it in). Null is a
    /// design-empty item list, which retail never sends a field for at all
    /// (docs/node-layout-wire.md, "Empty means no field").
    static protocol::emit::BunchWriter actor_state(const NodeLayoutPlacement& placement,
                                                   const protocol::emit::BunchWriter* record);

    /// The whole bunch payload -- exports when `with_exports`, then
    /// SerializeNewActor and the actor's content block -- appended to
    /// `payload` (which the caller starts empty). Returns the export split
    /// (`payload.bit_pos()` right after the export section), or 0 when
    /// `with_exports` is false: `NpcEmitter::open_fragments`'s own
    /// convention for "no export section at all", not an export section
    /// that failed to fit.
    static size_t build_payload(const NodeLayoutPlacement& placement,
                                const protocol::emit::BunchWriter* record,
                                bool with_exports, protocol::emit::BunchWriter& payload);

    /// The fragments of the open, headers included, ready to send.
    /// `ch_sequence` is the first fragment's own, the same convention every
    /// other emitter's `build_open` uses.
    static std::vector<protocol::emit::BunchWriter> build_open(
        const NodeLayoutPlacement& placement, const protocol::emit::BunchWriter* record,
        bool with_exports, uint32_t channel, uint32_t ch_sequence);
};

}} // namespace aoc::net
