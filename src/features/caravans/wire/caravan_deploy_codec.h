#pragma once
// ============================================================================
//  features/caravans/wire/caravan_deploy_codec.h
//
//  Using the deploy item -- Caravan_Spawn_Item, which the Caravan Master's launch put into the backpack -- and what comes of it (docs/caravans.md M7.4 slice 4,
//  docs/caravans-master.md A.5 and A.6). The retail flow is L__Place_Own_Caravan (pcaps/Lance Bulk Pcap Feb 5.zip, transport_caravans/Place Own Caravan/; Lance's session
//  33/1883470349: controller 802182, pawn 802192, its InteractInfo 802220, the deployable 806244 on channel 8) and the second half of A__SPAWN_caravan_start (pcaps/
//  pcap_zip_all.zip; A's session 17/1235674847, the deployable 296694 on channel 24), in the order the client sees it:
//
//    C>S  pawn 167 ServerItemUsed and 150 ServerActivateItem, the same 225 bits each: Backpack, the slot, the item's instance, no equip slot  pkt131  (ItemActivationCodec's)
//    S>C  controller 286 ClientSpawnDeployableActor, the ITEM form: the deployable's record, the player's own pose, the item   pkt140  (`preview`; 905 parameter bits)
//         ... the client moves the preview within the node's deploy radius
//    C>S  controller 735 ServerPlaceDeployable: where it was put, and the deployable's data                                    pkt181  (CaravanConversionCodec::read_place_deployable)
//    S>C  controller 136 ClientCleanUpClientDeployPreview, the item's 236 Remove, the controller's CaravanLaunchNode := 0,      pkt187  (one packet)
//         the pawn's DeployableFX (577 bits)
//    S>C  the deployable's own open: BP_Caravan_Deployable_C at the placed spot, ONE actor block                               pkt189  (`build_payload`)
//         ... 118.0 s later (docs/caravans-actor.md section 1: three for three)
//    S>C  the deployable's channel closes (reason 0); the pawn's SpawnedVehicle names the wagon, 145 bits                      pkt731  (`spawned_vehicle`)
//    S>C  the wagon's open, at the deployable's place (CaravanOpenCodec; caravan_open_empty_pkt733)                              pkt733
//
//  WHAT IS WHOSE. The 286's writer, the 136 with a status, the pawn's 151 (`ServerCancelDeployFromItem`) and the deployable actor's own property stream
//  (`ADeployableActor`: AuthServerIDReplicated, RemoteRole, Role, OwnerName, OwnerGuid, ActivationTime, DeployLifetime) are redac's, written for the boats lane's ships and
//  LIFTED unchanged (src/protocol/emit/boats/deployable_codec.{h,cpp}: `DeployableCodec`, blobs 8cb0e50f6669db852a331f5c14da006a195b1dac and 1e02ab063b7c7a444f558ec5bf8d250606d11a73
//  of origin/fishing-and-harbours a552d6ec). Held against OUR captures by test_caravan_deploy_codec, which finds them say the caravan's bits too. The reader of the 735 is
//  CaravanConversionCodec::read_place_deployable (the Unstuck's: the same two structs, read to the last bit). What is written here is what neither has: the open of the
//  deployable (its export section, SerializeNewActor with the rotation, the actor block), the pawn's DeployableFX and SpawnedVehicle, and the constants of the flow.
//
//  Every number below is a capture's, and says which; the ones that are not are named as the server's.
// ============================================================================
#include "features/caravans/wire/caravan_open_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/package_map_exporter.h"
#include "protocol/emit/stabled_vehicle_window_codec.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

