#pragma once
// Node Resource Generation (docs/settlement-building-boons.md "Node Resource Generation"): the service the Factory and the Farm
// list in the client ("Provides passive T1 Settlement Resources", FBuildingRecord BuildingServices[0]). Once a period each node's
// stockpile gains what the CommoditiesToGiveNode of its Operational buildings and their finished expansions give
// (world::settlement_commodities): a Factory 1 each of Standard Weapons, Bricks and Standard Tools (Weapons, Materials and Tools
// T1), a Farm 1 each of Preserved Foods and Magic Potion (Food T1, Alchemy T3), the Construction House's EXP_0A 50 each of
// Bricks, Basic Furniture and Standard Tools. Several of them add up. Each CommodityDef counts as the item it produces
// (NodeLayoutCatalog::CommodityDef::produced_item), the key the node's inventory keeps; a def that produces nothing gives nothing.
//
// The period is config/nodes.json building_resource_seconds, shipped at retail's NodePassiveIncomeTimeInterval (3600 s in the
// client's DefaultAoCRecordConstants.ini, recorded in design/building-node-mods.json "passive_income"); 0 turns generation off.
// The generations fall on the whole multiples of the period on the wall clock (Unix seconds; with 3600, every hour on the hour,
// UTC), so a restart neither moves the next one nor pays one twice: the multiple at or before the first tick counts as paid (the
// run before the restart paid it, or the server was down then). One that falls while the server is down is not paid: catching up
// would need the last paid time stored, a migration. `cap` (config building_resource_cap; retail's own is not in the client data)
// is the most of one item a generation fills a stockpile to; 0 is none (int32's maximum, the column's). Nothing here reads a store
// or a clock: GameServer hands both in through Hooks.
#include "features/nodes/data/node_inventory.h"
#include "features/nodes/data/node_layout_catalog.h"
#include "features/nodes/data/settlement_boons.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

class SettlementGeneration {
public:
    struct Hooks {
        std::function<double()> now_seconds;                                   // Unix seconds: the generations' wall clock
        std::function<std::vector<int64_t>()> nodes;                           // every node that may hold buildings
        std::function<std::vector<SettlementPlot>(int64_t node)> plots;        // GameServer::settlement_plots
        // NodePlots::add_stock: every item of `gifts` in ONE transaction, each only up to `cap`; true with `added` (item -> what the
        // stockpile took and holds now) once committed; false with `error` set and nothing stored when refused.
        std::function<bool(int64_t node, const std::map<int64_t, int32_t>& gifts, int32_t cap,
                           std::map<int64_t, NodeStockAdded>& added, std::string& error)>
            add;
        // After a payout committed: the node's commodity list to whoever shows it (256 to its online mayors). Optional.
        std::function<void(int64_t node)> paid;
        // Names for the log and !nodegen: a produced item's, a building's or an expansion's record. Optional (the CommodityDef's
        // name, else the guid).
        std::function<std::string(int64_t item)> item_name;
        std::function<std::string(uint64_t record)> record_name;
    };

    /// A building or a finished expansion of one that gives the stockpile something each generation.
    struct Source {
        uint64_t building = 0;
        uint64_t expansion = 0;                 // 0: the building itself
        std::map<int64_t, int32_t> gives;       // produced item -> quantity
    };

    /// One node's payout: what it was due, and once stored what the stockpile took of it (less at the cap) and holds now.
    struct Payout {
        int64_t node = 0;
        std::map<int64_t, int32_t> due;             // produced item -> quantity; empty: nothing stands that generates
        bool stored = false;                        // committed; false with `error` set when the store refused
        std::map<int64_t, NodeStockAdded> added;
        std::string error;
    };

    SettlementGeneration(const BuildingNodeModCatalog& catalog, const std::map<int64_t, NodeLayoutCatalog::CommodityDef>& defs,
                         double period_seconds, int32_t cap, Hooks hooks);

    /// One generation each time the wall clock passes a multiple of the period; the first tick only notes where it stands.
    void tick();

    /// One payout to `node` now, outside the schedule (`!nodegen <node> pay`); the schedule does not move. `why` is logged.
    Payout pay(int64_t node, std::string_view why);

    /// What one generation gives `plots`: produced item -> quantity, summed over `sources`.
    std::map<int64_t, int32_t> gifts(const std::vector<SettlementPlot>& plots) const;
    /// The Operational buildings and finished expansions of `plots` that give anything, in plot order.
    std::vector<Source> sources(const std::vector<SettlementPlot>& plots) const;

    double period() const { return period_; }
    int32_t cap() const { return cap_; }
    /// The wall-clock time of the next scheduled generation after `now`; 0 when generation is off.
    double next_due(double now) const;
    /// The multiple the last scheduled generation of this process ran at; nullopt before the first.
    std::optional<double> last_generation() const;
    /// How many scheduled generations ran (each one counted once, whatever it gave); `pay` does not count.
    uint64_t generations() const { return generations_; }

    /// "+1 Standard Weapons (2615 held), +1 Bricks (8240 held)": what a stored payout gave, or why it gave nothing.
    std::string payout_text(const Payout& payout) const;
    /// `!nodegen`'s first line: the period, the next generation and the last one, the cap.
    std::string schedule_text(double now) const;
    /// `!nodegen`'s line for one node: each source and its gifts, and what the stockpile holds of them (`held`: item -> quantity).
    std::string node_text(int64_t node, const std::string& label, const std::map<int64_t, int32_t>& held) const;
    /// "21:00 UTC": a wall-clock time of day.
    static std::string clock_text(double unix_seconds);

private:
    int64_t slot_of(double now) const;
    std::map<int64_t, int32_t> items_of(const std::vector<uint64_t>& mods) const;
    std::string item_label(int64_t item) const;
    std::string record_label(uint64_t record) const;

    const BuildingNodeModCatalog& catalog_;
    const std::map<int64_t, NodeLayoutCatalog::CommodityDef>& defs_;
    double period_;
    int32_t cap_;
    Hooks hooks_;
    std::optional<int64_t> slot_;      // the multiple counted as paid: the one at or before the first tick, then each one paid
    std::optional<int64_t> last_run_;  // the multiple the last scheduled generation ran at
    uint64_t generations_ = 0;
};

}  // namespace aoc::world
