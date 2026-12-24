// ============================================================================
//  features/plots/net/node_plots.cpp -- see node_plots.h and
//  protocol notes for the wire evidence and the lead's
//  decisions this file implements.
// ============================================================================
#include "features/plots/net/node_plots.h"
#include "features/live_rates/data/live_rates.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>

namespace aoc::net {

using aoc::abilities::SkillTreeCatalog;
using aoc::protocol::emit::CommenceDemolition;
using aoc::protocol::emit::NodePlotRpcCodec;
using aoc::protocol::emit::NodeSummaryPlot;
using aoc::protocol::emit::NodeSummaryPurchasedRank;
using aoc::protocol::emit::PurchaseExpansion;
using aoc::protocol::emit::PurchaseServiceBuilding;
using aoc::world::CityNodeCatalog;
using aoc::world::NodeInventory;
using aoc::world::NodeLayoutCatalog;
using aoc::world::NodePlotState;
using aoc::world::PlotRuntimeState;
namespace building_state = aoc::world::building_state;
namespace expansion_state = aoc::world::expansion_state;

namespace {
constexpr double kMillisecondsPerSecond = 1000.0;

// The client's own rule (protocol-ref, protocol notes, "the purchase check": copper >= CopperCost and
// every cost item's own quantity >= Quantity -- protocol notes "The purchase check and the dues modal"):
// false and `inventory` untouched when the node cannot afford `cost`, else `cost` debited from it. An item that reaches
// 0 is erased rather than left a zero row (features/nodes/data/node_inventory.h, node_inventory_items' own
// `quantity > 0` check).
bool spend(NodeInventory& inventory, const NodeLayoutCatalog::ResourceCost& cost) {
    if (inventory.copper < cost.copper) return false;
    for (const auto& [item, quantity] : cost.items)
        if ((inventory.items.count(item) ? inventory.items.at(item) : 0) < quantity) return false;
    inventory.copper -= cost.copper;
    for (const auto& [item, quantity] : cost.items) {
        const auto it = inventory.items.find(item);
        if (it == inventory.items.end()) continue;  // a <= 0 cost entry: nothing held, nothing to debit
        it->second -= quantity;
        if (it->second <= 0) inventory.items.erase(it);
    }
    return true;
}
}  // namespace

int64_t NodePlots::phase_seconds(int64_t ms, bool scale_dynamic) const {
    // Scale in double, floor once: retail durations are whole seconds x 1000, so scale 1.0 is exact.
    const double dyn = scale_dynamic ? aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::SettlementBuildTime) : 1.0;
    const double effective_scale = phase_duration_scale_ * (std::isfinite(dyn) && dyn > 0.0 ? dyn : 1.0);
    return static_cast<int64_t>(std::floor(static_cast<double>(ms) * effective_scale / kMillisecondsPerSecond));
}

NodePlots::NodePlots(const CityNodeCatalog& catalog, const NodeLayoutCatalog& layouts, const SkillTreeCatalog& skills,
                     LoadFn load, SaveFn save, LoadInventoriesFn load_inventories, SaveInventoryFn save_inventory)
    : catalog_(catalog), layouts_(layouts), skills_(skills), save_(std::move(save)),
      save_inventory_(std::move(save_inventory)) {
    try {
        stored_ = load();
    } catch (const std::exception& ex) {
        spdlog::warn("[Plots] Stored plot state unavailable ({}); serving design defaults, refusing every "
                     "write for this process' life", ex.what());
        unavailable_ = true;
    }
    try {
        inventories_ = load_inventories();
    } catch (const std::exception& ex) {
        spdlog::warn("[Plots] Stored node inventory unavailable ({}); serving empty inventories, refusing "
                     "every write for this process' life", ex.what());
        unavailable_ = true;
    }
}

NodePlotState NodePlots::current_state(int64_t node, int64_t plot) const {
    const auto it = stored_.find({node, plot});
    if (it != stored_.end()) return it->second;
    const auto design_default = layouts_.default_plot_state(plot);
    NodePlotState state;
    state.building = design_default.building_or_expansion;
    state.state = design_default.state;
    return state;
}

