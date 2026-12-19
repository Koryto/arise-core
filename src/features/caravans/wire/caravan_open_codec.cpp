// The bodies of caravan_open_codec.h; the header's own comment says what the
// open is and which parts are other codecs'.
#include "features/caravans/wire/caravan_open_codec.h"

#include "features/caravans/wire/caravan_event_codec.h"
#include "protocol/emit/ability_component_codec.h"
#include "protocol/emit/actor_movement_codec.h"
#include "protocol/emit/alignment_codec.h"
#include "protocol/emit/cargo_actor_codec.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/effect_instance_codec.h"
#include "protocol/emit/guid_hex.h"
#include "protocol/emit/interactable_component_class.h"
#include "protocol/emit/mount_link_codec.h"
#include "protocol/emit/npc_combat_codec.h"
#include "protocol/emit/npc_interactable_codec.h"
#include "protocol/emit/quest_codec.h"
#include "protocol/emit/stat_float_array_codec.h"
#include "protocol/wire/stat_int32_delta.h"

#include <cmath>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {

namespace {

// ---- the actor's handles (caravans-actor.md 2.4, 2.5) --------------------------
//
// AActor 1..18, ACharacter 23..40 and ABaseVehicle 71..79 as `other_player_layout.
// layout("ABaseTrailerVehicle")` numbers them from the SDK and the client
// executable (client type layout for ABaseVehicle, :13360-13400
// for ABaseTrailerVehicle), and as the three fixtures' actor blocks use them.
constexpr uint64_t kAuthServerIdReplicated = 1, kReplicatedMovement = 7, kRemoteRole = 8, kRole = 16,
                   kInstigator = 18, kBasedMovementBaseId = 23, kBasedMovementBase = 28,
                   kServerTimestamp = 31, kReplicatedMovementMode = 33, kVehicleOwnersGuid = 75;
// ENetRole, three raw bits (client type layout): RemoteRole ROLE_SimulatedProxy 1 and
// Role ROLE_Authority 4 (3 is this engine's ROLE_LightweightProxy), as every actor open here writes
// them (npc_emitter.cpp, cargo_actor_codec.h).
constexpr uint64_t kSimulatedProxy = 1, kAuthority = 4;
// ReplicatedBasedMovement.BaseID: 1 in all three fixtures. ReplicatedMovementMode: 1 on land (0
// under construction, 4 in water: docs/caravans-actor.md section 8, item 4 reads them as the plain
// EMovementMode, 1 MOVE_Walking; not proven from the client binary, retail's byte is copied).
constexpr uint16_t kBaseId = 1;
constexpr uint8_t kMovementMode = 1;

// UAoCCaravanMovement: bIsActive, handle 2 (caravans-actor.md 2.4 row 2; the same
// handle CrateMovement's bIsActive is, cargo_actor_codec.h).
constexpr uint64_t kIsActive = 2;

// UBoxComponent: AttachParent, handle 3 (caravans-actor.md 2.5).
constexpr uint64_t kAttachParent = 3;

// ---- the alignments (docs/caravans-actor.md 2.4 row 3) ---------------------------
//
// Instigator 0x5429e51308810000 (design/character-relationships.json). Event_Defender is the class's
// own, CaravanOpenCodec::kEventDefenderAlignment: CaravanEvent names the same one.
constexpr uint64_t kInstigatorAlignment = 0x5429e51308810000ULL;

// ---- the stats component (caravans-actor.md 2.4 row 8) ----------------------------
//
// UAoCStatsComponent's custom-delta fields: 3..6 the four StatRepInt32 arrays, 7..10
// the four float arrays, 11 CurrentEffects (stat_float_array_codec.h, effect_instance_
// codec.h). The three a wagon sends are the EveryoneProxy ones, 6 and 10, and 11.
constexpr uint32_t kStatInt32EveryoneProxy = 6, kStatFloatArrayEveryoneProxy = 10;
// The 11 items of field 6, in retail's order with their ReplicationIDs (the ids are
// what each item had when the FastArray last changed it: Health 21 and Mana 22 come
// last of their pairs, so the list is not in id order). Records are
// design/stat-definitions.json's, every value of the fixtures decodes to its name.
struct StatSlot {
    uint32_t replication_id;
    uint64_t record;
    float CaravanStats::*value;
};
constexpr StatSlot kStatSlots[] = {
    {CaravanOpenCodec::kHealthStat.replication_id, CaravanOpenCodec::kHealthStat.record, &CaravanStats::health},  // Health (21)
    {3, 0x631f5d125679ULL, &CaravanStats::max_health},                  // MaxHealth
    {CaravanOpenCodec::kManaStat.replication_id, CaravanOpenCodec::kManaStat.record, &CaravanStats::mana},  // Mana (22)
    {6, 0x634d486d5679ULL, &CaravanStats::max_mana},                    // MaxMana
    {8, 0x6357c09a5679ULL, &CaravanStats::move_speed_mult},             // MoveSpeedMult
    {10, 0x63727e7656d0ULL, &CaravanStats::physical_penetration},       // PhysicalPenetration
    {12, 0x63727e7756e2ULL, &CaravanStats::magical_penetration},        // MagicalPenetration
    {14, 0x5429e7c0562f018eULL, &CaravanStats::stealth_level},          // StealthLevel
    {CaravanOpenCodec::kMoveSpeedStat.replication_id, CaravanOpenCodec::kMoveSpeedStat.record,
     &CaravanStats::caravan_move_speed},                                // Caravan_MoveSpeed (19)
    {CaravanOpenCodec::kMoveSpeedWaterStat.replication_id, CaravanOpenCodec::kMoveSpeedWaterStat.record,
     &CaravanStats::caravan_move_speed_water},                          // Caravan_MoveSpeedWater (20)
    {18, 0x5429e594439b0079ULL, &CaravanStats::character_type},         // CharacterType
};
// Field 10's one item, ReplicationID 2, TempHealth with no shields (stat-definitions.json:
// stat_type float_array).
constexpr uint32_t kTempHealthReplicationId = 2;
constexpr uint64_t kTempHealth = 0x5429e401e1d60000ULL;
// Field 11's one item is Road_T4_Speed_Caravan (effect-records.json), an endless effect
// (FLT_MAX: EffectInstanceCodec::kEndless), EffectId 0, one stack, the wagon its own instigator
// and source; its ReplicationID is CaravanOpenCodec::kRoadEffectReplicationId.

// ---- the InteractableComponent (caravans-actor.md 2.4 row 9) ------------------------
constexpr uint64_t kCargoInput = 0, kRideInput = 2;
constexpr int64_t kCargoInputKey = 0, kRideInputKey = 2;  // the state maps' keys: the input's index
// Input 0, "Place caravan in crate": icon, PlayerInteractDefinition PID_Caravan_OpenInventory_
// Interaction and the socket the crates are put into.
constexpr const char* kCargoIconPackage = "/Game/UI/Icons/InteractPrompt/TUI_Icon_Interaction_PlaceCaravaninCrate";
constexpr const char* kCargoIconAsset = "TUI_Icon_Interaction_PlaceCaravaninCrate";
constexpr const char* kCargoSocket = "CargoInteraction";
// Input 2, Mount_Interaction (MountLinkCodec::kMountInteractionDefinition, no Name sent): the
// socket the driver sits on and the one he is set down at.
constexpr const char* kRideSocket = "MountSocket";
constexpr const char* kDetachSocket = "Detach_Location";
// FInteractionPoint's leaf for DetachmentSocketName: between AttachmentAnimation 17 and
// bDoesAttachmentRealignCamera 19 in the struct's order (client type layout-
// 15799, MountLinkCodec::kInteractionAnimation/kInteractionRealignCamera).
constexpr uint64_t kInteractionDetachSocket = 18;
// The state maps of another player's open: ArrayKey 4 against base 0, items {1: key 0}
// and {2: key 2}, each {owner: true} (the saddle bag's shape, SaddleBagCodec::kOpenArrayKey).
constexpr uint32_t kMapArrayKey = 4;

// ---- the event quest (caravans-actor.md 2.4 row 10; caravans-rules.md section 4) --------
//
// The values of DefaultCaravanQuest_PVPOnly's instance that are the same in all three
// fixtures. No file of design/ names the quest (CacheDB t365, objectives t366).
constexpr uint64_t kTurnInObjective = 0x5429e80b6dd90017ULL;   // CaravanTurnInObjective
constexpr uint64_t kAttackObjective = 0x5429e85572620000ULL;   // CaravanAttackObjective
// FNCSItemContextWrapper with no item: TypeId is the Item design type (items::kItemDesignTypeId,
// src/items/appearance_rules.h:11), the FName NAME_None.
constexpr uint64_t kItemDesignType = 0x244fc238c1d3a8b5ULL;
constexpr uint8_t kGlobalLocality = 2;  // ENarrativeLocality::Global (client type layout)
// Reward: Consumable_Salve_Health_T1 x3 (quality 1), Adventuring XP 96, Copper 150, the table
// FTUE_WelcomeToVerra (caravans-rules.md section 4: "100" and "150" in the table, 96 on the wire).
constexpr uint64_t kRewardItem = 0x5429e53baab60023ULL;
constexpr uint32_t kRewardItemQuantity = 3, kRewardItemQuality = 1;
constexpr int32_t kRewardExperience = 96, kRewardCopper = 150;
constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;           // WalletCodec::kCopper
constexpr uint64_t kCurrencyType = 0x031b614702f93f9cULL;
constexpr uint64_t kRewardTable = 0x5429e6e442aa0000ULL;      // FTUE_WelcomeToVerra
constexpr uint64_t kRewardTableType = 0x244c80ffdffaf093ULL;
// The marker's centre: header 64 (a width of 0: three raw 64-bit components) and the same
// 192 bits in all three fixtures. They read as doubles 0.0, 1.4362e161 and 7.3463e223: bytes
// of memory nobody set, copied because the client reads them (caravans-actor.md section 9,
// item 6: "copied values, meaning unknown").
constexpr uint8_t kMarkerCenterHeader = 64;
constexpr uint64_t kMarkerCenter[3] = {0ULL, 7017855509779932516ULL, 7956003970754830708ULL};
// The fields of the quest consumer: ReplicatedQuestCache 2, RepQuestVariables 4 (QuestCodec) and
// QuestInstanceGuidToParticipationGroups 8 (client type layout), which is one
// FGuid -> [FName] item, only with the event on.
constexpr uint32_t kQuestParticipationGroupsField = 8;
constexpr const char* kParticipationGroup = "caravan_ActorAuth";

// ---- the CaravanVehicleComponent (caravans-actor.md 2.4 row 12) -------------------------
//
// UCaravanVehicleComponent: PersistData.OwningPlayer 3..6, StabledVehicleType 7, CaravanBaseGuid 9,
// CaravanComponents 10 (client type layout; FCaravanInstData,
// client type layout). FCaravanComponentInstance's three leaves per element
// (client type layout): EquipSlot, ComponentItem, bIsBaseComponent.
constexpr uint64_t kOwningPlayer = 3, kStabledVehicleType = 7, kCaravanBaseGuid = 9, kCaravanComponents = 10;
constexpr uint64_t kComponentLeaves = 3;
constexpr int kEquipSlotBits = 7;            // EEquipSlot, 7 bits (character-customization-wire.md)
constexpr int kStabledVehicleTypeBits = 2;   // EAoCStabledVehicleType has 3 values
constexpr uint8_t kStabledVehicleTypeLast = 2;  // Boat; Caravan is 1 (client type layout)

// ---- helpers ------------------------------------------------------------------------------

void append(BunchWriter& out, const BunchWriter& block) { out.write_bit_range(block.data(), 0, block.bit_pos()); }

// [ArrayReplicationKey][BaseReplicationKey 0][NumDeleted 0][NumChanged 1][ReplicationID] and the
// item behind it: the delta of a FastArray that holds one item, whole against base 0.
BunchWriter one_item_delta(uint32_t array_key, uint32_t replication_id) {
    BunchWriter delta;
    delta.write_uint32(array_key);
    delta.write_int32(0);
    delta.write_uint32(0);
    delta.write_uint32(1);
    delta.write_uint32(replication_id);
    return delta;
}

void check_text(const std::string& text, const char* what) {
    for (const unsigned char c : text)
        if (c >= 0x80) throw std::invalid_argument(std::string(what) + " must be ASCII");
}

void check_finite(double value, const char* what) {
    if (!std::isfinite(value)) throw std::invalid_argument(std::string(what) + " must be finite");
}

QuestObjectiveWire objective_of(const CaravanGuid& instance, uint64_t record, double start) {
    QuestObjectiveWire out;
    out.instance = instance;
    out.record = record;
    out.start = start;
    return out;  // no participants, the zero vector as its location, not pending, not aggregated
}

ExportEntry component_entry(const FIntrepidNetworkGUID& component, const FIntrepidNetworkGUID& actor,
                            const char* name, uint32_t checksum, bool checksums) {
    return ExportEntry::subobject(component, actor, name,
                                  checksums ? std::optional<uint32_t>(checksum) : std::nullopt);
}

}  // namespace

