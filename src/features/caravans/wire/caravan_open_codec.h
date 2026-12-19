#pragma once
// ============================================================================
//  features/caravans/wire/caravan_open_codec.h
//
//  A caravan is a player's trade wagon: a vehicle bought at the Caravan Master,
//  put in the world by its owner (it opens where its deployable stood, 118 s
//  after it was placed), driven from its seat and loaded with commodity crates
//  (docs/caravans.md section 1). This is how it appears on the wire: what the
//  retail server sends when a player's `Caravan_Base_C` is shown to a client,
//  in retail's own order, rebuilt from plain values and held bit for bit
//  against the three wagon opens of design generator by
//  test_caravan_open_codec:
//
//    caravan_open_empty_pkt733   L__Spawn_EMPTY_Carvan        the owner, no cargo
//    caravan_open_loaded_pkt602  L__Spawn_Wagon_with_Cargo    the owner, loaded
//    caravan_open_other_pkt117   L__Wagon_Created_by_Other_Player
//                                                             another player's wagon,
//                                                             loaded, on a connection
//                                                             that knew no caravan class
//
//  What a wagon is in the game and which of its parts travel in the open is
//  docs/caravans-actor.md; this header is its section 2 as code. The wagon is
//  a character-like actor (ABaseTrailerVehicle) with twelve blocks, in this
//  order and at these NetGUID offsets from the actor (the hashed ones are
//  `constant ^ (actor << 1)`, caravans-actor.md 2.6):
//
//     1  the actor                      ABaseTrailerVehicle, handles 1..78
//     2  CharMoveComp (hashed)          UAoCCaravanMovement, bIsActive
//     3  AlignmentComponent    +4       Instigator [the wagon], Event_Defender [the event]
//     4  InteractInfo          +6       CreatureOwnerGuid = the owner
//     5  BaseCharacterInfo     +8       CharacterGuid, the owner's name, ServerId
//     6  CombatInfo            +10      bIsDead
//     7  AbilityComponent      +12      the six caravan abilities, to load
//     8  StatsComponent        +14      11 stats, TempHealth, the road effect (no rep layout)
//     9  InteractableComponent +18      the crate store (input 0) and the ride (input 2)
//    10  ActorAuthGlobalQuestConsumerComponent +20
//                                       the PvP event quest (no rep layout)
//    11  TrailerTargetCollision (hashed) UBoxComponent, AttachParent = TrailerMesh
//    12  CaravanVehicleComponent +22    a dynamic sub-object: owner, record, six parts
//
//  TrailerMesh (hashed) is exported and has no block; CharMoveComp,
//  TrailerMesh and TrailerTargetCollision are named by the hash, the rest by
//  their offset. The export section and SerializeNewActor come first, as in
//  every open of this wire (NpcEmitter::build_class_payload).
//
//  What is reused and what is not (caravans-actor.md 7.2). AlignmentCodec,
//  MountLinkCodec (InteractInfo, BaseCharacterInfo), NpcCombatCodec,
//  AbilityComponentCodec, ActorMovementCodec, ItemInstanceCodec, QuestCodec,
//  the stat FastArray's delta (aoc::wire::stat_array_delta), EffectInstanceCodec
//  and StatFloatArrayCodec's items and NpcInteractableCodec's two state maps
//  write their parts here unchanged. Three things they cannot write, so
//  they are written here:
//
//  * The stats component. Retail's carries three custom-delta fields in ONE
//    block (6 StatRepInt32EveryoneProxy, 10 StatRepFloatArrayEveryoneProxy,
//    11 CurrentEffects) and sets the bit in front of each of them, where
//    CharacterReplicationCodec::stats_component_at, StatFloatArrayCodec and
//    EffectInstanceCodec each write one field per block with that bit clear
//    ("legacy FastArray"). The bit is the first thing the client's custom-delta
//    receiver reads of a field when the net version allows it
//    (protocol notes) and is 1 in all three fixtures,
//    as it is on the GameState's own fields (NodeTableCodec::delta) and the
//    cargo actor's Stats (CargoActorCodec::stats_state). The items are those
//    codecs' own.
//  * The InteractableComponent's open: one writer for both inputs, the crate
//    store's (icon, PID, `CargoInteraction`) and the ride's (PID without a
//    name, socket, rider animation, `Detach_Location`), with the cached state
//    Public. MountLinkCodec::rider_interaction writes the ride alone with its
//    cached state Individual, SaddleBagCodec::interaction a bag's two inputs.
//  * The actor's own handles 75..78 (VehicleOwnersGuid), 23 and 28 (based
//    movement) and 31 (the transform clock), and the two small blocks that
//    have no counterpart (CharMoveComp, TrailerTargetCollision).
//
//  One part has no record behind it: the quest consumer. The event quest
//  (DefaultCaravanQuest_PVPOnly, 0x5429e8df97340000; CacheDB t365, read in
//  docs/caravans-rules.md section 4) is in no file of design/, so the numbers
//  of its instance -- the two objectives, the reward, the marker -- are
//  retail's own, read out of the three fixtures, where they are the same
//  (test_caravan_open_codec holds the whole block bit for bit); only the
//  values that differ from one wagon to the next are parameters
//  (CaravanQuest). Until the event is a record of a catalogue
//  (docs/caravans.md M7.8) `CaravanOpenParams::quest` may be left unset, and
//  the component is then bound empty, as NpcEmitter::build_mount_payload
//  binds the parts it cannot fill.
// ============================================================================
#include "protocol/emit/alignment_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/item_instance_codec.h"
#include "protocol/emit/mount_link_codec.h"
#include "protocol/emit/package_map_exporter.h"
#include "protocol/emit/quest_codec.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

