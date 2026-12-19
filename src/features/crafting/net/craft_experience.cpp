#include "features/crafting/net/craft_experience.h"
#include "util/random_hex.h"

#include "features/crafting/net/station_craft.h"
#include "world/gathering/gathering.h"

#include <spdlog/spdlog.h>

#include <cmath>
#include <random>

namespace aoc::net {

std::vector<CraftExperience::Award> CraftExperience::amounts(const std::string& client_key,
                                                             const std::string& character_id,
                                                             const aoc::world::CraftingRecipe& recipe, uint64_t item,
                                                             std::optional<uint32_t> quality, int64_t quantity) const {
    std::vector<Award> out;
    if (recipe.xp.empty()) return out;
    const auto design = sink_.stat_design();
    auto input = sink_.sheet_input(character_id);
    if (!design || !input) {
        spdlog::warn("[Crafting] {}: no xp for {} (no stat design data)", client_key, recipe.name);
        return out;
    }
    // The formulas read the crafted item's rarity and tags and the recipe's certification tier
    // (Artisanship_Crafting_BaseXP, Adventuring_Crafting_BaseXP); the hook is gathering's, extended.
    aoc::world::GatheringRollContext ctx;
    ctx.certification_tier = recipe.certification_tier;
    const auto& definition = definitions_.at(item);
    ctx.crafted_item_rarity = definitions_.rarity(item, quality.value_or(definition.default_quality));
    ctx.crafted_item_tags = definition.item_type_tags;
    std::mt19937 rng(static_cast<uint32_t>(aoc::util::random_seed64()));  // the hook wants one; no XP formula draws
    input->extra = ctx.extra(rng);
    const auto sheet_mods = input->effects.size();
    aoc::stats::StatSheet sheet(*design, std::move(*input));
    // What a Scroll of Crafting/Processing Experience should have put on the sheet (live report, #60).
    const auto rating = [&](const char* name) {
        const auto* definition = design->definition_named(name);
        return definition ? sheet.value(definition->id) : 0.0f;
    };
    spdlog::info("[Crafting] {}: xp of {} reads Artisan_Crafting_XP_Rating {}, Artisan_Processing_XP_Rating {} ({} effect mods on the sheet)",
                 client_key, recipe.name, rating("Artisan_Crafting_XP_Rating"), rating("Artisan_Processing_XP_Rating"), sheet_mods);
    for (const auto& xp : recipe.xp) {
        const auto before = sheet.errors().size();
        const auto value = sheet.evaluate(xp.formula, "craft xp of " + recipe.name);
        for (auto i = before; i < sheet.errors().size(); ++i)
            spdlog::warn("[Crafting] {}: {}", client_key, sheet.errors()[i]);
        const auto amount = static_cast<int64_t>(std::lround(value)) * quantity;
        if (amount <= 0) continue;
        // ponytail: Adventuring amount unverified (retail's -217 debt delta fits no level, docs/crafting-wire.md "XP").
        if (xp.type == aoc::world::kExperienceContextProfession) out.push_back({xp.leveling_type, amount});
        else if (xp.type == aoc::world::kExperienceContextAdventuring) out.push_back({0, amount});
    }
    return out;
}

std::string CraftExperience::grant(const std::string& client_key, const std::vector<Award>& awards) const {
    if (awards.empty()) return {};
    std::string log = ", xp:";
    for (const auto& award : awards) {
        sink_.grant_experience(client_key, award.leveling_type, award.amount);
        log += award.leveling_type ? fmt::format(" {:#x} +{},", award.leveling_type, award.amount)
                                   : fmt::format(" adventuring +{},", award.amount);
    }
    return log;
}

}  // namespace aoc::net