// ---- identity ----------------------------------------------------------------------------------

void CaravanOpenCodec::write_one_guid(BunchWriter& out, const CaravanGuid& guid) {
    out.write_uint16(1);
    for (uint64_t word = 0; word < 4; ++word) {
        out.write_sip(1 + word);
        out.write_uint32(guid[word]);
    }
    out.write_sip(0);
}

MountLinkCodec::Reference CaravanOpenCodec::reference_of(const FIntrepidNetworkGUID& guid) { return {guid.ObjectId, guid.ServerId, guid.Randomizer}; }

FIntrepidNetworkGUID CaravanOpenCodec::component_at(const FIntrepidNetworkGUID& actor, uint64_t offset) {
    return {actor.ObjectId + offset, actor.ServerId, actor.Randomizer};
}

// A stably named component's block, its GUID whole: the header every one of them has.
BunchWriter CaravanOpenCodec::stable_block(const FIntrepidNetworkGUID& component, const BunchWriter& body, bool rep_layout) {
    BunchWriter out;
    append_component_block(out, body, component.ObjectId, rep_layout, component.ServerId, component.Randomizer);
    return out;
}

FIntrepidNetworkGUID CaravanOpenCodec::char_move_comp(const FIntrepidNetworkGUID& actor) {
    return {kCharMoveCompHash ^ (actor.ObjectId << 1), actor.ServerId, actor.Randomizer};
}

