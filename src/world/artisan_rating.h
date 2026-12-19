#pragma once
// The artisan rating factor of a profession's XP (docs/crafting.md "XP
// scrolls and the artisan rating factor"), pure: no clock, no state.
//
// Retail's profession XP for a recipe is its type-4 formula
// (design/crafting-recipes.json `xp`):
//
//   EvalFormula(Artisanship_<Cat>_BaseXP) * EvalFormula(Artisan_<Cat>_<Prof>_XP)
//
// The first is the fixed rule the starting-area stations already hold
// (world/artisan_xp.h). The second is the factor, a formula of the stat data
// (design/stat-formulas.json, e.g. Artisan_Processing_Weaving_XP) whose
// terms read the crafter's ratings,
//
//   GetArtisanshipModifiedStat(GetInstigator(), Artisan_<Cat>_XP_Rating)
//   GetArtisanshipModifiedStat(GetInstigator(), Artisan_<Cat>_<Prof>_XP_Rating)
//   (gathering: a tool's term, empty),
//
// into the category's equation (design/stat-equations.json,
// Artisan_Processing_XP and its two siblings): 1 + EvalCurve(<Cat>XP, the
// ratings' sum), a curve that is 0 at 0, 1 at 316, 2 at 700 ... 5 at 8409.
// A Novice Scroll of Processing Experience is a three-hour buff of +52
// Artisan_Processing_XP_Rating at quality 1 (design/effect-records.json,
// Consumable_Scroll_ProcessingXP_T1: GetConsumedItemStat of the item's own
// stat), so a Weaving unit worth 50 is worth round(50 x 1.1646) = 58 under
// it. The per-profession scrolls, the elixirs, the commission scrolls and
// artisan gear raise the same ratings; all of them are read here, through
// the formula, not by name.
//
// Processing time (docs/crafting.md "Processing Speed (2026-10-31)"): a
// processing recipe's DurationFormula is
//
//   GetCraftingRecipeBaseDuration() * EvalFormula(Artisan_Processing_<Prof>_Time)
//
// (all 815 crafting-recipes.json and 123 station records that carry one),
// the formula's equation (Artisan_Processing_Time) EvalCurve(ProcessingTime,
// the general rating Artisan_Processing_Time_Rating -- the CacheDB's
// "Processing Speed" -- + the profession's, e.g. Artisan_Processing_
// Lumbermilling_Time_Rating, "Milling Speed"). The curve is a time
// multiplier: 1 at 0, 0.84 at 316, 0.68 at 700, 0.2 from 8409 on. Worn gear
// (Apprentice Lumber Miller's Pants at q100: 54, x0.9739), node boons and
// elixirs raise the same ratings (retail's service-building and guild buffs
// would too, but nothing here puts those effects on a character).
// `processing_speed` reads the factor at the queue; the base is multiplied in
// C++ (world/processing_time.h), GetCraftingRecipeBaseDuration has no handler.
#include "features/crafting/data/crafting_recipe_catalog.h"
#include "stats/stat_design_data.h"
#include "stats/stat_sheet.h"

#include <fmt/format.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace aoc::world {

/// The artisan factor formula a profession's XP expression names: of the
/// stat formulas `expression` evaluates -- `EvalFormula($#<StatFormula
/// type>:<id>$)`, or `$Formula:<name>$` -- the one whose name starts
/// "Artisan_" (Artisan_Processing_Weaving_XP; the base is "Artisanship_").
/// Nullptr when it names none the stat data has.
inline const stats::StatFormula* artisan_xp_formula(std::string_view expression, const stats::StatDesignData& data) {
    const auto artisan = [](const stats::StatFormula* formula) {
        return formula && formula->name.rfind("Artisan_", 0) == 0 ? formula : nullptr;
    };
    const std::string by_id = "$#" + std::to_string(stats::kStatFormulaType) + ":";
    for (size_t at = expression.find(by_id); at != std::string_view::npos; at = expression.find(by_id, at + 1)) {
        const auto begin = at + by_id.size();
        const auto end = expression.find('$', begin);
        if (end == std::string_view::npos) break;
        uint64_t id = 0;
        const auto [last, error] = std::from_chars(expression.data() + begin, expression.data() + end, id);
        if (error != std::errc{} || last != expression.data() + end) continue;
        if (const auto* found = artisan(data.formula(id))) return found;
    }
    static constexpr std::string_view kByName = "$Formula:";
    for (size_t at = expression.find(kByName); at != std::string_view::npos; at = expression.find(kByName, at + 1)) {
        const auto begin = at + kByName.size();
        const auto end = expression.find('$', begin);
        if (end == std::string_view::npos) break;
        if (const auto* found = artisan(data.formula_named(expression.substr(begin, end - begin)))) return found;
    }
    return nullptr;
}

