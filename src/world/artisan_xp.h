#pragma once
// What a craft or a processing job is worth in XP (docs/crafting.md C3 and
// C4; the rules are the xp verifier's, design generator/
// xp_rules_r2.json, and hold retail's 46 captured jobs, f2_jobs.json).
//
// A pure computation, no clock and no state: C3 rolls a processing job's
// XpRolls with it when the job is queued (retail rolls them then and sends
// them in the Complete 299); C4 grants them, and a FastCraft's, and caps
// them at the certification.
//
//  * profession XP, a unit's: processing base[cert] x {1, 1.5, 2, 2.5, 3,
//    3.5, 4}[R] with base 50/60/70 (500/600/700 for AnimalHusbandry);
//    crafting {100, 200, 300}[cert] x {1, 2, 3, 4, 5, 6, 1}[R] x SlotMod of
//    the main output; both x the crafter's artisan rating factor, retail's
//    Artisan_<Cat>_<Prof>_XP formula: 1 + EvalCurve(<Cat>XP, the category's
//    general XP rating + the profession's own), what an XP scroll, an elixir
//    or artisan gear raises (world/artisan_rating.h; 1 at rating 0). The
//    factor is the caller's (`rating_factor`): it is read on the character's
//    sheet, which this header does not know;
//  * adventuring XP, a unit's: Base_Kill_XP(L) x {Craft 0.5, Process 0.2,
//    Harvest_Medium 0.2} x Adventuring_BaseXP_T{min(cert, 2) + 1}(L) x {1,
//    1.4, 2, 4, 8, 20}[R], L the player's level when the job was queued;
//  * R is ONE rarity for the whole job: the band of its input-derived base
//    quality (q 1-5 Common, 6-15 Uncommon, 16-30 Rare, 31-50 Heroic, 51-70
//    Epic, 71+ Legendary), not each unit's rolled rarity;
//  * a unit's value -- the rating factor in it -- is made whole (rounded) and
//    then multiplied by the job's Quantity: bonus units and byproducts earn
//    nothing. Retail's three jobs with artisan gear (f2_jobs.json) are
//    consistent with that, not a measurement of the factor: each one's XP
//    is a whole multiple of its Quantity (2310 = 21 x 110, 3504 = 48 x 73,
//    471 = 3 x 157), and the tank's two Stonemasonry jobs fit one shared
//    factor, f in [1.46, 1.47), fitted to them (test_artisan_xp).
//
// C4 adds what a recipe grants (`recipe_profession_xp`, `craft_xp_grant`):
// a FastCraft grants once a unit, after the unit's Add, the profession's XP
// and Adventuring's at the band of the craft's input-derived quality.
#include "world/crafting_recipes.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace aoc::world {

/// The lowest quality of rarity 1 ... 5 (Uncommon ... Legendary); rarity 0 is
/// everything below the first. One table, so the XP band of a quality and the
/// quality a processing upgrade lands on (processing_upgraded_quality) cannot
/// drift apart.
inline constexpr uint32_t kXpRarityFloors[5] = {6, 16, 31, 51, 71};

/// The XP band of a job's base quality: 0 Common ... 5 Legendary.
inline uint8_t xp_rarity_of_quality(uint32_t quality) {
    uint8_t rarity = 0;
    for (const uint32_t floor : kXpRarityFloors)
        if (quality >= floor) ++rarity;
    return rarity;
}

/// What a recipe's adventuring XP is paid as (its t300 subtable).
enum class ArtisanActivity { Craft, Process, HarvestMedium };

/// The activity a recipe's adventuring formula names (design/crafting-
/// recipes.json `xp.adventuring_formula`): Adventuring_Crafting_BaseXP,
/// _Processing_, _Gathering_. Processing when it names none of them.
inline ArtisanActivity artisan_activity(std::string_view formula) {
    if (formula.find("Crafting") != std::string_view::npos) return ArtisanActivity::Craft;
    if (formula.find("Gathering") != std::string_view::npos) return ArtisanActivity::HarvestMedium;
    return ArtisanActivity::Process;
}

inline double artisan_activity_factor(ArtisanActivity activity) {
    return activity == ArtisanActivity::Craft ? 0.5 : 0.2;
}

/// A processing profession's Common value a unit at a certification (0
/// Novice): 50, 60, 70 -- 50 again from Master --, ten times that for
/// AnimalHusbandry.
inline double processing_xp_base(int certification, bool animal_husbandry) {
    static constexpr double kBase[] = {50, 60, 70};
    const double base = certification >= 0 && certification <= 2 ? kBase[certification] : 50;
    return animal_husbandry ? base * 10 : base;
}

/// A processing unit's profession XP at band `rarity`, from its Common value
/// (processing_xp_base, or the recipe's own `xp.profession[0]`), x the
/// crafter's artisan rating factor (1: no rating).
inline int64_t processing_profession_xp(double common, uint8_t rarity, double rating_factor = 1.0) {
    static constexpr double kRarity[] = {1, 1.5, 2, 2.5, 3, 3.5, 4};
    return std::llround(common * kRarity[std::min<uint8_t>(rarity, 6)] * rating_factor);
}