/// An FGuid as its four words, A..D: a CharacterGuid, an item instance's, a
/// quest instance's (the form MountLinkCodec::Guid and AlignmentCodec use).
using CaravanGuid = std::array<uint32_t, 4>;

/// EEquipSlot of a caravan's six structural parts plus up to five utility slots (client type layout).
enum class CaravanSlot : uint8_t {
    Chassis = 42, Carriage = 43, Wheels = 44, BeastOfBurden = 45, Harness = 46, Armor = 47,
    Utility_1 = 48, Utility_2 = 49, Utility_3 = 50, Utility_4 = 51, Utility_5 = 52,
};

/// The 11 values of StatRepInt32EveryoneProxy, the stats a bystander reads.
/// Retail sends them in the order of the members below; the replication ids
/// and the records are the codec's (the same in every capture). Health and
/// MaxHealth 220681, the speeds 200.4 and 200.2 and character type 3 are what
/// all three fixtures carry (caravans-actor.md 2.4).
struct CaravanStats {
    float health = 0, max_health = 0;
    float mana = 0, max_mana = 0;
    float move_speed_mult = 0;
    float physical_penetration = 0, magical_penetration = 0;
    float stealth_level = 0;
    float caravan_move_speed = 0, caravan_move_speed_water = 0;
    float character_type = 0;
};

/// One of the wagon's parts, an entry of CaravanComponents: the slot it
/// sits in, the item that is in it and whether it is the vehicle's base part.
struct CaravanComponentItem {
    CaravanSlot slot = CaravanSlot::Chassis;
    PlainItemWireState item;
    bool base_component = true;
};

/// What differs from one wagon's event quest to the next. Everything else of
/// the instance (the record, the two objectives, the reward, the marker, the
/// 18 variables) is the codec's, retail's own.
struct CaravanQuest {
    CaravanGuid instance{};                    // the quest's InstanceGuid; the Event_Defender alignment's
    std::array<CaravanGuid, 2> objectives{};   // InstanceGuid of CaravanTurnInObjective, CaravanAttackObjective
    // SourceActorGuid: the wagon's CharacterGuid in two captures, another guid on the EMPTY wagon's
    // (caravans-actor.md section 3).
    CaravanGuid source_actor{};
    double start_time = 0;                     // ActivationStartTime of the quest and both objectives
    CaravanGuid reward_item{};                 // the guid of the reward's one FItemInstance
    uint64_t reward_created = 0;               // its CreationTime, the same in every copy of the quest (pkt223 and 598216 hold the wagon open's value)
};

