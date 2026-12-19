#pragma once
// The records AFK fishing names (docs/fishing.md), in one place so the catalog, the session, the wire builders and
// fishing.inl agree without including each other. Each one is read out of the design data or a capture:
//
//   Economy_FishingCast  0x5429e5a7ec910000  design/ability-definitions.json; every fishing capture's trigger
//   Fishing_Buff         0x5429e6bf479e0000  design/ability-effects.json; captured_fishing_buff_add_tank_pkt93
//   LevelingTypeDef_Fishing 0x638dceee5678   design/leveling-types.json; captured_fishing_xp_tank_pkt2532
//   EEquipSlot::FishingRod 35 (and ::FishingLure 74, which only items/inventory.h's EquipSlot names)   the SDK's own numbering
#include <cstdint>

namespace aoc::world::fishing {

inline constexpr uint64_t kEconomyFishingCast = 0x5429e5a7ec910000ULL;
inline constexpr uint64_t kFishingBuff = 0x5429e6bf479e0000ULL;
inline constexpr uint64_t kFishingLevelingType = 0x638dceee5678ULL;
inline constexpr int kFishingRodSlot = 35;

// The montage sections the server jumps the use to (design/ability-cast-sections.json, Economy_FishingCast step 0),
// as the floats the wire carries. design/fishing.json carries the same numbers; these are the fallback when it is
// not loaded, and test_fishing_catalog holds the two equal.
inline constexpr float kLoopEndSection = 11.166666030883789f;
inline constexpr float kCastFailSection = 21.5f;
inline constexpr float kAbilityEndSection = 23.805051803588867f;

}  // namespace aoc::world::fishing
