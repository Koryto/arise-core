#pragma once
// The server's parties (docs/party-system.md for the rules and where each comes from, docs/party-frame.md for the frame; the group RPCs are
// protocol/wire in features/party/wire/party_rpc_codec.h).
//
// The registry: parties keyed by GroupGuid (members in join order, by character id, each in a squad; leader, master looter and the squads with
// their leaders), the character index and the pending invitations (one per invitee, expiring after GroupTimeoutInterval). A party is a group of up
// to 8 with one squad; a raid is a group of up to 40 in up to 10 squads of 8 (#527; docs/party-system.md, "Raids"). It handles the group RPCs the
// client sends -- 697 invite, 378 accept, 461 decline, 989 promote, 699 kick, 701 leave, 469 disband, 871 master looter, 893 member shouts,
// 992/406 loot allocation methods, and for raids 446/447 convert, 375 accept the conversion, 715 move, 913/465 squad leader, 903 shout privilege,
// 912 squad shouts, 993 raid loot, 959 summon -- and a connection going away. Everything the players see goes through IPartySink: callouts, ClientUpdateGroup (the party frame, net/party_frame.h, reads
// the registry back through `view_of`) and ClientUpdateGroupSettings.
//
// Target markers (#1866; docs/party-system.md, "Target markers"): 736 ServerPlaceMarker puts one of 8 markers on a character or creature. The
// group holds the markers and every online member's controller is sent them as its MarkedTargets; a player in no group gets them back alone.
//
// A party exists on the server from the first invitation (its GroupGuid goes into the 249), but the client is told of it only when the first
// invitee accepts -- in retail's capture CreateParty and the party of one come right before the join, not at the invite (docs/party-frame.md
// "The invite and promote captures", #284/#285): `announced` is that moment. A party that was never announced and has no pending invitation left is
// dropped silently.
//
// Also kept: `!party probe-invite` sends the caller's own client a ClientRequestJoinGroup (249), `!party loot` configures party loot mode (default
// Round Robin), and every group RPC the client sends is logged with its parameters.
//
// The service never touches a socket: the sends and the replies go through IPartySink, which GameServer implements (net/game_server/
// game_server.h, PartyRelay). Every call is made with the server's client_mu_ held.
#include "features/party/data/party_constants.h"
#include "features/party/wire/party_rpc_codec.h"
#include "net/party_frame.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/callout_codec.h"
#include "protocol/emit/group_update_codec.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::party {

struct PartyNotice;

class IPartySink {
public:
    /// A seated, real player (not a bot) on a connection.
    struct Player {
        std::string key, character_id, name;
    };

    virtual ~IPartySink() = default;
    /// An S>C RPC on the player controller. False when it could not go out.
    virtual bool send_controller_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// A property block for the player controller's own replication (PartyRpcCodec::marked_targets), sent reliably on the controller channel.
    /// False when it could not go out.
    virtual bool send_controller_properties(const std::string& client_key, const aoc::protocol::emit::BunchWriter& block) = 0;
    virtual void reply(const std::string& client_key, const std::string& text) = 0;
    virtual aoc::protocol::emit::GroupGuid new_guid() = 0;
    /// The player seated on a connection; nullopt for a bot, a connection with no character, or an unknown key.
    virtual std::optional<Player> player_by_key(const std::string& client_key) = 0;
    /// The online player of that name (ASCII case-insensitive, like a whisper's target); bots are skipped.
    virtual std::optional<Player> player_by_name(const std::string& name) = 0;
    /// The connection a character is online on; empty when it is not.
    virtual std::string key_of(const std::string& character_id) = 0;
    /// A line in the middle of the screen (the controller's callout queue). The caller fills the type, category and text; the sink adds the
    /// creation time and the queue key. False when it could not go out.
    virtual bool send_callout(const std::string& client_key, const aoc::protocol::emit::Callout& callout) = 0;
    /// Sends the player's ClientUpdateGroup now, through the party frame (net/party_frame.h, `PartyFrame::tick(..., force)`): the party the registry
    /// holds for its character, or the solo form when it has none.
    virtual void send_group(const std::string& client_key) = 0;
    virtual std::chrono::steady_clock::time_point now() = 0;
    /// Called when `character_id` leaves, is kicked from, or disbands out of an announced party/raid.
    virtual void member_left_party(const std::string& /*character_id*/,
                                   const std::vector<std::string>& /*other_members*/) {}
};

class PartyService {
public:
    using Clock = std::chrono::steady_clock;
    /// The inviter of a probe that names none.
    static constexpr const char* kProbeInviter = "Probe";
    /// The hex of a logged payload stops here.
    static constexpr size_t kLogHexBytes = 64;
    /// Group RPC log lines per connection; the one after that says so and the rest are dropped (the 60 of GameServer::log_unhandled_rpc).
    static constexpr int kMaxRpcLogs = 60;