FIntrepidNetworkGUID CaravanOpenCodec::trailer_mesh(const FIntrepidNetworkGUID& actor) {
    return {kTrailerMeshHash ^ (actor.ObjectId << 1), actor.ServerId, actor.Randomizer};
}

FIntrepidNetworkGUID CaravanOpenCodec::trailer_target_collision(const FIntrepidNetworkGUID& actor) {
    return {kTrailerTargetCollisionHash ^ (actor.ObjectId << 1), actor.ServerId, actor.Randomizer};
}

FIntrepidNetworkGUID CaravanOpenCodec::character_mesh(const FIntrepidNetworkGUID& actor) {
    return {kCharacterMeshHash ^ (actor.ObjectId << 1), actor.ServerId, actor.Randomizer};
}

// The package of a Blueprint class, exported by its path: flags 5 with a checksum of 0 where the
// retail entries have it (the class entries' own checksums follow).
ExportEntry CaravanOpenCodec::blueprint_package(uint64_t object_id, const char* path, bool checksums) {
    ExportEntry package;
    package.guid.ObjectId = object_id;
    package.has_path = true;
    package.has_checksum = checksums;
    package.path = path;
    return package;
}

ExportEntry CaravanOpenCodec::blueprint_class(uint64_t object_id, const char* name, uint32_t checksum, ExportEntry package,
                                              bool checksums) {
    ExportEntry entry;
    entry.guid.ObjectId = object_id;
    entry.has_path = true;
    entry.has_checksum = checksums;
    entry.path = name;
    entry.checksum = checksums ? checksum : 0;
    entry.outer = std::make_unique<ExportEntry>(std::move(package));
    return entry;
}

