#pragma once
// Native redirect targets price the original hit against a fresh recipient,
// then scale every final requested stat mod. See docs/tank-fixes.md.
#include "world/npc_effect_context.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

namespace aoc::abilities {
class EffectRecordCatalog;
class ReactionCatalog;
class HeldDrains;
}
namespace aoc::stats { class StatDesignData; }
namespace aoc::world { struct CharacterSnapshot; }

namespace aoc::net {
class EffectEngine;

// Synchronous borrowed use: its callbacks/pointers must retain the ORIGINAL
// source snapshot until price_redirect_hit returns. The accepted charge,
// weapon tags, PvP force and pre-redirect cohort belong to that use/event.
struct HitPricingSource {
    world::EffectUse use;
    world::ReactionEvent event;
    uint64_t instigator_actor = 0;
    uint64_t source_actor = 0;
    uint64_t hit_primary_actor = 0;
    // Explicit real incoming slot18 for the reviewed Reflect reaction.
    // event is its independent current slot19; all other callers leave null.
    std::shared_ptr<const world::ReactionEvent> causal_hit;
};

struct HitPricingTarget {
    uint64_t actor = 0;
    const world::CharacterSnapshot* state = nullptr;
    const abilities::HeldDrains* drains = nullptr;
    world::EffectUse guard_use;
    std::optional<std::array<double, 3>> at;
    std::optional<double> facing_deg;
    // NPC recipients supply their actual effect-world view and life state;
    // they do not borrow a player's snapshot or held Guard.
    std::optional<world::EffectTargetView> view;
    bool dead = false;
};

struct HitPricingRolls {
    std::optional<uint16_t> miss;
    std::optional<uint16_t> block;
    std::optional<uint16_t> critical;
};

struct HitPrice {
    world::ReactionEvent event;
    bool guarded = false;
    double health_amount() const;
    double stamina_cost() const;
};

// No pools/effects are changed. Missing source/target data or any unread
// expression refuses the whole price; no guessed original-damage share.
std::optional<HitPrice> price_redirect_hit(
    EffectEngine& engine, const abilities::EffectRecordCatalog& records,
    const stats::StatDesignData& design, const abilities::ReactionCatalog& reactions,
    const HitPricingSource& source, const HitPricingTarget& target, float ratio,
    std::chrono::steady_clock::time_point now, HitPricingRolls rolls = {});

// The same per-target price before redirects are selected. It has no
// Redirect flag or ratio scaling. Preparing/applying nonstat payloads is
// separate; the transaction must finish every price before any mutation.
std::optional<HitPrice> price_original_hit(
    EffectEngine& engine, const abilities::EffectRecordCatalog& records,
    const stats::StatDesignData& design, const abilities::ReactionCatalog& reactions,
    const HitPricingSource& source, const HitPricingTarget& target,
    std::chrono::steady_clock::time_point now, HitPricingRolls rolls = {});

} // namespace aoc::net