PlotRuntimeState NodePlots::runtime_state_of(const NodePlotState& state) const {
    using Kind = PlotRuntimeState::Kind;
    // An expansion in progress (EAoCExpansionState neither None(0) nor
    // Finished(10)) whose record has an asset set.
    if (state.expansion_state != 0 && state.expansion_state != expansion_state::kFinished && state.expansion) {
        const auto* expansion = layouts_.expansion(state.expansion);
        if (expansion && expansion->first_asset_set) return {Kind::Expansion, state.expansion, 1};
        // No asset set: falls back to the building rule below (documented
        // choice, protocol notes "Plot model").
    }
    // The last purchased rank whose expansion replaces the building --
    // `Plot_31_Service`'s own live ablation (protocol notes,
    // "Rule extension"): the *last* one, not the first.
    for (auto it = state.purchased.rbegin(); it != state.purchased.rend(); ++it) {
        const auto* rank = skills_.rank_by_id(*it);
        if (!rank || !rank->expansion) continue;
        const auto* expansion = layouts_.expansion(rank->expansion);
        if (expansion && expansion->replace_building)
            return {Kind::Expansion, static_cast<int64_t>(rank->expansion), 2};
    }
    return {Kind::Building, state.building, state.state};
}

std::set<uint64_t> NodePlots::enabled_expansions(int64_t node, int64_t plot) const {
    const auto state = current_state(node, plot);
    const bool building = state.expansion_state != 0 && state.expansion_state != expansion_state::kFinished;
    std::set<uint64_t> out;
    for (const auto rank_id : state.purchased) {
        const auto* rank = skills_.rank_by_id(static_cast<uint64_t>(rank_id));
        if (!rank || !rank->expansion) continue;
        if (building && static_cast<int64_t>(rank->expansion) == state.expansion) continue;
        out.insert(rank->expansion);
    }
    return out;
}

std::map<int64_t, PlotRuntimeState> NodePlots::runtime_states(int64_t node) const {
    std::map<int64_t, PlotRuntimeState> out;
    for (const auto& [key, state] : stored_)
        if (key.first == node) out.emplace(key.second, runtime_state_of(state));
    return out;
}

std::vector<NodeSummaryPlot> NodePlots::overview(int64_t node, uint8_t level) const {
    std::vector<NodeSummaryPlot> out;
    const auto* record = catalog_.record(node);
    if (!record) return out;
    for (const auto plot_guid : layouts_.plots(*record, level)) {
        const auto state = current_state(node, plot_guid);
        NodeSummaryPlot plot;
        plot.plot = plot_guid;
        plot.building = state.building;
        plot.state = state.state;
        plot.building_time_end = state.building_phase_end;
        plot.expansion_state = state.expansion_state;
        plot.in_progress_expansion_id = state.expansion;
        plot.expansion_project_time_end = state.expansion_phase_end;
        for (const auto& c : state.building_contribution)
            plot.building_contribution.push_back({c.item, static_cast<uint32_t>(c.quantity)});
        for (const auto& c : state.expansion_contribution)
            plot.expansion_contribution.push_back({c.item, static_cast<uint32_t>(c.quantity)});
        for (const auto rank : state.purchased) plot.purchased_expansions.push_back(NodeSummaryPurchasedRank{rank});
        out.push_back(std::move(plot));
    }
    return out;
}

NodeInventory NodePlots::current_inventory(int64_t node) const {
    const auto it = inventories_.find(node);
    return it != inventories_.end() ? it->second : NodeInventory{};
}