/// The deployable (BP_Caravan_Deployable_C) as one viewer's client is shown it: the construction pile that stands until its wagon opens.
struct CaravanPile {
    /// Its NetGUID: the actor stands alone, with no component (docs/caravans-actor.md section 4: one actor block).
    FIntrepidNetworkGUID actor;
    /// TargetTransform's translation of the placement, centimetres: the FLOOR the player put it on, which is where retail's open stands (L: -613714.2, 383657.7, 12405.1 in the 735
    /// and in the open of pkt189, to the tenth) -- and its yaw in degrees, the placement's own rotation, snapped by the client to 15 degrees (75, 105 and 315 in the three opens).
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double yaw_deg = 0;
    /// OwnerName and OwnerGuid (handles 20-24): the owner's name -- an ANSI FString -- and CharacterGuid.
    std::string owner_name;
    std::array<uint32_t, 4> owner_guid{};
    /// ActivationTime (handle 25), a float: the synchronized clock when it was placed, FLOORED to a whole second as the three captures' are (13899540.0, 13897835.0, 13790527.0), which
    /// is the clock the client's timer reads (the same one as every cooldown, docs/cooldown-clock.md). DeployLifetime (handle 26): 120.0 in all three.
    float activation_time = 0;
    float lifetime = 120.0f;
};

/// The pawn's DeployableFX (`FDeployableFXData`, client type layout; a property of the pawn's InteractInfo, `UCharacterSecondaryInfo`): handle 13
/// DeployableGuid (the record's id, an int64), 14-17 EffectInstGuid (an FGuid: a random one), 18 DeployedLocation (three doubles: the placement's translation) and 19
/// DeployableOwner (the deployable actor's NetGUID). The struct has no native NetSerialize, so it travels as one handle per leaf (docs/replayout-handle-derivation.md).
struct CaravanDeployableFx {
    uint64_t deployable = 0;
    std::array<uint32_t, 4> effect{};
    std::array<double, 3> location{};
    FIntrepidNetworkGUID owner;
};

class CaravanDeployCodec {
public:
    // ---- what the item and the deployable are ---------------------------------------------------------------------------------------

    /// `Caravan_Spawn_Item` (design/item-definitions.json:38286): the item of the launch (CaravanMaster::kDeployItem is the same record) and the item the 286 and the 167 name.
    static constexpr uint64_t kItem = 0x5429e4da02f00007ULL;
    /// `Caravan_Spawn_Item_Empty` ("Caravan Request Beacon", design/item-definitions.json:38327): opens the summon panel for an empty stabled caravan and places it without a node deploy-radius gate, near the player (CaravanDeploy::kBeaconReachCm).
    static constexpr uint64_t kEmptyItem = 0x5429e57737100000ULL;
    /// The deployable's record, `Caravan_Node_RadiusBound` (docs/caravans-rpcs.md 1.3): the 286's, the 735's DeployableRecordGuid and DeployableFX's handle 13 in both sessions.
    static constexpr uint64_t kDeployable = 0x5429e4e6247f0000ULL;
    /// `Caravan` (CacheDB t91 0x5429e59d4a3a0000, ItemActivationArchetype_Deploy_EmptyCaravan's DeployableId): unrestricted placement (`DeployablePlacementRestrictionType::None`), same BP_Caravan_Deployable_C asset and 120 s lifespan.
    static constexpr uint64_t kEmptyDeployable = 0x5429e59d4a3a0000ULL;
    /// EDeployableType::Caravan, the 735's DeployableType in both sessions (client type layout: 1 = Caravan, 2 and 3 the conversions', 6 the Unstuck's).
    static constexpr uint8_t kDeployableType = 1;
    /// The 286's item tail: one of the item, from the backpack (EItemLocation::Backpack 3: DeployableCodec::kBackpack).
    static constexpr int32_t kItemQuantity = 1;

    /// Caravan Request Beacon RPC field indices (net/rpc/net_function_table.inc).
    static constexpr uint32_t kClientOpenSummonStabledVehiclePanel = 100;         // APlayerCharacter S>C
    static constexpr uint32_t kServerFetchStabledVehiclesByTypeWithRange = 511;   // AAoCPlayerController C>S
    static constexpr uint32_t kServerSummonEmptyStabledVehicle = 953;             // AAoCPlayerController C>S

