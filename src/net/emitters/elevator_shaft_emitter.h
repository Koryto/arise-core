#pragma once
// ============================================================================
//  net/emitters/elevator_shaft_emitter.h
//
//  The open of one lift shaft, BP_Dunz_Elevator_Shaft_C (docs/elevators.md
//  "The lifts"; world/elevator_catalog.h for its cycle), and what changes on
//  it afterwards. No protocol observations holds a lift, so every field below is
//  inferred, each from the source named beside it:
//
//    exports     the class default under its package, as
//                NpcEmitter::build_class_payload exports any class (no
//                checksum); the level; PlatformBottom, a component of the
//                Blueprint's construction script, stably named under the
//                actor (no checksum, the outer the actor: the shape every
//                mount component goes out in) at actor + 2.
//    the actor   SerializeNewActor at the root and its yaw, archetype the
//                class default. Its stream:
//                  [0 no checksum]
//                  [SIP 1][u32 0]   AuthServerIDReplicated, as every retail
//                                   world actor's open carries it (the
//                                   Emberspring's, a station's, a board's)
//                  [SIP 8][3 bits 1] RemoteRole SimulatedProxy
//                  [SIP 16][3 bits 4] Role Authority -- the client runs none
//                                   of the cycle (IntrepidHasAuthority
//                                   fails), it only plays what it is told;
//                                   the experiment `client_cycle` sends
//                                   RemoteRole 4 instead, and nothing after
//                  [SIP 19][1 bit]  TopGateOpen      }  the Blueprint's three
//                  [SIP 20][1 bit]  BottomGateOpen   }  replicated variables,
//                  [SIP 21][32 bits] MoveState       }  RepIndex 13, 14, 15
//                                   in its bytecode's MarkPropertyDirtyFromRepIndex,
//                                   after AActor's eighteen commands (the
//                                   Emberspring's own first handle is 19);
//                                   each only where it differs from the
//                                   class default false / false / 0
//                  [SIP 0]
//    PlatformBottom  [1 rep layout][0 sub-object][GUID][1 stably named]
//                [SIP bits][0 no checksum][SIP 6][3 doubles][SIP 0]:
//                USceneComponent's RelativeLocation, handle 6 -- retail's on
//                a caravan's UBoxComponent (caravan_conversion_codec.cpp),
//                the same USceneComponent commands -- (0, 0, z), what
//                K2_SetRelativeLocation(track x ElevatorTop) sets on the
//                server. OnRep_Transform moves it on the client.
//
//  Pure static builders, so the test can take every bit apart
//  (test_elevator_shaft_emitter).
// ============================================================================
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/net_guid_allocator.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace aoc { namespace net {

/// One shaft: the GUID it goes out under, its class and where it stands.
struct ElevatorShaftPlacement {
    protocol::emit::FIntrepidNetworkGUID actor;
    std::string class_path;   // "/Game/DesignAssets/ElevatorShafts/BP_Dunz_Elevator_Shaft.BP_Dunz_Elevator_Shaft_C"
    double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
    std::array<double, 3> scale{1.0, 1.0, 1.0};
};

/// What a shaft replicates: its three variables and its platform's height.
struct ElevatorShaftReplicated {
    bool top_gate_open = false;
    bool bottom_gate_open = false;
    int32_t move_state = 0;
    double platform_z_cm = 0;
    bool operator==(const ElevatorShaftReplicated&) const = default;
};

/// Which of the inferred pieces an open carries (config/elevators.json).
struct ElevatorShaftOpenOptions {
    bool gates = true;      // h19-21
    bool platform = true;   // PlatformBottom's RelativeLocation
    /// The experiment of docs/elevators.md: RemoteRole Authority, so the
    /// client's own Blueprint may pass IntrepidHasAuthority and run the cycle
    /// itself, unsynchronised between players -- and then neither the
    /// variables nor the platform's height are sent, the client's own.
    bool client_cycle = false;
};

class ElevatorShaftEmitter {
public:
    static constexpr uint32_t kAuthServerId = 1, kRemoteRole = 8, kRole = 16;
    static constexpr uint32_t kSimulatedProxy = 1, kAuthority = 4;
    /// The Blueprint's variables, INFERRED (above).
    static constexpr uint32_t kTopGateOpen = 19, kBottomGateOpen = 20, kMoveState = 21;
    /// USceneComponent::RelativeLocation.
    static constexpr uint32_t kRelativeLocation = 6;
    static constexpr uint64_t kPlatformBottomOffset = 2;
    static constexpr const char* kPlatformBottom = "PlatformBottom";

    /// The shaft's GUIDs out of a NetGuidAllocator block, as an Emberspring's.
    static protocol::emit::FIntrepidNetworkGUID mint(const protocol::PlayerNetGuidBlock& block);
    /// Its PlatformBottom: the GUID a rider's moves name as their base.
    static protocol::emit::FIntrepidNetworkGUID platform_bottom(const protocol::emit::FIntrepidNetworkGUID& actor);

    /// The open's actor stream: AuthServerIDReplicated, the roles, and with
    /// `gates` each variable that is not its default. `remote_role` is
    /// SimulatedProxy, or Authority for the client-cycle experiment.
    static protocol::emit::BunchWriter actor_properties(const ElevatorShaftReplicated& state, bool gates,
                                                        uint32_t remote_role = kSimulatedProxy);
    /// A later actor stream with the variables that changed from `was` to
    /// `now`; empty (no bits at all) when none did.
    static protocol::emit::BunchWriter changed_properties(const ElevatorShaftReplicated& was,
                                                          const ElevatorShaftReplicated& now);
    /// PlatformBottom's stream: RelativeLocation (0, 0, z).
    static protocol::emit::BunchWriter platform_properties(double z_cm);

    /// [1 rep layout][1 the channel's actor][SIP bits][stream].
    static protocol::emit::BunchWriter actor_block(const protocol::emit::BunchWriter& stream);
    /// PlatformBottom's block at `z_cm`, addressed to the stably named
    /// sub-object.
    static protocol::emit::BunchWriter platform_block(const protocol::emit::FIntrepidNetworkGUID& actor, double z_cm);

    /// The open's payload, bunch headers aside: exports, SerializeNewActor,
    /// the actor's block and, with `options.platform`, PlatformBottom's.
    /// Returns its length in bits; `exports_end_bit` is where the exports end.
    static size_t build_payload(const ElevatorShaftPlacement& placement, const ElevatorShaftReplicated& state,
                                const ElevatorShaftOpenOptions& options, protocol::emit::BunchWriter& out,
                                size_t* exports_end_bit);
    /// That payload as the open's fragments, split after the exports;
    /// `ch_sequence` is the first fragment's.
    static std::vector<protocol::emit::BunchWriter> build_open(const ElevatorShaftPlacement& placement,
                                                               const ElevatorShaftReplicated& state,
                                                               const ElevatorShaftOpenOptions& options,
                                                               uint32_t channel, uint32_t ch_sequence);
};

}}  // namespace aoc::net
