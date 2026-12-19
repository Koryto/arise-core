#pragma once
// The guilds of the server (docs/guilds.md "Storage", "Creation"): who is in which guild (GuildRegistry), what the owner's client is told
// about it, and the rules of creating and disbanding one. Replaces `!guildprobe` (probe 1, verified live: the client accepts our hand-built
// guild block): the same block, the same alignment, now built from a stored guild.
//
// What travels, by evidence (RESEARCH 2026-10-03-guilds sections 2 and 3):
//  - the OWNER of a guild gets the guild component's whole RepLayout update: h3 GuildName, h4 GuildData, h5-h20 its own GuildMemberData
//    (and h22 GuildCooldown when it has one), and the alignments with GuildMember (0x5429e55cfd660000) whose instance is the guild's guid
//    (INV pkt557-562, bit-exact codec); a character without a guild gets the cleared state of LEAVE pkt341 only when it has a cooldown.
//  - OTHER players' pawns carry only h3 GuildName (docs/game/re/other-player-layout.md:144): RemotePlayers puts it in the open of the pawn
//    (PlayerBody::guild, the same stream as `others_state`) and, through IGuildSink::guild_changed, resends it to the views that have the
//    pawn open when the character founds, joins, leaves or is kicked from a guild, or the guild is disbanded.
//
// The service never touches a socket or a database: the character, the sends, the stores and the inventory go through IGuildSink, which
// GameServer implements (net/game_server/guild.inl). Every call is made with the server's client_mu_ held.
#include "features/guilds/data/guild_catalog.h"
#include "features/guilds/data/guild_defaults.h"
#include "features/guilds/data/guild_enums.h"
#include "features/guilds/data/guild_progression.h"
#include "features/guilds/data/guild_records.h"
#include "features/guilds/net/guild_registry.h"
#include "features/guilds/wire/guild_data_codec.h"
#include "features/guilds/wire/guild_rpc_codec.h"
#include "protocol/emit/alignment_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/callout_codec.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::guilds {

/// The character a call is for.
struct GuildCharacter {
    std::string id;  // its FGuid in 32 hex digits
    std::string name;
    Guid guid{};
    std::string class_name;
    uint8_t level = 1;
};

