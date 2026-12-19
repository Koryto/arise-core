#pragma once
// ============================================================================
//  features/caravans/net/caravan_event.h
//
//  The caravan event as a component: who started it, who is on which side, and what is told to whom when that changes (docs/caravans-event-offer.md; the wire shapes are CaravanEventCodec's, held bit for bit against
//  the protocol observations by test_caravan_event_codec). The event is the quest DefaultCaravanQuest_PVPOnly on one wagon (docs/caravans-rules.md section 4): the owner is on the defending side from the launch, anybody else
//  may join it as a Defender or an Attacker, and the alignments (Event_Defender, Event_Attacker) make the two sides enemies without a line of rule code (design/character-relationships.json:189-232, the same-side pair
//  Event_Ally; RelationshipCatalog::meets matches their instances, so every member carries the ONE instance guid of the event). It holds nothing of the world: no GameServer, no sockets. The wagon and the connections are
//  opaque keys, and everything that leaves is a call on ICaravanEventSink -- the sends, the alignments and the randomness -- so that two services in two processes never share an event.
//
//  ONE EVENT PER LAUNCHED WAGON, WHETHER OR NOT IT CARRIES CARGO. That is the user's decision (2026-10-31, "Every launched wagon"), not a finding: retail is not proven either way. The quest instance stands on an EMPTY
//  wagon too (caravans-actor.md section 3: the t365 instance of an empty wagon, with another SourceActorGuid), and whether field 8 and Event_Defender need cargo is NOT answered by any source
//  (docs/caravans-event-offer.md UNVERIFIED). Nothing here reads cargo: `start` takes the wagon, its owner and the source actor and nothing else.
//
//  WHAT IT HOLDS per event: the quest's InstanceGuid -- a random guid from the sink (`random_guid`), NOT a NetGUID, so a test can fix it --, its SourceActorGuid -- the caller's: the wagon's own guid, which is what both
//  loaded captures hold (caravan_open_loaded_pkt602 and caravan_open_other_pkt117: quest.source_actor == caravan_guid, test_caravan_open_codec.cpp; docs/caravans-rpcs.md:421) --, the wagon, the owner, and the
//  members in the order they came, each with its side and the participation groups it is in. In memory only: a restart loses the event and a wagon raised again starts a new instance (docs/caravans-master.md:569
//  forbids only losing the WAGON).
//
//  START. The owner is on the Defender side at once, in the groups of the launcher's field 8 (A__SPAWN_caravan_start pkt259-260, consumer 598216): ['caravan_Owner', 'caravan_ActorAuth'] against base 0 at AK 3, ReplicationID 1,
//  and Event_Defender is the owner's alignment, instance the event's. (The wagon's own consumer holds ['caravan_ActorAuth'] in the same field; that is the wagon open's, CaravanOpenCodec::quest_consumer_block, and is
//  written from the instance and the source actor this holds -- `of_wagon` -- by the wiring.) A wagon that has an event running is not started a second time: the call answers with the guids it has and tells the sink nothing.
//  THE OWNER'S FIRST BLOCK holds fields 2 + 4 + 8 (A259, 6776 bits: the launcher's copy of the quest, its 18 variables, the groups), when `start` was given the quest (below); without it, field 8 alone.
//
//  THE QUEST AND THE HUD ROW. `start` is handed the event's quest (CaravanQuest, with the objective instances, the start time and the reward item; the instance and the source actor are the event's own and are put in
//  by `start`) and keeps it in `Info::quest`: the HUD's EventTracker row is built from the quest in fields 2 and 4 of the VIEWER'S OWN controller consumer (CaravanEventCodec, "THE HUD ROW"; docs/caravans-event-offer.md).
//  The owner is given the row at the start and at a relog (the launcher's copy), an ATTACKER at the join (L__Attacker pkt223, the Attacker's copy), and a non-owner DEFENDER none: no capture shows one, and field 7
//  stays out of every row (docs/caravans-rpcs.md, "Left out"). Each member remembers whether it holds a row (`Member::row`), because a row sent is a row to delete: at a leave and at every end (below). Without a
//  quest nobody has a row, and everything else is as it was.
//
//  JOIN. A 950 (CaravanEventCodec::read_join_requests) gives, per request, the quest instance, the source actor and the group asked for; the client asks for 'caravan_Defender' or 'caravan_Attacker' (the two AskToJoin
//  groups: the offer is the client's own, docs/caravans-event-offer.md). Refused, with a line in the log, nothing changed and nothing sent: an instance this component does not know; a source actor that is not that
//  instance's; a group that is neither of the two (or more than one in a request); the OWNER as an Attacker (caravan_Attacker's criteria hold `IsVehicleOwner()`, docs/caravans-rules.md:385, whose sense the data does not
//  say: the user's reading is Attacker 0, Owner 1, so the owner is never an Attacker -- INFERRED); a player who is in the event already, on either side (a second join). THE SERVER ADDS NO RADIUS RULE AND NO ELIGIBILITY OF
//  ITS OWN: no source answers either -- the client builds the offer without a join radius and does not read the groups' `Requirements` (docs/caravans-event-offer.md) -- so anybody whose client sends a 950 for a
//  quest it knows the instance and the source actor of (they are in the wagon's open, which the server sends to those who see the wagon) is let in. The answer is field 8 of the JOINER's controller consumer
//  (L__Defender pkt203, L__Attacker pkt213), one item with ReplicationID 1 for the 950's instance and the group asked for, against base 0 at AK 2 on a first send; then, in retail's order (L__Attacker pkt205 to pkt224),
//  the toast Event_Toast_Started (pkt223, block 0), the Attacker's row, fields 2 + 4 (pkt223, block 1), and the ALIGNMENT LAST: the alignment's arrival re-runs the client's nameplate builder (OnRep_Alignments,
//  docs/caravans-event-offer.md), which reads the viewer's field 8, so field 8 must be there before it. The owner's Defend click -- the owner joining as caravan_Defender (L__Defender pkt203, field 7 at pkt74) -- is the
//  refused second join (`AlreadyIn`): nothing changes and nothing is sent. Retail answers it with a field 8 of AK 2 against base 0 holding only caravan_Defender, which is NOT explained (the launcher's holds the
//  Owner and the ActorAuth group at AK 3), so the server does not copy it.
//
//  THE ARRAY KEY OF FIELD 8 is the consumer's, so it lives with the consumer's other keys: `ParticipationGroupsReplication` below is the type, and the sink owns one for each connection (ICaravanEventSink::groups_of) --
//  the wiring puts it in ClientState::QuestReplication beside cache_key, markers_key, variables_key and givers_key, which `reset()` on a new handshake clears with the rest. Field 8 is its own FastArray with its own
//  ArrayReplicationKey: it shares no key with fields 2, 3, 4 and 5. What the other fields DO share with it is the block and the writer: `GameServer::send_quest_fields` (commissions.inl) exports the component once
//  (`cs.quests.exported`), builds the block with QuestCodec::component_block and sends it reliably on the controller channel, and the commissions and the story quests all go through it. A second writer outside it would
//  send field 8 to a component the client has not been told of, and would number the reliables beside theirs; so `send_participation_groups` goes THROUGH that function (net/game_server/caravans.inl `send_caravan_participation_groups`) and folds the field into a block
//  of fields 2 + 4 when a row goes with it, never beside it.
//
//  LEAVE. A 951 (read_leave_requests) names instances. A player who is in the event and is not its owner leaves it: their row, if they hold one, is DELETED (fields 2 + 4, 161 bits each), the item is DELETED from their
//  field 8 (a deletion delta, one AK on) and their alignment is taken off, in that order. INFERRED, the reply is in no capture: L__Ignore's 951 and A__ABANDON's are followed by nothing but field 7 updates
//  (docs/caravans-rpcs.md 3.10), so what the client is sent is this server's reading of the FastArray rules, and the joiner's row delete is the kill's delete (`player_quest_consumer_delete`) applied to a leave. Nothing
//  happens, quietly, for an instance that is not known and for a player who is not in it. (L__Ignore's 951 names the quest d49772e7 -- the field 7 of L pkt65 names it with the actor fbe7b0d8, the wagon owner's own --,
//  so it names the wagon owner's own quest, not an offer the player never joined.) The OWNER cannot leave: their group is caravan_ActorAuth, `PermanentParticipant` (caravans-rules.md:388), and the capture of an owner's
//  951 (A__ABANDON) shows no answer either -- INFERRED.
//
//  END. `end` takes the wagon and how it ended: Completed (the turn-in: "Defenders successfully protected the caravan") or Failed (a reset, the wagon taken down: "Defenders failed to protect the caravan", the
//  texts of the quest, caravans-rules.md section 4). The event ends ONCE, whoever asks first: every member is told, in the order of retail's kill (L pkt391-395, A pkt463-470) -- the TOAST (Event_Toast_Completed or
//  Event_Toast_Failed), the row's DELETE (fields 2 + 4, 362 bits, the members that hold one), the alignment off -- the event is forgotten, and a second `end` for that wagon (or the instance) is quiet.
//  NO FIELD 8 IS SENT AT AN END: the retail turn-in's quest-completed block is fields 2 + 4 + 7
//  (docs/caravans-turn-in.md, `quest_completed` pkt84), with the alignment update in the same packet, and no field 8; the items stay in the clients' arrays, which nothing reads once the instance is gone. What retail
//  shows is the ATTACKER's end (the kill) and the launcher's (the turn-in and the reset); the owner at a KILL and a non-owner Defender's end are in no capture. Corruption (none inside the event; the rules are features/pvp's)
//  is not here.
//
//  THE OWNER'S DROP AND RELOG. An owner who logs out does not save the wagon from an attack (docs/caravans-master.md:568-569: "an owner could log out to save a vehicle from an attack"; the wagon stays in the world across a
//  disconnect, a relog and a restart), so the owner's disconnect does NOT end the event. `disconnected` keeps it, with its Attackers, its Defenders and their alignments, and only clears the owner's CONNECTION from it:
//  `Info::owner` is empty and the owner is no member while they are away. Nothing is sent at that drop -- the connection is leaving -- and nothing is sent to its key afterwards: a connection key can be reused by
//  another client, so the stale key is kept nowhere, and an `end` while the owner is away addresses the members that are here and nobody for the owner. `rebind_owner` seats the connection that plays the owner NOW:
//  the owner is the first member again and is told what a started event tells its owner (field 8, then Event_Defender). The component knows connections, not characters: the caller finds the connection by the wagon's
//  owner CHARACTER (CaravanService::start_event, through `owner_connection`) -- a relog under another port, and a re-handshake under the same one, which is a drop first (handshake_service.h calls
//  on_connection_restarting, GameServer::forget_connection_locked, before init_sequences resets the connection's quest keys), are the same road. A wagon the database restored has no event until its owner is in
//  (the event is in memory only, see WHAT IT HOLDS): the same hook starts it then.
// ============================================================================
#include "features/caravans/wire/caravan_event_codec.h"
#include "features/caravans/wire/caravan_open_codec.h"
#include "protocol/emit/alignment_codec.h"
#include "protocol/emit/quest_codec.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// Which side of the event a member is on: caravan_Attacker -> Event_Attacker; caravan_Defender, caravan_Owner and caravan_ActorAuth -> Event_Defender (caravans-rules.md section 4).
enum class EventSide : uint8_t { Attacker, Defender };

