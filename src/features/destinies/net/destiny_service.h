#pragma once
// The Destinies' server end (docs/destinies.md "Stage 1b" and "Stage 2"; wire/destiny_codec.h for the window's five RPCs, wire/destiny_quest_wire.h for the
// quests it replicates): the window asks for its tracks (528) and gets one entry per track with the tasks done so far (221); a track clicked asks for
// its milestones (529) and gets the previews of what each pays (222); and every click sends 901 ServerSetQuestBlacklisted, which is what shows the
// clicked track's objectives on the panel -- the track quest and its running task quests go into the connection's QuestConsumerComponent -- and takes the
// previous one's off.
//
// What counts is the server's events: `on_event` and its two item-shaped forms are called where the server carries out a kill, a gathering, a craft...,
// each with what happened and nothing about quests. The model (data/destiny_progress.h) counts them for every leaf whose rule they satisfy, completes
// tasks, adds to Destiny_Reward and marks the milestones reached; the service stores what changed, tells the panel (the task quest's variables, the
// track quest when a task completed, the finished task's instance deleted) and logs it.
//
// Payment (docs/destinies.md "Stage 3" and "Claim"): a completed task is owed its quest's reward table, once, at its completion. `pay_due` hands each owed
// one to the sink (IDestinySink::pay), which rolls the table, gives the items and the XP and stores the row that marks it paid (TaskState::paid) in the same
// transaction as the items; only when that succeeds does the marker stay set. A refused one (no room) is asked again every 20 s, the player told once. It
// runs when the character is in the world: after a counted event, and every upkeep, which pays what was owed from before.
//
// A MILESTONE is not paid when it is reached. Retail completes the milestone quest on the server and holds its item until the window's Claim button, which
// sends ServerNCSCompleteCommission (719) with the milestone quest's instance (UDestinies::HandleClaimButtonClicked, exe protocol-ref). So a reached milestone
// is told to the client as a completed quest instance -- for a blacklisted track as 215 ClientReceiveBlacklistedQuestCompletion plus its variables in field 4
// (frames 324-326 of reference trace), for a shown track in fields 2 and 4 with the track -- and waits; `on_claim` (called with the 719's
// guid) pays it through the same sink call, once (a bit of TrackState::milestones_paid, in the transaction that gives the item), and takes the quest
// instance away. The instance guid is derived from the track's (DestinyQuestWire::milestone_instance), so what is reached and not claimed survives a
// reconnect with nothing stored beyond the bits the rows already have, and the first upkeep in the world tells the client again.
//
// State: one entry per connection, read from the repository when the connection's character is first asked for (a failed read is tried again 30 s
// later, nothing is answered meanwhile) and held until the connection leaves (`forget`); a character with no rows gets six tracks at zero, all
// blacklisted -- UNVERIFIED against retail, whose first 901 of a window opening un-blacklists the first track in the list (frame 46806, 18 ms after
// the 221), so the panel is filled the moment the window shows it. What changed is written in one transaction: at once when a task completes or
// a track is shown or hidden, otherwise within 10 s (`settle`, called every upkeep, and `forget`). A connection whose quest cache was made new (a
// new handshake) is a new connection here: the un-blacklisted tracks are sent again once the world is entered.
//
// The service never touches a socket or the database itself: sends, the clock, the seated character, what is already true of it, an item's tags and the
// repository go through IDestinySink, which GameServer implements. Every call is made with client_mu_ held. The catalog (design/destinies.json) is loaded
// on the first request; missing or unreadable is one warning and an empty catalog, and every 528 is then answered with no tracks.
#include "features/destinies/data/destiny_catalog.h"
#include "features/destinies/data/destiny_progress.h"
#include "features/destinies/storage/destiny_repository.h"
#include "features/destinies/wire/destiny_codec.h"
#include "features/destinies/wire/destiny_quest_wire.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace aoc::destinies {

/// What the sink knows of an item: its GameplayTags (lowercase; its parents are matched by the model) and its rarity name for the quality it has.
struct ItemFacts {
    std::vector<std::string> tags;
    std::string rarity;
    float durability = 0;   // what the item is made with (items::created_durability), for a reward preview
};