class IGuildSink {
public:
    virtual ~IGuildSink() = default;
    virtual std::optional<GuildCharacter> character(const std::string& client_key) = 0;
    /// The alignments the character carries without a guild (what the login sends).
    virtual std::vector<aoc::protocol::emit::Alignment> alignments(const std::string& client_key) = 0;
    /// Exports the guild component under the character's pawn so the client can resolve its blocks and send its own RPCs to it.
    virtual bool export_component(const std::string& client_key) = 0;
    /// The guild component's block, then the alignment component's, reliably on the pawn channel.
    virtual bool send_state(const std::string& client_key, const aoc::protocol::emit::GuildComponentState& state,
                            const std::vector<aoc::protocol::emit::Alignment>& alignments) = 0;
    /// The guild component's block alone (h4 and nothing else): what a progression change sends the members, which already hold the rest.
    virtual bool send_guild_data(const std::string& client_key, const aoc::protocol::emit::GuildComponentState& state) = 0;
    /// The connection of an online character, if it is online.
    virtual std::optional<std::string> client_of(const std::string& character_id) = 0;
    /// The guild's level, XP and skill points as they stand now, handed to the writer that stores them in batches (no database wait, no transaction:
    /// the registry holds the live value, a crash loses at most the writer's interval).
    virtual void queue_progress(const GuildRecord& guild) = 0;
    /// The guild's progress and its whole purchased-rank set in ONE transaction, now (a purchase is the players' own spending: it is not batched).
    /// False when the database refused; nothing then changed.
    virtual bool store_skills(const GuildRecord& guild) = 0;
    /// An S>C RPC on the guild component (GuildRpcCodec::block) with its parameters.
    virtual bool send_component_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// An S>C RPC on the player controller (ClientOpenCreateGuildPanel 194).
    virtual bool send_controller_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// A line on the player controller's callout queue (field 115; GuildService::experience_callout). The caller fills the type, category and text;
    /// the sink adds the creation time and the queue key. False when it could not go out (offline, or the queue is full).
    virtual bool send_callout(const std::string& client_key, const aoc::protocol::emit::Callout& callout) = 0;
    /// Whether the character carries the Guild Creation scroll.
    virtual bool holds_scroll(const std::string& client_key) = 0;
    /// Stores a new guild in ONE transaction; with `consume_scroll` the same transaction takes one scroll out of the bags. GuildErrorType::None
    /// when it committed; a refusal leaves the scroll and the tables as they were (GuildNameTaken when the database found the name taken).
    virtual GuildErrorType store_new_guild(const std::string& client_key, const GuildRecord& guild, bool consume_scroll) = 0;
    /// A cooldown to store with a membership change: until when (unix seconds) the character may not join or found a guild.
    struct MemberCooldown {
        std::string character_id;
        int64_t until = 0;
    };
    /// Deletes the guild (GuildStore::disband) and, when there is one, stores the cooldown (GuildStore::set_cooldown) in ONE transaction. False when the
    /// database refused or there was no such guild; nothing then changed.
    virtual bool store_disband(const Guid& guild, const std::optional<MemberCooldown>& cooldown) = 0;
    /// The connection of an online character by its name (ASCII-folded, case-insensitive, a bot skipped): the invitee of a ServerInvitePlayerToGuild.
    virtual std::optional<std::string> client_by_name(const std::string& name) = 0;
    /// The guild's leader, ranks and members (GuildStore::save_membership) and, when there is one, the cooldown (GuildStore::set_cooldown), in ONE
    /// transaction. False when the database refused; nothing then changed.
    virtual bool store_membership(const GuildRecord& guild, const std::optional<MemberCooldown>& cooldown) = 0;
    virtual bool online(const std::string& character_id) = 0;
    /// ECharacterClass for a class name; 0 for anything else.
    virtual uint8_t class_number(const std::string& class_name) = 0;
    virtual Guid new_guid() = 0;
    virtual int64_t now_unix() = 0;
    virtual void reply(const std::string& client_key, const std::string& text) = 0;
    /// The character's guild as it stands now ("" for none), told whenever the service replicates its state: the views that have its pawn
    /// open are sent the name (`others_state`). Nothing by default.
    virtual void guild_changed(const std::string& /*character_id*/, const std::string& /*guild_name*/) {}
    /// Called after a member leaves or is kicked from a guild (for Corrupted anti-laundering ex-ally grace).
    virtual void member_left_guild(const std::string& /*character_id*/, const Guid& /*guild*/) {}
};

class GuildService {
public:
    /// design/character-relationships.json:1018-1019: alignment GuildMember; its instance is the guild's guid (INV pkt557).
    static constexpr uint64_t kGuildMemberAlignment = 0x5429e55cfd660000ULL;

    GuildService(IGuildSink& sink, GuildRegistry& registry, const GuildCatalog& catalog) : sink_(sink), registry_(registry), catalog_(catalog) {}

    /// The login: exports the guild component (the client needs its NetGUID to send RPCs to it) and sends the owner the stored state.
    void on_login(const std::string& client_key);
    /// A character's Adventuring level changed while online: updates its member row in the registry and pushes the refreshed roster
    /// to every online guildmate (whole state to the member whose level moved, h4 alone to the rest). Nothing when guildless or unchanged.
    void on_level_changed(const std::string& character_id, uint8_t level);
    /// The alignments the character's pawn carries: the sink's, and GuildMember with the guild's guid when it is in one. What every
    /// guild state sends, and what a PvP flag change resends (net/game_server/pvp.inl).
    std::vector<aoc::protocol::emit::Alignment> alignments(const std::string& client_key, const std::string& character_id);
    /// A connection gone: records its last activity even after the sink removed it; its next login exports the component again.
    void forget(const std::string& client_key);