    /// The deployable's class: `Default__BP_Caravan_Deployable_C` 0x4aa2cc8f2310fd2f under the package `/Game/DesignAssets/Node/BP_Caravan_Deployable` 0xe88075531b6d8c83 (the
    /// export of deployable_open_a_pkt1588 and deployable_open_other_pkt155; Lance's own open carries none: his client knew the class). Retail's class entry carries the Feb
    /// build's network checksum 2737356969; the package's is 0. THE SERVER SENDS NONE (`checksum` false in `exports`): the client takes an export that carries none, as it
    /// took the mount emitter's, and a checksum of a build that is not the client's would be one it could refuse -- a guess either way, which the first live open shows.
    static constexpr uint64_t kClassDefault = 0x4aa2cc8f2310fd2fULL, kClassPackage = 0xe88075531b6d8c83ULL;
    static constexpr uint32_t kClassChecksum = 2737356969u;
    static constexpr const char* kClassName = "Default__BP_Caravan_Deployable_C";
    static constexpr const char* kClassPackagePath = "/Game/DesignAssets/Node/BP_Caravan_Deployable";

    // ---- the flow's numbers ---------------------------------------------------------------------------------------------------------

    /// The wagon opens 118.0 s after its deployable opened, three for three (docs/caravans-actor.md section 1: Lance 01:57:49.003 -> 01:59:47.029; Wojtek 01:29:24.019 ->
    /// 01:31:22.055; A 19:40:56.227 -> 19:42:54.250), and the deployable closes 23 to 24 ms before the wagon opens. The deployable's own DeployLifetime is 120.0. That the 118 is the
    /// SERVER's rule and the client's ExpirationTime (also 118.0 in the Blueprint) only draws the timer is a guess.
    static constexpr double kBirthDelaySeconds = 118.0;
    static constexpr float kLifetimeSeconds = 120.0f;
    /// The wagon opens at yaw 0 whatever the deployable's was (75, 105 and 315): SerializeNewActor has no rotation and ReplicatedMovement's is (0, 0, 0) in all four wagon opens
    /// (docs/caravans-actor.md 2.3). And it stands 96 to 99 cm above the deployable's z -- 99.4 in L, 96.3 in A -- which is the height a wagon rests at over its floor
    /// (CaravanUnstuckCodec::kRestHeightCm, 99.98): the birth uses that, a few centimetres from retail's. x and y are the deployable's.
    static constexpr double kBirthYawDeg = 0.0;

    // ---- the controller's and the pawn's RPCs ---------------------------------------------------------------------------------------

    /// The 286, ITEM form (905 parameter bits, both sessions): the deployable's record at the player's own pose -- `at` is its location and `yaw_deg` its control yaw, which the client
    /// then moves -- with scale 1, and the item the player used (its instance's four words, quantity 1, Backpack). It is DeployableCodec::spawn_deployable, the lifted writer, with the
    /// yaw's quaternion in the half turn (-180, 180] a quaternion with w >= 0 can say (A's 313.26 degrees is -46.74 on the wire). The plain form of the same RPC, 737 bits with a zero
    /// tail, is CaravanConversionCodec::spawn_preview's (the conversions' and the Unstuck's: no item).
    static BunchWriter preview(const std::array<double, 3>& at, double yaw_deg, const CaravanGuid& item);
    static BunchWriter preview(uint64_t deployable_record, const std::array<double, 3>& at, double yaw_deg, const CaravanGuid& item);

    /// Pawn 100 `ClientOpenSummonStabledVehiclePanel(EAoCStabledVehicleType)` (GameSystemsPlugin_parameters.hpp:32945): opens WBP_SummonCaravanMenu.
    static BunchWriter open_summon_panel(uint8_t type = StabledVehicleWindowCodec::kCaravan);

    /// Controller 511 `ServerFetchStabledVehiclesByTypeWithRange(EAoCStabledVehicleType, bool bOnlyEmpty, int32 FetchRange)` (GameSystemsPlugin_parameters.hpp:16609), read to its last bit.
    struct FetchByTypeWithRange {
        uint8_t type = StabledVehicleWindowCodec::kUnknown;
        bool only_empty = false;
        int32_t fetch_range = 0;
        bool operator==(const FetchByTypeWithRange&) const = default;
    };
    static std::optional<FetchByTypeWithRange> read_fetch_by_type_with_range(const uint8_t* data, size_t end, size_t pos);

