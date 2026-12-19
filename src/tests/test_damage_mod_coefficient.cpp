// An ability magnitude's damage or healing modifier coefficient across Base bindings, linearity checks and refusal paths.
#include "abilities/damage_mod_coefficient.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#undef NDEBUG
#include <cassert>
#include <utility>

namespace {

using aoc::abilities::damage_mod_coefficient;
using aoc::abilities::DamageModCoefficient;
using aoc::abilities::EffectMagnitude;
using aoc::abilities::kPenetrationTerm;

struct FakeContext : aoc::stats::ExpressionContext {
    std::map<std::string, float> function_values;
    std::map<uint64_t, float> term_values;
    std::map<uint64_t, float> formula_values;
    std::vector<std::string> calls_received;

    float call(std::string_view function, const std::vector<aoc::stats::Argument>& arguments) override {
        calls_received.emplace_back(function);
        if (function == "GetTerm" && arguments.size() == 1 && arguments[0].record) {
            const auto it = term_values.find(arguments[0].record->guid);
            if (it != term_values.end()) return it->second;
            throw aoc::stats::ExpressionError("unknown term " + std::to_string(arguments[0].record->guid));
        }
        if ((function == "EvalFormula" || function == "EvalF") && arguments.size() == 1 && arguments[0].record) {
            const auto it = formula_values.find(arguments[0].record->guid);
            if (it != formula_values.end()) return it->second;
            throw aoc::stats::ExpressionError("unknown formula " + std::to_string(arguments[0].record->guid));
        }
        const auto it = function_values.find(std::string(function));
        if (it != function_values.end()) return it->second;
        throw aoc::stats::ExpressionError("unknown function " + std::string(function));
    }

