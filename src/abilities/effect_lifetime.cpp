#include "abilities/effect_lifetime.h"

namespace aoc::abilities {

std::vector<PressEffect> press_effects(const AbilityEffects& ability_effects,
                                       const AbilityDefinition* ability,
                                       const AbilityTiming* timing,
                                       const EffectRecordCatalog& records,
                                       uint64_t temporary_health,
                                       const LingeringZone* field) {
    std::vector<PressEffect> out;
    out.reserve(ability_effects.effects.size());
    for (const auto& effect : ability_effects.effects) {
        PressEffect entry;
        entry.effect = &effect;
        if (effect.stat_modifiers.empty()) entry.skip = PressSkip::NoModifier;
        else if (skipped_at_the_press(effect)) entry.skip = PressSkip::NotAtThePress;
        else if (nothing_puts_it_on(timing, effect, records,
                                    ability && (ability->name.starts_with("WeaponCombo_")
                                                || ability->name.starts_with("Old-WeaponCombo_")))) entry.skip = PressSkip::NothingPutsItOn;
        else {
            entry.record = own_record(records, effect);
            entry.end = effect_end(ability, effect, entry.record, temporary_health);
            if (!applies(entry.end)) entry.skip = PressSkip::NoEnd;
            else if (field && field->puts_on_owner(effect.id)) entry.skip = PressSkip::FieldPutsItOn;
        }
        out.push_back(entry);
    }
    return out;
}

std::vector<uint64_t> toggle_own_effect_ids(const AbilityEffects& ability_effects,
                                            const AbilityDefinition* ability,
                                            const AbilityTiming* timing,
                                            const EffectRecordCatalog& records,
                                            uint64_t temporary_health,
                                            const LingeringZone* field) {
    std::vector<uint64_t> ids;
    for (const auto& entry : press_effects(ability_effects, ability, timing, records, temporary_health, field))
        if (!entry.skip) ids.push_back(entry.effect->id);
    return ids;
}

std::vector<uint64_t> engine_held_toggle_ids(const AbilityEffects& ability_effects,
                                             const AbilityDefinition* ability,
                                             const std::set<uint64_t>& landed_on_self) {
    std::vector<uint64_t> ids;
    if (!ability || !ability->toggle() || !ability->engine_held_toggle)
        return ids;
    for (const auto& effect : ability_effects.effects)
        if (effect.stat_modifiers.empty() && landed_on_self.count(effect.id)) ids.push_back(effect.id);
    return ids;
}

}  // namespace aoc::abilities
