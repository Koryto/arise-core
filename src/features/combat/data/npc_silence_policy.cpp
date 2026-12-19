#include "features/combat/data/npc_silence_policy.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>

namespace aoc::combat {
namespace {

std::string to_lower(std::string_view input) {
    std::string out(input);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool contains_any(const std::string& lower, const std::initializer_list<const char*>& needles) {
    for (const char* needle : needles) {
        if (lower.find(needle) != std::string::npos) return true;
    }
    return false;
}

bool is_silence_filter(std::string_view filter) {
    const std::string lower = to_lower(filter);
    return lower.find("ability.special") != std::string::npos;
}

}  // namespace

const world::StatusEffect* NpcSilencePolicy::active_silence_effect(
    const std::vector<world::StatusEffect>& standing,
    const abilities::EffectRecordCatalog& effects,
    const abilities::CrowdControlRecordCatalog& crowd_control,
    std::chrono::steady_clock::time_point now) {
    for (const auto& effect : standing) {
        if (effect.removed || effect.stacks <= 0 || effect.applied > now ||
            (effect.expires.time_since_epoch().count() && effect.expires <= now)) {
            continue;
        }
        const auto* record = effects.find_by_id(effect.record);
        if (!record) record = effects.find(effect.name);
        if (!record || !record->crowd_control_id) continue;
        if (!effect.expires.time_since_epoch().count() && !record->infinite_duration) continue;
        const auto* control = crowd_control.find(record->crowd_control_id);
        if (!control || !control->disables_abilities() || !control->ability_disable_id) continue;
        if (is_silence_filter(control->ability_disable_filter)) return &effect;
    }
    return nullptr;
}

bool NpcSilencePolicy::has_basic_melee_name(std::string_view name) noexcept {
    const std::string lower = to_lower(name);
    return contains_any(lower, {
        "basic", "melee", "swing", "strike", "bite", "claw", "swipe", "kick",
        "slam", "smash", "chop", "peck", "stab", "bash", "bludgeon", "slash",
        "gore", "headbutt", "headswipe", "punch", "smack", "lick", "scratch",
        "rake", "pound", "lance", "spear", "sword", "mace", "axe", "hammer"
    });
}

bool NpcSilencePolicy::has_caster_spell_name(std::string_view name) noexcept {
    const std::string lower = to_lower(name);
    return contains_any(lower, {
        "thunderclap", "chainsofsuffocation", "suffocation", "chainshock",
        "lightningorb", "arcaneblast", "arcanebolt", "arcane", "necrotic",
        "shadowdart", "soultheft", "fireball", "firebolt", "frostbolt",
        "curse", "bless", "heal", "aura", "nova", "vortex", "disintegrate",
        "resonance", "spincharge", "drainlife", "voidzone", "darkscreech"
    });
}

bool NpcSilencePolicy::is_silenceable_npc_spell(const abilities::AbilityDefinition& ability,
                                                double cast_duration_s) noexcept {
    if (ability.tags.empty()) {
        // Untagged NPC abilities (e.g. `Undead_Dunir_Cleric_ChainsofSuffocation`)
        // are silenced whenever they have a cast time or are not plain melee swings.
        return cast_duration_s > 0.0 || has_caster_spell_name(ability.name) ||
               !has_basic_melee_name(ability.name);
    }

    // Mis-tagged `ability.basic` caster spells (e.g. `ClayDunzenkell_Mage_ThunderClap`).
    const bool only_basic = std::all_of(ability.tags.begin(), ability.tags.end(), [](const std::string& tag) {
        return to_lower(tag) == "ability.basic";
    });
    if (only_basic && has_caster_spell_name(ability.name) && !has_basic_melee_name(ability.name)) {
        return true;
    }
    return false;
}

AbilityDisableResult NpcSilencePolicy::disabling_effect_for_npc(
    const abilities::AbilityDefinition& ability,
    const std::vector<world::StatusEffect>& standing,
    const abilities::EffectRecordCatalog& effects,
    const abilities::CrowdControlRecordCatalog& crowd_control,
    std::chrono::steady_clock::time_point now,
    double cast_duration_s) {
    const auto base = ability_disabling_effect(ability, standing, effects, crowd_control, now);
    if (base.effect) return base;
    if (!is_silenceable_npc_spell(ability, cast_duration_s)) return {};
    if (const auto* silence = active_silence_effect(standing, effects, crowd_control, now)) {
        return {silence, false};
    }
    return {};
}

}  // namespace aoc::combat
