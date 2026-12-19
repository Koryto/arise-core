// ============================================================================
//  net/emitters/commission_board_emitter.h
//
//  The open of one commission board (docs/crafting.md C5a): an
//  ACommissionBulletinBoard Blueprint -- Commission_Board_Lionhold_Temp at
//  Aven's End, Briarmoor and the outposts' ArtisanPOI set,
//  CommissionBoard_NodeAdventure_Dunir in the two villages,
//  CommissionBoard_NodeArtisan_Dunir in the outposts' Emberspring set --
//  opened the way the captured CommissionBoard_Node* boards were
//  (design generator: revive pkt1351 NodeHunting, joeva
//  pkt471 NodeArtisan; board_build.py rebuilds their blocks):
//
//    exports     the class default object and its package (checksum
//                181951022, ACommissionBulletinBoard's on all four captured
//                classes), PersistentLevel, the InteractableComponent class
//                (the IC is not in the Blueprint: a dynamic sub-object, as a
//                trader's is), and AoCNodePlot at actor+4 (checksum
//                1444036328)
//    SerializeNewActor  actor, archetype = the CDO, level; location, yaw
//    the actor   AActor's handles as a plain actor sends them (the
//                stations'), BoardGuid h19-h22 (an FGuid, a u32 each, stable
//                per spawn), CommissionBoardId.Guid h23 when given -- the
//                t61 record, as NodeArtisan's pkt471 writes it --, end
//    the IC      dynamic at actor+2, class InteractableComponent:
//                [0][h3?][SIP5 u64 ICD][SIP14 u16 4 [SIP6 u64 PID] SIP0]
//                [SIP15 u16 4 CurrentState 1 x4 SIP0][SIP0], maps 9/10
//    NodePlot    [0][SIP3 u64 node][SIP4 plot][SIP5 building][SIP0]; the
//                node alone (81 bits) when plot and building are zero
//
//  Not sent, as the stations leave out their lanterns: NodeArtisan's
//  ChildActor lighting and collision components, and NodeHunting's
//  MapRegistrationComponentBP (no data; which of the three uncaptured
//  classes has one is not known). h3 InputEffectStatuses goes out only when
//  asked (config/crafting.json `commission_ic_h3`): every retail open has
//  it, and no IC this server opens live sends it (npc_interactable_codec.h).
//
//  `with_exports` false is a dormant board's reopen: no export section (the
//  client has the four from the first open, as it has every actor kind's;
//  docs/gathering-wire.md "Destroying a dormant actor"), and everything after
//  it the same bits -- SerializeNewActor, the actor, the IC, NodePlot -- in
//  one bunch with bHasPackageMapExports 0, as a station's wake is
//  (PlotActorEmitter::station_payload).
// ============================================================================
#pragma once

#include "net/emitters/crafting_station_emitter.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/npc_interactable_codec.h"
#include "protocol/emit/package_map_exporter.h"
#include "protocol/net_guid_allocator.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc { namespace net {

/// The InteractableComponent stream a board or a turn-in box opens with --
/// one input, like a station's, but with the ICD in h5 (a commission board
/// or box) or the mounted mode in h14 (the legacy box), and retail's h3
/// when asked.
struct CommissionIcState {
    /// h3 [0]: Status, bWasInteractedWith 1, InteractingPlayer null -- retail's
    /// every open; unset, no h3.
    std::optional<uint32_t> effect_status;
    uint64_t component_def = 0;                     // h5; 0 not sent
    uint64_t input = 0;                             // h14[0] PlayerInteractDefinition
    std::optional<uint8_t> mounted_interaction_mode;  // h14[0] leaf 12
    protocol::emit::StateMap visible, gameplay;     // fields 9 and 10
};

/// The stream: [0], h3, h5, h14, h15 (CurrentState PublicInteraction on the
/// four inputs), end, then the two maps.
protocol::emit::BunchWriter commission_ic_state(const CommissionIcState& state);

/// Why a mounted interaction mode is refused, "" when it is not: h14 leaf 12 is three bits. The one rule
/// commission_ic_state throws and TurnInBoxEmitter::refusal returns.
std::string commission_mounted_mode_refusal(const std::optional<uint8_t>& mode);

