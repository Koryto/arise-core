#pragma once
// The seven ranks of the one guild retail was captured sending (Mythical, FGuildData.Ranks in the INV capture's join block,
// pcaps/wire fixture-main/social/guild_management/being_invited_into_a_guild/aoc_rogue_being_invited_into_a_20260204_085400.pcap,
// packets 557-562; src/protocol/tools/reference wire vector, docs/guilds.md "Wire"). A new guild takes
// FGuildGenericRecord's three instead (GuildCatalog::default_ranks, docs/guilds.md).
// Each pattern is the 35 FGuildPermissionsSettings flags as the capture carries them, in the wire order (kPermissionWireOrder,
// guild_types.h), '1' set; captured_ranks() puts each into its declaration-order index. test_guild_data_codec holds this table
// against the capture. Read so, the Member invites, reads descriptions, chats, views the board, alerts and calendar, and views and
// deposits into the bank.
#include "features/guilds/data/guild_types.h"

#include <vector>

namespace aoc::guilds {

struct CapturedRank {
    const char* name;
    const char* permissions;
};

inline constexpr CapturedRank kCapturedRanks[] = {
    {"Guild Leader", "11111111111111111111111111111111111"},
    {"GM Alt", "11101010011010000101010000111101000"},
    {"Founder", "11101010011000000101010000111101000"},
    {"Officer", "11101111111000011111111111111101100"},
    {"Guild Crafter", "10001010011000000101010000111000000"},
    {"Veteran", "10001010011000000101010000011000000"},
    {"Member", "10001010011000000101010000011000000"},
};

inline std::vector<GuildRank> captured_ranks() {
    std::vector<GuildRank> out;
    for (const auto& captured : kCapturedRanks) {
        GuildRank rank;
        rank.name = captured.name;
        // The capture's order is the wire's (kPermissionWireOrder): flag i of the string is that order's i-th.
        for (size_t i = 0; i < kPermissionCount; ++i) rank.permissions[kPermissionWireOrder[i]] = captured.permissions[i] == '1';
        out.push_back(std::move(rank));
    }
    return out;
}

}  // namespace aoc::guilds
