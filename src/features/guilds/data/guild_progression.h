#pragma once
// The rules of a guild's progression (docs/guilds.md "Level, XP and skills"): XP into levels, skill ranks bought and given back, the capacity the
// ranks add. Pure functions over a GuildRecord and the GuildCatalog; the service decides who is told and what is stored.
#include "features/guilds/data/guild_catalog.h"
#include "features/guilds/data/guild_enums.h"
#include "features/guilds/data/guild_records.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::guilds {

struct XpOutcome {
    uint8_t from_level = 1;
    uint8_t to_level = 1;
    bool leveled() const { return to_level > from_level; }
};

/// `amount` XP into the guild. GuildExperience is the guild's total XP, never reset: level L is held from LevelingTypeDef_Guild.LevelUpCurve(L)
/// on (3000000 for level 2 ... 624000000 for 10), the curve the client's guild window draws the bar against (XP / the next level's value; the
/// #1786 screenshot shows "124,392/31,000,000" at level 4). Reaching a level grants its skill points; at the level cap the XP stops at the cap's
/// value. It never lowers a level: a guild stored above its XP's level (levelled before #1786) is set down at start-up by correct_level.
XpOutcome add_experience(const GuildCatalog& catalog, GuildRecord& guild, uint64_t amount);

struct LevelCorrection {
    uint8_t from_level = 1;
    uint8_t to_level = 1;
    uint64_t from_xp = 0;            // as stored: XP toward the next level on the per-level records
    std::vector<uint64_t> refunded;  // the ranks given back, in that order
    bool short_of_points = false;    // ranks it could not give back still cost more than its points (they are left at 0)
};

/// #1786, the owner's rollback: a guild stored with a level above the one its XP holds on the curve was levelled before #1786, on the per-level
/// records, and holds XP toward the next level. Its total becomes the records of the levels below plus that XP; its level the one the total
/// reaches; its skill points those of every level up to it, less the cost of its ranks; and while a point type is short, ranks are given back
/// (refund_ranks, one at a time: the tree's last node first, a node's highest rank first). Null, and nothing changes, for a guild at or below
/// its curve level.
std::optional<LevelCorrection> correct_level(const GuildCatalog& catalog, GuildRecord& guild);

/// What the guild can hold: StartingCapacity plus the GuildCapacityBonus of every purchased rank.
uint16_t capacity_of(const GuildCatalog& catalog, const GuildRecord& guild);

/// The skill points the record holds of a point type (the Guild and Guild_Utility entries of FGuildData.GuildSkillPoints); null for another type.
uint32_t* points_of(GuildRecord& guild, uint64_t point_type);

/// Buys `ranks` in the order given, all or none (FailedToCompleteSkillPurchase and the guild untouched on the first that cannot be bought). A rank
/// needs: to be one of the tree's, not bought, the next of its node (ranks are bought in order), the node's level and point requirements and its
/// SkillsRequired met (a required node counts when one of its ranks is held), and the points of its cost. Capacity follows.
GuildErrorType purchase_ranks(const GuildCatalog& catalog, GuildRecord& guild, const std::vector<uint64_t>& ranks);

/// Gives `ranks` back and returns their cost (ASSUMED: no record says what a respec costs or whether it is all at once). Each must be the last
/// rank held of its node, no held node may lose its last rank while another held node requires it, and the capacity must still hold the members.
GuildErrorType refund_ranks(const GuildCatalog& catalog, GuildRecord& guild, const std::vector<uint64_t>& ranks);

/// A GM's whole respec (`!guildrespec`): every rank given back through refund_ranks, one at a time, the tree's last node first and of a node its
/// highest rank, until none can be. A rank refund_ranks refuses stays (a capacity rank the members still need). Returns the ranks given back.
std::vector<uint64_t> refund_all(const GuildCatalog& catalog, GuildRecord& guild);

}  // namespace aoc::guilds