bool NodePlots::commit(int64_t node, int64_t plot, const NodePlotState* state, std::string& error,
                       const NodeInventory* inv, const std::function<void()>& goods, int64_t copper_debit,
                       const Also& also) {
    int64_t stored_copper = 0;
    try {
        if (goods) {
            if (!paired_save_ || !state || inv) throw std::logic_error("no paired save for this change");
            paired_save_(node, plot, *state, goods, also);
        } else {
            if (also) throw std::logic_error("a companion write needs the goods it goes with");
            stored_copper = save_(node, plot, state, inv, copper_debit);
        }
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
    const auto key = std::make_pair(node, plot);
    if (state) stored_[key] = *state;
    else stored_.erase(key);
    if (inv) {
        inventories_[node] = *inv;
        adopt_copper(node, stored_copper);  // the database's balance, not the plan: it has everything that committed
    }
    return true;
}

bool NodePlots::commit_inventory(int64_t node, const NodeInventory& inv, const std::string& actor, std::string& error) {
    try {
        save_inventory_(node, inv, {aoc::storage::pg::MoneyReason::GmNodeSet, aoc::storage::pg::PartyKind::System, {}, actor});
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
    inventories_[node] = inv;
    ++copper_writes_[node];
    return true;
}

bool NodePlots::add_stock(int64_t node, const std::map<int64_t, int32_t>& gifts, int32_t cap,
                          std::map<int64_t, aoc::world::NodeStockAdded>& added, std::string& error) {
    if (unavailable_) {
        error = "plot state unavailable";
        return false;
    }
    if (!catalog_.record(node)) {
        error = "not a known node";
        return false;
    }
    if (!add_stock_) {
        error = "no stockpile store";
        return false;
    }
    if (gifts.empty() || cap <= 0 || std::any_of(gifts.begin(), gifts.end(), [](const auto& gift) { return gift.second <= 0; })) {
        error = "nothing to add";
        return false;
    }
    std::map<int64_t, aoc::world::NodeStockAdded> stored;
    try {
        stored = add_stock_(node, gifts, cap);
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
    for (const auto& [item, result] : stored) adopt_stock(node, item, result.held);
    added = std::move(stored);
    return true;
}

int64_t NodePlots::creditable(int64_t node, int64_t amount) const {
    if (amount <= 0 || unavailable_ || !catalog_.record(node)) return 0;
    return std::max<int64_t>(0, std::min(amount, kMaxCopper - current_inventory(node).copper));
}

bool NodePlots::adjust_copper(int64_t node, int64_t delta, const std::string& actor, std::string& error) {
    if (unavailable_) {
        error = "plot state unavailable";
        return false;
    }
    if (!catalog_.record(node)) {
        error = "not a known node";
        return false;
    }
    if (!adjust_copper_) {
        error = "no treasury store";
        return false;
    }
    if (delta > 0) {
        delta = creditable(node, delta);
        if (delta == 0) {
            error = "the treasury is full";
            return false;
        }
    }
    std::optional<int64_t> stored;
    try {
        stored = adjust_copper_(node, delta, {aoc::storage::pg::MoneyReason::GmNodeGold, aoc::storage::pg::PartyKind::System, {}, actor});
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
    if (!stored) {  // AR001: the database holds less than the debit takes
        error = "the treasury holds less than that";
        return false;
    }
    adopt_copper(node, *stored);  // the database's balance, which has everything that committed
    return true;
}

void NodePlots::grant_completion(int64_t node, int64_t building) const {
    if (!completion_grant_) return;
    const auto* record = layouts_.building(building);
    if (record && record->completion_node_experience > 0) completion_grant_(node, building, record->completion_node_experience);
}

void NodePlots::notify_changed(int64_t node) const {
    for (const auto& listener : listeners_) listener(node);
}

NodePlots::Outcome NodePlots::notified(Outcome outcome, int64_t node) const {
    if (outcome.changed) notify_changed(node);
    return outcome;
}

NodePlots::Outcome NodePlots::refuse(const std::string& reason) const {
    const auto text = "[Plots] refused: " + reason;
    spdlog::warn(text);
    Outcome out{false, text};
    out.refused = true;
    return out;
}

// 751, ServerPurchaseServiceBuilding (protocol notes, "Three
// confirmed transitions", mayor2): Empty -> UnderConstruction.
NodePlots::Outcome NodePlots::purchase_building(const PurchaseServiceBuilding& rpc, int64_t mayor_node,
                                                uint8_t mayor_level, int64_t now) {
    if (rpc.node != mayor_node)
        return refuse(fmt::format("751: node {:#x} is not the sender's own mayor node {:#x}", rpc.node, mayor_node));
    const auto* node_record = catalog_.record(mayor_node);
    if (!node_record) return refuse("751: the sender is not a mayor of any known node");
    const auto plots_here = layouts_.plots(*node_record, mayor_level);
    if (std::find(plots_here.begin(), plots_here.end(), rpc.plot) == plots_here.end())
        return refuse(fmt::format("751: plot {:#x} is not at this node/level", rpc.plot));
    const auto* plot_record = layouts_.plot(rpc.plot);
    if (!plot_record || std::find(plot_record->buildings.begin(), plot_record->buildings.end(), rpc.building) ==
                            plot_record->buildings.end())
        return refuse(fmt::format("751: building {:#x} is not offered by plot {:#x}", rpc.building, rpc.plot));
    if (!plot_record->empty_building)
        return refuse(fmt::format("751: plot {:#x} has no empty-building state to build from", rpc.plot));
    const auto current = current_state(mayor_node, rpc.plot);
    if (current.building != *plot_record->empty_building)
        return refuse(fmt::format("751: plot {:#x} is not at its empty building", rpc.plot));

    const auto* building_record = layouts_.building(rpc.building);
    // `spend` checks the cost as the client does. A building whose own cost
    // does not resolve (no `node_construction_cost_id`, or the referenced
    // record was excluded for a multi-item entry) refuses rather than being
    // handed out free. `rpc.free` never waives this -- 751's own `bFree`
    // bit is logged above like every other field, not read here.
    const auto* cost = building_record && building_record->node_construction_cost
                            ? layouts_.resource_cost(*building_record->node_construction_cost)
                            : nullptr;
    if (!cost) return refuse(fmt::format("751: building {:#x} has no resolvable cost", rpc.building));
    auto inventory = current_inventory(mayor_node);
    if (!spend(inventory, *cost))
        return refuse(fmt::format("751: cannot afford building {:#x} on plot {:#x} (needs {} copper)", rpc.building,
                                  rpc.plot, cost->copper));

    NodePlotState next;
    next.building = rpc.building;
    next.state = building_state::kUnderConstruction;
    // building_record is never null here: a null one would already have
    // failed the `!cost` check above (`if (!cost)`), before this line runs.
    next.building_phase_end = now + phase_seconds(building_record->construction_ms);

    std::string error;
    if (!commit(mayor_node, rpc.plot, &next, error, &inventory, {}, cost->copper))
        return refuse(fmt::format("751: could not save: {}", error));
    const auto text = fmt::format(
        "[Plots] 751 {:#x}/{:#x}: building {:#x}, state 1, bte {}, cost {} copper, free={} skip_player_phase={}",
        mayor_node, rpc.plot, rpc.building, next.building_phase_end, cost->copper, rpc.free, rpc.skip_player_phase);
    spdlog::info(text);
    return {true, text};
}

// A rank's node skill-point cost (FSkillRankRecordBase.SkillCost.SkillPointCosts) against the node's free points. The client's
// own Upgrade button does the same sum: the summary carries the GRANTED points and the client subtracts the cost of every rank
// it shows bought (docs/settlement-building-boons.md). A node already over-spent -- ranks bought before this check, or points
// lost when a Trade Bureau was demolished -- keeps them: only a rank that does not fit the free points is refused.
std::string NodePlots::node_points_shortfall(int64_t node, const std::vector<int64_t>& plots_here, int64_t rank) const {
    if (!node_point_mods_ || !settlement_plots_) return {};
    const auto& wanted = node_point_mods_->rank_cost(static_cast<uint64_t>(rank));
    if (wanted.empty()) return {};
    std::map<uint64_t, int64_t> free_points;
    for (const auto& granted : aoc::world::settlement_skill_points(*node_point_mods_, settlement_plots_(node)))
        free_points[granted.type] += granted.quantity;
    for (const auto plot : plots_here)
        for (const auto bought : current_state(node, plot).purchased)
            for (const auto& spent : node_point_mods_->rank_cost(static_cast<uint64_t>(bought))) free_points[spent.type] -= spent.quantity;
    for (const auto& cost : wanted) {
        const auto have = free_points[cost.type];
        if (cost.quantity > have)
            return fmt::format("needs {} {} node point(s), node has {}", cost.quantity,
                               cost.type_name.empty() ? fmt::format("{:#x}", cost.type) : cost.type_name, have);
    }
    return {};
}

// 749, ServerPurchaseExpansion (protocol notes, "Three
// confirmed transitions", mayor3): a rank purchased into PlayerContribution.
NodePlots::Outcome NodePlots::purchase_expansion(const PurchaseExpansion& rpc, int64_t mayor_node, uint8_t mayor_level,
                                                 int64_t now) {
    if (rpc.node != mayor_node)
        return refuse(fmt::format("749: node {:#x} is not the sender's own mayor node {:#x}", rpc.node, mayor_node));
    const auto* node_record = catalog_.record(mayor_node);
    if (!node_record) return refuse("749: the sender is not a mayor of any known node");
    const auto plots_here = layouts_.plots(*node_record, mayor_level);
    if (std::find(plots_here.begin(), plots_here.end(), rpc.plot) == plots_here.end())
        return refuse(fmt::format("749: plot {:#x} is not at this node/level", rpc.plot));

    auto current = current_state(mayor_node, rpc.plot);
    if (current.state != building_state::kOperational)
        return refuse(fmt::format("749: plot {:#x}'s building is not operational", rpc.plot));
    // Finished(10) counts as "no expansion in progress" here the same way
    // it already does for display (runtime_state_of above): only a genuine
    // in-progress state (neither 0 nor 10) refuses a new purchase.
    if (current.expansion_state != 0 && current.expansion_state != expansion_state::kFinished)
        return refuse(fmt::format("749: plot {:#x} already has an expansion in progress", rpc.plot));
    const auto* building_record = layouts_.building(current.building);
    if (!building_record || !skills_.tree_has_rank(building_record->expansion_tree, rpc.rank))
        return refuse(fmt::format("749: rank {:#x} is not in plot {:#x}'s building's expansion tree", rpc.rank, rpc.plot));
    if (std::find(current.purchased.begin(), current.purchased.end(), rpc.rank) != current.purchased.end())
        return refuse(fmt::format("749: rank {:#x} is already purchased", rpc.rank));

    if (const auto shortfall = node_points_shortfall(mayor_node, plots_here, rpc.rank); !shortfall.empty())
        return refuse(fmt::format("749: rank {:#x} {}", rpc.rank, shortfall));

    const auto* rank_info = skills_.rank_by_id(rpc.rank);
    const int64_t expansion_guid = rank_info ? rank_info->expansion : 0;
    const auto* expansion_record = layouts_.expansion(expansion_guid);

    // The rank's own FSkillCost: CurrencyCosts' copper and CommodityCosts, each CommodityDef counted as the item it
    // produces (the inventory's key). Retail's gm_armorsmithi 749 took exactly that from the node, 3,000,000 copper and
    // the six commodities (src/protocol/tools/captured_node_inventory_armorsmithing_f343 -> f1772). Before, 749 was free.
    NodeLayoutCatalog::ResourceCost cost;
    if (rank_info) {
        cost.copper = rank_info->cost_copper;
        std::map<int64_t, int32_t> items;
        for (const auto& commodity : rank_info->cost_commodities) {
            const auto def = layouts_.commodity_defs().find(static_cast<int64_t>(commodity.type));
            if (def == layouts_.commodity_defs().end() || !def->second.produced_item)
                return refuse(fmt::format("749: rank {:#x} costs commodity {:#x}, which produces no known item",
                                          rpc.rank, commodity.type));
            items[*def->second.produced_item] += commodity.quantity;
        }
        cost.items.assign(items.begin(), items.end());
    }
    auto inventory = current_inventory(mayor_node);
    if (!spend(inventory, cost))
        return refuse(fmt::format("749: cannot afford rank {:#x} on plot {:#x} (needs {} copper)", rpc.rank, rpc.plot,
                                  cost.copper));

    current.purchased.push_back(rpc.rank);
    current.expansion_state = expansion_state::kPlayerContribution;
    current.expansion = expansion_guid;
    current.expansion_phase_end = now + phase_seconds(expansion_record ? expansion_record->player_construction_ms : 0);
    current.expansion_contribution.clear();

    std::string error;
    if (!commit(mayor_node, rpc.plot, &current, error, &inventory, {}, cost.copper))
        return refuse(fmt::format("749: could not save: {}", error));
    const auto text = fmt::format(
        "[Plots] 749 {:#x}/{:#x}: rank {:#x}, xstate 4, xid {:#x}, xend {}, cost {} copper and {} item(s), free={} "
        "skip_player_phase={}", mayor_node, rpc.plot, rpc.rank, expansion_guid, current.expansion_phase_end,
        cost.copper, cost.items.size(), rpc.free, rpc.skip_player_phase);
    spdlog::info(text);
    return {true, text};
}

// 441, ServerCommenceDemolition (protocol notes, "Three
// confirmed transitions", mayor1): Operational -> Demolition.
NodePlots::Outcome NodePlots::commence_demolition(const CommenceDemolition& rpc, int64_t mayor_node, uint8_t mayor_level,
                                                  int64_t now) {
    const auto* node_record = catalog_.record(mayor_node);
    if (!node_record) return refuse("441: the sender is not a mayor of any known node");
    const auto plots_here = layouts_.plots(*node_record, mayor_level);
    if (std::find(plots_here.begin(), plots_here.end(), rpc.plot) == plots_here.end())
        return refuse(fmt::format("441: plot {:#x} is not at the sender's own mayor node/level", rpc.plot));

    auto current = current_state(mayor_node, rpc.plot);
    if (current.state != building_state::kOperational)
        return refuse(fmt::format("441: plot {:#x}'s building is not operational", rpc.plot));
    const auto* plot_record = layouts_.plot(rpc.plot);
    if (plot_record && plot_record->empty_building && current.building == *plot_record->empty_building)
        return refuse(fmt::format("441: plot {:#x} is already empty", rpc.plot));

    const auto* building_record = layouts_.building(current.building);
    current.state = building_state::kDemolition;
    current.building_phase_end = now + phase_seconds(building_record ? building_record->demolition_ms : 0, /*scale_dynamic=*/false);

    std::string error;
    if (!commit(mayor_node, rpc.plot, &current, error))
        return refuse(fmt::format("441: could not save: {}", error));
    const auto text = fmt::format("[Plots] 441 {:#x}/{:#x}: state 7, bte {}", mayor_node, rpc.plot, current.building_phase_end);
    spdlog::info(text);
    return {true, text};
}

const NodeLayoutCatalog::ResourceCost* NodePlots::crate_cost(const NodePlotState& state, bool expansion) const {
    const auto id = crate_cost_id(state, expansion);
    return id ? layouts_.resource_cost(*id) : nullptr;
}

std::optional<int64_t> NodePlots::crate_cost_id(const NodePlotState& state, bool expansion) const {
    std::optional<int64_t> id;
    if (expansion) {
        if (const auto* record = layouts_.expansion(state.expansion)) id = record->player_construction_cost;
    } else if (const auto* record = layouts_.building(state.building)) {
        id = record->player_construction_cost;
    }
    return id;
}

std::optional<aoc::protocol::emit::ConstructionCodec::ContributionWindow> NodePlots::contribution_window(
    int64_t node, int64_t plot) const {
    if (!catalog_.record(node) || !layouts_.plot(plot)) return std::nullopt;
    const auto state = current_state(node, plot);
    const bool expansion = expansion_phase(state);
    if (!expansion && state.state != building_state::kUnderConstruction) return std::nullopt;
    const auto cost_id = crate_cost_id(state, expansion);
    if (!cost_id) return std::nullopt;
    aoc::protocol::emit::ConstructionCodec::ContributionWindow window;
    window.node = node;
    window.plot = plot;
    window.building = state.building;
    window.end_time = expansion ? state.expansion_phase_end : state.building_phase_end;
    window.cost_ids = {*cost_id};
    return window;
}

const NodeLayoutCatalog::ResourceCost* NodePlots::active_crate_cost(const NodePlotState& state) const {
    if (expansion_phase(state)) return crate_cost(state, true);
    return state.state == building_state::kUnderConstruction ? crate_cost(state, false) : nullptr;
}

std::vector<int64_t> NodePlots::missing_crates(const NodePlotState& state) const {
    std::vector<int64_t> out;
    const auto* cost = active_crate_cost(state);
    if (!cost) return out;
    const auto& held = expansion_phase(state) ? state.expansion_contribution : state.building_contribution;
    for (const auto& [item, total] : cost->items) {
        const auto it = std::find_if(held.begin(), held.end(), [item = item](const auto& c) { return c.item == item; });
        if ((it == held.end() ? 0 : it->quantity) < total) out.push_back(item);
    }
    return out;
}

bool NodePlots::building_needs_crates(const NodePlotState& state) const { return crate_cost(state, false) != nullptr; }
bool NodePlots::expansion_needs_crates(const NodePlotState& state) const { return crate_cost(state, true) != nullptr; }

NodePlots::Contributed NodePlots::contribute(int64_t node, int64_t plot, int64_t item, int32_t count,
                                             const std::function<void()>& goods, const Also& also) {
    const auto refused = [this](const std::string& reason) {
        return Contributed{false, false, 0, refuse("contribute: " + reason).text};
    };
    if (unavailable_) return refused("plot state unavailable");
    if (count <= 0) return refused("count must be > 0");
    if (!catalog_.record(node) || !layouts_.plot(plot))
        return refused(fmt::format("{:#x}/{:#x} is not a known node/plot", node, plot));
    auto current = current_state(node, plot);
    const bool expansion = expansion_phase(current);
    if (!expansion && current.state != building_state::kUnderConstruction)
        return refused(fmt::format("{:#x}/{:#x} is neither under construction nor in expansion xstate 4", node, plot));
    const auto* cost = active_crate_cost(current);
    if (!cost) return refused(fmt::format("{:#x}/{:#x} has no player construction cost", node, plot));
    const auto total_it = std::find_if(cost->items.begin(), cost->items.end(),
                                       [item](const auto& entry) { return entry.first == item; });
    if (total_it == cost->items.end())
        return refused(fmt::format("item {:#x} is not in the cost of {:#x}/{:#x}", item, node, plot));
    auto& list = expansion ? current.expansion_contribution : current.building_contribution;
    auto held = std::find_if(list.begin(), list.end(), [item](const auto& c) { return c.item == item; });
    const int32_t have = held == list.end() ? 0 : held->quantity;
    if (have >= total_it->second) return refused(fmt::format("item {:#x} is already complete ({})", item, have));
    int32_t effective_count = count;
    if (goods && count == 1) {
        const double mult = aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::SettlementCrateCredit);
        if (std::isfinite(mult) && mult > 0.0 && mult != 1.0)
            effective_count = static_cast<int32_t>((std::max<int64_t>)(1, std::llround(mult)));
    }
    const int32_t added = std::min(effective_count, total_it->second - have);
    if (held == list.end()) list.push_back({item, added});
    else held->quantity += added;

    const bool complete = std::all_of(cost->items.begin(), cost->items.end(), [&list](const auto& entry) {
        const auto it = std::find_if(list.begin(), list.end(), [&entry](const auto& c) { return c.item == entry.first; });
        return it != list.end() && it->quantity >= entry.second;
    });
    if (complete) {
        if (expansion) {
            // Purchased ranks stay; xid/xend 0 as retail's finished Plot_18 (sum_gm_armorsmithi_20260206_223811.txt:3).
            current.expansion_state = 0;
            current.expansion = 0;
            current.expansion_phase_end = 0;
            current.expansion_contribution.clear();
        } else {
            current.state = building_state::kOperational;  // bte kept, as the timer rule always did
            current.building_contribution.clear();
        }
    }
    std::string error;
    if (!commit(node, plot, &current, error, nullptr, goods, 0, also)) return refused("could not save: " + error);
    const auto text = fmt::format("[Plots] contribute {:#x}/{:#x}: {} {:#x} x{} ({}/{}){}", node, plot,
                                  expansion ? "expansion" : "building", item, added, have + added, total_it->second,
                                  complete ? ", complete" : "");
    spdlog::info(text);
    notify_changed(node);
    if (complete && !expansion) grant_completion(node, current.building);  // after the save: a refused save grants nothing
    return {true, complete, added, text};
}

std::optional<aoc::protocol::emit::BuildingConstructionProgress> NodePlots::progress_reply(int64_t node,
                                                                                            int64_t plot) const {
    if (!catalog_.record(node) || !layouts_.plot(plot)) return std::nullopt;
    const auto state = current_state(node, plot);
    aoc::protocol::emit::BuildingConstructionProgress reply;
    reply.node = node;
    reply.plot = plot;
    reply.building_state = state.state == building_state::kUnderConstruction ? 0 : state.state;
    reply.building_state_time_end = state.building_phase_end;
    reply.project_time_end = state.expansion_phase_end;
    reply.expansion_slot = state.expansion;  // "ExpansionSlot == Expansion" (metal f24691)
    reply.expansion = state.expansion;
    reply.expansion_state = state.expansion_state;
    const bool expansion = expansion_phase(state);
    for (const auto& c : expansion ? state.expansion_contribution : state.building_contribution)
        reply.progress.push_back({c.item, static_cast<uint32_t>(c.quantity)});
    return reply;
}

// The lead's decision, not a retail observation -- see node_plots.h.
std::vector<int64_t> NodePlots::expire_phases(int64_t now) {
    std::vector<int64_t> changed_nodes;
    if (unavailable_ || now == last_expiry_check_) return changed_nodes;
    last_expiry_check_ = now;
    // Collected first: commit() rewrites stored_ while we would iterate it.
    std::vector<std::pair<std::pair<int64_t, int64_t>, NodePlotState>> due;
    for (const auto& [key, state] : stored_) {
        // A crate building / expansion (player construction cost) is never due: only contribute() completes it.
        const bool building_due = ((state.state == building_state::kUnderConstruction && !building_needs_crates(state)) ||
                                   state.state == building_state::kDemolition) && state.building_phase_end <= now;
        const bool expansion_due = (state.expansion_state == expansion_state::kPlayerContribution
                                        ? !expansion_needs_crates(state)
                                        : (state.expansion_state == expansion_state::kPostPlayerContribution ||
                                           state.expansion_state == expansion_state::kConstruction)) &&
                                   state.expansion_phase_end <= now;
        if (building_due || expansion_due) due.emplace_back(key, state);
    }
    for (auto& [key, state] : due) {
        const auto [node, plot] = key;
        std::string error;
        bool ok;
        if (state.state == building_state::kDemolition && state.building_phase_end <= now) {
            // Same path as `!plot <plot> empty`: the row goes, the design default returns.
            ok = commit(node, plot, nullptr, error);
            if (ok) spdlog::info("[Plots] {:#x}/{:#x}: phase ended, state {} -> 0 (empty)", node, plot, state.state);
        } else {
            const auto old_state = state.state;
            const auto old_xstate = state.expansion_state;
            if (state.state == building_state::kUnderConstruction && !building_needs_crates(state) &&
                state.building_phase_end <= now)
                state.state = building_state::kOperational;  // bte kept: captured operational plots carry one
            if (state.expansion_state >= expansion_state::kPlayerContribution &&
                state.expansion_state <= expansion_state::kConstruction && state.expansion_phase_end <= now &&
                !(state.expansion_state == expansion_state::kPlayerContribution && expansion_needs_crates(state))) {
                // Purchased ranks stay; xid/xend 0 as retail's Plot_18 at `xst 0`
                // (sum_gm_armorsmithi_20260206_223811.txt:3).
                state.expansion_state = 0;
                state.expansion = 0;
                state.expansion_phase_end = 0;
            }
            ok = commit(node, plot, &state, error);
            if (ok && old_state == building_state::kUnderConstruction && state.state == building_state::kOperational)
                grant_completion(node, state.building);
            if (ok && old_state != state.state)
                spdlog::info("[Plots] {:#x}/{:#x}: phase ended, state {} -> {}", node, plot, old_state, state.state);
            if (ok && old_xstate != state.expansion_state)
                spdlog::info("[Plots] {:#x}/{:#x}: phase ended, xstate {} -> {}", node, plot, old_xstate, state.expansion_state);
        }
        if (!ok) { spdlog::warn("[Plots] {:#x}/{:#x}: phase end not saved: {}", node, plot, error); continue; }
        if (std::find(changed_nodes.begin(), changed_nodes.end(), node) == changed_nodes.end()) changed_nodes.push_back(node);
    }
    for (const auto node : changed_nodes) notify_changed(node);
    return changed_nodes;
}

NodePlots::Outcome NodePlots::handle_rpc(uint32_t field, const uint8_t* data, size_t bit_count, size_t pos,
                                         int64_t mayor_node, uint8_t mayor_level, int64_t now) {
    if (unavailable_) return refuse("plot state unavailable");
    if (field == NodePlotRpcCodec::kPurchaseServiceBuildingField) {
        const auto rpc = NodePlotRpcCodec::read_purchase_service_building(data, bit_count, pos);
        if (!rpc) return refuse("751: could not parse the payload");
        return notified(purchase_building(*rpc, mayor_node, mayor_level, now), mayor_node);
    }
    if (field == NodePlotRpcCodec::kPurchaseExpansionField) {
        const auto rpc = NodePlotRpcCodec::read_purchase_expansion(data, bit_count, pos);
        if (!rpc) return refuse("749: could not parse the payload");
        return notified(purchase_expansion(*rpc, mayor_node, mayor_level, now), mayor_node);
    }
    if (field == NodePlotRpcCodec::kCommenceDemolitionField) {
        const auto rpc = NodePlotRpcCodec::read_commence_demolition(data, bit_count, pos);
        if (!rpc) return refuse("441: could not parse the payload");
        return notified(commence_demolition(*rpc, mayor_node, mayor_level, now), mayor_node);
    }
    return {false, ""};  // not one of ours -- the caller checks handles(field) first
}

std::optional<aoc::protocol::emit::BunchWriter> NodePlots::inventory_reply(int64_t node) const {
    if (!catalog_.record(node)) return std::nullopt;  // node 0 never resolves either
    const auto inventory = current_inventory(node);
    aoc::protocol::emit::NodeInventoryData data;
    data.node = node;
    // Ascending guid order (std::map's own iteration order): retail's own
    // convention (protocol notes, "805/256 layout"). Only
    // the defs whose produced item the node actually holds -- this is what
    // reproduces retail's two mirrored defs (Commodity_Materials_T1,
    // Test_Nicolae_CommodityDef) carrying the same quantity: both read the
    // one item entry below.
    for (const auto& [guid, def] : layouts_.commodity_defs()) {
        if (!def.produced_item) continue;
        const auto it = inventory.items.find(*def.produced_item);
        if (it == inventory.items.end()) continue;
        data.commodities.push_back({guid, it->second});
    }
    data.copper = inventory.copper;
    return aoc::protocol::emit::NodeInventoryCodec::encode(data);
}

}  // namespace aoc::net
