#pragma once
// Which montage an expression-gated multi-montage ability (such as Bard_Saga)
// plays, resolved generically from CacheDB's ordered FAoCAbilityRecord.AnimMontages
// export (design/ability-montage-choices.json) rather than a hardcoded table.
#include "abilities/timing_catalog.h"
#include "features/combat/data/montage_choice_catalog.h"

#include <cstdint>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::abilities {

struct SagaChoice {
    std::string expression;
    uint64_t formula_id = 0;
    std::string montage;
};

/// Asset basename of a UE soft object path:
/// "/Game/.../ABLT_Bard_Saga_FlameAndFang.ABLT_Bard_Saga_FlameAndFang" -> "ABLT_Bard_Saga_FlameAndFang".
inline std::string_view montage_asset_name(std::string_view path) {
    if (const auto dot = path.rfind('.'); dot != std::string_view::npos && dot + 1 < path.size())
        return path.substr(dot + 1);
    if (const auto slash = path.rfind('/'); slash != std::string_view::npos && slash + 1 < path.size())
        return path.substr(slash + 1);
    return path;
}

/// First formula record id referenced by `EvalFormula($#table:id$)` in `expression`, or 0.
inline uint64_t formula_id_in_expression(std::string_view expression) {
    const auto fn = expression.find("EvalFormula(");
    if (fn == std::string_view::npos) return 0;
    const auto at = expression.find("$#", fn);
    if (at == std::string_view::npos) return 0;
    const auto colon = expression.find(':', at);
    const auto close = colon == std::string_view::npos ? colon : expression.find('$', colon + 1);
    if (close == std::string_view::npos || close <= colon + 1) return 0;
    try {
        return std::stoull(std::string(expression.substr(colon + 1, close - colon - 1)));
    } catch (const std::exception&) {
        return 0;
    }
}

/// Ordered expression-gated montage choices for `ability` from `design/ability-montage-choices.json`.
inline std::vector<SagaChoice> saga_choices_of(const MontageChoiceCatalog& catalog, std::string_view ability,
                                               uint64_t ability_id = 0) {
    std::vector<SagaChoice> out;
    const auto* entries = catalog.choices_for(ability, ability_id);
    if (!entries) return out;
    out.reserve(entries->size());
    for (const auto& entry : *entries) {
        if (entry.animation_paths.empty()) continue;
        SagaChoice choice;
        choice.expression = entry.expression;
        choice.formula_id = formula_id_in_expression(entry.expression);
        choice.montage = std::string(montage_asset_name(entry.animation_paths.front()));
        out.push_back(std::move(choice));
    }
    return out;
}

/// The step of `timing` that plays `montage`, or -1.
inline int saga_step_of(const AbilityTiming& timing, std::string_view montage) {
    for (size_t i = 0; i < timing.steps.size(); ++i)
        if (timing.steps[i].montage == montage) return static_cast<int>(i);
    return -1;
}

/// The first choice whose expression `holds`, or nullptr when none does.
template <typename Holds>
inline const SagaChoice* select_saga_choice(const std::vector<SagaChoice>& choices, Holds holds) {
    for (const auto& choice : choices)
        if (holds(choice)) return &choice;
    return nullptr;
}

}  // namespace aoc::abilities
