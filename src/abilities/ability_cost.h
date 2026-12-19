#pragma once
// One affordable way to pay for a use. Costs[] is an ordered list of alternatives,
// not a list to add together: retail's GetAffordableCostIndex selects one entry,
// then its payment loop uses only that entry (docs/cleric-fixes.md).
#include "abilities/ability_catalog.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace aoc::abilities {

struct Price {
    uint64_t stat_id = 0;
    std::string stat_name;
    float amount = 0;
};

struct EffectPrice {
    uint64_t effect_id = 0;
    int stacks = 0;
};

using PriceEvaluator = std::function<std::optional<double>(const std::string&, const std::string&)>;

/// All prices and cooldown flags belong to the same selected entry. Keep the quote
/// until the use is confirmed: spending its stats must not select a different entry.
struct CostQuote {
    uint64_t ability = 0;
    std::optional<size_t> entry;
    std::vector<Price> stats;
    std::vector<EffectPrice> effects;
    int32_t charges = 1;
    bool triggers_cooldown = true;
};

/// Missing callbacks mean unlimited availability, for inspecting a record's first
/// enabled price. A real admission supplies all three before paying anything.
struct CostAvailability {
    std::function<std::optional<double>(const Price&)> stat;
    std::function<std::optional<int>(uint64_t)> effect;
    std::optional<int32_t> charges;
    // FCooldownInst::bCooldownTriggered, independent of remaining charges.
    // Only the ability's bDisableDuringCooldown flag gates on this clock.
    bool cooldown_active = false;
};

enum class CostFailure { None, Unpriced, Stat, Effect, Charges, Cooldown };

struct CostSelection {
    std::optional<CostQuote> quote;
    CostFailure failure = CostFailure::None;
    Price short_stat;
    double available = 0;
};

bool drain_shaped(const AbilityCost& cost);
bool drains(const AbilityDefinition& ability);

/// First enabled entry whose stats, effects and charges can all be paid. A failure
/// on an earlier entry tries the next one; no mutation happens during selection.
CostSelection select_cost(const AbilityDefinition& ability, const PriceEvaluator& evaluate,
                          const CostAvailability& available = {});

/// The existing ledger represents a charge-less timed cooldown (General_Dodge)
/// as one debt. Preserve its clock while retaining the record's actual charge cost
/// in the quote. A no-charge, no-cooldown alternative creates no debt.
int32_t cooldown_debt(const CostQuote& quote);

/// Inspection helpers. Runtime payment uses select_cost once, then both vectors
/// from that quote, rather than independently selecting a stat and an effect cost.
std::optional<std::vector<Price>> price_of(const AbilityDefinition& ability, const PriceEvaluator& evaluate);
std::optional<std::vector<EffectPrice>> effect_price_of(const AbilityDefinition& ability,
                                                     const PriceEvaluator& evaluate);

struct DrainTick {
    std::vector<Price> prices;
    bool engaged = false;
};

/// Sprint and Guard retain their measured 0.25 s drain. An inactive Sprint entry
/// does not stop regeneration; Guard's active zero-cost entry does.
std::optional<DrainTick> drain_tick_of(const AbilityDefinition& ability, const PriceEvaluator& evaluate);

}  // namespace aoc::abilities