/// How an event ended: the turn-in completes it, a reset or the wagon taken down fails it. (The owner's disconnect ends nothing: see THE OWNER'S DROP AND RELOG.)
enum class EventOutcome : uint8_t { Completed, Failed };

/// The toast a member is told, a Callout of the title "Caravan!" and NCS/Event_Toast_<what> (CaravanEventCodec::kToastStartedKey and the two after it): at the join, and at an end by the turn-in or by a reset or a kill.
enum class EventToast : uint8_t { Started, Completed, Failed };

/// One member's HUD row, as the sink is asked to write it: the quest it is made of (`Info::quest`, the event's own) and which controller copy of it the member holds (CaravanEventCodec, "THE HUD ROW"). The sink knows
/// the viewer's character and its keys: the participant is the connection's character, the array keys and the ReplicationID are the connection's own (ClientState::QuestReplication).
struct EventRow {
    const aoc::protocol::emit::CaravanQuest* quest = nullptr;
    aoc::protocol::emit::EventRowCopy copy = aoc::protocol::emit::EventRowCopy::Attacker;
};

/// What one consumer's field 8 (QuestInstanceGuidToParticipationGroups) holds, and the delta that comes next -- the array key of ONE controller consumer, as WalletReplication is the wallet's. Retail's chain, from the
/// captures:
///   * a first send is against base 0 under ArrayReplicationKey 1 + the groups of the item (2 for one group: L__Defender pkt203 and L__Attacker pkt213; 3 for two: the launcher's A__SPAWN_caravan_start pkt259) -- the
///     item added, then each group (INFERRED from those two: no capture shows a third);
///   * every send after is one key on, against the key before, and a new item takes the next ReplicationID (1 for the first).
/// Pure: the caller asks `set` or `remove`, sends the array, and marks it with `sent` once it went (a send that did not leaves the keys as they were). `reset` for a new handshake: the client has no array then.
class ParticipationGroupsReplication {
public:
    using Array = aoc::protocol::emit::QuestFastArray<aoc::protocol::emit::QuestParticipationGroups>;