/// A crafted unit's profession XP: {100, 200, 300}[cert] (100 from Master)
/// x {1, 2, 3, 4, 5, 6, 1}[R] x the main output's slot multiplier x the
/// crafter's artisan rating factor (1: no rating).
inline int64_t crafting_profession_xp(int certification, uint8_t rarity, double slot_multiplier,
                                      double rating_factor = 1.0) {
    static constexpr double kBase[] = {100, 200, 300};
    static constexpr double kRarity[] = {1, 2, 3, 4, 5, 6, 1};
    const double base = certification >= 0 && certification <= 2 ? kBase[certification] : 100;
    return std::llround(base * kRarity[std::min<uint8_t>(rarity, 6)] * slot_multiplier * rating_factor);
}

/// The curve (design/stat-curves.json) that scales adventuring XP for a
/// certification: T1 Novice, T2 Apprentice, T3 Journeyman and above.
inline const char* adventuring_tier_curve(int certification) {
    if (certification <= 0) return "Adventuring_BaseXP_T1_Novice";
    if (certification == 1) return "Adventuring_BaseXP_T2_Apprentice";
    return "Adventuring_BaseXP_T3_Journeyman";
}
/// The kill XP curve the adventuring grant is a share of.
inline constexpr const char* kBaseKillXpCurve = "Base_Kill_XP";

/// A unit's adventuring XP: the two curves read at the player's level, the
/// activity's share, the band's multiplier.
inline int64_t adventuring_xp(double base_kill_xp, double tier_factor, ArtisanActivity activity, uint8_t rarity) {
    static constexpr double kRarity[] = {1, 1.4, 2, 4, 8, 20};
    return std::llround(base_kill_xp * artisan_activity_factor(activity) * tier_factor *
                        kRarity[std::min<uint8_t>(rarity, 5)]);
}

/// A unit's profession XP for `recipe` at band `rarity` (0 Common ... 5
/// Legendary). A crafting recipe's Common, Uncommon and Rare values are its
/// own (design/crafting-recipes.json `xp.profession`, the xp lane's, the slot
/// multiplier in them; all 502 equal the rule, test_artisan_xp); above Rare,
/// the rule with that multiplier. A processing recipe scales its Common value
/// by the processing bands, as C3's XpRolls do. Each x the crafter's artisan
/// rating factor (`rating_factor`, 1 without one), then made whole. 0 for a
/// recipe without XP (the crates).
inline int64_t recipe_profession_xp(const CraftingStationRecipe& recipe, uint8_t rarity, double rating_factor = 1.0) {
    if (!recipe.xp || recipe.xp->profession.empty() || !(recipe.xp->profession[0] > 0)) return 0;
    if (!recipe.fast_craft) return processing_profession_xp(recipe.xp->profession[0], rarity, rating_factor);
    if (rarity < recipe.xp->profession.size()) return std::llround(recipe.xp->profession[rarity] * rating_factor);
    return crafting_profession_xp(std::max(0, certification_rank(recipe.certification)), rarity,
                                  recipe.xp->slot_multiplier.value_or(1.0), rating_factor);
}

/// A unit's adventuring XP for `recipe` at band `rarity`: its formula's
/// activity (Craft 0.5, Process and Harvest_Medium 0.2), the two curves read
/// at the player's level. 0 when it names no formula or the curves are not
/// there.
inline int64_t recipe_adventuring_xp(const CraftingStationRecipe& recipe, uint8_t rarity, double base_kill_xp,
                                     double tier_factor) {
    if (!recipe.xp || recipe.xp->adventuring_formula.empty() || !(base_kill_xp > 0)) return 0;
    return adventuring_xp(base_kill_xp, tier_factor, artisan_activity(recipe.xp->adventuring_formula), rarity);
}

/// What one FastCraft unit grants (docs/crafting.md C4; retail grants once a
/// unit, after its Add): the recipe's profession's XP, to the leveling type
/// its XP names, and Adventuring's, both at the band of the craft's
/// input-derived quality. Retail grants a finished T3 item less than its
/// final rarity allows (a lower, pre-upgrade band); nothing is upgraded here,
/// and T1 Common inputs are Common under every rule the research weighed.
/// The profession's XP is x the crafter's artisan rating factor
/// (`rating_factor`), Adventuring's is not: no profession rating moves it.
struct ArtisanXpGrant {
    uint64_t leveling_type = 0;  // the profession's LevelingTypeDef; 0 without XP
    int64_t profession = 0;
    int64_t adventuring = 0;
    uint8_t rarity = 0;
};
inline ArtisanXpGrant craft_xp_grant(const CraftingStationRecipe& recipe, uint32_t quality, double base_kill_xp,
                                     double tier_factor, double rating_factor = 1.0) {
    ArtisanXpGrant grant;
    grant.rarity = xp_rarity_of_quality(quality);
    if (!recipe.xp) return grant;
    grant.leveling_type = recipe.xp->leveling_type;
    grant.profession = grant.leveling_type ? recipe_profession_xp(recipe, grant.rarity, rating_factor) : 0;
    grant.adventuring = recipe_adventuring_xp(recipe, grant.rarity, base_kill_xp, tier_factor);
    return grant;
}

}  // namespace aoc::world
