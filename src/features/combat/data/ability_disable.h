#pragma once
// Ability use reads each standing effect's own CC disable filter for the
// actual ability, whatever its source. Animation projection stays independent.
#include <chrono>
#include <optional>
#include <string_view>
#include <vector>

namespace aoc::abilities {
class CrowdControlRecordCatalog;
class EffectRecordCatalog;
struct AbilityDefinition;
struct EffectBreakPlan;
}
namespace aoc::world { struct StatusEffect; }

namespace aoc::combat {

// Only the authored iterator, tag/name checks and exact record equality
// needed by the installed AbilityDisable filters are answered here.
// An unsupported expression is unavailable, never silently false.
std::optional<bool> ability_disable_filter(std::string_view expression,
                                         const abilities::AbilityDefinition& ability);

struct AbilityDisableResult {
    const world::StatusEffect* effect = nullptr;
    bool unresolved = false;
};

// Native CanUseAbility146B9679E -> IsAbilityDisabled1460E0C80 traverses
// standing effects, their CrowdControlId and AbilitiesToDisable.Filter.
// Use actual effect expiry; PushDuration is not an ability-lock lifetime.
// Every source counts; the actual held effect and authored filter decide.
// Planned break instances are absent for admission only. The caller keeps
// ordinary legacy locks and Boss immunity outside this walk.
AbilityDisableResult ability_disabling_effect(
    const abilities::AbilityDefinition& ability, const std::vector<world::StatusEffect>& standing,
    const abilities::EffectRecordCatalog& effects,
    const abilities::CrowdControlRecordCatalog& crowd_control,
    std::chrono::steady_clock::time_point now,
    const abilities::EffectBreakPlan* breaks = nullptr);

}  // namespace aoc::combat
