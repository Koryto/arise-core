#pragma once
// ============================================================================
//  features/caravans/wire/caravan_conversion_codec.h
//
//  A wagon becomes a raft and a raft a wagon (docs/caravans.md M7.7; docs/caravans-rpcs.md 3.7, docs/caravans-driving.md 4.3 and 5,
//  docs/caravans-actor.md section 5). The raft is the same actor in another VehicleMode, reached through a 15 s construction, and the
//  retail flow is, in the order the client is told it (L__Convert_to_Raft; L__Convert_to_Wagon is the same the other way):
//
//    C>S  ServerTriggerAbility(Caravan_ConvertToRaft) on the wagon's AbilityComponent (pkt119) -- CaravanService::ability
//    S>C  ClientSpawnDeployableActor (controller 286): the placement preview, with the deployable's record (pkt127)
//         and the AbilityComponent's `Cooldowns`: the 5 s the ability has to wait (CooldownCodec::cooldown_at)
//    C>S  ServerHandleStateChangeFromDeployable (controller 683): the player placed it (pkt350) -- read_state_change
//    S>C  ClientCleanUpClientDeployPreview (136), the driver on foot again (45, 50, the unseat: CaravanRideCodec), and the wagon's
//         blocks that start the construction (pkt358): VehicleMode Construction with the timer, the crate store's interaction
//         swapped for Caravan_Conversion_Cancel, the wagon's trailer attached to its capsule
//    S>C  h134 ConstructionCountdownTime alone, every ~67 ms, 223 times (pkt362 .. pkt1335)
//    S>C  15 s after the start the raft's own blocks: VehicleMode Water, ReplicatedMovementMode 4, bIsSwimmingAtTop (pkt1339) -- at a
//         spot a fixed distance out from the dock the player placed (TargetTransform) along the launch direction its yaw gives
//         (kToRaftLaunchCm below)
//
//  This file holds the wire of it: the preview's parameters, the placement's reader, and the wagon's blocks from plain values --
//  `vehicle_state` (the actor's handles 1 .. 135 that a conversion sets, any subset of them, in the order the wire has them), the
//  interactable's two states and the trailer's two attachments. test_caravan_conversion_codec rebuilds each of them bit for bit from
//  the blocks of the two captures (design generator*.json, cut by extract_blocks.py) and reads both captures'
//  placements to the last bit. What the server SENDS of these -- which handles, to whom, when -- is CaravanService's choice, and
//  docs/caravans.md "M7.7 as built" lists where it differs from retail's blocks and why.
// ============================================================================
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

/// EVehicleMode (client type layout; None 0, Vehicle_Construction 1, Vehicle_Ground 2, Vehicle_Water 3,
/// EVehicleMode_MAX 4). It travels in three bits, CeilLogTwo(MAX + 1): with three the construction block of pkt358 reads to its last
/// bit, with 2, 4 or 8 it does not (docs/caravans-driving.md section 5).
enum class VehicleMode : uint8_t { None = 0, Construction = 1, Ground = 2, Water = 3 };

/// An FTransform as the client's RPCs carry one: three doubles of the rotation -- x, y and z of a unit quaternion, whose w the
/// reader gets back as the square root of what is left, so the quaternion sent is the one of the two signs whose w is not negative:
/// 225 degrees is z -0.9234 with a w of 0.3838 in L__Convert_to_Wagon pkt176 -- then the translation and the scale, three doubles each
/// (docs/caravans-rpcs.md 3.7; tools/deploy.py of the research decodes both captures to `left = 0`). 576 bits.
struct DeployTransform {
    std::array<double, 3> rotation{};
    std::array<double, 3> translation{};
    std::array<double, 3> scale = {1.0, 1.0, 1.0};

    /// The yaw of the rotation in degrees, in (-180, 180] and growing to the right as every yaw here does. NaN when a component of the
    /// rotation is not a number.
    double yaw_deg() const;
};

