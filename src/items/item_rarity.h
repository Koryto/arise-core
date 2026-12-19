#pragma once
// The quality floors of the six rarities, Common to Legendary, written once. An item of quality q is of the rarity whose floor
// is the last one at or below q (1, 6, 16, 31, 51, 71: gathering's, the crates', the certificates' -- docs/gathering-rarity.md,
// CacheDB's ItemQualityThresholds for an item with no bands of its own). ItemDefinitionCatalog::rarity reads an item's OWN bands
// when it has them; this is the table for code that has a quality and no item to ask: the sport lane's lure link and the
// harbour crate trade's `!harbour` commands (MR !142's review found the same six numbers written out in both).
#include <array>
#include <cstddef>
#include <cstdint>

namespace aoc::items {

inline constexpr std::array<uint32_t, 6> kRarityQualityFloors{1, 6, 16, 31, 51, 71};
inline constexpr std::array<const char*, 6> kRarityNames{"Common", "Uncommon", "Rare", "Heroic", "Epic", "Legendary"};

static_assert(kRarityQualityFloors.size() == kRarityNames.size(), "one name for each floor");

/// The rarity tier (0 Common .. 5 Legendary) of an item of `quality`: the last floor at or below it, 0 below the first.
inline uint8_t rarity_tier_of_quality(uint32_t quality) {
    uint8_t tier = 0;
    for (size_t i = 0; i < kRarityQualityFloors.size(); ++i)
        if (quality >= kRarityQualityFloors[i]) tier = static_cast<uint8_t>(i);
    return tier;
}

}  // namespace aoc::items