    explicit PartyService(IPartySink& sink) : sink_(sink) {}

    /// `!party probe-invite [party|raid] [inviter]`, `!party info`, and `!party loot [roundrobin|ffa|master [name]]`.
    void command(const std::string& client_key, const std::vector<std::string>& words);

    /// A group RPC the client sent (PartyRpcCodec::handles): logged with its bits, hex and decoded parameters, then acted on. `end` is the end of the
    /// block in bits, `pos` where its parameters start.
    void on_rpc(const std::string& client_key, uint32_t field, const uint8_t* data, size_t end, size_t pos);

    /// Invitations past GroupTimeoutInterval are dropped and their inviters told. Once per server pass.
    void tick(Clock::time_point now);

    /// A connection going away: called BEFORE its character is unseated (GameServer::forget_connection_locked), so the character is still
    /// found by `sink.player_by_key`. The member stays in its party and shows offline (the frame reads `sink.key_of`, which no longer finds it);
    /// its pending invitations go; a leader passes the lead on to the next online member; a party with no online member left is dropped.
    void forget(const std::string& client_key);

    /// One row of a party as the frame needs it.
    struct MemberRef {
        std::string character_id, name;
        int32_t squad = 1;
    };
    /// A squad as the frame shows it: its number, its leader's character id (empty = none) and whether its members may shout.
    struct SquadRef {
        int32_t number = 1;
        std::string leader;
        bool member_shouts = true;
    };
    /// A party or raid the client knows of (announced), as the frame shows it.
    struct View {
        aoc::protocol::emit::GroupGuid guid{};
        std::string leader, master_looter;                 // character ids
        uint8_t type = aoc::protocol::emit::PartyRpcCodec::kGroupTypeParty;
        std::vector<MemberRef> members;                    // join order, offline ones included
        std::vector<SquadRef> squads;                      // ascending by number
        aoc::protocol::emit::PartyLootSettings party_settings{};
        aoc::protocol::emit::RaidSettings raid_settings{};
    };
    /// The announced party a character is a member of.
    std::optional<View> view_of(const std::string& character_id) const;
    /// The party frame's view of the announced party `character_id` is in (net/party_frame.h): the GUIDs of its group, leader, master looter and
    /// squad leader and the other members in join order. `row_of` gives a member's live row by character id, empty when it is offline.
    std::optional<aoc::net::PartyFrameGroup> frame_group(const std::string& character_id,
                                                         const std::function<std::optional<aoc::net::PartyFrameMember>(const std::string&)>& row_of) const;
    /// Whether the registry holds any party at all (the frame builds its per-pass lookups only then).
    bool has_parties() const { return !parties_.empty(); }
    /// Monotonic counter incremented whenever party/raid topology, leadership, squads, or settings change.
    uint64_t topology_revision() const noexcept { return topology_revision_; }
    bool in_party(const std::string& character_id) const { return announced_party_of(character_id) != nullptr; }
    bool in_raid(const std::string& character_id) const {
        const auto* party = announced_party_of(character_id);
        return party != nullptr && party->type == aoc::protocol::emit::PartyRpcCodec::kGroupTypeRaid;
    }
    /// Whether `a` and `b` are in the same announced party or raid (one group guid). Two map lookups and a compare, no copy of the party:
    /// asked per observer by the stealth hide (anticheat/data/stealth_hide.h).
    bool same_group(const std::string& a, const std::string& b) const {
        const auto* first = announced_party_of(a);
        const auto* second = first ? announced_party_of(b) : nullptr;
        return first && second && first->guid == second->guid;
    }
    std::optional<aoc::protocol::emit::GroupGuid> group_guid_of(const std::string& character_id) const {
        const auto* party = announced_party_of(character_id);
        return party ? std::optional<aoc::protocol::emit::GroupGuid>(party->guid) : std::nullopt;
    }
    /// The character ids of that party (itself included), for party chat.
    std::optional<std::vector<std::string>> member_ids(const std::string& character_id) const;
    /// The character ids of the squad `character_id` sits in (itself included), for squad chat; a party is one squad.
    std::optional<std::vector<std::string>> squad_member_ids(const std::string& character_id) const;
    /// Server-owned membership, leader roles and live shout settings for group
    /// chat. Client-supplied channel numbers cannot grant a leader privilege.
    bool can_chat(const std::string& character_id, uint8_t category) const;
    /// Returns the party's loot settings for `character_id`, or default settings (Round Robin) when not in an announced party.
    aoc::protocol::emit::PartyLootSettings loot_settings_of(const std::string& character_id) const;
    /// Picks the loot recipient from `payees` (eligible character ids for this kill) according to the announced party's
    /// loot allocation settings (Round Robin by default, Free-For-All, or Master Looter); returns 0 when `earner_id` has no party.
    size_t next_loot_payee(const std::string& earner_id, const std::vector<std::string>& payees);

private:
    using Guid = aoc::protocol::emit::GroupGuid;
    using Player = IPartySink::Player;
    using Decoded = aoc::protocol::emit::PartyRpcCodec::Decoded;
    using Marker = aoc::protocol::emit::PartyRpcCodec::Marker;
    /// The target markers, by MarkerIndex; an empty Marker is an unused slot.
    using Markers = std::array<Marker, kMarkerSlots>;
    struct Member {
        std::string character_id, name;
        int32_t squad = 1;   // a party is squad 1
    };
    /// A squad's leader (character id; empty after a demotion) and whether its members may shout.
    struct Squad {
        std::string leader;
        bool member_shouts = true;
    };
    /// A pending loot-rule change ballot (#1437), matching retail FAoCGroup's NoRepPendingLootAllocationMethods and
    /// NoRepLootMethodVotesPending / Approvals / Rejections sets (GObjects-Dump-WithProperties.txt:78691-78695).
    struct LootVote {
        aoc::protocol::emit::PartyLootSettings methods{};
        bool for_raid = false;
        std::string requester_id, requester_name;
        std::set<std::string> pending;
        std::set<std::string> approvals;
        std::set<std::string> rejections;
        Clock::time_point expires{};
    };
    struct Party {
        Guid guid{};
        std::vector<Member> members;
        std::string leader, master_looter;
        aoc::protocol::emit::PartyLootSettings party_settings{};
        uint8_t type = aoc::protocol::emit::PartyRpcCodec::kGroupTypeParty;
        std::map<int32_t, Squad> squads;   // the squads somebody sits in; a party is {1}
        aoc::protocol::emit::RaidSettings raid_settings{};
        size_t next_loot_turn = 0;
        bool announced = false;
        Markers markers{};
        std::optional<LootVote> loot_vote;
    };
    struct Invite {
        Guid guid{};
        std::string inviter_id, inviter_name, target_id, target_name;
        Clock::time_point expires{};
    };
    /// The last probe a connection was sent.
    struct Probe {
        aoc::protocol::emit::GroupGuid guid{};
        std::string inviter;
        uint8_t group_type = 0;
        size_t bits = 0;
        std::string hex;
        bool sent = false;
    };

