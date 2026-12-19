#ifdef NDEBUG
#undef NDEBUG
#endif
#include "features/crafting/data/reward_selection.h"

#include <cassert>
#include <stdexcept>
#include <utility>

using aoc::world::CraftRewardSelection;
using aoc::world::select_craft_outputs;

int main() {
    const std::vector<CraftRewardSelection> all{{"All"}, {"All"}};
    assert((select_craft_outputs(all, []() -> double { assert(false); return 0; }) ==
            std::vector<size_t>{0, 1}));

    // CacheDB husbandry containers: Horse is PureRandom over six rewards;
    // T2 Scorpion is PerElementWeightedRandom with weights 25/25/50.
    std::vector<CraftRewardSelection> horse;
    for (uint32_t i = 0; i < 6; ++i) horse.push_back({"PureRandom", "horse", i});
    for (size_t i = 0; i < 6; ++i) {
        unsigned draws = 0;
        assert((select_craft_outputs(horse, [&] { ++draws; return (i + 0.5) / 6.0; }) ==
                std::vector<size_t>{i}));
        assert(draws == 1);
    }
    const std::vector<CraftRewardSelection> scorpion{
        {"PerElementWeightedRandom", "scorpion", 0, 25},
        {"PerElementWeightedRandom", "scorpion", 1, 25},
        {"PerElementWeightedRandom", "scorpion", 2, 50}};
    for (const auto [draw, expected] : std::vector<std::pair<double, size_t>>{
             {0.0, 0}, {0.249999, 0}, {0.25, 1}, {0.499999, 1}, {0.5, 2}, {0.999999, 2}, {1.0, 2}})
        assert((select_craft_outputs(scorpion, [=] { return draw; }) == std::vector<size_t>{expected}));

    // One selected reward can contain multiple items, and each container
    // rolls independently. All outputs consume no draws.
    const std::vector<CraftRewardSelection> grouped{
        {"All"},
        {"PerElementWeightedRandom", "a", 0, 0},
        {"PerElementWeightedRandom", "a", 1, 50},
        {"PerElementWeightedRandom", "a", 1, 50},
        {"PureRandom", "b", 0},
        {"PureRandom", "b", 1}};
    unsigned draws = 0;
    assert((select_craft_outputs(grouped, [&] { ++draws; return 0.99; }) ==
            std::vector<size_t>{0, 2, 3, 5}));
    assert(draws == 2);

    const auto refuses = [](const std::vector<CraftRewardSelection>& outputs) {
        try { select_craft_outputs(outputs, [] { return 0.0; }); }
        catch (const std::invalid_argument&) { return true; }
        return false;
    };
    assert(refuses({{"PerElementWeightedRandom", "missing", 0}}));
    assert(refuses({{"PerElementWeightedRandom", "zero", 0, 0}}));
    assert(refuses({{"PureRandom", "many", 0, {}, 2}}));
    assert(refuses({{"PureRandom", "mixed", 0}, {"PerElementWeightedRandom", "mixed", 1, 1}}));
    assert(refuses({{"PerElementWeightedRandom", "bad", 0, 1},
                    {"PerElementWeightedRandom", "bad", 0, 2}}));
}
