// The rules these edge cases run against are cited in src/tests/test_artisan_xp.cpp
// (docs/crafting.md). The values asserted below are this code's own output at the
// edges, pinned so that a change shows; they are not captured values, and
// where one disagrees with the cited document the document is right.

// Edge tests for artisan XP: rarity bands, activity factors, base curves, tier boundaries, slot multipliers, and grant rules.
#include "world/artisan_xp.h"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#undef NDEBUG
#include <cassert>

using namespace aoc::world;

int main() {
    // 1. xp_rarity_of_quality: exact values at both sides of all band boundaries (5/6, 15/16, 30/31, 50/51, 70/71) and extremes (0, UINT32_MAX).
    {
        assert(xp_rarity_of_quality(0) == 0);
        assert(xp_rarity_of_quality(5) == 0);
        assert(xp_rarity_of_quality(6) == 1);
        assert(xp_rarity_of_quality(15) == 1);
        assert(xp_rarity_of_quality(16) == 2);
        assert(xp_rarity_of_quality(30) == 2);
        assert(xp_rarity_of_quality(31) == 3);
        assert(xp_rarity_of_quality(50) == 3);
        assert(xp_rarity_of_quality(51) == 4);
        assert(xp_rarity_of_quality(70) == 4);
        assert(xp_rarity_of_quality(71) == 5);
        assert(xp_rarity_of_quality(72) == 5);
        assert(xp_rarity_of_quality(std::numeric_limits<uint32_t>::max()) == 5);
    }

    // 2. artisan_activity and factor: keywords, empty string, fallback to Process, precedence of Crafting over Gathering, and activity factors.
    {
        assert(artisan_activity("") == ArtisanActivity::Process);
        assert(artisan_activity("Adventuring_Unknown_BaseXP") == ArtisanActivity::Process);
        assert(artisan_activity("Crafting") == ArtisanActivity::Craft);
        assert(artisan_activity("Gathering") == ArtisanActivity::HarvestMedium);
        assert(artisan_activity("Adventuring_Crafting_BaseXP") == ArtisanActivity::Craft);
        assert(artisan_activity("Adventuring_Gathering_BaseXP") == ArtisanActivity::HarvestMedium);
        assert(artisan_activity("Adventuring_Processing_BaseXP") == ArtisanActivity::Process);
        assert(artisan_activity("Crafting_Gathering") == ArtisanActivity::Craft);
        assert(artisan_activity("Gathering_Crafting") == ArtisanActivity::Craft);
        assert(artisan_activity("adventuring_crafting_basexp") == ArtisanActivity::Process);
        assert(artisan_activity_factor(ArtisanActivity::Craft) == 0.5);
        assert(artisan_activity_factor(ArtisanActivity::Process) == 0.2);
        assert(artisan_activity_factor(ArtisanActivity::HarvestMedium) == 0.2);
    }

    // 3. processing_xp_base: certification limits (<0, 0, 1, 2, 3, 4, 100) and tenfold scaling for AnimalHusbandry.
    {
        assert(processing_xp_base(-100, false) == 50.0);
        assert(processing_xp_base(-1, false) == 50.0);
        assert(processing_xp_base(-1, true) == 500.0);
        assert(processing_xp_base(0, false) == 50.0);
        assert(processing_xp_base(0, true) == 500.0);
        assert(processing_xp_base(1, false) == 60.0);
        assert(processing_xp_base(1, true) == 600.0);
        assert(processing_xp_base(2, false) == 70.0);
        assert(processing_xp_base(2, true) == 700.0);
        assert(processing_xp_base(3, false) == 50.0);
        assert(processing_xp_base(3, true) == 500.0);
        assert(processing_xp_base(4, false) == 50.0);
        assert(processing_xp_base(4, true) == 500.0);
        assert(processing_xp_base(100, false) == 50.0);
        assert(processing_xp_base(100, true) == 500.0);
    }

    // 4. processing_profession_xp: multipliers across all bands (0..6), clamping past band 6 (7, 255), zero, negatives, and std::llround halfway cases.
    {
        assert(processing_profession_xp(70.0, 0) == 70);
        assert(processing_profession_xp(70.0, 1) == 105);
        assert(processing_profession_xp(70.0, 2) == 140);
        assert(processing_profession_xp(70.0, 3) == 175);
        assert(processing_profession_xp(70.0, 4) == 210);
        assert(processing_profession_xp(70.0, 5) == 245);
        assert(processing_profession_xp(70.0, 6) == 280);
        assert(processing_profession_xp(70.0, 7) == 280);
        assert(processing_profession_xp(70.0, 255) == 280);

        assert(processing_profession_xp(0.0, 0) == 0);
        assert(processing_profession_xp(0.0, 6) == 0);

        assert(processing_profession_xp(-50.0, 0) == -50);
        assert(processing_profession_xp(-50.0, 1) == -75);

        assert(processing_profession_xp(55.0, 1) == 83);
        assert(processing_profession_xp(55.0, 3) == 138);
        assert(processing_profession_xp(55.0, 5) == 193);
        assert(processing_profession_xp(1.0, 1) == 2);
    }

    // 5. crafting_profession_xp: base by certification (-1, 0, 1, 2, 3, 4, 100), full rarity table {1,2,3,4,5,6,1}, Artifact drop back to 1, clamping, and slot multipliers.
    {
        assert(crafting_profession_xp(-1, 0, 1.0) == 100);
        assert(crafting_profession_xp(0, 0, 1.0) == 100);
        assert(crafting_profession_xp(1, 0, 1.0) == 200);
        assert(crafting_profession_xp(2, 0, 1.0) == 300);
        assert(crafting_profession_xp(3, 0, 1.0) == 100);
        assert(crafting_profession_xp(4, 0, 1.0) == 100);
        assert(crafting_profession_xp(100, 0, 1.0) == 100);

        assert(crafting_profession_xp(0, 0, 1.0) == 100);
        assert(crafting_profession_xp(0, 1, 1.0) == 200);
        assert(crafting_profession_xp(0, 2, 1.0) == 300);
        assert(crafting_profession_xp(0, 3, 1.0) == 400);
        assert(crafting_profession_xp(0, 4, 1.0) == 500);
        assert(crafting_profession_xp(0, 5, 1.0) == 600);
        assert(crafting_profession_xp(0, 6, 1.0) == 100);
        assert(crafting_profession_xp(0, 7, 1.0) == 100);
        assert(crafting_profession_xp(0, 255, 1.0) == 100);

        assert(crafting_profession_xp(1, 1, 1.0) == 400);
        assert(crafting_profession_xp(1, 5, 1.0) == 1200);
        assert(crafting_profession_xp(1, 6, 1.0) == 200);

        assert(crafting_profession_xp(2, 1, 1.0) == 600);
        assert(crafting_profession_xp(2, 5, 1.0) == 1800);
        assert(crafting_profession_xp(2, 6, 1.0) == 300);

        assert(crafting_profession_xp(0, 0, 0.0) == 0);
        assert(crafting_profession_xp(0, 2, 0.5) == 150);
        assert(crafting_profession_xp(1, 3, 1.5) == 1200);
        assert(crafting_profession_xp(2, 5, 2.0) == 3600);
    }

    // 6. adventuring_tier_curve and kBaseKillXpCurve: tier curve name selection at boundaries (-1, 0, 1, 2, 3, 100) and base kill curve constant.
    {
        assert(std::string_view(adventuring_tier_curve(-10)) == "Adventuring_BaseXP_T1_Novice");
        assert(std::string_view(adventuring_tier_curve(-1)) == "Adventuring_BaseXP_T1_Novice");
        assert(std::string_view(adventuring_tier_curve(0)) == "Adventuring_BaseXP_T1_Novice");
        assert(std::string_view(adventuring_tier_curve(1)) == "Adventuring_BaseXP_T2_Apprentice");
        assert(std::string_view(adventuring_tier_curve(2)) == "Adventuring_BaseXP_T3_Journeyman");
        assert(std::string_view(adventuring_tier_curve(3)) == "Adventuring_BaseXP_T3_Journeyman");
        assert(std::string_view(adventuring_tier_curve(100)) == "Adventuring_BaseXP_T3_Journeyman");
        assert(std::string_view(kBaseKillXpCurve) == "Base_Kill_XP");
    }

    // 7. adventuring_xp: scaling by Craft (0.5), HarvestMedium (0.2), and Process (0.2), full rarity multipliers, clamping at band 5, and zero inputs.
    {
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::Craft, 0) == 50);
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::Craft, 1) == 70);
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::Craft, 2) == 100);
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::Craft, 3) == 200);
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::Craft, 4) == 400);
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::Craft, 5) == 1000);
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::Craft, 6) == 1000);
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::Craft, 255) == 1000);

        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::HarvestMedium, 0) == 20);
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::HarvestMedium, 1) == 28);
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::HarvestMedium, 2) == 40);
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::HarvestMedium, 3) == 80);
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::HarvestMedium, 4) == 160);
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::HarvestMedium, 5) == 400);
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::HarvestMedium, 6) == 400);

        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::Process, 0) == adventuring_xp(100.0, 1.0, ArtisanActivity::HarvestMedium, 0));
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::Process, 3) == adventuring_xp(100.0, 1.0, ArtisanActivity::HarvestMedium, 3));
        assert(adventuring_xp(100.0, 1.0, ArtisanActivity::Process, 5) == adventuring_xp(100.0, 1.0, ArtisanActivity::HarvestMedium, 5));

        assert(adventuring_xp(0.0, 1.0, ArtisanActivity::Craft, 0) == 0);
        assert(adventuring_xp(100.0, 0.0, ArtisanActivity::Craft, 0) == 0);
        assert(adventuring_xp(55.0, 1.0, ArtisanActivity::Craft, 0) == 28);
        assert(adventuring_xp(55.0, 1.0, ArtisanActivity::Craft, 1) == 39);
    }

    // 8. recipe_profession_xp: refusals (!xp, empty vector, profession[0] <= 0), processing delegator, in-vector reads, slot_multiplier.value_or(1.0), and certification rank fallback.
    {
        CraftingStationRecipe rec_no_xp;
        assert(recipe_profession_xp(rec_no_xp, 0) == 0);
        assert(recipe_profession_xp(rec_no_xp, 5) == 0);

        CraftingStationRecipe rec_empty_prof;
        rec_empty_prof.xp = RecipeXp{};
        assert(recipe_profession_xp(rec_empty_prof, 0) == 0);

        CraftingStationRecipe rec_zero_prof;
        rec_zero_prof.xp = RecipeXp{};
        rec_zero_prof.xp->profession = std::vector<double>{0.0};
        assert(recipe_profession_xp(rec_zero_prof, 0) == 0);

        CraftingStationRecipe rec_neg_prof;
        rec_neg_prof.xp = RecipeXp{};
        rec_neg_prof.xp->profession = std::vector<double>{-10.0};
        assert(recipe_profession_xp(rec_neg_prof, 0) == 0);

        CraftingStationRecipe proc_rec;
        proc_rec.fast_craft = false;
        proc_rec.xp = RecipeXp{};
        proc_rec.xp->profession = std::vector<double>{60.0, 999.0};
        assert(recipe_profession_xp(proc_rec, 0) == 60);
        assert(recipe_profession_xp(proc_rec, 1) == 90);
        assert(recipe_profession_xp(proc_rec, 2) == 120);
        assert(recipe_profession_xp(proc_rec, 5) == 210);

        CraftingStationRecipe fc_rec;
        fc_rec.fast_craft = true;
        fc_rec.certification = "Novice";
        fc_rec.xp = RecipeXp{};
        fc_rec.xp->profession = std::vector<double>{100.4, 200.6, 300.2};
        assert(recipe_profession_xp(fc_rec, 0) == 100);
        assert(recipe_profession_xp(fc_rec, 1) == 201);
        assert(recipe_profession_xp(fc_rec, 2) == 300);

        fc_rec.xp->slot_multiplier = std::nullopt;
        assert(recipe_profession_xp(fc_rec, 3) == 400);
        assert(recipe_profession_xp(fc_rec, 5) == 600);
        assert(recipe_profession_xp(fc_rec, 6) == 100);

        fc_rec.xp->slot_multiplier = 1.5;
        assert(recipe_profession_xp(fc_rec, 3) == 600);

        fc_rec.certification = "UnknownCertification";
        fc_rec.xp->slot_multiplier = 1.0;
        assert(recipe_profession_xp(fc_rec, 3) == 400);

        fc_rec.certification = "Apprentice";
        assert(recipe_profession_xp(fc_rec, 3) == 800);

        fc_rec.certification = "Journeyman";
        assert(recipe_profession_xp(fc_rec, 3) == 1200);

        fc_rec.certification = "Master";
        assert(recipe_profession_xp(fc_rec, 3) == 400);
    }

    // 9. recipe_adventuring_xp: refusals (!xp, empty formula, base_kill_xp <= 0) and adventuring formulas (Crafting, Gathering, Processing).
    {
        CraftingStationRecipe adv_rec;
        assert(recipe_adventuring_xp(adv_rec, 0, 100.0, 1.0) == 0);

        adv_rec.xp = RecipeXp{};
        assert(recipe_adventuring_xp(adv_rec, 0, 100.0, 1.0) == 0);

        adv_rec.xp->adventuring_formula = "Adventuring_Crafting_BaseXP";
        assert(recipe_adventuring_xp(adv_rec, 0, 0.0, 1.0) == 0);
        assert(recipe_adventuring_xp(adv_rec, 0, -50.0, 1.0) == 0);

        assert(recipe_adventuring_xp(adv_rec, 0, 100.0, 1.0) == 50);
        assert(recipe_adventuring_xp(adv_rec, 3, 100.0, 1.0) == 200);

        adv_rec.xp->adventuring_formula = "Adventuring_Gathering_BaseXP";
        assert(recipe_adventuring_xp(adv_rec, 0, 100.0, 1.0) == 20);
        assert(recipe_adventuring_xp(adv_rec, 3, 100.0, 1.0) == 80);

        adv_rec.xp->adventuring_formula = "Adventuring_Processing_BaseXP";
        assert(recipe_adventuring_xp(adv_rec, 0, 100.0, 1.0) == 20);

        adv_rec.xp->adventuring_formula = "Adventuring_Custom_BaseXP";
        assert(recipe_adventuring_xp(adv_rec, 0, 100.0, 1.0) == 20);

        assert(recipe_adventuring_xp(adv_rec, 0, 100.0, 0.0) == 0);
    }

    // 10. craft_xp_grant: rarity derived when !recipe.xp, profession zeroed when leveling_type == 0, full grant fields, and quality/level extremes.
    {
        CraftingStationRecipe no_xp_rec;
        auto g0 = craft_xp_grant(no_xp_rec, 0, 100.0, 1.0);
        assert(g0.rarity == 0 && g0.leveling_type == 0 && g0.profession == 0 && g0.adventuring == 0);
        auto g16 = craft_xp_grant(no_xp_rec, 16, 100.0, 1.0);
        assert(g16.rarity == 2 && g16.leveling_type == 0 && g16.profession == 0 && g16.adventuring == 0);
        auto g71 = craft_xp_grant(no_xp_rec, 71, 100.0, 1.0);
        assert(g71.rarity == 5 && g71.leveling_type == 0 && g71.profession == 0 && g71.adventuring == 0);
        auto gmax = craft_xp_grant(no_xp_rec, std::numeric_limits<uint32_t>::max(), 100.0, 1.0);
        assert(gmax.rarity == 5 && gmax.leveling_type == 0 && gmax.profession == 0 && gmax.adventuring == 0);

        CraftingStationRecipe rec_zero_lt;
        rec_zero_lt.fast_craft = true;
        rec_zero_lt.certification = "Novice";
        rec_zero_lt.xp = RecipeXp{};
        rec_zero_lt.xp->leveling_type = 0;
        rec_zero_lt.xp->profession = std::vector<double>{100.0};
        rec_zero_lt.xp->adventuring_formula = "Adventuring_Crafting_BaseXP";
        auto g_zero_lt = craft_xp_grant(rec_zero_lt, 1, 100.0, 1.0);
        assert(g_zero_lt.rarity == 0);
        assert(g_zero_lt.leveling_type == 0);
        assert(g_zero_lt.profession == 0);
        assert(g_zero_lt.adventuring == 50);

        CraftingStationRecipe full_rec = rec_zero_lt;
        full_rec.xp->leveling_type = 0xabcdef123456ULL;
        auto g_full = craft_xp_grant(full_rec, 1, 100.0, 1.0);
        assert(g_full.rarity == 0);
        assert(g_full.leveling_type == 0xabcdef123456ULL);
        assert(g_full.profession == 100);
        assert(g_full.adventuring == 50);

        assert(craft_xp_grant(full_rec, 5, 100.0, 1.0).rarity == 0);
        assert(craft_xp_grant(full_rec, 6, 100.0, 1.0).rarity == 1);
        assert(craft_xp_grant(full_rec, 15, 100.0, 1.0).rarity == 1);
        assert(craft_xp_grant(full_rec, 16, 100.0, 1.0).rarity == 2);
        assert(craft_xp_grant(full_rec, 30, 100.0, 1.0).rarity == 2);
        assert(craft_xp_grant(full_rec, 31, 100.0, 1.0).rarity == 3);
        assert(craft_xp_grant(full_rec, 50, 100.0, 1.0).rarity == 3);
        assert(craft_xp_grant(full_rec, 51, 100.0, 1.0).rarity == 4);
        assert(craft_xp_grant(full_rec, 70, 100.0, 1.0).rarity == 4);
        assert(craft_xp_grant(full_rec, 71, 100.0, 1.0).rarity == 5);

        assert(craft_xp_grant(full_rec, 1, 0.0, 1.0).adventuring == 0);
        assert(craft_xp_grant(full_rec, 1, -100.0, 1.0).adventuring == 0);
        assert(craft_xp_grant(full_rec, 1, 100.0, 0.0).adventuring == 0);
    }

    // 11. Quantity scaling and isolation: unit value made whole before multiplying by Quantity, and bonus outputs/byproducts earn no XP.
    {
        const double half_common = 55.0;
        const int64_t unit_prof = processing_profession_xp(half_common, 1);
        assert(unit_prof == 83);
        const uint32_t qty = 3;
        const int64_t total_prof = static_cast<int64_t>(qty) * unit_prof;
        assert(total_prof == 249);
        assert(total_prof != std::llround(static_cast<double>(qty) * (half_common * 1.5)));

        const double half_kill = 55.0;
        const int64_t unit_adv = adventuring_xp(half_kill, 1.0, ArtisanActivity::Craft, 0);
        assert(unit_adv == 28);
        const uint32_t adv_qty = 2;
        const int64_t total_adv = static_cast<int64_t>(adv_qty) * unit_adv;
        assert(total_adv == 56);
        assert(total_adv != std::llround(static_cast<double>(adv_qty) * (half_kill * 0.5 * 1.0 * 1.0)));

        CraftingStationRecipe rec_plain;
        rec_plain.name = "PlainRecipe";
        rec_plain.fast_craft = true;
        rec_plain.certification = "Novice";
        rec_plain.xp = RecipeXp{};
        rec_plain.xp->leveling_type = 0x1111ULL;
        rec_plain.xp->profession = std::vector<double>{100.0};
        rec_plain.xp->adventuring_formula = "Adventuring_Crafting_BaseXP";
        RecipeOutput out1;
        out1.item = 1001;
        out1.count = 1;
        out1.selection = "All";
        rec_plain.outputs.push_back(out1);

        CraftingStationRecipe rec_bonus = rec_plain;
        rec_bonus.name = "BonusAndByproductsRecipe";
        RecipeOutput out2;
        out2.item = 1002;
        out2.count = 10;
        out2.selection = "PureRandom";
        rec_bonus.outputs.push_back(out2);
        RecipeDistribution dist;
        dist.name = "ByproductsTable";
        dist.weights = std::vector<double>{1.0, 2.0};
        RecipeDistribution::Item item1;
        item1.item = 2001;
        item1.name = "Slag";
        item1.count = 5;
        RecipeDistribution::Item item2;
        item2.item = 2002;
        item2.name = "Gem";
        item2.count = 1;
        dist.entries = std::vector<std::vector<RecipeDistribution::Item>>{{item1}, {item2}};
        rec_bonus.distribution = dist;

        assert(recipe_profession_xp(rec_plain, 0) == recipe_profession_xp(rec_bonus, 0));
        assert(recipe_profession_xp(rec_plain, 3) == recipe_profession_xp(rec_bonus, 3));
        assert(recipe_adventuring_xp(rec_plain, 0, 100.0, 1.0) == recipe_adventuring_xp(rec_bonus, 0, 100.0, 1.0));
        assert(recipe_adventuring_xp(rec_plain, 3, 100.0, 1.0) == recipe_adventuring_xp(rec_bonus, 3, 100.0, 1.0));

        const auto grant_plain = craft_xp_grant(rec_plain, 1, 100.0, 1.0);
        const auto grant_bonus = craft_xp_grant(rec_bonus, 1, 100.0, 1.0);
        assert(grant_plain.profession == grant_bonus.profession);
        assert(grant_plain.adventuring == grant_bonus.adventuring);
        assert(grant_plain.rarity == grant_bonus.rarity);
        assert(grant_plain.leveling_type == grant_bonus.leveling_type);
    }

    std::cout << "test_artisan_xp_edges: ok\n";
    return 0;
}
