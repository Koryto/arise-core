#pragma once
// ============================================================================
//  features/caravans/wire/caravan_ride_codec.h
//
//  Getting on a wagon, being driven by it, and getting off again, as the retail server tells the client
//  (docs/caravans-driving.md sections 2 and 4; docs/caravans.md M7.2). A caravan's driver sits on it as a mount's
//  rider sits on a mount -- the controller possesses the vehicle, the vehicle is handed to the controller, the rider
//  is seated on one of its meshes -- and almost every block is MountLinkCodec's or another codec's, written for the
//  caravan's own ids. This file holds what is the wagon's:
//
//    the controller     the vehicle bar (six abilities in bank 18, instigator Vehicle), ClientSideHandleInteractionAnimation's
//                       parameters, the controller attached to the wagon's CollisionCylinder (actor + 2, which the open does
//                       not export and the attach therefore carries), `ClientSetCameraMode` and `ClientRestart` being
//                       the mount's own
//    the wagon          handed over to the driver's connection and handed back (AuthServerIDReplicated, RemoteRole, Owner,
//                       PlayerState, Controller; on the way back also where it stands), RiderPtr, the six KnownAbilities, the
//                       owner-only stat arrays, the ride input's state in the interactable component
//    the rider          seated on the wagon's TrailerMesh at the socket MountSocket in the interactable's input 2 -- or, when the
//                       vehicle is a raft, on its CharacterMesh0, the hull the raft is drawn on, which the open does not export
//                       (`raft_seat`, `character_mesh_export`) -- and put down again at the point the retail wagon puts it
//                       (RepDetachmentLocation / Rotation)
//
//  Each block is held bit for bit against the retail packets it was cut from (design generator, the
//  fixtures it writes) by test_caravan_ride_codec. Where the retail block carries more than this server writes -- the
//  driver's pawn is sent its own transform and root motion, the stat arrays are the whole 122 + 96 item sheet, the rider
//  gets `Caravan_DriverDefense` -- the test names the handles or items that are left out and says why.
//
//  The numbers of the first live probe (docs/caravans.md, "M7.2 as built") are named constants with their source in
//  features/caravans/data/basic_caravan.h; this file writes whatever it is handed.
// ============================================================================
#include "features/caravans/wire/caravan_open_codec.h"
#include "protocol/emit/actionbar_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/mount_link_codec.h"
#include "protocol/emit/package_map_exporter.h"
#include "protocol/wire/stat_int32_delta.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

class CaravanRideCodec {
public:
    using Reference = MountLinkCodec::Reference;
    using Guid = MountLinkCodec::Guid;

    // ---- the interactable's input and the seat --------------------------------------------------------------------

    /// The wagon's InteractableComponent input a driver gets on by: InteractionInputData[2], the Mount_Interaction point
    /// with the socket MountSocket and the detach socket Detach_Location (docs/caravans-actor.md 2.4 row 9). Every retail
    /// 78 that mounts a wagon names it as ZoneID (docs/caravans-driving.md section 2; L__Wagon_Mount pkt424).
    static constexpr uint16_t kRideInput = 2;
    /// The input that opens the crate store, InteractionInputData[0] (PID_Caravan_OpenInventory_Interaction): the 78 of
    /// pkt253 names it with no ZoneID written, which reads as 0 (docs/caravans-driving.md section 2, first row).
    static constexpr uint16_t kCargoInput = 0;
    /// The socket of the wagon's mesh the rider sits at (MountLinkCodec::seated_on's AttachSocketName). The same name the
    /// interactable's input 2 carries (CaravanOpenCodec::interactable_block) and the observer's copy of the seat has as
    /// handle 13 (L__Wagon_Created_by_Other_Player pkt371). The raft's interaction point names it too (bp/WaterCaravan_Base.json,
    /// `AttachmentSocketName`), so a raft's rider is seated at it on the hull as well.
    static constexpr const char* kSeatSocket = "MountSocket";

    // ---- the controller -------------------------------------------------------------------------------------------

    /// The vehicle bar a driver is given: the wagon's six abilities in bank 18 (ActionbarCodec::kVehicleBar), each an
    /// ability (use type 1) of instigator Vehicle (3), at slots 0, 2, 3, 4, 5 and 6 -- slot 1 is the Dismount button of the
    /// player's own bar, which the clear that comes before them leaves where it is (docs/caravans-driving.md section 2,
    /// pkt429: Caravan_ConvertToRaft, ConvertToGround, Unstuck, CollectCargo, Vehicle_TurnIn, Caravan_SpeedBoost; the
    /// same six, in the same slots, in A__ pkt469 and L__Raft_Mount pkt120).
    static std::vector<ActionbarSlot> vehicle_bar();
    /// Same vehicle bar plus any installed utility part abilities starting at slot 7 (leaving slot 1 Dismount intact).
    static std::vector<ActionbarSlot> vehicle_bar(const std::vector<uint64_t>& extra_abilities);

