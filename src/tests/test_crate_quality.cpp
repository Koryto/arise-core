// The quality of a packed commodity crate (world/crate_quality.h) against the five node packs retail's captures hold (design generator/;
// docs/trading.md "Where the captures differ from what is built"):
//   * each pack's removed stacks become its entries' bands (the certificate, then the ore, plants and animals) and the bands the crate's quality: 1, 2, 31, 40
//     (40.5) and 57, the qualities of the crates the packs added. develop's rule, the floor of the mean of the entries' floored count-weighted qualities, made
//     1, 2, 34, 44 and 58. The Guild cleric's entries (11/3 ore, 24/5 animals) are the ones that hold the count weighting: a mean over the stacks and not over
//     their counts makes its ore 7/2 and its animals 14/3, and a crate of 56;
//   * a Legendary certificate over Common materials, which no capture has: 8 (develop's rule made it 18);
//   * the rule's edges: no entries, an entry with nothing taken, the top band and one above it, a count past 32 bits, every entry at one band;
//   * the integer bands of four entries against their closed form, and the widest denominators the station takes (1, 12, 12 and 5) against a hand-worked mean;
//   * past 64 bits, which the materials-not-required mode can reach with enough items held: the last size of three tag costs that fits and the next, and a step
//     past each check of the arithmetic -- nullopt there, where a wrapped number made a wrong quality.
// That plan_station_craft and plan_crate_craft take their quality from it is held by test_outpost_station_craft and test_harbour_crate_trade (the refusal a nullopt
// makes, in plan_crate_craft).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "items/item_rarity.h"
#include "world/crate_quality.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <vector>

using aoc::items::kRarityQualityFloors;
using aoc::items::rarity_tier_of_quality;
using aoc::world::BandedItems;
using aoc::world::crate_quality;
using aoc::world::entry_band;
using aoc::world::EntryBand;