    /// Using the Guild Creation scroll, activation action 13 OpenGuildCreationMenu (design generator:25657-25670):
    /// the player controller is sent ClientOpenCreateGuildPanel (194). The scroll stays in the bags until the guild is stored. A character that is
    /// in a guild is refused with 14 (AlreadyInAGuild) instead. DERIVED, never captured: that 194 is what the use should trigger.
    void open_creation_panel(const std::string& client_key);
    /// A block the client addressed to the guild component (GuildRpcCodec::read_call): logs the field with its parameter bits at info, whatever it is
    /// (the probe: the live test shows whether ServerCreateGuild arrives as field 17), and answers 17 ServerCreateGuild(FString). `bit_count` is the end
    /// of `data` in bits. Another field has no rule yet; one that arrives within kPanelWindowSeconds of a 194 is logged as a warning, with its bits.
    void on_component_call(const std::string& client_key, const aoc::protocol::emit::GuildRpcCall& call, const uint8_t* data, size_t bit_count);
    /// Whether a ClientOpenCreateGuildPanel went out to this connection within kPanelWindowSeconds: what the creation chain expects next is the
    /// client's call, so anything the server has no rule for in that window is worth a loud log line (GameServer asks for the unhandled controller RPCs).
    bool panel_window_open(const std::string& client_key);
    static constexpr int64_t kPanelWindowSeconds = 120;

    /// Guild XP for the guild the character belongs to (`source` is what earned it, for the log): applied to the registry at once, queued for the
    /// batched write, and every online member is sent the new h4 (a level-up also the callout, request type 16 NotifyLevelUp). The one who earned
    /// it is told how much, for which guild (experience_callout), unless set_experience_line turned that off. False when the character is in no
    /// guild or the amount is 0.
    bool grant_experience(const std::string& client_key, uint64_t amount, const std::string& source);

    /// #1786's rollback, at start-up before the first login: every guild correct_level sets down (levelled on the per-level records) is stored
    /// through store_skills (level, XP, points, capacity and the rank set in one transaction) and only then changed in the registry, with one log
    /// line each. A guild the store refuses stays as it was, and is tried again at the next start. Returns how many were corrected.
    size_t correct_levels();

    /// The line that tells whoever earned guild XP how much and for which guild: the client's own string-table entry Social/PlayerGuildExperience,
    /// "You have earned {ExpAmount} Experience for {GuildName}." (the client's string tables, table Social). It is the twin of retail's node line
    /// Node/PlayerNodeExperience {NodeName, ExpAmount}, "You have earned {ExpAmount} Experience for the {NodeName} Settlement.", which retail
    /// sends after every node XP grant as a callout of type 0 (None) and chat category 48 (130 captured callouts, protocol notes "Node
    /// experience"). No capture shows the guild line sent: its type, its category and the order of its two arguments are the node line's
    /// (INFERRED). The sink adds the time and the queue key.
    static aoc::protocol::emit::Callout experience_callout(const std::string& guild_name, uint64_t amount);
    static constexpr const char* kExperienceTable = "Social";
    static constexpr const char* kExperienceKey = "PlayerGuildExperience";
    /// Whether grant_experience tells the earner (experience_callout). On unless GameServer turns it off (AOC_GUILD_XP_LINE=0, docs/dev-settings.md).
    void set_experience_line(bool on) { experience_line_ = on; }

    /// Why a guild may not be disbanded now: the guard returns the reason, empty for "may"; unset, every guild may. A guild it refuses stays as it is and
    /// whoever asked is told the reason (ClientGuildRequestFailed 8, type DisbandGuild or LeaveGuild): GameServer sets it so that a bank holding copper or
    /// a storage holding items is never deleted with its contents (both cascade with the guild).
    void set_disband_guard(std::function<std::string(const Guid&)> guard) { disband_guard_ = std::move(guard); }
    /// The reasons GameServer's guard returns. DECIDED texts: none of EGuildErrorType's values says it and no locres key exists for it.
    static constexpr const char* kBankHoldsGold = "The guild bank still holds gold";
    static constexpr const char* kStorageHoldsItems = "The guild storage still holds items";

