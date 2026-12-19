#pragma once
// ============================================================================
//  features/caravans/wire/caravan_unstuck_codec.h
//
//  The wagon's Unstuck button (vehicle bar slot 3, `Caravan_Unstuck` 0x5429e7040ec20001; docs/caravans.md M7.7b, docs/caravans-driving.md
//  section 8, docs/caravans-rpcs.md 3.8) as the client is told of it. The retail flow is L__Wagon_Unstuck (pcaps/Lance Bulk Pcap Feb 5.zip,
//  transport_caravans/Wagon Unstuck/; the wagon 808508 on channel 69, its AbilityComponent 808520; times are the capture's, in ms), in the order
//  the client sees it:
//
//    C>S  ServerTriggerAbility(Caravan_Unstuck) on the wagon's AbilityComponent (field 28)                              pkt53    594
//    S>C  the export of Caravan_Unstuck_Montage and ReplicatedActiveAbilities (field 4): the use, confirmed             pkt62    693
//         ... the driver stays seated for the whole cast, the moves and their acks go on
//    C>S  ServerRequestBranchVerification (field 27): the client's montage has reached its branch, 14.99 s in           pkt1112  15587
//    S>C  ClientSpawnDeployableActor (controller 286): the preview, standing at the wagon's own place                   pkt1113  15634
//    S>C  one block on the AbilityComponent with BOTH of its fields: Cooldowns (field 3, 600 s) and the use's update    pkt1117  15700
//         (field 4: the montage jumped to its "End" section, 15.8873 s)
//    C>S  ServerPlaceDeployable (controller 735): the player put the preview 10 m off, snapped to 60 degrees           pkt1165  16492
//    S>C  ClientCleanUpClientDeployPreview (136), the driver on foot (45, 50, the unseat: CaravanRideCodec), and the    pkt1172  16606
//         wagon's blocks: at the placed X and Y, 101.84 cm above the placed floor, FALLING (movement mode 3, velocity (0, 0, -33))
//    S>C  the wagon has landed: 99.98 cm above the floor, velocity 0, movement mode 1                                   pkt1176  16670
//
//  The raft (L__Raft_Unstuck) is the same up to the preview and has no placement: its 286 comes at 14.85 s, its cooldown before the client's
//  verification and its use ends with a montage of null (pkt1110) where the wagon's jumps; no 735 follows in the 48.7 s of the capture, and the
//  capture of the placed attempt is a dismount and a mount (the capturer's note calls the action buggy). A raft's Unstuck is not built.
//
//  What this file holds is the wire: the montage's export, the use's confirmation, its end-of-cast block (the cooldown and the jump, which
//  retail sends as ONE block), its end, the cooldown's removal, the preview, and the wagon's blocks of the relocation and of the landing --
//  `CaravanConversionCodec::spawn_preview`, `CooldownCodec::cooldown_at`, `ActiveAbilityCodec::monster_ability` and
//  `CaravanConversionCodec::vehicle_state` are the writers, and the ones with a capture behind them are held bit for bit against it by
//  test_caravan_unstuck_codec. The reader of the placement is `CaravanConversionCodec::read_place_deployable`: the 735 carries the 683's two
//  structs. What the server SENDS of these, to whom and when, is CaravanService's choice (docs/caravans.md "M7.7b as built").
//
//  Every number below is a capture's or the design data's, and says which; the ones that are neither are named as the server's.
// ============================================================================
#include "features/caravans/wire/caravan_conversion_codec.h"
#include "features/caravans/wire/caravan_open_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/cooldown_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/package_map_exporter.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

class CaravanUnstuckCodec {
public:
    // ---- what the ability and the deployable are ------------------------------------------------------------------------------

    /// The ability's slot in the vehicle bar's order (CaravanOpenCodec::kAbilities[2], vehicle-bar slot 3) and its record
    /// (design/ability-definitions.json:5841-5842: Caravan_Unstuck, class Caravan; the trigger of pkt53 and the item of pkt62 name it).
    static constexpr size_t kAbilitySlot = 2;
    static constexpr uint64_t kAbility = CaravanOpenCodec::kAbilities[kAbilitySlot];

