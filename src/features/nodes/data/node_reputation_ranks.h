#pragma once
// A player's standing with a node: the reputation float of OwnerInfo's NodeToPlayerReputation (handle 62,
// wire/node_reputation_codec.h) and the rank it falls in.
//
// ENodeReputationRank (client type layout): Peasant 0, Commoner 1, Liege 2, Noble 3, Aristocrat 4,
// cCount 5 -- five ranks, five NodeToPlayerReputationTierRecord rows (~/.local/share/aoc-re-exports/2026-09-25-nodeassets/
// types.txt:224, "num=5"; design generator:218, NodeToPlayerReputation_Tier1..Tier5).
// The thresholds are not in those rows (FNodeToPlayerReputationTierRecordBase, structs.hpp:24634-24649, holds TierName,
// NodeTaxModifier, CanVote*, Benefits) but in the Config object UAoCRecordConstants::CityNodeReputationToLevel
// (client type layout, TArray<int64>), read from the live client's CDO
// (~/.local/share/aoc-re-exports/2026-09-30-live-exports/record_constants.json, record_constants.py): 5 values.
// protocol notes "NodeToPlayerReputation".
//
// The first threshold of a rank is the reputation it needs, so rank = the last threshold the reputation reaches, and the
// Settlement window's "x/10000" of a fresh character is its reputation over the next rank's threshold. That the array index
// IS the ENodeReputationRank value (five of each, and the 0 first) is inferred from the counts, not read from a reader.
#include <array>
#include <cstddef>
#include <cstdint>

namespace aoc::world {

inline constexpr std::array<int64_t, 5> kReputationRankThresholds{0, 10000, 30000, 60000, 100000};

/// ENodeReputationRank of `reputation`: 0 Peasant .. 4 Aristocrat.
inline uint8_t reputation_rank(float reputation) {
    uint8_t rank = 0;
    for (size_t i = 1; i < kReputationRankThresholds.size(); ++i)
        if (reputation >= static_cast<float>(kReputationRankThresholds[i])) rank = static_cast<uint8_t>(i);
    return rank;
}

// FNodeToPlayerReputationTierRecordBase::NodeTaxModifier (client type layout, CacheDB table 217
// NodeToPlayerReputation_Tier1..Tier5): 1.0 Peasant, 0.95 Commoner (5% discount), 0.90 Liege (10%), 0.85 Noble (15%),
// 0.80 Aristocrat (20%). Verified against crafting and vendor captures (design generator,
// design generator:207). Applies when the character is a citizen of the node.
inline constexpr std::array<float, 5> kReputationRankTaxModifiers{1.0f, 0.95f, 0.90f, 0.85f, 0.80f};

/// The multiplier a node's tax rate is scaled by for a player: 1.0 unless the player is a citizen of the node,
/// else the tier's NodeTaxModifier (0.95 at Commoner .. 0.80 at Aristocrat).
inline float reputation_tax_modifier(bool citizen, uint8_t rank) {
    if (!citizen || rank >= kReputationRankTaxModifiers.size()) return 1.0f;
    return kReputationRankTaxModifiers[rank];
}

}  // namespace aoc::world