/// The artisan factor formula of `recipe`, a design/crafting-recipes.json
/// record (the starting-area station recipes are that file's records by
/// id): the one its profession XP -- type 4, world::kExperienceContext
/// Profession -- names. Nullptr for a recipe whose XP names none.
inline const stats::StatFormula* recipe_artisan_xp_formula(const CraftingRecipe& recipe,
                                                          const stats::StatDesignData& data) {
    static constexpr uint32_t kProfessionXp = 4;
    for (const auto& xp : recipe.xp)
        if (xp.type == kProfessionXp)
            if (const auto* formula = artisan_xp_formula(xp.formula, data)) return formula;
    return nullptr;
}

/// `formula` on `sheet`, the crafter's, by id: the float the sheet returns.
/// Nothing when the sheet cannot evaluate it -- an error it recorded, a value
/// that is not a positive finite number. (A factor's reader; develop's
/// `artisan_formula_value` below takes a 0 too, for a chance or a bonus.)
inline std::optional<float> artisan_positive_value(stats::StatSheet& sheet, const stats::StatFormula& formula) {
    const auto before = sheet.errors().size();
    const float value = sheet.evaluate(
        "EvalFormula($#" + std::to_string(stats::kStatFormulaType) + ":" + std::to_string(formula.id) + "$)",
        formula.name);
    if (sheet.errors().size() != before || !std::isfinite(value) || !(value > 0)) return std::nullopt;
    return value;
}

/// `formula` (artisan_xp_formula's) on `sheet`, the crafter's: 1 at rating
/// 0, more for every rating a buff or worn gear adds. Nothing when the sheet
/// cannot evaluate it -- an error it recorded, a value that is not a
/// positive number --, which the caller reads as no factor (1) and says.
inline std::optional<double> artisan_xp_factor(stats::StatSheet& sheet, const stats::StatFormula& formula) {
    const auto value = artisan_positive_value(sheet, formula);
    return value ? std::optional<double>(static_cast<double>(*value)) : std::nullopt;
}

// ---- Processing time ----

/// Whether `name` is an Artisan_Processing_<Prof>_Time formula's (ignoring
/// case): the nine professions' -- not their XP, quantity or fuel formulas.
inline bool processing_time_formula_name(std::string_view name) {
    static constexpr std::string_view kPrefix = "Artisan_Processing_", kSuffix = "_Time";
    return name.size() > kPrefix.size() + kSuffix.size() && stats::ci_equals(name.substr(0, kPrefix.size()), kPrefix) &&
           stats::ci_equals(name.substr(name.size() - kSuffix.size()), kSuffix);
}

/// The stat formula named `name`, as UE matches an FName: the exact name
/// first, else the one formula equal to it ignoring case. Nullptr for none,
/// and for two that differ by case alone. StatDesignData::formula_named
/// stays exact for every other caller.
inline const stats::StatFormula* formula_named_ignoring_case(std::string_view name, const stats::StatDesignData& data) {
    if (const auto* exact = data.formula_named(name)) return exact;
    const stats::StatFormula* found = nullptr;
    for (const auto& [id, formula] : data.formulas()) {
        if (!stats::ci_equals(formula.name, name)) continue;
        if (found) return nullptr;
        found = &formula;
    }
    return found;
}