/// What a `ServerHandleStateChangeFromDeployable` says that a conversion needs: the rest of `FDeployableComponentData` is read
/// (it has to be, to end where the block ends) and thrown away. Names are the SDK's (client type layout).
/// The Unstuck's `ServerPlaceDeployable` (735) carries the same two structs and is read into this one (`read_place_deployable`): type 6,
/// the record 0x5429e77d02260000, a placement cylinder of 3500 x 2000 and a TargetTransform where the player put the wagon.
///
/// What the fields are, from the two captures and the two live rounds of 2026-10-02 (docs/caravans-rpcs.md 3.7): TargetTransform is the
/// DOCK, where the PLAYER put the preview -- its translation is the vehicle's own place where the preview was not moved (to the centimetre,
/// the vehicle's ReplicatedMovement in the construction's start block, in both captures) and 946 cm from the vehicle in the second live round,
/// inside the record's PlacementCylinderRadius of 1000 -- and its yaw is the dock's own rotation, snapped to 15 degrees: 165.0 in both live
/// rounds, whatever the first preview's yaw (213.0 and 191.3) and the 683's YawOffset (-45.0 and 0.0) were. LastLocation is TargetTransform's
/// translation to the bit; DeployedTransform is the 286's own transform handed back UNCHANGED (equal to it to the bit in both captures and to the
/// centimetre in both live rounds -- log lines -- where the player had driven the wagon on and turned the dock): it says nothing of where
/// anything was put down. YawOffset is the record's own where the dock was not turned (0.0 / 180.0 in the captures), -45.0 in the first live
/// round and 0.0 in the second, whose dock yaw was two notches off the first preview's all the same: it is not the player's rotation and decides
/// nothing. The three live numbers are log lines, not captures.
struct DeployStateChange {
    VehicleMode mode = VehicleMode::None;   // InVehicleMode: Vehicle_Construction in both captures; None when read from a 735, which has none
    DeployTransform target;                 // TargetTransform: the dock -- where the player put the preview, with its own yaw (30, 45 and 165 degrees)
    DeployTransform deployed;               // DeployableData.DeployedTransform: the 286's own transform, handed back unchanged
    std::array<double, 3> last_location{};  // DeployableData.LastLocation: TargetTransform's translation, to the bit
    uint64_t record = 0;                    // DeployableData.DeployableRecordGuid: the deployable the 286 named
    float yaw_offset = 0;                   // DeployableData.YawOffset: the record's own (0.0 / 180.0) where the dock was not turned; decides nothing
    uint8_t type = 0;                       // DeployableData.DeployableType (EDeployableType): 2 to the raft, 3 to the ground
    int32_t placement_radius_cm = 0;        // DeployableData.PlacementCylinderRadius: 1000 to the raft, 4000 to the ground -- the client's own copy
    int32_t placement_height_cm = 0;        // DeployableData.PlacementCylinderHeight: 800 and 1600
    int32_t construct_seconds = 0;          // DeployableData.ConstructTimeSeconds: 10 and 5; the construction itself is 15 s (kConstructionSeconds)
    int32_t lifespan_seconds = 0;           // DeployableData.LifespanSeconds: 10 in both
};

/// Where a wagon stands and which way it faces, as ReplicatedMovement (handle 7) says it: centimetres, and a yaw in degrees growing to
/// the right. At rest unless `velocity_cm_s` says otherwise: every conversion block puts the wagon down at rest, and the Unstuck's
/// relocation puts it down falling, (0, 0, -33) cm/s (L__Wagon_Unstuck pkt1172, docs/caravans-driving.md section 8).
struct VehiclePlace {
    double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
    std::array<double, 3> velocity_cm_s{};
};

