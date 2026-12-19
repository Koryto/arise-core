#include "features/guilds/storage/guild_store.h"

#include "features/players/storage/playtime_store.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/guid_hex.h"

#include <map>

namespace aoc::storage::pg {

using aoc::guilds::GuildRecord;
using aoc::protocol::emit::CharacterGuidCodec;
using aoc::protocol::emit::GuidHex;

namespace {
aoc::guilds::Guid guid_of(const std::string& text) {
    const auto guid = CharacterGuidCodec::parse(text);
    if (!guid) throw DatabaseError("guild.guilds: a guid that is not 32 hex digits: " + text);
    return *guid;
}

/// `values` as a Postgres array literal of numbers, `value` the number of one element.
template <typename T, typename F>
std::string number_array(const std::vector<T>& values, F value) {
    std::string out = "{";
    for (size_t i = 0; i < values.size(); ++i) out += (i ? "," : "") + std::to_string(value(values[i]));
    return out + "}";
}

/// The guild's leader (NULL for none), its ranks' names and permission masks, and its members' ids, ranks and join times: the arguments guild.membership_save takes after the
/// guid, and guild.guild_create after the skill ranks (migration 160). A rank name is the client's text, so the text arrays quote and escape every element.
Parameters membership_of(const GuildRecord& guild) {
    std::vector<std::string> names, characters;
    for (const auto& rank : guild.ranks) names.push_back(rank.name);
    for (const auto& member : guild.members) characters.push_back(member.character_id);
    return {guild.leader.empty() ? Parameter{} : Parameter{guild.leader}, PlaytimeStore::array_literal(names),
            number_array(guild.ranks, [](const auto& rank) { return aoc::guilds::permission_mask(rank.permissions); }), PlaytimeStore::array_literal(characters),
            number_array(guild.members, [](const auto& member) { return static_cast<int>(member.rank_index); }),
            number_array(guild.members, [](const auto& member) { return member.joined_at; })};
}

}  // namespace

aoc::guilds::GuildSnapshot GuildStore::load_all() {
    auto session = database_.session();
    aoc::guilds::GuildSnapshot out;
    std::map<std::string, size_t> at;  // guid text -> index in out.guilds
    const auto guilds = session.exec("select * from guild.guilds_all()");
    for (int row = 0; row < guilds.rows(); ++row) {
        GuildRecord guild;
        guild.guid = guid_of(guilds.text(row, 0));
        guild.name = guilds.text(row, 1);
        guild.level = static_cast<uint8_t>(guilds.integer(row, 2));
        guild.xp = static_cast<uint32_t>(guilds.integer(row, 3));
        guild.capacity = static_cast<uint16_t>(guilds.integer(row, 4));
        guild.skill_points_guild = static_cast<uint32_t>(guilds.integer(row, 5));
        guild.skill_points_utility = static_cast<uint32_t>(guilds.integer(row, 6));
        guild.created_at = guilds.integer(row, 7);
        guild.leader = guilds.text(row, 8);
        at[guilds.text(row, 0)] = out.guilds.size();
        out.guilds.push_back(std::move(guild));
    }
    const auto ranks = session.exec("select * from guild.ranks_all()");
    for (int row = 0; row < ranks.rows(); ++row) {
        const auto it = at.find(ranks.text(row, 0));
        if (it == at.end()) continue;
        auto& rank_list = out.guilds[it->second].ranks;
        // The rank list is dense from 0 (the wire sends an array and a member names its rank by position).
        if (ranks.integer(row, 1) != static_cast<int64_t>(rank_list.size()))
            throw DatabaseError("guild.ranks: the ranks of " + ranks.text(row, 0) + " are not numbered 0, 1, 2...");
        rank_list.push_back({ranks.text(row, 2), aoc::guilds::permission_flags(ranks.integer(row, 3))});
    }
    const auto purchased = session.exec("select * from guild.skill_ranks_all()");
    for (int row = 0; row < purchased.rows(); ++row)
        if (const auto it = at.find(purchased.text(row, 0)); it != at.end())
            out.guilds[it->second].skill_ranks.push_back(purchased.identifier(row, 1));
    const auto members = session.exec("select * from guild.members_all()");
    for (int row = 0; row < members.rows(); ++row) {
        const auto it = at.find(members.text(row, 0));
        if (it == at.end()) continue;
        aoc::guilds::MemberRecord member;
        member.character_id = members.text(row, 1);
        member.name = members.text(row, 2);
        member.class_name = members.text(row, 3);
        member.level = static_cast<uint8_t>(std::min<int64_t>(members.integer(row, 4), 255));
        member.rank_index = static_cast<uint8_t>(members.integer(row, 5));
        member.joined_at = members.integer(row, 6);
        member.last_online = members.integer(row, 7);
        out.guilds[it->second].members.push_back(std::move(member));
    }
    const auto cooldowns = session.exec("select * from guild.cooldowns_all()");
    for (int row = 0; row < cooldowns.rows(); ++row) out.cooldowns[cooldowns.text(row, 0)] = cooldowns.integer(row, 1);
    return out;
}

void GuildStore::create(Session& session, const GuildRecord& guild) {
    Parameters values{GuidHex::format(guild.guid), guild.name, std::to_string(guild.level), std::to_string(guild.xp), std::to_string(guild.capacity),
                      std::to_string(guild.skill_points_guild), std::to_string(guild.skill_points_utility), std::to_string(guild.created_at),
                      number_array(guild.skill_ranks, [](uint64_t rank) { return rank; })};
    for (auto& value : membership_of(guild)) values.push_back(std::move(value));
    session.exec("select guild.guild_create($1, $2, $3::smallint, $4::bigint, $5::integer, $6::integer, $7::integer, $8::bigint, $9::numeric[], $10,"
                 " $11::text[], $12::bigint[], $13::text[], $14::smallint[], $15::bigint[])",
                 values);
}

bool GuildStore::disband(Session& session, const aoc::guilds::Guid& guid) {
    return session.exec("select guild.guild_disband($1)", {GuidHex::format(guid)}).boolean(0, 0);
}

void GuildStore::save_membership(Session& session, const GuildRecord& guild) {
    Parameters values{GuidHex::format(guild.guid)};
    for (auto& value : membership_of(guild)) values.push_back(std::move(value));
    session.exec("select guild.membership_save($1, $2, $3::text[], $4::bigint[], $5::text[], $6::smallint[], $7::bigint[])", values);
}

void GuildStore::set_cooldown(Session& session, const std::string& character_id, int64_t until) {
    session.exec("select guild.cooldown_set($1, $2::bigint)", {character_id, std::to_string(until)});
}

}  // namespace aoc::storage::pg