    /// A character was deleted in the lobby (XClientServiceImpl's deleting hook, after the deletion is stored): the database has already dropped its
    /// member row by cascade, so the registry drops it too, without a store call for that. A leader is replaced as for a leave, the online members are told,
    /// its invitation goes; the last member's guild is deleted (store_disband, no cooldown: the character is gone). Nothing for a character in no guild.
    void character_deleted(const std::string& character_id);

    /// Every pass: an invitation that ran out (`catalog_.invite_seconds`, InviteDurationSeconds of design/guilds.json) is dropped and both sides are told,
    /// and any online guildless connection whose replicated `GuildCooldown` (h22) has now elapsed gets h22 cleared to 0 (#1922).
    void tick();

    /// `!guild create <name> | info | disband | xp <n>` (AOC_DEV_TOOLS): founds a guild without a scroll, shows it, deletes it, adds XP.
    void command(const std::string& client_key, const std::vector<std::string>& words);

    /// `!guildrespec <guild>` (a GM, live): every skill rank of the named guild given back with its points (refund_all), stored through store_skills
    /// before the registry changes, the online members sent the new state. A capacity rank the members still need stays. Returns the GM's reply.
    std::string respec(const std::string& guild_name, const std::string& by);

    /// Founds a guild for the character. With `with_scroll` the scroll is checked, the founder's level too, and the same transaction takes
    /// the scroll. Every refusal is sent as 14 ClientReportGuildError and returned; None when the guild stands and the owner has been told.
    GuildErrorType create(const std::string& client_key, const std::string& name, bool with_scroll);

    /// The name rules (guild_defaults.h: assumed). None when the name passes; the uniqueness is the registry's business.
    static GuildErrorType check_name(const std::string& name);

    /// What the guild's owner is sent: h3, h4, the owner's own h5-h20 (`who` is the live character, the others come from the records).
    aoc::protocol::emit::GuildComponentState owner_state(const GuildCharacter& who, const GuildRecord& guild);
    /// LEAVE pkt341's shape: no name, the cleared GuildData and member, and the cooldown (h22) when there is one
    /// (or explicit 0 when `clear_cooldown` resets an expired h22 on the client, #1922).
    static aoc::protocol::emit::GuildComponentState cleared_state(std::optional<int64_t> cooldown_until,
                                                                  bool clear_cooldown = false);
    /// Another player's pawn: h3 GuildName and nothing else (docs/game/re/other-player-layout.md:144).
    static aoc::protocol::emit::GuildComponentState others_state(const GuildRecord& guild);

private:
    using State = aoc::protocol::emit::GuildComponentState;
    bool ensure_exported(const std::string& client_key);
    void record_activity(const std::string& character_id, std::optional<uint8_t> level = std::nullopt);
    /// The owner's state and alignments; for a character without a guild, the cleared state when it has a cooldown or `always`.
    bool replicate(const std::string& client_key, const GuildCharacter& who, bool always);
    void report_error(const std::string& client_key, GuildErrorType error);
    /// `!guild disband`, or (`by_leaving`) the last member's ServerLeaveGuild: the same removal without the dev command's chat lines. Whoever
    /// disbands (the actor, in each of the three ways) starts the guild cooldown, like a leave; the other members are free (owner's decision 2026-12-03, no source).
    /// `by_request`: the client's ServerDisbandGuild (20); a refusal is answered with 8 or 14, never with a chat line.
    void disband(const std::string& client_key, bool by_leaving = false, bool by_request = false);
    void info(const std::string& client_key);
    /// After a membership change has been taken into the registry: the online members in `whole` (their own entry changed) get the owner's whole
    /// state, the others h4 alone (h4 is one native NetSerialize handle: the member list, the ranks and the online flags travel in it).
    void refresh(const GuildRecord& guild, const std::set<std::string>& whole);

