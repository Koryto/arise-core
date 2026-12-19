// The six rarities' quality floors, written once (items/item_rarity.h). The sport lane's lure link (sport_fishing.inl) and the
// harbour crate trade's `!harbour` commands (harbours.inl) used to carry their own copies of {1, 6, 16, 31, 51, 71}; MR !142's
// review found two tables for one fact, and this holds the one: the floors are the ones the repo already pins elsewhere
// (test_trade_catalog's crate qualities, test_harbour_crate_trade's floors), the tier of a quality is the last floor at or
// below it, and the names are in the same order as the floors. Needs no database and no data file.
#include "items/item_rarity.h"

#include <cstdint>
#include <iostream>
#include <string>

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (condition) return;
    std::cerr << "test_item_rarity: FAILED: " << what << "\n";
    ++failures;
}

}  // namespace

int main() {
    using namespace aoc::items;

    check((kRarityQualityFloors == std::array<uint32_t, 6>{1, 6, 16, 31, 51, 71}),
          "the floors are 1, 6, 16, 31, 51, 71 (gathering-rarity.md, the crates' qualities)");
    check(std::string(kRarityNames[0]) == "Common" && std::string(kRarityNames[1]) == "Uncommon" &&
              std::string(kRarityNames[2]) == "Rare" && std::string(kRarityNames[3]) == "Heroic" &&
              std::string(kRarityNames[4]) == "Epic" && std::string(kRarityNames[5]) == "Legendary",
          "the names run Common to Legendary, one for each floor");
    for (size_t i = 1; i < kRarityQualityFloors.size(); ++i)
        check(kRarityQualityFloors[i] > kRarityQualityFloors[i - 1], "the floors rise");

    // The tier of a quality: the last floor at or below it, Common below the first. Each floor is its own tier and the
    // quality just under it is the tier before.
    check(rarity_tier_of_quality(0) == 0 && rarity_tier_of_quality(1) == 0 && rarity_tier_of_quality(5) == 0,
          "qualities 0 to 5 are Common");
    for (size_t i = 1; i < kRarityQualityFloors.size(); ++i) {
        check(rarity_tier_of_quality(kRarityQualityFloors[i]) == i, "a floor is its own tier");
        check(rarity_tier_of_quality(kRarityQualityFloors[i] - 1) == i - 1, "the quality under a floor is the tier before");
    }
    check(rarity_tier_of_quality(71) == 5 && rarity_tier_of_quality(100) == 5 && rarity_tier_of_quality(101) == 5,
          "71 and above is Legendary, the 101 of a perfect roll too");

    if (failures) {
        std::cerr << "test_item_rarity: " << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "test_item_rarity: ok\n";
    return 0;
}
