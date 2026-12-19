#include "abilities/ability_cost.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace aoc::abilities {
namespace {

std::optional<double> number(const std::string& expression, const std::string& what,
                             const PriceEvaluator& evaluate) {
    if (expression.empty()) return 0.0;
    const auto value = evaluate(expression, what);
    return value && std::isfinite(*value) ? value : std::nullopt;
}

std::optional<CostQuote> quote_entry(const AbilityDefinition& ability, const AbilityCost& cost,
                                    size_t index, const PriceEvaluator& evaluate, bool tick) {
    CostQuote quote;
    quote.ability = ability.id;
    quote.entry = index;
    quote.triggers_cooldown = cost.triggers_cooldown;
    // CheckCostEntry evaluates an omitted ChargeCost with default 1
    // (native probe protocol-ref, cleric audit).
    if (cost.charge == "0") quote.charges = 0;
    else if (!cost.charge.empty() && cost.charge != "1") {
        const auto charge = number(cost.charge, "the charge cost of " + ability.name, evaluate);
        if (!charge || *charge > std::numeric_limits<int32_t>::max()) return std::nullopt;
        quote.charges = static_cast<int32_t>(std::max(0.0, *charge));
    }
    // CheckCostEntry evaluates an omitted ChargeCost with default 1
    // (native probe protocol-ref, cleric audit).
    const bool skip_stats = !tick && ability.held && drain_shaped(cost);
    if (!skip_stats) {
        for (const auto& stat : cost.stats) {
            if (stat.value.empty()) continue;  // Essence Infusion's empty activation cost.
            const auto amount = number(stat.value, "the " + stat.name + " cost of " + ability.name, evaluate);
            if (!amount || *amount > std::numeric_limits<float>::max()) return std::nullopt;
            if (!(*amount > 0)) continue;
            const auto same = std::find_if(quote.stats.begin(), quote.stats.end(),
                                           [&](const Price& price) { return price.stat_id == stat.stat_id; });
            if (same == quote.stats.end()) quote.stats.push_back({stat.stat_id, stat.name, static_cast<float>(*amount)});
            else {
                if (*amount > std::numeric_limits<float>::max() - same->amount) return std::nullopt;
                same->amount += static_cast<float>(*amount);
            }
        }
    }
    for (const auto& effect : cost.effects) {
        if (!effect.effect_id) return std::nullopt;
        const auto count = number(effect.num, "the effect cost of " + ability.name, evaluate);
        if (!count || *count > std::numeric_limits<int>::max()) return std::nullopt;
        const int stacks = static_cast<int>(std::max(0.0, *count));
        if (!stacks) continue;
        const auto same = std::find_if(quote.effects.begin(), quote.effects.end(),
                                       [&](const EffectPrice& price) { return price.effect_id == effect.effect_id; });
        if (same == quote.effects.end()) quote.effects.push_back({effect.effect_id, stacks});
        else {
            if (stacks > std::numeric_limits<int>::max() - same->stacks) return std::nullopt;
            same->stacks += stacks;
        }
    }
    return quote;
}

CostSelection select(const AbilityDefinition& ability, const PriceEvaluator& evaluate,
                      const CostAvailability& available, bool tick) {
    CostSelection result;
    CostQuote free;
    free.ability = ability.id;
    const auto accept = [&](CostQuote quote) {
        // CanUseAbility first selects an affordable cost, then separately
        // tests bDisableDuringCooldown (protocol notes).
        // This also applies when Costs[] is empty or every entry is disabled.
        if (!tick && ability.disable_during_cooldown && available.cooldown_active) {
            result.failure = CostFailure::Cooldown;
        } else {
            result.quote = std::move(quote);
            result.failure = CostFailure::None;
        }
        return result;
    };
    if (ability.costs.empty()) return accept(std::move(free));
    if (!tick && drains(ability)) {
        free.charges = 0;
        free.triggers_cooldown = false;
        return accept(std::move(free));
    }
    bool ignored_held = false;
    for (size_t index = 0; index < ability.costs.size(); ++index) {
        const auto& cost = ability.costs[index];
        if (!tick && ability.held && cost.effects.empty() && drain_shaped(cost)) {
            ignored_held = true;
            continue;
        }
        if (!cost.enabled.empty()) {
            const auto enabled = number(cost.enabled, "whether " + ability.name + " costs anything", evaluate);
            if (!enabled) { result.failure = CostFailure::Unpriced; continue; }
            if (*enabled == 0) continue;
        }
        auto quote = quote_entry(ability, cost, index, evaluate, tick);
        if (!quote) { result.failure = CostFailure::Unpriced; continue; }
        bool fits = true;
        for (const auto& price : quote->stats) {
            if (!available.stat) continue;
            const auto had = available.stat(price);
            if (!had || !std::isfinite(*had) || *had < price.amount) {
                result.failure = had ? CostFailure::Stat : CostFailure::Unpriced;
                result.short_stat = price;
                result.available = had.value_or(0.0);
                fits = false;
                break;
            }
        }
        if (!fits) continue;
        for (const auto& price : quote->effects) {
            if (!available.effect) continue;
            const auto had = available.effect(price.effect_id);
            if (!had || *had < price.stacks) {
                result.failure = had ? CostFailure::Effect : CostFailure::Unpriced;
                fits = false;
                break;
            }
        }
        if (!fits) continue;
        // Native CheckCostEntry skips charge affordability entirely for
        // ChargeCost<=0 (protocol-ref). A virtual ledger debt
        // for Dodge's clock is not a charge cost: Piercing Shot's reload
        // entry is charge 0, triggers cooldown, and usable during recovery.
        if (quote->charges > 0 && available.charges && quote->charges > *available.charges) {
            result.failure = CostFailure::Charges;
            continue;
        }
        return accept(std::move(*quote));
    }
    if (result.failure == CostFailure::None) {
        // No enabled alternative is a no-op, as GetAffordableCostIndex's
        // index -1 / failure None path. Untested held shapes keep their old clock.
        if (!ignored_held) { free.charges = 0; free.triggers_cooldown = false; }
        return accept(std::move(free));
    }
    return result;
}

}  // namespace

