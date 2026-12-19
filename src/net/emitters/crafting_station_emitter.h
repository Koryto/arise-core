// ============================================================================
//  net/emitters/crafting_station_emitter.h
//
//  The open of one crafting station: an ACraftingStationBase Blueprint
//  (CraftingStation_Commodity_Starter, CraftingStation_CratePacking_T1), a
//  plain actor like the Emberspring and opened the same way, with two more
//  stably named components (docs/trading.md "M6 as built";
//  design generator section 1, where station_build.py
//  rebuilds every block of 16 retail station opens bit for bit).
//
//    fragment 0  the export section: the class default object and its
//                package (checksum 568768125, ACraftingStationBase's on all
//                seven station classes captured), PersistentLevel <-
//                Verra_World_Master <- its package, and the three
//                components under the actor:
//                  actor+2 InteractableComponent       checksum 2170799233
//                  actor+4 NodePlotComponent           checksum 1444036328
//                  actor+6 MapRegistrationComponentBP  checksum 2155686216
//    fragment 1  SerializeNewActor (actor, archetype = the CDO, level;
//                location in tenths of a cm, yaw), then the blocks:
//                  the actor:  EmberspringEmitter::actor_state's movement,
//                              Role and twelve bits, then StationGuid
//                              h19-h22 (an FGuid, a u32 each), end;
//                  the IC:     [0][SIP14][u16 4][SIP6][u64 OpenArtisan-
//                              Station][SIP12][3 bits mode][SIP0][SIP0],
//                              then the two FastMaps (fields 9 and 10);
//                  NodePlot:   [0][SIP3][u64 node][SIP4][u64 plot]
//                              [SIP5][u64 building][SIP0];
//                  MapRegistration: no rep layout, no bits.
//
//  A processing station (AProcessingStationActor: every ProcessingStation_*
//  class, checksum 2431377375; docs/crafting.md C1) opens the same way, with
//  two more things:
//    the actor:  [SIP26][1], bPersistenceLoaded, after StationGuid and
//                before the end (347 bits -> 356). The client's
//                AProcessingStationActor::CanStationCraft refuses everything
//                while it is 0;
//    the IC:     h15 CurrentInputStates after h14: [SIP15][u16 4], then
//                [SIP input x 4 + 1][4 bits CurrentState] or [SIP input x 4
//                + 3][4 bits CachedState] for each state sent, [SIP0]. A T1
//                class whose Blueprint IC template holds the states already
//                sends input 0's CachedState 0 alone (44 bits); Alchemy_T1
//                and Stonemasonry_T1 send CurrentState 1, PublicInteraction,
//                on all four (80 bits) -- docs/crafting.md section 1. With
//                empty maps the IC is 466 or 502 bits.
//  Both are held bit for bit against retail's T2 processing opens
//  (design generator, stations/fixtures).
//
//  A crafting station sends h15 too when its class's Blueprint IC template
//  leaves CurrentInputStates at the native default, Busy on all four inputs
//  (Scribing_T1, Weaponsmithing_T1): CurrentState 1 on inputs 0-3 and input
//  0's CachedState 1, 92 bits, IC 514 with empty maps. Without it the client
//  keeps Busy, and F on a Busy input sends no 78 (docs/crafting.md
//  "Scribing and the station prompt"). The six crafting classes whose
//  template holds the states send none, as retail does.
//
//  What retail sends that this does not: the decorative lantern hung on
//  the station (Lighting, DefaultSceneRoot and the ChildActor block, which
//  reference an actor on its own channel), and h3, the IC's use counts of
//  other players -- develop's hunting carcass showed no prompt until its h3
//  went, and an unused retail station never sends one. The maps are the
//  Emberspring's {input 0: {viewer: true}} (retail's used stations, discover
//  pkt155, joeva pkt597), or both empty (an unused one, tankdying pkt3002),
//  as config/trade.json's `station_ic_maps` says.
// ============================================================================
#pragma once

#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/net_guid_allocator.h"
#include "world/station_input_states.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc { namespace net {

/// One entry of the IC's h15 CurrentInputStates: input 0-3's CurrentState
/// (leaf 1) or CachedState (leaf 3), an EInteractionPointPermissionStates
/// in four bits (0 Busy, 1 PublicInteraction).
struct CraftingStationInputState {
    uint8_t input = 0;
    bool cached = false;
    uint8_t value = 1;
    bool operator==(const CraftingStationInputState&) const = default;
};

/// Everything that makes one station different from another.
struct CraftingStationPlacement {
    /// Dynamic; the IC, NodePlot and MapRegistration components are the
    /// GUIDs at ObjectId + 2, + 4 and + 6, retail's own layout (joeva pkt597:
    /// 13178, 13180, 13182, 13184).
    protocol::emit::FIntrepidNetworkGUID actor;
    /// "/Game/<package path>.<Class>_C".
    std::string class_path;
    /// The class default object's and its package's NetGUIDs. Zero: derived
    /// from the paths (NpcEmitter::asset_object_id), as a creature's are.
    uint64_t class_default_id = 0, class_package_id = 0;
    uint32_t class_checksum = 568768125u;
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double yaw_deg = 0;
    /// ACraftingStationBase::StationGuid: a stable non-zero FGuid per station.
    std::array<uint32_t, 4> station_guid{};
    /// The NodePlotComponent: the node the recipe lists are gated by, the
    /// POI's plot and building.
    uint64_t node = 0, plot = 0, building = 0;
    /// The IC's one input, OpenArtisanStation, and its
    /// EMountedInteractionMode (3, DismountAndInteract).
    uint64_t input = 0x628bae965678ULL;
    uint8_t mounted_interaction_mode = 3;
    /// An AProcessingStationActor: the actor sends bPersistenceLoaded (h26).
    bool processing = false;
    /// The IC's h15, in handle order; empty, not sent (a crafting station
    /// whose Blueprint template holds the states, a trade one).
    std::vector<CraftingStationInputState> input_states;
    /// Pitch and roll, in SerializeNewActor and ReplicatedMovement; zero for
    /// all but the two Hammerrest stations set on a slope.
    double pitch_deg = 0, roll_deg = 0;
};