// ---- the export section ----------------------------------------------------------------------------

std::vector<ExportEntry> CaravanOpenCodec::exports(const CaravanOpenParams& wagon, const CaravanOpenExports& known) {
    const FIntrepidNetworkGUID& actor = wagon.actor;
    const bool cs = known.checksums;
    std::vector<ExportEntry> out;
    if (!known.class_known)
        out.push_back(blueprint_class(kClassDefault, "Default__Caravan_Base_C", kClassChecksum,
                                      blueprint_package(kClassPackage, "/Game/CaravanBPs/Caravan_Base", cs), cs));
    out.push_back(component_entry(char_move_comp(actor), actor, "CharMoveComp", kCharMoveCompChecksum, cs));
    out.push_back(component_entry(component_at(actor, kAlignmentOffset), actor, "AlignmentComponent",
                                  kAlignmentChecksum, cs));
    out.push_back(component_entry(component_at(actor, kInteractInfoOffset), actor, "InteractInfo",
                                  kInteractInfoChecksum, cs));
    out.push_back(component_entry(component_at(actor, kCharacterInfoOffset), actor, "BaseCharacterInfo",
                                  kCharacterInfoChecksum, cs));
    out.push_back(component_entry(component_at(actor, kCombatInfoOffset), actor, "CombatInfo", kCombatInfoChecksum,
                                  cs));
    out.push_back(component_entry(component_at(actor, kAbilityOffset), actor, "AbilityComponent", kAbilityChecksum,
                                  cs));
    out.push_back(component_entry(component_at(actor, kStatsOffset), actor, "StatsComponent", kStatsChecksum, cs));
    if (!known.rider_animation_class_known)
        out.push_back(blueprint_class(kRiderAnimationClass, "PC_Master_MountHorse_AnimBP_C", 0,
                                      blueprint_package(kRiderAnimationPackage,
                                                        "/Game/GameBlueprints/PC_Master_MountHorse_AnimBP", cs),
                                      cs));
    out.push_back(component_entry(component_at(actor, kInteractableOffset), actor, "InteractableComponent",
                                  kInteractableChecksum, cs));
    out.push_back(component_entry(component_at(actor, kQuestConsumerOffset), actor,
                                  "ActorAuthGlobalQuestConsumerComponent", kQuestConsumerChecksum, cs));
    out.push_back(component_entry(trailer_mesh(actor), actor, "TrailerMesh", kTrailerMeshChecksum, cs));
    out.push_back(component_entry(trailer_target_collision(actor), actor, "TrailerTargetCollision",
                                  kTrailerTargetCollisionChecksum, cs));
    if (!known.vehicle_component_class_known) {
        // The class of the dynamic sub-object at actor+22: a native class under /Script/GameSystemsPlugin,
        // the package by GUID alone (flags 4), as InteractableComponentClass::export_entry() is.
        ExportEntry package;
        package.guid.ObjectId = InteractableComponentClass::kGameSystemsPluginObjectId;
        package.has_checksum = true;  // flags 4; nothing follows a GUID with no path
        ExportEntry entry = ExportEntry::asset(kVehicleComponentClass, "CaravanVehicleComponent",
                                               cs ? kVehicleComponentChecksum : 0);
        entry.outer = std::make_unique<ExportEntry>(std::move(package));
        out.push_back(std::move(entry));
    }
    return out;
}

// ---- SerializeNewActor ---------------------------------------------------------------------------------

BunchWriter CaravanOpenCodec::serialize_new_actor(const CaravanOpenParams& wagon) {
    BunchWriter out;
    if (wagon.yaw_deg == 0)
        new_actor(out, wagon.actor, kClassDefault, wagon.x_cm, wagon.y_cm, wagon.z_cm);
    else
        new_actor(out, wagon.actor, kClassDefault, wagon.x_cm, wagon.y_cm, wagon.z_cm,
                  std::array<double, 3>{0.0, wagon.yaw_deg, 0.0});
    return out;
}

// ---- the stats component's fields ----------------------------------------------------------------------

// The flag in front of each of the stats component's FastArray fields, then the delta: 1 in all
// three fixtures (the header comment says why this block is not the other stat codecs').
void CaravanOpenCodec::append_stats_field(BunchWriter& fields, uint32_t field, const BunchWriter& delta) {
    fields.write_serialize_int(field, EffectInstanceCodec::kFieldMax);
    fields.write_sip(1 + delta.bit_pos());
    fields.write_bit(1);
    append(fields, delta);
}

// ---- the blocks ---------------------------------------------------------------------------------------------

