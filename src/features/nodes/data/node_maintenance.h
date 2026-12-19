#pragma once
// Node building maintenance (docs/settlement-building-boons.md "Maintenance"): the upkeep a node pays for its standing service buildings.
// Every Operational building with a maintenance cost (FBuildingRecordBase::MaintenanceCostId, client type layout) and
// every finished expansion of it (FExpansionRecordBase::AddedMaintenanceId, :31817) is billed at each due instant: the cost row's copper
// from the node's treasury and its items from the node's stockpile, all or nothing per building, in plot order (OUR CHOICE: retail's
// rule for a short treasury is UNKNOWN). Relics lower the bill (FNodeModificationRecord::ServiceBuildingMaintenanceCostReduction, :39337).
// The due instants fall every `frequency_weeks` weeks from one anchor (ServiceBuildingMaintenanceFrequencyInWeeks, classes.hpp:48604; the
// anchor is retail's TimeUntilNextMaintenance, protocol notes:886). Nothing here reads a store or a clock.
#include "features/nodes/data/node_layout_catalog.h"
#include "features/nodes/data/settlement_boons.h"

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace aoc::world {

/// A week in seconds: ServiceBuildingMaintenanceFrequencyInWeeks counts these.
inline constexpr int64_t kMaintenanceWeekSeconds = 7 * 24 * 3600;

/// The due instants: `anchor` and every `period` seconds after it. Nothing is due before the anchor.
struct MaintenanceSchedule {
    int64_t anchor = 0;
    int64_t period = kMaintenanceWeekSeconds;

    /// The latest due instant at or before `now`; nullopt before the anchor.
    std::optional<int64_t> latest(int64_t now) const;
    /// The first due instant after `now`: the anchor itself before it.
    int64_t next_after(int64_t now) const;
};

/// One building's bill for one due instant: its own cost plus its finished expansions', scaled.
struct MaintenanceLine {
    int64_t plot = 0;
    uint64_t building = 0;
    int64_t copper = 0;
    std::map<int64_t, int32_t> items;  // item guid -> quantity

    bool operator==(const MaintenanceLine&) const = default;
};

/// What a node's standing buildings cost it at one due instant, one line per Operational building (and its finished expansions) that
/// costs anything, in `plots` order. Each cost is scaled by `factor` (the live rate node_maintenance; 0 or less, or not finite: no bill)
/// and by 1 - `reduction` (the relics', clamped to 0..1), rounded to whole units; an item that rounds to 0 is dropped, a line with
/// nothing left is not billed. A building or expansion without a cost row bills nothing.
std::vector<MaintenanceLine> maintenance_bill(const NodeLayoutCatalog& layouts, const std::vector<SettlementPlot>& plots, double factor,
                                              double reduction);

/// One line of a settled bill: what the building cost and whether the node paid it.
struct MaintenanceSettled {
    int64_t plot = 0;
    uint64_t building = 0;
    int64_t copper = 0;
    bool paid = false;
};

/// A bill after the store settled it: its lines, the treasury and the whole stockpile as they stand now.
struct MaintenanceCharge {
    std::vector<MaintenanceSettled> lines;
    int64_t treasury = 0;
    std::map<int64_t, int32_t> stock;
};

/// The last due instant a node was billed at and how it went (node.maintenance_latest).
struct MaintenanceOutcome {
    int64_t due = 0;
    int64_t copper_paid = 0;
    int64_t copper_missed = 0;
    int32_t missed = 0;  // buildings not paid
};

}  // namespace aoc::world