    std::optional<aoc::stats::RecordRef> named(std::string_view type, std::string_view name) override {
        if (type == "Stat" && name == "Strength") {
            return aoc::stats::RecordRef{1, 5001};
        }
        return std::nullopt;
    }
};

const std::string kDamageModRef = "$#1:" + std::to_string(EffectMagnitude::kDamageModFormulaId) + "$";
const std::string kHealingModRef = "$#1:" + std::to_string(EffectMagnitude::kHealingModFormulaId) + "$";

EffectMagnitude make_magnitude(std::string name, std::string value,
                               std::vector<std::string> terms = std::vector<std::string>{},
                               std::vector<uint64_t> term_ids = std::vector<uint64_t>{}) {
    EffectMagnitude mag;
    mag.name = std::move(name);
    mag.value = std::move(value);
    mag.terms = std::move(terms);
    mag.term_ids = std::move(term_ids);
    return mag;
}

static void test_term_id_integrity_and_lost_ids() {
    FakeContext context;
    // A magnitude with terms but empty term_ids refuses as a term without an id.
    const auto lost_all = make_magnitude("LostAllIds", "EvalFormula(" + kDamageModRef + ")",
                                         std::vector<std::string>{"1.5"},
                                         std::vector<uint64_t>{});
    const auto res_all = damage_mod_coefficient(lost_all, context);
    assert(!res_all.value.has_value());
    assert(res_all.refused == "LostAllIds binds a term without an id");

    // A magnitude with a term whose id is zero refuses as a term without an id.
    const auto zero_id = make_magnitude("ZeroId", "EvalFormula(" + kDamageModRef + ")",
                                        std::vector<std::string>{"2.0"},
                                        std::vector<uint64_t>{0});
    const auto res_zero = damage_mod_coefficient(zero_id, context);
    assert(!res_zero.value.has_value());
    assert(res_zero.refused == "ZeroId binds a term without an id");

    // Fewer term_ids than terms refuses as a term without an id.
    const auto fewer_ids = make_magnitude("FewerIds", "EvalFormula(" + kDamageModRef + ")",
                                          std::vector<std::string>{"1.0", "2.0"},
                                          std::vector<uint64_t>{EffectMagnitude::kBaseTerm});
    const auto res_fewer = damage_mod_coefficient(fewer_ids, context);
    assert(!res_fewer.value.has_value());
    assert(res_fewer.refused == "FewerIds binds a term without an id");
}

static void test_no_base_binding_defaults_to_one() {
    FakeContext context;
    // Status_BurningStatTick_DealDmg: binds no Base, coefficient defaults to 1.0 (damage_mod_coefficient.h:26-27).
    const auto burn = make_magnitude("Status_BurningStatTick_DealDmg",
                                     "EvalFormula(" + kDamageModRef + ")");
    const auto res_burn = damage_mod_coefficient(burn, context);
    assert(res_burn.value.has_value());
    assert(*res_burn.value == 1.0);
    assert(res_burn.refused.empty());

    // Formula multiplied by 1.5 with no Base bound reads 1.5.
    const auto scaled = make_magnitude("FormulaScaledNoBase",
                                       "1.5 * EvalFormula(" + kDamageModRef + ")");
    const auto res_scaled = damage_mod_coefficient(scaled, context);
    assert(res_scaled.value.has_value());
    assert(*res_scaled.value == 1.5);
    assert(res_scaled.refused.empty());
}

static void test_base_binding_scales_coefficient() {
    FakeContext context;
    // Fighter_Leapstrike_Damage: formula alone with Base 2.25 reads 2.25 (damage_mod_coefficient.h:31-32).
    const auto leapstrike = make_magnitude("Fighter_Leapstrike_Damage",
                                           "EvalFormula(" + kDamageModRef + ")",
                                           std::vector<std::string>{"2.25"},
                                           std::vector<uint64_t>{EffectMagnitude::kBaseTerm});
    const auto res_leap = damage_mod_coefficient(leapstrike, context);
    assert(res_leap.value.has_value());
    assert(*res_leap.value == 2.25);
    assert(res_leap.refused.empty());

    // PitchfireRaider_PitchfireCleave_Damage: 1.1 * formula with Base 1.0 reads 1.1 (damage_mod_coefficient.h:32-33).
    const auto pitchfire = make_magnitude("PitchfireRaider_PitchfireCleave_Damage",
                                          "1.1 * EvalFormula(" + kDamageModRef + ")",
                                          std::vector<std::string>{"1.0"},
                                          std::vector<uint64_t>{EffectMagnitude::kBaseTerm});
    const auto res_pitch = damage_mod_coefficient(pitchfire, context);
    assert(res_pitch.value.has_value());
    assert(std::abs(*res_pitch.value - 1.1) < 1e-6);
    assert(res_pitch.refused.empty());

    // Base expression evaluated against context scales coefficient.
    context.function_values["GetInstigator"] = 1.0f;
    context.function_values["GetStat"] = 10.0f;
    const auto dynamic_base = make_magnitude("DynamicBase",
                                             "EvalFormula(" + kDamageModRef + ") * 2.0",
                                             std::vector<std::string>{"GetStat(GetInstigator(), $Stat:Strength$) * 0.5"},
                                             std::vector<uint64_t>{EffectMagnitude::kBaseTerm});
    const auto res_dyn = damage_mod_coefficient(dynamic_base, context);
    assert(res_dyn.value.has_value());
    assert(*res_dyn.value == 10.0);
    assert(res_dyn.refused.empty());
}

static void test_base_non_positive_or_error_refused() {
    FakeContext context;
    // Base evaluating to zero is refused as not reading a positive number.
    const auto zero_base = make_magnitude("ZeroBase",
                                          "EvalFormula(" + kDamageModRef + ")",
                                          std::vector<std::string>{"0.0"},
                                          std::vector<uint64_t>{EffectMagnitude::kBaseTerm});
    const auto res_zero = damage_mod_coefficient(zero_base, context);
    assert(!res_zero.value.has_value());
    assert(res_zero.refused == "ZeroBase's Base does not read a positive number");

    // Base evaluating to a negative number is refused as not reading a positive number.
    const auto neg_base = make_magnitude("NegBase",
                                         "EvalFormula(" + kDamageModRef + ")",
                                         std::vector<std::string>{"-2.5"},
                                         std::vector<uint64_t>{EffectMagnitude::kBaseTerm});
    const auto res_neg = damage_mod_coefficient(neg_base, context);
    assert(!res_neg.value.has_value());
    assert(res_neg.refused == "NegBase's Base does not read a positive number");

    // Base evaluation throwing an exception carries the error message.
    const auto throwing_base = make_magnitude("ThrowingBase",
                                              "EvalFormula(" + kDamageModRef + ")",
                                              std::vector<std::string>{"UnknownBaseFunc()"},
                                              std::vector<uint64_t>{EffectMagnitude::kBaseTerm});
    const auto res_throw = damage_mod_coefficient(throwing_base, context);
    assert(!res_throw.value.has_value());
    assert(res_throw.refused == "ThrowingBase has no coefficient here: unknown function UnknownBaseFunc");

    // Custom base_name parameter names BV in the refusal message.
    const auto custom_bv = make_magnitude("CustomBvRefuse",
                                          "EvalFormula(" + kHealingModRef + ")",
                                          std::vector<std::string>{"0.0"},
                                          std::vector<uint64_t>{EffectMagnitude::kBaseTerm});
    const auto res_bv = damage_mod_coefficient(custom_bv, context, EffectMagnitude::kHealingModFormulaId, "HealingMod", "BV");
    assert(!res_bv.value.has_value());
    assert(res_bv.refused == "CustomBvRefuse's BV does not read a positive number");
}

static void test_asked_vs_unasked_terms_refusal() {
    FakeContext context;
    // Hippo_Charge_Damage: binds penetration 0.2 which is not asked, refused (damage_mod_coefficient.h:39-42).
    const auto hippo = make_magnitude("Hippo_Charge_Damage",
                                      "3.0 * EvalFormula(" + kDamageModRef + ")",
                                      std::vector<std::string>{"0.2"},
                                      std::vector<uint64_t>{99999ULL});
    const auto res_hippo = damage_mod_coefficient(hippo, context);
    assert(!res_hippo.value.has_value());
    assert(res_hippo.refused == "Hippo_Charge_Damage binds an input of DamageMod other than Base; no coefficient");

    // M4b: the Pen term itself, read only when the caller asks (a creature's reader): the value is the formula's,
    // the share kept beside it. A player's reader still refuses it; a Pen that is no share refuses too.
    const auto pen = make_magnitude("Hippo_Charge_Damage", "3.0 * EvalFormula(" + kDamageModRef + ")",
                                    std::vector<std::string>{"0.2"}, std::vector<uint64_t>{kPenetrationTerm});
    const auto refused_pen = damage_mod_coefficient(pen, context);
    assert(!refused_pen.value && !refused_pen.penetration);
    const auto read_pen =
        damage_mod_coefficient(pen, context, EffectMagnitude::kDamageModFormulaId, "DamageMod", "Base", false, true);
    assert(read_pen.value && std::abs(*read_pen.value - 3.0) < 1e-6 && read_pen.refused.empty());
    assert(read_pen.penetration && std::abs(*read_pen.penetration - 0.2) < 1e-6);
    const auto beetle = make_magnitude("Beetle_HornAttack_Damage", "0.85 * EvalFormula(" + kDamageModRef + ")",
                                       std::vector<std::string>{"2", "0.9"},
                                       std::vector<uint64_t>{EffectMagnitude::kBaseTerm, kPenetrationTerm});
    const auto read_beetle =
        damage_mod_coefficient(beetle, context, EffectMagnitude::kDamageModFormulaId, "DamageMod", "Base", false, true);
    assert(read_beetle.value && std::abs(*read_beetle.value - 1.7) < 1e-6);
    assert(read_beetle.penetration && std::abs(*read_beetle.penetration - 0.9) < 1e-6);
    assert(!damage_mod_coefficient(beetle, context).value);
    const auto too_much = make_magnitude("TooMuch", "EvalFormula(" + kDamageModRef + ")", std::vector<std::string>{"1.5"},
                                         std::vector<uint64_t>{kPenetrationTerm});
    const auto refused_share =
        damage_mod_coefficient(too_much, context, EffectMagnitude::kDamageModFormulaId, "DamageMod", "Base", false, true);
    assert(!refused_share.value && refused_share.refused == "TooMuch's Pen does not read a share of mitigation (0 to 1]");

    // Custom formula_name and base_name are formatted in the unasked term refusal message.
    const auto res_hippo_custom = damage_mod_coefficient(hippo, context, EffectMagnitude::kDamageModFormulaId, "CustomMod", "CustomBase");
    assert(!res_hippo_custom.value.has_value());
    assert(res_hippo_custom.refused == "Hippo_Charge_Damage binds an input of CustomMod other than CustomBase; no coefficient");

    // Term id substring match boundary: id 12 is not asked when value asks for id 123.
    const auto sub_term = make_magnitude("SubTerm",
                                         "EvalFormula(" + kDamageModRef + ") * GetTerm($#1:123$)",
                                         std::vector<std::string>{"2.0"},
                                         std::vector<uint64_t>{12ULL});
    const auto res_sub = damage_mod_coefficient(sub_term, context);
    assert(!res_sub.value.has_value());
    assert(res_sub.refused == "SubTerm binds an input of DamageMod other than Base; no coefficient");

    // Term asked in magnitude.value is accepted and evaluated.
    const auto asked_val = make_magnitude("AskedInValue",
                                          "EvalFormula(" + kDamageModRef + ") * GetTerm($#1:123$)",
                                          std::vector<std::string>{"2.5"},
                                          std::vector<uint64_t>{123ULL});
    const auto res_val = damage_mod_coefficient(asked_val, context);
    assert(res_val.value.has_value());
    assert(*res_val.value == 2.5);
    assert(res_val.refused.empty());

    // Term asked in another bound term is accepted and evaluated.
    const auto asked_nested = make_magnitude("AskedNested",
                                             "EvalFormula(" + kDamageModRef + ") * GetTerm($#1:100$)",
                                             std::vector<std::string>{"GetTerm($#1:200$) * 2.0", "1.5"},
                                             std::vector<uint64_t>{100ULL, 200ULL});
    const auto res_nested = damage_mod_coefficient(asked_nested, context);
    assert(res_nested.value.has_value());
    assert(*res_nested.value == 3.0);
    assert(res_nested.refused.empty());

    // Term asked in Base term expression is accepted and evaluated.
    const auto asked_in_base = make_magnitude("AskedInBase",
                                              "EvalFormula(" + kDamageModRef + ")",
                                              std::vector<std::string>{"GetTerm($#1:300$) * 2.0", "1.5"},
                                              std::vector<uint64_t>{EffectMagnitude::kBaseTerm, 300ULL});
    const auto res_in_base = damage_mod_coefficient(asked_in_base, context);
    assert(res_in_base.value.has_value());
    assert(*res_in_base.value == 3.0);
    assert(res_in_base.refused.empty());
}

static void test_formula_presence_and_linearity() {
    FakeContext context;
    // Missing formula reference in value refuses as not linear in formula.
    const auto no_formula = make_magnitude("NoFormula", "10.0");
    const auto res_no_f = damage_mod_coefficient(no_formula, context);
    assert(!res_no_f.value.has_value());
    assert(res_no_f.refused == "NoFormula is not linear in DamageMod; no coefficient");

    // Custom formula name used when formula is missing.
    const auto res_no_f_custom = damage_mod_coefficient(no_formula, context, EffectMagnitude::kDamageModFormulaId, "CustomMod");
    assert(!res_no_f_custom.value.has_value());
    assert(res_no_f_custom.refused == "NoFormula is not linear in CustomMod; no coefficient");

    // EvalF alias is recognized as formula presence and evaluates linearly.
    const auto eval_f = make_magnitude("EvalFAlias",
                                       "EvalF(" + kDamageModRef + ") * 3.5");
    const auto res_eval_f = damage_mod_coefficient(eval_f, context);
    assert(res_eval_f.value.has_value());
    assert(*res_eval_f.value == 3.5);
    assert(res_eval_f.refused.empty());

    // Value evaluating to zero at DamageMod 1.0 refuses as not linear.
    const auto zero_val = make_magnitude("ZeroVal",
                                         "EvalFormula(" + kDamageModRef + ") * 0.0");
    const auto res_zero = damage_mod_coefficient(zero_val, context);
    assert(!res_zero.value.has_value());
    assert(res_zero.refused == "ZeroVal is not linear in DamageMod; no coefficient");

    // Value evaluating to negative at DamageMod 1.0 refuses as not linear.
    const auto neg_val = make_magnitude("NegVal",
                                        "EvalFormula(" + kDamageModRef + ") * -1.0");
    const auto res_neg = damage_mod_coefficient(neg_val, context);
    assert(!res_neg.value.has_value());
    assert(res_neg.refused == "NegVal is not linear in DamageMod; no coefficient");

    // Constant offset added to formula makes it non-linear and is refused.
    const auto non_linear = make_magnitude("NonLinear",
                                           "EvalFormula(" + kDamageModRef + ") + 1.0");
    const auto res_nl = damage_mod_coefficient(non_linear, context);
    assert(!res_nl.value.has_value());
    assert(res_nl.refused == "NonLinear is not linear in DamageMod; no coefficient");

    // Small offset just inside 1e-5 linearity tolerance passes.
    const auto inside_tol = make_magnitude("InsideTol",
                                           "EvalFormula(" + kDamageModRef + ") + 0.000005");
    const auto res_inside = damage_mod_coefficient(inside_tol, context);
    assert(res_inside.value.has_value());
    assert(std::abs(*res_inside.value - 1.000005) < 1e-5);
    assert(res_inside.refused.empty());

    // Small offset just outside 1e-5 linearity tolerance is refused.
    const auto outside_tol = make_magnitude("OutsideTol",
                                            "EvalFormula(" + kDamageModRef + ") + 0.00005");
    const auto res_outside = damage_mod_coefficient(outside_tol, context);
    assert(!res_outside.value.has_value());
    assert(res_outside.refused == "OutsideTol is not linear in DamageMod; no coefficient");

    // Evaluation exception in value carries the error message.
    const auto throwing_val = make_magnitude("ThrowingVal",
                                             "EvalFormula(" + kDamageModRef + ") + BadFunc()");
    const auto res_throw = damage_mod_coefficient(throwing_val, context);
    assert(!res_throw.value.has_value());
    assert(res_throw.refused == "ThrowingVal has no coefficient here: unknown function BadFunc");
}

static void test_custom_formula_id_and_healing_mod() {
    FakeContext context;
    // HealingMod formula id with BV base evaluates correctly when passed as arguments.
    const auto heal_mag = make_magnitude("Cleric_Heal",
                                         "EvalFormula(" + kHealingModRef + ")",
                                         std::vector<std::string>{"1.75"},
                                         std::vector<uint64_t>{EffectMagnitude::kBaseTerm});
    const auto res_heal = damage_mod_coefficient(heal_mag, context, EffectMagnitude::kHealingModFormulaId, "HealingMod", "BV");
    assert(res_heal.value.has_value());
    assert(*res_heal.value == 1.75);
    assert(res_heal.refused.empty());

    // A magnitude that asks for HealingMod, read as if DamageMod were the input: the stand-in does not answer for that formula, so the
    // call falls through to this file's FakeContext, which throws "unknown formula <id>", and the refusal carries that text.
    const auto res_mismatch = damage_mod_coefficient(heal_mag, context, EffectMagnitude::kDamageModFormulaId, "DamageMod", "Base");
    assert(!res_mismatch.value.has_value());
    assert(res_mismatch.refused ==
           "Cleric_Heal has no coefficient here: unknown formula " + std::to_string(EffectMagnitude::kHealingModFormulaId));
}

static void test_stand_in_delegation_and_evaluation() {
    FakeContext context;
    // A bound term calling EvalFormula evaluates through StandIn and is recognized as formula-asked.
    const auto term_calls_formula = make_magnitude("TermCallsFormula",
                                                   "GetTerm($#1:555$)",
                                                   std::vector<std::string>{"EvalFormula(" + kDamageModRef + ") * 2.5"},
                                                   std::vector<uint64_t>{555ULL});
    const auto res_tcf = damage_mod_coefficient(term_calls_formula, context);
    assert(res_tcf.value.has_value());
    assert(*res_tcf.value == 2.5);
    assert(res_tcf.refused.empty());

    // EvalFormula with an unmapped formula id falls through to context.call.
    context.formula_values[88888ULL] = 3.0f;
    const auto other_formula = make_magnitude("OtherFormula",
                                              "EvalFormula(" + kDamageModRef + ") * EvalFormula($#1:88888$)");
    const auto res_other = damage_mod_coefficient(other_formula, context);
    assert(res_other.value.has_value());
    assert(*res_other.value == 3.0);
    assert(res_other.refused.empty());
    // Context received EvalFormula for 88888, but NOT for kDamageModFormulaId which was intercepted.
    assert((std::find(context.calls_received.begin(), context.calls_received.end(), "EvalFormula") != context.calls_received.end()));

    // GetTerm for an unbound term falls through to context.call.
    context.term_values[77777ULL] = 4.0f;
    const auto unbound_term = make_magnitude("UnboundTerm",
                                             "EvalFormula(" + kDamageModRef + ") * GetTerm($#1:77777$)");
    const auto res_unbound = damage_mod_coefficient(unbound_term, context);
    assert(res_unbound.value.has_value());
    assert(*res_unbound.value == 4.0);
    assert(res_unbound.refused.empty());
    assert((std::find(context.calls_received.begin(), context.calls_received.end(), "GetTerm") != context.calls_received.end()));

    // Named record lookup delegates to context.named.
    context.function_values["GetStat"] = 5.0f;
    const auto named_mag = make_magnitude("NamedMag",
                                          "EvalFormula(" + kDamageModRef + ") * GetStat(1.0, $Stat:Strength$)");
    const auto res_named = damage_mod_coefficient(named_mag, context);
    assert(res_named.value.has_value());
    assert(*res_named.value == 5.0);
    assert(res_named.refused.empty());

    // Unmapped named record throws from Evaluator and produces refusal with exception text.
    const auto unknown_named = make_magnitude("UnknownNamed",
                                              "EvalFormula(" + kDamageModRef + ") * GetStat(1.0, $Stat:NonExistent$)");
    const auto res_unkn = damage_mod_coefficient(unknown_named, context);
    assert(!res_unkn.value.has_value());
    assert(res_unkn.refused == "UnknownNamed has no coefficient here: Unknown record reference $Stat:NonExistent$");
}

static void test_multiple_terms_with_base_and_asked_term() {
    FakeContext context;
    // Binds both Base and an additional asked term: coefficient is (*one * *scale).
    const auto both = make_magnitude("BaseAndAsked",
                                     "EvalFormula(" + kDamageModRef + ") * GetTerm($#1:600$)",
                                     std::vector<std::string>{"2.0", "1.5"},
                                     std::vector<uint64_t>{EffectMagnitude::kBaseTerm, 600ULL});
    const auto res_both = damage_mod_coefficient(both, context);
    assert(res_both.value.has_value());
    assert(*res_both.value == 3.0);
    assert(res_both.refused.empty());
}

} // namespace

int main() {
    test_term_id_integrity_and_lost_ids();
    test_no_base_binding_defaults_to_one();
    test_base_binding_scales_coefficient();
    test_base_non_positive_or_error_refused();
    test_asked_vs_unasked_terms_refusal();
    test_formula_presence_and_linearity();
    test_custom_formula_id_and_healing_mod();
    test_stand_in_delegation_and_evaluation();
    test_multiple_terms_with_base_and_asked_term();

    std::cout << "test_damage_mod_coefficient: ok\n";
    return 0;
}