/// One reward to give: the tables of a task quest or milestone quest, and the rows that say it was paid.
struct DestinyPayment {
    std::string what;                      // for the log: "First Steps: Reach Level 5", "First Steps: milestone 2"
    std::vector<uint64_t> tables;          // the quest's Rewards
    std::vector<DestinyTrackRow> tracks;   // the rows with the paid marker set, stored by the sink in the transaction that gives the items
    std::vector<DestinyTaskRow> tasks;
    bool tell = true;                      // the player has not been told yet why a payment waits
};

class IDestinySink {
public:
    virtual ~IDestinySink() = default;
    /// An S>C RPC on the player controller. False when it could not go out.
    virtual bool send_controller_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// One block into the connection's QuestConsumerComponent: `items` added or changed (fields 2 and 4, keyed by instance), `removed` deleted. False when it
    /// could not go out.
    virtual bool send_quest_items(const std::string& client_key, const std::vector<DestinyQuestItem>& items, const std::vector<QuestGuid>& removed) = 0;
    /// Field 4 alone: the variables of `items` added or changed, `removed` deleted -- the quests are NOT in the quest cache (a blacklisted track's completions,
    /// frames 264 and 326 of the ration capture). False when it could not go out.
    virtual bool send_quest_variables(const std::string& client_key, const std::vector<DestinyQuestItem>& items, const std::vector<QuestGuid>& removed) = 0;
    /// Whether the connection's quest cache holds the quest instance (field 2; not one whose variables alone were sent) (it does not after a new handshake, nor before the world is entered).
    virtual bool holds_quest(const std::string& client_key, const QuestGuid& instance) = 0;
    /// Whether the connection has entered the world, so the quest component may be written to.
    virtual bool in_world(const std::string& client_key) = 0;
    /// The seated character of a connection; empty for one that has none.
    virtual std::string character_id(const std::string& client_key) = 0;
    /// What is already true of the seated character, as the events that would have counted it: its level, its certification tiers, its citizenship, the
    /// quests it has completed (absolute totals). Repeated at will: the model only raises what it counts.
    virtual std::vector<DestinyEvent> standing(const std::string& client_key) = 0;
    virtual ItemFacts item_facts(uint64_t item, uint32_t quality) = 0;
    /// A line over the player's screen: the callout queue's delta for `callout` (its creation time and key are stamped by the sink). False when it could not go out.
    virtual bool send_callout(const std::string& client_key, const aoc::protocol::emit::Callout& callout) = 0;
    /// The synchronized clock's seconds.
    virtual double now_seconds() = 0;
    /// The store; null when no database is configured (the progress then lasts as long as the connection).
    virtual IDestinyRepository* repository() = 0;
    /// Where design/destinies.json lives.
    virtual std::filesystem::path design_directory() = 0;
    /// Rolls the payment's tables for the seated character, gives what they come to (every item where it belongs, the Adventuring XP) and stores
    /// payment.tracks and payment.tasks in the same transaction as the items. nullopt: paid, and stored. Otherwise the words of why not (the bags have no
    /// room, no database): then NOTHING was given and nothing stored, and the service asks again later. Only called for a connection in the world.
    virtual std::optional<std::string> pay(const std::string& client_key, const DestinyPayment& payment) = 0;
    /// What `tables` pay, as the FRewardInstance a task quest shows (items, Adventuring XP, the source tables), `seed` naming the item instances; none
    /// when the sink cannot say -- the quest then shows its source table alone.
    virtual std::optional<aoc::protocol::emit::RewardInstanceWire> quest_reward(const std::vector<uint64_t>&, const QuestGuid&) { return std::nullopt; }
};

class DestinyService {
public:
    explicit DestinyService(IDestinySink& sink) : sink_(sink) {}

    /// A client RPC of DestinyCodec::handles, its parameters from bit `pos` to bit `end`. False when it could not be answered -- unreadable, a track
    /// the catalog does not know, no seated character, progress that cannot be read -- so the caller logs it as unhandled; nothing is sent then.
    bool on_rpc(const std::string& client_key, uint32_t field, const uint8_t* data, size_t end, size_t pos);

    /// ServerNCSCompleteCommission (719) named `instance`. True when it is one of the connection's destiny milestones (reached or not, claimed or not -- the
    /// answer is this service's, nothing else should handle it), false for any other guid: a commission's, or a connection this service holds nothing of.
    bool on_claim(const std::string& client_key, const QuestGuid& instance);

