#pragma once
// The crates each node has taken in (docs/trading.md 4.7, section 6):
// retail's FNodeData.PlayerCommodityTrackingData -- per node, a map of day
// to {crate item -> count} (FPlayerCommoditySellCountsByDay,
// client type layout) -- which the sale's price reads as
// GetTurnInOverPreviousDays through Crate_TurnIn_Mult, and which the sell
// window sends the client as its CommoditySellCounts.
//
// Retail keys the days by day of the week and forgets a day as it comes
// round again (CachedDayOfWeek, ServerAddCommodityTurnInOverride's
// DayOfWeek); here a day is the UTC day number, days since 1970-01-01, and
// a count is the sum over the last `days` of them, today's included -- the
// same seven buckets by default (config/trade.json turn_in_days), kept in
// migration 42's commodity_turn_ins. The counts are every player's alike:
// the node's, not the seller's.
//
// Pure: GameServer fills it from the store at the first sale and writes
// each turn-in through.
#include <chrono>
#include <cstdint>
#include <map>
#include <tuple>

namespace aoc::world {

class CommodityTurnIns {
public:
    /// The UTC day number of `when`.
    static int32_t day_of(std::chrono::system_clock::time_point when) {
        return static_cast<int32_t>(
            std::chrono::floor<std::chrono::days>(when).time_since_epoch().count());
    }

    /// A count as the store holds it.
    void set(uint64_t node, int32_t day, uint64_t item, uint64_t count) {
        if (count) counts_[{node, day, item}] = count;
        else counts_.erase({node, day, item});
    }
    /// One crate of `item` taken in at `node` on `day`: the day's count now.
    uint64_t add(uint64_t node, int32_t day, uint64_t item) { return ++counts_[{node, day, item}]; }

    /// What `node` has taken in of `item` over the `days` days up to `today`,
    /// today's included.
    uint64_t over_days(uint64_t node, uint64_t item, int32_t today, uint32_t days) const {
        uint64_t total = 0;
        for (const auto& [key, count] : counts_) {
            const auto& [at, day, what] = key;
            if (at == node && what == item && in_window(day, today, days)) total += count;
        }
        return total;
    }
    /// Every crate item `node` has taken in over the window, with its count.
    std::map<uint64_t, uint64_t> at_node(uint64_t node, int32_t today, uint32_t days) const {
        std::map<uint64_t, uint64_t> out;
        for (const auto& [key, count] : counts_) {
            const auto& [at, day, what] = key;
            if (at == node && in_window(day, today, days)) out[what] += count;
        }
        return out;
    }
    /// Forgets the days before the window; how many counts went.
    size_t forget_before(int32_t today, uint32_t days) {
        size_t gone = 0;
        for (auto it = counts_.begin(); it != counts_.end();)
            if (std::get<1>(it->first) <= today - static_cast<int32_t>(days)) { it = counts_.erase(it); ++gone; }
            else ++it;
        return gone;
    }
    size_t size() const { return counts_.size(); }

private:
    static bool in_window(int32_t day, int32_t today, uint32_t days) {
        return day <= today && day > today - static_cast<int32_t>(days);
    }
    std::map<std::tuple<uint64_t, int32_t, uint64_t>, uint64_t> counts_;
};

}  // namespace aoc::world