/// Which of the quest's two objectives a copy of the quest carries; CaravanQuest::objectives is indexed by it.
enum class CaravanObjective : uint8_t { TurnIn = 0, Attack = 1 };

/// What one COPY of the event quest holds besides what `CaravanQuest` says, because the copies differ in exactly these: the wagon's own consumer has both objectives and its owner as the one participant (counts 0,
/// the three wagon opens); the launcher's controller consumer only the TurnIn objective and the launcher (event_consumers_a_pkt250_259.json `consumer_598216`, counts 0); an Attacker's only the Attack objective, with
/// the objective instance of the wagon's, and the Attacker (event_attacker_lance_pkt205.json `quest_consumer_add_223`, counts 2). The reward's CreationTime is the quest's, the same in all three
/// (CaravanQuest::reward_created).
struct CaravanQuestCopy {
    std::vector<CaravanObjective> objectives;
    std::vector<CaravanGuid> participants;   // ActiveParticipants and AllTimeParticipants alike
    int32_t participant_count = 0;           // the two counts that follow the lists
};

/// A wagon as one viewer's client is shown it. Plain values: nothing here is
/// looked up, so a test and a server fill it the same way.
struct CaravanOpenParams {
    /// The wagon's NetGUID. Its components follow at +4 .. +22 under the same
    /// ServerId and Randomizer, the hashed ones by the formula of
    /// caravans-actor.md 2.6.
    FIntrepidNetworkGUID actor;
    /// Where it stands, in centimetres. Retail's open carries it twice, in
    /// tenths in SerializeNewActor and in hundredths in ReplicatedMovement;
    /// both come from this one value. The wagon opens at yaw 0 in all four
    /// captures (no rotation in SerializeNewActor, FRepMovement's is zero).
    double x_cm = 0, y_cm = 0, z_cm = 0;
    /// The way it faces, in degrees (a yaw grows to the right). Zero, retail's, writes no rotation anywhere and the open
    /// is the one the three fixtures hold. A wagon that has been driven and is shown again faces where it was left: the
    /// yaw goes into ReplicatedMovement, where every later retail update carries a wagon's heading, and into
    /// SerializeNewActor as the loot pile's dormancy reopen carries its own (docs/caravans.md, "M7.2 as built": no
    /// capture holds an open of a turned wagon, so this is the one part of it that is this server's own reading).
    double yaw_deg = 0;
    /// ReplicatedServerLastTransformUpdateTimeStamp (h31) and the static
    /// level component the wagon stands on (ReplicatedBasedMovement, h23 BaseID
    /// 1 and h28 MovementBase). Retail sends both; whether a client that is
    /// sent neither draws the wagon is untested (caravans-actor.md section 9,
    /// item 3), so each can be left out. The base is a component of the
    /// level the viewer's client must know.
    std::optional<float> server_time;
    std::optional<FIntrepidNetworkGUID> movement_base;
    /// The wagon's own CharacterGuid (BaseCharacterInfo h3-6): the Instigator
    /// alignment's instance and the road effect's instigator and source.
    CaravanGuid caravan_guid{};
    /// The owner's CharacterGuid: VehicleOwnersGuid (h75-78), CreatureOwnerGuid,
    /// PersistData.OwningPlayer, whom the IC's inputs and maps name.
    CaravanGuid owner_guid{};
    /// CreatureOwnerName, the owner's name: the nameplate reads it. The wagon
    /// has no CharacterName of its own (the class default is "Caravan").
    std::string owner_name;
    /// BaseCharacterInfo.ServerId: equal to the actor's ServerId in every capture.
    int32_t server_id = 0;
    CaravanStats stats;
    /// The wagon is dead: its CombatInfo's bIsDead (h5) is true, as the death tick sets it (kill_death_lance_pkt321 `wagon_combat_info`). The Health the open carries is `stats.health` (0 for a dead wagon): this flag
    /// writes nothing else. What else a client is told of a death (the released actor, the four inputs Busy, the road effect's removal) is CaravanDeathCodec's, sent after the open. INFERRED for a late viewer: no capture
    /// holds an open of a dead wagon.
    bool dead = false;
    /// The Attack objective's Count the quest's 18 variables carry (QC field 4): 0 in every open of a living wagon (all three open fixtures), CaravanDeathCodec::kAttackCountAtDeath (1) in the open of a wagon between the
    /// death tick and the failure tick -- what the connected viewer's death tick set and the failure tick has not deleted yet. INFERRED for that viewer: no capture holds the open (docs/caravans-kill.md section 6).
    /// Used only when `quest` is set.
    int32_t attack_count = 0;
    /// StartTime of the selected road effect, on the synchronized effect clock.
    double road_effect_start = 0;
    /// Capture default (docs/caravans-actor.md row 8); runtime explicitly chooses contact or zero.
    uint64_t road_effect_record = 0x5429e8822b8d0006ULL;
    /// The six parts, written in the order given. Retail's: Chassis,
    /// Carriage, Wheels, Harness, BeastOfBurden, Armor.
    std::vector<CaravanComponentItem> components;
    /// CaravanBaseGuid: the vehicle's record (Caravan_Basic, 0x5429e4f1fd0e05c0)
    /// and StabledVehicleType (EAoCStabledVehicleType, 1 Caravan).
    uint64_t caravan_base = 0;
    uint8_t stabled_vehicle_type = 1;
    /// Whose client this open is for. The owner's has no state maps in its
    /// InteractableComponent; another player's has them (fields 9 and 10, the
    /// owner's guid on inputs 0 and 2). A wagon's own owner is sent the maps a
    /// few seconds after the open in the one capture that shows it, and what
    /// triggers them is not in the captures (caravans-actor.md section 3,
    /// section 9 item 4).
    bool viewer_is_owner = true;
    /// Whether the InteractableComponent's two state maps (fields 9 and 10) are in the open. Unset: retail's rule,
    /// another player's open has them and the owner's does not. A server that wants its owner to be able to press F
    /// sets it: the client's CurrentInputStates stay Busy on every zone without the maps naming the owner, and a
    /// Busy zone fails HasInteractionPermissions before the press can send a 78 (docs/mounts.md, "Getting on:
    /// CurrentInputStates and the F prompt"; retail's own mount opens carry them for the owner, and a wagon's owner
    /// is sent them 3.3 s after the open in the one capture that shows it, caravans-actor.md section 3).
    std::optional<bool> state_maps;
    /// The event is on: the Event_Defender alignment and the quest consumer's
    /// field 8 appear. Both name the quest's instance, so a loaded wagon needs
    /// `quest`. Cargo or a started event is what drives it; three captures
    /// cannot tell which (caravans-actor.md section 9, item 5).
    bool loaded = false;
    /// The event quest; unset binds the quest consumer empty.
    std::optional<CaravanQuest> quest;
};

