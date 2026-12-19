#pragma once
// What a commodity crate pays at a vendor (docs/trading.md section
// 5): its base value, rounded up, times the design's own sell multiplier,
// `Commodity_Sell_PriceMult` 0x5429e87a509f0006 (design/stat-equations.json),
// the branch for the crate's category (crate_payout below):
//
//   same node:  0.1, or 1.0 for a base under 10
//   otherwise:  DistanceMult = Distance / 100 / CaravanMovespeed (2.0) / 60
//                              * CopperPerMinute (44.80716915)
//                              / MinAmountCopperEarned (805.1997224)
//               DistanceMult * EconomicRegionMult * TurnInMult, for
//               `Item.Crate.Commodity.Starter` Clamp(1.0, 1.2, that)
//
// with TurnInMult the curve `Crate_TurnIn_Mult` 0x5429e88a50060002 over the
// crates of this kind the destination node took in over the previous days
// (`GetTurnInOverPreviousDays`). The distance is between the crate's origin
// node and the trader's (`GetSourceNode`, `GetTargetNode`), in cm in the
// equation and in metres here. Crates are exempt from the universal sell
// modifier (they carry `item.resource.cert.nodecert`), so nothing else
// multiplies in.
//
// The repo's expression evaluator cannot run the equation (it has none of
// its Get* functions), so it is written out here. The order of the Clamp's
// arguments was read three ways
// (design generator):
//
//   Designer    x clamped into [1.0, 1.2], what the equation's comments
//               mean: 2044 copper for a fresh Common crate on the route,
//               2036 once 26 have been turned in, forever
//   ValueFirst  UE's FMath::Clamp(X, Min, Max) with the value first, as 14
//               of the 16 exported Clamp calls read: Clamp(1.0 as X, 1.2 as
//               Min, x as Max) is always 1.2, a flat 2443
//   StatSheet   this server's own Clamp (stats/stat_sheet.h), value first
//               into min(max(1.0, 1.2), x) = min(1.2, x): 2044, 1703, 1363,
//               852, 511, 170 as turn-ins climb
//
// The client prices the crate itself from the same data, and its sell window
// shows the answer. Its expression VM's float Clamp, protocol-ref in CL439850,
// is `minsd xmm1,xmm3; maxsd xmm1,xmm2` with the arguments in source order
// from xmm1 (SelectFloat protocol-ref tests dl, returns xmm2 or xmm3):
// max(min(a, c), b), so Clamp(1.0, 1.2, x) is 1.2 whatever x is. That is
// ValueFirst, the default and config/trade.json's `payout_reading`; Designer
// paid 2044 where the window showed 2444 (issue #101; docs/trading.md "Which
// Clamp the client runs").
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

