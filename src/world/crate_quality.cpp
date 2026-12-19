#include "world/crate_quality.h"

#include "items/item_rarity.h"

#include <algorithm>
#include <limits>
#include <numeric>
#include <optional>

namespace aoc::world {
namespace {

// Legendary, the last floor: it has no band above it, so a mean at it is the floor itself (71).
constexpr uint64_t kTopBand = items::kRarityQualityFloors.size() - 1;

// a x b into `product`: true, with `product` left alone, when it passes a uint64_t. A wrapped product looks like any other number, so the division is what tells.
bool product_overflows(uint64_t a, uint64_t b, uint64_t& product) {
    if (b != 0 && a > std::numeric_limits<uint64_t>::max() / b) return true;
    product = a * b;
    return false;
}

// a + b into `sum`: true, with `sum` left alone, when it passes a uint64_t.
bool sum_overflows(uint64_t a, uint64_t b, uint64_t& sum) {
    if (a > std::numeric_limits<uint64_t>::max() - b) return true;
    sum = a + b;
    return false;
}

}  // namespace

EntryBand entry_band(const std::vector<BandedItems>& taken) {
    uint64_t sum = 0, count = 0;
    for (const auto& stack : taken) {
        sum += std::min<uint64_t>(stack.band, kTopBand) * stack.count;
        count += stack.count;
    }
    if (count == 0) return EntryBand{};
    // All Common: the sum is 0 and the divisor the count, which makes 0/1.
    const uint64_t divisor = std::gcd(sum, count);
    return EntryBand{sum / divisor, count / divisor};
}

std::optional<uint32_t> crate_quality(const std::vector<EntryBand>& entries) {
    // The entries' bands over one common denominator, `over`: the product of their denominators.
    //
    // It is a uint64_t, and every product and sum on the way is checked (product_overflows, sum_overflows): the first that passes one makes the answer
    // nullopt, and the planners refuse the pack, where a wrapped number would make a wrong quality. The largest value below is `above x width`, under
    // whole x 19 = counted x over x 19: 19 is the widest band (F[5] - 1 - F[4]) and `over` the product of the entries' denominators, each at most the
    // entry's item count (entry_band reduces). The station's entries are the certificate, 1 item, and the recipe's tag costs of 12 ore, 12 plants and
    // 5 animals, so over is at most 1 x 12 x 12 x 5 = 720 and the largest value 4 x 720 x 19 = 54,720: a strict pack is nowhere near the check. With
    // the materials not required (config/trade.json station_requires_materials false) a 943 may name other counts, but only what the player holds is
    // taken, in stacks of 20 at most (design/item-definitions.json max_stack_size, 20 for every item the tag costs take), and counted x over x 19 < 2^64
    // holds up to 623,785 items in each of three tag costs (a mean in the first band goes on to 973,411, where 5 x whole passes 2^64; test_crate_quality.cpp
    // holds both edges): a backpack and its resource bags hold a few thousand.
    uint64_t over = 1, counted = 0;
    for (const auto& entry : entries) {
        if (entry.den == 0) continue;
        if (product_overflows(over, entry.den, over)) return std::nullopt;
        ++counted;
    }
    if (counted == 0) return items::kRarityQualityFloors.front();

    // The sum of the entries' bands, in units of 1/over.
    uint64_t total = 0;
    for (const auto& entry : entries) {
        if (entry.den == 0) continue;
        uint64_t part = 0;
        if (product_overflows(entry.num, over / entry.den, part) || sum_overflows(total, part, total)) return std::nullopt;
    }

    // m = total / whole, with whole = over x counted; `top` is the weight of the top band, where m reaches the top floor.
    uint64_t whole = 0, top = 0;
    if (product_overflows(over, counted, whole) || product_overflows(kTopBand, whole, top)) return std::nullopt;
    if (total >= top) return items::kRarityQualityFloors[kTopBand];
    const uint64_t b = total / whole;           // floor(m), below the top band here
    const uint64_t above = total - b * whole;   // (m - b) x whole; b x whole is at most total, so it does not wrap
    const uint64_t width = items::kRarityQualityFloors[b + 1] - 1 - items::kRarityQualityFloors[b];   // 4, 9, 14, 19, 19
    uint64_t scaled = 0;
    if (product_overflows(above, width, scaled)) return std::nullopt;
    // F[b] is a whole number, so the floor of the sum is F[b] plus the floor of its fraction.
    return static_cast<uint32_t>(items::kRarityQualityFloors[b] + scaled / whole);
}

}  // namespace aoc::world
