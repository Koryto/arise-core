#pragma once
// A processing recipe's byproduct table (t99, the recipe's DistributionRewardId) and its roll, shared by both station
// pipelines (docs/crafting.md C3): the starting areas' stations (world/processing_jobs.h roll_processing_items, over
// design/crafting-station-recipes.json) and the town and plot stations (features/crafting/net/processing_jobs.cpp,
// over design/crafting-recipes.json). Both files carry the tables in one shape, written from the strict CacheDB parse
// (design generator and make_recipe_distributions.py). Pure: the draws are passed in.
//
// The roll (Multinomial, the only algorithm the 18 tables of CL439850 use): one entry a unit, weight / total, an
// empty entry rolls nothing -- Crush Granite's Copper/Zinc/Tendonite/Coal/nothing at 1/1/1/1/4, 12.5% each. That
// retail rolls a unit at weight / total is the server's inference (docs/crafting.md, the t99 pass is not decoded in
// the client); a retail Crush Granite claim gave Raw Copper x1 beside Sand x1 (design generator:45-46).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace aoc::world {

/// A t99 table a processing recipe rolls a byproduct from: one entry a roll,
/// weighted; an empty entry rolls nothing.
struct RecipeDistribution {
    struct Item { uint64_t item = 0; std::string name; uint32_t count = 1; };
    std::string name, algorithm;
    std::vector<double> weights;
    std::vector<std::vector<Item>> entries;
};

/// What a roll of a table made: `count` of `item`.
struct DistributionRoll {
    uint64_t item = 0;
    uint64_t count = 0;
    bool operator==(const DistributionRoll&) const = default;
};

/// `table` rolled once for each of `units`: one entry a unit, `uniform` drawn once a unit (none: 0; a draw is held to
/// [0, 1)), its weight walked against the total of the weights (a weight below 0 counts as 0). Each item once, its
/// counts added up, in the order first rolled; an item 0 or a count 0 adds nothing. A table with no entries or a
/// total of 0 rolls nothing and draws nothing. A walk past the last entry (more weights than entries, which no loaded
/// table has) rolls nothing for that unit.
inline std::vector<DistributionRoll> roll_recipe_distribution(const RecipeDistribution& table, uint32_t units,
                                                              const std::function<double()>& uniform) {
    std::vector<DistributionRoll> rolls;
    if (table.entries.empty()) return rolls;
    double total = 0;
    for (const double w : table.weights) total += std::max(0.0, w);
    if (!(total > 0)) return rolls;
    const auto draw = [&]() {
        const double u = uniform ? uniform() : 0.0;
        return u < 0 ? 0.0 : u >= 1 ? std::nextafter(1.0, 0.0) : u;
    };
    for (uint32_t unit = 0; unit < units; ++unit) {
        double at = draw() * total;
        size_t entry = table.entries.size() - 1;
        for (size_t e = 0; e < table.weights.size(); ++e) {
            const double w = std::max(0.0, table.weights[e]);
            if (at < w) {
                entry = e;
                break;
            }
            at -= w;
        }
        if (entry >= table.entries.size()) continue;
        for (const auto& item : table.entries[entry]) {
            if (!item.item || !item.count) continue;
            const auto same = std::find_if(rolls.begin(), rolls.end(),
                                           [&](const DistributionRoll& roll) { return roll.item == item.item; });
            if (same != rolls.end()) same->count += item.count;
            else rolls.push_back({item.item, item.count});
        }
    }
    return rolls;
}

}  // namespace aoc::world
