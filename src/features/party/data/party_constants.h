#pragma once
// GroupConstants, the group rules the client's design data holds (docs/party-system.md, "GroupConstants").
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace aoc::party {

// CacheDB table 145, record 0x5429e6abced40000, read 2026-10-11: ~/.local/share/aoc-re-exports/2026-10-11-party/groupconstants_cachedb.txt:1-2
// (raw bytes `e0 93 04 00 00 00 00 00 08 02 ...`, the values on line 2).

/// MaximumPartySize=8. A party with 8 members, pending invites counted, takes no more (PartyManager "PartyFull", docs/party-system.md).
inline constexpr size_t kMaximumPartySize = 8;
/// MinimumPartySize=2. A party with fewer members than this disbands (INFERRED from the value; no text or capture states the disband).
inline constexpr size_t kMinimumPartySize = 2;
/// PartyLootAllocationMethodApprovalRatio=0.80 (GroupConstantsRecordBase, GObjects-Dump-WithProperties.txt:77957; docs/party-system.md:57).
inline constexpr double kPartyLootApprovalRatio = 0.80;
/// MaximumRaidSize=40 (groupconstants_cachedb.txt:2). A raid with 40 members, pending invites counted, takes no more.
inline constexpr size_t kMaximumRaidSize = 40;
/// MinimumRaidSize=2 (groupconstants_cachedb.txt:2). A raid with fewer members disbands (INFERRED, like the party's).
inline constexpr size_t kMinimumRaidSize = 2;
/// MaxRaidSquadSize=8 (groupconstants_cachedb.txt:2).
inline constexpr size_t kMaxRaidSquadSize = 8;
/// MaxNumberRaidSquads=10 (groupconstants_cachedb.txt:2).
inline constexpr int32_t kMaxNumberRaidSquads = 10;
/// RaidLootAllocationMethodApprovalRatio=0.80 (GroupConstantsRecordBase, GObjects-Dump-WithProperties.txt:77962; docs/party-system.md:62).
inline constexpr double kRaidLootApprovalRatio = 0.80;
/// The squad a party is: SquadNumber 1 in every captured 300 (docs/party-frame.md:203). Raid squads count 1..kMaxNumberRaidSquads (INFERRED: 1-based
/// like the party's one; open until a two-client raid probe).
inline constexpr int32_t kFirstSquad = 1;

/// GroupTimeoutInterval=300000 (the raw bytes' first u32, 0x000493e0). ASSUMED milliseconds (no unit is recorded); used as the time a pending
/// invitation lives (INFERRED: the name fits, no source says so).
inline constexpr std::chrono::milliseconds kGroupTimeoutInterval{300000};

/// The target markers a player can place: UPlayerInputConfig binds ApplyRaidMarker1..ApplyRaidMarker8 (client type layout:
/// 46938-46945), so a MarkerIndex is 0..7 (#1866; docs/party-system.md, "Target markers").
inline constexpr size_t kMarkerSlots = 8;

}  // namespace aoc::party
