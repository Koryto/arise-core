#pragma once
// A processing job's rating effects (docs/crafting.md "Processing ratings at every station"), pure: the chance of an
// extra item and of an upgraded one, and the Time factor, read on the crafter's sheet at the queue.
//
// A processing recipe's QualityFormula is EvalFormula(Artisan_Processing_<Prof>_Rarity) and its QuantityFormula
// EvalFormula(Artisan_Processing_<Prof>_Quantity) (SEEN: CacheDB t73, design generator/
// t73_LumberMilling_T1_Timber_Oak.json; design generator). design/crafting-recipes.json
// carries neither, so the formulas are found as develop's 9fe12b877 finds them: the `_Rarity`, `_Quantity` and `_Time`
// siblings of the recipe's profession XP formula (Artisan_Processing_<Prof>_XP). How a chance turns into items -- one
// draw an item for an upgrade of one band, one for an extra item -- is develop's inference (world/processing_jobs.h
// roll_rated_count). The starting places read it through GameServer's processing_rating_effects
// (net/game_server/artisan_xp.inl), the town and plot benches -- the only places an Apprentice or higher station
// stands -- through `processing_ratings` below (features/crafting/net/processing_jobs.cpp).
#include "features/crafting/data/crafting_recipe_catalog.h"
#include "stats/stat_design_data.h"
#include "stats/stat_sheet.h"
#include "world/artisan_rating.h"
#include "world/artisan_xp.h"
#include "world/processing_jobs.h"

#include <fmt/format.h>

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::world {

/// The `_Quantity`, `_Rarity` and `_Time` siblings of `xp` (a recipe's Artisan_Processing_<Prof>_XP) on `input`, the
/// crafter's sheet, with GetCraftedItemRarity the band of `quality`, the job's base quality. A chance is clamped to
/// [0, 1]; a sibling the sheet cannot read keeps its default (no extra item, no upgrade, factor 1). `upgraded_quality`
/// is the next band's floor whatever is read. An `xp` that is not a processing formula reads nothing.
inline ProcessingRatingEffects processing_rating_effects_on(const stats::StatDesignData& design, const stats::StatFormula& xp,
                                                           stats::StatSheetInput input, uint32_t quality) {
    ProcessingRatingEffects effects;
    effects.upgraded_quality = processing_upgraded_quality(quality);
    if (xp.name.find("_Processing_") == std::string::npos) return effects;
    const auto rarity = xp_rarity_of_quality(quality);
    auto inner = std::move(input.extra);
    input.extra = [inner, rarity](std::string_view name, const std::vector<stats::Argument>& args) -> std::optional<float> {
        if (name == "GetCraftedItemRarity") return static_cast<float>(rarity);
        return inner ? inner(name, args) : std::nullopt;
    };
    stats::StatSheet sheet(design, std::move(input));
    const auto read = [&](std::string_view suffix) -> std::optional<double> {
        const auto* formula = artisan_sibling_formula(xp, suffix, design);
        return formula ? artisan_formula_value(sheet, *formula) : std::nullopt;
    };
    const auto unit = [](double value) { return value < 0 ? 0.0 : (value > 1 ? 1.0 : value); };
    if (const auto time = read("_Time")) effects.time_factor = *time;
    if (const auto quantity = read("_Quantity")) effects.quantity_chance = unit(*quantity);
    if (const auto rare = read("_Rarity")) effects.rarity_chance = unit(*rare);
    return effects;
}

/// What a bench job's rolls read at the queue: the effects, the XP formula whose siblings were read, and why nothing
/// was read (the switch off, no stat data, no processing XP formula, no sheet); `note` empty otherwise.
struct ProcessingRatings {
    ProcessingRatingEffects effects;
    std::string formula;
    std::string note;
};

/// The ratings of one job of `recipe` at base quality `quality` (docs/crafting.md "Processing ratings at every
/// station"). With `enabled` false (AOC_BENCH_PROCESSING_RATINGS=off), or nothing to read, the chances are 0: the job
/// rolls as before.
inline ProcessingRatings processing_ratings(bool enabled, const CraftingRecipe& recipe, const stats::StatDesignData* data,
                                            std::optional<stats::StatSheetInput> input, uint32_t quality) {
    ProcessingRatings out;
    out.effects.upgraded_quality = processing_upgraded_quality(quality);
    if (!enabled) {
        out.note = "AOC_BENCH_PROCESSING_RATINGS is off";
        return out;
    }
    if (!data) {
        out.note = "no stat design data";
        return out;
    }
    const auto* xp = recipe_artisan_xp_formula(recipe, *data);
    if (!xp || xp->name.find("_Processing_") == std::string::npos) {
        out.note = recipe.name + "'s profession XP names no Artisan_Processing_ formula";
        return out;
    }
    out.formula = xp->name;
    if (!input) {
        out.note = "the crafter has no stat sheet";
        return out;
    }
    out.effects = processing_rating_effects_on(*data, *xp, std::move(*input), quality);
    return out;
}

/// What the ratings did, for a queue's log line: nothing when both chances are 0,
/// " (processing ratings: extra 0.1000, upgrade 0.0500 to q16, Artisan_Processing_Lumbermilling_XP)" otherwise, and
/// why there are none when they could not be read.
inline std::string processing_ratings_text(const ProcessingRatings& ratings) {
    if (!ratings.note.empty()) return fmt::format(" (no processing ratings: {})", ratings.note);
    if (ratings.effects.quantity_chance <= 0 && ratings.effects.rarity_chance <= 0) return {};
    return fmt::format(" (processing ratings: extra {:.4f}, upgrade {:.4f} to q{}, {})", ratings.effects.quantity_chance,
                       ratings.effects.rarity_chance, ratings.effects.upgraded_quality, ratings.formula);
}

}  // namespace aoc::world
