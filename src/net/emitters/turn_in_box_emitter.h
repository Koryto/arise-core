// ============================================================================
//  net/emitters/turn_in_box_emitter.h
//
//  The open of one Commission Drop Box (docs/crafting.md C5a): TurnInBox_C,
//  an AInteractableStateMachineBase, as retail's opens of it
//  (design generator: joeva pkt600, the legacy box of
//  Aven's End, Briarmoor and the outposts' ArtisanPOI set; joeva pkt1126,
//  the commission box of the villages and the Emberspring set;
//  board_build.py rebuilds their blocks):
//
//    exports     the class default object and its package (checksum
//                2621181968), PersistentLevel, and three components under
//                the actor: InteractableComponent at +2 (2170799233),
//                SynchronizedMontageComponent at +4 (1817361632, no block),
//                AoCNodePlot at +12 (1444036328)
//    the actor   AActor's handles, InteractableBaseGuid h19-h22 (stable per
//                spawn), InteractableActorDefId.Guid h23 (the IAD), h26 the
//                IC and h27 the montage component (their whole GUIDs), h28
//                StatsComponent null, h29 Instigators: [u16 n] and n null
//                weak pointers ([SIP i+1][128 bits 0]), [SIP0]; end
//    the IC      stable at +2: a legacy box's [h3?][SIP14 u16 4 [SIP6 u64
//                Interaction_Not_Set][SIP12 3 bits 2] SIP0][h15][SIP0]; a
//                commission box's h5 ICD_PID_CommisionTurnInBox and h14
//                PID_CommisionTurnInBox instead; maps 9/10
//    NodePlot    at +12: the node, and the plot and building when set
//
//  F on either sends 78; the answer is 191 ClientOpenCommissionTurnInWindow
//  (commissions.inl).
//
//  `with_exports` false is a dormant box's reopen: no export section (the
//  client has the five from the first open, as it has every actor kind's;
//  docs/gathering-wire.md "Destroying a dormant actor"), and everything after
//  it the same bits -- SerializeNewActor, the actor, the IC, NodePlot -- with
//  bHasPackageMapExports 0, as a station's wake is
//  (PlotActorEmitter::station_payload).
// ============================================================================
#pragma once

#include "net/emitters/commission_board_emitter.h"
#include "net/emitters/crafting_station_emitter.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/net_guid_allocator.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc { namespace net {

struct TurnInBoxPlacement {
    /// Dynamic; the IC is ObjectId + 2, the montage component + 4, AoCNodePlot
    /// + 12, all stably named.
    protocol::emit::FIntrepidNetworkGUID actor;
    std::string class_path = "/Game/DesignAssets/Quests/Commissions/TurnInBox.TurnInBox_C";
    uint64_t class_default_id = 0, class_package_id = 0;  // 0: from the paths
    uint32_t class_checksum = 2621181968u;
    double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
    bool replicate_movement = true;
    std::array<uint32_t, 4> box_guid{};      // InteractableBaseGuid
    uint64_t actor_def = 0;                  // h23 InteractableActorDefId.Guid (the IAD)
    uint16_t instigators = 0;                // h29's count of null weak pointers
    uint64_t node = 0, plot = 0, building = 0;
    /// The IC: a legacy box's Interaction_Not_Set in mode 2, no h5; a
    /// commission box's ICD (h5) and PID.
    uint64_t interaction_def = 0;
    uint64_t input = 0;
    std::optional<uint8_t> mounted_interaction_mode;
    std::optional<uint32_t> effect_status;   // h3, when asked
};

class TurnInBoxEmitter {
public:
    static constexpr uint32_t kInteractableChecksum = 2170799233u;
    static constexpr uint32_t kMontageChecksum = 1817361632u;
    static constexpr uint32_t kNodePlotChecksum = 1444036328u;
    static constexpr uint64_t kInteractableOffset = 2, kMontageOffset = 4, kNodePlotOffset = 12;
    /// Retail's h3 [0].Status on the two boxes captured (pkt600, pkt1126).
    static constexpr uint32_t kRetailEffectStatus = 0x40000004u;

    static protocol::emit::FIntrepidNetworkGUID mint(const protocol::PlayerNetGuidBlock& block);
    static protocol::emit::FIntrepidNetworkGUID interactable(const protocol::emit::FIntrepidNetworkGUID& actor);
    static protocol::emit::FIntrepidNetworkGUID montage(const protocol::emit::FIntrepidNetworkGUID& actor);
    static protocol::emit::FIntrepidNetworkGUID node_plot(const protocol::emit::FIntrepidNetworkGUID& actor);
    static std::array<uint32_t, 4> box_guid_for(uint64_t spawn, uint64_t node);

    /// Why `box` is refused, or an empty string: every condition on the
    /// placement that build_payload and build_open (and the three *_state
    /// functions) throw std::invalid_argument for, with the same text, so a
    /// caller that must not throw asks first. Not part of it: the channel
    /// build_open is given, and the shared encoder's size limits
    /// (NpcEmitter::open_fragments), which only an absurdly long class path
    /// or an Instigators count in the hundreds reaches.
    static std::string refusal(const TurnInBoxPlacement& box);

    static protocol::emit::BunchWriter actor_state(const TurnInBoxPlacement& box);
    static protocol::emit::BunchWriter interactable_state(const TurnInBoxPlacement& box,
                                                          const CraftingStationMaps& maps);
    static protocol::emit::BunchWriter node_plot_state(const TurnInBoxPlacement& box);
    /// `split` receives the export section's end bit; with `with_exports`
    /// false the section is not written and it is 0, what
    /// NpcEmitter::open_fragments reads as "no exports".
    static protocol::emit::BunchWriter build_payload(const TurnInBoxPlacement& box, const CraftingStationMaps& maps,
                                                     size_t& split, bool with_exports = true);
    static std::vector<protocol::emit::BunchWriter> build_open(const TurnInBoxPlacement& box, uint32_t channel,
                                                               uint32_t ch_sequence, const CraftingStationMaps& maps,
                                                               bool with_exports = true);
};

}}  // namespace aoc::net