/// The Artisan_Processing_<Prof>_Time formula a processing recipe's
/// DurationFormula names (CraftingRecipe::duration_formula,
/// CraftingStationRecipe::duration_formula). Every one in the data is
/// `GetCraftingRecipeBaseDuration() * EvalFormula(<ref>)`, <ref> being
/// `$#<StatFormula type>:<id>$`, `$Formula:<name>$` or a bare `<name>` (48
/// station recipes: `EvalFormula(Artisan_Processing_Cooking_Time)`). A name
/// is matched without regard to case (formula_named_ignoring_case): 77
/// records write `..._LumberMilling_Time`, the stat data
/// `..._Lumbermilling_Time`, and retail shortened such a job (f424). Which
/// profession's rating counts is the formula's, not the station's: Cooking's
/// AgaveSyrup names Alchemy's. Nullptr when it names none, or one that is not
/// an Artisan_Processing_..._Time.
inline const stats::StatFormula* processing_time_formula(std::string_view duration_formula,
                                                         const stats::StatDesignData& data) {
    const auto lower = [](std::string_view text) {
        std::string out(text);
        for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };
    const auto trim = [](std::string_view text) {
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
        return text;
    };
    const auto time = [](const stats::StatFormula* formula) {
        return formula && processing_time_formula_name(formula->name) ? formula : nullptr;
    };
    static constexpr std::string_view kEval = "evalformula(", kById = "$#", kByName = "$formula:";
    const std::string folded = lower(duration_formula);
    for (size_t at = folded.find(kEval); at != std::string::npos; at = folded.find(kEval, at + 1)) {
        const auto begin = at + kEval.size();
        const auto end = folded.find(')', begin);
        if (end == std::string::npos) break;
        const auto ref = trim(duration_formula.substr(begin, end - begin));
        const auto folded_ref = trim(std::string_view(folded).substr(begin, end - begin));
        if (ref.size() > kById.size() + 1 && folded_ref.substr(0, kById.size()) == kById && ref.back() == '$') {
            // $#<type>:<id>$: a StatFormula by id.
            const auto body = ref.substr(kById.size(), ref.size() - kById.size() - 1);
            const auto colon = body.find(':');
            uint64_t type = 0, id = 0;
            if (colon == std::string_view::npos) continue;
            const auto [type_end, type_error] = std::from_chars(body.data(), body.data() + colon, type);
            const auto [id_end, id_error] = std::from_chars(body.data() + colon + 1, body.data() + body.size(), id);
            if (type_error != std::errc{} || type_end != body.data() + colon || id_error != std::errc{} ||
                id_end != body.data() + body.size() || type != stats::kStatFormulaType)
                continue;
            if (const auto* found = time(data.formula(id))) return found;
        } else if (ref.size() > kByName.size() + 1 && folded_ref.substr(0, kByName.size()) == kByName && ref.back() == '$') {
            // $Formula:<name>$.
            if (const auto* found = time(formula_named_ignoring_case(
                    ref.substr(kByName.size(), ref.size() - kByName.size() - 1), data)))
                return found;
        } else if (!ref.empty() && std::all_of(ref.begin(), ref.end(), [](char c) {
                       return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
                   })) {
            // A bare name.
            if (const auto* found = time(formula_named_ignoring_case(ref, data))) return found;
        }
    }
    return nullptr;
}

/// `formula` (processing_time_formula's) on `sheet`, the crafter's: the
/// ProcessingTime curve at the general + the profession's rating, exactly 1
/// at rating 0, as the float the sheet returns. Nothing when the sheet cannot
/// evaluate it.
inline std::optional<float> processing_time_factor(stats::StatSheet& sheet, const stats::StatFormula& formula) {
    return artisan_positive_value(sheet, formula);
}

/// What a processing job's Duration is multiplied by, read at its queue.
struct ProcessingSpeed {
    float factor = 1.0f;
    std::string formula;  // the Artisan_Processing_<Prof>_Time read, when one was
    std::string note;     // why the factor is 1 when it could not be read, or the switch is off; empty otherwise
};

/// The factor of one job at its queue (docs/crafting.md "Processing Speed"):
/// `duration_formula`'s time formula on the crafter's sheet (`input`). 1 with
/// a note when `enabled` is false (AOC_PROCESSING_SPEED=off), when there is
/// no stat data or no sheet, when the DurationFormula names no time formula
/// (an empty one included), or when the sheet cannot evaluate it. Never 0: a
/// failure never makes a job instant.
inline ProcessingSpeed processing_speed(bool enabled, std::string_view duration_formula, const stats::StatDesignData* data,
                                        std::optional<stats::StatSheetInput> input) {
    ProcessingSpeed out;
    if (!enabled) {
        out.note = "AOC_PROCESSING_SPEED is off";
        return out;
    }
    if (duration_formula.empty()) {
        out.note = "the recipe has no DurationFormula";
        return out;
    }
    if (!data) {
        out.note = "no stat design data";
        return out;
    }
    const auto* formula = processing_time_formula(duration_formula, *data);
    if (!formula) {
        out.note = fmt::format("its DurationFormula names no Artisan_Processing_..._Time ({})", duration_formula);
        return out;
    }
    out.formula = formula->name;
    if (!input) {
        out.note = "the crafter has no stat sheet";
        return out;
    }
    stats::StatSheet sheet(*data, std::move(*input));
    const auto factor = processing_time_factor(sheet, *formula);
    if (!factor) {
        out.note = fmt::format("{} could not be read ({})", formula->name,
                               sheet.errors().empty() ? "not a positive number" : sheet.errors().back());
        return out;
    }
    out.factor = *factor;
    return out;
}

