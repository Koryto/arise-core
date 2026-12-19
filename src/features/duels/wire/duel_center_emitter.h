#pragma once
// ============================================================================
//  features/duels/wire/duel_center_emitter.h
//
//  The DuelCenter, BP_DuelCenter_C (docs/duels.md "The DuelCenter"): the actor a duel is replicated on. Its open, and the two updates of a
//  duel's life, held bit for bit to retail's (src/protocol/tools/captured_duel_*, design generator, test_duel_wire).
//
//    SerializeNewActor  the actor, the archetype (the class default object), PersistentLevel, the location only: no rotation, scale or velocity
//                (captured_duel_open_f170: 87 transform bits).
//    exports     none in frame 170, because that client already had the class; the first open of a connection carries them: the class default
//                `Default__BP_DuelCenter_C` (NetGUID 5467484591009643573, flags 5, checksum 3558550473) inside its package
//                `/Game/GameBlueprints/PC/BP_DuelCenter` (NetGUID 15227951865786497467, flags 5, checksum 0). Source: skill_aoc_cleric_ability_
//                rotation_20260204_142347.pcap frame 4991, ch11, a partial chain of 2573 bits whose first 1065 are that section and whose last 1508
//                are an open of frame 170's shape (captured_duel_open_cleric_pkt4991). The level is not exported.
//    the actor   1019 bits, no components: h1 AuthServerIDReplicated 0; h8 RemoteRole SimulatedProxy; h15 Owner and h18 Instigator, the requester's
//                pawn; h16 Role Authority; then `FDuel Duel` flattened (RepNotify, client type layout): h19-h22 InstanceGuid
//                A-D, h23 Participants `[u16 2]` and the twelve element handles 1-12 as [SIP], six to an element -- Role (2 bits), CharacterGuid A-D
//                (u32 each), ExitRadiusTimestamp (f64) -- closed by a [SIP 0]. h24 SyncBeginTime and h25 bIsActive are absent at the open.
//    updates     SyncBeginTime alone (the accept: frame 264, 91 bits as a block) and bIsActive alone (the start: frame 598, 28 bits), each an actor
//                block, `LingeringEffectCodec::actor_block`'s shape.
//    the close   a reliable close with no data and reason 0 (frame 1694, captured_duel_center_close_f1694).
//
//  FDuel has no state enum: invited while SyncBeginTime is 0, counting down once it is set, fighting once bIsActive (docs/duels.md).
// ============================================================================
#include "features/duels/wire/duel_rpc_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace aoc::duels {

/// One FDuelParticipant (client type layout).
struct DuelParticipantState {
    /// EDuelParticipantRole, 2 bits on the wire: Instigator 0, Recipient 1 (structs.hpp:6055-6063).
    uint8_t role = 0;
    Guid character{};
    /// Retail's -1.0 for both, never changed in the capture.
    double exit_radius_timestamp = -1.0;
};

struct DuelCenterPlacement {
    /// Dynamic (even, non-zero).
    protocol::emit::FIntrepidNetworkGUID actor;
    /// h15 Owner and h18 Instigator: the requester's pawn, as the receiving connection knows it (frame 170: its own). The null reference when this
    /// connection holds no body for the requester (the recipient's, before it has seen the requester): INFERRED harmless, the capture is the requester's side.
    protocol::emit::FIntrepidNetworkGUID owner;
    /// The point, in cm; SerializeNewActor carries it quantized to a tenth.
    double x_cm = 0, y_cm = 0, z_cm = 0;
    /// FDuel.InstanceGuid, h19-h22: the duel's own GUID (the one DuelGuid on the characters carries too).
    Guid instance{};
    /// [0] the Instigator (the requester), [1] the Recipient.
    std::array<DuelParticipantState, 2> participants{};
    /// The class default object's and its package's NetGUIDs. Retail's, the default: only that they are stable matters
    /// (NpcEmitter::asset_object_id), and retail's are what a client that already holds the class knows it by.
    uint64_t class_default_id = 5467484591009643573ULL;   // frame 170's archetype, 4991's export
    uint64_t class_package_id = 15227951865786497467ULL;  // frame 4991's export
};

class DuelCenterEmitter {
public:
    /// The archetype (docs/duels.md; the cleric capture's export): the Blueprint class, and the checksum of its class default.
    static constexpr const char* kClassPath = "/Game/GameBlueprints/PC/BP_DuelCenter.BP_DuelCenter_C";
    static constexpr uint32_t kClassChecksum = 3558550473u;  // 0xD41B2BC9, the class default's export, frame 4991

    /// FDuel's handles on ADuelCenter (design generator layout of ADuelCenter, docs/duels.md): the AActor ones the open writes, and
    /// the Duel struct's 19 to 25.
    static constexpr uint32_t kAuthServerId = 1, kRemoteRole = 8, kOwner = 15, kRole = 16, kInstigator = 18;
    static constexpr uint32_t kInstanceGuidFirst = 19, kParticipants = 23, kSyncBeginTime = 24, kIsActive = 25;
    /// ENetRole, 3 bits (client type layout): RemoteRole is ROLE_SimulatedProxy 1 and Role ROLE_Authority 4.
    static constexpr uint32_t kSimulatedProxy = 1, kAuthority = 4, kRoleBits = 3;
    /// EDuelParticipantRole is two bits (the stream's 1019 bits only add up with two).
    static constexpr int kParticipantRoleBits = 2;
    /// Commands per participant element: Role, CharacterGuid A-D, ExitRadiusTimestamp.
    static constexpr uint32_t kElementCommands = 6;

    /// Why `placement` is refused, or an empty string: every condition the builders throw std::invalid_argument for.
    static std::string refusal(const DuelCenterPlacement& placement);

    /// The actor's rep-layout stream at the open, 1019 bits (captured_duel_open_f170).
    static protocol::emit::BunchWriter actor_state(const DuelCenterPlacement& placement);
    /// The accept: SyncBeginTime (h24) alone, as the synchronized clock's seconds; as a block 91 bits (captured_duel_center_sync_begin_f264).
    static protocol::emit::BunchWriter sync_begin_time(double seconds);
    /// The start: bIsActive (h25) alone, set; as a block 28 bits (captured_duel_center_active_f598).
    static protocol::emit::BunchWriter active();

    /// The export section, SerializeNewActor and the actor block. `split` receives the export section's end bit (1065 with exports); with
    /// `with_exports` false (a connection that already holds the class: frame 170) there is none and it is 0.
    static protocol::emit::BunchWriter build_payload(const DuelCenterPlacement& placement, size_t& split, bool with_exports = true);
    static std::vector<protocol::emit::BunchWriter> build_open(const DuelCenterPlacement& placement, uint32_t channel,
                                                               uint32_t ch_sequence, bool with_exports = true);
};

}  // namespace aoc::duels
