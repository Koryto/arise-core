// The rules these edge cases run against are cited in src/tests/test_trade_payout.cpp
// (docs/trading.md). The values asserted below are this code's own output at the
// edges, pinned so that a change shows; they are not captured values, and
// where one disagrees with the cited document the document is right.

// Commodity crate trade payout edge behaviors: same-node boundaries, zero distance, derived clamp limits, turn-in curve edges, copper rounding, and reading divergence.
#include "world/trade_payout.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

#undef NDEBUG
#include <cassert>
#include <iostream>

using namespace aoc::world;

namespace {

bool near(double a, double b, double tolerance = 1e-9) {
    return std::abs(a - b) <= tolerance;
}

}  // namespace

int main() {
    // ---- 1. Same-node branch threshold at exactly 10.0 copper and just under 10.0 copper ----
    // For base < 10.0 copper at the same node, payout multiplier is 1.0; at base == 10.0 copper
    // or above, it is kSameNodeMult (0.1). This rule applies across all three readings.
    for (const auto reading : {PayoutReading::Designer, PayoutReading::ValueFirst, PayoutReading::StatSheet}) {
        // At exactly 10.0 copper: 10.0 < 10.0 is false, so mult is 0.1, paying exactly 1.0 copper.
        const auto detail_exact = crate_payout(10.0, PayoutBranch::Starter, true, 0.0, 1.0, 0, reading);
        assert(detail_exact.same_node == true);
        assert(detail_exact.mult == kSameNodeMult);
        assert(detail_exact.mult == 0.1);
        assert(near(detail_exact.price, 1.0, 1e-9));
        assert(ceil_units(detail_exact.price) == 1u);
        assert(near(crate_payout(10.0, PayoutBranch::Starter, true, 0.0, 1.0, 0, reading).price, 1.0, 1e-9));

        // Just below 10.0 copper: 9.99 < 10.0 is true, so mult is 1.0, paying exactly 9.99 copper.
        const auto detail_sub = crate_payout(9.99, PayoutBranch::Starter, true, 0.0, 1.0, 0, reading);
        assert(detail_sub.same_node == true);
        assert(detail_sub.mult == 1.0);
        assert(detail_sub.unit == 10u);  // the base is rounded up before the multiplier
        assert(near(detail_sub.price, 10.0, 1e-9));
        assert(ceil_units(detail_sub.price) == 10u);
        assert(near(crate_payout(9.99, PayoutBranch::Starter, true, 0.0, 1.0, 0, reading).price, 10.0, 1e-9));
    }

    // Just above 10.0 copper: 10.01 < 10.0 is false, multiplier stays 0.1.
    {
        const auto detail_above = crate_payout(10.01, PayoutBranch::Starter, true, 0.0, 1.0, 0, PayoutReading::Designer);
        assert(detail_above.mult == kSameNodeMult);
        assert(detail_above.unit == 11u);  // 10.01 rounds up to 11 first
        assert(near(detail_above.price, 1.1, 1e-9));
        assert(detail_above.paid == 2u);
    }

    // Zero base value at the same node: 0.0 < 10.0 is true, multiplier 1.0, price 0.0.
    {
        const auto detail_zero = crate_payout(0.0, PayoutBranch::Starter, true, 0.0, 1.0, 0, PayoutReading::Designer);
        assert(detail_zero.mult == 1.0);
        assert(detail_zero.price == 0.0);
        assert(ceil_units(detail_zero.price) == 0u);
    }

    // Same node overrides distance and economic multiplier in final mult, while product is still tracked.
    {
        const auto detail_dist = crate_payout(10.0, PayoutBranch::Starter, true, 5000.0, 2.0, 0, PayoutReading::Designer);
        assert(detail_dist.mult == kSameNodeMult);
        assert(near(detail_dist.price, 1.0, 1e-9));
        assert(detail_dist.product > kStarterClampMax);
    }

    // ---- 2. Distance of zero with same_node false separates all three readings ----
    // When distance is 0 at a different node, product is 0.0; Clamp(1.0, 1.2, 0.0) yields distinct
    // values under Designer (1.0), ValueFirst (1.2), and StatSheet (0.0).
    {
        const auto d_des = crate_payout(100.0, PayoutBranch::Starter, false, 0.0, 1.0, 0, PayoutReading::Designer);
        assert(d_des.distance_mult == 0.0);
        assert(d_des.product == 0.0);
        assert(d_des.mult == kStarterClampMin);
        assert(d_des.mult == 1.0);
        assert(d_des.price == 100.0);
        assert(ceil_units(d_des.price) == 100u);
        assert(crate_payout(100.0, PayoutBranch::Starter, false, 0.0, 1.0, 0, PayoutReading::Designer).price == 100.0);

        const auto d_val = crate_payout(100.0, PayoutBranch::Starter, false, 0.0, 1.0, 0, PayoutReading::ValueFirst);
        assert(d_val.distance_mult == 0.0);
        assert(d_val.product == 0.0);
        assert(d_val.mult == kStarterClampMax);
        assert(d_val.mult == 1.2);
        assert(d_val.price == 120.0);
        assert(ceil_units(d_val.price) == 120u);
        assert(crate_payout(100.0, PayoutBranch::Starter, false, 0.0, 1.0, 0, PayoutReading::ValueFirst).price == 120.0);

        const auto d_stat = crate_payout(100.0, PayoutBranch::Starter, false, 0.0, 1.0, 0, PayoutReading::StatSheet);
        assert(d_stat.distance_mult == 0.0);
        assert(d_stat.product == 0.0);
        assert(d_stat.mult == 0.0);
        assert(d_stat.price == 0.0);
        assert(ceil_units(d_stat.price) == 0u);
        assert(crate_payout(100.0, PayoutBranch::Starter, false, 0.0, 1.0, 0, PayoutReading::StatSheet).price == 0.0);
    }

    // ---- 3. Distances where the clamp reaches lower and upper bounds derived from constants ----
    // DistanceMult = Distance / CaravanMovespeed / 60.0 * CopperPerMinute / MinAmountCopperEarned.
    // The metres needed for 1.0 distance multiplier is derived directly from these equation constants.
    const double metres_per_unit_distance_mult =
        kCaravanMovespeed * 60.0 * kMinAmountCopperEarned / kCopperPerMinute;
    assert(near(distance_mult(metres_per_unit_distance_mult), 1.0, 1e-12));

    const double d_clamp_min = kStarterClampMin * metres_per_unit_distance_mult;
    const double d_clamp_max = kStarterClampMax * metres_per_unit_distance_mult;
    assert(near(distance_mult(d_clamp_min), kStarterClampMin, 1e-12));
    assert(near(distance_mult(d_clamp_max), kStarterClampMax, 1e-12));

    // Turn-ins = 26 gives TurnInMult = 1.0; with econ_mult = 1.0, product equals distance_mult.
    // Exactly at lower bound distance:
    {
        const auto det_min = crate_payout(1000.0, PayoutBranch::Starter, false, d_clamp_min, 1.0, 26, PayoutReading::Designer);
        assert(near(det_min.product, kStarterClampMin, 1e-12));
        // As at the upper bound: the derived distance is within float noise of the bound, on either side of it.
        assert(near(det_min.mult, kStarterClampMin, 1e-12));
        assert(near(det_min.price, 1000.0 * kStarterClampMin, 1e-9));
    }
    // Just below lower bound distance: Designer clamp holds multiplier at kStarterClampMin (1.0).
    {
        const auto det_below = crate_payout(1000.0, PayoutBranch::Starter, false, d_clamp_min - 50.0, 1.0, 26, PayoutReading::Designer);
        assert(det_below.product < kStarterClampMin);
        assert(det_below.mult == kStarterClampMin);
        assert(det_below.price == 1000.0 * kStarterClampMin);
    }
    // Just above lower bound distance: product is in unclamped interior between 1.0 and 1.2.
    {
        const auto det_above_min = crate_payout(1000.0, PayoutBranch::Starter, false, d_clamp_min + 50.0, 1.0, 26, PayoutReading::Designer);
        assert(det_above_min.product > kStarterClampMin);
        assert(det_above_min.product < kStarterClampMax);
        assert(det_above_min.mult == det_above_min.product);
        assert(near(det_above_min.price, 1000.0 * det_above_min.product, 1e-9));
    }
    // Just below upper bound distance: product is still in unclamped interior.
    {
        const auto det_below_max = crate_payout(1000.0, PayoutBranch::Starter, false, d_clamp_max - 50.0, 1.0, 26, PayoutReading::Designer);
        assert(det_below_max.product < kStarterClampMax);
        assert(det_below_max.product > kStarterClampMin);
        assert(det_below_max.mult == det_below_max.product);
        assert(near(det_below_max.price, 1000.0 * det_below_max.product, 1e-9));
    }
    // Exactly at upper bound distance:
    {
        const auto det_max = crate_payout(1000.0, PayoutBranch::Starter, false, d_clamp_max, 1.0, 26, PayoutReading::Designer);
        assert(near(det_max.product, kStarterClampMax, 1e-12));
        // The derived distance lands within float noise of the bound, on either side of it: clamped or not, the multiplier is 1.2 to 1e-12.
        assert(near(det_max.mult, kStarterClampMax, 1e-12));
        assert(near(det_max.price, 1000.0 * kStarterClampMax, 1e-9));
    }
    // Just above upper bound distance: Designer clamp holds multiplier at kStarterClampMax (1.2).
    {
        const auto det_above_max = crate_payout(1000.0, PayoutBranch::Starter, false, d_clamp_max + 50.0, 1.0, 26, PayoutReading::Designer);
        assert(det_above_max.product > kStarterClampMax);
        assert(det_above_max.mult == kStarterClampMax);
        assert(det_above_max.price == 1000.0 * kStarterClampMax);
    }
    // StatSheet at derived distances: unclamped below 1.0, but clamped at 1.2 above.
    {
        const auto det_stat_below = crate_payout(1000.0, PayoutBranch::Starter, false, d_clamp_min - 50.0, 1.0, 26, PayoutReading::StatSheet);
        assert(det_stat_below.mult == det_stat_below.product);
        assert(det_stat_below.mult < kStarterClampMin);

        const auto det_stat_above = crate_payout(1000.0, PayoutBranch::Starter, false, d_clamp_max + 50.0, 1.0, 26, PayoutReading::StatSheet);
        assert(det_stat_above.mult == kStarterClampMax);
    }

    // ---- 4. Turn-in curve multipliers at and just beside each breakpoint and structural brackets ----
    // Values just below each breakpoint (24, 99, 249, 499, 999):
    assert(turn_in_mult(24) == 1.2);
    assert(turn_in_mult(99) == 1.0);
    assert(turn_in_mult(249) == 0.8);
    assert(turn_in_mult(499) == 0.5);
    assert(turn_in_mult(999) == 0.3);

    // Monotonic drop across each breakpoint edge:
    assert(turn_in_mult(24) == turn_in_mult(25) && turn_in_mult(25) > turn_in_mult(26));
    assert(turn_in_mult(99) == turn_in_mult(100) && turn_in_mult(100) > turn_in_mult(101));
    assert(turn_in_mult(249) == turn_in_mult(250) && turn_in_mult(250) > turn_in_mult(251));
    assert(turn_in_mult(499) == turn_in_mult(500) && turn_in_mult(500) > turn_in_mult(501));
    assert(turn_in_mult(999) == turn_in_mult(1000) && turn_in_mult(1000) > turn_in_mult(1001));

    // Beyond the final threshold and maximum possible uint64_t count:
    assert(turn_in_mult(1002) == 0.1);
    assert(turn_in_mult(std::numeric_limits<uint64_t>::max()) == 0.1);

    // Structural inspection of retail brackets definition:
    const auto& retail = retail_turn_in_brackets();
    assert(retail.size() == 6u);
    assert((retail[0].up_to == 25u && retail[0].mult == 1.2));
    assert((retail[1].up_to == 100u && retail[1].mult == 1.0));
    assert((retail[2].up_to == 250u && retail[2].mult == 0.8));
    assert((retail[3].up_to == 500u && retail[3].mult == 0.5));
    assert((retail[4].up_to == 1000u && retail[4].mult == 0.3));
    assert((!retail[5].up_to.has_value() && retail[5].mult == 0.1));
    assert(&retail_turn_in_brackets() == &retail);

    // Custom brackets: zero threshold, single unbounded bracket, single bounded bracket, and empty brackets.
    {
        const std::vector<TurnInBracket> zero_thresh{{0u, 2.5}, {10u, 1.0}};
        assert(turn_in_mult(0, zero_thresh) == 2.5);
        assert(turn_in_mult(1, zero_thresh) == 1.0);

        const std::vector<TurnInBracket> single_unbounded{{std::nullopt, 0.75}};
        assert(turn_in_mult(0, single_unbounded) == 0.75);
        assert(turn_in_mult(5000, single_unbounded) == 0.75);

        const std::vector<TurnInBracket> single_bounded{{50u, 1.5}};
        assert(turn_in_mult(50, single_bounded) == 1.5);
        assert(turn_in_mult(51, single_bounded) == 1.5);

        assert(turn_in_mult(0, std::vector<TurnInBracket>{}) == 1.0);
        assert(turn_in_mult(50, std::vector<TurnInBracket>{}) == 1.0);
    }

    // ---- 5. Rounding up at zero, negative inputs, fractions and integers (ceil_units) ----
    // Non-positive prices are 0:
    assert(ceil_units(0.0) == 0u);
    assert(ceil_units(-0.0) == 0u);
    assert(ceil_units(-0.0001) == 0u);
    assert(ceil_units(-0.5) == 0u);
    assert(ceil_units(-100.0) == 0u);

    // Any positive fraction pays the next whole unit (the client's ROUNDPD toward +inf):
    assert(ceil_units(0.0001) == 1u);
    assert(ceil_units(0.499999999999999) == 1u);
    assert(ceil_units(0.5) == 1u);
    assert(ceil_units(1.5) == 2u);
    assert(ceil_units(9.5) == 10u);
    assert(ceil_units(1.000001) == 2u);
    assert(ceil_units(99999.49) == 100000u);

    // Exact integers stay, and so do integers a ulp or two off after double arithmetic (the guard):
    assert(ceil_units(1.0) == 1u);
    assert(ceil_units(10.0) == 10u);
    assert(ceil_units(2036.0) == 2036u);
    assert(ceil_units(std::nextafter(2036.0, 3000.0)) == 2036u);
    assert(ceil_units(std::nextafter(std::nextafter(3.0, 4.0), 4.0)) == 3u);
    assert(ceil_units(1196336.0 + 1e-4) == 1196337u);  // a real fraction, far above the guard

    // ---- 6. Each reading's payout and clamp multiplier for one fixed input ----
    // Fixed input parameters: base = 2000.0, distance yields distance_mult = 0.75, econ_mult = 1.0,
    // turn_ins = 26 (turn_in_mult = 1.0). Product is exactly 0.75.
    const double fixed_base = 2000.0;
    const double fixed_dist = 0.75 * metres_per_unit_distance_mult;

    // Designer reading clamps 0.75 into [1.0, 1.2] -> mult 1.0, price 2000.0:
    {
        const auto p_des = crate_payout(fixed_base, PayoutBranch::Starter, false, fixed_dist, 1.0, 26, PayoutReading::Designer);
        assert(near(p_des.product, 0.75, 1e-12));
        assert(p_des.mult == 1.0);
        assert(near(p_des.price, 2000.0, 1e-9));
        assert(ceil_units(p_des.price) == 2000u);
        assert(near(crate_payout(fixed_base, PayoutBranch::Starter, false, fixed_dist, 1.0, 26, PayoutReading::Designer).price, 2000.0, 1e-9));
    }

    // ValueFirst reading evaluates Clamp(1.0, 1.2, 0.75) where 1.0 < 1.2 is true -> mult 1.2, price 2400.0:
    {
        const auto p_val = crate_payout(fixed_base, PayoutBranch::Starter, false, fixed_dist, 1.0, 26, PayoutReading::ValueFirst);
        assert(near(p_val.product, 0.75, 1e-12));
        assert(p_val.mult == 1.2);
        assert(near(p_val.price, 2400.0, 1e-9));
        assert(ceil_units(p_val.price) == 2400u);
        assert(near(crate_payout(fixed_base, PayoutBranch::Starter, false, fixed_dist, 1.0, 26, PayoutReading::ValueFirst).price, 2400.0, 1e-9));
    }

    // StatSheet reading evaluates min(max(1.0, 1.2), 0.75) = min(1.2, 0.75) = 0.75 -> mult 0.75, price 1500.0:
    {
        const auto p_stat = crate_payout(fixed_base, PayoutBranch::Starter, false, fixed_dist, 1.0, 26, PayoutReading::StatSheet);
        assert(near(p_stat.product, 0.75, 1e-12));
        assert(near(p_stat.mult, 0.75, 1e-12));
        assert(near(p_stat.price, 1500.0, 1e-9));
        assert(ceil_units(p_stat.price) == 1500u);
        assert(near(crate_payout(fixed_base, PayoutBranch::Starter, false, fixed_dist, 1.0, 26, PayoutReading::StatSheet).price, 1500.0, 1e-9));
    }

    // Direct starter_clamp tests across all readings on fixed inputs:
    assert(starter_clamp(0.75, PayoutReading::Designer) == 1.0);
    assert(starter_clamp(0.75, PayoutReading::ValueFirst) == 1.2);
    assert(starter_clamp(0.75, PayoutReading::StatSheet) == 0.75);

    assert(starter_clamp(1.10, PayoutReading::Designer) == 1.10);
    assert(starter_clamp(1.10, PayoutReading::ValueFirst) == 1.20);
    assert(starter_clamp(1.10, PayoutReading::StatSheet) == 1.10);

    assert(starter_clamp(1.50, PayoutReading::Designer) == 1.20);
    assert(starter_clamp(1.50, PayoutReading::ValueFirst) == 1.20);
    assert(starter_clamp(1.50, PayoutReading::StatSheet) == 1.20);

    assert(starter_clamp(-0.5, PayoutReading::Designer) == 1.0);
    assert(starter_clamp(-0.5, PayoutReading::ValueFirst) == 1.2);
    assert(starter_clamp(-0.5, PayoutReading::StatSheet) == -0.5);

    assert(starter_clamp(0.42, static_cast<PayoutReading>(99)) == 0.42);

    // ---- 7. PayoutReading string conversions, invalid fallback, and exact name lookup rejections ----
    assert(payout_reading_name(PayoutReading::Designer) == "designer");
    assert(payout_reading_name(PayoutReading::ValueFirst) == "value_first");
    assert(payout_reading_name(PayoutReading::StatSheet) == "stat_sheet");
    assert(payout_reading_name(static_cast<PayoutReading>(99)) == "designer");

    assert(payout_reading_named("designer") == PayoutReading::Designer);
    assert(payout_reading_named("value_first") == PayoutReading::ValueFirst);
    assert(payout_reading_named("stat_sheet") == PayoutReading::StatSheet);

    assert(!payout_reading_named("Designer").has_value());
    assert(!payout_reading_named("DESIGNER").has_value());
    assert(!payout_reading_named("Value_First").has_value());
    assert(!payout_reading_named("VALUE_FIRST").has_value());
    assert(!payout_reading_named("Stat_Sheet").has_value());
    assert(!payout_reading_named("stat-sheet").has_value());
    assert(!payout_reading_named(" designer").has_value());
    assert(!payout_reading_named("designer ").has_value());
    assert(!payout_reading_named("stat_sheets").has_value());
    assert(!payout_reading_named("stat").has_value());
    assert(!payout_reading_named("sheet").has_value());
    assert(!payout_reading_named("random").has_value());

    // ---- 8. DistanceMult linearity, TurnInBracket/TradePayout defaults, and detail consistency ----
    // DistanceMult strict linearity:
    assert(distance_mult(0.0) == 0.0);
    const double d_step = 850.0;
    assert(near(distance_mult(2.0 * d_step), 2.0 * distance_mult(d_step), 1e-12));
    assert(near(distance_mult(3.0 * d_step), 3.0 * distance_mult(d_step), 1e-12));
    assert(near(distance_mult(-d_step), -distance_mult(d_step), 1e-12));
    assert(distance_mult(-d_step) < 0.0);
    assert(near(distance_mult(kCaravanMovespeed * 60.0), kCopperPerMinute / kMinAmountCopperEarned, 1e-12));

    // TurnInBracket default member initializers:
    const TurnInBracket def_bracket;
    assert(!def_bracket.up_to.has_value());
    assert(def_bracket.mult == 1.0);

    // TradePayout default member initializers:
    const TradePayout def_payout;
    assert(def_payout.base == 0.0);
    assert(def_payout.same_node == false);
    assert(def_payout.distance_m == 0.0);
    assert(def_payout.distance_mult == 0.0);
    assert(def_payout.econ_mult == 1.0);
    assert(def_payout.turn_ins == 0u);
    assert(def_payout.turn_in_mult == 1.0);
    assert(def_payout.product == 0.0);
    assert(def_payout.mult == 0.0);
    assert(def_payout.price == 0.0);

    // Consistency between a price and what is paid for it: paid is the price rounded up, unit the base rounded up.
    {
        const auto p1 = crate_payout(1500.0, PayoutBranch::Starter, false, 2500.0, 1.05, 50, PayoutReading::Designer);
        const auto p2 = crate_payout(500.0, PayoutBranch::Starter, true, 0.0, 1.0, 0, PayoutReading::StatSheet);
        const auto p3 = crate_payout(5.0, PayoutBranch::Starter, true, 1000.0, 1.2, 10, PayoutReading::ValueFirst);
        for (const auto& p : {p1, p2, p3}) assert(p.paid == ceil_units(p.price) && p.unit == ceil_units(p.base));
    }

    // Economic region multiplier scaling into product:
    const auto det_econ1 = crate_payout(1000.0, PayoutBranch::Starter, false, 1500.0, 1.0, 0, PayoutReading::Designer);
    const auto det_econ2 = crate_payout(1000.0, PayoutBranch::Starter, false, 1500.0, 2.0, 0, PayoutReading::Designer);
    assert(near(det_econ2.product, 2.0 * det_econ1.product, 1e-12));

    std::cout << "test_trade_payout_edges: same-node boundaries, zero distance, derived clamp limits, "
                 "turn-in curve edges, copper rounding, and reading divergence passed\n";
    return 0;
}