    void handle(const std::string& client_key, uint32_t field, const Decoded& decoded);
    void invite(const Player& me, const std::string& target_name);
    void accept(const Player& me, const Guid& guid);
    void decline(const Player& me, const Guid& guid);
    void promote(const Player& me, const std::string& name);
    void set_master_looter(const Player& me, const std::string& name);
    void set_loot_methods(const Player& me, const aoc::protocol::emit::PartyLootSettings& methods);
    void propose_loot_methods(Party& party, const Player& me, const aoc::protocol::emit::PartyLootSettings& methods, bool for_raid);
    void vote_loot_methods(const Player& me, bool approve, const aoc::protocol::emit::PartyLootSettings& methods);
    void resolve_loot_vote(Party& party);
    void cancel_loot_vote(Party& party, const std::string& reason, bool notify_group);
    void apply_loot_methods(Party& party, const aoc::protocol::emit::PartyLootSettings& methods, bool for_raid,
                            const std::string& by_name);
    void set_member_shouts(const Player& me, bool enabled);
    void loot_command(const std::string& client_key, const std::vector<std::string>& words);
    void kick(const Player& me, const std::string& name);
    void leave(const Player& me);
    void disband_by(const Player& me);
    void convert_to_raid(Party& party);
    void convert_to_raid_by(const Player& me);
    void accept_convert_to_raid(const Player& me, const std::string& name);
    void convert_to_party(const Player& me);
    void move_raid_member(const Player& me, const std::string& name, int32_t squad);
    void set_squad_leader(const Player& me, const std::string& name);
    void demote_squad_leader(const Player& me, const std::string& name);
    void set_raid_shout_privilege(const Player& me, int32_t value);
    void set_squad_shouts(const Player& me, bool enabled);
    void set_raid_loot_methods(const Player& me, const aoc::protocol::emit::PartyLootSettings& methods);
    void summon_raid(const Player& me);
    /// 736 ServerPlaceMarker: `marker` on slot `index` of the group's markers (or `me`'s own, out of a group), then every online member is sent
    /// the whole set (or `me` alone, out of a group or when nothing changed). An empty marker clears the slot; a target marked anew loses the
    /// marker it had; an index outside 0..kMarkerSlots-1 with a target only takes that target's marker off (INFERRED, docs/party-system.md
    /// "Target markers").
    void place_marker(const Player& me, int32_t index, const Marker& marker);
    /// Applies one 736 to `markers`; false when nothing changed.
    static bool apply_marker(Markers& markers, int32_t index, const Marker& marker);
    /// The controller's MarkedTargets for `markers`: up to the last used slot, so none at all is the empty array a new controller starts with.
    void send_markers(const std::string& key, const Markers& markers);
    void send_markers_all(const Party& party);
    /// A player out of the group whose markers were `group`: its controller (`key`, empty when offline) is sent none, if it held any.
    void leave_markers(const std::string& key, const Markers& group);
    static bool any_marker(const Markers& markers);
    /// Forgets `character_id`'s own markers (out of a group); true when it had any.
    bool drop_solo_markers(const std::string& character_id);

