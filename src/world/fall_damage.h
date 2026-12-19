#pragma once
// What a fall costs, priced the way retail prices it (docs/fall-damage.md): GameStatProfile's FallDamageFormula --
// CacheDB table 134, the record's +0x52f, `EvalFormula($#4547065559311335368:6064633786148716544$)`, the formula
// FallDamage (design/stat-formulas.json:4120-4123) and its equation (design/stat-equations.json:916-918):
//
//   nothing while Fall_Damage_Immune (0x5429e8d28a390000) stands on the owner; else
//   FallZ = DotProduct(GetFallVelocity(), Vector(0,0,1)) / 100           m/s, negative falling
//   Fall  = FallZ - 24.5 * GetFallTimeAtTerminalVelocity()
//   FallDistance = Min(Fall^2 / 49, GetFallDistance() / 100)              m
//   damage = Max(0, FallDistance - 10) / (40 - 10) * GetStat(Owner, MaxHealth)
//
// so nothing up to 10 m, half of MaxHealth at 25 m, all of it at 40 m, more beyond with no cap; and a slowed fall's
// impact speed lowers the height the formula believes.
//
// ApplyFallDamage (protocol-ref) answers the three fall functions from its expression context -- FallDistanceAmount
// (28), FallingVelocity (29), FallTimeAtTerminalVelocity (30) -- and this does the same from a FallLanding
// (features/players/net/fall_tracker.h). The language has floats only, so a vector is a handle: GetFallVelocity()
// and Vector(x, y, z) hand out an index into this evaluation's own table, and DotProduct reads two of them. No other
// shipped expression uses a vector (the only other `Vector(` in design/ is commented out, stat-equations.json:1288).
// Everything else -- GetStat, GetEffectCount, Min, Max -- is the sheet's own. Header-only and pure: no server, no
// clock; GameServer::land_fall (features/combat/net/game_server_combat.cpp) takes the answer off health.
#include "features/players/net/fall_tracker.h"
#include "stats/stat_design_data.h"
#include "stats/stat_sheet.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

/// The name of the formula a fall is priced by: GameStatProfile's FallDamageFormula names it (CacheDB table 134,
/// +0x52f; formula 0x5429e84bf43a0000).
inline constexpr const char* kFallDamageFormula = "FallDamage";
/// Fall_Damage_Immune (design/effect-records.json:17258-17269): the effect the formula itself tests. Only
/// Rogue_Rope puts it on (design/ability-effects.json:10761-10772).
inline constexpr uint64_t kFallDamageImmuneEffect = 0x5429e8d28a390000ULL;
/// How long Rogue_Rope's Fall_Damage_Immune is held at most when no landing spends it first (ClientState
/// `fall_immune_until`). Ours: the record's duration is infinite and nothing exported takes it off (docs/fall-damage.md
/// A6). The rope's montage ends at 1.6 s (ABLT_Rogue_GrapplingHook) and its cooldown is 30 s; 10 s covers the pull and
/// the drop after it and keeps a rogue from staying immune for good.
inline constexpr double kFallDamageImmuneHoldSeconds = 10.0;

/// The design's own FallDamage as an expression a sheet evaluates; empty when the design data has no formula of
/// that name.
inline std::string fall_damage_expression(const stats::StatDesignData& design) {
    const auto* formula = design.formula_named(kFallDamageFormula);
    if (!formula) return {};
    return "EvalFormula($#" + std::to_string(stats::kStatFormulaType) + ":" + std::to_string(formula->id) + "$)";
}

/// The fall functions the formula asks, answered from one landing; every other function goes on to `next`.
struct FallFormulaAnswers {
    using ExtraFunction = std::function<std::optional<float>(std::string_view, const std::vector<stats::Argument>&)>;
    aoc::players::FallLanding landing;
    ExtraFunction next;

    ExtraFunction hook() const {
        // The vectors of one evaluation, handed out as their index plus one (a handle of 0 is none).
        auto vectors = std::make_shared<std::vector<std::array<double, 3>>>();
        return [landing = landing, next = next, vectors](std::string_view function,
                                                          const std::vector<stats::Argument>& args) -> std::optional<float> {
            using stats::ci_equals;
            const auto handle = [&](const std::array<double, 3>& v) {
                vectors->push_back(v);
                return static_cast<float>(vectors->size());
            };
            const auto number = [&](size_t index) {
                if (index >= args.size() || args[index].record || args[index].text)
                    throw stats::ExpressionError(std::string(function) + " expects a number");
                return static_cast<double>(args[index].number);
            };
            const auto vector = [&](size_t index) -> const std::array<double, 3>& {
                const double h = number(index);
                const auto at = static_cast<size_t>(h);
                if (h != static_cast<double>(at) || at == 0 || at > vectors->size())
                    throw stats::ExpressionError(std::string(function) + " of something that is not a vector");
                return (*vectors)[at - 1];
            };
            if (ci_equals(function, "GetFallDistance")) return static_cast<float>(landing.distance_cm);
            if (ci_equals(function, "GetFallTimeAtTerminalVelocity")) return static_cast<float>(landing.terminal_seconds);
            if (ci_equals(function, "GetFallVelocity")) return handle(landing.velocity_cm_s);
            if (ci_equals(function, "Vector")) return handle({number(0), number(1), number(2)});
            if (ci_equals(function, "DotProduct")) {
                const auto& a = vector(0);
                const auto& b = vector(1);
                return static_cast<float>(a[0] * b[0] + a[1] * b[1] + a[2] * b[2]);
            }
            return next ? next(function, args) : std::nullopt;
        };
    }
};

struct FallDamage {
    // Health to take off; never to be dealt when it is not a finite number of at least 0. A formula that fails in
    // itself evaluates to 0 (the sheet's EvalFormula), with its error below.
    double value = 0.0;
    double max_health = 0.0;             // the sheet's MaxHealth, for the log
    std::vector<std::string> errors;     // everything the sheet could not evaluate on the way
    bool ok() const { return errors.empty(); }
};

/// The design's FallDamage for `landing`, on a sheet built from `design` and `input` (the character's own
/// `sheet_input()`: its MaxHealth, and the effects standing on it for Fall_Damage_Immune). A value that is not a
/// finite number of at least 0 is an error; so is a design with no FallDamage formula.
inline FallDamage evaluate_fall_damage(const stats::StatDesignData& design, stats::StatSheetInput input,
                                       const aoc::players::FallLanding& landing) {
    FallDamage out;
    const auto expression = fall_damage_expression(design);
    if (expression.empty()) {
        out.errors.push_back(std::string("the stat design has no formula ") + kFallDamageFormula);
        return out;
    }
    FallFormulaAnswers answers;
    answers.landing = landing;
    answers.next = input.extra;
    input.extra = answers.hook();
    stats::StatSheet sheet(design, std::move(input));
    const auto value = sheet.evaluate(expression, "fall damage");
    out.max_health = sheet.value("MaxHealth");
    out.errors = sheet.errors();
    if (out.errors.empty() && (!std::isfinite(value) || value < 0.0f))
        out.errors.push_back("fall damage evaluated to " + std::to_string(value));
    out.value = value;
    return out;
}

}  // namespace aoc::world