namespace aoc::world {

enum class PayoutReading { Designer, ValueFirst, StatSheet };

inline std::string_view payout_reading_name(PayoutReading reading) {
    switch (reading) {
    case PayoutReading::Designer: return "designer";
    case PayoutReading::ValueFirst: return "value_first";
    case PayoutReading::StatSheet: return "stat_sheet";
    }
    return "designer";
}
inline std::optional<PayoutReading> payout_reading_named(std::string_view name) {
    for (const auto reading : {PayoutReading::Designer, PayoutReading::ValueFirst, PayoutReading::StatSheet})
        if (payout_reading_name(reading) == name) return reading;
    return std::nullopt;
}

/// One step of `Crate_TurnIn_Mult`: up to `up_to` turn-ins (none: no end),
/// the multiplier.
struct TurnInBracket {
    std::optional<uint64_t> up_to;
    double mult = 1.0;
};
/// `Crate_TurnIn_Mult` 0x5429e88a50060002 as CacheDB has it: 1.2 up to 25
/// turn-ins, 1.0 to 100, 0.8 to 250, 0.5 to 500, 0.3 to 1000, 0.1 above.
inline const std::vector<TurnInBracket>& retail_turn_in_brackets() {
    static const std::vector<TurnInBracket> brackets{{25, 1.2}, {100, 1.0}, {250, 0.8},
                                                     {500, 0.5}, {1000, 0.3}, {std::nullopt, 0.1}};
    return brackets;
}
inline double turn_in_mult(uint64_t turn_ins,
                           const std::vector<TurnInBracket>& brackets = retail_turn_in_brackets()) {
    for (const auto& bracket : brackets)
        if (!bracket.up_to || turn_ins <= *bracket.up_to) return bracket.mult;
    return brackets.empty() ? 1.0 : brackets.back().mult;
}

// The equation's constants, as it names them.
inline constexpr double kCaravanMovespeed = 2.0;          // m/s, "Minimum movement speed on Caravans"
inline constexpr double kCopperPerMinute = 44.80716915;   // "Copper earned per minute at level 10"
inline constexpr double kMinAmountCopperEarned = 805.1997224;
inline constexpr double kSameNodeMult = 0.1;
inline constexpr double kStarterClampMin = 1.0, kStarterClampMax = 1.2;

/// `GetDistanceBetween(GetSourceNode(), GetTargetNode())` in metres: 3D between two node records' `location`
/// (cm; design/city-nodes.json). 3389.4 m from Kal Torhum to Dhurgrum.
inline double node_distance_m(const std::array<double, 3>& from, const std::array<double, 3>& to) {
    double squared = 0;
    for (size_t i = 0; i < 3; ++i) squared += (from[i] - to[i]) * (from[i] - to[i]);
    return std::sqrt(squared) / 100.0;
}

/// DistanceMult for `distance_m` metres between the two nodes: the minutes a
/// caravan takes at 2 m/s, in copper earned per minute, over the least a
/// trip should earn. 1803.9 m, Aven's End to Briarmoor, is 0.8365.
inline double distance_mult(double distance_m) {
    return distance_m / kCaravanMovespeed / 60.0 * kCopperPerMinute / kMinAmountCopperEarned;
}

/// `Clamp(1.0, 1.2, x)` under `reading`.
inline double starter_clamp(double x, PayoutReading reading) {
    switch (reading) {
    case PayoutReading::Designer:
        return x < kStarterClampMin ? kStarterClampMin : x > kStarterClampMax ? kStarterClampMax : x;
    case PayoutReading::ValueFirst: {
        // FMath::Clamp(X, Min, Max): X < Min ? Min : X < Max ? X : Max.
        const double value = kStarterClampMin, low = kStarterClampMax, high = x;
        return value < low ? low : value < high ? value : high;
    }
    case PayoutReading::StatSheet:
        return (std::min)((std::max)(kStarterClampMin, kStarterClampMax), x);  // parenthesized: <windows.h>'s macros
    }
    return x;
}

/// Which of `Commodity_Sell_PriceMult`'s branches a crate takes, by its item type tags: one the equation does not list
/// (Item.Crate.Commodity.Smugglers) pays FinalMult 1.0 anywhere; the starter tag is the one with the Clamp; the other
/// listed tags (Market, Node, Citizen, Guild, Harbor) pay the product unclamped.
enum class PayoutBranch { Unlisted, Starter, Unclamped };

/// The most one crate can pay: 1e9, a hundred times the dearest price the data produces (a Legendary guild crate
/// across the map is about 7e6) and far inside int64 and double's exact integers, where the noise guard below is still
/// a thousandth of a unit.
inline constexpr double kMaxPayout = 1e9;

/// `ceil` for a money amount that went through double arithmetic: an exact integer must not round up because the
/// last bit of a product is off (2036 x 1.0000000000000002). A few multiplications leave under 1e-15 relative;
/// 1e-12 relative is far above that and far below any fraction the data can produce above an integer.
/// 0 for NaN, a negative amount and anything past kMaxPayout, so the cast below never sees an out-of-range value; a
/// caller that must tell those from a free crate checks `payout_in_range`.
inline uint64_t ceil_units(double amount) {
    if (!(amount > 0) || amount > kMaxPayout) return 0;
    return static_cast<uint64_t>(std::ceil(amount - amount * 1e-12));
}

/// Whether `price` is a finite amount a sale may pay (not NaN, infinite, negative or past kMaxPayout): the quote
/// refuses otherwise, it does not pay 0.
inline bool payout_in_range(double price) { return price >= 0 && price <= kMaxPayout; }

/// What one unit of a crate is valued at before the sale's multiplier: the base value rounded UP to a whole unit.
/// The client's evaluator (GetCommodityPriceData protocol-ref -> protocol-ref, ROUNDPD toward +inf at protocol-ref, found
/// in the client protocol analysis 2026-10-15) rounds the cost expression before any price modifier applies; it is the
/// reason the guild sale of 1196337 is not ceil(111946.94 x 10.68663) = 1196336. The chain and the nine captured
/// sales that fit it: docs/trading.md, "Commodity crate sale price: the rounding chain". THE one place to change if
/// that reading is ever wrong.
inline uint64_t crate_unit_value(double base) { return ceil_units(base); }

/// Every factor of one price, for the log line and `!trade`.
struct TradePayout {
    double base = 0;      // the category's value at the crate's rarity, as the data has it (not rounded)
    uint64_t unit = 0;    // crate_unit_value(base)
    bool same_node = false;
    double distance_m = 0;
    double distance_mult = 0;
    double econ_mult = 1.0;
    uint64_t turn_ins = 0;
    double turn_in_mult = 1.0;
    double product = 0;   // DistanceMult * EconomicRegionMult * TurnInMult, before the clamp
    double mult = 0;      // FinalMult
    double price = 0;     // unit * FinalMult, in the vendor's tier, unrounded
    uint64_t paid = 0;    // ceil(price): what the sale pays for one crate
};

/// What one crate pays in its category's currency tier: `paid = ceil(ceil(base) x FinalMult)` (the client's chain, see
/// crate_unit_value), FinalMult being `Commodity_Sell_PriceMult`'s branch for `branch`:
///   Unlisted:  1.0
///   same node: 1.0 for a base under 10 (the raw base), else 0.1
///   otherwise: DistanceMult x EconomicRegionMult x TurnInMult, clamped for Starter under `reading`, else not
/// `distance_m` is the 3D distance between the two node records, `turn_ins` the destination's count of this crate.
inline TradePayout crate_payout(double base, PayoutBranch branch, bool same_node, double distance_m, double econ_mult,
                                uint64_t turn_ins, PayoutReading reading = PayoutReading::Designer,
                                const std::vector<TurnInBracket>& brackets = retail_turn_in_brackets()) {
    TradePayout out;
    out.base = base;
    out.unit = crate_unit_value(base);
    out.same_node = same_node;
    out.distance_m = distance_m;
    out.econ_mult = econ_mult;
    out.turn_ins = turn_ins;
    out.turn_in_mult = turn_in_mult(turn_ins, brackets);
    out.distance_mult = distance_mult(distance_m);
    out.product = out.distance_mult * econ_mult * out.turn_in_mult;
    if (branch == PayoutBranch::Unlisted)
        out.mult = 1.0;
    else if (same_node)
        out.mult = base < 10.0 ? 1.0 : kSameNodeMult;
    else
        out.mult = branch == PayoutBranch::Starter ? starter_clamp(out.product, reading) : out.product;
    // A base no sale can pay (NaN, negative, past kMaxPayout) is no price: NaN, which payout_in_range refuses.
    out.price = payout_in_range(base) ? static_cast<double>(out.unit) * out.mult : std::numeric_limits<double>::quiet_NaN();
    out.paid = ceil_units(out.price);
    return out;
}

/// What a vendor pays for one item by the generic vendor sell chain: `paid = ceil(ceil(base) x mult)`, `mult` the VendorDef's Sell price modifier (client
/// evaluator protocol-ref, ROUNDPD at protocol-ref and protocol-ref, the same two roundings as crate_payout; docs/trading.md "Commodity crate sale price: the
/// rounding chain"). No distance, region or turn-in term: the Construction Crate Vendor's 100 x 0.1 = 10 Money for every crate.
inline TradePayout vendor_sell_payout(double base, double mult) {
    TradePayout out;
    out.base = base;
    out.unit = crate_unit_value(base);
    out.mult = mult;
    out.price = payout_in_range(base) && mult > 0 ? static_cast<double>(out.unit) * mult : std::numeric_limits<double>::quiet_NaN();
    out.paid = ceil_units(out.price);
    return out;
}

}  // namespace aoc::world
