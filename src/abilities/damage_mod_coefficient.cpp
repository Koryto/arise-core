// Holds the bodies moved out of damage_mod_coefficient.h.
// The header's own file comment explains the thing.
#include "abilities/damage_mod_coefficient.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace aoc::abilities {

DamageModCoefficient damage_mod_coefficient(const EffectMagnitude& magnitude,
                                            aoc::stats::ExpressionContext& context,
                                            uint64_t formula_id,
                                            std::string_view formula_name,
                                            std::string_view base_name, bool have_hit_context,
                                            bool reads_penetration) {
    DamageModCoefficient out;
    const auto bindings = magnitude.bindings();
    // Static catalog reads have no event. A landing that supplied the
    // actual hit context can evaluate Flare's per-recipient share, while
    // retaining the same formula-linearity and binding checks below.
    if (magnitude.reads_hit_event() && !have_hit_context) {
        out.refused = magnitude.name + " reads the hit event; no static coefficient";
        return out;
    }
    // A term the export lost the id of: `EffectMagnitude::bindings` only
    // keeps a term whose id is not zero, so fewer bindings than terms means
    // one has none. 628 of design/effect-records.json's magnitudes carry a
    // `terms` array, all 628 carry a `term_ids` one the same length, and none
    // of the 628 has a zero id in it, so nothing in the game's own data is
    // refused by this today (`test_npc_attack_catalog`'s census, which fails
    // this comment first if a regenerated export ever does).
    if (bindings.size() != magnitude.terms.size()) {
        out.refused = magnitude.name + " binds a term without an id";
        return out;
    }
    // A bound term is the magnitude's own when its value or another of its
    // bindings asks for it by id; `base_name` is the formula's own, read
    // below. Anything else bound is an input of the formula this does not
    // model.
    const auto asked = [&](uint64_t id) {
        const auto spelled = ":" + std::to_string(id) + "$";
        if (magnitude.value.find(spelled) != std::string::npos) return true;
        return std::any_of(bindings.begin(), bindings.end(),
                           [&](const auto& bound) { return bound.second.find(spelled) != std::string::npos; });
    };
    const std::string* base = nullptr;
    const std::string* penetration = nullptr;
    for (const auto& [id, expression] : bindings) {
        if (id == EffectMagnitude::kBaseTerm) {
            base = &expression;
        } else if (reads_penetration && id == kPenetrationTerm && !asked(id)) {
            penetration = &expression;
        } else if (!asked(id)) {
            out.refused = magnitude.name + " binds an input of " + std::string(formula_name) + " other than " +
                          std::string(base_name) + "; no coefficient";
            return out;
        }
    }
    // The formula stands in for `EvalFormula`/`EvalF` of `formula_id`,
    // standing at whatever `evaluate` below asks; a bound term stands in for
    // `GetTerm` of its own id, evaluated back through this same stand-in so
    // a term that names the formula itself is read consistently too.
    // Everything else -- `GetInstigator()`, `GetNpcEliteRank`,
    // `GetEffectCount`, a stat -- passes straight through to `context`.
    struct StandIn final : aoc::stats::ExpressionContext {
        StandIn(aoc::stats::ExpressionContext& context,
               const std::vector<std::pair<uint64_t, std::string>>& bindings, uint64_t formula_id)
            : context(context), bindings(bindings), formula_id(formula_id) {}
        aoc::stats::ExpressionContext& context;
        const std::vector<std::pair<uint64_t, std::string>>& bindings;
        uint64_t formula_id;
        float damage_mod = 1.0f;
        bool damage_mod_asked = false;
        // (playtest 8ddb21fc) The rolls the first evaluation made, replayed by
        // the next ones. A magnitude that rolls -- `Rogue_Caltrops_Tick` is
        // `Lerp(min, max, RandDouble()) * EvalFormula(DamageMod)`, 0.2 to 0.35
        // a bite -- is linear in the formula for any one roll, but the check
        // below evaluates it twice, and two fresh rolls never came out one
        // double the other: every Caltrops bite was refused its coefficient
        // and dealt nothing. Replayed, both evaluations see the same roll, the
        // check holds, and each landing still rolls its own.
        std::vector<float> rolls;
        size_t next_roll = 0;
        bool replaying = false;
        float call(std::string_view function, const std::vector<aoc::stats::Argument>& arguments) override {
            if ((function == "EvalFormula" || function == "EvalF") && arguments.size() == 1 &&
                arguments[0].record && arguments[0].record->guid == formula_id) {
                damage_mod_asked = true;
                return damage_mod;
            }
            if (function.rfind("Rand", 0) == 0) {
                if (replaying && next_roll < rolls.size()) return rolls[next_roll++];
                const auto rolled = context.call(function, arguments);
                if (!replaying) rolls.push_back(rolled);
                return rolled;
            }
            if (function == "GetTerm" && arguments.size() == 1 && arguments[0].record)
                for (const auto& [id, expression] : bindings)
                    if (id == arguments[0].record->guid) return aoc::stats::evaluate(expression, *this);
            return context.call(function, arguments);
        }
        std::optional<aoc::stats::RecordRef> named(std::string_view type, std::string_view name) override {
            return context.named(type, name);
        }
    } stand_in(context, bindings, formula_id);
    // An exception's own text, kept for the refusal a bad evaluation leaves
    // -- linear-check and Base failures without one get a plainer reason.
    std::string trouble;
    const auto evaluate = [&](const std::string& source, float at, bool require_named) -> std::optional<double> {
        stand_in.damage_mod = at;
        stand_in.damage_mod_asked = false;
        try {
            const auto value = static_cast<double>(aoc::stats::evaluate(source, stand_in));
            if ((require_named && !stand_in.damage_mod_asked) || !std::isfinite(value)) return std::nullopt;
            return value;
        } catch (const std::exception& ex) {
            trouble = ex.what();
            return std::nullopt;
        }
    };
    const auto one = evaluate(magnitude.value, 1.0f, true);
    stand_in.replaying = true;   // the second evaluation sees the first one's rolls
    stand_in.next_roll = 0;
    const auto two = evaluate(magnitude.value, 2.0f, true);
    stand_in.next_roll = 0;
    if (!one || !two || !(*one > 0) || std::abs(*two - 2.0 * *one) > 1e-5 * *one) {
        out.refused = trouble.empty()
                          ? magnitude.name + " is not linear in " + std::string(formula_name) + "; no coefficient"
                          : magnitude.name + " has no coefficient here: " + trouble;
        return out;
    }
    if (penetration) {
        const auto share = evaluate(*penetration, 1.0f, false);
        if (!share || !(*share > 0) || *share > 1) {
            out.refused = magnitude.name + "'s Pen does not read a share of mitigation (0 to 1]";
            return out;
        }
        out.penetration = *share;
    }
    if (!base) {
        out.value = *one;
        return out;
    }
    const auto scale = evaluate(*base, 1.0f, false);
    if (!scale || !(*scale > 0)) {
        out.refused = trouble.empty()
                          ? magnitude.name + "'s " + std::string(base_name) + " does not read a positive number"
                          : magnitude.name + " has no coefficient here: " + trouble;
        return out;
    }
    out.value = *one * *scale;
    return out;
}

}  // namespace aoc::abilities