    /// The deployable the preview and the placement name, `EDeployableType::CaravanUnstuck` = 6 (client type layout), the record
    /// of pkt1113's preview and pkt1165's placement (docs/caravans-rpcs.md 1.3) and the type that placement carries.
    static constexpr uint64_t kDeployable = 0x5429e77d02260000ULL;
    static constexpr uint8_t kDeployableType = 6;

    /// The cooldown: design/ability-definitions.json:5847-5848 (`"cooldown": "600"`, `"disable_during_cooldown": true`) and pkt1117's entry
    /// (InitialCooldown 600.0; its end is its start and 600 s). It starts when the CAST ENDS -- pkt1117, 15.1 s after the trigger -- not at the
    /// trigger and not at the placement. `kCooldownItem` is the entry of the wagon's `Cooldowns` array it takes: ReplicationID 1 in pkt1117, which
    /// was the first ability used on that component; the next after the conversions' 1 and 2 and the boost's 3 (CaravanConversionCodec,
    /// CaravanBoostCodec) is this server's choice -- the entries are told apart by their ability's record, and the array's own key is the one
    /// counter all of them share.
    static constexpr float kCooldownSeconds = 600.0f;
    static constexpr uint32_t kCooldownItem = 4;

    /// The cast: `cast_end` 15.0 s (design/ability-gates.json:31811-31824: the hit "Caravan_Unstuck_Trigger" at 14.8869 s, the cast's end and the
    /// montage's at 15.0). The preview reached the client 15.04 s after its trigger in the wagon's capture (pkt53 to pkt1113, 594 to 15634 ms) and
    /// 14.85 s in the raft's (pkt28 to pkt1095), both counted on the client's own clock, a latency each way included.
    static constexpr double kCastSeconds = 15.0;
    /// Where the montage jumps to at the end of the cast, MontagePosition of pkt1117's item to the bit: the "End" section of
    /// Caravan_Unstuck_Montage (design/ability-cast-sections.json:1369, `resume` 15.887321472167969; design/ability-gates.json:31827-31829: sections 0.0
    /// and 15.8873).
    static constexpr float kResumeSeconds = 15.887321472167969f;

    /// The montage's NetGUID and its package's, and their paths, from the export of pkt62 (an entry of flags 5, a path and a network checksum,
    /// the checksum itself 0, under an outer of the same flags and checksum with the null guid behind it): the ids are retail's, odd as every
    /// static object's is (net/game_server/game_server_abilities.inl, `montage_asset_ids`).
    static constexpr uint64_t kMontage = 0xb39a8d0b29ed73ddULL, kMontagePackage = 0xf898310d55d00007ULL;
    static constexpr const char* kMontageName = "Caravan_Unstuck_Montage";
    static constexpr const char* kMontagePath = "/Game/Characters/Animations/Mounts_Rider/Vehicle/Caravan/Caravan_Unstuck_Montage";

    /// The AbilityComponent's `ServerRequestBranchVerification` (field 27 of its class cache, 242 parameter bits of pkt1112, the field GameServer::kServerRequestBranchVerification
    /// names) and `ServerEndAbility` (field 23, sent when the driver cancels the Unstuck cast or preview); the controller's `ServerPlaceDeployable` (735; pkt1165) is DeployableCodec's.
    /// test_caravan_unstuck_codec checks these against net_function_table.inc.
    static constexpr uint32_t kServerEndAbility = 23;
    static constexpr uint32_t kServerRequestBranchVerification = 27;
    /// The AbilityComponent's field bound: the 31 every block on it is written against (CooldownCodec::kFieldMax).
    static constexpr uint32_t kAbilityFieldMax = CooldownCodec::kFieldMax;

    // ---- where the wagon goes -----------------------------------------------------------------------------------------------------

