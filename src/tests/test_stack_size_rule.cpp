// Stack size calculations from item definitions, tags, and character artisan stats.
#include "items/stack_size_rule.h"
#include "stats/stat_design_data.h"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#undef NDEBUG
#include <cassert>

using namespace aoc::items;

int main() {
    // -------------------------------------------------------------------------
    // tag_matches(item_tag, stat_tag)
    // -------------------------------------------------------------------------
    // Equal tags match identically
    assert(tag_matches("Artisanship.Gathering", "Artisanship.Gathering"));
    assert(tag_matches("Artisanship.Gathering.Mining", "Artisanship.Gathering.Mining"));

    // An item tag continuing a stat tag after a '.' matches
    assert(tag_matches("Artisanship.Gathering.Mining", "Artisanship.Gathering"));
    assert(tag_matches("Artisanship.Gathering.Mining.Deep", "Artisanship.Gathering"));

    // A longer item tag whose prefix is NOT followed by '.' does not match
    assert(!tag_matches("Artisanship.GatheringX", "Artisanship.Gathering"));
    assert(!tag_matches("Artisanship.GatheringMining", "Artisanship.Gathering"));

    // An item tag shorter than the stat tag does not match
    assert(!tag_matches("Artisanship", "Artisanship.Gathering"));
    assert(!tag_matches("Artisanship.Gather", "Artisanship.Gathering"));

    // Empty string edge cases
    assert(tag_matches("", ""));
    assert(!tag_matches("", "Artisanship.Gathering"));
    assert(!tag_matches("Artisanship.Gathering", ""));

    // Disjoint gameplay tags do not match
    assert(!tag_matches("Artisanship.Processing", "Artisanship.Gathering"));
    assert(!tag_matches("Combat.Melee", "Artisanship.Gathering"));

    // -------------------------------------------------------------------------
    // stack_stats() structural invariants
    // -------------------------------------------------------------------------
    const auto& rules = stack_stats();
    // stack_stats table must be non-empty
    assert(!rules.empty());

    std::set<uint64_t> seen_stat_ids;
    std::map<std::string, std::pair<int, int>> tag_action_counts; // tag -> {add_count, mult_count}
    for (const auto& rule : rules) {
        // Every stat_id in stack_stats() is unique
        const bool inserted = seen_stat_ids.insert(rule.stat_id).second;
        assert(inserted);
        assert(!rule.tag.empty());
        if (!rule.multiply) {
            tag_action_counts[rule.tag].first++;
        } else {
            tag_action_counts[rule.tag].second++;
        }
    }
    // Number of unique stat_ids equals total rule count
    assert(seen_stat_ids.size() == rules.size());

    // Every tag in stack_stats() has exactly one Add (false) and one Mult (true) entry
    for (const auto& [tag, counts] : tag_action_counts) {
        assert(counts.first == 1);
        assert(counts.second == 1);
    }
    assert(tag_action_counts.size() * 2 == rules.size());

    // -------------------------------------------------------------------------
    // is_character_stat and replicates_base_and_equipment
    // -------------------------------------------------------------------------
    // is_character_stat is false only for kMaxDurabilityStat
    assert(!is_character_stat(kMaxDurabilityStat));
    assert(is_character_stat(kFishingSportPowerStat));
    assert(is_character_stat(0ULL));
    assert(is_character_stat(0x12345678ULL));
    for (const auto& rule : rules) {
        assert(is_character_stat(rule.stat_id));
    }

    // replicates_base_and_equipment is true for the stats whose definition sets bReplicatesBaseAndEquipmentBuckets and for no other
    assert(replicates_base_and_equipment(kFishingSportPowerStat));
    assert(!replicates_base_and_equipment(kMaxDurabilityStat));
    assert(!replicates_base_and_equipment(0ULL));
    assert(!replicates_base_and_equipment(0x12345678ULL));
    for (const auto& rule : rules) {
        assert(!replicates_base_and_equipment(rule.stat_id));
    }
    // Which those are is the design data's to say (docs/stat-system.md "Flagged stats"): the predicate is true for exactly the
    // definitions whose flag is set, so a flagged stat the list misses (it once knew Power alone, and a worn Hook_Rate, Keep_Lure or
    // Rare_Fish_Chance became a 16-byte item for a record the client reads as 24) fails here, and so does an id it has by mistake.
    {
        const auto design_dir = std::filesystem::path(AOC_REPO_ROOT) / "design";
        const auto path = [&](const char* name) { return (design_dir / name).string(); };
        const auto design = aoc::stats::StatDesignData::load({
            path("stat-definitions.json"), path("stat-initializers.json"), path("stat-equations.json"),
            path("stat-curves.json"), path("stat-formulas.json")});
        std::set<uint64_t> flagged;
        for (const auto& [id, definition] : design.definitions())
            if (definition.replicates_base_and_equipment_buckets) flagged.insert(id);
        assert(!flagged.empty());
        for (const auto& [id, definition] : design.definitions())
            assert(replicates_base_and_equipment(id) == definition.replicates_base_and_equipment_buckets);
        // The one list holds each of them once and nothing else, so a stat the design does not know is no flagged stat either.
        assert(kBaseAndEquipmentStats.size() == flagged.size());
        for (const auto id : kBaseAndEquipmentStats) assert(flagged.count(id) == 1);
        // An unflagged stat of the same family is a plain 16-byte item.
        const auto* size_large = design.definition_named("Artisan_Gathering_Fishing_Sport_Size_Large");
        assert(size_large && !size_large->replicates_base_and_equipment_buckets && !replicates_base_and_equipment(size_large->id));
    }

    // -------------------------------------------------------------------------
    // stack_modifiers(stats)
    // -------------------------------------------------------------------------
    auto it_add = std::find_if(rules.begin(), rules.end(), [](const auto& r) { return !r.multiply; });
    assert(it_add != rules.end());
    const auto& first_add = *it_add;

    auto it_mult = std::find_if(rules.begin(), rules.end(), [](const auto& r) { return r.multiply; });
    assert(it_mult != rules.end());
    const auto& first_mult = *it_mult;

    // An empty stat list gives no modifiers
    assert(stack_modifiers({}).empty());

    // Zero-valued stats (or stats summing to zero) give no modifiers
    assert(stack_modifiers({{first_add.stat_id, 0.0}}).empty());
    assert(stack_modifiers({{first_mult.stat_id, 0.0}}).empty());
    assert(stack_modifiers({{first_add.stat_id, 5.0}, {first_add.stat_id, -5.0}}).empty());

    // One Add stat of value 5 gives one StackModifier with that tag, multiply=false, value=5
    const auto add_result = stack_modifiers({{first_add.stat_id, 5.0}});
    assert(add_result.size() == 1);
    assert((add_result[0] == StackModifier{first_add.tag, false, 5.0f}));

    // One Mult stat of value 0.5 gives one StackModifier with that tag, multiply=true, value=1.5
    const auto mult_result = stack_modifiers({{first_mult.stat_id, 0.5}});
    assert(mult_result.size() == 1);
    assert((mult_result[0] == StackModifier{first_mult.tag, true, 1.5f}));

    // Two stats with the same id sum before conversion (2 + 3 = 5 for Add; 1 + (2 + 3) = 6 for Mult)
    const auto sum_add = stack_modifiers({{first_add.stat_id, 2.0}, {first_add.stat_id, 3.0}});
    assert(sum_add.size() == 1);
    assert((sum_add[0] == StackModifier{first_add.tag, false, 5.0f}));

    const auto sum_mult = stack_modifiers({{first_mult.stat_id, 2.0}, {first_mult.stat_id, 3.0}});
    assert(sum_mult.size() == 1);
    assert((sum_mult[0] == StackModifier{first_mult.tag, true, 6.0f}));

    // Modifier order follows stack_stats() order, not the order of the input stats
    const auto reversed_input = stack_modifiers({{first_mult.stat_id, 0.5}, {first_add.stat_id, 5.0}});
    assert(reversed_input.size() == 2);
    assert((reversed_input[0] == StackModifier{first_add.tag, false, 5.0f}));
    assert((reversed_input[1] == StackModifier{first_mult.tag, true, 1.5f}));

    const auto& last_rule = rules.back();
    const auto cross_tag = stack_modifiers({{last_rule.stat_id, 1.0}, {first_add.stat_id, 2.0}});
    assert(cross_tag.size() == 2);
    assert(cross_tag[0].tag == first_add.tag);
    assert(cross_tag[1].tag == last_rule.tag);

    // Stat id not present in the table changes nothing
    constexpr uint64_t kUnknownStatId = 0xdeadbeef12345678ULL;
    assert(stack_modifiers({{kUnknownStatId, 100.0}}).empty());
    const auto with_unknown = stack_modifiers({{kUnknownStatId, 50.0}, {first_add.stat_id, 5.0}});
    assert(with_unknown == add_result);

    // -------------------------------------------------------------------------
    // stack_limit(item, modifiers)
    // -------------------------------------------------------------------------
    ItemDefinition item_unaffected;
    item_unaffected.max_stack_size = 100;
    item_unaffected.max_stack_size_affected_by_stats = false;
    item_unaffected.item_type_tags = {"Artisanship.Gathering.Mining"};

    ItemDefinition item_affected;
    item_affected.max_stack_size = 100;
    item_affected.max_stack_size_affected_by_stats = true;
    item_affected.item_type_tags = {"Artisanship.Gathering.Mining"};

    const std::vector<StackModifier> active_modifiers = {
        {"Artisanship.Gathering", false, 50.0f},
        {"Artisanship.Gathering", true, 2.0f},
    };

    // Item with max_stack_size_affected_by_stats == false returns base regardless of modifiers
    assert(stack_limit(item_unaffected, active_modifiers) == 100u);
    assert(stack_limit(item_unaffected, std::vector<StackModifier>{}) == 100u);

    // Empty modifiers return the base stack size
    assert(stack_limit(item_affected, std::vector<StackModifier>{}) == 100u);

    // Modifier whose tag matches none of the item's tags changes nothing
    const std::vector<StackModifier> non_matching_modifiers = {
        {"Artisanship.Processing", false, 50.0f},
        {"Combat.Melee", true, 2.0f},
    };
    assert(stack_limit(item_affected, non_matching_modifiers) == 100u);

    // Matching Add modifier adds value truncated toward zero (base 100 + 5.9 gives 105)
    const std::vector<StackModifier> add_5_9 = {{"Artisanship.Gathering", false, 5.9f}};
    assert(stack_limit(item_affected, add_5_9) == 105u);

    // Matching Mult modifier of 1.5 on base 100 gives 150 (base * 1.5 - base + 0 = 50 bonus)
    const std::vector<StackModifier> mult_1_5 = {{"Artisanship.Gathering", true, 1.5f}};
    assert(stack_limit(item_affected, mult_1_5) == 150u);

    // Add then Mult vs Mult then Add: traced by hand through the loop.
    // Base 100, Add 20.0f, Mult 1.5f:
    // [Add, Mult]:
    //   iter 1 (Add): bonus = static_cast<int32_t>(0 + 20.0f) = 20
    //   iter 2 (Mult): step = 100 * 1.5f - 100 + 20 = 50 + 20 = 70.0f -> bonus = 70
    //   limit = 100 + 70 = 170
    // [Mult, Add]:
    //   iter 1 (Mult): step = 100 * 1.5f - 100 + 0 = 50.0f -> bonus = 50
    //   iter 2 (Add): step = 50 + 20.0f = 70.0f -> bonus = 70
    //   limit = 100 + 70 = 170
    const std::vector<StackModifier> add_then_mult = {
        {"Artisanship.Gathering", false, 20.0f},
        {"Artisanship.Gathering", true, 1.5f},
    };
    const std::vector<StackModifier> mult_then_add = {
        {"Artisanship.Gathering", true, 1.5f},
        {"Artisanship.Gathering", false, 20.0f},
    };
    assert(stack_limit(item_affected, add_then_mult) == 170u);
    assert(stack_limit(item_affected, mult_then_add) == 170u);
    assert(stack_limit(item_affected, add_then_mult) == stack_limit(item_affected, mult_then_add));

    // Also with fractional Add (+5.9f) and Mult (1.5f):
    // [Add, Mult]: iter 1 bonus=5; iter 2 step=50+5=55.0f -> bonus=55 -> limit=155
    // [Mult, Add]: iter 1 bonus=50; iter 2 step=50+5.9=55.9f -> bonus=55 -> limit=155
    const std::vector<StackModifier> frac_add_then_mult = {
        {"Artisanship.Gathering", false, 5.9f},
        {"Artisanship.Gathering", true, 1.5f},
    };
    const std::vector<StackModifier> frac_mult_then_add = {
        {"Artisanship.Gathering", true, 1.5f},
        {"Artisanship.Gathering", false, 5.9f},
    };
    assert(stack_limit(item_affected, frac_add_then_mult) == 155u);
    assert(stack_limit(item_affected, frac_mult_then_add) == 155u);

    // Large negative Add bounds the stack limit at 1, never 0 or below
    assert(stack_limit(item_affected, {{"Artisanship.Gathering", false, -500.0f}}) == 1u);
    assert(stack_limit(item_affected, {{"Artisanship.Gathering", false, -100.0f}}) == 1u);
    assert(stack_limit(item_affected, {{"Artisanship.Gathering", false, -99.0f}}) == 1u);
    assert(stack_limit(item_affected, {{"Artisanship.Gathering", false, -10000.0f}}) == 1u);

    // -------------------------------------------------------------------------
    // stack_limit(item, stats) overload
    // -------------------------------------------------------------------------
    // Overload equals stack_limit(item, stack_modifiers(stats)) across various stat inputs
    const std::vector<StatValue> empty_stats = {};
    assert(stack_limit(item_affected, empty_stats) == stack_limit(item_affected, stack_modifiers(empty_stats)));
    assert(stack_limit(item_affected, empty_stats) == 100u);

    const std::vector<StatValue> single_add_stat = {{first_add.stat_id, 10.0}};
    assert(stack_limit(item_affected, single_add_stat) == stack_limit(item_affected, stack_modifiers(single_add_stat)));
    assert(stack_limit(item_affected, single_add_stat) == 110u);

    const std::vector<StatValue> single_mult_stat = {{first_mult.stat_id, 0.5}};
    assert(stack_limit(item_affected, single_mult_stat) == stack_limit(item_affected, stack_modifiers(single_mult_stat)));
    assert(stack_limit(item_affected, single_mult_stat) == 150u);

    const std::vector<StatValue> combined_stats = {
        {first_add.stat_id, 20.0},
        {first_mult.stat_id, 0.5},
    };
    assert(stack_limit(item_affected, combined_stats) == stack_limit(item_affected, stack_modifiers(combined_stats)));
    assert(stack_limit(item_affected, combined_stats) == 170u);

    const std::vector<StatValue> repeated_stat_ids = {
        {first_add.stat_id, 12.0},
        {first_add.stat_id, 8.0},
    };
    assert(stack_limit(item_affected, repeated_stat_ids) == stack_limit(item_affected, stack_modifiers(repeated_stat_ids)));
    assert(stack_limit(item_affected, repeated_stat_ids) == 120u);

    assert(stack_limit(item_unaffected, combined_stats) == stack_limit(item_unaffected, stack_modifiers(combined_stats)));
    assert(stack_limit(item_unaffected, combined_stats) == 100u);

    std::cout << "test_stack_size_rule: pass\n";
    return 0;
}
