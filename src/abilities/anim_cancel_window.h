#pragma once
// Whether an open AnimCancel window admits a press.
//
// WeaponComboCancel (extracted AbilityAnimCancel.json, record WeaponComboCancel):
//   bCancelIntoAll true, SpecificAbilityCancelsIds empty, AbilityCancelTags empty,
//   IgnoreCancelIntoSelf true, IgnoreCancelTags ["ability.weaponcombo"].
// CanCancel (protocol-ref) says yes for a press that record lets through while the
// window is open (bCancelIntoAll at protocol-ref). Yes marks the instance to be
// cancelled (docs/abilities.md, EndAbility_Local protocol-ref). The ignore fields
// are that record's filters on the admit-all: the next swing of the same combo,
// and any press tagged ability.weaponcombo, do not cut it. A skill that carries
// neither (Tank_Desolate's tags are ability.Archetype only) does.
//
// Bard_DanceCancel uses this same ending path (#1628: `anim_cancel_ends: true`
// in design/ability-cancels.json, no ignore filters), so another action during
// a dance's open window cancels the running dance instead of leaving it playing.

#include "abilities/ability_catalog.h"

#include <algorithm>

namespace aoc::abilities {

/// True when `incoming` may cut a use whose open window carries `window`.
/// `same_ability` is IgnoreCancelIntoSelf: the press is the use already playing.
inline bool window_admits(const AbilityDefinition::AnimCancelWindow& window, bool same_ability,
                          const AbilityDefinition& incoming) {
    if (!window.ends) return false;
    if (window.ignore_self && same_ability) return false;
    for (const auto& ignored : window.ignore_tags)
        for (const auto& tag : incoming.tags)
            if (tag == ignored) return false;
    if (!window.specific_abilities.empty())
        return std::find(window.specific_abilities.begin(), window.specific_abilities.end(), incoming.name)
               != window.specific_abilities.end();
    return true;
}

}  // namespace aoc::abilities
