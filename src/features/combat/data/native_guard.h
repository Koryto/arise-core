#pragma once
// Guard's hit modifier prices a blocked hit against the defender's current
// sheet and purchases. A blocking Guard struck inside its arc evaluates that
// exported postprocess (GameServer::guarded_player_blow); otherwise
// abilities::guard_blow prices the blow.
#include "abilities/guard_block.h"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace aoc::abilities { class EffectRecordCatalog; }
namespace aoc::stats { class StatDesignData; }
namespace aoc::world { struct CharacterSnapshot; struct EffectUse; }

namespace aoc::combat {

// unblocked is the full damage price before Guard and shields. hit_tags are
// the hit's own tags; item GameplayTags do not select Guard's mitigation.
// stamina_cost preserves the requested debit, including current+1 when the
// script requests an overdraft. Applying/clamping the pool remains the caller's.
// Missing data or an unevaluable native expression returns no price.
std::optional<abilities::GuardedBlow> native_guard_blow(
    const abilities::HeldDrains& drains, double unblocked, const std::vector<std::string>& hit_tags,
    const world::CharacterSnapshot& victim, const world::EffectUse& victim_use,
    const stats::StatDesignData& design, const abilities::ReactionCatalog& reactions,
    const abilities::EffectRecordCatalog& records, std::chrono::steady_clock::time_point now,
    bool fractional = true);

}  // namespace aoc::combat