/// What the viewer's connection has been sent already, and how the exports
/// are written. The first wagon a connection is shown exports the class, the
/// rider's animation class and CaravanVehicleComponent's class (the
/// `other_pkt117` fixture); the next ones do not (`empty_pkt733`,
/// `loaded_pkt602`).
struct CaravanOpenExports {
    bool class_known = false;                    // Default__Caravan_Base_C
    bool rider_animation_class_known = false;    // PC_Master_MountHorse_AnimBP_C
    bool vehicle_component_class_known = false;  // CaravanVehicleComponent
    /// Retail's class and component exports carry their network checksums
    /// (the Feb build's). The mount emitter sends none and the client takes
    /// that; whether this client refuses a caravan whose checksums are not its
    /// own is a probe of docs/caravans.md M7.1. False writes none.
    bool checksums = true;
};

class CaravanOpenCodec {
public:
    // ---- identity (caravans-actor.md 2.2, 2.6) --------------------------------

    /// Default__Caravan_Base_C under /Game/CaravanBPs/Caravan_Base: the
    /// archetype of SerializeNewActor and the class export (2.2 row 1).
    static constexpr uint64_t kClassDefault = 0xe606091e6d3304c5ULL;
    static constexpr uint32_t kClassChecksum = 768249403u;
    static constexpr uint64_t kClassPackage = 0x64daf16852d0a6cbULL;
    /// The stably named components' offsets from the actor (2.2).
    static constexpr uint64_t kAlignmentOffset = 4, kInteractInfoOffset = 6, kCharacterInfoOffset = 8,
                              kCombatInfoOffset = 10, kAbilityOffset = 12, kStatsOffset = 14,
                              kInteractableOffset = 18, kQuestConsumerOffset = 20, kVehicleComponentOffset = 22;
    /// The hashed ids' constants: id = constant ^ (actor.ObjectId << 1) (2.6),
    /// identical on both servers of the captures and in all four wagons.
    static constexpr uint64_t kCharMoveCompHash = 0x2273a122d26a1bfeULL, kTrailerMeshHash = 0xd35459bfd384a2d2ULL,
                              kTrailerTargetCollisionHash = 0x61ffecff551d6ff0ULL;
    /// `CharacterMesh0`'s constant: the mesh the actor is drawn on when it is a raft (the wagon's open never exports it -- retail
    /// exports it later, to the player's pawn channel while a conversion runs, pkt406 of L__Convert_to_Raft -- and the raft's driver is
    /// seated on it). 0x72f94f0315019568 ^ (806250 << 1) = 8284739864182198204 is the id both the export of
    /// design generator and the rider's AttachComponent of
    /// ride_raft_lance_pkt111.json (pkt121) carry; a mount's own mesh is the same constant against the mount's id (test_mount_open.cpp,
    /// "kCharacterMeshExport1105": 0x72f94f0315384538 for the actor 0x1ce828).
    static constexpr uint64_t kCharacterMeshHash = 0x72f94f0315019568ULL;
    /// The component exports' class checksums (2.2). The IC's is
    /// InteractableComponentClass::kClassChecksum, the stats component's
    /// CargoActorCodec::kStatsChecksum.
    static constexpr uint32_t kCharMoveCompChecksum = 3400199742u, kAlignmentChecksum = 1069384348u,
                              kInteractInfoChecksum = 3257521646u, kCharacterInfoChecksum = 3425465655u,
                              kCombatInfoChecksum = 3698094619u, kAbilityChecksum = 2657332828u,
                              kStatsChecksum = 4031330514u, kInteractableChecksum = 2170799233u,
                              kQuestConsumerChecksum = 11800912u, kTrailerMeshChecksum = 3094778671u,
                              kTrailerTargetCollisionChecksum = 3094778671u;
    /// The rider's animation class: exported right before the IC, as a mount's
    /// is (docs/mounts.md:1097), and the IC's AttachmentAnimation names it.
    static constexpr uint64_t kRiderAnimationClass = 0x402a022d2ab0db61ULL,
                              kRiderAnimationPackage = 0x922d065ca338c4e3ULL;
    /// CaravanVehicleComponent's native class, exported with the first open
    /// (2.2 row 14); its package is /Script/GameSystemsPlugin by GUID alone.
    static constexpr uint64_t kVehicleComponentClass = 0xb208d4d46268cf3fULL;
    static constexpr uint32_t kVehicleComponentChecksum = 1024296978u;
    /// Event_Defender, the alignment the wagon carries while its event is on (0x5429e458e5c70002, design/character-relationships.json:218). The open writes it on the wagon (`alignments`);
    /// CaravanEvent::kEventDefenderAlignment is this value, the Defenders' own on their characters.
    static constexpr uint64_t kEventDefenderAlignment = 0x5429e458e5c70002ULL;
    /// The ArrayReplicationKeys of the FastArrays the open carries, each
    /// against base 0 (all three fixtures): what the next delta of the array
    /// builds on. Health changing after the open goes out as key 25 against 24.
    static constexpr uint32_t kStatsArrayKey = 24, kStatFloatArrayKey = 2, kEffectsArrayKey = 1;
    static constexpr uint32_t kQuestCacheKey = 1, kQuestVariablesKey = 2, kQuestGroupsKey = 2;
    /// The ReplicationID of the one item of the stats component's CurrentEffects (field 11): the road effect, 1 in all three fixtures. The open writes it, the road's changes and the death tick's
    /// removal of it (CaravanEffectRemoval; kill_death_a_pkt432 `wagon_stats`) name the same slot.
    static constexpr uint32_t kRoadEffectReplicationId = 1;
    /// The ReplicationID of the first item a zone's Caravan boons take in the same CurrentEffects (docs/settlement-building-boons.md
    /// "Caravan boons"), the next after the road's; a second boon takes the one after. INFERRED: no capture holds a wagon in a zone whose
    /// node gives one, and a FastArray item's ReplicationID only has to be unique in its array. The open never writes them.
    static constexpr uint32_t kNodeBoonFirstReplicationId = kRoadEffectReplicationId + 1;
    /// The two speeds of the eleven public stats that the wagon's movement reads, each as its item of the open's StatRepInt32EveryoneProxy
    /// array (field 6): the ReplicationID and the stat's record, Caravan_MoveSpeed (19, design/stat-definitions.json:18032) and
    /// Caravan_MoveSpeedWater (20, :18260). The speed boost changes them (CaravanBoostCodec), so they are named here, where the open writes
    /// them, and not written out a second time.
    struct StatItemId {
        uint32_t replication_id;
        uint64_t record;
    };
    static constexpr StatItemId kMoveSpeedStat{19, 0x5429e6bcf78f001bULL}, kMoveSpeedWaterStat{20, 0x5429e6f44b9305ddULL};
    /// Health, the stat a hit changes: ReplicationID 21 and the record every fixture decodes it to (design/stat-definitions.json), the first item of the open's field 6. A hit's delta carries this item alone
    /// (kill_hits_a.json `health_first`, 278 bits), the first of L's with Caravan_MoveSpeed behind it (kill_hits_lance.json `health_first`, 406 payload bits).
    static constexpr StatItemId kHealthStat{21, 0x631f5cd65678ULL};
    /// Mana, the stat the speed boost costs: ReplicationID 22 and the record of design/stat-definitions.json (0x634d48455678), the third item of the open's field 6. The boost's
    /// charge changes it (CaravanService::start_boost, docs/caravans.md M7.7d), as a delta on the view's stats key.
    static constexpr StatItemId kManaStat{22, 0x634d48455678ULL};
    /// The wagon's six abilities, in retail's order (caravans-actor.md 2.4 row 7; design/ability-definitions.json):
    /// the AbilityComponent's ReplicatedRecordsToLoad in the open, its KnownAbilities and the driver's vehicle bar at the
    /// first ride (caravans-driving.md section 2).
    static constexpr std::array<uint64_t, 6> kAbilities = {
        0x5429e514463f0001ULL,  // Caravan_ConvertToRaft
        0x5429e5a5239f0000ULL,  // Caravan_ConvertToGround
        0x5429e7040ec20001ULL,  // Caravan_Unstuck
        0x5429e5a8525b02c1ULL,  // Caravan_CollectCargo
        0x5429e82c883e0000ULL,  // Vehicle_TurnIn
        0x5429e50b29e10500ULL,  // Caravan_SpeedBoost
    };
    /// Their names, in the same order (design/ability-definitions.json): what the log calls a bar slot or a trigger.
    static constexpr std::array<const char*, 6> kAbilityNames = {
        "Caravan_ConvertToRaft", "Caravan_ConvertToGround", "Caravan_Unstuck", "Caravan_CollectCargo", "Vehicle_TurnIn", "Caravan_SpeedBoost",
    };
    /// The slot of the speed boost in `kAbilities`, the last of the six.
    static constexpr size_t kSpeedBoostSlot = 5;