    /// Controller 953 `ServerSummonEmptyStabledVehicle(const FGuid& StabledVehicleGuid)` (GameSystemsPlugin_parameters.hpp:20458), read to its last bit.
    static std::optional<CaravanGuid> read_summon_empty(const uint8_t* data, size_t end, size_t pos);

    // ---- the pawn's InteractInfo ----------------------------------------------------------------------------------------------------

    /// UCharacterSecondaryInfo's `SpawnedVehicle` (handle 12, a NetGUID): the wagon the deployable became -- 145 bits in the two births, [0][SIP 12][NetGUID][SIP 0] in a block for
    /// the pawn's InteractInfo, `interact_info` the component's own NetGUID (the object id alone, with no server id, as every component of this server's pawn is named).
    static constexpr uint64_t kSpawnedVehicle = 12;
    static BunchWriter spawned_vehicle(const FIntrepidNetworkGUID& interact_info, const FIntrepidNetworkGUID& wagon);
    /// The same property cleared -- the NetGUID of nothing, [0][SIP 12][null NetGUID][SIP 0], 145 bits -- which the owner's pawn is sent when the wagon is gone from the world: L__Turn_in pkt1465, in the packet
    /// that closes the wagon's channel (docs/caravans-turn-in.md A.2; the research's fixture key `mount_ptr_at_close` is historical shorthand, the handle is 12 and not MountPtr's 3).
    static BunchWriter spawned_vehicle_cleared(const FIntrepidNetworkGUID& interact_info);

    /// DeployableFX's handles on the same component.
    static constexpr uint64_t kFxDeployableGuid = 13, kFxEffectInstGuid = 14, kFxDeployedLocation = 18, kFxDeployableOwner = 19;
    /// The block that sets it (577 bits, three captures: the owner's two and a bystander's copy on the owner's InteractInfo).
    static BunchWriter deployable_fx(const FIntrepidNetworkGUID& interact_info, const CaravanDeployableFx& fx);

    // ---- the deployable's open ------------------------------------------------------------------------------------------------------

    /// The export section of the open: the class by name under its package, unless the connection holds it (`class_known`: nothing at all, which is Lance's open). The class entry carries
    /// retail's checksum where `checksum` is set (A's and the bystander's opens) and none where it is not (what the server sends).
    static std::vector<ExportEntry> exports(bool class_known, bool checksum);

    /// SerializeNewActor: the actor, the class, the persistent level and the location in tenths of a centimetre, WITH the rotation (0, yaw, 0) -- retail's open stands at yaw 75,
    /// 105 and 315 -- and no scale or velocity (the three opens: 487 and 490 bits).
    static BunchWriter serialize_new_actor(const CaravanPile& pile);

    /// The actor's one block: [1 rep layout][1 the actor][SIP bits] around DeployableCodec::actor_state's stream -- handles 1 (0), 8 (SimulatedProxy), 16 (Authority), 20 (OwnerName),
    /// 21-24 (OwnerGuid), 25 (ActivationTime) and 26 (DeployLifetime): 487 payload bits for "SmallGirlBigHits" and "SmallGirlBigHitz", 407 for "Wojtek". No bShouldEnableDeploymentZone (19):
    /// the caravan's carries none.
    static BunchWriter actor_block(const CaravanPile& pile);

    /// The export section (when the class is not known), SerializeNewActor and the actor block, appended to `out`: the whole payload of the open, as NpcEmitter::open_fragments takes
    /// it. Returns the bits written; `exports_end_bit`, when given, gets where the export section ends (0 when there is none, which makes the open a single non-partial bunch, as
    /// Lance's was). Throws std::invalid_argument for a pile this wire cannot say: no actor, a place outside the world, a number that is not finite, a name that is not ASCII, an owner with
    /// no guid.
    static size_t build_payload(const CaravanPile& pile, bool class_known, bool checksum, BunchWriter& out, size_t* exports_end_bit = nullptr);
};

}  // namespace aoc::protocol::emit