    /// The delta that gives the client `instance` in `groups`: the item new under the next ReplicationID, or the one it holds with its groups replaced.
    Array set(const aoc::protocol::emit::QuestGuid& instance, const std::vector<std::string>& groups) const;
    /// The delta that takes `instance` away; nothing when the client holds no item for it.
    std::optional<Array> remove(const aoc::protocol::emit::QuestGuid& instance) const;
    /// `array` reached the client: it holds those items under that key now.
    void sent(const Array& array);
    /// Whether the client holds an item for `instance`.
    bool holds(const aoc::protocol::emit::QuestGuid& instance) const { return ids_.contains(instance); }
    /// The ArrayReplicationKey the client holds; 0 before the first send.
    uint32_t key() const { return key_; }
    /// A new handshake: the client's consumer is new and holds nothing.
    void reset() { *this = ParticipationGroupsReplication{}; }

private:
    uint32_t key_ = 0;
    uint32_t next_id_ = 1;
    std::map<aoc::protocol::emit::QuestGuid, uint32_t> ids_;   // the instance of an item the client holds -> its ReplicationID
};

class ICaravanEventSink {
public:
    virtual ~ICaravanEventSink() = default;

    /// A fresh random guid (the quest's InstanceGuid): NOT a NetGUID. A source that hands back a zero guid or one already taken is asked again, `CaravanEvent::kGuidAttempts` times.
    virtual aoc::protocol::emit::QuestGuid random_guid() = 0;

