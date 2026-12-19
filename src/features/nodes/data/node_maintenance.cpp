#include "features/nodes/data/node_maintenance.h"

#include <algorithm>
#include <cmath>

namespace aoc::world {

namespace {

int64_t floor_div(int64_t a, int64_t b) {
    int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
    return q;
}

}  // namespace

std::optional<int64_t> MaintenanceSchedule::latest(int64_t now) const {
    if (now < anchor || period <= 0) return std::nullopt;
    return anchor + floor_div(now - anchor, period) * period;
}

int64_t MaintenanceSchedule::next_after(int64_t now) const {
    if (now < anchor || period <= 0) return anchor;
    return anchor + (floor_div(now - anchor, period) + 1) * period;
}

std::vector<MaintenanceLine> maintenance_bill(const NodeLayoutCatalog& layouts, const std::vector<SettlementPlot>& plots, double factor,
                                              double reduction) {
    std::vector<MaintenanceLine> out;
    if (!std::isfinite(factor) || factor <= 0.0) return out;
    const double scale = factor * (1.0 - std::clamp(std::isfinite(reduction) ? reduction : 0.0, 0.0, 1.0));
    for (const auto& plot : plots) {
        if (plot.state != kSettlementBuildingOperational || !plot.building) continue;
        MaintenanceLine line;
        line.plot = plot.plot;
        line.building = plot.building;
        double copper = 0;
        std::map<int64_t, double> items;
        const auto add = [&](const std::optional<int64_t>& cost_id) {
            const auto* cost = cost_id ? layouts.resource_cost(*cost_id) : nullptr;
            if (!cost) return;
            copper += cost->copper;
            for (const auto& [item, quantity] : cost->items) items[item] += quantity;
        };
        if (const auto* building = layouts.building(static_cast<int64_t>(plot.building))) add(building->maintenance_cost);
        for (const auto expansion : plot.expansions)
            if (const auto* record = layouts.expansion(static_cast<int64_t>(expansion))) add(record->added_maintenance);
        // Nearest whole unit, copper and items alike: OUR CHOICE (retail's rounding is UNKNOWN), docs/settlement-building-boons.md "Maintenance".
        line.copper = std::llround(copper * scale);
        for (const auto& [item, quantity] : items)
            if (const auto scaled = std::llround(quantity * scale); scaled > 0)
                line.items[item] = static_cast<int32_t>(std::min<long long>(scaled, INT32_MAX));
        if (line.copper > 0 || !line.items.empty()) out.push_back(std::move(line));
    }
    return out;
}

}  // namespace aoc::world
