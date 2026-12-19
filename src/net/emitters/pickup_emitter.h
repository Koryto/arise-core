// ============================================================================
//  net/emitters/pickup_emitter.h
//
//  The open of one discarded weapon or tool lying at a starting area
//  (world/world_pickups.h, docs/starter-quests.md "Weapon pick-ups"): a
//  Despawning_Interactable_Sparkly_ANV_FTUE_Discarded*_C, an
//  AInteractableStateMachineBase, a plain actor opened the Emberspring's and
//  the stations' way. Every bit below is held against retail's opens of the
//  kind at the Aela Gateway (fixtures/reference trace, CL439850; the Warped
//  Wand at pkt342-343 in test_world_pickups).
//
//    fragment 0  the export section: the class default object and its
//                package (the class checksum 2621181968, all 16 classes the
//                replay opens), PersistentLevel <- Verra_World_Master <- its
//                package, and the two components under the actor:
//                  actor+2 InteractableComponent         checksum 2170799233
//                  actor+4 SynchronizedMontageComponent  checksum 1817361632
//    fragment 1  SerializeNewActor (actor, archetype = the CDO, level; the
//                location and all three rotation axes, the pickup lying as
//                it fell), then two blocks:
//                  the actor:  [0] h1 AuthServerIDReplicated u32 0, h2
//                              bReplicateMovement 1, h7 FRepMovement (whole
//                              centimetres, the rotation a byte an axis, no
//                              velocity), h16 Role 2 and the twelve bits every
//                              plain actor sends, h19-h22 InteractableBaseGuid
//                              (an FGuid a word each), h23
//                              InteractableActorDefId.Guid (t154), h26 the
//                              InteractableComponent, h27 the
//                              SynchronizedMontageComponent, h28 the
//                              StatsComponent -- none, the null reference --,
//                              end (816 to 840 bits, as retail's);
//                  the IC:     retail's own property stream for the kind (h5
//                              the ICD, h14 its input with the PID and the
//                              GameplayRequirements "Has no <item>"), or for a
//                              kind no CL439850 capture opens, the ICD and PID
//                              alone with PublicInteraction on all four inputs
//                              (NpcInteractableCodec, the vendors' shape);
//                              then fields 9 and 10, the viewer visible and
//                              able to take it or not.
//  The SynchronizedMontageComponent sends nothing, as in retail's opens.
//
//  A take (net/game_server/world_pickups.inl) is retail's order: the 236 Add
//  with its "Acquired" toast, 96 ClientOnDoInteract on the pawn (`on_do_
//  interact`: [1][the IC][1][the actor][0 no ZoneID], 259 bits, the traced
//  Divine Gate takes), the IC's status (`taken_update`), and the actor closed
//  for everyone, reason Destroyed.
// ============================================================================
#pragma once

#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/net_guid_allocator.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc { namespace net {

/// Everything that makes one pickup's open its own.
struct PickupActorPlacement {
    /// Dynamic; the IC and the montage component are the GUIDs at ObjectId
    /// + 2 and + 4, retail's own layout (the Wand: 10293948 and 10293950).
    protocol::emit::FIntrepidNetworkGUID actor;
    /// "/Game/<package path>.<Class>_C".
    std::string class_path;
    /// The class default object's and its package's NetGUIDs. Zero: derived
    /// from the paths (NpcEmitter::asset_object_id), as a creature's are.
    uint64_t class_default_id = 0, class_package_id = 0;
    uint32_t class_checksum = 2621181968u;
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double pitch_deg = 0, yaw_deg = 0, roll_deg = 0;
    /// AInteractableStateMachineBase::InteractableBaseGuid: stable, non-zero.
    std::array<uint32_t, 4> base_guid{};
    /// InteractableActorDefId.Guid (t154).
    uint64_t actor_def = 0;
    /// The IC: the ICD, its one input's PID and index.
    uint64_t icd = 0, pid = 0;
    int32_t zone = 0;
    /// Retail's IC property stream for the kind, up to its maps; empty: the
    /// ICD and PID alone.
    std::vector<uint8_t> ic_rep_layout;
    size_t ic_rep_layout_bits = 0;
};

/// The IC's two FastMaps for the viewer: visible, and whether they may take
/// it (false while they hold one). No viewer: both sent empty.
struct PickupMaps {
    std::optional<std::array<uint32_t, 4>> viewer;
    bool usable = true;
    uint32_t array_key = 2;   // GuidBoolMapCodec::kLiveArrayKey
    uint32_t replication_id = 1;
};

class PickupEmitter {
public:
    static constexpr uint32_t kInteractableChecksum = 2170799233u;
    static constexpr uint32_t kMontageChecksum = 1817361632u;
    static constexpr uint64_t kInteractableOffset = 2, kMontageOffset = 4;
    /// ClientOnDoInteract, the pawn's net function 96 (CL439850's table,
    /// design generator).
    static constexpr uint32_t kClientOnDoInteract = 96;
    /// The IC's InputEffectStatuses[input].Status retail sends after a take:
    /// a use count of one in the top five bits over 4 (the traced takes).
    static constexpr uint32_t kTakenStatus = 0x08000004u;

    static protocol::emit::FIntrepidNetworkGUID mint(const protocol::PlayerNetGuidBlock& block);
    static protocol::emit::FIntrepidNetworkGUID interactable(const protocol::emit::FIntrepidNetworkGUID& actor);
    static protocol::emit::FIntrepidNetworkGUID montage(const protocol::emit::FIntrepidNetworkGUID& actor);
    /// A stable InteractableBaseGuid from the spawn record and the
    /// placement's index; never zero.
    static std::array<uint32_t, 4> base_guid_for(uint64_t spawn, uint64_t index);

    /// The actor's rep-layout stream.
    static protocol::emit::BunchWriter actor_state(const PickupActorPlacement& pickup);
    /// The IC's stream: the rep layout, then the two maps.
    static protocol::emit::BunchWriter interactable_state(const PickupActorPlacement& pickup, const PickupMaps& maps);
    /// The open's payload, the export section first; `split` is where the
    /// exports end.
    static protocol::emit::BunchWriter build_payload(const PickupActorPlacement& pickup, const PickupMaps& maps,
                                                     size_t& split);
    /// The open in its fragments, headers included, ready to send.
    static std::vector<protocol::emit::BunchWriter> build_open(const PickupActorPlacement& pickup, uint32_t channel,
                                                               uint32_t ch_sequence, const PickupMaps& maps);
    /// The IC's update to its taker, as a content block for the pickup's
    /// channel: InputEffectStatuses[input] -- the status, used, by the taker's
    /// pawn -- and the gameplay map's item for the taker, false.
    static protocol::emit::BunchWriter taken_update(const PickupActorPlacement& pickup,
                                                    const protocol::emit::FIntrepidNetworkGUID& pawn,
                                                    const std::array<uint32_t, 4>& taker, uint32_t base_key);
    /// 96 ClientOnDoInteract's parameters: the IC, the actor, no ZoneID.
    static protocol::emit::BunchWriter on_do_interact(const protocol::emit::FIntrepidNetworkGUID& interactable,
                                                      const protocol::emit::FIntrepidNetworkGUID& actor);
};

}}  // namespace aoc::net