    /// `UInteractableComponent::ClientSideHandleInteractionAnimation(InteractingCharacter, InputIndex)`, the net function
    /// the interactable plays the rider's getting-on animation with: field 15 of its class cache
    /// (MountLinkCodec::kInteractableFields wide), 146 parameter bits -- [1][the rider's pawn, 128][1][u16 input]
    /// (L__Wagon_Mount pkt429, A__ RIDE pkt469; the mount's own is the same shape, game_server_inventory.inl).
    static constexpr uint32_t kInteractionAnimationField = 15;
    static BunchWriter interaction_animation(const Reference& rider, uint16_t input_index);

    /// The wagon's capsule, `CollisionCylinder`, at actor + 2: the component the controller is attached to while it drives
    /// (docs/caravans-driving.md section 1, "CollisionCylinder +2"). The open does not export it; the controller's attach
    /// does, in the bunch that carries it (L__Wagon_Mount pkt434, A__ RIDE pkt475).
    static constexpr uint64_t kCollisionCylinderOffset = 2;
    static FIntrepidNetworkGUID collision_cylinder(const FIntrepidNetworkGUID& actor);
    /// The export entry of the capsule: a component of the wagon, named `CollisionCylinder`, flags 7 with its network
    /// checksum in retail's (the Feb build's) -- or flags 3 without one, which is how every mount's capsule is exported
    /// and what the server sends (the client takes a checksum only when it holds one, client_routine.txt:453; whether this
    /// client takes retail's for this class is untested, so the first probe does not send it).
    static ExportEntry collision_cylinder_export(const FIntrepidNetworkGUID& actor,
                                                std::optional<uint32_t> checksum = std::nullopt);
    /// The controller attached to the wagon's capsule with the wagon as its Pawn (handles 9, 12, 14 and 20: retail's
    /// 428-bit block, MountLinkCodec::controller_drives with the capsule as the component). A raft's controller is attached the same
    /// way here, though retail's raft attaches it to another component of the actor, 0xc2f39aa7adbf349e ^ (actor << 1), which no
    /// capture exports and whose name is not known (L__Raft_Mount_as_Driver pkt120, docs/caravans-driving.md section 3): the capsule is
    /// what the wagon's ride has been live with and what the raft's ride of the live round of 2026-10-02 (10:01) was driven with, so it
    /// is kept (docs/caravans.md, "M7.7c").
    static BunchWriter controller_attached(const FIntrepidNetworkGUID& actor);

    /// The actor's `CharacterMesh0`, the hull a raft is drawn on, at `CaravanOpenCodec::character_mesh`: a hashed component the open
    /// does not export. Retail exports it to the player's pawn channel while a conversion runs (L__Convert_to_Raft pkt406, repeated on
    /// another channel at pkt410) and the raft's rider is then seated on it (`raft_seat`); this server has no conversion bunch to hang
    /// it on and exports it, with the capsule's export, when a raft's ride begins (CaravanService::ride, once per connection).
    /// Retail's entry is flags 7 (a path, no load, a checksum) with the checksum 3094778671 -- the number TrailerMesh's and a mount's
    /// CharacterMesh0 carry too -- and the outer the wagon, flags 6: 489 bits as an export section of one. Without `checksum` it is
    /// flags 3 and 457 bits, which is how this server sends every component it exports (the capsule above, a mount's mesh): the client
    /// compares a checksum only when the export carries one (client_routine.txt:453, "Network checksum mismatch"), and the Feb build's
    /// is not known to be this client's.
    static ExportEntry character_mesh_export(const FIntrepidNetworkGUID& actor, std::optional<uint32_t> checksum = std::nullopt);

    // ---- the wagon -----------------------------------------------------------------------------------------------

    /// `AActor::AuthServerIDReplicated`, handle 1, which both of retail's blocks that change a wagon's hands start with.
    static constexpr uint64_t kAuthServerIdReplicated = 1;
    /// ENetRole: SimulatedProxy 1, AutonomousProxy 2 (client type layout).
    static constexpr uint8_t kSimulatedProxy = 1, kAutonomousProxy = 2;

