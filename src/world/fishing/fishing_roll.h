#pragma once
// The answers a fishing tier table's predicate asks of the gathering roll (docs/fishing.md "Catch tables").
// Each of the five tier tables of a region (design/gathering-records.json, Fish_<Region>_T1..T5) reads, verbatim:
//
//   GetPlayerProfessionCertificationLevel(GetPlayerGUID(),"Fishing") >= N
//   && GetEquipmentCertificationTier(GetInstigator(),EEquipSlot::FishingRod) == N
//
// so a tier pays only when the player's Fishing certification reaches it and the rod's own tier is exactly it.
// GatheringRollContext::extra (world/gathering/gathering.h) answers the two functions from these two maps, and
// only when a caller filled them -- every other roll leaves them empty and is unchanged.
//
// `player_tier` is the Fishing certification's tier (0 Novice .. 4 Grandmaster, `LevelingCatalog::tier_of`);
// `rod_tier` the rod item's RequiredCertificationLevelId's tier (design/fishing.json `rods`).
#include "world/fishing/fishing_ids.h"
#include "world/gathering/gathering.h"

namespace aoc::world::fishing {

inline void fishing_roll_answers(aoc::world::GatheringRollContext& ctx, int player_tier, int rod_tier) {
    ctx.profession_certification_tiers["fishing"] = player_tier;
    ctx.equipment_certification_tiers[kFishingRodSlot] = rod_tier;
}

/// The tier a region's tables pay for this player and rod, or nothing: the one N with player >= N and rod == N.
inline std::optional<int> paying_tier(int player_tier, int rod_tier) {
    if (rod_tier < 0 || player_tier < rod_tier) return std::nullopt;
    return rod_tier;
}

}  // namespace aoc::world::fishing
