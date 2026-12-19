// ============================================================================
//  net/emitters/event_chest_emitter.h
//
//  A world event's reward chest, Event_RewardCache_KaelarRVR_C (M3 of the
//  world-events study; features/dynamic_events/README.md): its open and the
//  one update a claim sends, held bit for bit to retail's (event collect
//  reward need pkt345 and aoc character event collect reward pkt145,
//  design generator*.json, test_event_reward_wire).
//  PROVEN in pkt345, Grumpy Grem Outbreak's chest:
//
//    exports     Default__Event_RewardCache_KaelarRVR_C (class checksum
//                3382407127, the town mailbox's: the same native parent,
//                INFERRED) under its package /Game/DesignAssets/Quests/
//                BaseObjects/Event_RewardCache_KaelarRVR (flags 5 each), then
//                four components under the actor (flags 7, the actor as the
//                outer with flags 6): Chest_Bottom, Root and
//                SM_HuKaelar_Props_N3_ChestBox_02_Top (1320743510 each) and
//                MapRegistrationComponentBP (2155686216). No level entry.
//                Ours adds a sixth, InteractableComponent's class
//                (InteractableComponentClass::export_entry): retail's IC
//                names its class by GUID alone because that client was sent
//                the class earlier in its session; one that never was drops
//                the connection (the loot pile's live bug,
//                docs/gathering-wire.md). Every open carries it, as a quest
//                object's and a board's do.
//    SerializeNewActor  the actor, the class default, PersistentLevel, the
//                location in tenths of a centimetre, no rotation.
//    the actor   231 bits: h1 AuthServerIDReplicated 0, h8 RemoteRole
//                SimulatedProxy, h16 Role 4, h19-h22 InteractableBaseGuid;
//                no movement, no twelve bits, no actor def.
//    the IC      a dynamic sub-object at actor + 2 (InteractableComponent's
//                class, by GUID: not exported in pkt345), 265 bits: h5 the ICD
//                (ICD_Event_PX_OpenRewardContainer_Idef), h14 input 0's PID
//                (Event_PX_OpenRewardContainer_Idef), h15 PublicInteraction
//                x4, the end -- and no FastMaps after it (ours adds the viewer's, below).
//    Root        actor + 4, 524 bits: h5 AttachChildren [Chest_Bottom, null],
//                h6 RelativeLocation as three doubles (the chest's exact
//                point), h7 RelativeRotation zero, the end.
//    the lid     actor + 6, 154 bits: h3 AttachParent Chest_Bottom, h13 1
//                (INFERRED bShouldBeAttached or bVisible), the end.
//    MapRegistrationComponentBP  actor + 8: an empty block with no rep
//                layout. The map registration (MapRegistration_Event_Rewards)
//                is on the wire nowhere in the open: whether the map draws
//                the "Claim Your Reward" icon from the Blueprint's defaults is
//                UNKNOWN.
//
//  Chest_Bottom has no block; Root and the lid name it. Retail's id for it is
//  a hashed stable one (9329236184079906326/55/...); here it is actor + 10 by
//  default, which the client resolves through this open's own export
//  (INFERRED: any exported id serves).
//
//  The viewer's maps (not in pkt345; live 2026-11-08). A connection's open adds, after the IC's rep layout, both of
//  its FastMaps naming the viewer: InteractVisibleStateMap (field 9) and InteractGameplayStateMap (field 10), each
//  ArrayKey 2, one item {ReplicationID 1, key 0 (input 0): {the viewer's CharacterGuid: true}} -- the pickup's IC
//  (PickupEmitter::interactable_state) bit for bit, and the shape every interactable this server opens with a working
//  F sends (quest objects, pickups, stations, boards, traders, the wagon, mounts). Without them the first live chest
//  (Goblin Grave Robbers, 2026-11-08 13:46) was drawn and never pressed: no 78 reached the server. Why, from the
//  client (game client, chestbug notes): on a client (net mode 3, protocol-ref) GetGameplayState
//  protocol-ref reads the gameplay map by input and then the local CharacterGuid, and a miss is false -- there is no
//  predicate fallback on that branch (PROVEN); its callers include CanPlayerInteract protocol-ref (that it gates this
//  press is INFERRED). Retail's server writes both entries itself when a character overlaps the IC's sphere
//  (protocol-ref, server only, PROVEN); pkt345 went to a player 22 m away, and the one claim capture shows no map
//  traffic on the chest's channel at all, so whether its entries came before that capture began is UNKNOWN. The
//  wagon (67a88384a) and the plot stations (docs/plot-actors.md) were the same symptom, fixed by these maps alone.
//  No viewer (the fixture test): retail's 265 bits, no maps.
//
//  After a claim (pkt145), the IC alone: h3 [u16 4] input 0 = {Status
//  0x08000004, bWasInteractedWith 1, InteractingPlayer the pawn}, the dynamic
//  sub-object's header again (`used_block`). Retail sent the actor's role
//  pair again 100 ms after the open (pkt355, 31 bits); this sends none of it
//  (INFERRED harmless).
// ============================================================================
#pragma once

#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc { namespace net {