    /// The server saw `event` happen to the connection's character.
    void on_event(const std::string& client_key, const DestinyEvent& event);
    /// `quantity` of `item` at `quality` came to the character by the way `mode` names (Sell, Equip, Process, Craft, Purchase).
    void on_items(const std::string& client_key, const char* mode, uint64_t item, uint32_t quantity, uint32_t quality);
    /// `quantity` of `item` gathered with the gathering profession `profession`.
    void on_gathered(const std::string& client_key, uint64_t profession, uint64_t item, uint32_t quantity, uint32_t quality);

    /// Every upkeep of a connection in the world: its un-blacklisted tracks sent once, what is true of the character (level, tiers, citizenship, party,
    /// quests completed) counted every 3 s -- those have no single place that changes them -- and what changed written when it is due.
    void settle(const std::string& client_key);
    /// A connection is leaving: what changed is written, its entry dropped.
    void forget(const std::string& client_key);

    /// 221's entries for the tracks `requested` names, in request order; a root the catalog does not know gets none.
    std::vector<DestinyTrackClientData> client_data(const CharacterDestinies& progress, const std::vector<DestinyTrackData>& requested);

    /// 222 for one track: a preview per milestone, in MilestoneRewardObjectives order, with the item its reward table pays (a fresh item GUID and
    /// creation time each) and bCompletedAlready: 0 until the milestone was claimed, then 1 (retail sent 0 on every preview of its captures,
    /// tracks at 8 of 8 among them; that the flag follows the claim is UNVERIFIED, docs/destinies.md "Stage 4"). `state`: the character's track, null
    /// when it is not known (nothing paid).
    DestinyMilestoneRewards milestone_rewards(const DestinyTrack& track, const TrackState* state = nullptr);

    /// The progress of a connection's character, as held; null when it is not loaded (nobody asked yet, or it could not be read).
    const CharacterDestinies* progress_of(const std::string& client_key) const;

    const DestinyCatalog& catalog();

    /// A FGuid as 32 lowercase hex digits (the rows' spelling), and back; nullopt for anything else.
    static std::string guid_hex(const DestinyGuid& guid);
    static std::optional<DestinyGuid> guid_from_hex(const std::string& text);

private:
    struct Entry {
        std::string character;
        CharacterDestinies progress;
        std::set<size_t> dirty_tracks;
        std::set<std::pair<size_t, size_t>> dirty_tasks;
        double flush_at = 0;        // when the dirty rows are due
        bool synced = false;        // the un-blacklisted tracks were sent to this connection
        double standing_at = 0;     // when the standing facts are next counted (settle)
        double pay_at = 0;          // a refused payment is asked again from then on
        bool refusal_told = false;  // the player was told why a payment waits; cleared by the next one paid
    };

    Entry* entry_of(const std::string& client_key);
    void adopt(Entry& entry, const StoredDestinies& stored, double now);
    void apply(const std::string& client_key, Entry& entry, const DestinyEvent& event);
    void mark(Entry& entry, const DestinyChange& change);
    bool flush(const std::string& client_key, Entry& entry);
    void show_track(const std::string& client_key, Entry& entry, size_t track);
    void hide_track(const std::string& client_key, Entry& entry, size_t track);
    void tell_panel(const std::string& client_key, Entry& entry, const DestinyChange& change);
    void pay_due(const std::string& client_key, Entry& entry);
    void claim(const std::string& client_key, Entry& entry, size_t track, size_t milestone);
    /// A blacklisted track's completions: unclaimed milestones as 215s, plus field-4 variables of completed tasks, unclaimed milestones, and the track; `tasks` and `milestones` are indexes into the track.
    void tell_blacklisted(const std::string& client_key, Entry& entry, size_t track, const std::vector<size_t>& tasks, const std::vector<size_t>& milestones);
    uint64_t created_now() const;
    DestinyTrackRow track_row(size_t track, const TrackState& state);
    DestinyTaskRow task_row(size_t track, size_t task, const TaskState& state);
    RewardFor reward_for();
    DestinyGuid new_guid() const;

    IDestinySink& sink_;
    std::optional<DestinyCatalog> catalog_;
    std::map<std::string, Entry> entries_;
    std::map<std::string, double> retry_at_;   // client key -> when a failed read may be tried again
    bool memory_only_logged_ = false;
};

}  // namespace aoc::destinies
