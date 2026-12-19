#pragma once
// A durability-loss formula evaluated the way the design writes it
// (docs/durability.md): a gathering interaction's own DurabilityLossFormula
// (Artisan_Lumberjacking_Axe_DurabilityLoss_Medium, "2"), or the
// GameStatProfile's DefaultDurabilityLossModifier -- UniversalDurabilityLoss,
// which a player's death takes off every worn piece:
//
//   GetItemMaxDurability() * (0.2 corrupted | 0.01 combatant or in an event | 0.1), at least 1.0
//
// Two functions in it are no character stat, so a sheet alone cannot answer
// them: GetItemMaxDurability() -- the item being worn down -- and
// HasAlignment(GetOwner(), <alignment record>) -- the flag the owner
// carries. `DurabilityFormulaAnswers::hook` answers both and hands every
// other function on (the gathering roll's own answers, for a tool's formula).
// `evaluate_durability_loss` is the one place a formula meets a sheet; `evaluate_tool_wear` is the front every
// tool's formula goes through (a gathering tool, a fishing rod), a death's wear calls the evaluator with its
// alignments. Pure: no server, no clock. The bodies are in durability_wear.cpp (library aoc_gathering).
#include "stats/stat_design_data.h"
#include "stats/stat_sheet.h"
#include "world/gathering/gathering.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

using ExtraFunction = std::function<std::optional<float>(std::string_view, const std::vector<stats::Argument>&)>;

/// The name of the formula a death's wear is priced by: GameStatProfile's
/// DefaultDurabilityLossModifier names it (CacheDB table 134, formula
/// 0x5429e45bad9b0000).
inline constexpr const char* kUniversalDurabilityLoss = "UniversalDurabilityLoss";

struct DurabilityFormulaAnswers {
    /// GetItemMaxDurability(): the worn item's own MaxDurability at its quality. Unset: not answered here, and the
    /// call falls through to `next` like any function this does not know (a rod's formula, which asks nothing).
    std::optional<float> item_max_durability;
    /// The alignment records the owner carries (AlignmentCatalog's player
    /// starting set: Player and NonCombatant). Nothing: not known, and
    /// HasAlignment is left unanswered -- the formula then fails, rather than
    /// reading every flag as "not carried".
    std::optional<std::vector<uint64_t>> alignments;
    /// Every other function the formula asks, after the two above.
    ExtraFunction next;

    ExtraFunction hook() const;
};

struct DurabilityLoss {
    double value = 0.0;
    std::vector<std::string> errors;   // what kept the formula from an answer; `value` is meaningless then
    bool ok() const { return errors.empty(); }
};

/// `expression` (an exported formula reference, "EvalFormula($#...:<id>$)")
/// through a sheet built from `design` and `input`, with `answers`. A value
/// that is not a finite number of at least 0 is an error.
DurabilityLoss evaluate_durability_loss(const stats::StatDesignData& design, stats::StatSheetInput input,
                                        const std::string& expression, const DurabilityFormulaAnswers& answers,
                                        const std::string& what = "durability loss");

/// A tool's DurabilityLossFormula `formula` (a gathering interaction's, a fishing rod's) through a sheet built from
/// `design` and `input`: GetItemMaxDurability() is `item_max_durability` (unset: not answered), every other function
/// is `roll`'s own answers (GatheringRollContext::extra) drawn from an engine seeded with `seed`. An empty
/// `formula` is no wear and no error; the rest is `evaluate_durability_loss`'s -- a value that is not a finite
/// number of at least 0 is an error. The caller owns the fallback (`tool_wear_fallback`, or a rod's 1).
DurabilityLoss evaluate_tool_wear(const stats::StatDesignData& design, stats::StatSheetInput input,
                                  const std::string& formula, GatheringRollContext roll, uint32_t seed,
                                  std::optional<float> item_max_durability, const std::string& what);

/// Artisan_Lumberjacking_Axe_DurabilityLoss_Medium (design/stat-formulas.json):
/// the one tool formula whose value is not 1 -- it is 2, on every
/// Tree_<Species>_Medium interaction (docs/durability.md "Tools").
inline constexpr uint64_t kAxeDurabilityLossMedium = 0x5429e72b79900000ULL;

/// What one harvest takes off its tool when the interaction's
/// DurabilityLossFormula `expression` cannot be evaluated (no stat design
/// loaded, an evaluator error): the value that formula has in CL439850,
/// where every tool formula is a constant -- 2 for the axe's Medium formula,
/// 1 for every other. test_durability holds it against the evaluator for
/// every interaction in the export.
double tool_wear_fallback(std::string_view expression);

/// The design's own UniversalDurabilityLoss as an expression a sheet
/// evaluates; empty when the design data has no formula of that name.
std::string universal_durability_loss_expression(const stats::StatDesignData& design);

}  // namespace aoc::world
