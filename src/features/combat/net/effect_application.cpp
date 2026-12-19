#include "features/combat/net/effect_application.h"

#include "abilities/crowd_control_record_catalog.h"
#include "abilities/effect_record_catalog.h"
#include "features/combat/data/healing_critical.h"
#include "net/effect_engine.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace aoc::net {
namespace {
bool same_tag(const std::string& a, const std::string& b) {
    // Native compares FNames exactly, without gameplay-tag parent matching.
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
    });
}
}

std::optional<uint8_t> price_effect_application(
    EffectEngine& engine, const abilities::EffectRecordCatalog& records,
    const abilities::CrowdControlRecordCatalog& controls, const abilities::EffectRecord& incoming,
    uint64_t actor, const world::EffectUse& use, const world::ReactionEvent& event,
    const std::vector<std::pair<uint64_t, double>>& hit_terms, PreparedEffectPhase phase,
    std::chrono::steady_clock::time_point now, const EffectApplicationState& state,
    const std::function<uint16_t()>& draw_word, std::string* unavailable) {
    if (unavailable) unavailable->clear();
    const auto unknown = [&](const std::string& reason) -> std::optional<uint8_t> {
        if (unavailable) *unavailable = reason;
        return std::nullopt;
    };
    if (!actor || !state.instigator_actor) return unknown("actual effect actors unavailable");
    if (!incoming.application_roll) return unknown("effect application-roll metadata unavailable");

    // GetEffect in the native resistance context is the incoming record,
    // not the standing effect that carries ResistancesIds (14613B83C..8A2).
    // Bind record identity/category/tags through the existing shared context.
    world::StatusEffect record;
    record.name = incoming.name;
    record.record = incoming.id;
    record.tags = incoming.tags;
    record.category = incoming.category;
    const auto number = [&](const std::string& expression) -> std::optional<double> {
        const auto value = engine.number_of(expression, actor, now, incoming.name, &use,
            &incoming.tags, &event, &record, &hit_terms, false, false,
            &incoming, &controls, state.incoming_snare);
        return value && std::isfinite(*value) ? value : std::nullopt;
    };

    // Native14611B193 supplies false as the default for an empty Immune.
    const auto& rules = *incoming.application_roll;
    if (!rules.immune.empty()) {
        const auto immune = number(rules.immune);
        if (!immune) return unknown("effect Immune expression unavailable");
        if (*immune != 0) return uint8_t{2};
    }

    // Native Boss and SuperArmour checks only veto CC; neither can
    // rescue this definite noncombatant veto. Every possible value of
    // those unknown fields therefore returns Immune2, with no resistance
    // draw. Preserve the earlier Immune expression and its evaluation.
    const auto* definite_control = incoming.crowd_control_id
        ? controls.find(incoming.crowd_control_id) : nullptr;
    if (actor != state.instigator_actor && definite_control
        && definite_control->ignore_noncombatant_immunity == false
        && definite_noncombatant_cc_immunity(state))
        return uint8_t{2};

    if (!incoming.tags.empty()) {
        const auto& ignored = records.boss_ignore_tags();
        if (!ignored) return unknown("profile Boss ignore-tag metadata unavailable");
        const bool tagged = std::any_of(incoming.tags.begin(), incoming.tags.end(), [&](const auto& tag) {
            return std::any_of(ignored->begin(), ignored->end(), [&](const auto& entry) {
                return same_tag(tag, entry);
            });
        });
        if (tagged) {
            if (!state.target_boss) return unknown("target Boss actor tag unavailable");
            if (*state.target_boss) return uint8_t{2};
        }
    }

    if (incoming.crowd_control_id) {
        const auto* control = controls.find(incoming.crowd_control_id);
        if (!control || !control->ignore_noncombatant_immunity)
            return unknown("crowd-control immunity metadata unavailable");
        // Native14611AF00 returns whether crowd control is allowed. Boss
        // precedes self, and SuperArmour precedes the ignore-NC flag.
        if (!state.target_boss) return unknown("target Boss actor tag unavailable");
        if (*state.target_boss) return uint8_t{2};
        if (actor != state.instigator_actor) {
            if (!state.target_super_armour) return unknown("target SuperArmour defense state unavailable");
            if (*state.target_super_armour) return uint8_t{2};
            if (!*control->ignore_noncombatant_immunity) {
                const bool known_noncharacter = (state.instigator_base_character && !*state.instigator_base_character)
                    || (state.target_base_character && !*state.target_base_character);
                if (!known_noncharacter) {
                    if (!state.instigator_base_character || !state.target_base_character)
                        return unknown("crowd-control actor character types unavailable");
                    if (!state.alignment_noncombatant_immunity)
                        return unknown("resolved alignment noncombatant immunity unavailable");
                    if (*state.alignment_noncombatant_immunity) {
                        if (!state.target_combatant) return unknown("target Combatant alignment unavailable");
                        if (!*state.target_combatant) {
                            if (!state.target_corrupted) return unknown("target Corrupted alignment unavailable");
                            if (!*state.target_corrupted) return uint8_t{2};
                        }
                    }
                }
            }
        }
    }

    // Native14611B2D2 casts only the recipient to ABaseCharacter and tests
    // its actual dead flag, then bPersistsThroughDeath(+2F8).
    if (!incoming.persists_through_death) {
        if (!state.target_base_character) return unknown("target character type unavailable");
        if (*state.target_base_character) {
            if (!state.target_dead) return unknown("target dead state unavailable");
            if (*state.target_dead) return uint8_t{2};
        }
    }
    if (phase == PreparedEffectPhase::Apply) return uint8_t{0};

    const auto& rate_expression = records.resist_rate_of(incoming);
    if (!rules.override_default_rate && rate_expression.empty())
        return unknown("default effect resistance metadata unavailable");
    const auto rate = rate_expression.empty() ? std::optional<double>(0) : number(rate_expression);
    if (!rate || !std::isfinite(static_cast<float>(*rate)))
        return unknown("effect resistance rate unavailable");
    if (!draw_word) return unknown("effect resistance random word unavailable");
    // Same helper14613B620 as existing critical rolls: one fresh native
    // quantized draw even when the authored/default rate is zero.
    if (combat::healing_critical_roll(static_cast<float>(*rate), draw_word())) return uint8_t{1};

    if (!state.standing_effects) return unknown("target standing effects unavailable");
    for (const auto& held : *state.standing_effects) {
        if (held.removed || held.stacks <= 0 || held.applied > now
            || (held.expires.time_since_epoch().count() && held.expires <= now)) continue;
        const auto* carrier = held.record ? records.find_by_id(held.record) : records.find(held.name);
        if (!carrier || !carrier->resistances)
            return unknown("standing effect resistance metadata unavailable: " + held.name);
        for (const auto& resistance : *carrier->resistances) {
            if (resistance.effect_filter.empty() || resistance.proc_rate.empty())
                return unknown("standing resistance expression unavailable: " + resistance.name);
            const auto applies = number(resistance.effect_filter);
            if (!applies) return unknown("standing resistance filter unavailable: " + resistance.name);
            if (*applies == 0) continue;
            const auto proc = number(resistance.proc_rate);
            if (!proc || !std::isfinite(static_cast<float>(*proc)))
                return unknown("standing resistance rate unavailable: " + resistance.name);
            if (combat::healing_critical_roll(static_cast<float>(*proc), draw_word())) return uint8_t{1};
        }
    }
    return uint8_t{0};
}

} // namespace aoc::net