namespace {

// A stack a pack's craft removed, as its timeline's Remove line says: the stack's quality ("qNN") and the amount that came off it (the toast's assoc_qty, the
// last number of "-> [bag:[(slot, n)]]"), which is less than the stack's own "xNN" when the craft took it in part.
struct Removed {
    uint32_t quality;
    uint32_t count;
};

// A captured pack: the stacks removed for the certificate and for each of the recipe's three tag costs (12 ore, 12 plants, 5 animals), the entries' bands they
// make, and the quality of the crate the craft added.
struct Pack {
    const char* name;
    const char* cite;   // in design generator/: the Remove lines, then the crate made
    std::vector<Removed> certificate, ore, plants, animals;
    EntryBand bands[4];
    uint32_t quality;
};

// Every captured stack sat on a band floor (quality 1, 6, 31, 51 or 71), where a quality's rarity band is exact.
EntryBand entry_of(const std::vector<Removed>& stacks) {
    std::vector<BandedItems> taken;
    for (const auto& stack : stacks) taken.push_back({rarity_tier_of_quality(stack.quality), stack.count});
    return entry_band(taken);
}

const Pack kPacks[] = {
    // Granite (20, 12 off), Snowdrop (20, 12 off) and Frostflash (20, 5 off), all q1, and the q1 certificate: every entry Common.
    {"Kal Torhum Market",
     "Inventory__aoc_inventory_CRAFT_item_Commodity_CRATE.txt:9-23, the crate :40",
     {{1, 1}},
     {{1, 12}},
     {{1, 12}},
     {{1, 5}},
     {{0, 1}, {0, 1}, {0, 1}, {0, 1}},
     1},
    // An Uncommon certificate (q6) over q1 Zinc 3, Basalt 5 and Tin 4 (of 10), Eastern Hemlock 2 and Oak 10 (of 20), Largemouth Bass 5: the starter crate's
    // own evidence (test_outpost_station_craft.cpp), a band-1 entry of four, m = 1/4.
    {"Joeva Market",
     "transport_crates__aoc_tank_crates_20260203_170313.txt:6-32, the crate :41",
     {{6, 1}},
     {{1, 3}, {1, 5}, {1, 4}},
     {{1, 2}, {1, 10}},
     {{1, 5}},
     {{1, 1}, {0, 1}, {0, 1}, {0, 1}},
     2},
    // A q51 certificate and ore (Ruby 5, Granite 2, Basalt 5), q6 plants (Daffodil 10, Snowdrop 2 of 18), q31 Bluegill: bands 4, 4, 1, 3, m = 3 exactly.
    {"Miraleth Market",
     "crate_creation__aoc_tank_crates_20260205_204032.txt:6-33, the crate :49",
     {{51, 1}},
     {{51, 5}, {51, 2}, {51, 5}},
     {{6, 10}, {6, 2}},
     {{31, 5}},
     {{4, 1}, {4, 1}, {1, 1}, {3, 1}},
     31},
    // A q71 certificate, q51 Ruby (12 of 17), q51 Flax 10 and Giant Bluebell (2 of 3), q6 Frostflash (5 of 12): bands 5, 4, 4, 1, m = 3.5, 31 + 0.5 x 19 = 40.5.
    {"Kal Torhum Guild, fighter",
     "crate_guild_crate__aoc_fighter_crate_guild_crate_20260208_195522.txt:8-27, the crate :30",
     {{71, 1}},
     {{51, 12}},
     {{51, 10}, {51, 2}},
     {{6, 5}},
     {{5, 1}, {4, 1}, {4, 1}, {1, 1}},
     40},
    // A q71 certificate; ore Coal 8 at q51 and 4 (of 16) at q31; q51 Eastern Hemlock 12; animals King's Coin 3 and Frostflash 1 at q71 and Frostflash 1 (of 10)
    // at q51: bands 5, 11/3, 4, 24/5, m = 262/60, 51 + 22/60 x 19 = 57.97.
    {"Kal Torhum Guild, cleric",
     "create_a_exp_guild_crate__aoc_cleric_create_a_exp_guild_c_20260208_194949.txt:8-35, the crate :38",
     {{71, 1}},
     {{51, 8}, {31, 4}},
     {{51, 12}},
     {{71, 3}, {71, 1}, {51, 1}},
     {{5, 1}, {11, 3}, {4, 1}, {24, 5}},
     57},
    // No capture: the Kal Torhum Market pack's materials under a Legendary certificate. m = 5/4, 6 + 1/4 x 9 = 8.25; develop's rule made 18 of it.
    {"Legendary certificate over Common materials",
     "no capture",
     {{71, 1}},
     {{1, 12}},
     {{1, 12}},
     {{1, 5}},
     {{5, 1}, {0, 1}, {0, 1}, {0, 1}},
     8},
};

// The pack's name on stderr before the assert names its line: the packs share one loop.
void expect(bool ok, const Pack& pack, const std::string& what) {
    if (!ok) std::cerr << "test_crate_quality: " << pack.name << " (" << pack.cite << "): " << what << "\n";
    assert(ok);
}

// n^3, in a uint64_t: the common denominator of three tag costs of n items.
constexpr uint64_t cube(uint64_t n) { return n * n * n; }

}  // namespace