    /// The announced raid `me` leads; else `refusal` goes to `me` and the result is null.
    Party* raid_led_by(const Player& me, const PartyNotice& refusal);
    /// The party text, or the raid text when `party` is a raid.
    static const PartyNotice& notice(const Party& party, const PartyNotice& party_text, const PartyNotice& raid_text);
    static size_t capacity(const Party& party);
    /// MinimumPartySize / MinimumRaidSize: a group with fewer members disbands.
    static size_t minimum(const Party& party);
    /// The decline / expiry text of an invitation into `guid`: the raid's while that group is a raid now, else the party's.
    const PartyNotice& invite_declined_notice(const Guid& guid) const;
    static Member* member_named(Party& party, const std::string& name);
    static size_t squad_size(const Party& party, int32_t squad);
    /// The first squad 1..MaxNumberRaidSquads with room, 0 when every one is full.
    static int32_t first_open_squad(const Party& party);
    /// A member of `party` is now in squad `squad`: a squad nobody led yet is led by that member (INFERRED).
    static void seat_in_squad(Party& party, Member& member, int32_t squad);
    /// `gone_id` left squad `number`: an empty squad is erased, a squad it led passes to the group leader if he sits in it, else to its next member.
    void hand_over_squad(Party& party, int32_t number, const std::string& gone_id);
    /// The loot methods that apply: the raid's when it overrides the party's (993), else the party's.
    static const aoc::protocol::emit::PartyLootSettings& effective_loot(const Party& party);
    const Party* announced_party_of(const std::string& character_id) const;
    Party* party_of(const std::string& character_id);
    size_t pending_for(const Guid& guid) const;
    /// The connection a member is online on, leaving out `except_key` (a connection going away).
    std::string online_key(const std::string& character_id, const std::string& except_key = {});
    bool any_online(const Party& party, const std::string& except_key);
    void tell(const std::string& key, const PartyNotice& notice, const std::string& name = {}, const std::string& name2 = {});
    void tell_plain(const std::string& key, const std::string& text);
    /// To every member of `party` that is online (and not on `except_key`).
    void tell_all(const Party& party, const PartyNotice& notice, const std::string& name = {}, const std::string& except_key = {}, const std::string& name2 = {});
    /// A plain callout to every online member.
    void tell_all_plain(const Party& party, const std::string& text);
    /// Sends every online member its ClientUpdateGroup (300).
    void push(const Party& party, const std::string& except_key = {});
    /// Sends every online member the ClientUpdateGroupSettings (301): after the 300 of a join and of a promote (#293, #305).
    void send_settings_all(const Party& party);
    void send_settings(const std::string& key, const Party& party, const Member& member);
    /// Sends every online member the ClientUpdateRaidSettings (309).
    void send_raid_settings_all(const Party& party);
    /// Drops a never-announced party that has no pending invitation left.
    void settle(const Guid& guid);
    /// Removes the party, its invitations and the index; the caller tells the members.
    void drop(const Guid& guid);
    void disband(const Guid& guid);
    /// `id` leaves the registry's party (the character index and the member list); master looter and squad leader pass to the leader.
    void remove_member(Party& party, const std::string& character_id);
    /// A party shrunk: fewer than MinimumPartySize members disband it, otherwise everyone is sent the new state.
    void after_removal(const Guid& guid);
    std::string next_leader(const Party& party, const std::string& except_id, const std::string& except_key);
    void log_rpc(const std::string& client_key, uint32_t field, const uint8_t* data, size_t end, size_t pos,
                 const std::optional<Decoded>& decoded);

    IPartySink& sink_;
    std::map<std::string, Probe> probes_;
    /// Group RPCs logged per connection, up to kMaxRpcLogs (like GameServer::log_unhandled_rpc).
    std::map<std::string, int> rpc_logs_;
    std::map<Guid, Party> parties_;
    std::map<std::string, Guid> party_of_;       // character id -> its party
    std::map<std::string, Invite> invites_;      // invitee's character id -> its one pending invitation
    std::map<std::string, Markers> solo_markers_;   // the markers of a player in no announced group, by character id
    uint64_t topology_revision_ = 0;
};

}  // namespace aoc::party