    /// The wagon handed to its driver: AuthServerIDReplicated 0, RemoteRole AutonomousProxy, Owner and Controller the
    /// driver's controller, PlayerState its player state -- 468 payload bits (L__Wagon_Mount pkt430, A__ RIDE pkt470).
    static BunchWriter handed_over(const Reference& controller, const Reference& player_state);
    /// The wagon handed back and left standing at (x, y, z) facing `yaw_deg`: AuthServerIDReplicated 0, ReplicatedMovement
    /// (where it stands, at the character quantization, not moving), RemoteRole SimulatedProxy, Owner, PlayerState and
    /// Controller null -- 585 payload bits at the A__ wagon's place (A__ mount_ride pkt118).
    static BunchWriter handed_back(double x_cm, double y_cm, double z_cm, double yaw_deg);
    /// What `handed_back` sets, as handles of a stream that is not finished: AuthServerIDReplicated, ReplicatedMovement, RemoteRole,
    /// Owner, PlayerState and Controller (handles 1, 7, 8, 15, 21 and 22, in that order), for the block that sets more of the actor in
    /// the same breath -- the conversion's start, which hands the wagon back and puts it under construction in one block
    /// (CaravanConversionCodec::vehicle_state, L__Convert_to_Raft pkt358). `velocity_cm_s` is ReplicatedMovement's linear velocity, whole
    /// centimetres a second: nothing for a wagon left standing, (0, 0, -33) for the Unstuck's, which puts it down falling (L__Wagon_Unstuck
    /// pkt1172).
    static void append_handed_back(BunchWriter& properties, double x_cm, double y_cm, double z_cm, double yaw_deg,
                                   const std::array<double, 3>& velocity_cm_s = {0.0, 0.0, 0.0});
    /// The wagon released WHERE IT STANDS: AuthServerIDReplicated 0, RemoteRole SimulatedProxy, Owner, PlayerState and Controller null -- `handed_back` without its ReplicatedMovement (handle 7), the
    /// 468-bit block of L__Turn_in pkt793, which the retail server sends because the vehicle's place did not change (docs/caravans-turn-in.md A.2).
    /// A's death tick is the same 468 bits (kill_death_a_pkt432 `wagon_actor`); L's opens with 457, RemoteRole (handle 8, 11 bits) left out and sent 31 ms later in a block of its own
    /// (kill_death_lance_pkt321 `wagon_actor`, `wagon_remote_role`), which has no writer (docs/caravans-kill.md).
    static BunchWriter handed_back_in_place();

    /// InteractInfo.RiderPtr (+6 from the actor, handle 7): who sits on the wagon, `{}` for nobody (retail's 145 bits,
    /// pkt430 and, null, pkt118).
    static BunchWriter rider_ptr(const FIntrepidNetworkGUID& actor, const Reference& rider);

    /// AbilityComponent.KnownAbilities (+12, handle 3): the wagon's six abilities, which the driver's client needs to
    /// trigger them from the vehicle bar (retail's 473 bits, pkt430).
    static BunchWriter known_abilities(const FIntrepidNetworkGUID& actor);
    static BunchWriter known_abilities(const FIntrepidNetworkGUID& actor,
                                       const std::vector<uint64_t>& extra_abilities);

    /// The StatsComponent's owner-only arrays (+14): `owner` as StatRepInt32Owner (field 3, ArrayReplicationKey
    /// `owner_key`) and, when it is not empty, `owner_proxy` as StatRepInt32OwnerProxy (field 5, `proxy_key`), each whole
    /// against base 0, in the framing of the open's own stats block (CaravanOpenCodec::append_stats_field). Retail sends
    /// both at the first mount-up of a connection, 122 and 96 items in 28204 bits (docs/caravans-driving.md 7.3).
    static constexpr uint32_t kStatRepInt32Owner = 3, kStatRepInt32OwnerProxy = 5;
    static BunchWriter owner_stats(const FIntrepidNetworkGUID& actor, const std::vector<aoc::wire::StatArrayItem>& owner,
                                   uint32_t owner_key, const std::vector<aoc::wire::StatArrayItem>& owner_proxy = {},
                                   uint32_t proxy_key = 0);

    /// The interactable's state while someone sits on the wagon: InputEffectStatuses[2] says the player pawn used input 2
    /// and CurrentInputStates[2] is Busy with no guids, its cached state still the owner's own (Individual) -- retail's 314
    /// bits (pkt430). Nobody else is offered the ride, and the owner is not offered it twice.
    static BunchWriter ride_interaction(const FIntrepidNetworkGUID& actor, const Reference& rider);
    /// What the interactable's InputEffectStatus word of the ride is: 134217732 in both retail sessions (0x08000004).
    /// Not decoded -- the word grows with later uses of the interactable (0x28000004 .. 0x48000004,
    /// docs/caravans-actor.md section 5, first row) -- so the first ride's own is copied.
    static constexpr uint32_t kRideInputEffectStatus = 0x08000004u;
    /// The ride input open to the owner again once the driver is off: CurrentInputStates[2] Individual with the owner's
    /// guid (retail's 245 bits, A__ pkt118; MountLinkCodec::interaction_state's exact block).
    static BunchWriter ride_input_reopened(const FIntrepidNetworkGUID& actor, const Guid& owner);