    /// How far from the wagon the preview may be put, the record's placement cylinder: DeployableData.PlacementCylinderRadius 3500 and
    /// PlacementCylinderHeight 2000 in pkt1165 (the 683s' are 1000 x 800 and 4000 x 1600, CaravanConversionCodec). They are the CLIENT's numbers
    /// -- no design file holds the record, `grep 5429e77d02260000 design/` finds nothing -- so the server keeps its own copy of the radius and a
    /// hundred centimetres of slack (CaravanConversionCodec::kPlacementSlackCm): the capture's own placement was 1019 cm from the wagon. The cylinder's
    /// centre is the wagon's pivot, a guess the conversions share (docs/caravans-rpcs.md 3.7). The height is read as the whole cylinder's, so a
    /// placement may be that far above or below the wagon: the data does not say whether it is a half or a whole height, and 2000 is the larger
    /// bound -- a generous guess, flagged: its only use is to refuse a placement that names a floor kilometres away.
    static constexpr double kPlacementRadiusCm = 3500.0, kPlacementHeightCm = 2000.0;

    /// The wagon's height over the FLOOR the player placed it on, TargetTransform's z (the floor under the preview: pkt1165 12269.48): the
    /// relocation block's z is 101.84 above it (12371.32, pkt1172) and the landing block's 99.98 (12369.46, pkt1176). The second is where the wagon
    /// rests; the first is where retail's server puts it down to fall from -- (0, 0, -33) cm/s, one frame of gravity at 30 Hz (980 / 30 = 32.7) --
    /// and the 1.86 cm between them are the two frames it falls in the 64 ms between the blocks (a guess at the physics: the numbers are the capture's).
    static constexpr double kRelocationRiseCm = 101.84, kRestHeightCm = 99.98;
    static constexpr std::array<double, 3> kFallVelocityCmS = {0.0, 0.0, -33.0};
    /// The movement modes of ReplicatedMovementMode (h33): 3 in pkt1172 -- the wagon falls onto the ground the player stands near -- and 1 in pkt1176,
    /// where it has landed; plain EMovementMode numbers (MOVE_Falling 3, MOVE_Walking 1), docs/caravans-actor.md section 8 item 4: "not proven from
    /// the client binary".
    static constexpr uint8_t kMovementModeFalling = 3, kMovementModeWalking = 1;
    /// The based movement's BaseID in pkt1172, h23 beside a null h28 (the MovementBase cleared), and the delay of the landing block, 64 ms after the
    /// relocation's (pkt1172 at 16606 ms, pkt1176 at 16670; h31 417561.46875 to 417561.53125, 0.0625 s). The landing's own h23/h28 name a landscape
    /// component of the level (BaseID 3 and the id 11661932456370169847), which no connection here has been sent: they are left out, as the
    /// conversions' end blocks leave out theirs.
    static constexpr uint16_t kBaseId = 2;
    static constexpr int kLandingDelayMs = 64;

    /// How long a preview nobody places stays: the placement's LifespanSeconds, 120 in pkt1165. A GUESS that it is what bounds the preview -- the
    /// field is the deployable's own lifespan, and the raft's capture holds a preview that stood 33 s with the driver seated and nothing cancelled.
    static constexpr double kPreviewLifespanSeconds = 120.0;

    // ---- the montage and the use ---------------------------------------------------------------------------------------------------

    /// The export section of the montage (pkt62's, 1401 bits, rebuilt bit for bit): the montage under its package. It goes in a bunch of its own
    /// before the block that names it (`ICaravanSink::controller_exports`: exports are the connection's, not a channel's).
    static BunchWriter montage_exports();

    /// The use confirmed, as the wagon's AbilityComponent holds it in ReplicatedActiveAbilities (field 4, the legacy fast-array path: the bit in
    /// front of the delta SET, as every retail block has it): item `item` against key `array_key` (its base the key before), Ability
    /// Caravan_Unstuck, `instance_id` -- the trigger's ClientInstanceId, which the item echoes as ServerInstanceId (the wagon's 0 and the raft's 5 are
    /// both the client's own, pkt53 and pkt28) --, no targets and no placement, the cast duration 0, the montage under group "DefaultGroup" at position
    /// 0 with no jump, the counter 0 and the wagon as instigator: 978 bits in pkt62 (957 of them the field), rebuilt bit for bit. `replaced_item`,
    /// when it is not 0, is the previous use's item, deleted in the same delta ("a swing follows a swing", ActiveAbilityCodec::monster_ability).
    /// `montage` is the wagon's unless a test says another: the raft's is 0x9006681c126a1d77 (pkt36), whose item is otherwise the same.
    static BunchWriter cast_started(const FIntrepidNetworkGUID& wagon, int32_t instance_id, uint32_t array_key, uint32_t item,
                                    uint32_t replaced_item = 0, uint64_t montage = kMontage);

