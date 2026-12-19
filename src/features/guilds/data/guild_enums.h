#pragma once
// The guild enums the component's RPCs carry (client type layout). Values as the SDK numbers them.
#include <cstdint>

namespace aoc::guilds {

/// EGuildRequestType, client type layout (_MAX 17). 5 bits on the wire, verified: INV pkt439 type 2, pkt556 type 4,
/// LEAVE pkt341 type 5.
enum class GuildRequestType : uint8_t {
    None = 0, CreateGuild = 1, InviteToGuild = 2, KickFromGuild = 3, AcceptGuildInvite = 4, LeaveGuild = 5, GetGuildMembers = 6,
    DisbandGuild = 7, AssignGuildLeader = 8, DeclineGuildInvite = 9, DeclareWar = 10, FinishWar = 11, UpdateGuildWarScore = 12,
    GetGuilds = 13, RankHierarchyUpdated = 14, MemberRankUpdated = 15, NotifyLevelUp = 16,
};

/// EGuildErrorType, client type layout (_MAX 34). 6 bits on the wire by the enum rule (CeilLogTwo(_MAX + 1)); no
/// capture shows one.
enum class GuildErrorType : uint8_t {
    None = 0, General = 1, GuildNameWithProfanity = 2, EmptyName = 3, GuildNameTaken = 4, NotEnoughCurrency = 5, NotInAGuild = 6,
    AlreadyInAGuild = 7, GuildDoesNotExist = 8, InvitedToAnotherGuild = 9, InviteNotFound = 10, PlayerOffline = 11,
    MaxMemberCapacity = 12, NameLengthRestriction = 13, InvalidCharactersInName = 14, ImproperSpacing = 15, InvalidGuildRank = 16,
    NoRankToDelete = 17, InvalidHierarchy = 18, MaxNumRanks = 19, ServiceNotInitialized = 20, RequesterOnGuildCooldown = 21,
    InviteeOnGuildCooldown = 22, DeclaringOrgOnCooldown = 23, TargetOrgOnCooldown = 24, GuildWarFeatureDisabled = 25,
    NotRegisteredWithGuildService = 26, FailedToCompleteSkillPurchase = 27, GuildProgressionFeatureDisabled = 28,
    InvalidGuildWarDeclaration = 29, NoGuildBankViewPermission = 30, NoGuildBankWithdrawPermission = 31,
    NoGuildBankDepositPermission = 32, NoGuildBankManageAccountsPermission = 33,
};

}  // namespace aoc::guilds
