#pragma once
// Node building maintenance at runtime (docs/settlement-building-boons.md "Maintenance"): at every due instant of the schedule each node
// is billed for its standing service buildings (features/nodes/data/node_maintenance.h), once, through the store's all-or-nothing call.
// A building the node cannot pay is logged and recorded, nothing more happens to it. Modelled on SettlementGeneration: a Hooks-driven job
// on a wall-clock schedule, ticked from the game loop; nothing here reads a store, a plot or a clock -- GameServer hands them in.
//
// Catch-up (OUR CHOICE): downtime never stacks and a first deploy never charges at once. The first tick after a start charges only the
// latest due instant that has already passed, and only a node the store already holds an EARLIER charge of; a node with none, or one
// already charged for that instant, is left alone. A pass the store refuses stops at the first refusal -- a store that is down costs a timeout per call -- and the
// node and every node after it are tried again after kRetrySeconds (the store's call is idempotent per node and instant).
#include "features/nodes/data/node_maintenance.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::world {

class NodeMaintenance {
public:
    struct Hooks {
        std::function<int64_t()> now_seconds;                                        // Unix seconds
        std::function<std::vector<int64_t>()> nodes;                                 // every node that may hold buildings
        // The node's bill for one due instant (GameServer: its plots, the live rate node_maintenance, its relics' reduction).
        std::function<std::vector<MaintenanceLine>(int64_t node)> bill;
        // NodeMaintenanceStore::charge; throws when the store fails (nothing stored).
        std::function<MaintenanceCharge(int64_t node, int64_t due, const std::vector<MaintenanceLine>& bill)> charge;
        // NodeMaintenanceStore::latest; throws when the store fails.
        std::function<std::map<int64_t, MaintenanceOutcome>()> latest;
        // After a charge committed: the treasury and the stock to adopt. `billed` are the items the bill named: the ones the
        // stock may have lost, so an item missing from `charge.stock` is gone. Optional.
        std::function<void(int64_t node, const MaintenanceCharge& charge, const std::set<int64_t>& billed)> charged;
        // Names for the log: a building's record. Optional (the guid).
        std::function<std::string(uint64_t record)> record_name;
    };

    /// Seconds before a pass the store refused is tried again (OUR CHOICE: long enough not to hammer a store that is down).
    static constexpr int64_t kRetrySeconds = 60;

    NodeMaintenance(MaintenanceSchedule schedule, Hooks hooks);

    /// The pass of each due instant the clock reaches; the first tick settles what a restart missed (see the header). Cheap between
    /// instants.
    void tick();

    /// The first due instant after `now` (the summary's TimeUntilNextMaintenance).
    int64_t next_due(int64_t now) const { return schedule_.next_after(now); }

    /// `!nodeinfo`'s line for one node: the next due instant and how the last charge of this node went. Empty before the first tick.
    std::string note(int64_t node) const;

    /// "2026-12-10 07:04:09 UTC".
    static std::string utc_text(int64_t unix_seconds);

private:
    void start(int64_t now, int64_t due);
    void pass(int64_t due, const std::vector<int64_t>& nodes, const char* why);
    bool settle(int64_t node, int64_t due, size_t& paid, size_t& missed);

    MaintenanceSchedule schedule_;
    Hooks hooks_;
    std::optional<int64_t> handled_;                    // the latest due instant a pass was made for (or deliberately skipped)
    std::map<int64_t, MaintenanceOutcome> latest_;      // each node's last charge as the store held it at start, then as this process made it
    std::set<int64_t> failed_;                          // nodes not charged at failed_due_: the one the store refused and those after it
    int64_t failed_due_ = 0;
    int64_t retry_at_ = 0;                              // Unix seconds: before this nothing is tried again
};

}  // namespace aoc::world
