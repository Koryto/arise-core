#include "features/guilds/net/guild_service.h"

#include "features/guilds/data/guild_defaults.h"
#include "features/guilds/wire/guild_rpc_codec.h"
#include "features/anticheat/data/suspect.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/wire/ue5_primitives.h"

#include <algorithm>
#include <charconv>
#include <fmt/format.h>
#include <spdlog/fmt/chrono.h>
#include <spdlog/spdlog.h>

namespace aoc::guilds {

using aoc::protocol::emit::Alignment;
using aoc::protocol::emit::GuildComponentState;
using aoc::protocol::emit::GuildDataCodec;
using aoc::protocol::emit::GuildRpcCodec;

namespace {

std::string guid_text(const Guid& g) { return fmt::format("{:08x}-{:08x}-{:08x}-{:08x}", g[0], g[1], g[2], g[3]); }

bool is_ascii_alnum(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

std::string lowered(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

Guid guid_of_character(const std::string& id) { return aoc::protocol::emit::CharacterGuidCodec::parse(id).value_or(Guid{}); }

// The texts of ClientGuildRequestSucceeded (9) and ClientGuildRequestFailed (8). The client formats these keys itself in retail; this server sends the
// text in the call, so the locres strings are DERIVED for our use (~/.local/share/aoc-re-exports/2026-10-11-party/locres_party.tsv, the line is
// named). Only "has joined ... Guild!" (INV pkt556) and "You left the guild!" (LEAVE pkt341) and the invitation line (INV pkt439) are captured.
constexpr const char* kInviteExpired = "Your Guild invite has expired";                                                // tsv:227 GuildInviteExpired
constexpr const char* kYouLeft = "You left the guild!";                                                                // tsv:236; LEAVE pkt341 (captured)
constexpr const char* kYouWereKicked = "You were kicked from the guild!";                                              // tsv:237 KickedFromGuild
constexpr const char* kYouWerePromoted = "You were promoted to Guild Leader!";                                         // tsv:238 PromotedGuildLeadPrompt
constexpr const char* kNoInvitePermission = "You do not have permissions to invite players to your guild.";           // tsv:249 NoGuildInvitePermission
constexpr const char* kNoDisbandPermission = "Only the Guild Leader may disband the guild";  // ASSUMED text: no locres line for it was found
constexpr const char* kNoKickPermission = "You do not have permissions to kick players from the guild.";              // tsv:250 CantKickPlayerFromGuild

/// Unix seconds as "YYYY-MM-DD HH:MM:SS UTC": the cooldown's end in the log, so a cooldown of 0 seconds shows (it ends at the leave itself).
std::string utc_text(int64_t unix_seconds) { return fmt::format("{:%F %T} UTC", fmt::gmtime(static_cast<std::time_t>(unix_seconds))); }

const MemberRecord* find_member(const GuildRecord& guild, const std::string& character_id) {
    const auto it = std::find_if(guild.members.begin(), guild.members.end(), [&](const MemberRecord& m) { return m.character_id == character_id; });
    return it == guild.members.end() ? nullptr : &*it;
}

/// The member an FGuid names (a client sends the guid, the table holds the id text): compared as guids, no reverse formatting.
const MemberRecord* find_member(const GuildRecord& guild, const Guid& guid) {
    if (guid == Guid{}) return nullptr;  // guid_of_character gives Guid{} for a legacy id that is no hex: it names nobody, not the first such member
    const auto it = std::find_if(guild.members.begin(), guild.members.end(), [&](const MemberRecord& m) { return guid_of_character(m.character_id) == guid; });
    return it == guild.members.end() ? nullptr : &*it;
}

/// RemovedLeaderAction PromoteNextHighestRankingPlayer (docs/guilds.md "Design data"): the leader goes, the member with the lowest rank index takes
/// rank 0, the earlier joiner on a tie (std::min_element returns the first of equal minima; the members are in join order). `guild` must hold a member.
MemberRecord& promote_next_highest(GuildRecord& guild) {
    auto& next = *std::min_element(guild.members.begin(), guild.members.end(),
                                   [](const MemberRecord& a, const MemberRecord& b) { return a.rank_index < b.rank_index; });
    next.rank_index = kLeaderRank;
    guild.leader = next.character_id;
    return next;
}

/// Where each stored rank stands in a new hierarchy: `moved[i]` is the new index of `was[i]`, none when it was deleted. 40 ServerUpdateRankHierarchy
/// carries the whole new list, FGuildRankData's name and flags with no rank id (client type layout), while a member holds its rank
/// by index, so the ranks are followed by what they are (#1555). DECIDED, in passes over the ranks not yet matched: a rank unchanged in its place,
/// an unchanged rank elsewhere (moved: the client's promote and demote), a rank of the same name (its flags edited), then the rest in order (a rank
/// renamed). A stored rank left over was deleted; a new rank left over was added. Two ranks alike in name and flags cannot be told apart.
std::vector<std::optional<size_t>> rank_moves(const std::vector<GuildRank>& was, const std::vector<GuildRank>& now) {
    std::vector<std::optional<size_t>> moved(was.size());
    std::vector<bool> taken(now.size(), false);
    const auto match = [&](const auto& same) {
        for (size_t to = 0; to < now.size(); ++to) {
            if (taken[to]) continue;
            for (size_t from = 0; from < was.size(); ++from)
                if (!moved[from] && same(was[from], from, now[to], to)) {
                    moved[from] = to;
                    taken[to] = true;
                    break;
                }
        }
    };
    match([](const GuildRank& a, size_t from, const GuildRank& b, size_t to) { return from == to && a == b; });
    match([](const GuildRank& a, size_t, const GuildRank& b, size_t) { return a == b; });
    match([](const GuildRank& a, size_t, const GuildRank& b, size_t) { return a.name == b.name; });
    match([](const GuildRank&, size_t, const GuildRank&, size_t) { return true; });
    return moved;
}

/// The parameter bits in stream order (LSB first per byte, a space between bytes), at most 192 of them: what the log shows for a call.
std::string bits_text(const uint8_t* data, size_t bit_count, size_t pos, size_t parameter_bits) {
    std::string out;
    const size_t shown = std::min<size_t>(parameter_bits, 192);
    for (size_t i = 0; i < shown && pos + i < bit_count; ++i) {
        if (i && i % 8 == 0) out += ' ';
        out += ue5::read_bits_at(data, (bit_count + 7) / 8, pos + i, 1) ? '1' : '0';
    }
    if (parameter_bits > shown) out += "...";
    return out;
}

/// The guild component's net functions by name, as GuildRpcCodec numbers them.
const char* field_name(uint32_t field) {
    switch (field) {
        case GuildRpcCodec::kServerAcceptInviteToGuild: return "ServerAcceptInviteToGuild";
        case GuildRpcCodec::kServerAssignGuildLeader: return "ServerAssignGuildLeader";
        case GuildRpcCodec::kServerCreateGuild: return "ServerCreateGuild";
        case GuildRpcCodec::kServerDeclareWar: return "ServerDeclareWar";
        case GuildRpcCodec::kServerDeclineInviteToGuild: return "ServerDeclineInviteToGuild";
        case GuildRpcCodec::kServerDisbandGuild: return "ServerDisbandGuild";
        case GuildRpcCodec::kServerGetUpdatedGuildData: return "ServerGetUpdatedGuildData";
        case GuildRpcCodec::kServerGetUpdatedGuildsList: return "ServerGetUpdatedGuildsList";
        case GuildRpcCodec::kServerGMCreateGuild: return "ServerGMCreateGuild";
        case GuildRpcCodec::kServerInvitePlayerToGuild: return "ServerInvitePlayerToGuild";
        case GuildRpcCodec::kServerKickPlayerFromGuild: return "ServerKickPlayerFromGuild";
        case GuildRpcCodec::kServerLeaveGuild: return "ServerLeaveGuild";
        case GuildRpcCodec::kServerReassignMemberRanks: return "ServerReassignMemberRanks";
        case GuildRpcCodec::kServerRemoveGuildDataListener: return "ServerRemoveGuildDataListener";
        case GuildRpcCodec::kServerRequestGuildStorageLedger: return "ServerRequestGuildStorageLedger";
        case GuildRpcCodec::kServerRequestSkillPurchase: return "ServerRequestSkillPurchase";
        case GuildRpcCodec::kServerRequestSkillRespec: return "ServerRequestSkillRespec";
        case GuildRpcCodec::kServerSendMessageToGuild: return "ServerSendMessageToGuild";
        case GuildRpcCodec::kServerUpdateRankHierarchy: return "ServerUpdateRankHierarchy";
        default: return "an unnamed function";
    }
}

}  // namespace

std::string guild_error_text(GuildErrorType error) {
    switch (error) {
        case GuildErrorType::None: return "no error";
        case GuildErrorType::General: return "the request was refused";
        case GuildErrorType::EmptyName: return "the name is empty";
        case GuildErrorType::GuildNameTaken: return "a guild with that name exists";
        case GuildErrorType::NotInAGuild: return "you are not in a guild";
        case GuildErrorType::AlreadyInAGuild: return "you are already in a guild";
        case GuildErrorType::NameLengthRestriction:
            return fmt::format("the name must be {} to {} characters", kNameMinLength, kNameMaxLength);
        case GuildErrorType::InvalidCharactersInName: return "the name may hold letters, digits and spaces only";
        case GuildErrorType::ImproperSpacing: return "the name may not start or end with a space or hold two spaces in a row";
        case GuildErrorType::RequesterOnGuildCooldown: return "you are on your guild cooldown";
        default: return fmt::format("error {}", static_cast<unsigned>(error));
    }
}

GuildErrorType GuildService::check_name(const std::string& name) {
    if (name.empty()) return GuildErrorType::EmptyName;
    if (!std::all_of(name.begin(), name.end(), [](char c) { return is_ascii_alnum(c) || c == ' '; }))
        return GuildErrorType::InvalidCharactersInName;
    if (name.front() == ' ' || name.back() == ' ' || name.find("  ") != std::string::npos) return GuildErrorType::ImproperSpacing;
    if (name.size() < kNameMinLength || name.size() > kNameMaxLength) return GuildErrorType::NameLengthRestriction;
    return GuildErrorType::None;
}

GuildComponentState GuildService::cleared_state(std::optional<int64_t> cooldown_until, bool clear_cooldown) {
    // LEAVE pkt341: GuildName "", GuildData with level 1 / capacity 30 / level cap 10 and nothing else, the cleared member, the cooldown.
    GuildComponentState state;
    state.name = "";
    state.data = GuildData{};
    state.member = GuildMember{};
    if (cooldown_until) state.cooldown_ticks = GuildDataCodec::ticks_of_unix(*cooldown_until);
    else if (clear_cooldown) state.cooldown_ticks = 0;
    return state;
}

GuildComponentState GuildService::others_state(const GuildRecord& guild) {
    GuildComponentState state;
    state.name = guild.name;
    return state;
}

GuildData GuildService::guild_data(const GuildCharacter& who, const GuildRecord& guild) {
    const auto now = sink_.now_unix();
    GuildData data;
    data.name = guild.name;
    data.guid = guild.guid;
    data.ranks = guild.ranks;
    data.level = guild.level;
    data.experience = guild.xp;
    // The retail client UI calculates available talent points by subtracting the costs of purchased_skill_ranks
    // from replicated skill_points. Replicate total points earned (unspent remaining + sum of costs of purchased ranks)
    // so available points display correctly (INV pkt557: 1 Guild and 1 Utility point replicated even though 1 rank of
    // each was bought, leaving 0 unspent).
    uint32_t total_guild_points = guild.skill_points_guild;
    uint32_t total_utility_points = guild.skill_points_utility;
    for (const auto rank_id : guild.skill_ranks) {
        if (const auto found = catalog_.find_rank(rank_id)) {
            for (const auto& [type, count] : found->rank->cost) {
                if (type == kSkillPointGuild.guid) total_guild_points += static_cast<uint32_t>(count);
                else if (type == kSkillPointGuildUtility.guid) total_utility_points += static_cast<uint32_t>(count);
            }
        }
    }
    if (total_guild_points) data.skill_points.push_back({kSkillPointGuild, static_cast<int32_t>(total_guild_points)});
    if (total_utility_points) data.skill_points.push_back({kSkillPointGuildUtility, static_cast<int32_t>(total_utility_points)});
    data.capacity = guild.capacity;
    data.level_cap = catalog_.level_cap;
    for (const auto rank : guild.skill_ranks) data.purchased_skill_ranks.push_back({rank, catalog_.skill_rank_type});
    for (const auto& record : guild.members) {
        const bool mine = record.character_id == who.id;
        GuildMember member;
        member.name = mine ? who.name : record.name;
        member.guid = guid_of_character(record.character_id);
        member.rank_index = record.rank_index;
        member.level = mine ? who.level : record.level;
        member.character_class = sink_.class_number(mine ? who.class_name : record.class_name);
        member.guild_guid = guild.guid;
        member.online = mine || sink_.online(record.character_id);
        // LastTimeOnlineRealTime is Unix seconds, separate from TimeJoinedRealTime (INV pkt557; docs/guilds.md "Login replication").
        member.last_online = static_cast<uint64_t>(member.online ? now : std::max(record.joined_at, record.last_online));
        data.members.push_back(std::move(member));
    }
    return data;
}

GuildComponentState GuildService::owner_state(const GuildCharacter& who, const GuildRecord& guild) {
    GuildComponentState state;
    state.name = guild.name;
    state.data = guild_data(who, guild);
    for (size_t i = 0; i < guild.members.size(); ++i)  // data.members follows guild.members
        if (guild.members[i].character_id == who.id) state.member = state.data->members[i];
    return state;
}

bool GuildService::ensure_exported(const std::string& client_key) {
    if (exported_.count(client_key)) return true;
    if (!sink_.export_component(client_key)) return false;
    exported_.insert(client_key);
    return true;
}

std::vector<aoc::protocol::emit::Alignment> GuildService::alignments(const std::string& client_key,
                                                                    const std::string& character_id) {
    auto out = sink_.alignments(client_key);
    if (const auto* guild = registry_.guild_of(character_id)) out.push_back({kGuildMemberAlignment, {guild->guid}});
    return out;
}

bool GuildService::replicate(const std::string& client_key, const GuildCharacter& who, bool always) {
    // Every membership change of an online character comes through here (and its login): the views of its pawn learn the name too.
    const auto* member_of = registry_.guild_of(who.id);
    sink_.guild_changed(who.id, member_of ? member_of->name : std::string{});
    if (!ensure_exported(client_key)) return false;
    const auto alignments = this->alignments(client_key, who.id);
    if (const auto* guild = registry_.guild_of(who.id)) {
        auto state = owner_state(who, *guild);
        const bool had_cooldown = replicated_cooldowns_.count(client_key) != 0;
        if (had_cooldown) state.cooldown_ticks = 0;
        const bool sent = sink_.send_state(client_key, state, alignments);
        if (sent && had_cooldown) replicated_cooldowns_.erase(client_key);
        return sent;
    }
    auto cooldown = registry_.cooldown_until(who.id);
    if (cooldown && *cooldown <= sink_.now_unix()) cooldown.reset();  // an elapsed one is not shown
    const bool had_replicated = replicated_cooldowns_.count(client_key) != 0;
    if (!cooldown && !always && !had_replicated) return true;
    const bool sent = sink_.send_state(client_key, cleared_state(cooldown, had_replicated && !cooldown), alignments);
    if (sent) {
        if (cooldown) replicated_cooldowns_[client_key] = *cooldown;
        else replicated_cooldowns_.erase(client_key);
    }
    return sent;
}

void GuildService::on_login(const std::string& client_key) {
    const auto who = sink_.character(client_key);
    if (!who) return;
    // A fresh login starts from a zero-initialized client UIntrepidGuildComponent, so no prior h22 needs clearing.
    replicated_cooldowns_.erase(client_key);
    // Remember guildless characters too: they may join before disconnecting. Activity does not depend on a successful send.
    active_characters_[client_key] = who->id;
    record_activity(who->id, who->level);
    if (!replicate(client_key, *who, false)) {
        spdlog::warn("[Guild] The guild state of {} could not be sent at login", client_key);
        return;
    }
    if (const auto* guild = registry_.guild_of(who->id))
        spdlog::info("[Guild] {} is in \"{}\" ({}), rank {}: the guild state is sent", who->name, guild->name, guid_text(guild->guid),
                     std::find_if(guild->members.begin(), guild->members.end(),
                                  [&](const MemberRecord& m) { return m.character_id == who->id; })->rank_index);
}

void GuildService::on_level_changed(const std::string& character_id, uint8_t level) {
    const auto* found = registry_.guild_of(character_id);
    if (!found) return;
    auto* guild = registry_.edit(found->guid);
    if (!guild) return;
    bool changed = false;
    for (auto& member : guild->members) {
        if (member.character_id != character_id) continue;
        if (member.level == level) return;
        member.level = level;
        changed = true;
        break;
    }
    if (!changed) return;
    refresh(*guild, {character_id});
}

void GuildService::record_activity(const std::string& character_id, std::optional<uint8_t> level) {
    const auto* found = registry_.guild_of(character_id);
    if (!found) return;
    auto* guild = registry_.edit(found->guid);
    if (!guild) return;
    for (auto& member : guild->members) {
        if (member.character_id != character_id) continue;
        member.last_online = std::max(member.last_online, sink_.now_unix());
        if (level) member.level = *level;
        return;
    }
}

void GuildService::forget(const std::string& client_key) {
    // GameServer::forget_connection_locked removes the connection before reaching the guild service.
    if (const auto it = active_characters_.find(client_key); it != active_characters_.end()) {
        record_activity(it->second);
        active_characters_.erase(it);
    }
    exported_.erase(client_key);
    panel_at_.erase(client_key);
    replicated_cooldowns_.erase(client_key);
}

void GuildService::report_error(const std::string& client_key, GuildErrorType error) {
    if (!ensure_exported(client_key)) return;
    sink_.send_component_rpc(client_key, GuildRpcCodec::kClientReportGuildError, GuildRpcCodec::report_error(error));
}

GuildErrorType GuildService::create(const std::string& client_key, const std::string& name, bool with_scroll) {
    const auto who = sink_.character(client_key);
    if (!who) return GuildErrorType::General;
    const auto refuse = [&](GuildErrorType error, const std::string& why) {
        spdlog::info("[Guild] {} cannot found \"{}\": {} ({}, error {})", who->name, name, why, guild_error_text(error),
                     static_cast<unsigned>(error));
        report_error(client_key, error);
        return error;
    };
    if (registry_.guild_of(who->id)) return refuse(GuildErrorType::AlreadyInAGuild, "it is in a guild");
    if (const auto cooldown = registry_.cooldown_until(who->id); cooldown && *cooldown > sink_.now_unix())
        return refuse(GuildErrorType::RequesterOnGuildCooldown, fmt::format("its cooldown ends at {}", *cooldown));
    if (const auto bad = check_name(name); bad != GuildErrorType::None) return refuse(bad, "the name breaks the rules");
    if (registry_.name_taken(name)) return refuse(GuildErrorType::GuildNameTaken, "the name is taken");
    if (with_scroll) {
        if (who->level < kFounderLevel) return refuse(GuildErrorType::General, fmt::format("it is level {}, {} is asked", who->level, kFounderLevel));
        if (!sink_.holds_scroll(client_key)) return refuse(GuildErrorType::General, "it holds no Guild Creation scroll");
    }

    GuildRecord guild;
    guild.guid = sink_.new_guid();
    guild.name = name;
    guild.level = kStartingLevel;
    guild.capacity = catalog_.starting_capacity;
    guild.created_at = sink_.now_unix();
    guild.leader = who->id;
    guild.ranks = catalog_.default_ranks;
    for (const auto& [type, count] : catalog_.points_on_reaching(kStartingLevel))  // reaching level 1 grants its skill points (ASSUMED: at founding)
        if (auto* held = points_of(guild, type)) *held += static_cast<uint32_t>(count);
    guild.members.push_back({who->id, who->name, who->class_name, who->level, kLeaderRank, guild.created_at});
    if (const auto error = sink_.store_new_guild(client_key, guild, with_scroll); error != GuildErrorType::None)
        return refuse(error, "the database refused it (the scroll stays)");
    registry_.add(guild);
    spdlog::info("[Guild] {} founded \"{}\" ({}){}", who->name, name, guid_text(guild.guid), with_scroll ? ", the scroll is taken" : "");

    // INV's order: the answer (9), then the component's state and the alignments.
    // ASSUMED: the text and the chat-only flag (INV pkt556's "X has joined Mythical Guild!" is the only sample of a text).
    if (ensure_exported(client_key))
        sink_.send_component_rpc(client_key, GuildRpcCodec::kClientGuildRequestSucceeded,
                                 GuildRpcCodec::request_succeeded(GuildRequestType::CreateGuild, fmt::format("{} Guild has been created!", name), true));
    if (!replicate(client_key, *who, true)) spdlog::warn("[Guild] The new guild's state could not be sent to {}", client_key);
    return GuildErrorType::None;
}

void GuildService::disband(const std::string& client_key, bool by_leaving, bool by_request) {
    const auto who = sink_.character(client_key);
    if (!who) return sink_.reply(client_key, "Character is no longer in the world");
    const auto* found = registry_.guild_of(who->id);
    if (!found) return by_request ? report_error(client_key, GuildErrorType::NotInAGuild) : sink_.reply(client_key, "You are not in a guild");
    const auto guild = *found;  // the registry's entry goes below
    // `!guild disband` is the leader's, or the right of bDisbandGuild (flag 7, guild_types.h); the last member who leaves needs neither.
    if (!by_leaving && guild.leader != who->id && !rank_permits(guild, who->id, kPermissionDisband)) {
        spdlog::info("[Guild] {} may not disband \"{}\": it is neither the leader nor holds the Disband right", who->name, guild.name);
        // The client's request is answered on the wire (ClientGuildRequestFailed 8); the dev command with a chat line.
        if (by_request) return deny(client_key, GuildRequestType::DisbandGuild, kNoDisbandPermission);
        return sink_.reply(client_key, "Only the Guild Leader may disband the guild");
    }
    const auto request = by_leaving ? GuildRequestType::LeaveGuild : GuildRequestType::DisbandGuild;
    if (const auto why = disband_guard_ ? disband_guard_(guild.guid) : std::string{}; !why.empty()) {
        // ClientGuildRequestFailed (8) with the request type and a reason: none of EGuildErrorType's 34 values says "the bank is not
        // empty" (the nearest, General, carries no text), and 8 is the answer to a refused request of that type (guild_rpc_codec.h; derived, never captured).
        deny(client_key, request, why);
        spdlog::info("[Guild] {} may not disband \"{}\": {}", who->name, guild.name, why);
        if (!by_leaving && !by_request) sink_.reply(client_key, why + "; empty it before disbanding the guild");
        return;
    }
    // Whoever disbands starts the cooldown, as a leave does (owner's decision 2026-12-03: the last member's leave, the leader's Disband and
    // `!guild disband` -- which only ever acts on the actor's own guild -- alike; the other members are free). Stored with the delete in one transaction.
    const auto cooldown = cooldown_of(who->id);
    if (!sink_.store_disband(guild.guid, cooldown)) {
        if (by_leaving || by_request) report_error(client_key, GuildErrorType::General);
        else sink_.reply(client_key, "The guild could not be deleted");
        return;
    }
    registry_.remove(guild.guid);
    registry_.set_cooldown(cooldown.character_id, cooldown.until);  // after the commit, as for a leave (commit)
    for (auto it = invites_.begin(); it != invites_.end();) it = it->second.guild == guild.guid ? invites_.erase(it) : std::next(it);
    spdlog::info("[Guild] {} {} \"{}\" ({}); its cooldown ends {}", who->name, by_leaving ? "leaves, as its last member, and so disbands" : "disbanded", guild.name,
                 guid_text(guild.guid), utc_text(cooldown.until));
    if (by_leaving)
        tell(client_key, GuildRequestType::LeaveGuild, kYouLeft);  // LEAVE pkt341's answer; the cleared state below carries the cooldown (h22), as after a leave
    else if (ensure_exported(client_key))
        sink_.send_component_rpc(client_key, GuildRpcCodec::kClientGuildRequestSucceeded,
                                 GuildRpcCodec::request_succeeded(GuildRequestType::DisbandGuild, fmt::format("{} Guild has been disbanded.", guild.name), true));
    replicate(client_key, *who, true);
    // Every other online member: who disbanded it (type 7, bChatMessageOnly false like the other new 9s) and the cleared state (no cooldown: only the disbander has one).
    for (const auto& [key, member] : online_members(guild)) {
        if (member.id == who->id) continue;
        tell(key, GuildRequestType::DisbandGuild, fmt::format("{} disbanded the guild!", who->name));  // tsv:242 TargetDisbandedGuild
        replicate(key, member, true);
    }
    if (!by_leaving && !by_request) sink_.reply(client_key, fmt::format("Guild \"{}\" is disbanded", guild.name));
}

void GuildService::info(const std::string& client_key) {
    const auto who = sink_.character(client_key);
    if (!who) return sink_.reply(client_key, "Character is no longer in the world");
    const auto* guild = registry_.guild_of(who->id);
    if (!guild) {
        const auto cooldown = registry_.cooldown_until(who->id);
        return sink_.reply(client_key, cooldown && *cooldown > sink_.now_unix()
                                           ? fmt::format("You are in no guild; your cooldown ends at unix {}", *cooldown)
                                           : std::string("You are in no guild"));
    }
    const auto me = std::find_if(guild->members.begin(), guild->members.end(), [&](const MemberRecord& m) { return m.character_id == who->id; });
    sink_.reply(client_key, fmt::format("Guild \"{}\" ({}): level {} ({} of {} XP), {}+{} skill points, {} ranks bought; {} of {} members, {} ranks; you are \"{}\" (rank {})",
                                        guild->name, guid_text(guild->guid), guild->level, guild->xp, catalog_.experience_to_reach(guild->level + 1),
                                        guild->skill_points_guild, guild->skill_points_utility, guild->skill_ranks.size(), guild->members.size(),
                                        guild->capacity, guild->ranks.size(),
                                        me != guild->members.end() && me->rank_index < guild->ranks.size() ? guild->ranks[me->rank_index].name : "?",
                                        me != guild->members.end() ? me->rank_index : 0));
}

void GuildService::open_creation_panel(const std::string& client_key) {
    const auto who = sink_.character(client_key);
    if (!who) return;
    if (registry_.guild_of(who->id)) {
        spdlog::info("[Guild] {} used the Guild Creation scroll but is in a guild: no panel", who->name);
        report_error(client_key, GuildErrorType::AlreadyInAGuild);
        return;
    }
    panel_at_[client_key] = sink_.now_unix();
    const bool sent = sink_.send_controller_rpc(client_key, GuildRpcCodec::kControllerOpenCreateGuildPanel, GuildRpcCodec::no_parameters());
    spdlog::info("[Guild] {} used the Guild Creation scroll (OpenGuildCreationMenu): ClientOpenCreateGuildPanel ({}) {}; waiting for ServerCreateGuild "
                 "(guild component field {})", who->name, GuildRpcCodec::kControllerOpenCreateGuildPanel, sent ? "sent" : "COULD NOT BE SENT",
                 GuildRpcCodec::kServerCreateGuild);
}

bool GuildService::panel_window_open(const std::string& client_key) {
    const auto it = panel_at_.find(client_key);
    return it != panel_at_.end() && sink_.now_unix() - it->second <= kPanelWindowSeconds;
}

void GuildService::on_component_call(const std::string& client_key, const aoc::protocol::emit::GuildRpcCall& call, const uint8_t* data, size_t bit_count) {
    const bool after_panel = panel_window_open(client_key);
    spdlog::info("[Guild] {} sent guild component field {} ({}), {} parameter bits: {}", client_key, call.field, field_name(call.field),
                 call.parameter_bits, bits_text(data, bit_count, call.parameters_pos, call.parameter_bits));
    if (call.field == GuildRpcCodec::kServerCreateGuild) {
        // DERIVED (never captured): ServerCreateGuild(FString InGuildName) as the one string parameter of the rule in rpc_parameters.h.
        const auto name = GuildRpcCodec::read_string(data, call.parameters_pos + call.parameter_bits, call.parameters_pos);
        if (!name) {
            spdlog::warn("[Guild] {}'s ServerCreateGuild ({} parameter bits) does not read as one FString", client_key, call.parameter_bits);
            report_error(client_key, GuildErrorType::General);
            return;
        }
        panel_at_.erase(client_key);
        create(client_key, *name, true);
        return;
    }
    if (call.field == GuildRpcCodec::kServerRequestSkillPurchase || call.field == GuildRpcCodec::kServerRequestSkillRespec) {
        // DERIVED (never captured): TArray<FSkillRankId>, GuildRpcCodec::read_skill_ranks.
        const auto ranks = GuildRpcCodec::read_skill_ranks(data, call.parameters_pos + call.parameter_bits, call.parameters_pos);
        if (!ranks) {
            spdlog::warn("[Guild] {}'s {} ({} parameter bits) does not read as an array of skill rank ids", client_key, field_name(call.field), call.parameter_bits);
            report_error(client_key, GuildErrorType::FailedToCompleteSkillPurchase);
            return;
        }
        std::vector<uint64_t> ids;
        for (const auto& rank : *ranks) ids.push_back(rank.guid);
        change_skills(client_key, call.field == GuildRpcCodec::kServerRequestSkillPurchase, ids);
        return;
    }
    // The membership calls. The parameters are read from [parameters_pos, parameters_pos + parameter_bits): 15, 19, 21 and 33 have none (15, 21 and 33 are
    // captured with 0 parameter bits: INV pkt547, LEAVE pkt66, LEAVE pkt329), 31 is an FString, 16 and 32 an FGuid, 34 and 40 arrays (guild_rpc_codec.h).
    const auto end = call.parameters_pos + call.parameter_bits;
    const auto unreadable = [&] {
        spdlog::warn("[Guild] {}'s {} ({} parameter bits) does not read", client_key, field_name(call.field), call.parameter_bits);
        report_error(client_key, GuildErrorType::General);
    };
    switch (call.field) {
        case GuildRpcCodec::kServerInvitePlayerToGuild:
            if (const auto name = GuildRpcCodec::read_string(data, end, call.parameters_pos)) invite(client_key, *name);
            else unreadable();
            return;
        case GuildRpcCodec::kServerAcceptInviteToGuild: return accept(client_key);
        case GuildRpcCodec::kServerDeclineInviteToGuild: return decline(client_key);
        case GuildRpcCodec::kServerLeaveGuild: return leave(client_key);
        case GuildRpcCodec::kServerDisbandGuild: return disband(client_key, false, true);  // the window's Disband Guild button; no parameters
        case GuildRpcCodec::kServerGetUpdatedGuildData: return send_updated_data(client_key);
        case GuildRpcCodec::kServerKickPlayerFromGuild:
            if (const auto guid = GuildRpcCodec::read_guid(data, end, call.parameters_pos)) kick(client_key, *guid);
            else unreadable();
            return;
        case GuildRpcCodec::kServerAssignGuildLeader:
            if (const auto guid = GuildRpcCodec::read_guid(data, end, call.parameters_pos)) assign_leader(client_key, *guid);
            else unreadable();
            return;
        case GuildRpcCodec::kServerReassignMemberRanks:
            if (const auto changes = GuildRpcCodec::read_rank_changes(data, end, call.parameters_pos)) reassign_ranks(client_key, *changes);
            else unreadable();
            return;
        case GuildRpcCodec::kServerUpdateRankHierarchy:
            if (const auto ranks = GuildRpcCodec::read_rank_hierarchy(data, end, call.parameters_pos)) update_hierarchy(client_key, *ranks);
            else unreadable();
            return;
        default: break;
    }
    if (after_panel)
        spdlog::warn("[Guild] UNEXPECTED: guild component field {} ({}) arrived right after ClientOpenCreateGuildPanel ({} parameter bits: {}); the "
                     "derived index of ServerCreateGuild ({}) may be wrong", call.field, field_name(call.field), call.parameter_bits,
                     bits_text(data, bit_count, call.parameters_pos, call.parameter_bits), GuildRpcCodec::kServerCreateGuild);
    else
        spdlog::info("[Guild] {} has no rule here yet (stage 4)", field_name(call.field));
}

std::vector<std::pair<std::string, GuildCharacter>> GuildService::online_members(const GuildRecord& guild) {
    std::vector<std::pair<std::string, GuildCharacter>> out;
    for (const auto& record : guild.members) {
        const auto key = sink_.client_of(record.character_id);
        if (!key) continue;
        if (const auto who = sink_.character(*key)) out.emplace_back(*key, *who);
    }
    return out;
}

void GuildService::refresh(const GuildRecord& guild, const std::set<std::string>& whole) {
    for (const auto& [key, who] : online_members(guild)) {
        if (whole.count(who.id)) {
            replicate(key, who, true);
            continue;
        }
        if (!ensure_exported(key)) continue;
        GuildComponentState state;
        state.data = guild_data(who, guild);  // h4 alone: the name, the member's own entry and the alignment are already there
        sink_.send_guild_data(key, state);
    }
}

void GuildService::tell(const std::string& client_key, GuildRequestType type, const std::string& text) {
    if (!ensure_exported(client_key)) return;
    // bChatMessageOnly is false on every membership 9 (INV pkt439, pkt556, LEAVE pkt341 all carry false).
    sink_.send_component_rpc(client_key, GuildRpcCodec::kClientGuildRequestSucceeded, GuildRpcCodec::request_succeeded(type, text, false));
}

void GuildService::deny(const std::string& client_key, GuildRequestType type, const std::string& reason) {
    if (!ensure_exported(client_key)) return;
    sink_.send_component_rpc(client_key, GuildRpcCodec::kClientGuildRequestFailed, GuildRpcCodec::request_failed(type, reason));
}

IGuildSink::MemberCooldown GuildService::cooldown_of(const std::string& character_id) {
    return {character_id, sink_.now_unix() + catalog_.cooldown_seconds};
}

bool GuildService::commit(const GuildRecord& changed, const std::optional<IGuildSink::MemberCooldown>& cooldown) {
    // The registry changes only after the transaction commits (guild_registry.h).
    if (!sink_.store_membership(changed, cooldown)) return false;
    registry_.replace(changed);
    if (cooldown) registry_.set_cooldown(cooldown->character_id, cooldown->until);
    return true;
}

void GuildService::announce_leader(const GuildRecord& guild, const MemberRecord& leader) {
    for (const auto& [key, member] : online_members(guild))
        tell(key, GuildRequestType::AssignGuildLeader, member.id == leader.character_id ? kYouWerePromoted
                                                                                : fmt::format("{} was promoted to Guild Leader!", leader.name));  // tsv:246 PromotedToGuildLeader
}

void GuildService::invite(const std::string& client_key, const std::string& invitee_name) {
    const auto who = sink_.character(client_key);
    if (!who) return;
    const auto refuse = [&](GuildErrorType error, const std::string& why) {
        spdlog::info("[Guild] {} cannot invite \"{}\": {} ({})", who->name, aoc::anticheat::escape_log_text(invitee_name), why, guild_error_text(error));
        report_error(client_key, error);
    };
    const auto* guild = registry_.guild_of(who->id);
    if (!guild) return refuse(GuildErrorType::NotInAGuild, "it is in no guild");
    if (!rank_permits(*guild, who->id, kPermissionInvite)) {
        spdlog::info("[Guild] {} cannot invite \"{}\": its rank has no Invite right", who->name, aoc::anticheat::escape_log_text(invitee_name));
        return deny(client_key, GuildRequestType::InviteToGuild, kNoInvitePermission);
    }
    const auto target_key = sink_.client_by_name(invitee_name);
    const auto target = target_key ? sink_.character(*target_key) : std::nullopt;
    if (!target) return refuse(GuildErrorType::PlayerOffline, "no such player is online");
    if (target->id == who->id) {
        spdlog::info("[Guild] {} invites itself: ignored", who->name);
        return;
    }
    if (registry_.guild_of(target->id)) return refuse(GuildErrorType::AlreadyInAGuild, target->name + " is in a guild");
    if (invites_.count(target->id)) return refuse(GuildErrorType::InvitedToAnotherGuild, target->name + " holds an invitation");
    // Pending invitations count towards the capacity, like the party's (party_service.cpp: INFERRED).
    const auto pending = static_cast<size_t>(std::count_if(invites_.begin(), invites_.end(), [&](const auto& entry) { return entry.second.guild == guild->guid; }));
    if (guild->members.size() + pending >= guild->capacity)
        return refuse(GuildErrorType::MaxMemberCapacity, fmt::format("{} members and {} invitations of {}", guild->members.size(), pending, guild->capacity));
    if (const auto cooldown = registry_.cooldown_until(target->id); cooldown && *cooldown > sink_.now_unix())
        return refuse(GuildErrorType::InviteeOnGuildCooldown, target->name + " is on its guild cooldown");

    invites_[target->id] = {guild->guid, who->id, who->name, target->name, sink_.now_unix() + catalog_.invite_seconds};
    spdlog::info("[Guild] {} invites {} into \"{}\" ({} s)", who->name, target->name, guild->name, catalog_.invite_seconds);
    // The invitee gets 12 and 9 type 2 in this order (INV pkt439 holds both in one packet; the order within it is ours).
    if (ensure_exported(*target_key))
        sink_.send_component_rpc(*target_key, GuildRpcCodec::kClientInvitePlayerToGuild, GuildRpcCodec::invite("", who->name, guild->name));
    tell(*target_key, GuildRequestType::InviteToGuild, fmt::format("You have been invited to {} Guild by {}", guild->name, who->name));  // INV pkt439
    tell(client_key, GuildRequestType::InviteToGuild, fmt::format("{} was invited to the guild.", target->name));  // tsv:244 TargetInvitedToGuild
}

void GuildService::accept(const std::string& client_key) {
    const auto who = sink_.character(client_key);
    if (!who) return;
    const auto refuse = [&](GuildErrorType error, const std::string& why) {
        spdlog::info("[Guild] {} cannot accept the invitation: {} ({})", who->name, why, guild_error_text(error));
        report_error(client_key, error);
    };
    const auto pending = invites_.find(who->id);
    if (pending == invites_.end()) return refuse(GuildErrorType::InviteNotFound, "it holds none");
    const auto invite = pending->second;
    invites_.erase(pending);  // every refusal below but the store's drops it; a refused store puts it back
    if (registry_.guild_of(who->id)) return refuse(GuildErrorType::AlreadyInAGuild, "it is in a guild");
    const auto* guild = registry_.find(invite.guild);
    if (!guild) return refuse(GuildErrorType::GuildDoesNotExist, "the guild is gone");
    if (guild->members.size() >= guild->capacity) return refuse(GuildErrorType::MaxMemberCapacity, fmt::format("\"{}\" is full", guild->name));
    if (const auto cooldown = registry_.cooldown_until(who->id); cooldown && *cooldown > sink_.now_unix())
        return refuse(GuildErrorType::RequesterOnGuildCooldown, fmt::format("its cooldown ends at {}", *cooldown));
    if (guild->ranks.size() < 2) return refuse(GuildErrorType::InvalidGuildRank, "the guild has no rank below the leader's");

    auto changed = *guild;
    // The joiner takes the lowest rank (derived: the last of the hierarchy; INV's accepter QiyanaSupport is not shown with a rank in the capture's first update).
    changed.members.push_back({who->id, who->name, who->class_name, who->level, static_cast<uint8_t>(changed.ranks.size() - 1), sink_.now_unix()});
    if (!commit(changed, std::nullopt)) {
        invites_[who->id] = invite;  // nothing committed: the invitation stands, to be accepted again or to run out
        return refuse(GuildErrorType::General, "the database refused it");
    }
    spdlog::info("[Guild] {} joins \"{}\" ({} members)", who->name, changed.name, changed.members.size());
    // The joiner gets INV pkt556's "<name> has joined <guild> Guild!" (captured); the other online members the locres bystander line (derived, tsv:240).
    for (const auto& [key, member] : online_members(changed))
        tell(key, GuildRequestType::AcceptGuildInvite,
             member.id == who->id ? fmt::format("{} has joined {} Guild!", who->name, changed.name)
                                  : fmt::format("{} joined the guild!", who->name));  // tsv:240 MemberJoinedGuild
    refresh(changed, {who->id});  // the joiner gets the whole guild (INV pkt557-562), the others h4 with the new member
}

void GuildService::decline(const std::string& client_key) {
    const auto who = sink_.character(client_key);
    if (!who) return;
    const auto pending = invites_.find(who->id);
    if (pending == invites_.end()) {
        spdlog::info("[Guild] {} declines an invitation it does not hold: ignored", who->name);
        return;
    }
    const auto invite = pending->second;
    invites_.erase(pending);
    spdlog::info("[Guild] {} declines the invitation of {}", who->name, invite.inviter_name);
    if (const auto key = sink_.client_of(invite.inviter_id)) tell(*key, GuildRequestType::DeclineGuildInvite, fmt::format("{} declined guild invite.", who->name));  // tsv:241 TargetDeclinedInvite
}

void GuildService::tick() {
    if (invites_.empty() && replicated_cooldowns_.empty()) return;
    const auto now = sink_.now_unix();
    for (auto it = invites_.begin(); it != invites_.end();) {
        if (it->second.expires > now) {
            ++it;
            continue;
        }
        const auto invitee = it->first;
        const auto invite = it->second;
        it = invites_.erase(it);
        spdlog::info("[Guild] the invitation of {} by {} ran out", invite.invitee_name, invite.inviter_name);
        // 8 with GuildInviteExpired to both sides; field 10 ClientGuildRequestTimeout is not used: its field header (SerializeInt(10, 42) against 43)
        // is unproven (guild_rpc_codec.h).
        for (const auto& id : {invitee, invite.inviter_id})
            if (const auto key = sink_.client_of(id)) deny(*key, GuildRequestType::InviteToGuild, kInviteExpired);
    }
    // #1922: UIntrepidGuildComponent::GuildCooldown (h22) is not RepNotify and ticks upward once expired
    // if left non-zero. Push h22 = 0 with cleared GuildData (triggering OnRep_GuildData) as soon as it elapses.
    for (auto it = replicated_cooldowns_.begin(); it != replicated_cooldowns_.end();) {
        if (it->second > now) {
            ++it;
            continue;
        }
        const std::string client_key = it->first;
        const auto who = sink_.character(client_key);
        if (!who || registry_.guild_of(who->id)) {
            it = replicated_cooldowns_.erase(it);
            continue;
        }
        if (ensure_exported(client_key) &&
            sink_.send_state(client_key, cleared_state(std::nullopt, true), alignments(client_key, who->id))) {
            spdlog::info("[Guild] {}'s guild leave cooldown elapsed: cleared h22 on wire", who->name);
            it = replicated_cooldowns_.erase(it);
        } else {
            ++it;
        }
    }
}

void GuildService::leave(const std::string& client_key) {
    const auto who = sink_.character(client_key);
    if (!who) return;
    const auto* found = registry_.guild_of(who->id);
    if (!found) {
        spdlog::info("[Guild] {} leaves, but is in no guild", who->name);
        return report_error(client_key, GuildErrorType::NotInAGuild);
    }
    if (found->members.size() <= 1) return disband(client_key, true);  // the last member: the guild goes, with the bank guard
    auto changed = *found;
    const bool was_leader = changed.leader == who->id || find_member(changed, who->id)->rank_index == kLeaderRank;
    changed.members.erase(std::remove_if(changed.members.begin(), changed.members.end(), [&](const MemberRecord& m) { return m.character_id == who->id; }),
                          changed.members.end());
    const MemberRecord* heir = was_leader ? &promote_next_highest(changed) : nullptr;
    const auto cooldown = cooldown_of(who->id);
    if (!commit(changed, cooldown)) {
        spdlog::warn("[Guild] {}'s leaving \"{}\" was not stored", who->name, changed.name);
        return report_error(client_key, GuildErrorType::General);
    }
    sink_.member_left_guild(who->id, changed.guid);
    spdlog::info("[Guild] {} leaves \"{}\" ({} members left), its cooldown ends {}{}", who->name, changed.name, changed.members.size(), utc_text(cooldown.until),
                 heir ? fmt::format("; {} is the leader now", heir->name) : std::string{});
    // LEAVE pkt341: 9 type 5 "You left the guild!", then the cleared state with the cooldown.
    tell(client_key, GuildRequestType::LeaveGuild, kYouLeft);
    replicate(client_key, *who, true);
    for (const auto& [key, member] : online_members(changed))
        tell(key, GuildRequestType::LeaveGuild, fmt::format("{} left the guild!", who->name));  // tsv:239 SourcePlayerLeftGuild
    if (heir) announce_leader(changed, *heir);
    refresh(changed, heir ? std::set<std::string>{heir->character_id} : std::set<std::string>{});
}

void GuildService::character_deleted(const std::string& character_id) {
    invites_.erase(character_id);  // an invitation the character held; the ones it sent stand (they are the guild's)
    const auto* found = registry_.guild_of(character_id);
    if (!found) return;
    // The database has dropped the member row by `on delete cascade` (guild.members.character_id), the leader column by `on delete set null`, and
    // GuildStore::save_membership would insert the member again (23503), so the registry loses it here and no store call undoes the cascade (only the last member's guild is deleted below).
    auto changed = *found;
    const auto gone = *find_member(changed, character_id);
    changed.members.erase(std::remove_if(changed.members.begin(), changed.members.end(), [&](const MemberRecord& m) { return m.character_id == character_id; }),
                          changed.members.end());
    if (changed.members.empty()) {
        // DECIDED: the last member's guild is deleted (the character is gone, so nobody can reach its bank or storage; a memberless row would only
        // keep the name). A refused delete is logged and the registry drops the guild anyway; the row then stays until someone removes it.
        if (!sink_.store_disband(changed.guid, std::nullopt)) spdlog::warn("[Guild] The memberless guild \"{}\" ({}) could not be deleted from the database", changed.name, guid_text(changed.guid));
        registry_.remove(changed.guid);
        for (auto it = invites_.begin(); it != invites_.end();) it = it->second.guild == changed.guid ? invites_.erase(it) : std::next(it);
        spdlog::info("[Guild] {}, the last member of \"{}\" ({}), was deleted: the guild is deleted", gone.name, changed.name, guid_text(changed.guid));
        return;
    }
    const bool was_leader = changed.leader == character_id || gone.rank_index == kLeaderRank;
    const MemberRecord* heir = was_leader ? &promote_next_highest(changed) : nullptr;
    // A new leader is stored (the database holds a null leader and the old ranks now); a failed store still takes the deletion into the registry.
    if (!heir) registry_.replace(changed);
    else if (!commit(changed, std::nullopt)) {
        spdlog::warn("[Guild] The new leader of \"{}\" ({}) was not stored; the next membership change stores it", changed.name, heir->name);
        registry_.replace(changed);
    }
    spdlog::info("[Guild] {} of \"{}\" was deleted ({} members left){}", gone.name, changed.name, changed.members.size(),
                 heir ? fmt::format("; {} is the leader now", heir->name) : std::string{});
    for (const auto& [key, member] : online_members(changed))
        tell(key, GuildRequestType::LeaveGuild, fmt::format("{} left the guild!", gone.name));  // tsv:239 SourcePlayerLeftGuild
    if (heir) announce_leader(changed, *heir);
    refresh(changed, heir ? std::set<std::string>{heir->character_id} : std::set<std::string>{});
}

void GuildService::kick(const std::string& client_key, const Guid& target_guid) {
    const auto who = sink_.character(client_key);
    if (!who) return;
    const auto* found = registry_.guild_of(who->id);
    if (!found) return report_error(client_key, GuildErrorType::NotInAGuild);
    if (!rank_permits(*found, who->id, kPermissionKick)) {
        spdlog::info("[Guild] {} cannot kick: its rank has no Kick right", who->name);
        return deny(client_key, GuildRequestType::KickFromGuild, kNoKickPermission);
    }
    const auto* target = find_member(*found, target_guid);
    if (!target) {
        spdlog::info("[Guild] {} kicks a guid that is no member of \"{}\"", who->name, found->name);
        return report_error(client_key, GuildErrorType::General);
    }
    if (target->character_id == who->id) {
        spdlog::info("[Guild] {} kicks itself: ignored", who->name);
        return;
    }
    // The target's rank must be below the actor's: a larger index (rank 0 is the leader's). DECIDED; no source says who may kick whom.
    if (target->rank_index <= find_member(*found, who->id)->rank_index) {
        spdlog::info("[Guild] {} cannot kick {}: that rank is not below its own", who->name, target->name);
        return deny(client_key, GuildRequestType::KickFromGuild, kNoKickPermission);
    }
    const auto kicked = *target;
    auto changed = *found;
    changed.members.erase(std::remove_if(changed.members.begin(), changed.members.end(), [&](const MemberRecord& m) { return m.character_id == kicked.character_id; }),
                          changed.members.end());
    // The same cooldown as a leave (DECIDED: no source says a kick has none).
    const auto cooldown = cooldown_of(kicked.character_id);
    if (!commit(changed, cooldown)) {
        spdlog::warn("[Guild] {}'s kick of {} was not stored", who->name, kicked.name);
        return report_error(client_key, GuildErrorType::General);
    }
    sink_.member_left_guild(kicked.character_id, changed.guid);
    spdlog::info("[Guild] {} kicks {} from \"{}\", its cooldown ends {}", who->name, kicked.name, changed.name, utc_text(cooldown.until));
    if (const auto key = sink_.client_of(kicked.character_id)) {
        if (const auto gone = sink_.character(*key)) {
            tell(*key, GuildRequestType::KickFromGuild, kYouWereKicked);
            replicate(*key, *gone, true);
        }
    }
    for (const auto& [key, member] : online_members(changed)) tell(key, GuildRequestType::KickFromGuild, fmt::format("{} was kicked from the guild!", kicked.name));  // tsv:245 KickFromGuild
    refresh(changed, {});
}

void GuildService::assign_leader(const std::string& client_key, const Guid& target_guid) {
    const auto who = sink_.character(client_key);
    if (!who) return;
    const auto* found = registry_.guild_of(who->id);
    if (!found) return report_error(client_key, GuildErrorType::NotInAGuild);
    if (found->leader != who->id) {
        spdlog::info("[Guild] {} assigns a leader but is not the leader of \"{}\"", who->name, found->name);
        return report_error(client_key, GuildErrorType::InvalidGuildRank);  // DECIDED: the nearest kind; no text exists for it
    }
    const auto* target = find_member(*found, target_guid);
    if (!target) {
        spdlog::info("[Guild] {} hands the lead to a guid that is no member of \"{}\"", who->name, found->name);
        return report_error(client_key, GuildErrorType::General);
    }
    if (target->character_id == who->id) {
        spdlog::info("[Guild] {} hands the lead to itself: ignored", who->name);
        return;
    }
    auto changed = *found;
    // The old and the new leader swap ranks (DECIDED, derived: the old leader takes the new leader's rank, so the hierarchy keeps one rank 0).
    MemberRecord* old_leader = nullptr;
    MemberRecord* heir = nullptr;
    for (auto& member : changed.members) {
        if (member.character_id == who->id) old_leader = &member;
        if (member.character_id == target->character_id) heir = &member;
    }
    std::swap(old_leader->rank_index, heir->rank_index);
    changed.leader = heir->character_id;
    if (!commit(changed, std::nullopt)) {
        spdlog::warn("[Guild] {}'s hand-over to {} was not stored", who->name, heir->name);
        return report_error(client_key, GuildErrorType::General);
    }
    spdlog::info("[Guild] {} hands the lead of \"{}\" to {}", who->name, changed.name, heir->name);
    announce_leader(changed, *heir);
    refresh(changed, {who->id, heir->character_id});
}

void GuildService::reassign_ranks(const std::string& client_key, const std::vector<aoc::protocol::emit::GuildRankChange>& changes) {
    const auto who = sink_.character(client_key);
    if (!who) return;
    const auto* found = registry_.guild_of(who->id);
    if (!found) return report_error(client_key, GuildErrorType::NotInAGuild);
    // The guild window hands the lead over through this call, never through 16: Edit Member lists the ranks from the
    // actor's own down (UGuildMenu::HandleEditMember protocol-ref drops the ranks above it), so the leader is offered
    // rank 0, and HandleEditMemberConfirmed (protocol-ref) sends the pick as one change of 34. One member to rank 0 is
    // therefore the hand-over, under 16's rule; rank 0 among several changes stays refused below.
    if (changes.size() == 1 && changes[0].new_rank == 0) return assign_leader(client_key, changes[0].member);
    const auto refuse = [&](const std::string& why) {
        spdlog::info("[Guild] {} cannot reassign ranks: {}", who->name, why);
        report_error(client_key, GuildErrorType::InvalidGuildRank);
    };
    if (!rank_permits(*found, who->id, kPermissionAssignMemberRanks)) return refuse("its rank has no AssignMemberRanks right");
    if (changes.empty()) {
        spdlog::info("[Guild] {} reassigns no ranks: ignored", who->name);
        return;
    }
    const auto actor = find_member(*found, who->id)->rank_index;
    auto changed = *found;
    std::set<std::string> moved;
    // All or nothing: every target and every new rank must be strictly below the actor (a larger index; rank 0 is never a target's or a new rank).
    for (const auto& change : changes) {
        const auto* target = find_member(*found, change.member);
        if (!target) return refuse("a target is no member");
        if (target->rank_index <= actor) return refuse(fmt::format("{} holds a rank not below its own", target->name));
        if (change.new_rank <= actor || change.new_rank >= found->ranks.size()) return refuse(fmt::format("rank {} is not one below its own", change.new_rank));
        for (auto& member : changed.members)
            if (member.character_id == target->character_id) member.rank_index = change.new_rank;
    }
    for (size_t i = 0; i < changed.members.size(); ++i)
        if (changed.members[i].rank_index != found->members[i].rank_index) moved.insert(changed.members[i].character_id);
    if (moved.empty()) {
        spdlog::info("[Guild] {}'s rank changes change nothing", who->name);
        return;
    }
    if (!commit(changed, std::nullopt)) {
        spdlog::warn("[Guild] {}'s rank changes in \"{}\" were not stored", who->name, changed.name);
        return report_error(client_key, GuildErrorType::General);
    }
    spdlog::info("[Guild] {} changes the ranks of {} member(s) of \"{}\"", who->name, moved.size(), changed.name);
    tell(client_key, GuildRequestType::MemberRankUpdated, "");
    refresh(changed, moved);
}

void GuildService::update_hierarchy(const std::string& client_key, const std::vector<GuildRank>& ranks) {
    const auto who = sink_.character(client_key);
    if (!who) return;
    const auto* found = registry_.guild_of(who->id);
    if (!found) return report_error(client_key, GuildErrorType::NotInAGuild);
    const auto refuse = [&](const std::string& why) {
        spdlog::info("[Guild] {} cannot change the rank hierarchy: {}", who->name, why);
        report_error(client_key, GuildErrorType::InvalidHierarchy);
    };
    if (!rank_permits(*found, who->id, kPermissionManageRanks)) return refuse("its rank has no ManageGuildRanks right");
    // Rank 0 and a lowest rank below it (a joiner and a member past the end land on the last rank, which must not be the leader's); guild.ranks and
    // the rank_index column hold 0..254, so at most 255 ranks (schema.h, migration 38: `rank_index smallint ... check (rank_index between 0 and 254)`).
    if (ranks.size() < 2 || ranks.size() > 255) return refuse(fmt::format("{} ranks", ranks.size()));
    const auto all_flags = std::all_of(ranks[0].permissions.begin(), ranks[0].permissions.end(), [](bool flag) { return flag; });
    if (!all_flags) return refuse("rank 0 would lose a right");  // DECIDED: "Guild Leader (all 35 flags)", design/guilds.json
    const auto actor = find_member(*found, who->id)->rank_index;
    // Each stored rank's new place (#1555): a member keeps the rank it holds wherever that rank moved; the members of a deleted rank, and a stored
    // index past the stored list, take the lowest rank (InvalidRankAction SetToLowestRank, docs/guilds.md "Design data").
    const auto moves = rank_moves(found->ranks, ranks);
    if (!found->ranks.empty() && moves[kLeaderRank] != std::optional<size_t>(kLeaderRank)) return refuse("the leader's rank would leave rank 0");  // DECIDED
    std::vector<std::optional<size_t>> origin(ranks.size());  // the stored rank each new rank was, none for a new rank
    for (size_t i = 0; i < moves.size(); ++i)
        if (moves[i]) origin[*moves[i]] = i;
    auto changed = *found;
    changed.ranks = ranks;
    std::set<std::string> moved;       // members whose rank was deleted: they land on the lowest rank
    std::set<std::string> renumbered;  // these and the members whose rank stands at a new index: their own entry (RankIndex) goes again
    for (auto& member : changed.members) {
        const auto to = member.rank_index < moves.size() ? moves[member.rank_index] : std::nullopt;
        if (!to) moved.insert(member.character_id);
        const auto index = static_cast<uint8_t>(to ? *to : ranks.size() - 1);
        if (!to || index != member.rank_index) renumbered.insert(member.character_id);
        member.rank_index = index;
    }
    // A permission bit that differs from the same rank as stored (a new rank counts against none) needs bManageGuildRankPermissions (flag 11);
    // flag 10 alone covers names and the order/number of ranks, so a moved rank is no change of bits. DECIDED, from the flags' names.
    const std::array<bool, kPermissionCount> none{};
    const auto changes_bits = [&](size_t i) { return ranks[i].permissions != (origin[i] ? found->ranks[*origin[i]].permissions : none); };
    bool permissions_change = false;
    for (size_t i = 0; i < ranks.size(); ++i) permissions_change = permissions_change || changes_bits(i);
    if (permissions_change && !rank_permits(*found, who->id, kPermissionManageRankPermissions)) return refuse("its rank has no ManageGuildRankPermissions right");
    if (actor > 0) {
        // The actor's own rank and those above stay as they are, and a rank is left below it (else SetToLowestRank would lift the members up to the actor's).
        if (ranks.size() <= static_cast<size_t>(actor) + 1) return refuse("no rank would be left below its own");
        for (size_t i = 0; i <= actor; ++i)
            if (!(ranks[i] == found->ranks[i])) return refuse(fmt::format("rank {} is not below its own", i));
        // Moving members onto the last rank is assigning ranks: flag 12 (bAssignMemberRanks), as for 34.
        if (!moved.empty() && !rank_permits(*found, who->id, kPermissionAssignMemberRanks)) return refuse("it moves members without the AssignMemberRanks right");
        // A rank below the actor's may not gain a right the actor's own rank lacks: checked for the ranks whose bits change, and for the last rank when
        // members land on it. A rank left alone keeps what an earlier (leader's) edit gave it.
        for (size_t i = actor + 1; i < ranks.size(); ++i) {
            if (!changes_bits(i) && !(i + 1 == ranks.size() && !moved.empty())) continue;
            for (size_t flag = 0; flag < kPermissionCount; ++flag)
                if (ranks[i].permissions[flag] && !found->ranks[actor].permissions[flag])
                    return refuse(fmt::format("rank {} would hold right {}, which its own rank lacks", i, flag));
        }
    }
    if (!commit(changed, std::nullopt)) {
        spdlog::warn("[Guild] {}'s new hierarchy of \"{}\" was not stored", who->name, changed.name);
        return report_error(client_key, GuildErrorType::General);
    }
    spdlog::info("[Guild] {} sets the hierarchy of \"{}\" to {} ranks ({} member(s) moved to the lowest rank, {} keep theirs at a new place)", who->name,
                 changed.name, ranks.size(), moved.size(), renumbered.size() - moved.size());
    tell(client_key, GuildRequestType::RankHierarchyUpdated, "");
    refresh(changed, renumbered);
}

void GuildService::send_updated_data(const std::string& client_key) {
    const auto who = sink_.character(client_key);
    const auto* guild = who ? registry_.guild_of(who->id) : nullptr;
    if (!guild) {
        // #1922: Opening the guild panel after a replicated cooldown expired also clears stale h22 immediately.
        if (who) {
            if (const auto it = replicated_cooldowns_.find(client_key);
                it != replicated_cooldowns_.end() && it->second <= sink_.now_unix() && ensure_exported(client_key)) {
                if (sink_.send_state(client_key, cleared_state(std::nullopt, true), alignments(client_key, who->id)))
                    replicated_cooldowns_.erase(it);
            }
        }
        return;
    }
    if (!ensure_exported(client_key)) return;
    GuildComponentState state;
        // Retail showed no answer to this call (docs/guilds.md), where the RepLayout sent nothing for an unchanged guild. We do not diff: every call
    // answers with a full h4 (the whole member list, with the online flags refreshed), the cost of each guild-window open.
    state.data = guild_data(*who, *guild);
    sink_.send_guild_data(client_key, state);
}

bool GuildService::grant_experience(const std::string& client_key, uint64_t amount, const std::string& source) {
    const auto who = sink_.character(client_key);
    if (!who || amount == 0) return false;
    const auto* found = registry_.guild_of(who->id);
    if (!found) return false;
    auto* guild = registry_.edit(found->guid);
    const auto outcome = add_experience(catalog_, *guild, amount);
    sink_.queue_progress(*guild);
    spdlog::info("[Guild] \"{}\" earns {} XP from {} ({}): level {}{}, {} XP in total, {}+{} skill points", guild->name, amount, source,
                 who->name, guild->level, outcome.leveled() ? fmt::format(" (up from {})", outcome.from_level) : std::string{}, guild->xp,
                 guild->skill_points_guild, guild->skill_points_utility);
    refresh(*guild, {});
    // The earner's line, before a level-up's: best effort, the grant stands whatever becomes of it.
    if (experience_line_ && !sink_.send_callout(client_key, experience_callout(guild->name, amount)))
        spdlog::info("[Guild] {} was not told of the {} guild XP: its callout could not be sent", who->name, amount);
    if (outcome.leveled()) {
        // 16 NotifyLevelUp. ASSUMED: the text and the chat-only flag (no capture shows this request type).
        const auto text = fmt::format("{} Guild has reached level {}!", guild->name, guild->level);
        for (const auto& record : guild->members)
            if (const auto key = sink_.client_of(record.character_id); key && ensure_exported(*key))
                sink_.send_component_rpc(*key, GuildRpcCodec::kClientGuildRequestSucceeded,
                                         GuildRpcCodec::request_succeeded(GuildRequestType::NotifyLevelUp, text, true));
    }
    return true;
}

size_t GuildService::correct_levels() {
    size_t corrected = 0;
    for (const auto& guid : registry_.guids()) {
        auto* guild = registry_.edit(guid);
        auto changed = *guild;
        const auto correction = correct_level(catalog_, changed);
        if (!correction) continue;
        std::string ranks;
        for (const auto rank : correction->refunded) {
            const auto found = catalog_.find_rank(rank);
            ranks += fmt::format("{}{} rank {}", ranks.empty() ? "" : ", ", found ? found->node->name : "?", found ? found->index + 1 : 0);
        }
        if (!sink_.store_skills(changed)) {
            spdlog::warn("[Guild] \"{}\" stays at level {} ({} XP): its correction to level {} could not be stored", guild->name, guild->level, guild->xp,
                         changed.level);
            continue;
        }
        *guild = changed;
        ++corrected;
        spdlog::info("[Guild] \"{}\" is set down from level {} to {} (#1786): {} XP toward the next level on the old table is {} XP in total; ranks given "
                     "back: {}; {}+{} skill points, capacity {}{}",
                     changed.name, correction->from_level, changed.level, correction->from_xp, changed.xp, ranks.empty() ? "none" : ranks,
                     changed.skill_points_guild, changed.skill_points_utility, changed.capacity,
                     correction->short_of_points ? "; its ranks still cost more than its points" : "");
    }
    return corrected;
}

aoc::protocol::emit::Callout GuildService::experience_callout(const std::string& guild_name, uint64_t amount) {
    aoc::protocol::emit::Callout callout;
    callout.localized_table = kExperienceTable;
    callout.localized_key = kExperienceKey;
    callout.format_args = {{"GuildName", guild_name}, {"ExpAmount", std::to_string(amount)}};
    callout.type = 0;            // ECalloutType::None, the node line's: the chat only
    callout.chat_category = 48;  // the node line's category (INFERRED for the guild line)
    return callout;
}

void GuildService::change_skills(const std::string& client_key, bool purchase, const std::vector<uint64_t>& ranks) {
    const auto who = sink_.character(client_key);
    if (!who) return;
    const char* what = purchase ? "buys" : "gives back";
    const auto refuse = [&](GuildErrorType error, const std::string& why) {
        spdlog::info("[Guild] {} cannot change the guild skills ({} {} ranks): {}", who->name, what, ranks.size(), why);
        report_error(client_key, error);
    };
    const auto* found = registry_.guild_of(who->id);
    if (!found) return refuse(GuildErrorType::NotInAGuild, "it is in no guild");
    const auto member = std::find_if(found->members.begin(), found->members.end(), [&](const MemberRecord& m) { return m.character_id == who->id; });
    // bAllocateGuildSkillPoints is flag 31 of the rank's FGuildPermissionsSettings (guild_types.h). ASSUMED to be what a purchase asks for.
    constexpr size_t kAllocateGuildSkillPoints = 31;
    if (member == found->members.end() || member->rank_index >= found->ranks.size() || !found->ranks[member->rank_index].permissions[kAllocateGuildSkillPoints])
        return refuse(GuildErrorType::FailedToCompleteSkillPurchase, "its rank may not allocate guild skill points");
    auto changed = *found;
    const auto error = purchase ? purchase_ranks(catalog_, changed, ranks) : refund_ranks(catalog_, changed, ranks);
    if (error != GuildErrorType::None) return refuse(error, "the rules refuse it (a rank not the node's next, not held, not affordable, or its requirements)");
    // The registry changes only after the transaction commits; the batched writer's pending snapshot of this guild goes with it (store_skills).
    if (!sink_.store_skills(changed)) return refuse(GuildErrorType::FailedToCompleteSkillPurchase, "the database refused it");
    *registry_.edit(found->guid) = changed;
    spdlog::info("[Guild] {} {} {} skill rank(s) of \"{}\": {}+{} skill points left, capacity {}", who->name, purchase ? "bought" : "gave back", ranks.size(),
                 changed.name, changed.skill_points_guild, changed.skill_points_utility, changed.capacity);
    refresh(changed, {});
}

std::string GuildService::respec(const std::string& guild_name, const std::string& by) {
    const auto* found = registry_.named(guild_name);
    if (!found) return fmt::format("No guild is named \"{}\"", guild_name);
    auto changed = *found;
    const auto given = refund_all(catalog_, changed);
    const auto kept = changed.skill_ranks.size();
    if (given.empty()) return fmt::format("\"{}\" holds no rank that can be given back ({} kept)", changed.name, kept);
    // The registry changes only after the transaction commits, as for a purchase (change_skills).
    if (!sink_.store_skills(changed)) return fmt::format("\"{}\" is unchanged: the database refused the respec", changed.name);
    *registry_.edit(found->guid) = changed;
    spdlog::info("[Guild] {} respecs \"{}\" with !guildrespec: {} rank(s) given back, {} kept; {}+{} skill points, capacity {}", by, changed.name,
                 given.size(), kept, changed.skill_points_guild, changed.skill_points_utility, changed.capacity);
    refresh(changed, {});
    return fmt::format("\"{}\": {} rank(s) given back{}; {} Guild + {} Utility skill points free, capacity {}", changed.name, given.size(),
                       kept ? fmt::format(", {} capacity rank(s) kept for its members", kept) : std::string{}, changed.skill_points_guild,
                       changed.skill_points_utility, changed.capacity);
}

void GuildService::command(const std::string& client_key, const std::vector<std::string>& words) {
    constexpr const char* usage = "Usage: !guild create <name> | info | disband | xp <n>";
    if (words.empty()) return sink_.reply(client_key, usage);
    const auto verb = lowered(words[0]);
    if (verb == "info") return info(client_key);
    if (verb == "disband") return disband(client_key);
    if (verb == "xp") {
        uint64_t amount = 0;
        const auto& digits = words.size() == 2 ? words[1] : std::string{};
        const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), amount);
        if (digits.empty() || error != std::errc{} || end != digits.data() + digits.size() || amount == 0 || amount > 100000000)
            return sink_.reply(client_key, "Usage: !guild xp <1 to 100000000>");
        if (!grant_experience(client_key, amount, "!guild xp")) return sink_.reply(client_key, "You are not in a guild");
        const auto who = sink_.character(client_key);
        const auto* guild = who ? registry_.guild_of(who->id) : nullptr;
        if (guild)
            sink_.reply(client_key, fmt::format("Guild \"{}\": +{} XP, level {}, {} of {} XP for level {}, {}+{} skill points", guild->name, amount,
                                                guild->level, guild->xp, catalog_.experience_to_reach(guild->level + 1), guild->level + 1,
                                                guild->skill_points_guild, guild->skill_points_utility));
        return;
    }
    if (verb != "create") return sink_.reply(client_key, usage);
    std::string name;
    for (size_t i = 1; i < words.size(); ++i) name += (name.empty() ? "" : " ") + words[i];
    const auto error = create(client_key, name, false);
    sink_.reply(client_key, error == GuildErrorType::None ? fmt::format("Guild \"{}\" is founded: look at the guild window and your nameplate; !guild disband undoes it", name)
                                                           : fmt::format("No guild: {}", guild_error_text(error)));
}

}  // namespace aoc::guilds