/// The IC's two FastMaps: with a viewer, one item keyed by input 0 naming
/// the viewer true; without, both empty. The keys are parameters so the
/// test can rebuild retail's own (3997/662 in discover pkt155, 88 in
/// tankdying pkt3002); a live open uses the Emberspring's.
struct CraftingStationMaps {
    std::optional<std::array<uint32_t, 4>> viewer;
    uint32_t array_key = 2;   // GuidBoolMapCodec::kLiveArrayKey
    uint32_t replication_id = 1;
};

class CraftingStationEmitter {
public:
    static constexpr uint32_t kInteractableChecksum = 2170799233u;
    static constexpr uint32_t kNodePlotChecksum = 1444036328u;
    static constexpr uint32_t kMapRegistrationChecksum = 2155686216u;
    static constexpr uint64_t kInteractableOffset = 2, kNodePlotOffset = 4, kMapRegistrationOffset = 6;
    /// The input's index: the maps' key.
    static constexpr int64_t kStationZone = 0;
    /// ACraftingStationBase's and AProcessingStationActor's class checksums.
    static constexpr uint32_t kCraftingClassChecksum = 568768125u, kProcessingClassChecksum = 2431377375u;
    /// AProcessingStationActor::bPersistenceLoaded's handle.
    static constexpr uint64_t kPersistenceLoaded = 26;

    /// The two h15 shapes of a T1 processing station (docs/crafting.md
    /// section 1): input 0's CachedState 0 alone, for a class whose Blueprint
    /// IC template holds the states (44 bits); CurrentState PublicInteraction
    /// on all four inputs (80 bits).
    static std::vector<CraftingStationInputState> template_override_states();
    static std::vector<CraftingStationInputState> four_public_states();
    /// A crafting station's, for a class whose Blueprint IC template leaves
    /// the states Busy: CurrentState PublicInteraction on all four inputs
    /// and input 0's CachedState PublicInteraction (92 bits; retail's every
    /// Scribing, Weaponsmithing, Tailoring_T3/T4 and Purification open).
    static std::vector<CraftingStationInputState> crafting_public_states();
    /// The states of one of the four shapes (none: no states, no h15).
    static std::vector<CraftingStationInputState> states_for(world::StationInputStates shape);
    /// h15 alone: [SIP15][u16 4], each state, [SIP0]. Nothing when `states`
    /// is empty; refused when they are not in handle order.
    static void write_input_states(protocol::emit::BunchWriter& out,
                                   const std::vector<CraftingStationInputState>& states);

    /// The station's GUIDs out of a NetGuidAllocator block, as an
    /// Emberspring's.
    static protocol::emit::FIntrepidNetworkGUID mint(const protocol::PlayerNetGuidBlock& block);
    static protocol::emit::FIntrepidNetworkGUID interactable(const protocol::emit::FIntrepidNetworkGUID& actor);
    static protocol::emit::FIntrepidNetworkGUID node_plot(const protocol::emit::FIntrepidNetworkGUID& actor);
    static protocol::emit::FIntrepidNetworkGUID map_registration(const protocol::emit::FIntrepidNetworkGUID& actor);

    /// A StationGuid stable across restarts, from the station's spawn record
    /// and the node it stands in; never zero.
    static std::array<uint32_t, 4> station_guid_for(uint64_t spawn, uint64_t node);

    /// The class default object's and the package's paths.
    static std::string class_package(const CraftingStationPlacement& station);
    static std::string class_default(const CraftingStationPlacement& station);

    /// The actor's rep-layout stream (discover pkt155: 344 bits, joeva
    /// pkt597: 347; a processing station's 9 more, tankdying pkt3215: 356).
    static protocol::emit::BunchWriter actor_state(const CraftingStationPlacement& station);
    /// The InteractableComponent's stream (no h3; 422 bits with empty maps,
    /// 998 with a viewer; a processing station's h15 on top).
    static protocol::emit::BunchWriter interactable_state(const CraftingStationPlacement& station,
                                                          const CraftingStationMaps& maps);
    /// The NodePlotComponent's stream, 225 bits.
    static protocol::emit::BunchWriter node_plot_state(const CraftingStationPlacement& station);

    /// The open's payload, the export section first; `split` is where the
    /// exports end.
    static protocol::emit::BunchWriter build_payload(const CraftingStationPlacement& station,
                                                     const CraftingStationMaps& maps, size_t& split);
    /// The open in its two fragments, headers included, ready to send
    /// (NpcEmitter::open_fragments); `ch_sequence` continues the connection's
    /// count on the channel.
    static std::vector<protocol::emit::BunchWriter> build_open(const CraftingStationPlacement& station,
                                                               uint32_t channel, uint32_t ch_sequence,
                                                               const CraftingStationMaps& maps);
};

}}  // namespace aoc::net