/// The properties of the actor itself that a conversion sets (ABaseTrailerVehicle, caravans-actor.md 2.5), each one optional because
/// every block of the retail flow carries another subset of them. `vehicle_state` writes the ones that are set, in handle order.
struct VehicleState {
    /// Handles 1, 7, 8, 15, 21 and 22, which hand the wagon back and say where it stands: AuthServerIDReplicated 0, ReplicatedMovement at
    /// `place`, RemoteRole SimulatedProxy, Owner, PlayerState and Controller null (CaravanRideCodec::append_handed_back). Set, `place` is
    /// set too.
    bool handed_back = false;
    /// Handle 7 alone, when `handed_back` is not set: where the wagon stands and faces (the character quantization of every wagon
    /// update).
    std::optional<VehiclePlace> place;
    /// Handles 23 and 28: ReplicatedBasedMovement.BaseID, and a null MovementBase. Retail's construction block of the wagon names the
    /// base 21 and no level component, and its raft-to-wagon block names a landscape component instead, which a client that was not
    /// sent that NetGUID cannot resolve (docs/caravans.md M7.7, decision 9).
    std::optional<uint16_t> base_id;
    /// Handle 31, ReplicatedServerLastTransformUpdateTimeStamp.
    std::optional<float> server_time;
    /// Handle 33, ReplicatedMovementMode: 0 under construction, 1 on land, 4 in the water (docs/caravans-actor.md section 8, item 4).
    std::optional<uint8_t> movement_mode;
    /// Handle 67, CurrentMovementInput, four bits: zero. Retail's two construction blocks clear the driver's input.
    bool input_cleared = false;
    /// Handle 68, bIsSwimmingAtTop: 1 on the raft, and 0 again in the block that starts the raft's conversion back.
    std::optional<bool> swimming_at_top;
    /// Handles 131 and 132, VehicleMode and PreviousVehicleMode.
    std::optional<VehicleMode> mode, previous_mode;
    /// Handles 133, 134 and 135: ConstructionTimer (15.0 in the first conversion's start block), ConstructionCountdownTime and
    /// bHasConstructTimer.
    std::optional<float> construction_timer, countdown;
    std::optional<bool> has_construct_timer;
    /// Handle 137, bIsTurningIn (ABaseTrailerVehicle, client type layout; the client's `UCaravanVehicleComponent::bIsTurningInOverTime` is its own): set while the vehicle's turn-in
    /// runs. L__Turn_in pkt46 sends it alone, `[0][SIP 137][1][SIP 0]`, 26 payload bits, to the channel of the vehicle that is turned in (CaravanTurnInCodec::turning_in).
    std::optional<bool> turning_in;
};

class CaravanConversionCodec {
public:
    // ---- what the ability and the deployables are -----------------------------------------------------------------------------

    /// The two abilities of the vehicle bar's first slots (CaravanOpenCodec::kAbilities[0] and [1]): the cooldown each one starts is 5 s
    /// (design/ability-definitions.json: "cooldown": "5" on both; 5.0 in both captures' Cooldowns blocks).
    static constexpr float kCooldownSeconds = 5.0f;
    /// The entries of the wagon's `Cooldowns` array the two abilities take: ReplicationID 1 in L__Convert_to_Raft pkt127 and 2 in
    /// L__Convert_to_Wagon pkt63.
    static constexpr uint32_t kToRaftCooldownItem = 1, kToGroundCooldownItem = 2;

    /// The deployables the preview and the placement name (docs/caravans-rpcs.md 1.3): `Caravan_To_Water` (EDeployableType 2,
    /// CaravanWaterTransformation) in L__Convert_to_Raft pkt127 and pkt350, and `Caravan_To_Ground` (type 3) in L__Convert_to_Wagon
    /// pkt63 and pkt176. Both are bytes of the captures; their names are docs/caravans-rules.md 1.4's.
    static constexpr uint64_t kToRaftDeployable = 0x5429e5a528f70002ULL, kToGroundDeployable = 0x5429e5a52a1f0003ULL;

    /// `Caravan_Transform_To_Raft` / `Caravan_Transform_To_Ground`'s ConstructTimeSeconds: 15.0 in both (docs/caravans-rules.md 1.4, t39),
    /// and ConstructionTimer h133 reads 15.0 in both captures. The deployables' own 10 and 5 are not what the wagon counts down.
    static constexpr float kConstructionSeconds = 15.0f;
    /// What ConstructionCountdownTime starts at: 0.0334 in L__Convert_to_Raft pkt358 and 0.0668 in L__Convert_to_Wagon pkt186, then +0.0668
    /// with each bunch (0.1002, 0.167, 0.2338 ...) -- one and two frames of a 30 Hz server. The countdown here is the time since the start
    /// plus a frame.
    static constexpr float kFirstCountdown = 1.0f / 30.0f;
    /// How often the retail server sends the countdown: the 223 bunches of pkt362 .. pkt1335 are 67 ms apart (docs/caravans-actor.md 5).
    static constexpr int kCountdownStepMs = 67;

    /// `Caravan_Conversion_Cancel`, the interaction the crate store's input is swapped for while the wagon is under construction
    /// (0x5429e512f7370001, design generator:5; InteractionInputData[0] in pkt358 and pkt186).
    static constexpr uint64_t kCancelInteraction = 0x5429e512f7370001ULL;