    /// The cast is over: ONE block on the AbilityComponent with its two fields in retail's order, Cooldowns (field 3: `cooldown` as entry
    /// `cooldown_item` -- the server's is `kCooldownItem`, the capture's 1 -- under key `cooldown_key`, CooldownCodec::cooldown_at's item) and then
    /// the use's update (field 4: the same item `item`, key `array_key`, counter `counter`, MayJumpToPosition set and MontagePosition
    /// `kResumeSeconds` -- the jump to "End"), 1417 bits in pkt1117, rebuilt bit for bit. The caller says when the cooldown began
    /// (AbilityCooldown::started on the synchronized clock).
    static BunchWriter cast_ended(const FIntrepidNetworkGUID& wagon, int32_t instance_id, uint32_t array_key, uint32_t item,
                                  uint32_t counter, uint32_t cooldown_key, uint32_t cooldown_item, const AbilityCooldown& cooldown);

    /// The use ended: the same item once more, counter `counter`, its montage null and no jump -- how retail ends a use of the raft's Unstuck
    /// (pkt1110, 978 bits, rebuilt bit for bit) and a creature's swing (ActiveAbilityCodec). The wagon's own end is in no capture: the item
    /// stays as pkt1117 left it for the 2.4 s the capture goes on. This server sends it when the use is over for it -- the placement made, the
    /// preview lapsed, the driver off the wagon, the cast cancelled -- so that the client's ability does not stay active (unseen).
    static BunchWriter cast_over(const FIntrepidNetworkGUID& wagon, int32_t instance_id, uint32_t array_key, uint32_t item, uint32_t counter);

    /// The cooldown taken off the wagon's `Cooldowns`: the entry `item` deleted (key `array_key` against the one before it), the form of
    /// CooldownCodec::cooldown_ended with the wagon's whole NetGUID and the bit in front of the delta set, as `cooldown_at` has it. In no capture:
    /// it is what `!caravan unstuck-reset` sends so that a tester's client forgets the 600 s.
    static BunchWriter cooldown_removed(const FIntrepidNetworkGUID& wagon, uint32_t array_key, uint32_t item);

    // ---- the controller's RPCs and the wagon ---------------------------------------------------------------------------------------

    /// `ClientSpawnDeployableActor` of the Unstuck's record at the wagon's own place, facing its heading: 737 parameter bits (pkt1113: the 286 of
    /// CaravanConversionCodec, whose layout it is, with this record, the wagon's pivot as its translation and its yaw as a quaternion of a yaw
    /// alone -- written in (-180, 180], so that w is never negative, as retail's is).
    static BunchWriter preview(const std::array<double, 3>& wagon, double yaw_deg);

    /// The wagon's actor block of the relocation, standing at `floor` -- the floor the player placed it on, TargetTransform's translation -- facing
    /// `yaw_deg`: ReplicatedMovement `kRelocationRiseCm` above the floor falling at `kFallVelocityCmS`, the transform clock `server_time` and movement mode
    /// `kMovementModeFalling`. For the DRIVER's connection `handed_back` is set, which adds retail's hand-back (handles 1, 8, 15, 21, 22), the based
    /// movement cleared (23 = `kBaseId`, 28 null) and the driver's input cleared (67): 836 bits in pkt1172, rebuilt bit for bit. Every other view
    /// holds none of that and is sent handles 7, 31 and 33 alone.
    static BunchWriter relocated(const std::array<double, 3>& floor, double yaw_deg, float server_time, bool handed_back);

    /// ... and 64 ms later, the wagon landed: ReplicatedMovement `kRestHeightCm` above the floor at rest, the transform clock and movement mode
    /// `kMovementModeWalking` (handles 7, 31 and 33 of pkt1176's five; 23 and 28 are left out, above).
    static BunchWriter landed(const std::array<double, 3>& floor, double yaw_deg, float server_time);
    /// Where the landed wagon is: `floor` and `kRestHeightCm` above it.
    static std::array<double, 3> resting_at(const std::array<double, 3>& floor);
};

}  // namespace aoc::protocol::emit
