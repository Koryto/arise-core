#pragma once
#include "world/experience.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace aoc::world {
// The Adventuring LevelingTypeDef's XPMultiplier. design/leveling-types.json
// does not carry the field (FLevelingTypeDefRecordBase.XPMultiplier, +0x3B0,
// is not exported); CacheDB does, in the Adventuring record's own strings
// (client CacheDB.dbc, EExperienceType::Adventuring at byte 136096157, the
// expression at 136096434):
//
//   1.0 + GetStat(GetPlayer(), AdventuringXPAddMult)
//
// and retail's quests that aim at a level divide their reward by
// `Max(0.001, 1.0 + GetStat(GetPlayer(), AdventuringXPAddMult))` (byte
// 141228960 and others): every Adventuring grant is that multiple of what it
// names. AdventuringXPAddMult is what an Adventuring XP scroll's buff raises
// (Consumable_Scroll_AdventureXP_T1: +0.05 at quality 1, three hours), and a
// bed's, a guild's, a ZOI's. The profession LevelingTypeDefs carry none.
inline constexpr const char* kAdventuringXpAddMultStat = "AdventuringXPAddMult";

/// The multiplier at `add_mult` (the character's AdventuringXPAddMult): 1 +
/// it, at least 0.001, as the quests' divisor guards it; 1 for a value that
/// is not a number.
inline double adventuring_xp_multiplier_at(double add_mult) {
    return std::isfinite(add_mult) ? std::max(0.001, 1.0 + add_mult) : 1.0;
}

/// An Adventuring grant of `amount` under `multiplier`, made whole. Rounded,
/// as every other XP amount here is: no capture settles floor or round.
inline int64_t multiplied_experience(int64_t amount, double multiplier) {
    return multiplier == 1.0 ? amount : std::llround(static_cast<double>(amount) * multiplier);
}

// CL439850 Adventuring's LevelCapOverride, design/leveling-types.json:57.
// Above its last curve key the client reports level 50
// (docs/basalt-level-banner.md). Higher levels remain available to GM edits.
inline constexpr uint32_t kAdventuringEarnedLevelCap = 25;

// The last XP total before the next level, preserving progress through the
// capped level. Short injected curves keep their own progression rules.
std::optional<int64_t> adventuring_experience_cap(const ExperienceCurve& curve);

// A client-compatible total, including for older saved XP and GM test levels.
// This only bounds replication; it never rewrites the stored experience.
int64_t client_adventuring_experience(int64_t total);

// CL439850 Adventuring_LevelUpCurve, extracted from live DesignData.
// These are cumulative thresholds. GM edits support levels 1-50; earned XP
// stops at the client's Adventuring cap above.
// Keep game data here, separate from progression logic and network field IDs.
inline std::shared_ptr<const ExperienceCurve> adventuring_experience_curve() {
    static const auto curve = std::make_shared<const ExperienceCurve>(
        std::vector<int64_t>{0, 300, 4000, 11500, 29900, 56500, 98400, 160200, 246600, 418400, 577200, 788400, 1063000, 1413400, 1853000, 2396700, 3060800, 3862900, 4822000, 6146400, 7439800, 8853900, 10389200, 12045300, 14295400, 16563400, 19673200, 22673700, 25961600, 29757200, 33667900, 37914600, 42514000, 47483200, 52839400, 58600200, 64783400, 71407000, 78489400, 86480000, 94535800, 103106800, 112212200, 121871600, 132104704, 142931504, 154372096, 166447008, 179176896, 193347296});
    return curve;
}
}