    // ---- where the converted vehicle ends (docs/caravans-rpcs.md 3.7) ---------------------------------------------------------
    //
    // Out from the DOCK -- TargetTransform's translation (x, y), where the player put the preview -- along the launch direction, a fixed
    // distance: NOT where the 683's DeployedTransform says (the 286's own transform, handed back: the live round of 2026-10-02 put a raft on a
    // hillside by taking it for the spot) and not from the vehicle's own place, which is the dock's only where the preview was not moved: the
    // captures' two (to the centimetre) and the first live round's. The second live round's dock stood 946 cm from the wagon
    // (docs/caravans-rpcs.md 3.7). The anchor is the dock-design reading supported by that one live sample, not a protocol observations: the captures
    // cannot tell the two anchors apart.

    /// The record's own YawOffset: `Caravan_To_Water` 0.0 and `Caravan_To_Ground` 180.0. The captured 683s carry them as DeployableData.
    /// YawOffset (L__Convert_to_Raft pkt350 0.0, L__Convert_to_Wagon pkt176 180.0); the research's reading of the two CacheDB records
    /// agrees (a double 0.0 and a double 180.0 in the records' last field block; the dump is not in the repository). The client adds it to
    /// the yaw of the preview it is shown, so a preview's yaw is the vehicle's heading plus this -- the dock is shown along the heading -- and
    /// the launch direction is TargetTransform's yaw, the dock's, plus this: along the dock to a raft and the other way, behind the raft, to a
    /// wagon. The 683's own YawOffset is -45.0 in the first live round and 0.0 in the second, whose docks both stood at 165.0: it is not the
    /// player's rotation and is not used for the spot.
    static constexpr double kToRaftYawOffsetDeg = 0.0, kToGroundYawOffsetDeg = 180.0;

    /// How far out from the dock the new vehicle is put, along the launch direction -- measured in the two captures, where the dock is the
    /// vehicle's own place (to 0.002 and 0.006 cm), from the vehicle's ReplicatedMovement in the construction's start block (h7 of pkt358 /
    /// pkt186) to its h7 in the end block (pkt1339 / pkt1174): to the raft 2338.280 cm along TargetTransform's yaw (30.0), 0.000 cm to the
    /// side; to the wagon 1031.209 cm along TargetTransform's yaw plus 180 (225.0), 2.468 cm to the side (a residual nothing explains).
    /// Measurements, not derivations: the dock blueprints launch the vehicle out along the dock's own axis --
    /// `BP_Caravan_HuKaelar_LaunchingDock_WaterTranstition` has a LaunchLocation component at (3380, 0, -100) and
    /// `BP_Caravan_HuKaelar_LanuchingDock_LandTransition` a Ground_Spawn_Location at (0, 1790, 260), yaw 90 (docs/caravans-rules.md 1.4) --
    /// but where the dock stands behind the vehicle is not known, and these numbers are not reached from those by any offset the data
    /// names. One sample of each: the land dock's is the less certain.
    static constexpr double kToRaftLaunchCm = 2338.28, kToGroundLaunchCm = 1031.21;

    /// How far from the vehicle the player may put the dock: the radius of the deployable record's placement cylinder, which the preview
    /// is moved within around the vehicle -- 1000 cm for `Caravan_To_Water` and 4000 for `Caravan_To_Ground`, the 683's
    /// PlacementCylinderRadius in both captures (docs/caravans-rpcs.md 3.7, with the heights 800 and 1600). The 683 carries the same numbers,
    /// but they are the client's own: a client that sent a larger one would have the dock, and so the vehicle, wherever it liked, and the
    /// server holds its own copy (test_caravan_conversion_codec reads the captures' against these). `kPlacementSlackCm` is what a
    /// TargetTransform may lie beyond the radius: the second live round's dock was 935 cm out horizontally (946 in space) against 1000, and
    /// nothing says how far past the radius the client lets a preview go, so a hundred more are allowed -- a guess.
    static constexpr double kToRaftPlacementRadiusCm = 1000.0, kToGroundPlacementRadiusCm = 4000.0, kPlacementSlackCm = 100.0;

    /// A raft starts 100.00 cm above the vehicle it was made of (z 10501.53 to 10601.53, pkt358 to pkt1339) and settles 80 cm higher 70 ms
    /// later (10681.53, pkt1345): it is dropped on the water, which is not where this server can say the water is (see kSeaLevelRaftCm).
    static constexpr double kLaunchRiseCm = 100.0;