    /// PID_Caravan_OpenInventory_Interaction (0x5429e89627790001, design generator:237): the player
    /// interact definition of the crate store's input, InteractionInputData[0].PlayerInteractDefinition.Guid in the open and again
    /// when a conversion is over (docs/caravans-actor.md 2.4 row 9 and section 5).
    static constexpr uint64_t kOpenInventoryInteraction = 0x5429e89627790001ULL;

    /// EInteractionPointPermissionStates (client type layout), four bits on the wire: 0 Busy, 1 Public, 2 Individual. MountLinkCodec names two of them
    /// (kPublicInteraction, kIndividualInteractionOnly); this is the third, which the wagon's interactable is written in by the open, the conversion, the ride and the turn-in.
    static constexpr uint32_t kBusyInteraction = 0;

    /// The bound a position is held to before it is written, in cm on every axis (100 km): the one `valid_character_position` (net/character/character_position.h) holds every position the
    /// server keeps to, which the wire is not asked to say beyond (test_caravan_wire_shared holds the two together).
    static constexpr double kWorldBoundCm = 10000000.0;

    /// A StateGuids array of one FGuid, written into a property stream: [u16 1], its four words as leaves 1..4 of element 0, the array's terminator (the IC's own shape, which
    /// MountLinkCodec and SaddleBagCodec write with private copies of their own).
    static void write_one_guid(BunchWriter& out, const CaravanGuid& guid);

