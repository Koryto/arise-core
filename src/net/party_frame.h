#pragma once
// The client's party frame for the server's party (`!party`, net/test_bots.h):
// on from the start (the client took it live on 2026-09-27, docs/party-frame.md);
// `!party frame off` empties it.
//
// The frame is fed by one message, `ClientUpdateGroup`
// (protocol/emit/group_update_codec.h), and needs no actor for a member: the
// name, a GUID, class, level, health and mana, alive, where and which way it
// faces all travel in the message itself (docs/party-frame.md). Retail
// resends the whole struct whenever the group state changes, and a solo form
// -- zero GUIDs, no squads -- when there is no group.
//
// This component owns what is shown to each player and when it is resent:
// at once when the members change, when health, mana, level or alive change
// at most once a second, when only positions or facings change every five
// seconds; the solo form once when the party empties or the frame is
// switched off. Next to it, as retail, every other member's stats and place
// in the player's PlayerStatsReplication, at most every two seconds: the map
// and minimap markers move on that, not on the 300 (docs/party-frame.md,
// "Where a member is"). The server supplies the members and sends
// (`IPartyFrameSink`), so the pacing is tested alone (test_party_frame).
//
// The client refuses the message when the receiving controller has no social
// component ("Social component is invalid, cannot update group clientside",
// client_routine). The server cannot see that; the live check of 2026-09-27
// found no such line and a frame drawn.
#include "protocol/emit/group_update_codec.h"

#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// One row of the frame, as the server knows it now.
struct PartyFrameMember {
    std::string name;
    protocol::emit::GroupGuid guid{};
    std::string cls;              // "Bard", "Mage", ...: one of the eight classes
    int32_t level = 1;
    double health = 0, max_health = 0;
    double mana = 0, max_mana = 0;   // 0 and 0 where there is no mana to read (a bot's body)
    bool alive = true;
    bool online = true;
    double x = 0, y = 0, z = 0;   // cm
    double heading = 0;           // degrees
};

/// One other member of a real party as the sink sees it now: `row` is its live row, empty when it is offline (no connection).
struct PartyFrameSeat {
    std::string character_id, name;
    protocol::emit::GroupGuid guid{};   // its CharacterGuid, for an offline member never seen online
    int32_t squad = 1;                  // its squad number (a party is squad 1)
    std::optional<PartyFrameMember> row;
};

/// A real party or raid (features/party): its group GUID, leader, master looter, type, the squads (number, leaders and shouts; `members` stays
/// empty, the frame fills it from the seats) and the group's other members in join order. A bot party has none of this (the frame then makes its
/// own, see `PartyFrame::party`).
struct PartyFrameGroup {
    protocol::emit::GroupGuid group{}, leader{}, master_looter{};
    uint8_t type = 0;   // EAoCGroupType: Party 0, Raid 1
    /// The receiving player's own squad: it is listed first of its squad's members (INFERRED from "receiver first", docs/party-frame.md:218).
    int32_t self_squad = 1;
    std::vector<protocol::emit::RaidSquadData> squads;   // ascending by number
    std::vector<PartyFrameSeat> others;
    protocol::emit::PartyLootSettings party_settings{};
    protocol::emit::RaidSettings raid_settings{};
};

class IPartyFrameSink {
public:
    virtual ~IPartyFrameSink() = default;
    /// The player's real party, if it is in one: its identity and its other members, offline ones included (`PartyFrameSeat::row` empty; the
    /// frame shows them with online = false, see `PartyFrame::tick`). The frame is sent even with no one else (a party of one, capture #284),
    /// whatever `!party frame` says. nullopt for everyone else: the bot party and the solo form work as before. One call per tick.
    virtual std::optional<PartyFrameGroup> group(const std::string& /*client_key*/) { return std::nullopt; }
    /// The receiving player's own row; nothing when it has no character yet.
    virtual std::optional<PartyFrameMember> self(const std::string& client_key) = 0;
    /// Everyone else in the bot party (`!party`); a real party's members come from `group()`.
    virtual std::vector<PartyFrameMember> others(const std::string& client_key) = 0;
    /// Sends `ClientUpdateGroup` to the player. False when it could not go out.
    virtual bool send(const std::string& client_key, const protocol::emit::GroupClientData& group) = 0;
    /// Sends the player's PlayerStatsReplication delta (its SocialComponent's field 4). False when it could not go out.
    virtual bool send_member_stats(const std::string& /*client_key*/, const protocol::emit::MemberStatsDelta& /*delta*/) {
        return false;
    }
    /// True when PlayerStatsReplication carries periodic HP/mana/position updates so ClientUpdateGroup (300)
    /// does not resend on stats/movement and overwrite the client's open Party Loot Settings dialog (#1525, #1563).
    virtual bool member_stats_replaces_periodic_group() const { return false; }
    /// Optional monotonic topology revision for real parties; when provided, `PartyFrame::tick`
    /// skips redundant 62.5 Hz group/string rebuilds between periodic update windows.
    virtual std::optional<uint64_t> topology_revision(const std::string& /*client_key*/) const { return std::nullopt; }
    virtual void reply(const std::string& client_key, const std::string& text) = 0;
    virtual void log(const std::string& line) = 0;
};