bool drain_shaped(const AbilityCost& cost) { return cost.charge == "0" && !cost.triggers_cooldown; }

bool drains(const AbilityDefinition& ability) {
    return ability.held && !ability.costs.empty()
        && std::all_of(ability.costs.begin(), ability.costs.end(), drain_shaped);
}

int32_t cooldown_debt(const CostQuote& quote) {
    return quote.charges > 0 ? quote.charges : quote.triggers_cooldown ? 1 : 0;
}

CostSelection select_cost(const AbilityDefinition& ability, const PriceEvaluator& evaluate,
                          const CostAvailability& available) {
    return select(ability, evaluate, available, false);
}

std::optional<std::vector<Price>> price_of(const AbilityDefinition& ability, const PriceEvaluator& evaluate) {
    auto selected = select_cost(ability, evaluate);
    if (!selected.quote) return std::nullopt;
    return std::move(selected.quote->stats);
}

std::optional<std::vector<EffectPrice>> effect_price_of(const AbilityDefinition& ability,
                                                      const PriceEvaluator& evaluate) {
    auto selected = select_cost(ability, evaluate);
    if (!selected.quote) return std::nullopt;
    return std::move(selected.quote->effects);
}

std::optional<DrainTick> drain_tick_of(const AbilityDefinition& ability, const PriceEvaluator& evaluate) {
    auto selected = select(ability, evaluate, {}, true);
    if (!selected.quote) return std::nullopt;
    return DrainTick{std::move(selected.quote->stats), selected.quote->entry.has_value()};
}

}  // namespace aoc::abilities