/// What the factor did, for a queue's log line: nothing at 1,
/// " (processing speed x0.9739, Artisan_Processing_Lumbermilling_Time)"
/// below it, and why there is none when it could not be read.
inline std::string processing_speed_text(const ProcessingSpeed& speed) {
    if (!speed.note.empty()) return fmt::format(" (no processing speed: {})", speed.note);
    if (speed.factor == 1.0f) return {};
    return fmt::format(" (processing speed x{:.4f}, {})", speed.factor, speed.formula);
}

/// The effect formula beside an XP formula: Artisan_Processing_Weaving_XP's
/// `_Quantity`, `_Rarity` and `_Time`, Artisan_Crafting_Tailoring_XP's
/// `_Quality`. The design names them that way. No sibling is a miss, not an error.
inline const stats::StatFormula* artisan_sibling_formula(const stats::StatFormula& xp, std::string_view suffix,
                                                         const stats::StatDesignData& data) {
    constexpr std::string_view kXp = "_XP";
    if (xp.name.size() < kXp.size() || xp.name.compare(xp.name.size() - kXp.size(), kXp.size(), kXp) != 0)
        return nullptr;
    return data.formula_named(xp.name.substr(0, xp.name.size() - kXp.size()) + std::string(suffix));
}

/// A formula's value, including 0 (a chance or a quality bonus at rating 0).
/// nullopt is an expression the sheet could not evaluate.
inline std::optional<double> artisan_formula_value(stats::StatSheet& sheet, const stats::StatFormula& formula) {
    const auto before = sheet.errors().size();
    const float value = sheet.evaluate(
        "EvalFormula($#" + std::to_string(stats::kStatFormulaType) + ":" + std::to_string(formula.id) + "$)",
        formula.name);
    if (sheet.errors().size() != before || !std::isfinite(value)) return std::nullopt;
    return static_cast<double>(value);
}

// ---- Crafted quality ----

/// The rating's part of a crafting recipe's quality: `EvalFormula(Artisan_Crafting_<profession>_Quality)` on the crafter's
/// sheet, `profession` the recipe's (world::crafting_profession_name). The formula is named by the profession, as the
/// recipes' own QualityFormula names it (CacheDB t73: 2993 of 2993 crafting recipes), not found through the XP formula --
/// five Weaponsmithing recipes have no XP entry (docs/crafting.md "Crafted quality"). Its equation is
/// Evalcurve(CraftingQuality, the general rating + the profession's), each read with GetArtisanshipModifiedStat: GetStat
/// plus the surveying pylons in reach (protocol-ref -> protocol-ref), of which this server places none. 0 when there is no
/// such formula or the sheet cannot read it.
inline double crafting_quality_bonus(const stats::StatDesignData& data, stats::StatSheetInput input, std::string_view profession) {
    if (profession.empty()) return 0;
    const auto* formula = data.formula_named("Artisan_Crafting_" + std::string(profession) + "_Quality");
    if (!formula) return 0;
    stats::StatSheet sheet(data, std::move(input));
    const auto value = artisan_formula_value(sheet, *formula);
    return value && *value > 0 ? *value : 0;
}

/// The made item's quality as the craft window shows it: `GetCraftingRecipeQuality() + EvalFormula(...)` with the base as
/// the formula's float (protocol-ref), the value cut to float (protocol-ref cvtsd2ss) and that truncated (protocol-ref
/// cvttss2si). The SUM is cut, not the bonus: 23 + 8.39 is 31, and 43 + 7.9999995 is 51 where 43 + trunc(7.9999995) is 50.
inline uint32_t crafted_quality(uint32_t base, double bonus) {
    const float shown = static_cast<float>(static_cast<double>(base) + bonus);
    return shown > 0 ? static_cast<uint32_t>(shown) : 0;
}

}  // namespace aoc::world