struct EventChestPlacement {
    /// Dynamic (even, non-zero): the IC at + 2, Root + 4, the lid + 6, the map registration + 8, Chest_Bottom + 10.
    protocol::emit::FIntrepidNetworkGUID actor;
    std::string class_path =
        "/Game/DesignAssets/Quests/BaseObjects/Event_RewardCache_KaelarRVR.Event_RewardCache_KaelarRVR_C";
    /// The class default object's and its package's NetGUIDs; zero derives them from the paths
    /// (NpcEmitter::asset_object_id). The test sets retail's (0x7e3951534b94309d, 0x3f96412b1a702333).
    uint64_t class_default_id = 0, class_package_id = 0;
    uint32_t class_checksum = 3382407127u;
    /// The exact point (Root's RelativeLocation); SerializeNewActor carries it quantized.
    double x_cm = 0, y_cm = 0, z_cm = 0;
    /// h19-h22: stable, non-zero (PickupEmitter::base_guid_for).
    std::array<uint32_t, 4> base_guid{};
    /// h5 and h14[0]: the entry's ICD and its input's PID (world-event-sets.json `interact`).
    uint64_t component_def = 0x5429e874ee5101d7ULL;  // ICD_Event_PX_OpenRewardContainer_Idef
    uint64_t input = 0x5429e548d29f00a8ULL;          // Event_PX_OpenRewardContainer_Idef
    /// Chest_Bottom's NetGUID; unset: actor + 10.
    std::optional<protocol::emit::FIntrepidNetworkGUID> chest_bottom;
};

class EventChestEmitter {
public:
    static constexpr uint32_t kClassChecksum = 3382407127u;
    static constexpr uint32_t kSceneComponentChecksum = 1320743510u;  // Chest_Bottom, Root, the lid
    static constexpr uint32_t kMapRegistrationChecksum = 2155686216u;
    static constexpr uint64_t kInteractableOffset = 2, kRootOffset = 4, kTopOffset = 6, kMapRegistrationOffset = 8,
                              kChestBottomOffset = 10;
    static constexpr const char* kChestBottomPath = "Chest_Bottom";
    static constexpr const char* kRootPath = "Root";
    static constexpr const char* kTopPath = "SM_HuKaelar_Props_N3_ChestBox_02_Top";
    static constexpr const char* kMapRegistrationPath = "MapRegistrationComponentBP";
    /// The status word of a used input (PickupEmitter::kTakenStatus, MobLootCodec's interacted): 0x08000004 in pkt145.
    static constexpr uint32_t kUsedStatus = 0x08000004u;
    /// The viewer's maps: GuidBoolMapCodec::kLiveArrayKey, input 0's item (ReplicationID 1), as the pickups' at zone 0.
    static constexpr uint32_t kMapArrayKey = 2, kMapReplicationId = 1;
    static constexpr int64_t kMapInputKey = 0;
    /// The status word after `uses` presses: the count in the top five bits (held at 31) over 4 (INFERRED from the one
    /// use captured; CargoActorCodec::status_word counts by two).
    static constexpr uint32_t used_status(uint32_t uses) { return ((uses < 31 ? uses : 31u) << 27) | 4u; }

    static protocol::emit::FIntrepidNetworkGUID interactable(const protocol::emit::FIntrepidNetworkGUID& actor);
    static protocol::emit::FIntrepidNetworkGUID root(const protocol::emit::FIntrepidNetworkGUID& actor);
    static protocol::emit::FIntrepidNetworkGUID top(const protocol::emit::FIntrepidNetworkGUID& actor);
    static protocol::emit::FIntrepidNetworkGUID map_registration(const protocol::emit::FIntrepidNetworkGUID& actor);
    static protocol::emit::FIntrepidNetworkGUID chest_bottom(const EventChestPlacement& chest);

    /// Why `chest` is refused, or an empty string: every condition the builders throw std::invalid_argument for.
    static std::string refusal(const EventChestPlacement& chest);

    /// The actor's rep-layout stream, 231 bits.
    static protocol::emit::BunchWriter actor_state(const EventChestPlacement& chest);
    /// The IC's open stream: h5, h14, h15, the end (retail's 265 bits); with a `viewer`, then both maps naming them.
    static protocol::emit::BunchWriter interactable_state(
        const EventChestPlacement& chest, const std::optional<std::array<uint32_t, 4>>& viewer = std::nullopt);
    /// Root's stream, 524 bits.
    static protocol::emit::BunchWriter root_state(const EventChestPlacement& chest);
    /// The lid's stream, 154 bits.
    static protocol::emit::BunchWriter top_state(const EventChestPlacement& chest);
    /// The IC after a claim: h3's input 0 (`status`, used, `by` the presser's pawn), 226 bits for pkt145's.
    static protocol::emit::BunchWriter used_state(uint32_t status, const protocol::emit::FIntrepidNetworkGUID& by);
    /// That update as a content block on the chest's channel: the dynamic sub-object's header and the stream.
    static protocol::emit::BunchWriter used_block(const EventChestPlacement& chest, uint32_t status,
                                                  const protocol::emit::FIntrepidNetworkGUID& by);

    /// The export section, SerializeNewActor and the five blocks. `split` receives the export section's end bit; with
    /// `with_exports` false (a reopen on a channel the client knows the paths on) there is none and it is 0. `viewer`:
    /// the connection's CharacterGuid, which the IC's maps name (interactable_state); unset, pkt345's bits.
    static protocol::emit::BunchWriter build_payload(const EventChestPlacement& chest, size_t& split,
                                                     bool with_exports = true,
                                                     const std::optional<std::array<uint32_t, 4>>& viewer = std::nullopt);
    static std::vector<protocol::emit::BunchWriter> build_open(
        const EventChestPlacement& chest, uint32_t channel, uint32_t ch_sequence, bool with_exports = true,
        const std::optional<std::array<uint32_t, 4>>& viewer = std::nullopt);
};

}}  // namespace aoc::net
