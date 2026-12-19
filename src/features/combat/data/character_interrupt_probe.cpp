#include "features/combat/data/character_interrupt_probe.h"

#include "abilities/ability_catalog.h"
#include "abilities/crowd_control_record_catalog.h"
#include "abilities/effect_record_catalog.h"
#include "features/combat/data/ability_disable.h"
#include "world/character.h"
#include "world/crowd_control.h"

namespace aoc::combat {

bool CharacterInterruptProbe::should_end_music(const world::Character& character,
                                               const abilities::AbilityDefinition* music_ability,
                                               const abilities::EffectRecordCatalog& effects,
                                               const abilities::CrowdControlRecordCatalog& crowd_control,
                                               std::chrono::steady_clock::time_point now) {
    if (character.dead()) return true;
    const auto& standing = character.status().effects;
    if (world::standing_lock(standing, now) != nullptr) return true;
    if (!music_ability) return false;
    const auto disabled = ability_disabling_effect(*music_ability, standing, effects, crowd_control, now);
    return disabled.effect != nullptr && !disabled.unresolved;
}

bool CharacterInterruptProbe::has_potential_interrupt(const world::Character& character,
                                                      const abilities::EffectRecordCatalog& effects,
                                                      const abilities::CrowdControlRecordCatalog& crowd_control,
                                                      std::chrono::steady_clock::time_point now) {
    if (character.dead()) return false;
    const auto& standing = character.status().effects;
    if (world::standing_lock(standing, now) != nullptr) return true;
    for (const auto& effect : standing) {
        if (effect.removed || effect.stacks <= 0 || effect.applied > now
            || (effect.expires.time_since_epoch().count() && effect.expires <= now)) {
            continue;
        }
        const auto* record = effects.find_by_id(effect.record);
        if (!record) record = effects.find(effect.name);
        if (!record || !record->crowd_control_id) continue;
        // Mirrors ability_disabling_effect (#970): a zero-expiry effect only counts
        // when its record is authored as infinite_duration.
        if (!effect.expires.time_since_epoch().count() && !record->infinite_duration) continue;
        const auto* control = crowd_control.find(record->crowd_control_id);
        if (control && control->disables_abilities() && control->ability_disable_id != 0) return true;
    }
    return false;
}

}  // namespace aoc::combat