// The channel's own actor: [1 rep layout][1 the actor][SIP bits].
BunchWriter CaravanOpenCodec::actor_state(const BunchWriter& properties) {
    BunchWriter out;
    out.write_bit(1);
    out.write_bit(1);
    out.write_sip(properties.bit_pos());
    append(out, properties);
    return out;
}

BunchWriter CaravanOpenCodec::actor_block(const CaravanOpenParams& wagon) {
    BunchWriter properties;
    properties.write_bit(0);  // no checksum
    properties.write_sip(kAuthServerIdReplicated);
    properties.write_uint32(0);
    // FRepMovement: where the wagon stands, in hundredths of a centimetre, standing still, facing where it was left
    // (no rotation for a wagon that has not been turned: all four captures).
    properties.write_sip(kReplicatedMovement);
    ActorMovement movement;
    movement.x = wagon.x_cm;
    movement.y = wagon.y_cm;
    movement.z = wagon.z_cm;
    movement.yaw = wagon.yaw_deg;
    ActorMovementCodec::write(properties, movement, MovementQuantization::character());
    properties.write_sip(kRemoteRole);
    properties.write_bits(kSimulatedProxy, 3);
    properties.write_sip(kRole);
    properties.write_bits(kAuthority, 3);
    properties.write_sip(kInstigator);  // the wagon is its own instigator
    write_intrepid_guid(properties, wagon.actor);
    if (wagon.movement_base) {
        properties.write_sip(kBasedMovementBaseId);
        properties.write_uint16(kBaseId);
        properties.write_sip(kBasedMovementBase);
        write_intrepid_guid(properties, *wagon.movement_base);
    }
    if (wagon.server_time) {
        properties.write_sip(kServerTimestamp);
        properties.write_float(*wagon.server_time);
    }
    properties.write_sip(kReplicatedMovementMode);
    properties.write_uint8(kMovementMode);
    for (uint64_t word = 0; word < 4; ++word) {
        properties.write_sip(kVehicleOwnersGuid + word);
        properties.write_uint32(wagon.owner_guid[word]);
    }
    properties.write_sip(0);
    return actor_state(properties);
}

BunchWriter CaravanOpenCodec::char_move_comp_block(const CaravanOpenParams& wagon) {
    BunchWriter body;
    body.write_bit(0);
    body.write_sip(kIsActive);
    body.write_bit(1);
    body.write_sip(0);
    return stable_block(char_move_comp(wagon.actor), body, true);
}

std::vector<Alignment> CaravanOpenCodec::alignments(const CaravanOpenParams& wagon) {
    std::vector<Alignment> out;
    out.push_back(Alignment{kInstigatorAlignment, {wagon.caravan_guid}});
    if (wagon.loaded) {
        if (!wagon.quest) throw std::invalid_argument("a loaded wagon's Event_Defender names its quest");
        out.push_back(Alignment{kEventDefenderAlignment, {wagon.quest->instance}});
    }
    return out;
}

BunchWriter CaravanOpenCodec::alignment_block(const CaravanOpenParams& wagon) {
    return write_subobject_rep_layout_block(component_at(wagon.actor, kAlignmentOffset),
                                            AlignmentCodec::alignments_properties(alignments(wagon)));
}

BunchWriter CaravanOpenCodec::interact_info_block(const CaravanOpenParams& wagon) {
    return MountLinkCodec::creature_owner(reference_of(component_at(wagon.actor, kInteractInfoOffset)),
                                          wagon.owner_guid);
}

BunchWriter CaravanOpenCodec::character_info_block(const CaravanOpenParams& wagon) {
    return MountLinkCodec::creature_identity(reference_of(component_at(wagon.actor, kCharacterInfoOffset)),
                                             wagon.caravan_guid, wagon.owner_name, wagon.server_id);
}

BunchWriter CaravanOpenCodec::combat_info(const FIntrepidNetworkGUID& actor, bool dead) {
    const auto combat = component_at(actor, kCombatInfoOffset);
    return NpcCombatCodec::is_dead(combat.ObjectId, combat.ServerId, combat.Randomizer, dead);
}

BunchWriter CaravanOpenCodec::combat_info_block(const CaravanOpenParams& wagon) {
    return combat_info(wagon.actor, wagon.dead);
}

BunchWriter CaravanOpenCodec::ability_block(const CaravanOpenParams& wagon) {
    return AbilityComponentCodec::records_to_load_block_at(
        component_at(wagon.actor, kAbilityOffset), std::vector<uint64_t>(kAbilities.begin(), kAbilities.end()));
}

