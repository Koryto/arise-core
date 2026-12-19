#pragma once
// ============================================================================
//  features/caravans/wire/caravan_event_codec.h
//
//  The caravan event's join offer on the wire (docs/caravans-event-offer.md; docs/caravans-rpcs.md 3.10). The offer is built by the CLIENT: it walks the
//  wagon's quest consumer, takes the quest whose record has an AskToJoin group and shows one choice per group the viewer lacks. What a server sends and
//  receives of it is three things, each held against the captured bytes (design generator, cut by design generator) by
//  test_caravan_event_codec:
//
//    C>S  controller 950 ServerSubmitAcceptedQuestJoinRequests(TArray<FQuestJoinRequest> JoinRequests)   L__Defender pkt195, L__Attacker pkt205   554 parameter bits each
//    C>S  controller 951 ServerSubmitAcceptedQuestLeaveRequests(TArray<FGuid> LeaveRequests)             L__Ignore pkt177, A__ABANDON pkt169      145 parameter bits each
//    S>C  QuestConsumerComponent field 8 QuestInstanceGuidToParticipationGroups                          A__SPAWN_caravan_start pkt259-260 (the launcher's consumer 598216,
//                                                                                                         fields 2 + 4 + 8, 6776 bits), L__Defender pkt203, L__Attacker pkt213
//
//  The server reads the two C>S calls and writes field 8: the client's writers of the first two and a reader of the third are the tests' (tests/caravan_event_client_wire.h).
//
//  There is no 144 ClientDeliverQuestJoinRequests (and no 145): both land on `ret 0` in the client and no capture has either from packet 1, so that RPC is NOT
//  written here (docs/caravans-event-offer.md).
//
//  THE 950. The fields are the controller's (net/rpc/net_function_table.inc:923-924, held by the test) and the parameter is an array of FQuestJoinRequest
//  (client type layout):
//
//      int64  QuestRecordId                           0x5429e8df97340000 in both captures: DefaultCaravanQuest_PVPOnly (CaravanOpenCodec; docs/caravans-rules.md section 4)
//      FGuid  QuestInstanceGuid                       the quest's InstanceGuid in the wagon consumer's field 2
//      FGuid  SourceActorGuid                         the quest's SourceActorGuid in the same item
//      TArray<FName> QualifiedParticipationRequirements   the group asked for: ['caravan_Defender'] or ['caravan_Attacker']
//
//  on the wire, 554 bits for one request with one group:
//
//      [1 the parameter is written][u16 n]{ [u64 record][4 x u32 instance][4 x u32 source][u16 m]{ [0 not hardcoded][FString][u32 number 0] } }
//
//      1 + 16 + 64 + 128 + 128 + (16 + 1 + 32 + 17 * 8 + 32) = 554
//
//  An empty array is the parameter's default and is not written: one 0 bit (the Collect Cargo pick's rule, CaravanCollectCodec::loot_crates). A request with no
//  group writes [u16 0] for its names -- no capture has one. The instance and source of the request are echoes: L__Attacker's 950 carries the pair of the quest
//  in another player's wagon open (caravan_open_other_pkt117, consumer field 2) and L__Defender's the pair of the loaded wagon's (caravan_open_loaded_pkt602), as
//  test_caravan_event_codec reads them out of those two fixtures.
//
//  THE 951. [1][u16 n]{ [4 x u32 FGuid] }, 145 bits for one: the QuestInstanceGuid to leave. L__Ignore's 951 names d49772e7-96744f5f-a6ff7828-dce9d0e7 and A__ABANDON's
//  582a1cef-381e4ffc-a64c9c68-f99f7da1, the instance of the launcher's field-8 item below (A__SPAWN_caravan_start and A__ABANDON both carry the consumer 598216 of
//  session 11/1490767946; the test holds the two guids equal).
//
//  FIELD 8. UQuestConsumerComponent's Net properties in the class's order are 2 ReplicatedQuestCache, 3 ObjectiveMarkerCache, 4 RepQuestVariables, 5 QuestGiverInfos,
//  6 NPCCalloutAmbientInfos, 7 ActorGuidToActorAuthStats and 8 QuestInstanceGuidToParticipationGroups (client type layout; QuestCodec
//  writes 2 to 5). It is an FFMapFGuidFStringArray -- a FastArray whose item is FGuidFStringArrayMapElement {FGuid Key; FStringArray Value}, FStringArray being a
//  TArray<FName> (client type layout) -- written as QuestCodec's other arrays are: the delta
//  [1][u32 ArrayReplicationKey][i32 Base][u32 nDeleted][u32 nChanged], the deleted ids, then each changed item as [u32 ReplicationID][FGuid Key][u16 n]{ FName }.
//  The launcher's, in A259: AK 3 against base 0, one item, ReplicationID 1, the instance 582a1cef-.., the groups ['caravan_Owner', 'caravan_ActorAuth'], 691 bits. The
//  join answers are the same with one group (AK 2, 506 bits): ['caravan_Defender'] for 3d93425e-.. and ['caravan_Attacker'] for e9b019f2-.. -- the instances the 950s named.
//  The wagon's own consumer carries a field 8 of the same shape with ['caravan_ActorAuth'] (CaravanOpenCodec::quest_consumer_block writes it inline).
//
//  The field's index in `QuestCodec::fields` (SerializeInt, bound QuestCodec::kFieldMax 16) is four bits for 2, 4 and 8 under the bound 14 that the client's
//  component is read with (docs/caravans-rpcs.md:32) as well as under 16; they differ for 6 and 7 only (and 14). So this codec does not depend on that bound, and the
//  test rebuilds the whole 6776-bit block of A259 with it.
//
//  THE HUD ROW: fields 2 and 4 of the VIEWER'S OWN controller consumer. The client's EventTracker row is built from a quest in field 2 and the variables of the same instance in field 4 of the consumer on the player's
//  own controller (protocol-ref looks field 4 up by InstanceGuid and skips the quest when it finds none, docs/caravans-event-offer.md); a joiner without them loses the row only -- title, objective, timer and the HUD's
//  Leave -- and keeps the nameplate, which needs the wagon's field 2 and the viewer's field 8. Retail gives the row to the launcher (A__SPAWN_caravan_start pkt259-260, consumer 598216: field 2 AK 65 against base 64,
//  field 4 AK 66 against base 64, ReplicationID 32, merged with field 8 into one block of 6776 bits) and to an Attacker at the join (L__Attacker pkt223, consumer 802188: field 2 AK 28 against base 27 and field 4 AK 73
//  against base 71, ReplicationID 27, 3976 and 2049 bits, after the toast, in a block of 6065 payload bits); the keys are the consumer's own, so they are the CALLER'S (`EventRowKeys`), the codec holds the items.
//  What the controller copy is, against the wagon's own (CaravanOpenCodec::quest_instance writes both): the same instance, record, start time, reward and 18 variables, but ONE objective -- the launcher's the TurnIn
//  (0x5429e80b6dd90017), an Attacker's the Attack (0x5429e85572620000), each with the objective instance of the wagon's copy, where the wagon's copy has both --, the viewer's character guid as the one active and
//  all-time participant, and the same reward with the same CreationTime (pkt223's item holds 639058517329690000, the value of the wagon open's; 598216's 639057444376280000). The counts after the participant lists are 0 in the launcher's copy and 2 and 2 in the Attacker's, which one participant does not explain: COPIED from the
//  capture, meaning unknown. A non-owner DEFENDER is given no row (no capture shows one: L__Defender pkt203 is field 8 alone and no field 2 + 4 follows in the capture), and field 7 (ActorGuidToActorAuthStats) is left
//  out of every row.
//  AT AN END and at a leave the row is DELETED: each field is a delta that only deletes the item's ReplicationID, 161 bits (129 + 32) per field, 362 for 2 + 4 -- the kill's `player_quest_consumer_delete`
//  (kill_failure_lance_pkt391.json: AK 29 against 28 and AK 75 against 74, id 27; kill_failure_a_pkt463.json: AK 40 against 39 and AK 42 against 41, id 20). A JOINER'S LEAVE (951) deleting it is INFERRED.
//
//  Reading follows the 990 pick's rule (CaravanCollectCodec::read_nearby_crate): `pos` is where the parameters start in `data`, `parameter_bits` how many there are,
//  and nothing is read past either. A parameter that is not written, or no bits at all, is the empty array. Nothing when the bits do not hold what they say.
// ============================================================================
#include "features/caravans/wire/caravan_open_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/quest_codec.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