    /// A NetGUID as the mount codecs' object reference, the form every block of the wagon's wire names an actor or a component by.
    static MountLinkCodec::Reference reference_of(const FIntrepidNetworkGUID& guid);
    static FIntrepidNetworkGUID component_at(const FIntrepidNetworkGUID& actor, uint64_t offset);
    /// A stably named component's block, its GUID (`component`, from `component_at`) whole around `body`: the header every sub-object block of the wagon has. The open's blocks and the death codec's are
    /// framed by this one.
    static BunchWriter stable_block(const FIntrepidNetworkGUID& component, const BunchWriter& body, bool rep_layout);
    static FIntrepidNetworkGUID char_move_comp(const FIntrepidNetworkGUID& actor);
    static FIntrepidNetworkGUID trailer_mesh(const FIntrepidNetworkGUID& actor);
    static FIntrepidNetworkGUID trailer_target_collision(const FIntrepidNetworkGUID& actor);
    /// The actor's `CharacterMesh0`: the horse in wagon mode and the raft's hull in water mode (docs/caravans-driving.md section 3).
    static FIntrepidNetworkGUID character_mesh(const FIntrepidNetworkGUID& actor);

    // ---- a Blueprint class's export ---------------------------------------------

    /// The package of a Blueprint class, exported by its path: flags 5 (a path and a checksum), the checksum 0 where `checksums` is set. The wagon's class and the rider's
    /// animation class are exported under packages like this, and so is the deployable's (CaravanDeployCodec): one builder, not one per class.
    static ExportEntry blueprint_package(uint64_t object_id, const char* path, bool checksums);
    /// A Blueprint class's default object by name under its `package`: flags 5, the class's own network checksum where `checksums` is set (and none, flags 1, where it is
    /// not: the client takes an export that carries none, as the mount emitter's never carry one).
    static ExportEntry blueprint_class(uint64_t object_id, const char* name, uint32_t checksum, ExportEntry package, bool checksums);