/// The maps a live open sends: {input 0: {viewer: true}}, or both empty.
void commission_ic_maps(CommissionIcState& state, const CraftingStationMaps& maps);

/// UAoCNodePlotComponent's stream: the node, and the plot and building when
/// set.
protocol::emit::BunchWriter commission_node_plot_state(uint64_t node, uint64_t plot, uint64_t building);

/// Why a node plot's plot and building are refused, "" when they are not: they come together (the 225-bit form) or
/// not at all (the node-only 81-bit form). The one rule commission_node_plot_state throws and both emitters' refusal()
/// return.
std::string commission_plot_building_refusal(uint64_t plot, uint64_t building);

struct CommissionBoardPlacement {
    /// Dynamic; the IC is ObjectId + 2 (dynamic), AoCNodePlot + 4.
    protocol::emit::FIntrepidNetworkGUID actor;
    std::string class_path;                  // /Game/<package>.<Class>_C
    uint64_t class_default_id = 0, class_package_id = 0;  // 0: from the paths
    uint32_t class_checksum = 181951022u;
    double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
    /// AActor::bReplicateMovement: 1 in every capture but revive pkt1351's.
    bool replicate_movement = true;
    std::array<uint32_t, 4> board_guid{};    // ACommissionBulletinBoard::BoardGuid
    uint64_t board_record = 0;               // h23 CommissionBoardId.Guid; 0 not sent
    uint64_t node = 0, plot = 0, building = 0;
    uint64_t interaction_def = 0;            // ICD_PID_CommissionBoard
    uint64_t input = 0;                      // PID_CommissionBoard
    std::optional<uint32_t> effect_status;   // h3, when asked
};

class CommissionBoardEmitter {
public:
    static constexpr uint32_t kNodePlotChecksum = 1444036328u;
    static constexpr uint64_t kInteractableOffset = 2, kNodePlotOffset = 4;
    /// Retail's h3 [0].Status on a board nobody near has used
    /// (revive pkt1351's).
    static constexpr uint32_t kRetailEffectStatus = 0x38000004u;

    static protocol::emit::FIntrepidNetworkGUID mint(const protocol::PlayerNetGuidBlock& block);
    static protocol::emit::FIntrepidNetworkGUID interactable(const protocol::emit::FIntrepidNetworkGUID& actor);
    static protocol::emit::FIntrepidNetworkGUID node_plot(const protocol::emit::FIntrepidNetworkGUID& actor);
    /// A BoardGuid stable across restarts, from the spawn and the node; never
    /// zero. The CommissionBoardList names it (its Guid), so a board keeps
    /// its list's identity.
    static std::array<uint32_t, 4> board_guid_for(uint64_t spawn, uint64_t node);

    /// Why `board` is refused, or an empty string: every condition on the
    /// placement that build_payload and build_open (and the three *_state
    /// functions) throw std::invalid_argument for, with the same text, so a
    /// caller that must not throw asks first. Not part of it: the channel
    /// build_open is given, and the shared encoder's section size
    /// (NpcEmitter::open_fragments), which only an absurdly long class path
    /// reaches.
    static std::string refusal(const CommissionBoardPlacement& board);

    static protocol::emit::BunchWriter actor_state(const CommissionBoardPlacement& board);
    static protocol::emit::BunchWriter interactable_state(const CommissionBoardPlacement& board,
                                                          const CraftingStationMaps& maps);
    static protocol::emit::BunchWriter node_plot_state(const CommissionBoardPlacement& board);
    /// `split` receives the export section's end bit; with `with_exports`
    /// false the section is not written and it is 0, what
    /// NpcEmitter::open_fragments reads as "no exports".
    static protocol::emit::BunchWriter build_payload(const CommissionBoardPlacement& board,
                                                     const CraftingStationMaps& maps, size_t& split,
                                                     bool with_exports = true);
    static std::vector<protocol::emit::BunchWriter> build_open(const CommissionBoardPlacement& board,
                                                               uint32_t channel, uint32_t ch_sequence,
                                                               const CraftingStationMaps& maps,
                                                               bool with_exports = true);
};

}}  // namespace aoc::net