BunchWriter CaravanOpenCodec::stats_block(const CaravanOpenParams& wagon) {
    BunchWriter fields;

    // 6: the eleven stats a bystander reads.
    std::vector<aoc::wire::StatArrayItem> items;
    for (const auto& slot : kStatSlots) items.push_back({slot.replication_id, slot.record, wagon.stats.*slot.value});
    const auto stats = aoc::wire::stat_array_delta(kStatsArrayKey, 0, items);
    BunchWriter stat_delta;
    stat_delta.write_bit_range(stats.data(), 0, stats.size() * 8);
    CaravanOpenCodec::append_stats_field(fields, kStatInt32EveryoneProxy, stat_delta);

    // 10: TempHealth, with no shield on it.
    BunchWriter shield_delta = one_item_delta(kStatFloatArrayKey, kTempHealthReplicationId);
    StatFloatArrayEntry temp_health;
    temp_health.record_id = kTempHealth;
    StatFloatArrayCodec::write_item(shield_delta, temp_health);
    CaravanOpenCodec::append_stats_field(fields, kStatFloatArrayEveryoneProxy, shield_delta);

    // 11: capture default or explicit runtime contact. Offroad has no item and no initial effects key.
    if (wagon.road_effect_record) {
        BunchWriter effect_delta = one_item_delta(kEffectsArrayKey, kRoadEffectReplicationId);
        EffectInstance road;
        road.instance_id = 0;
        road.record_id = wagon.road_effect_record;
        road.start_time = wagon.road_effect_start;
        road.duration = EffectInstanceCodec::kEndless;
        road.tick_time = 0;
        road.stacks = 1;
        road.instigator = wagon.caravan_guid;
        road.source = wagon.caravan_guid;
        EffectInstanceCodec::write_item(effect_delta, road);
        CaravanOpenCodec::append_stats_field(fields, EffectInstanceCodec::kCurrentEffectsField, effect_delta);
    }

    return stable_block(component_at(wagon.actor, kStatsOffset), fields, false);
}

BunchWriter CaravanOpenCodec::interactable_block(const CaravanOpenParams& wagon) {
    using Mount = MountLinkCodec;
    BunchWriter body;
    body.write_bit(0);  // no checksum
    // h14 InteractionInputData: the fixed four-entry array, of which input 0 (the crate store) and input 2
    // (the ride) carry anything; 1 and 3 are empty. Leaves in ascending order within an element.
    body.write_sip(Mount::kInteractionInputData);
    body.write_uint16(Mount::kInteractionPoints);
    const uint64_t cargo = kCargoInput * Mount::kInteractionEntryStride;
    body.write_sip(cargo + NpcInteractableCodec::kDisplayIconPackage);
    body.write_fname_string(kCargoIconPackage);
    body.write_sip(cargo + NpcInteractableCodec::kDisplayIconAsset);
    body.write_fname_string(kCargoIconAsset);
    body.write_sip(cargo + Mount::kInteractionGuid);
    body.write_uint64(kOpenInventoryInteraction);
    body.write_sip(cargo + Mount::kInteractionSocket);
    body.write_fname_string(kCargoSocket);
    const uint64_t ride = kRideInput * Mount::kInteractionEntryStride;
    body.write_sip(ride + Mount::kInteractionGuid);  // Mount_Interaction, with no Name (leaf 8)
    body.write_uint64(Mount::kMountInteractionDefinition);
    body.write_sip(ride + Mount::kInteractionCanAttach);
    body.write_bit(1);
    body.write_sip(ride + Mount::kInteractionSocket);
    body.write_fname_string(kRideSocket);
    body.write_sip(ride + Mount::kInteractionAnimation);  // the rider's animation class, exported by the open
    write_intrepid_guid(body, FIntrepidNetworkGUID{kRiderAnimationClass, 0, 0});
    body.write_sip(ride + kInteractionDetachSocket);
    body.write_fname_string(kDetachSocket);
    body.write_sip(ride + Mount::kInteractionRealignCamera);
    body.write_bit(0);
    body.write_sip(0);  // end of the array's elements

    // h15 CurrentInputStates: the crate store and the ride are the owner's alone (Individual, StateGuids
    // [owner]) while what is cached for them is Public; the two other inputs are Public.
    body.write_sip(Mount::kCurrentInputStates);
    body.write_uint16(Mount::kInteractionPoints);
    for (uint64_t input = 0; input < Mount::kInteractionPoints; ++input) {
        const uint64_t element = input * Mount::kInteractionStateStride;
        body.write_sip(element + Mount::kInteractionStateCurrent);
        if (input != kCargoInput && input != kRideInput) {
            body.write_bits(Mount::kPublicInteraction, 4);
            continue;
        }
        body.write_bits(Mount::kIndividualInteractionOnly, 4);
        body.write_sip(element + Mount::kInteractionStateCurrentGuids);
        CaravanOpenCodec::write_one_guid(body, wagon.owner_guid);
        body.write_sip(element + Mount::kInteractionStateCached);
        body.write_bits(Mount::kPublicInteraction, 4);
        body.write_sip(element + Mount::kInteractionStateCachedGuids);
        CaravanOpenCodec::write_one_guid(body, wagon.owner_guid);
    }
    body.write_sip(0);  // end of the array's elements
    body.write_sip(0);  // end of the rep layout

    // Fields 9 and 10, InteractVisibleStateMap and InteractGameplayStateMap: another player's open has them, the
    // owner's does not unless the caller asks (CaravanOpenParams::state_maps).
    if (wagon.state_maps.value_or(!wagon.viewer_is_owner))
        NpcInteractableCodec::append_state_maps(body, {kCargoInputKey, kRideInputKey}, wagon.owner_guid,
                                                kMapArrayKey);
    return stable_block(component_at(wagon.actor, kInteractableOffset), body, true);
}