    // ---- the export section ---------------------------------------------------

    /// The entries of the open in retail's order: the class (unless known), the
    /// seven components from CharMoveComp to StatsComponent, the rider's
    /// animation class (unless known), the IC, the quest consumer, TrailerMesh,
    /// TrailerTargetCollision and CaravanVehicleComponent's class (unless
    /// known). Retail cuts its export bytes into two bunches when they pass
    /// ~7561 bits (the last entry travels alone in the second, pkt116); this
    /// is one section, which NpcEmitter::open_pieces sends whole while it fits
    /// a fragment.
    static std::vector<ExportEntry> exports(const CaravanOpenParams& wagon, const CaravanOpenExports& known);

    // ---- SerializeNewActor ----------------------------------------------------

    /// The actor, its archetype, the persistent level and the location in
    /// tenths of a centimetre; no rotation, scale or velocity (2.3) -- unless the
    /// wagon has been turned (`CaravanOpenParams::yaw_deg`), when its yaw is the
    /// rotation.
    static BunchWriter serialize_new_actor(const CaravanOpenParams& wagon);

    // ---- the stats component's fields -------------------------------------------

    /// One custom-delta field of the StatsComponent as a wagon's blocks carry it: [SerializeInt field][SIP length]
    /// [the flag bit, 1][the delta]. The open's three (6, 10, 11) and the driver's two (3, 5) are written alike
    /// (caravan_open_codec.h, "The stats component").
    static void append_stats_field(BunchWriter& fields, uint32_t field, const BunchWriter& delta);