    /// The height rafts rest at: 10681.53 (L__Convert_to_Raft pkt1345, after the settle), 10690.85 (L__Unstuck_Raft_placed_attempt pkt638,
    /// docs/caravans-driving.md 4.2) and 10689 (the live round of 2026-10-02: the raft the player rode on the water, as `end_ride` logs the
    /// vehicle's own pose) -- one level of water, about 10680 to 10690, in three samples. A HEURISTIC standing in for the terrain and water
    /// trace retail's server does and this one cannot (it has no terrain or water data): a raft launched from a vehicle that stands within
    /// kSeaLevelWindowCm of that level is put at it; one from anywhere else is put kLaunchRiseCm above the vehicle, as retail's is. A
    /// conversion to a wagon keeps the vehicle's height (retail's end block was 204.32 above the raft's, which had not settled).
    static constexpr double kSeaLevelRaftCm = 10680.0, kSeaLevelWindowCm = 1500.0;

    // ---- the controller's RPCs --------------------------------------------------------------------------------------------------

    /// The field of the controller's class cache the flow uses besides DeployableCodec's ClientSpawnDeployableActor 286 and ClientCleanUpClientDeployPreview 136: the client's
    /// ServerHandleStateChangeFromDeployable 683, which the captures name by that number (docs/caravans-rpcs.md 3.7). The index net_function_table.inc gives
    /// (test_caravan_conversion_codec checks it against it).
    static constexpr uint32_t kServerHandleStateChangeFromDeployable = 683;

    /// `ClientSpawnDeployableActor`'s parameters: FClientSpawnDeployableData, a native struct with no members in the SDK
    /// (client type layout), so its layout is the captures': [1 written][int64 DeployableRecordGuid]
    /// [FQuat as four doubles: x, y, z, w][FVector translation][FVector scale][32 bits, zero in both conversions] -- 737 bits.
    struct Preview {
        uint64_t record = 0;
        std::array<double, 4> rotation = {0.0, 0.0, 0.0, 1.0};
        std::array<double, 3> translation{};
        std::array<double, 3> scale = {1.0, 1.0, 1.0};
    };
    static BunchWriter spawn_preview(const Preview& preview);
    /// The unit quaternion of a yaw alone, in the order the preview writes it: x 0, y 0, z sin(yaw / 2), w cos(yaw / 2) (the 286 of
    /// L__Convert_to_Raft: z 0.2185, w 0.9758, which is a yaw of 25.2 degrees), of the yaw as the signed half-turn in (-180, 180] -- w is never negative, as in every capture.
    static std::array<double, 4> rotation_of_yaw(double yaw_deg);
    /// `ClientCleanUpClientDeployPreview`'s parameters: its one parameter, the status, left at its default (1 bit, clear).
    static BunchWriter clean_up_preview();

    /// Reads the parameters of a `ServerHandleStateChangeFromDeployable` that start at bit `pos` of `data` and are `bits` long:
    /// [InVehicleMode: written bit, 3 bits][TargetTransform: written bit, FTransform][DeployableData: written bit, the struct], the
    /// struct being DisplayMode (3 bits), Bounds, NoOverlaps, MustOverlaps and Footprints (a u16 count each of Bounds: 3 bits of type,
    /// the rotation, origin and half extent as nine doubles, two floats), CharacterGuid (128), DeployableRecordGuid (64), YawOffset
    /// (float), bShouldSnapToFloor and bUseMouseToPlace, PlacementCylinderRadius and Height (int32), bShouldRotateAroundBoundsCenter,
    /// PlacementRotationSnappingIncrements (int32), BoundaryType (3 bits), BoundaryOverrideExtent (three doubles),
    /// VerticalPenetrationStart and End (float), ConstructTimeSeconds and LifespanSeconds (int32), DeployableGuid (128),
    /// DeployedTransform, DeployableType (4 bits), DeployableDistanceOffset (float), LastLocation (three doubles), ItemInstance (a
    /// written bit, clear in a conversion) and AssociatedEventInstanceGuid (128) -- 4269 bits in both captures.
    ///
    /// The whole struct is consumed and the block must end where it does: nothing when it is short, has bits left after the last
    /// field, counts more elements than it has bits for (checked before any is read, so a count of 65535 is no loop), carries an
    /// ItemInstance (a placement of an item, not a conversion) or does not fit its own length in any way.
    static std::optional<DeployStateChange> read_state_change(const uint8_t* data, size_t data_len, size_t pos, size_t bits);

