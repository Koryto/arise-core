#pragma once
// What an ability does to a character (docs/abilities.md).
//
// `design generator export` follows every ability record into its
// effects and their stat modifiers and writes them to
// `ability-effects.json`:
//
//   ability -> effects -> stat modifiers (which stat, and an expression for
//   how much), plus the effect's own duration expression
//
// The expressions are the design data's own, in the language
// `stats::StatSheet` already evaluates, so nothing here invents a number.
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::abilities {

// One stat an effect changes.
struct EffectStatModifier {
    std::string name;      // the record name, for the log
    uint64_t stat_id = 0;  // which stat it adds to
    std::string value;     // the design data's expression for the amount
};

// One effect an ability applies.
struct AbilityEffect {
    uint64_t id = 0;
    std::string name;
    // The `EffectsIds` (TMap<int32,FEffectId>) key this entry answers to, read
    // from the design data's own `order`: it equals that key for 882 of 882
    // entries checked (`design generator`'s reading of
    // `FAbilityRecordBase::EffectsIds`, which is a map and so has no order of
    // its own beyond the key it iterates by). Only a montage notify naming
    // this key, or a hit applying `id` directly, ever turns an entry on
    // (abilities/effect_lifetime.h, `nothing_puts_it_on`).
    int key = 0;
    std::string duration;  // an expression; empty when the record has none
    std::string skip_at_press_reason;  // non-empty when design/ability-effects.json marks this entry as not applied at the press
    std::vector<EffectStatModifier> stat_modifiers;
};

// Whether a per-press grant of this list entry is skipped outright, rather
// than ever going on through this list: something else in the game's own
// data puts it on instead (a hit's self_effects, an ally-only hit, a reaction,
// or a held spin past cast end). Driven by `skip_at_press_reason` on each
// entry in `design/ability-effects.json` so `apply_ability_effects`,
// `ability_effect_already_applies`, `press_puts_on`, and `press_effects` all
// share one data-driven decision.
inline const char* skipped_at_the_press(const AbilityEffect& effect) {
    return effect.skip_at_press_reason.empty() ? nullptr : effect.skip_at_press_reason.c_str();
}

// Everything one ability applies, in the order the record lists it.
struct AbilityEffects {
    uint64_t ability_id = 0;
    std::string name;
    std::vector<AbilityEffect> effects;

    bool changes_stats() const {
        return std::any_of(effects.begin(), effects.end(),
                           [](const AbilityEffect& effect) { return !effect.stat_modifiers.empty(); });
    }
};

class AbilityEffectCatalog {
public:
    // A missing file leaves the catalog empty, which means abilities are
    // replicated and triggered but change nothing.
    static AbilityEffectCatalog load(const std::filesystem::path& path) {
        AbilityEffectCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        for (const auto& entry : document.value("abilities", nlohmann::json::array())) {
            AbilityEffects abilities;
            const auto id = entry.value("ability_id", std::string{});
            if (id.empty()) continue;
            abilities.ability_id = std::stoull(id, nullptr, 0);
            abilities.name = entry.value("name", std::string{});
            for (const auto& effect_entry : entry.value("effects", nlohmann::json::array())) {
                AbilityEffect effect;
                const auto effect_id = effect_entry.value("effect_id", std::string{});
                if (!effect_id.empty()) effect.id = std::stoull(effect_id, nullptr, 0);
                effect.name = effect_entry.value("name", std::string{});
                effect.key = effect_entry.value("order", 0);
                effect.duration = effect_entry.value("duration", std::string{});
                effect.skip_at_press_reason = effect_entry.value("skip_at_press_reason", std::string{});
                for (const auto& modifier_entry : effect_entry.value("stat_mods", nlohmann::json::array())) {
                    EffectStatModifier modifier;
                    const auto stat = modifier_entry.value("stat_id", std::string{});
                    if (stat.empty()) continue;
                    modifier.stat_id = std::stoull(stat, nullptr, 0);
                    modifier.name = modifier_entry.value("name", std::string{});
                    modifier.value = modifier_entry.value("value", std::string{});
                    effect.stat_modifiers.push_back(std::move(modifier));
                }
                abilities.effects.push_back(std::move(effect));
            }
            catalog.abilities_.push_back(std::move(abilities));
        }
        std::sort(catalog.abilities_.begin(), catalog.abilities_.end(),
                  [](const auto& left, const auto& right) { return left.ability_id < right.ability_id; });
        return catalog;
    }

    bool empty() const { return abilities_.empty(); }
    size_t size() const { return abilities_.size(); }

    const AbilityEffects* find(uint64_t ability_id) const {
        const auto it = std::lower_bound(abilities_.begin(), abilities_.end(), ability_id,
                                         [](const AbilityEffects& entry, uint64_t id) { return entry.ability_id < id; });
        return it != abilities_.end() && it->ability_id == ability_id ? &*it : nullptr;
    }

private:
    std::vector<AbilityEffects> abilities_;
};

// Whether `ability_id`'s own press list puts `effect_id` on the caster: an
// entry `GameServer::apply_ability_effects` actually applies -- one that
// moves a stat and is not `skipped_at_the_press`. What
// `GameServer::ability_effect_already_applies` answers, and what the tests
// pin (`self_key_lands_effects_only`'s census in test_notify_hits.cpp,
// Rogue_Sap in test_effect_engine.cpp) -- one function, so the tests cannot
// drift from the server the way a hand copy once did.
inline bool press_puts_on(const AbilityEffectCatalog& catalog, uint64_t ability_id, uint64_t effect_id) {
    const auto* effects = catalog.find(ability_id);
    if (!effects) return false;
    for (const auto& effect : effects->effects) {
        if (effect.id != effect_id || effect.stat_modifiers.empty()) continue;
        if (skipped_at_the_press(effect)) continue;
        return true;
    }
    return false;
}
}