    // ---- the content blocks, each with its own header ---------------------------

    /// The channel's own actor as a rep-layout block, around `properties` (a stream that ends with its zero handle):
    /// [1 rep layout][1 the actor][SIP bits][properties]. Every block of the wagon that sets a handle of the actor itself is
    /// framed so -- the open's, the ride's and the conversion's.
    static BunchWriter actor_state(const BunchWriter& properties);

    static BunchWriter actor_block(const CaravanOpenParams& wagon);
    static BunchWriter char_move_comp_block(const CaravanOpenParams& wagon);
    static BunchWriter alignment_block(const CaravanOpenParams& wagon);
    /// The wagon's alignments, as `alignment_block` writes them and as the open's AlignmentComponent holds them: Instigator [the wagon's CharacterGuid] and, while the event is on (`loaded`), Event_Defender [the quest's
    /// instance]. ONE list for the block and for the question "who may hit this wagon" (CaravanDamage's pair permissions), so that the two cannot drift. Throws std::invalid_argument for a loaded wagon with no quest.
    static std::vector<Alignment> alignments(const CaravanOpenParams& wagon);
    static BunchWriter interact_info_block(const CaravanOpenParams& wagon);
    static BunchWriter character_info_block(const CaravanOpenParams& wagon);
    /// The CombatInfo's bIsDead (h5) in the sub-object block at actor + 10: the open's (`CaravanOpenParams::dead`) and the death tick's, one block (kill_death_lance_pkt321 `wagon_combat_info`, 157 bits).
    static BunchWriter combat_info(const FIntrepidNetworkGUID& actor, bool dead);
    static BunchWriter combat_info_block(const CaravanOpenParams& wagon);
    static BunchWriter ability_block(const CaravanOpenParams& wagon);
    static BunchWriter stats_block(const CaravanOpenParams& wagon);
    static BunchWriter interactable_block(const CaravanOpenParams& wagon);
    static BunchWriter quest_consumer_block(const CaravanOpenParams& wagon);
    /// The event quest's one FNarrativeQuestInstance (field 2's item) as ONE copy of it holds it, and its 18 variables (field 4's item, the same in every copy): the writers of the wagon's own
    /// consumer and of the controller copies (CaravanEventCodec::row_cache), so that the two never drift apart. The values that are the same in every capture are the codec's, retail's own.
    static QuestInstanceWire quest_instance(const CaravanQuest& quest, const CaravanQuestCopy& copy);
    /// `attack_count` is the Attack objective's Count (variable 16 of 18, key 0x27a1ef07ccb93dd5): 0 in every open, 1 in the death tick's change of the wagon's field 4 and of the attacker's (docs/caravans-kill.md
    /// section 4.2): the open's item with that one variable changed (test_caravan_death_codec, against kill_death_lance_pkt321 `wagon_quest_consumer` and kill_death_a_pkt432's).
    static QuestVariablesWire quest_variables(const CaravanQuest& quest, int32_t attack_count = 0);
    static BunchWriter trailer_target_collision_block(const CaravanOpenParams& wagon);
    static BunchWriter vehicle_component_block(const CaravanOpenParams& wagon);

    // ---- the open ---------------------------------------------------------------

    /// The export section, SerializeNewActor and the twelve blocks, appended to
    /// `out`. Returns the bits written; `exports_end_bit`, when given, gets the
    /// bit (counted from where this call began) at which the export section
    /// ends: the `split` NpcEmitter::open_pieces and open_fragments cut the
    /// payload at, exactly as NpcEmitter::build_class_payload reports it.
    /// Throws std::invalid_argument for a wagon this wire cannot say: no actor,
    /// no guid of its own or no owner's, a position outside the world, a
    /// non-finite number, a Health below zero, a name that is not ASCII, a part whose slot does not
    /// fit seven bits or whose item has no guid, a stabled type past
    /// EAoCStabledVehicleType, or a loaded wagon with no quest.
    static size_t build_payload(const CaravanOpenParams& wagon, const CaravanOpenExports& known, BunchWriter& out,
                                size_t* exports_end_bit = nullptr);
};

}  // namespace aoc::protocol::emit
