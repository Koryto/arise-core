#pragma once

#include "abilities/effect_record_catalog.h"

namespace aoc::abilities {

/// Admission and targeting policy for creature friendly-heal hits (`HealingMod` stat modifiers).
///
/// Pure heal hits such as `Bandit_Musician_LustfulSerenade_Heal_Hit`, `Bandit_Healer_Mending_Hit`,
/// `SkinWalker_Revitalization_Heal_Hit`, and `PlantMonster_Arcane_PollenAbsorption_Heal_Hit` carry
/// a Health magnitude scaled by `HealingMod` (`magnitude->heals()`) with no separate status effects
/// or non-Health stat modifiers. This policy identifies those friendly heal hits for `NpcAttackCatalog`
/// resolution and determines whether they may also target wounded allied creatures.
class NpcHealLandingPolicy {
public:
    static constexpr uint8_t kTargetSelf = 1;
    static constexpr uint8_t kTargetEnemy = 2;
    static constexpr uint8_t kTargetAlly = 4;

    /// Returns true when `hit` targets Self (and not Enemy), moves no non-heal Health damage,
    /// and carries at least one Health magnitude scaled by `HealingMod`.
    static bool is_friendly_heal_hit(const EffectHit& hit, const EffectRecordCatalog& records);

    /// Returns true when `hit` permits allied recipients in addition to the casting creature.
    static bool heals_allies(const EffectHit& hit);
};

}  // namespace aoc::abilities
