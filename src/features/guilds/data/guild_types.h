#pragma once
// A guild as the client holds it: FGuildData and its parts (client type layout FGuildData, :15362 FGeneralGuildInfo,
// :15297 FGuildRankData, :27644 FGuildMemberData, :15385 FPersistedGuildMemberData; docs/guilds.md "Wire"). Plain values, no network:
// the wire forms are features/guilds/wire/guild_data_codec.h.
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace aoc::guilds {

/// An FGuid's A, B, C, D words in the order they are written (CharacterGuidCodec::parse's order).
using Guid = std::array<uint32_t, 4>;

/// FGuildPermissionsSettings has 35 bool members (client type layout), in this order: bInvitePlayer,
/// bKickPlayer, bReadGuildMemberDescription, bEditOwnGuildMemberDescription, bReadOfficerDescription, bEditOtherGuildMemberDescription,
/// bEditOtherOfficerDescription, bDisbandGuild, bRenameGuildGroups, bReassignGuildMemberGroup, bManageGuildRanks,
/// bManageGuildRankPermissions, bAssignMemberRanks, bViewGuildBank, bDepositGuildBank, bWithdrawGuildBank, bViewGuildBankLedger,
/// bManageGuildBankAccounts, bAllianceBankAccess, bGuildHallAccess, bGuildCastleAccess, bGuildStoreAccess, bViewGuildCalendarEvents,
/// bPostGuildCalendarEvents, bViewGuildAlerts, bPostGuildAlerts, bViewGuildBoard, bPostGuildBoard, bViewGuildMemberLocation,
/// bReadGuildChat, bWriteGuildChat, bAllocateGuildSkillPoints, bDeclareGuildWar, bRewardGuildPoints, bAdjustGuildPoints.
inline constexpr size_t kPermissionCount = 35;

/// Indices of the membership flags in that order (client type layout bInvitePlayer, :15301 bKickPlayer, :15310 bManageGuildRanks,
/// :15312 bAssignMemberRanks; :15307 bDisbandGuild, :15311 bManageGuildRankPermissions). Read from the SDK's declaration order like the bank ones below: design/guilds.json's
/// Officer (2147286143) holds Invite, Kick and the three rank flags (10, 11, 12) but not Disband (7); its Member (1694523412) none of 0, 1, 7, 10, 11, 12
/// (docs/guilds.md "Membership").
inline constexpr size_t kPermissionInvite = 0, kPermissionKick = 1, kPermissionDisband = 7, kPermissionManageRanks = 10, kPermissionManageRankPermissions = 11,
                        kPermissionAssignMemberRanks = 12;

/// Indices of the bank flags in that order (client type layout: bViewGuildBank 0x0D, bDepositGuildBank 0x0E,
/// bWithdrawGuildBank 0x0F, bViewGuildBankLedger 0x10, bManageGuildBankAccounts 0x11 are the 14th..18th bools).
inline constexpr size_t kPermissionViewBank = 13, kPermissionDepositBank = 14, kPermissionWithdrawBank = 15, kPermissionViewLedger = 16,
                        kPermissionManageBankAccounts = 17;

/// Indices of the guild chat flags in that order (client type layout: bReadGuildChat 0x1D, bWriteGuildChat 0x1E).
inline constexpr size_t kPermissionReadGuildChat = 29, kPermissionWriteGuildChat = 30;

/// The order the 35 flags take under `Ar <<`, where FGuildData's native NetSerialize writes the guild component's rank list: not the
/// declaration order. kPermissionWireOrder[i] is the index above (the member's byte offset) of the i-th flag on the wire. Read off the
/// client's own serializer, protocol-ref (FGuildData's TCppStructOps NetSerialize protocol-ref -> FGeneralGuildInfo protocol-ref -> the rank
/// array protocol-ref, which writes each rank's name and then calls it): 35 `Ar << bool` in this offset order (docs/guilds.md, "The
/// permission flags on the wire"). The captured ranks (guild_captured_ranks.h) read through it as ordinary ranks -- a Member that invites,
/// reads, chats, views and deposits -- where in the declaration order they had read as a Member that manages ranks. The RPCs that carry
/// ranks back (40 ServerUpdateRankHierarchy, FRepLayout's one bit a flag) keep the declaration order, as the database does.
inline constexpr std::array<uint8_t, kPermissionCount> kPermissionWireOrder{
    0x00, 0x01, 0x0c, 0x07, 0x02, 0x03, 0x04, 0x06, 0x05, 0x1e, 0x1d, 0x1f, 0x20, 0x21, 0x22, 0x1c, 0x1b, 0x1a,
    0x19, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x0f, 0x0e, 0x0d, 0x10, 0x11, 0x0a, 0x0b, 0x09, 0x08};

/// FGuildRankData (:15342): a name and the 35 permission flags.
struct GuildRank {
    std::string name;
    std::array<bool, kPermissionCount> permissions{};
    bool operator==(const GuildRank&) const = default;
};

/// FDesignDataObjectId as FGuildData writes it with `Ar <<`: [i64 Guid][i64 TypeId], no FName.
struct DesignId {
    uint64_t guid = 0;
    uint64_t type_id = 0;
    bool operator==(const DesignId&) const = default;
};

/// FGuildSkillPointInfo (:14279): a skill point type (Guild, Guild_Utility; design/leveling-types.json:20-27) and how many.
struct GuildSkillPoints {
    DesignId type;
    int32_t count = 0;
    bool operator==(const GuildSkillPoints&) const = default;
};

/// FGuildMemberData with its FPersistedGuildMemberData. The defaults are the cleared member the LEAVE capture sends
/// (rank 255, level 255, class None, LastTimeOnline all ones).
struct GuildMember {
    std::string name;
    Guid guid{};
    uint8_t rank_index = 255;
    uint8_t level = 255;
    uint8_t character_class = 0;  // ECharacterClass: Ranger 1, Bard 2, Cleric 3, Fighter 4, Rogue 5, Summoner 6, Tank 7, Mage 8
    uint64_t last_online = ~0ULL;  // unix seconds
    uint64_t time_joined = ~0ULL;  // all 44 captured members hold all ones
    int8_t group = -1;             // AssignedGroupIndex
    Guid guild_guid{};
    bool online = false;
    bool operator==(const GuildMember&) const = default;
};

/// FGuildData. The three collections no capture ever filled (WarDeclarationChargesOnCooldown, UnlockedGroups, GuildGuidToWarData)
/// are not modelled: the codec writes them empty and refuses a non-empty one.
struct GuildData {
    std::string name;
    Guid guid{};
    std::vector<GuildRank> ranks;
    uint8_t level = 1;
    uint32_t experience = 0;
    std::vector<GuildSkillPoints> skill_points;
    uint16_t capacity = 30;  // the LEAVE capture's value for no guild; Mythical had 50
    uint8_t level_cap = 10;
    std::vector<DesignId> purchased_skill_ranks;
    std::vector<GuildMember> members;
    bool operator==(const GuildData&) const = default;
};

}  // namespace aoc::guilds