    /// Reads the parameters of a `ServerPlaceDeployable` (735, client type layout) that start at bit `pos` of `data` and are `bits`
    /// long: [TargetTransform: written bit, FTransform][DeployableData: written bit, the struct] -- the 683's parameters without the vehicle mode in
    /// front, so 4265 bits where the 683's are 4269 (L__Wagon_Unstuck pkt1165: the research's decoder reads it to `left = 0`, docs/caravans-rpcs.md
    /// 3.8) -- by the same reading of FDeployableComponentData as `read_state_change`, and into the same struct, whose `mode` stays None. Refused,
    /// like it, when it is short, long, counts more elements than it has bits for, or carries an ItemInstance. THE DEPLOY ITEM'S placement is read here too
    /// (L__Place_Own_Caravan pkt181 and A__SPAWN_caravan_start pkt1571, 4265 bits each, record 0x5429e4e6247f0000, type 1): its ItemInstance bit is 0 -- the item is the
    /// 286's, not the 735's (docs/caravans-master.md 0.2; this comment used to say an item deployable's placement is not read here, which assumed it carries one) -- so the one reader serves the
    /// Unstuck's placement and the item's, which `DeployStateChange::record` and `type` tell apart; test_caravan_deploy_codec holds both captures to their last bit. A 735 that
    /// DID carry an item instance is in no capture and is refused.
    static std::optional<DeployStateChange> read_place_deployable(const uint8_t* data, size_t data_len, size_t pos, size_t bits);

    // ---- the wagon's blocks -----------------------------------------------------------------------------------------------------

    /// The actor's own block with the handles `state` sets: [1 rep layout][1 the actor][SIP bits][no checksum][each handle, ascending]
    /// [SIP 0]. The countdown's 57 bits are `VehicleState{.countdown = ...}`; the start of a conversion is every handle but the two
    /// that a ground wagon never has to say (docs/caravans.md M7.7). Throws std::invalid_argument for `handed_back` without a `place`.
    static BunchWriter vehicle_state(const VehicleState& state);

    /// The wagon's InteractableComponent block while it is under construction (L__Convert_to_Raft pkt358, 361 bits; the 787 bits of
    /// L__Convert_to_Wagon pkt186 are this and the maps' two deletions): InteractionInputData[0] swapped to Caravan_Conversion_Cancel,
    /// CurrentInputStates[0] Busy with its cached state Individual, and the ride input's CurrentGuids named again, the owner's alone.
    static BunchWriter cancel_offered(const FIntrepidNetworkGUID& actor, const std::array<uint32_t, 4>& owner);
    /// The same block when a conversion is over (pkt1339's 619 bits and pkt1174's 193, without the maps' deletions of the first):
    /// InteractionInputData[0] back to PID_Caravan_OpenInventory_Interaction, CurrentInputStates[0] and [2] Individual with their
    /// cached state Busy.
    static BunchWriter conversion_done(const FIntrepidNetworkGUID& actor);

    /// The wagon's TrailerTargetCollision (the box on the trailer, a hashed component) attached to the capsule while the vehicle is
    /// being converted: AttachParent the CollisionCylinder (actor + 2), AttachSocketName "Root", RelativeLocation zero and the three
    /// bShouldSnap flags (L__Convert_to_Raft pkt358, 485 bits).
    static BunchWriter trailer_on_capsule(const FIntrepidNetworkGUID& actor);
    /// ... and back on the trailer's mesh when the vehicle is a wagon again: AttachParent TrailerMesh, RelativeLocation and
    /// RelativeScale3D written as three doubles each (L__Convert_to_Wagon pkt1174, 545 bits, whose values carry the float noise of
    /// the engine's own transform -- (-1.7e-11, 2.8e-12, 225.00000000004647) and (1, 1.00000006, 1.00000006)). `kTrailerOffset` and
    /// `kTrailerScale` are what they come to.
    static BunchWriter trailer_on_mesh(const FIntrepidNetworkGUID& actor, const std::array<double, 3>& relative_location = kTrailerOffset,
                                       const std::array<double, 3>& relative_scale = kTrailerScale);
    static constexpr std::array<double, 3> kTrailerOffset = {0.0, 0.0, 225.0}, kTrailerScale = {1.0, 1.0, 1.0};
};

}  // namespace aoc::protocol::emit
