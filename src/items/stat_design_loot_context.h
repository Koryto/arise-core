#pragma once
// The part of a reward expression that reads the stat design data: EvalFormula, EvalEquation, the curve a
// record names, GetTerm, and the names a `$F:Name$` / `$E:Name$` / `$C:Name$` / `$Stat:Name$` reference resolves
// through. A creature's loot (items/creature_loot.h, MobLootContext) and the treasure rewards (items/treasure_loot.h,
// TreasureLootContext) both derive from it, so one reward expression evaluates the same in both: a formula binds its
// terms the same way, and a term nothing binds reads as 0 in both.
//
// Header-only like the MobLootContext it was taken from: event_reward.cpp (aoc_dynamic_events) and the item actions
// build a MobLootContext without linking aoc_items, so a .cpp here would be a new link edge for them.
#include "items/loot_tables.h"
#include "stats/stat_design_data.h"
#include "stats/stat_expression.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::items {

class StatDesignLootContext : public LootExpressionContext {
public:
    /// `design` may be null: every record lookup then answers nothing and every Eval* is refused.
    StatDesignLootContext(std::mt19937_64& random, const stats::StatDesignData* design)
        : LootExpressionContext(random), design_(design) {}

    std::optional<stats::RecordRef> named(std::string_view type, std::string_view name) override {
        if (!design_) return std::nullopt;
        if (type == "F" || type == "Formula")
            if (const auto* f = design_->formula_named(name)) return stats::RecordRef{stats::kStatFormulaType, f->id};
        if (type == "E" || type == "Equation")
            if (const auto* e = design_->equation_named(name)) return stats::RecordRef{stats::kStatEquationType, e->id};
        if (type == "C" || type == "Curve")
            if (const auto* c = design_->curve_named(name)) return stats::RecordRef{stats::kStatCurveType, c->id};
        if (type == "Stat")
            if (const auto* d = design_->definition_named(name)) return stats::RecordRef{stats::kStatTypeDefType, d->id};
        return std::nullopt;
    }

protected:
    /// Every expression a formula, an equation or a term runs goes through here. A context that bounds its
    /// expressions (the treasure rewards cap the recursion and refuse a non-finite result) overrides it.
    virtual float evaluate(std::string_view expression) { return stats::evaluate(expression, *this); }

    const stats::StatCurve& curve_of(const stats::RecordRef& reference) const {
        const auto* curve = design_ ? design_->curve(reference.guid) : nullptr;
        if (!curve) throw stats::ExpressionError("EvalCurve for a curve not in the stat design data");
        return *curve;
    }

    // A formula binds its equation's inputs and evaluates it here, so a function the equation calls is this
    // context's to answer too -- the reward multiplier's rare-spawn term asks DoesNPCContainTag. A term is looked
    // up through every enclosing formula, innermost first, and evaluated outside the formula that binds it (the
    // rule stats::StatSheet and world/npc_effect_context.h keep).
    float formula_of(const stats::RecordRef& reference) {
        const auto* formula = design_ ? design_->formula(reference.guid) : nullptr;
        if (!formula) throw stats::ExpressionError("EvalFormula for a formula not in the stat design data");
        const auto* equation = design_->equation(formula->equation);
        if (!equation) throw stats::ExpressionError("formula " + formula->name + " names no equation");
        scope_.push_back(formula);
        struct Pop { std::vector<const stats::StatFormula*>& scope; ~Pop() { scope.pop_back(); } } pop{scope_};
        return evaluate(equation->equation);
    }
    float equation_of(const stats::RecordRef& reference) {
        const auto* equation = design_ ? design_->equation(reference.guid) : nullptr;
        if (!equation) throw stats::ExpressionError("EvalE for an equation not in the stat design data");
        return evaluate(equation->equation);
    }
    float term_of(const stats::RecordRef& reference) {
        for (size_t depth = scope_.size(); depth > 0; --depth) {
            const auto& bound = scope_[depth - 1]->terms;
            const auto it = std::find_if(bound.begin(), bound.end(),
                                         [&](const stats::StatTerm& term) { return term.id == reference.guid; });
            if (it == bound.end()) continue;
            auto held = std::move(scope_);
            scope_.assign(held.begin(), held.begin() + static_cast<std::ptrdiff_t>(depth - 1));
            float value = 0;
            try { value = evaluate(it->value); }
            catch (...) { scope_ = std::move(held); throw; }
            scope_ = std::move(held);
            return value;
        }
        return 0;  // an optional input nothing binds reads as nothing
    }

private:
    const stats::StatDesignData* design_;
    std::vector<const stats::StatFormula*> scope_;
};

} // namespace aoc::items