// The event quest's one instance as one copy of it holds it, from the values retail's captures carry the same and the CaravanQuest the wagon brings. The wagon's own copy is the three
// loaded/other/empty opens' (test_caravan_open_codec); the controller copies differ in `copy` alone (CaravanQuestCopy).
QuestInstanceWire CaravanOpenCodec::quest_instance(const CaravanQuest& quest, const CaravanQuestCopy& copy) {
    QuestInstanceWire out;
    out.instigator_item_type = kItemDesignType;
    out.source_actor = quest.source_actor;
    for (const CaravanObjective which : copy.objectives) {
        const bool attack = which == CaravanObjective::Attack;
        out.objectives.push_back(objective_of(quest.objectives[attack ? 1 : 0], attack ? kAttackObjective : kTurnInObjective, quest.start_time));
    }
    out.start = quest.start_time;
    out.active = copy.participants;
    out.all_time = copy.participants;
    out.active_count = copy.participant_count;
    out.all_time_count = copy.participant_count;
    out.locality = kGlobalLocality;
    PlainItemWireState reward;
    reward.instance.id = GuidHex::format(quest.reward_item);
    reward.instance.variant.item_id = kRewardItem;
    reward.quantity = kRewardItemQuantity;
    reward.quality = kRewardItemQuality;
    reward.creation_time = quest.reward_created;
    out.reward.items.push_back(std::move(reward));
    out.reward.experience.push_back({{CraftStateCodec::kAdventuringXpGuid, CraftStateCodec::kAdventuringXpType},
                                     kRewardExperience});
    out.reward.currency.push_back({{kCopper, kCurrencyType}, kRewardCopper});
    out.reward.source_tables.push_back({kRewardTable, kRewardTableType});
    out.marker.center.header = kMarkerCenterHeader;
    for (size_t i = 0; i < 3; ++i) out.marker.center.components[i] = kMarkerCenter[i];
    out.instance = quest.instance;
    out.record = CaravanEventCodec::kEventQuest;
    return out;
}

// The 18 variables, in retail's order: the quest's four, then each objective's seven
// (QuestCodec::variables for one objective, twice, the quest's four dropped from the second).
// Their keys are CityHash64 of their names, which the test holds to the fixtures. The same 18 in the wagon's
// copy and in the controller copies, whichever objectives those hold (pkt223 and 598216: 18 each).
QuestVariablesWire CaravanOpenCodec::quest_variables(const CaravanQuest& quest, int32_t attack_count) {
    const auto turn_in = QuestCodec::variables(CaravanEventCodec::kEventQuest, kTurnInObjective, QuestFlags{}, ObjectiveFlags{},
                                               quest.instance);
    ObjectiveFlags attacked;
    attacked.count = attack_count;
    const auto attack = QuestCodec::variables(CaravanEventCodec::kEventQuest, kAttackObjective, QuestFlags{}, attacked,
                                              quest.instance);
    QuestVariablesWire out = turn_in;
    out.vars.insert(out.vars.end(), attack.vars.begin() + 4, attack.vars.end());
    return out;
}

BunchWriter CaravanOpenCodec::quest_consumer_block(const CaravanOpenParams& wagon) {
    const auto component = component_at(wagon.actor, kQuestConsumerOffset);
    if (!wagon.quest) {
        if (wagon.loaded) throw std::invalid_argument("a loaded wagon's quest consumer holds its quest");
        const BunchWriter nothing;  // bound, nothing in it
        return stable_block(component, nothing, false);
    }

    // 2: the one FNarrativeQuestInstance.
    QuestFastArray<QuestInstanceWire> cache;
    cache.array_key = kQuestCacheKey;
    cache.changed.emplace_back(1u, quest_instance(*wagon.quest, CaravanQuestCopy{{CaravanObjective::TurnIn, CaravanObjective::Attack}, {wagon.owner_guid}, 0}));
    const BunchWriter cache_bits = QuestCodec::quest_cache(cache);
    // 4: its 18 variables.
    QuestFastArray<QuestVariablesWire> variables;
    variables.array_key = kQuestVariablesKey;
    variables.changed.emplace_back(1u, quest_variables(*wagon.quest, wagon.attack_count));
    const BunchWriter variable_bits = QuestCodec::variables_array(variables);
    std::vector<std::pair<uint32_t, const BunchWriter*>> list{{QuestCodec::kQuestCacheField, &cache_bits},
                                                              {QuestCodec::kVariablesField, &variable_bits}};
    // 8: the quest's instance guid and the participation group `caravan_ActorAuth` (AutoJoin,
    // PermanentParticipant: caravans-rules.md section 4); with the event on only.
    using Group = std::pair<QuestGuid, std::vector<QuestFName>>;
    BunchWriter group_bits;
    if (wagon.loaded) {
        QuestFastArray<Group> groups;
        groups.array_key = kQuestGroupsKey;
        groups.changed.emplace_back(1u, Group{wagon.quest->instance, {QuestFName{false, 0, kParticipationGroup, 0}}});
        group_bits = QuestCodec::fast_array(groups, [](BunchWriter& out, const Group& group) {
            QuestCodec::write_guid(out, group.first);
            out.write_uint16(static_cast<uint16_t>(group.second.size()));
            for (const auto& name : group.second) QuestCodec::write_fname(out, name);
        });
        list.emplace_back(kQuestParticipationGroupsField, &group_bits);
    }
    return stable_block(component, QuestCodec::fields(list), false);
}