    /// The key of field 8 of `client_key`'s controller consumer, kept with the connection's other quest keys (ClientState::QuestReplication); null for a connection that is not there (nothing is sent to it).
    virtual ParticipationGroupsReplication* groups_of(const std::string& client_key) = 0;
    /// `array` as field 8 of `client_key`'s controller consumer (CaravanEventCodec::participation_groups), a stably named component block on the controller channel. It is to go through the quest component's one
    /// writer, `GameServer::send_quest_fields`, so that the component is exported first and the reliables stay in its order; see the header. False when it could not be sent: the keys are then not advanced.
    /// A non-null `row` is written in the SAME block, fields 2 and 4 before field 8 (the launcher's first block, A__SPAWN_caravan_start pkt259: 2 + 4 + 8); true then means the row went too.
    virtual bool send_participation_groups(const std::string& client_key, const ParticipationGroupsReplication::Array& array, const EventRow* row) = 0;
    /// `row` as fields 2 and 4 of `client_key`'s controller consumer (CaravanEventCodec::row_cache and row_variables) in one block, after the keys of the connection's quest fields. False when it could not be sent.
    virtual bool send_event_row(const std::string& client_key, const EventRow& row) = 0;
    /// The row of the event `instance` taken off `client_key`'s consumer: fields 2 and 4 delete the item (161 bits each). False when it could not be sent or the connection holds no such row.
    virtual bool remove_event_row(const std::string& client_key, const aoc::protocol::emit::QuestGuid& instance) = 0;
    /// The toast of the event to `client_key` (a Callout, the quest toast's shape). Called for a connection whether or not it is still there.
    virtual void event_toast(const std::string& client_key, EventToast toast) = 0;

    /// The alignments layer: `alignment` -- Event_Attacker or Event_Defender, the instance of the event -- is on the character of `client_key` from now (the character's `pawn_alignments`) / is not any more.
    /// The alignment goes on the player, never on the wagon. Called for a connection whether or not it is still there.
    virtual void alignment_added(const std::string& client_key, const aoc::protocol::emit::Alignment& alignment) = 0;
    virtual void alignment_removed(const std::string& client_key, const aoc::protocol::emit::Alignment& alignment) = 0;
};

