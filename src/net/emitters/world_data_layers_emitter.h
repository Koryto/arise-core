#pragma once
// ============================================================================
//  net/emitters/world_data_layers_emitter.h
//
//  The open of the level's `WorldDataLayers` actor: the one thing that tells
//  a client which data layers are active, and so which World Partition cells
//  it may stream in. Retail opens it at world entry (fixtures/reference trace
//  pkts 478-480, resent unchanged at 1618-1619) and again after every hand-over
//  between server workers; a client that never gets it keeps every data layer
//  unloaded (world/data_layers.h, docs/world-data-layers.md).
//
//  What goes on the wire, as retail sent it (pkt 1618 bunch 3 + pkt 1619
//  bunch 0, channel 220, 497 + 2783 bits):
//
//    fragment 0  [open bunch header, bPartialInitial, bHasPackageMapExports]
//                [export section: one entry, the actor by its path
//                 "WorldDataLayers" under PersistentLevel]       497 bits
//    fragment 1  [continuation header, bPartialFinal]
//                [SerializeNewActor: the actor's GUID alone -- it is a
//                 stably named level actor, found by name, so there is no
//                 archetype, level or transform]
//                [actor block, 2637 bits with three layers]
//
//  The actor block, handles from the client's own class registration
//  (design generator handles ...): AuthServerIDReplicated 1
//  (32 bits, 0), RemoteRole 8 and Role 16 (three bits each, docs/
//  client-restart-live.md), RepActiveDataLayerNames 19, RepLoadedDataLayerNames
//  20, RepEffectiveActiveDataLayerNames 21, RepEffectiveLoadedDataLayerNames 22.
//  An array is [handle][u16 ArrayNum][element handle i+1][FName]...[0]; an
//  empty one keeps the class default and is not sent -- retail sends 19 and
//  21 and neither Loaded array.
//
//  "Effective" is the state after a parent layer's: with no parent anywhere
//  (all seven layers are top level, design generator), it is
//  the layer's own, and both arrays carry the same names.
//
//  Pure static builders, so the test can build the bits with retail's
//  channel and sequence and hold them against the capture
//  (test_world_data_layers_emitter).
// ============================================================================
#include "net/emitters/actor_replication_constants.h"
#include "protocol/emit/bunch_writer.h"

#include <cstdint>
#include <string>
#include <vector>

namespace aoc { namespace net {

class WorldDataLayersEmitter {
public:
    /// The channel this server opens it on, the same on every connection.
    /// Any free one serves -- retail's was 220 -- and 24 is free on every
    /// connection: 3, 19, 21 and 23 are the controller, pawn, PlayerState
    /// and GameState, and the allocated ranges start at the roster's 100
    /// (net/npc/population_channels.h). A new session's
    /// ClientState::init_sequences forgets its count with the rest below
    /// the lingering zones, so every session opens it afresh.
    static constexpr uint32_t kChannel = 24;

    // ── The actor, as retail exports it (pkt 1618): a static GUID, the same
    //    in fixtures/reference trace and in two other protocol observations, so
    //    content addressed like the class ids of EmberspringEmitter ──
    static constexpr uint64_t    kActorId = 8241822944421618499ULL;
    static constexpr const char* kPath = "WorldDataLayers";
    static constexpr uint32_t    kChecksum = 580431011u;

    static constexpr uint32_t kAuthServerIdHandle = ActorReplicationConstants::kAuthServerIdHandle;
    static constexpr uint32_t kRemoteRoleHandle = ActorReplicationConstants::kRemoteRoleHandle;
    static constexpr uint32_t kRoleHandle = ActorReplicationConstants::kRoleHandle;
    static constexpr uint32_t kActiveHandle = 19;
    static constexpr uint32_t kLoadedHandle = 20;
    static constexpr uint32_t kEffectiveActiveHandle = 21;
    static constexpr uint32_t kEffectiveLoadedHandle = 22;
    /// ENetRole as this client numbers it (docs/client-restart-live.md): the
    /// client applies RemoteRole to its own Role, so the actor is a simulated
    /// proxy there, with the server as its authority -- retail's 1 and 4.
    static constexpr uint32_t kSimulatedProxy = ActorReplicationConstants::kSimulatedProxy;
    static constexpr uint32_t kAuthority = ActorReplicationConstants::kAuthority;

    /// The actor's rep-layout stream: the roles, then every non-empty array.
    static protocol::emit::BunchWriter properties(const std::vector<std::string>& activated,
                                                  const std::vector<std::string>& loaded);

    /// The two fragments of the open, headers included. `ch_sequence` is the
    /// first fragment's; a fresh channel starts at
    /// NpcEmitter::kFirstChannelSequence like every other open.
    static std::vector<protocol::emit::BunchWriter> build_open(const std::vector<std::string>& activated,
                                                               const std::vector<std::string>& loaded,
                                                               uint32_t channel, uint32_t ch_sequence);
};

}} // namespace aoc::net