BunchWriter CaravanOpenCodec::trailer_target_collision_block(const CaravanOpenParams& wagon) {
    BunchWriter body;
    body.write_bit(0);
    body.write_sip(kAttachParent);  // the TrailerMesh it rides on, which has no block of its own
    write_intrepid_guid(body, trailer_mesh(wagon.actor));
    body.write_sip(0);
    return stable_block(trailer_target_collision(wagon.actor), body, true);
}

BunchWriter CaravanOpenCodec::vehicle_component_block(const CaravanOpenParams& wagon) {
    BunchWriter body;
    body.write_bit(0);  // no checksum
    for (uint64_t word = 0; word < 4; ++word) {
        body.write_sip(kOwningPlayer + word);
        body.write_uint32(wagon.owner_guid[word]);
    }
    body.write_sip(kStabledVehicleType);
    body.write_bits(wagon.stabled_vehicle_type, kStabledVehicleTypeBits);
    body.write_sip(kCaravanBaseGuid);
    body.write_uint64(wagon.caravan_base);
    // CaravanComponents: an array whose elements are flat handles, three leaves each (as every array of
    // structs on this wire), ended by a zero handle.
    body.write_sip(kCaravanComponents);
    body.write_uint16(static_cast<uint16_t>(wagon.components.size()));
    for (size_t i = 0; i < wagon.components.size(); ++i) {
        const auto& part = wagon.components[i];
        const uint64_t leaf = kComponentLeaves * i;
        body.write_sip(leaf + 1);
        body.write_bits(static_cast<uint8_t>(part.slot), kEquipSlotBits);
        body.write_sip(leaf + 2);
        append(body, ItemInstanceCodec::encode_plain(part.item));
        body.write_sip(leaf + 3);
        body.write_bit(part.base_component);
    }
    body.write_sip(0);  // end of CaravanComponents
    body.write_sip(0);  // end of the rep layout
    BunchWriter out;
    append_dynamic_component_block(out, body, component_at(wagon.actor, kVehicleComponentOffset),
                                   FIntrepidNetworkGUID{kVehicleComponentClass, 0, 0}, true);
    return out;
}

// ---- the open ------------------------------------------------------------------------------------------------------

namespace {

// What this wire cannot say, refused before a bit is written.
void validate(const CaravanOpenParams& wagon) {
    if (!wagon.actor.ObjectId) throw std::invalid_argument("a wagon needs its actor's NetGUID");
    // The wagon's own guid is its Instigator alignment's instance and the road effect's source, the owner's is
    // whom the inputs are open to: a zero guid names nobody (AlignmentCodec writes an empty instance list as one).
    const CaravanGuid nobody{};
    if (wagon.caravan_guid == nobody) throw std::invalid_argument("a wagon needs its own CharacterGuid");
    if (wagon.owner_guid == nobody) throw std::invalid_argument("a wagon needs its owner's CharacterGuid");
    for (const double axis : {wagon.x_cm, wagon.y_cm, wagon.z_cm})
        if (!std::isfinite(axis) || std::abs(axis) > CaravanOpenCodec::kWorldBoundCm)
            throw std::invalid_argument("a wagon's position is outside the world");
    check_finite(wagon.yaw_deg, "the wagon's yaw");
    if (wagon.server_time) check_finite(*wagon.server_time, "the transform clock");
    check_finite(wagon.road_effect_start, "the road effect's start");
    for (const auto& slot : kStatSlots) check_finite(wagon.stats.*slot.value, "a stat");
    if (wagon.stats.health < 0) throw std::invalid_argument("a wagon's Health is not below zero");
    check_text(wagon.owner_name, "the owner's name");
    if (wagon.components.size() > 0xffff) throw std::invalid_argument("a wagon has at most 65535 parts");
    for (const auto& part : wagon.components)
        if (static_cast<unsigned>(part.slot) >= (1u << kEquipSlotBits))
            throw std::invalid_argument("a part's slot is seven bits");
    if (wagon.stabled_vehicle_type > kStabledVehicleTypeLast)
        throw std::invalid_argument("a stabled vehicle's type is Unknown, Caravan or Boat");
    if (wagon.loaded && !wagon.quest) throw std::invalid_argument("a loaded wagon's event names its quest");
    if (wagon.quest) check_finite(wagon.quest->start_time, "the quest's start");
}

}  // namespace

size_t CaravanOpenCodec::build_payload(const CaravanOpenParams& wagon, const CaravanOpenExports& known,
                                       BunchWriter& out, size_t* exports_end_bit) {
    validate(wagon);
    const size_t start = out.bit_pos();
    PackageMapExporter::write_export_section(out, exports(wagon, known));
    if (exports_end_bit) *exports_end_bit = out.bit_pos() - start;
    append(out, serialize_new_actor(wagon));
    append(out, actor_block(wagon));
    append(out, char_move_comp_block(wagon));
    append(out, alignment_block(wagon));
    append(out, interact_info_block(wagon));
    append(out, character_info_block(wagon));
    append(out, combat_info_block(wagon));
    append(out, ability_block(wagon));
    append(out, stats_block(wagon));
    append(out, interactable_block(wagon));
    append(out, quest_consumer_block(wagon));
    append(out, trailer_target_collision_block(wagon));
    append(out, vehicle_component_block(wagon));
    return out.bit_pos() - start;
}

}  // namespace aoc::protocol::emit
