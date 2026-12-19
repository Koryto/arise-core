#pragma once
// NPC-specific Silence classification policy.
//
// Retail `Status_Silenced` disables abilities matching `ability.special` /
// `ability.archetype`, but several NPC caster spells in `design/ability-definitions.json`
// either omit tags completely (`Undead_Dunir_Cleric_ChainsofSuffocation`) or are
// erroneously tagged `ability.basic` (`ClayDunzenkell_Mage_ThunderClap`).
//
// `NpcSilencePolicy` wraps `ability_disabling_effect` for NPC combat checks so
// those caster spells are properly blocked and interrupted by Silence without
// altering player ability-disable filters or generic melee attacks.

#include "abilities/ability_catalog.h"
#include "abilities/crowd_control_record_catalog.h"
#include "abilities/effect_record_catalog.h"
#include "features/combat/data/ability_disable.h"
#include "world/status_effects.h"

#include <chrono>
#include <string_view>
#include <vector>

namespace aoc::combat {

/// Resolves whether a standing crowd-control effect disables an NPC ability,
/// accounting for untagged or mis-tagged NPC caster spells under Silence.
class NpcSilencePolicy final {
public:
    /// Returns the active Silence effect on `standing`, or `nullptr` if none is active.
    static const world::StatusEffect* active_silence_effect(
        const std::vector<world::StatusEffect>& standing,
        const abilities::EffectRecordCatalog& effects,
        const abilities::CrowdControlRecordCatalog& crowd_control,
        std::chrono::steady_clock::time_point now);

    /// Returns true if an NPC ability without `ability.special` is a caster spell
    /// that Silence should still disable (untagged non-melee spells, or mis-tagged
    /// `ability.basic` spells with a cast bar or explicit spell signature).
    static bool is_silenceable_npc_spell(const abilities::AbilityDefinition& ability,
                                         double cast_duration_s = 0.0) noexcept;

    /// Evaluates standard `ability_disabling_effect` first, then falls back to
    /// `active_silence_effect` + `is_silenceable_npc_spell` for NPC casters.
    static AbilityDisableResult disabling_effect_for_npc(
        const abilities::AbilityDefinition& ability,
        const std::vector<world::StatusEffect>& standing,
        const abilities::EffectRecordCatalog& effects,
        const abilities::CrowdControlRecordCatalog& crowd_control,
        std::chrono::steady_clock::time_point now,
        double cast_duration_s = 0.0);

private:
    static bool has_basic_melee_name(std::string_view name) noexcept;
    static bool has_caster_spell_name(std::string_view name) noexcept;
};

}  // namespace aoc::combat
