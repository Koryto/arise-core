#pragma once
// A guild as the server stores and caches it (migration 38, docs/guilds.md "Storage"): what the tables hold, before it is turned into
// the client's FGuildData (guild_types.h) by GuildService. Plain values, no database and no network.
#include "features/guilds/data/guild_types.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace aoc::guilds {

/// One row of guild.members, with the character's own name, class and level as the characters table holds them.
struct MemberRecord {
    std::string character_id;  // the character's id: its FGuid in 32 hex digits
    std::string name;
    std::string class_name;
    uint8_t level = 1;
    uint8_t rank_index = 0;
    int64_t joined_at = 0;  // unix seconds
    int64_t last_online = 0;  // unix seconds: latest playtime heartbeat at load, then this process's login/logout
    bool operator==(const MemberRecord&) const = default;
};

/// One guild: guild.guilds, its guild.ranks and its guild.members.
struct GuildRecord {
    Guid guid{};
    std::string name;
    uint8_t level = 1;
    uint32_t xp = 0;
    uint16_t capacity = 0;
    uint32_t skill_points_guild = 0;
    uint32_t skill_points_utility = 0;
    int64_t created_at = 0;  // unix seconds
    std::string leader;      // a character id; empty when its character is gone
    std::vector<GuildRank> ranks;
    std::vector<MemberRecord> members;
    std::vector<uint64_t> skill_ranks;  // the purchased ranks (FSkillRankRecord guids), in the order they were bought (guild.skill_ranks)
    bool operator==(const GuildRecord&) const = default;
};

/// Everything the registry loads at start-up.
struct GuildSnapshot {
    std::vector<GuildRecord> guilds;
    std::map<std::string, int64_t> cooldowns;  // character id -> unix seconds the cooldown ends
};

/// The 35 flags as the bitmask guild.ranks.permissions holds (bit i = flag i, the SDK's declaration order), and back.
inline int64_t permission_mask(const std::array<bool, kPermissionCount>& flags) {
    int64_t mask = 0;
    for (size_t i = 0; i < kPermissionCount; ++i)
        if (flags[i]) mask |= int64_t{1} << i;
    return mask;
}
inline std::array<bool, kPermissionCount> permission_flags(int64_t mask) {
    std::array<bool, kPermissionCount> flags{};
    for (size_t i = 0; i < kPermissionCount; ++i) flags[i] = ((mask >> i) & 1) != 0;
    return flags;
}

/// Whether the rank of `character` in `guild` holds the flag (index into FGuildPermissionsSettings, guild_types.h); false for a stranger.
inline bool rank_permits(const GuildRecord& guild, const std::string& character, size_t flag) {
    for (const auto& member : guild.members)
        if (member.character_id == character)
            return member.rank_index < guild.ranks.size() && flag < kPermissionCount && guild.ranks[member.rank_index].permissions[flag];
    return false;
}

}  // namespace aoc::guilds
