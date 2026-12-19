#include "features/combat/data/effect_break.h"
#include "world/crowd_control.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <string_view>

namespace aoc::abilities {
namespace {
bool matches(std::string_view tag, std::string_view query) {
    if (tag.size() < query.size()) return false;
    for (size_t i = 0; i < query.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(tag[i])) !=
            std::tolower(static_cast<unsigned char>(query[i]))) return false;
    return tag.size() == query.size() || tag[query.size()] == '.';
}
}  // namespace

bool EffectBreakPlan::contains(const aoc::world::StatusEffect& effect) const {
    return std::any_of(effects.begin(), effects.end(), [&](const auto& planned) {
        return planned.record == effect.record && planned.item == effect.item
            && planned.applied == effect.applied && planned.instigator == effect.instigator;
    });
}

EffectBreakPlan plan_effect_breaks(const AbilityDefinition& ability,
                                   const std::vector<aoc::world::StatusEffect>& standing,
                                   std::chrono::steady_clock::time_point now,
                                   const std::function<std::optional<double>(const std::string&)>& evaluate) {
    EffectBreakPlan plan;
    // Each record's own can_break_effects and effects_to_break fields
    // (design/ability-definitions.json) decide whether and what it breaks.
    if (ability.can_break_effects.empty() || ability.effects_to_break.empty()) return plan;
    const auto allowed = evaluate(ability.can_break_effects);
    if (!allowed || !std::isfinite(*allowed) || *allowed == 0) return plan;
    for (const auto& effect : standing) {
        if (effect.removed || (effect.expires.time_since_epoch().count() && effect.expires <= now)) continue;
        const bool selected = std::any_of(effect.tags.begin(), effect.tags.end(), [&](const auto& tag) {
            return std::any_of(ability.effects_to_break.begin(), ability.effects_to_break.end(),
                               [&](const auto& wanted) { return !wanted.empty() && matches(tag, wanted); });
        });
        if (selected) plan.effects.push_back(effect);
    }
    return plan;
}

std::vector<aoc::world::StatusEffect> without_planned_breaks(
    const std::vector<aoc::world::StatusEffect>& standing, const EffectBreakPlan& plan) {
    std::vector<aoc::world::StatusEffect> remaining;
    for (const auto& effect : standing) if (!plan.contains(effect)) remaining.push_back(effect);
    return remaining;
}

std::optional<aoc::world::StatusEffect> remaining_use_lock(
    const aoc::world::CharacterSnapshot& state, const EffectBreakPlan& plan,
    bool continuing, std::chrono::steady_clock::time_point now) {
    if (continuing) return std::nullopt;
    // A CharacterSnapshot is large enough to overflow the Windows server
    // thread stack here. The lock rule needs only its current status list.
    if (plan.effects.empty()) {
        const auto* lock = aoc::world::standing_lock(state.status_effects, now);
        return lock ? std::optional(*lock) : std::nullopt;
    }
    const auto remaining = without_planned_breaks(state.status_effects, plan);
    const auto* lock = aoc::world::standing_lock(remaining, now);
    return lock ? std::optional(*lock) : std::nullopt;
}

}  // namespace aoc::abilities