class CaravanEvent {
public:
    /// Event_Attacker and Event_Defender, the alignments' guids (design/character-relationships.json:189 and :218; CaravanOpenCodec writes the Defender one on the wagon and names it, the Attacker one is the players'
    /// only). Both values are the design file's (test_caravan_event holds them against it).
    static constexpr uint64_t kEventAttackerAlignment = 0x5429e458e5be0001ULL;
    static constexpr uint64_t kEventDefenderAlignment = aoc::protocol::emit::CaravanOpenCodec::kEventDefenderAlignment;

    /// How many times `random_guid` is asked for a guid that is not zero and not taken. A SERVER CHOICE: no capture or dump fixes it. The source hands back 128 random bits, so a second ask is already a defect of the source,
    /// and the number only bounds the loop.
    static constexpr int kGuidAttempts = 8;

    explicit CaravanEvent(ICaravanEventSink& sink) : sink_(sink) {}

    struct Member {
        std::string client_key;
        EventSide side = EventSide::Defender;
        std::vector<std::string> groups;   // the participation groups the member is in, as field 8 shows them
        bool row = false;                  // the member's connection holds the HUD row (fields 2 + 4): it was sent and not deleted since, so an end and a leave delete it
    };
    /// One event as it stands.
    struct Info {
        std::string wagon;
        std::string owner;                                   // the owner's connection; empty while the owner is away (a drop clears it, `rebind_owner` sets it)
        aoc::protocol::emit::QuestGuid instance{};           // the quest's InstanceGuid, the alignments' instance
        aoc::protocol::emit::QuestGuid source_actor{};       // the quest's SourceActorGuid
        std::vector<Member> members;                         // in the order they came; the owner first, and not at all while they are away
        std::optional<aoc::protocol::emit::CaravanQuest> quest;   // the quest the members' rows are made of, with this event's instance and source actor; none when `start` was not given one (no rows then)
    };

    /// The alignment a member of `side` carries in the event of `instance`.
    static aoc::protocol::emit::Alignment alignment_of(EventSide side, const aoc::protocol::emit::QuestGuid& instance);
    /// The participation groups of a member: the owner's are caravan_Owner and caravan_ActorAuth, the others' the one they asked for.
    static std::vector<std::string> groups_for(EventSide side, bool owner);

    // ---- start ------------------------------------------------------------------

    struct Started {
        aoc::protocol::emit::QuestGuid instance{};
        aoc::protocol::emit::QuestGuid source_actor{};
        bool created = false;   // false: the wagon's event was running already and nothing was done
    };
    /// The wagon `wagon` was launched by the connection `owner_key`: its event, with the owner on the Defender side. `source_actor` is the quest's SourceActorGuid, the wagon's own guid (see the header). Nothing
    /// for an empty wagon or key, a zero source actor, and when the sink gives no instance guid that is usable. `quest`, when given, is the event's quest minus the instance and the source actor, which are put in: the
    /// members' rows are made of it, and the owner's goes with its field 8 (THE QUEST AND THE HUD ROW). Null: no member has a row.
    std::optional<Started> start(const std::string& wagon, const std::string& owner_key, const aoc::protocol::emit::QuestGuid& source_actor, const aoc::protocol::emit::CaravanQuest* quest = nullptr);

    // ---- join -------------------------------------------------------------------

    enum class JoinOutcome : uint8_t { Joined, UnknownInstance, WrongSource, NotAGroup, OwnerAsAttacker, AlreadyIn };
    struct JoinResult {
        JoinOutcome outcome = JoinOutcome::UnknownInstance;
        EventSide side = EventSide::Defender;     // the side joined (Joined) or asked for (OwnerAsAttacker, AlreadyIn)
        std::string wagon;                        // the event's wagon; empty for UnknownInstance
        bool joined() const { return outcome == JoinOutcome::Joined; }
    };
    /// One request of a 950 by the connection `client_key`: the checks of the header, in this order -- instance, source actor, group, the owner as an Attacker, a second join. Joined: the member is in, the answer
    /// (field 8) went to the sink, then the toast, then an Attacker's row, then the alignment (retail's order, the header's JOIN).
    JoinResult join(const std::string& client_key, const aoc::protocol::emit::QuestJoinRequest& request);
    static const char* text(JoinOutcome outcome);

