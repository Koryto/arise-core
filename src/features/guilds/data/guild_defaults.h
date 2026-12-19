#pragma once
// What no design record holds: the skill point types' ids, the creation chain's constants and the name rules. FGuildGenericRecord's own values
// (capacity, cooldown, invite time, level cap, ranks) were read from the client and live in design/guilds.json (probe 2, docs/guilds.md "Design
// data"); they replaced the constants this file held. Every value marked "assumed" is ours and says so.
#include "features/guilds/data/guild_types.h"

#include <cstdint>

namespace aoc::guilds {

// ---- What a new guild starts with ----
// The capacity, the cooldown, the invite time, the level cap, the default ranks, the XP per level and the skill tree are FGuildGenericRecord and its
// leveling and skill records, read from the client (design/guilds.json, features/guilds/data/guild_catalog.h, docs/guilds.md "Design data"). What is
// left here is what no record holds.

/// GuildLevel of a new guild: LEAVE pkt341 (the cleared FGuildData) and INV pkt557-562 (Mythical) both send 1.
inline constexpr uint8_t kStartingLevel = 1;
/// The rank the founder holds: the first default rank, "Guild Leader" (the record's first; INV pkt557-562: the leader Kieranator holds rank 0).
inline constexpr uint8_t kLeaderRank = 0;

// ---- Skill point types of a guild (design/leveling-types.json:20-27; the TypeId is INV's, "same TypeId" for both) ----
inline constexpr DesignId kSkillPointGuild{0x5429e78abf960009ULL, 0x65d339d351033d85ULL};
inline constexpr DesignId kSkillPointGuildUtility{0x5429e878ef71005eULL, 0x65d339d351033d85ULL};

// ---- The creation chain ----

/// Consumable_GuildScroll_GuildCreation: design/item-definitions.json:62069, level 10 (:62068-62072); its archetype is
/// ConsumeOnUse_GuildScroll, action OpenGuildCreationMenu (13), consume_on_use
/// (design generator:25657-25670).
inline constexpr uint64_t kCreationScroll = 0x5429e6db8bc7001dULL;
/// The level the scroll asks (item-definitions.json:62068-62072) and the Guild Manager's dialogue branch GetPlayerLevel() >= 10
/// (docs/guilds.md "What works"). The client enforces the item's own requirement; the server asks again on ServerCreateGuild.
inline constexpr uint8_t kFounderLevel = 10;

// ---- The name rules: ASSUMED. No source gives the limits (RESEARCH section 4: "length and charset limits not in the sources");
// the client has the error kinds EmptyName 3, NameLengthRestriction 13, InvalidCharactersInName 14, ImproperSpacing 15
// (structs.hpp:6481-6492) and no numbers. These are the conservative rule of the task, to be replaced by what a live test shows. ----
inline constexpr size_t kNameMinLength = 3;
inline constexpr size_t kNameMaxLength = 24;

}  // namespace aoc::guilds