    // ---- the rider -----------------------------------------------------------------------------------------------

    /// The driver seated on a WAGON's TrailerMesh at MountSocket in input 2 (a raft's is `raft_seat`): RemoteRole SimulatedProxy, AttachParent the
    /// wagon, the offsets (MountLinkCodec::seated_on's), AttachComponent TrailerMesh, no PlayerState and no Controller,
    /// InteractableZoneID 2, bClientLerpToAttachment and bAttachParentValid set. Retail's block (pkt434) names the same
    /// handles 9, 11, 14, 21, 22, 52, 62 and 63; test_caravan_ride_codec lists the ones either side has alone.
    static BunchWriter seat(const FIntrepidNetworkGUID& actor);
    /// The driver seated on a raft: the same block as `seat` with AttachComponent the actor's `CharacterMesh0` -- the hull -- in place of
    /// TrailerMesh, which in water mode is the wagon's body and not what the raft is drawn on: a rider attached to it sat under the deck
    /// (the live round of 2026-10-02, 10:01). Retail's block (L__Raft_Mount_as_Driver pkt121) names the same handles 8, 9, 14, 21, 22,
    /// 52, 62 and 63, with 14 = 8284739864182198204 = `CaravanOpenCodec::character_mesh` of the actor. It leaves out 10 to 13 -- the client
    /// held the offsets and MountSocket from the ride before -- and this block writes them as `seat` does, MountSocket included: the
    /// raft's interaction point names the same socket (bp/WaterCaravan_Base.json, `AttachmentSocketName`), the client may hold nothing
    /// after a reconnect, and an unwritten scale reads as zero. `CaravanOpenCodec::character_mesh` must have been exported to the
    /// connection first (`character_mesh_export`).
    static BunchWriter raft_seat(const FIntrepidNetworkGUID& actor);
    /// The driver put down at `at` facing `yaw_deg`: AutonomousProxy again, detached, its PlayerState and Controller
    /// back, RepDetachmentLocation and Rotation (MountLinkCodec::unseated; retail's block is the same handles with
    /// AuthServerIDReplicated 0 in front, A__ pkt118).
    static BunchWriter unseat(const std::array<double, 3>& at, double yaw_deg, const Reference& controller,
                              const Reference& player_state);

    /// Where the wagon puts its driver down, in the wagon's own frame at yaw 0: 420.46 cm behind it, 12.16 to its right and
    /// 225.45 above its pivot (A__ pkt118: the wagon at (-911986.33, -399181.72, 25390.68) and the rider's
    /// RepDetachmentLocation (-912406.79, -399169.56, 25616.13)). One sample, the Detach_Location socket of the wagon's
    /// mount point (Caravan_Base.json:792); the raft's is another (caravans-driving.md 4.2).
    static constexpr std::array<double, 3> kDetachOffset = {-420.46, 12.16, 225.45};
    /// Where the raft puts its driver down, in the raft's own frame at yaw 0: 675.58 cm behind it, 6.70 to its right and 18.28
    /// above its pivot. One sample, L__Unstuck_Raft_placed_attempt pkt638: the raft at (-555259.09, 438518.66, 10690.85) facing
    /// byte 189 of 256 (265.78 degrees) and the rider's RepDetachmentLocation at (-555202.70, 439191.92, 10709.13), turned back by
    /// that yaw -- the yaw is a byte of the raft's own replication, so the offset is good to the few centimetres that byte's 1.4
    /// degrees make of 676 (test_caravan_ride_codec derives it from the two captured blocks).
    static constexpr std::array<double, 3> kRaftDetachOffset = {-675.58, 6.70, 18.28};
    /// The point in the world: `offset` (the wagon's, `kDetachOffset`, unless the vehicle is a raft) turned by the vehicle's yaw (a
    /// yaw grows to the right, so +X turns toward +Y) and added to where it stands.
    static std::array<double, 3> detach_point(const std::array<double, 3>& wagon, double yaw_deg,
                                              const std::array<double, 3>& offset = kDetachOffset);
};

}  // namespace aoc::protocol::emit