/// One FQuestJoinRequest (client type layout).
struct QuestJoinRequest {
    uint64_t quest_record = 0;       // QuestRecordId (int64 in the SDK)
    QuestGuid quest_instance{};      // QuestInstanceGuid
    QuestGuid source_actor{};        // SourceActorGuid
    std::vector<std::string> groups; // QualifiedParticipationRequirements, each an FName that is no hardcoded one and has number 0
    bool operator==(const QuestJoinRequest&) const = default;
};

/// One item of QuestInstanceGuidToParticipationGroups (FGuidFStringArrayMapElement): a quest's instance and the groups the player is in.
struct QuestParticipationGroups {
    QuestGuid quest_instance{};      // Key
    std::vector<std::string> groups; // Value.Strings
    bool operator==(const QuestParticipationGroups&) const = default;
};

/// Which controller copy of the event quest a member's HUD row is: the launcher's (A__SPAWN_caravan_start pkt259) or an Attacker's (L__Attacker pkt223).
enum class EventRowCopy : uint8_t { Launcher, Attacker };

/// The array keys a row's field is written with and the ReplicationID of its item: the viewer's consumer's own, so the caller's (ClientState::QuestReplication).
struct EventRowKeys {
    uint32_t array_key = 0;
    int32_t base_key = 0;
    uint32_t replication_id = 0;
};

