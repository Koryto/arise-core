#include "features/combat/data/ability_disable.h"

#include "abilities/ability_catalog.h"
#include "abilities/crowd_control_record_catalog.h"
#include "abilities/effect_record_catalog.h"
#include "features/combat/data/effect_break.h"
#include "stats/stat_expression.h"
#include "world/npc_effect_context.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

namespace aoc::combat {
namespace {

class DisableContext final : public stats::ExpressionContext {
public:
    explicit DisableContext(const abilities::AbilityDefinition& ability) : ability_(ability) {}

    float call(std::string_view function, const std::vector<stats::Argument>& arguments) override {
        if (function == "GetAbilityIterator" && arguments.empty()) return kAbility;
        if ((function == "AbilityHasTag" || function == "RecordNameIs") && arguments.size() == 2
            && !arguments[0].record && !arguments[0].text && arguments[0].number == kAbility
            && arguments[1].text) {
            if (function == "AbilityHasTag")
                return world::EffectContext::tagged(ability_.tags, *arguments[1].text) ? 1.0f : 0.0f;
            const auto& wanted = *arguments[1].text;
            return ability_.name.size() == wanted.size()
                && std::equal(ability_.name.begin(), ability_.name.end(), wanted.begin(), [](char a, char b) {
                    return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
                }) ? 1.0f : 0.0f;
        }
        throw stats::ExpressionError("AbilityDisable: unsupported " + std::string(function));
    }

    std::optional<bool> is_record(float handle, const stats::RecordRef& reference) override {
        if (handle != kAbility) return std::nullopt;
        // Compare GUIDs as integers; casting a GUID to float loses identity.
        return reference.type == ability_.type_id && reference.guid == ability_.id;
    }

private:
    static constexpr float kAbility = 1;  // local symbolic handle, not a wire value
    const abilities::AbilityDefinition& ability_;
};

}  // namespace

std::optional<bool> ability_disable_filter(std::string_view expression,
                                         const abilities::AbilityDefinition& ability) {
    if (expression.empty()) return std::nullopt;
    try {
        DisableContext context(ability);
        const float result = stats::evaluate(std::string(expression), context);
        if (!std::isfinite(result)) return std::nullopt;
        return result != 0;
    } catch (const stats::ExpressionError&) {
        return std::nullopt;
    }
}

AbilityDisableResult ability_disabling_effect(
    const abilities::AbilityDefinition& ability, const std::vector<world::StatusEffect>& standing,
    const abilities::EffectRecordCatalog& effects,
    const abilities::CrowdControlRecordCatalog& crowd_control,
    std::chrono::steady_clock::time_point now,
    const abilities::EffectBreakPlan* breaks) {
    for (const auto& effect : standing) {
        if (effect.removed || effect.stacks <= 0 || effect.applied > now
            || (effect.expires.time_since_epoch().count() && effect.expires <= now)
            || (breaks && breaks->contains(effect))) continue;
        const auto* record = effects.find_by_id(effect.record);
        if (!record) record = effects.find(effect.name);
        if (!record || !record->crowd_control_id) continue;
        // (#970) No end on an effect not written endless means its duration
        // came to 0 (DisableReduction at 1: immune) or didn't evaluate.
        // Nothing takes that off, so counting it froze a creature's swings
        // for good while its fight tick still had it in reach -- stuck on
        // its target, never hitting, never leashing. `standing_lock` already
        // skips these. A record written endless (Summoner Void's silence,
        // taken off when you walk out) still counts.
        if (!effect.expires.time_since_epoch().count() && !record->infinite_duration) continue;
        const auto* control = crowd_control.find(record->crowd_control_id);
        if (!control || !control->disables_abilities() || !control->ability_disable_id) continue;
        const auto disabled = ability_disable_filter(control->ability_disable_filter, ability);
        if (!disabled) return {&effect, true};
        if (*disabled) return {&effect, false};
    }
    return {};
}

}  // namespace aoc::combat
