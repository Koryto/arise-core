// A durability-loss formula through a character's sheet (world/durability_wear.h, docs/durability.md): bodies
// only, the comments and the retail evidence are on the declarations.
#include "world/durability_wear.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <utility>

#include <fmt/format.h>

namespace aoc::world {

ExtraFunction DurabilityFormulaAnswers::hook() const {
    return [answers = *this](std::string_view function,
                             const std::vector<stats::Argument>& args) -> std::optional<float> {
        using stats::ci_equals;
        if (ci_equals(function, "GetItemMaxDurability") && answers.item_max_durability)
            return answers.item_max_durability;
        if (ci_equals(function, "HasAlignment") && answers.alignments) {
            // HasAlignment(<actor>, <alignment record>): the actor is
            // the owner, the only actor a sheet knows.
            if (args.size() < 2 || !args[1].record) return std::nullopt;
            const auto wanted = args[1].record->guid;
            const auto& carried = *answers.alignments;
            return std::find(carried.begin(), carried.end(), wanted) != carried.end() ? 1.0f : 0.0f;
        }
        return answers.next ? answers.next(function, args) : std::nullopt;
    };
}

DurabilityLoss evaluate_durability_loss(const stats::StatDesignData& design, stats::StatSheetInput input,
                                        const std::string& expression, const DurabilityFormulaAnswers& answers,
                                        const std::string& what) {
    DurabilityLoss out;
    if (expression.empty()) return out;   // no formula: no wear
    input.extra = answers.hook();
    stats::StatSheet sheet(design, std::move(input));
    const auto value = sheet.evaluate(expression, what);
    out.errors = sheet.errors();
    if (out.errors.empty() && (!std::isfinite(value) || value < 0.0f))
        out.errors.push_back(fmt::format("{} evaluated to {}", what, value));
    out.value = value;
    return out;
}

DurabilityLoss evaluate_tool_wear(const stats::StatDesignData& design, stats::StatSheetInput input,
                                  const std::string& formula, GatheringRollContext roll, uint32_t seed,
                                  std::optional<float> item_max_durability, const std::string& what) {
    std::mt19937 rng(seed);   // the roll's RandDouble and friends; `roll.extra` keeps a reference to it
    DurabilityFormulaAnswers answers;
    answers.item_max_durability = item_max_durability;
    answers.next = roll.extra(rng);
    return evaluate_durability_loss(design, std::move(input), formula, answers, what);
}

double tool_wear_fallback(std::string_view expression) {
    const auto medium = fmt::format(":{}$", kAxeDurabilityLossMedium);
    return expression.find(medium) != std::string_view::npos ? 2.0 : 1.0;
}

std::string universal_durability_loss_expression(const stats::StatDesignData& design) {
    const auto* formula = design.formula_named(kUniversalDurabilityLoss);
    if (!formula) return {};
    return fmt::format("EvalFormula($#{}:{}$)", stats::kStatFormulaType, formula->id);
}

}  // namespace aoc::world