int main() {
    // ---- The captured packs, and the one reading no capture has ------------------------------------------------------------------------------------------
    for (const auto& pack : kPacks) {
        const std::vector<EntryBand> entries{entry_of(pack.certificate), entry_of(pack.ore), entry_of(pack.plants), entry_of(pack.animals)};
        for (size_t i = 0; i < entries.size(); ++i)
            expect(entries[i] == pack.bands[i], pack,
                   "entry " + std::to_string(i) + " is " + std::to_string(entries[i].num) + "/" + std::to_string(entries[i].den));
        const auto quality = crate_quality(entries);
        expect(quality.has_value(), pack, "is refused as too heavy to weigh");
        expect(*quality == pack.quality, pack, "makes quality " + std::to_string(*quality) + ", the crate's was " + std::to_string(pack.quality));
        // The order of the entries is nothing to the rule.
        const std::vector<EntryBand> reversed(entries.rbegin(), entries.rend());
        expect(crate_quality(reversed) == pack.quality, pack, "depends on the order of its entries");
    }

    // ---- The rule's edges ----------------------------------------------------------------------------------------------------------------------------------
    // Nothing taken: no entries, or entries with nothing in them, make quality 1, the first floor.
    assert(entry_band({}) == (EntryBand{0, 0}));
    assert(entry_band({{3, 0}}) == (EntryBand{0, 0}));
    assert(crate_quality({}) == 1);
    assert(crate_quality({EntryBand{}, EntryBand{}}) == 1);
    // An entry with nothing taken counts for nothing: the other's band alone is the mean, and 3 is the Heroic floor.
    assert(crate_quality({EntryBand{}, EntryBand{3, 1}}) == 31);
    // All Common is 0/1, in lowest terms.
    assert(entry_band({{0, 12}}) == (EntryBand{0, 1}));
    // The top: all Legendary is the last floor, 71; Artifact (6) counts as Legendary; a mean above the top band is the top floor still.
    assert(crate_quality({EntryBand{5, 1}, EntryBand{5, 1}, EntryBand{5, 1}, EntryBand{5, 1}}) == 71);
    assert(entry_band({{6, 2}, {5, 1}}) == (EntryBand{5, 1}));
    assert(crate_quality({EntryBand{9, 1}}) == 71);
    // Just under it: 19/4 = 4.75 is 51 + 0.75 x 19 = 65.25.
    assert(crate_quality({EntryBand{5, 1}, EntryBand{5, 1}, EntryBand{5, 1}, EntryBand{4, 1}}) == 65);
    // Counts past 32 bits: 4 000 000 000 of band 5 and as many of band 4 are 9/2.
    assert(entry_band({{5, 4000000000u}, {4, 4000000000u}}) == (EntryBand{9, 2}));
    // Every entry at one band is that band's floor: 1, 6, 16, 31, 51, 71.
    for (uint8_t band = 0; band < 6; ++band) {
        const EntryBand at = entry_band({{band, 3}});
        assert(crate_quality({at, at, at, at}) == kRarityQualityFloors[band]);
    }

    // ---- The integer bands of four entries -----------------------------------------------------------------------------------------------------------------
    // m is sum / 4, so the rule is F[b] + (sum - 4b) x (F[b+1] - 1 - F[b]) / 4 with b = sum / 4 (b = 5 is 71): every combination, the general rule against that.
    for (uint32_t code = 0; code < 6 * 6 * 6 * 6; ++code) {
        std::vector<EntryBand> entries;
        uint32_t sum = 0;
        for (uint32_t rest = code, i = 0; i < 4; ++i, rest /= 6) {
            entries.push_back(EntryBand{rest % 6, 1});
            sum += rest % 6;
        }
        const uint32_t b = sum / 4;
        const uint32_t expected =
            b == 5 ? kRarityQualityFloors[5]
                   : kRarityQualityFloors[b] + (sum - 4 * b) * (kRarityQualityFloors[b + 1] - 1 - kRarityQualityFloors[b]) / 4;
        assert(crate_quality(entries) == expected);
    }

    // ---- The widest denominators the station takes ---------------------------------------------------------------------------------------------------------
    // The certificate is 1 item and the recipe's tag costs 12, 12 and 5, so the entries' denominators are 1, 12, 12 and 5 (crate_quality.cpp holds why a common
    // denominator of 720 and the counts a real bag holds stay far from 64 bits). A Legendary certificate; 1 of the 12 ore, 5 of the 12 plants and
    // 3 of the 5 animals Uncommon, the rest Common: the bands are 5, 1/12, 5/12 and 3/5, m = 6.1 / 4 = 61/40, and 6 + 21/40 x 9 = 10.725 is 10.
    {
        const EntryBand certificate = entry_band({{5, 1}});
        const EntryBand ore = entry_band({{0, 11}, {1, 1}});
        const EntryBand plants = entry_band({{0, 7}, {1, 5}});
        const EntryBand animals = entry_band({{0, 2}, {1, 3}});
        assert(certificate == (EntryBand{5, 1}) && ore == (EntryBand{1, 12}) && plants == (EntryBand{5, 12}) && animals == (EntryBand{3, 5}));
        assert(crate_quality({certificate, ore, plants, animals}) == 10);
    }

    // ---- Past 64 bits: nullopt, never a wrapped quality ----------------------------------------------------------------------------------------------------
    // Every product and sum of the arithmetic is checked (crate_quality.cpp); the first that passes a uint64_t makes the answer nullopt, and the planners refuse the
    // pack then ("The materials could not be weighed."). Only the materials-not-required mode can get there: it takes whatever the bags hold, and a tag cost of n
    // items has n for the denominator of its band. With the certificate and three such tag costs (counted 4, over n^3) the check that fails first is the top band's
    // weight, 5 x counted x over = 20 n^3, for a mean in the first band, and above x width, under counted x over x 19 = 76 n^3, for one near the Epic floor. Each pair
    // is the last n that fits and the next one, where the wrapped arithmetic made a quality of 71 and of 31 of crates that are 2 and 49.
    constexpr uint64_t kMax = std::numeric_limits<uint64_t>::max();
    // n items of one tag cost, all of band `most` but one of band `one`: its band is (most x (n - 1) + one) / n, in lowest terms.
    const auto tag_cost = [](uint8_t most, uint8_t one, uint32_t n) { return entry_band({{most, n - 1}, {one, 1}}); };
    {
        // An Uncommon certificate over Common tag costs with an Uncommon each, 1/n: m = (1 + 3/n) / 4, quality 2 at any n.
        constexpr uint32_t kReach = 973411;
        static_assert(cube(kReach) <= kMax / 20 && cube(kReach + 1) > kMax / 20, "the last n with 20 n^3 <= 2^64 - 1");
        const auto weigh = [&](uint32_t n) {
            const EntryBand cost = tag_cost(0, 1, n);
            return crate_quality({EntryBand{1, 1}, cost, cost, cost});
        };
        assert(weigh(kReach) == 2);
        assert(weigh(kReach + 1) == std::nullopt);
    }
    {
        // An Epic certificate over Epic tag costs with a Heroic each, 4 - 1/n: m = 4 - 3/(4n), just under the Epic floor, in the Heroic band (19 wide): quality 49.
        constexpr uint32_t kReach = 623785;
        static_assert(cube(kReach) <= kMax / 76 && cube(kReach + 1) > kMax / 76, "the last n with 76 n^3 <= 2^64 - 1");
        const auto weigh = [&](uint32_t n) {
            const EntryBand cost = tag_cost(4, 3, n);
            return crate_quality({EntryBand{4, 1}, cost, cost, cost});
        };
        assert(weigh(kReach) == 49);
        assert(weigh(kReach + 1) == std::nullopt);
    }
    {
        // The most a stack's count can name is 2^32 - 1 items: three such tag costs are {1, 2^32 - 1} each, and the denominators' product passes 2^64 at the third.
        const EntryBand cost = tag_cost(0, 1, UINT32_MAX);
        assert(cost == (EntryBand{1, UINT32_MAX}));
        assert(crate_quality({EntryBand{1, 1}, cost, cost, cost}) == std::nullopt);
    }
    // A step past each of the other checks, with fractions written by hand, which no bag makes (entry_band's band is at most the top band, its denominator the sum of
    // the stacks' counts).
    // Denominators 1, 1 and D: over D, whole 3 D and the top band's weight 15 D; 15 divides 2^64 - 1, so D = (2^64 - 1) / 15 is the last that fits, at exactly 2^64 - 1.
    assert(crate_quality({EntryBand{0, 1}, EntryBand{0, 1}, EntryBand{0, kMax / 15}}) == 1);
    assert(crate_quality({EntryBand{0, 1}, EntryBand{0, 1}, EntryBand{0, kMax / 15 + 1}}) == std::nullopt);
    // whole = 3 D alone passes at D = (2^64 - 1) / 3 + 1.
    assert(crate_quality({EntryBand{0, 1}, EntryBand{0, 1}, EntryBand{0, kMax / 3 + 1}}) == std::nullopt);
    // A numerator times the other denominators: (2^63 - 1) x 2 fits, 2^63 x 2 does not. A mean far above the top band is the top floor, 71, where it fits.
    assert(crate_quality({EntryBand{kMax / 2, 1}, EntryBand{0, 2}}) == 71);
    assert(crate_quality({EntryBand{kMax / 2 + 1, 1}, EntryBand{0, 2}}) == std::nullopt);
    // The sum of those: (2^64 - 2) + 1 fits, (2^64 - 1) + 1 does not.
    assert(crate_quality({EntryBand{kMax - 1, 1}, EntryBand{1, 1}}) == 71);
    assert(crate_quality({EntryBand{kMax, 1}, EntryBand{1, 1}}) == std::nullopt);

    std::cout << "test_crate_quality: the five captured packs make 1, 2, 31, 40 and 57, a Legendary certificate over Common materials 8; "
                 "past 2^64 nullopt, never a wrapped quality\n";
    return 0;
}