class PartyFrame {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto kStatsEvery = std::chrono::seconds(1);
    static constexpr auto kPlaceEvery = std::chrono::seconds(5);
    /// Retail's PlayerStatsReplication pace: one delta about every 2 s while a far member moves (docs/party-frame.md, "Where a member is").
    static constexpr auto kMemberStatsEvery = std::chrono::seconds(2);

    explicit PartyFrame(IPartyFrameSink& sink) : sink_(sink) {}

    /// `!party frame [on|off]`.
    void command(const std::string& client_key, const std::vector<std::string>& words);

    /// Resends the player's frame if something shown changed (see the header). `force` sends it whatever the pacing says (a party changed: the
    /// service pushes the new state at once), and records it as shown so the next tick does not send it again.
    void tick(const std::string& client_key, Clock::time_point now, bool force = false);
    /// A connection gone: nothing more to send it.
    void forget(const std::string& client_key) {
        shown_.erase(client_key);
        replicated_.erase(client_key);
    }
    /// Drops the cached row (what an offline member shows) of every character `keep` does not name: one that left, was kicked or whose party ended.
    void prune(const std::function<bool(const std::string&)>& keep);
    /// A former member still needs one solo update to clear its old frame.
    bool has_frame(const std::string& client_key) const {
        const auto it = shown_.find(client_key);
        return it != shown_.end() && it->second.party;
    }

    /// The message for a party: the player first, as leader, master looter
    /// and squad leader of squad 1, the others after it. With `group` (a real
    /// party or raid) its identity instead: the group's own GUID, type, leader,
    /// master looter, squads and settings, whoever the player is; `others` are
    /// then the rows of `group->others`, in the same order. The squads are
    /// listed ascending and the player comes first in its own.
    static protocol::emit::GroupClientData party(const PartyFrameMember& self,
                                                 const std::vector<PartyFrameMember>& others,
                                                 const PartyFrameGroup* group = nullptr);
    /// No group: what retail sends a solo player.
    static protocol::emit::GroupClientData solo();
    /// ECharacterClass for a class name; 0 (None) for anything else (`aoc::world::archetype_number`).
    static uint8_t class_number(const std::string& cls);

private:
    struct Shown {
        bool party = false;
        std::string members, stats, place;
        Clock::time_point stats_at{}, place_at{};
        std::optional<uint64_t> topology_rev;
        /// What the last refused send carried (its members, or the solo form), until one goes out. A refused frame is
        /// tried again on the next pass -- a client may take it then -- but said once per change: a bot, which has no
        /// connection, refused every pass of Board MR 8's round 1 and filled the log 56 lines a second (t_d28a1681).
        std::optional<std::string> refused;
    };
    /// A connection's PlayerStatsReplication: the last delta's ArrayReplicationKey, when one was last due, and per member
    /// (GUID text) its replication id and the stats it last carried. Kept for the connection, across parties: its keys
    /// and ids only climb, as retail's do in a session.
    struct Replicated {
        uint32_t key = 0;
        Clock::time_point at{};
        std::map<std::string, std::pair<uint32_t, std::string>> members;
    };
    /// The other members whose stats changed since they last went out, at most every kMemberStatsEvery. The only way a member's
    /// map marker moves while its pawn is not on this client: the 300 refreshes the stored row but tells the map nothing.
    void send_member_stats(const std::string& client_key, const std::vector<PartyFrameMember>& others, Clock::time_point now);
    /// Sends `group`, the frame of `what`, and logs it; a refusal is logged only when `what` is not what `shown`
    /// last had refused.
    bool send(const std::string& client_key, const protocol::emit::GroupClientData& group, const std::string& why,
              Shown& shown, const std::string& what);
    /// The rows of a real party's other members: an online one as it is (and remembered), an offline one as last seen with online = false, or
    /// from its name and GUID when it was never seen.
    std::vector<PartyFrameMember> rows_of(const std::vector<PartyFrameSeat>& seats);

    IPartyFrameSink& sink_;
    bool on_ = true;
    std::map<std::string, Shown> shown_;
    std::map<std::string, Replicated> replicated_;
    /// The last row seen of each real party member by character id.
    std::map<std::string, PartyFrameMember> last_rows_;
};

}  // namespace aoc::net