class CaravanEventCodec {
public:
    /// Two separate reliable sends force the local pawn's alignment notification, rebuilding existing vehicle join choices.
    /// The second restores the complete original container and timers; see docs/caravans-event-offer.md.
    static std::array<BunchWriter, 2> offer_refresh(uint64_t alignment_component, const std::vector<Alignment>& alignments,
                                                 const std::vector<AlignmentTimer>& timers);
    /// The controller's fields (held against net/rpc/net_function_table.inc by the test).
    static constexpr uint32_t kServerSubmitAcceptedQuestJoinRequests = 950;
    static constexpr uint32_t kServerSubmitAcceptedQuestLeaveRequests = 951;

    /// QuestConsumerComponent's field 8, QuestInstanceGuidToParticipationGroups (client type layout; A259's block, the third field of 2 + 4 + 8).
    static constexpr uint32_t kParticipationGroupsField = 8;

    /// The counts after an Attacker's participant lists in pkt223's field 2 item (event_attacker_lance_pkt205.json `quest_consumer_add_223`, item 27: ActiveParticipants and AllTimeParticipants hold ONE guid and the
    /// counts read 2 and 2); the launcher's copy has 0 and 0 (event_consumers_a_pkt250_259.json `consumer_598216`). Copied, meaning unknown.
    static constexpr int32_t kAttackerParticipantCount = 2, kLauncherParticipantCount = 0;

    /// DefaultCaravanQuest_PVPOnly, the QuestRecordId of both 950s and the record of the wagon's own quest (CacheDB t365; CaravanOpenCodec::quest_instance and quest_variables write it from here).
    static constexpr uint64_t kEventQuest = 0x5429e8df97340000ULL;

    /// The participation groups the captures name: the two a join asks for (the 950s), the two a launcher is in (A259) and the one a wagon's own consumer holds.
    static constexpr const char* kDefenderGroup = "caravan_Defender";
    static constexpr const char* kAttackerGroup = "caravan_Attacker";
    static constexpr const char* kOwnerGroup = "caravan_Owner";
    static constexpr const char* kActorAuthGroup = "caravan_ActorAuth";

