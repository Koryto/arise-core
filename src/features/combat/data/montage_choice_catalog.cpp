#include "features/combat/data/montage_choice_catalog.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <nlohmann/json.hpp>

namespace aoc::abilities {

const std::vector<MontageChoice>* MontageChoiceCatalog::choices_for(std::string_view ability, uint64_t ability_id) const {
    const auto found = abilities_.find(ability);
    if (found == abilities_.end()) return nullptr;
    if (ability_id != 0) {
        if (const auto id = ability_ids_.find(ability); id != ability_ids_.end() && id->second != 0 && id->second != ability_id)
            return nullptr;
    }
    return &found->second;
}

bool MontageChoiceCatalog::has_instant(std::string_view ability, uint64_t ability_id) const {
    const auto* choices = choices_for(ability, ability_id);
    return choices && std::any_of(choices->begin(), choices->end(),
        [](const MontageChoice& choice) { return choice.animation_paths.empty(); });
}

MontageChoiceCatalog MontageChoiceCatalog::load(const std::filesystem::path& path) {
    MontageChoiceCatalog catalog;
    std::ifstream input(path);
    if (!input) return catalog;
    nlohmann::json document;
    input >> document;
    const auto abilities = document.value("abilities", nlohmann::json::object());
    for (const auto& [name, ability] : abilities.items()) {
        if (const auto id_text = ability.value("ability_id", std::string{}); !id_text.empty())
            catalog.ability_ids_[name] = std::stoull(id_text, nullptr, 0);
        auto& choices = catalog.abilities_[name];
        for (const auto& entry : ability.at("choices"))
            choices.push_back({entry.value("expression", ""),
                entry.value("animation_paths", std::vector<std::string>{}),
                entry.value("targeting_key", 0), entry.value("hit_keys", std::vector<int>{})});
    }
    return catalog;
}

MontageChoiceResult MontageChoiceCatalog::select(std::string_view ability,
    const std::function<std::optional<double>(const std::string&)>& evaluate, uint64_t ability_id) const {
    const auto* choices = choices_for(ability, ability_id);
    if (!choices) return {};
    for (const auto& choice : *choices) {
        if (choice.expression.empty()) return {&choice, true, false};
        const auto holds = evaluate(choice.expression);
        // An unread earlier alternative cannot safely be skipped in favor
        // of a later one. The caller can report the refused expression.
        if (!holds || !std::isfinite(*holds)) return {nullptr, true, true};
        if (*holds != 0.0) return {&choice, true, false};
    }
    return {nullptr, true, false};
}

int MontageChoiceCatalog::resolve_animated_aoe_step(std::string_view ability, int requested,
    const std::function<bool(size_t)>& is_locked_melee_step,
    const std::function<std::optional<double>(const std::string&)>& evaluate, uint64_t ability_id) const {
    const auto* choices = choices_for(ability, ability_id);
    if (!choices || choices->empty()) return requested;
    const size_t idx = requested >= 0 && static_cast<size_t>(requested) < choices->size()
        ? static_cast<size_t>(requested) : 0;
    if (is_locked_melee_step(idx)) return requested;
    const auto& current = (*choices)[idx];
    if (current.expression.empty()) return requested;
    const auto current_val = evaluate(current.expression);
    // Fail open when the server cannot evaluate the authored expression, or when it holds.
    if (!current_val || !std::isfinite(*current_val) || *current_val != 0.0) return requested;
    for (size_t i = 0; i < choices->size(); ++i) {
        if (!is_locked_melee_step(i)) continue;
        const auto& candidate = (*choices)[i];
        if (candidate.expression.empty()) return static_cast<int>(i);
        const auto val = evaluate(candidate.expression);
        if (val && std::isfinite(*val) && *val != 0.0) return static_cast<int>(i);
    }
    return requested;
}

}  // namespace aoc::abilities