    // ---- leave ------------------------------------------------------------------

    enum class LeaveOutcome : uint8_t { Left, UnknownInstance, NotIn, Owner };
    /// One instance of a 951 by `client_key`. Left: their row is deleted, the item is deleted from their field 8 (INFERRED: see the header), then the alignment is taken off. The other three change nothing and send nothing.
    LeaveOutcome leave(const std::string& client_key, const aoc::protocol::emit::QuestGuid& instance);
    static const char* text(LeaveOutcome outcome);

    // ---- end --------------------------------------------------------------------

    struct Ended {
        std::string wagon;
        aoc::protocol::emit::QuestGuid instance{};
        aoc::protocol::emit::QuestGuid source_actor{};
        EventOutcome outcome = EventOutcome::Failed;
        std::vector<Member> members;   // who was in it when it ended, the owner first when they were here
    };
    /// The wagon's event ends: every member is told in the order they came -- the toast, the row's delete, the alignment off --, the event is forgotten. Nothing, and nothing told, for a wagon with no event: an event ends once.
    std::optional<Ended> end(const std::string& wagon, EventOutcome outcome);
    /// The connection `client_key` is gone. An event it OWNS goes on, as does every other member's place in it: only the owner's connection is cleared from it (`Info::owner` empty, the owner's member removed) and nothing
    /// is told, to that key or any other. An event it merely joined loses the member, whose alignment is taken off (the sink is asked as before: the server has emptied the leaving connection's own list first, so
    /// nothing is sent to it). A second call for the same key, and a key in no event, change nothing.
    void disconnected(const std::string& client_key);
    /// The owner is back: the event of `wagon` has no owner connection (a drop cleared it) and `owner_key` is the connection that plays the owner now. It is the owner again -- first among the members, in
    /// caravan_Owner and caravan_ActorAuth -- and is told as a started event tells its owner: field 8 against the connection's own keys (a first send when the connection is new or re-handshaken), merged with the
    /// launcher's row when the event has its quest, then Event_Defender.
    /// True when it did. Nothing, and false, for a wagon with no event, an event whose owner is here, an empty key, and a key that is a member of the event already (a connection that is not the owner).
    bool rebind_owner(const std::string& wagon, const std::string& owner_key);

    // ---- what it holds -----------------------------------------------------------

    std::optional<Info> of_wagon(const std::string& wagon) const;
    /// The side `client_key` is on in the event of `instance`; nothing when it is not in it.
    std::optional<EventSide> side_of(const aoc::protocol::emit::QuestGuid& instance, const std::string& client_key) const;
    size_t count() const { return events_.size(); }

private:
    Info* find_wagon(const std::string& wagon);
    Info* find_instance(const aoc::protocol::emit::QuestGuid& instance);
    const Info* find_wagon(const std::string& wagon) const;
    const Info* find_instance(const aoc::protocol::emit::QuestGuid& instance) const;
    /// The sink is asked for a guid until it gives one that is not zero, not taken by an event (instance or source) and not `other`.
    std::optional<aoc::protocol::emit::QuestGuid> fresh_guid(const aoc::protocol::emit::QuestGuid* other);
    /// Field 8 of `client_key` gets `groups` for `instance`; a null `groups` deletes the item. A non-null `row` goes in the same block (the owner's first block). False when nothing could be sent (no connection,
    /// nothing to delete, a refused send).
    bool tell_groups(const std::string& client_key, const aoc::protocol::emit::QuestGuid& instance, const std::vector<std::string>* groups, const EventRow* row = nullptr);
    /// The row `member` of `event` is to be given, if any: the owner's is the launcher's copy, an Attacker's the Attacker's, a non-owner Defender has none; none either when the event has no quest.
    static std::optional<EventRow> row_of(const Info& event, const Member& member);
    /// The event is over: every member told (toast, row delete, alignment off), the event forgotten.
    Ended finish(size_t index, EventOutcome outcome);

    ICaravanEventSink& sink_;
    std::vector<Info> events_;
};

}  // namespace aoc::net