    // ---- Membership (docs/guilds.md "Membership"): the C>S functions 31, 15, 19, 33, 32, 16, 34, 40, 21 ----
    /// An S>C 9 ClientGuildRequestSucceeded with the text and bChatMessageOnly false.
    void tell(const std::string& client_key, GuildRequestType type, const std::string& text);
    /// An S>C 8 ClientGuildRequestFailed.
    void deny(const std::string& client_key, GuildRequestType type, const std::string& reason);
    /// The members of `guild` that are online: connection and live character.
    std::vector<std::pair<std::string, GuildCharacter>> online_members(const GuildRecord& guild);
    /// The cooldown a character starts by leaving, being kicked or disbanding: now + catalog_.cooldown_seconds (LEAVE pkt341: h22 = leave + 432000 s).
    IGuildSink::MemberCooldown cooldown_of(const std::string& character_id);
    /// Stores `changed` (with the cooldown), then takes it into the registry and the cooldown into the registry's cooldowns. False when the store refused.
    bool commit(const GuildRecord& changed, const std::optional<IGuildSink::MemberCooldown>& cooldown);
    void invite(const std::string& client_key, const std::string& invitee_name);
    void accept(const std::string& client_key);
    void decline(const std::string& client_key);
    void leave(const std::string& client_key);
    void kick(const std::string& client_key, const Guid& target);
    void assign_leader(const std::string& client_key, const Guid& target);
    void reassign_ranks(const std::string& client_key, const std::vector<aoc::protocol::emit::GuildRankChange>& changes);
    void update_hierarchy(const std::string& client_key, const std::vector<GuildRank>& ranks);
    /// 21: h4 alone to the caller, in full every time (no diffing).
    void send_updated_data(const std::string& client_key);
    /// 9 type 8 AssignGuildLeader to every online member of `guild`: "You were promoted ..." to the new leader, "<name> was promoted ..." to the rest.
    void announce_leader(const GuildRecord& guild, const MemberRecord& leader);
    /// 37 and 38 (ServerRequestSkillPurchase, ServerRequestSkillRespec): `purchase` false is the respec.
    void change_skills(const std::string& client_key, bool purchase, const std::vector<uint64_t>& ranks);
    /// FGuildData of the guild as `who` sees it (the viewer's own member entry is the live character).
    aoc::guilds::GuildData guild_data(const GuildCharacter& who, const GuildRecord& guild);

    IGuildSink& sink_;
    GuildRegistry& registry_;
    const GuildCatalog& catalog_;
    std::function<std::string(const Guid&)> disband_guard_;
    bool experience_line_ = true;  // set_experience_line
    std::set<std::string> exported_;
    std::map<std::string, int64_t> panel_at_;  // client key -> unix seconds of the last 194
    std::map<std::string, std::string> active_characters_;  // connection -> character id, retained until forget after connection removal
    /// Connections that received a non-zero `GuildCooldown` (h22): client key -> unix expiry. Cleared to 0 on expiry (#1922).
    std::map<std::string, int64_t> replicated_cooldowns_;

    /// An invitation: one per invitee, dropped by accept, decline, expiry or the guild's disband. Held by character ids and names (the inviter may log out).
    struct Invite {
        Guid guild{};
        std::string inviter_id, inviter_name, invitee_name;
        int64_t expires = 0;  // unix seconds
    };
    std::map<std::string, Invite> invites_;  // invitee character id -> its invitation
};

/// The words of an EGuildErrorType, for the dev command's reply and the log; "error N" for a kind without a word.
std::string guild_error_text(GuildErrorType error);

}  // namespace aoc::guilds