    /// The event's three toasts, controller field 115 (CalloutQueueReplication) with the title "Caravan!" and the string table NCS: the key of the one the join and the launch send (A pkt259, L pkt223;
    /// docs/caravans-rpcs.md:133 and :424), of the turn-in's (L pkt84, docs/caravans-rpcs.md:437) and of the kill's, the reset's and the owner's (L pkt395, A pkt470 and pkt373; docs/caravans-rpcs.md:414 and :451).
    /// Each is the shape of a quest toast (ECalloutType 15, EChatCategory 6): design generator `event_callout_115` (1662 bits), turnin_event_lance.json `event_toast` (1678) and
    /// kill_failure_lance_pkt391.json `failed_toast` (1654), whose lengths differ by exactly the keys' lengths, as test_caravan_event_wiring holds. The ToastRecordID is the commission catalog's: Started
    /// 0x5429e5f2d8620003 (`toasts().started`), the other two 0x5429e5f2d84d0002 (`toasts().completed`; the fixtures at bit 864 and bit 840).
    static constexpr const char* kToastTitle = "Caravan!";
    static constexpr const char* kToastStartedKey = "Event_Toast_Started";
    static constexpr const char* kToastCompletedKey = "Event_Toast_Completed";
    static constexpr const char* kToastFailedKey = "Event_Toast_Failed";

    // ---- the 950 ------------------------------------------------------------

    /// The requests a 950 carries; empty for a parameter that is not written. Nothing for a request whose bits are not all there, for a count the bits cannot hold
    /// and for a hardcoded or numbered FName.
    static std::optional<std::vector<QuestJoinRequest>> read_join_requests(const uint8_t* data, size_t data_len, size_t pos, uint64_t parameter_bits);

    // ---- the 951 ------------------------------------------------------------

    static std::optional<std::vector<QuestGuid>> read_leave_requests(const uint8_t* data, size_t data_len, size_t pos, uint64_t parameter_bits);

    // ---- field 8 ------------------------------------------------------------

    /// The payload of field 8 (what follows the field's index and bit count in a block of QuestCodec::fields). Throws std::invalid_argument for more groups than a u16 counts and for a group that is empty
    /// or not ASCII (an FName this wire has never carried). The client's writers of a 950 and a 951 and a reader of this payload are the tests' (tests/caravan_event_client_wire.h).
    static BunchWriter participation_groups(const QuestFastArray<QuestParticipationGroups>& array);

    // ---- the HUD row: fields 2 and 4 of the viewer's controller consumer -------------

    /// The payload of field 2 that ADDS the row's item: a FastArray delta with one changed item, `keys.replication_id`, the event quest as the controller copy `copy` holds it, with `participant` (the viewer's
    /// CharacterGuid) as the one participant. `quest` is the event's (CaravanQuest: its instance, source actor, the two objective instances, the start time and the reward item).
    static BunchWriter row_cache(const CaravanQuest& quest, EventRowCopy copy, const QuestGuid& participant, const EventRowKeys& keys);
    /// The payload of field 4 that adds the item's 18 variables under the same ReplicationID. `attack_count` is the Attack objective's Count, 0 in every row at the join and 1 in the death tick's change of the same item
    /// (CaravanOpenCodec::quest_variables; the wagon's own consumer and the attacker's, kill_death_lance_pkt321 `wagon_quest_consumer` / `player_quest_consumer`).
    static BunchWriter row_variables(const CaravanQuest& quest, const EventRowKeys& keys, int32_t attack_count = 0);
    /// The payloads of fields 2 and 4 that DELETE the item `keys.replication_id`: a delta with one deleted id and no changed item, 161 bits each.
    static BunchWriter row_cache_removed(const EventRowKeys& keys);
    static BunchWriter row_variables_removed(const EventRowKeys& keys);
};

}  // namespace aoc::protocol::emit
