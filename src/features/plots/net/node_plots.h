#pragma once
// A plot's own building/expansion state: what ServerPurchaseServiceBuilding/
// ServerPurchaseExpansion/ServerCommenceDemolition (751/749/441) or the
// `!plot` GM command change, and what a node's own item list and
// PlotOverview read back (protocol notes, "Plot model").
//
// Also a node's own commodity/copper inventory (world::NodeInventory,
// protocol notes "Buildings tab"): what 751 and 749 debit
// (the building's ResourceCost, the expansion rank's SkillCost), what
// `inventory_reply()` answers 805 (ServerRequestNodeInventoryData) with, and
// what `!nodeinv` (node_commands.inl) reads or sets directly. 441 never
// touches it: demolition has no cost.
//
// Follows NodeLayoutReplicators' own split (net/gathering/gatherable_actors.h,
// "WHERE THE LINE IS"): this class owns the transition rules and the design-
// data lookups, GameServer supplies persistence through a save callback
// rather than a second "no new code in game_server.h" relay interface --
// NodePlotStore::save is the whole surface a caller needs (one call, no
// channel/GUID/send machinery INodeLayoutSink exists for), so a nested-relay
// interface would only wrap it for no reason.
#include "abilities/skill_tree_catalog.h"
#include "features/nodes/wire/node_inventory_codec.h"
#include "features/plots/wire/construction_codec.h"
#include "features/plots/wire/node_plot_rpc_codec.h"
#include "features/nodes/wire/node_summary_codec.h"
#include "world/city_node_catalog.h"
#include "features/nodes/data/node_inventory.h"
#include "features/nodes/data/node_layout_catalog.h"
#include "features/nodes/data/settlement_boons.h"
#include "features/plots/data/node_plot_state.h"
#include "storage/postgres/money_tag.h"

#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace aoc::storage::pg { class Session; }

namespace aoc::net {

class NodePlots {
public:
    /// Every stored row, `storage::pg::NodePlotStore::load_all`'s own
    /// signature exactly -- called once, from the constructor, under its
    /// own try/catch (`GameServer::start()` used to run this itself; moved
    /// in so a failed load can also latch `handle_rpc`/`command` shut,
    /// review finding #6).
    using LoadFn = std::function<std::map<std::pair<int64_t, int64_t>, aoc::world::NodePlotState>()>;
    /// Called after every successful transition, before it is applied to
    /// memory (`commit()`): `state == nullptr` means the row is deleted --
    /// back to the plot's own design default; `inventory == nullptr` means
    /// the inventory is untouched (441 and every `!plot` write pass
    /// this) -- matching `storage::pg::NodePlotStore::save`'s own signature
    /// exactly. With an inventory, its items are written whole and `copper_debit` is TAKEN from the treasury (the
    /// inventory's own copper is not written: a credit that committed after the plan survives); the return value is
    /// the stored copper after the debit, which memory adopts. AR001 (a DatabaseError) when the node holds less.
    using SaveFn = std::function<int64_t(int64_t node, int64_t plot, const aoc::world::NodePlotState* state,
                                         const aoc::world::NodeInventory* inventory, int64_t copper_debit)>;
    /// Every stored inventory, `storage::pg::NodePlotStore::load_inventories`'s
    /// own signature exactly -- called once, from the constructor, alongside
    /// `load` above (its own try/catch: a failure here latches writes the
    /// same way, but is logged separately).
    using LoadInventoriesFn = std::function<std::map<int64_t, aoc::world::NodeInventory>()>;
    /// `!nodeinv`'s own write, which touches no plot row --
    /// `storage::pg::NodePlotStore::save_inventory`'s own signature exactly (`tag`: gm_node_set, the GM as the actor).
    using SaveInventoryFn = std::function<void(int64_t node, const aoc::world::NodeInventory& inventory, const aoc::storage::pg::MoneyTag& tag)>;

    /// The plot's state stored in the SAME transaction as `goods`, an inventory change that saves once (a crate
    /// leaving the character's bags): both commit or neither, and `goods`' own exceptions pass through. Set once, at
    /// start-up, by whoever owns the inventory repository (GameServer); without it `contribute` with goods refuses.
    /// `also`, when set, runs inside that same transaction after the plot's row: a second row that belongs to the same
    /// event (the delivery's reward in the player's wallet, `NodePlots::contribute`).
    using Also = std::function<void(aoc::storage::pg::Session&)>;
    using PairedSaveFn = std::function<void(int64_t node, int64_t plot, const aoc::world::NodePlotState& state,
                                            const std::function<void()>& goods, const Also& also)>;
    void set_paired_save(PairedSaveFn paired) { paired_save_ = std::move(paired); }

    /// `storage::pg::NodePlotStore::adjust_copper`'s own signature exactly: one delta on the treasury, the stored total
    /// after it, nothing when a debit finds less (AR001). Set once, at start-up, like `set_paired_save`; without it
    /// `adjust_copper` below refuses (the replay and relay modes have no store).
    using AdjustCopperFn = std::function<std::optional<int64_t>(int64_t node, int64_t delta, const aoc::storage::pg::MoneyTag& tag)>;
    void set_copper_adjust(AdjustCopperFn adjust) { adjust_copper_ = std::move(adjust); }
    /// `storage::pg::NodePlotStore::add_stock`'s own signature: every item of `gifts` more in the stockpile in one transaction,
    /// each only up to `cap`; per item what it took and holds after. Set once, at start-up; without it `add_stock` below refuses.
    using AddStockFn = std::function<std::map<int64_t, aoc::world::NodeStockAdded>(int64_t node, const std::map<int64_t, int32_t>& gifts,
                                                                                 int32_t cap)>;
    void set_stock_add(AddStockFn add) { add_stock_ = std::move(add); }

    /// What 749 checks a rank's node skill-point cost against (docs/settlement-building-boons.md "Node points of a rank"):
    /// `mods` gives a rank's cost (`rank_cost`) and the points the standing buildings grant, `plots(node)` is the node's plots
    /// as the boons read them (GameServer::settlement_plots). Both outlive this object. Set once, at start-up; without it (the
    /// replay and relay modes, a server whose design/building-node-mods.json did not load) no rank is refused for want of points.
    using SettlementPlotsFn = std::function<std::vector<aoc::world::SettlementPlot>(int64_t node)>;
    void set_node_points(const aoc::world::BuildingNodeModCatalog& mods, SettlementPlotsFn plots) {
        node_point_mods_ = &mods;
        settlement_plots_ = std::move(plots);
    }

    /// A `load` or `load_inventories` that throws leaves every plot/inventory
    /// at its design default (`current_state`'s own no-row fallback, an
    /// empty `NodeInventory`) and latches every `handle_rpc`/`command`/
    /// `inventory_command` write to a refusal for the rest of this object's
    /// life -- a purchased expansion or a funded inventory this server never
    /// heard about must never be silently overwritten or deleted by a
    /// write this same process goes on to accept (review finding #6).
    NodePlots(const aoc::world::CityNodeCatalog& catalog, const aoc::world::NodeLayoutCatalog& layouts,
              const aoc::abilities::SkillTreeCatalog& skills, LoadFn load, SaveFn save,
              LoadInventoriesFn load_inventories, SaveInventoryFn save_inventory);

    /// `node`'s own plots, stored rows only, rendered the way the ground
    /// actually shows them (NodeLayoutReplicators::apply_items,
    /// INodeLayoutSink::plots) -- `re-plot-state/verify.py`'s own rule
    /// (protocol notes, "Plot model"): an expansion in
    /// progress whose record has an asset set is `{Expansion, xid, 1}`;
    /// else the last purchased rank whose expansion replaces the building is
    /// `{Expansion, e, 2}`; else `{Building, building, state}`. A plot with
    /// no stored row is absent here -- `NodeLayoutCatalog::items()`'s own
    /// design-default fallback covers it, the same as any plot this map
    /// never mentions.
    std::map<int64_t, aoc::world::PlotRuntimeState> runtime_states(int64_t node) const;

    /// `plot`'s own state: the stored row, or the plot's design default when
    /// there is none (`current_state`, same rule `overview()` reads) --
    /// PlotActors' input, which resolves purchased ranks itself.
    aoc::world::NodePlotState state(int64_t node, int64_t plot) const { return current_state(node, plot); }

    /// The ExpansionRecords `plot` has purchased and finished: each purchased rank's own expansion
    /// (`SkillRank::expansion`, the hop `runtime_state_of` makes), but not the one still under construction
    /// (InProgressExpansionId with an expansion state other than None and Finished). What a plot vendor's
    /// `Node_IsPlotExpansionEnabled(node, plot, expansion)` predicate asks (world/vendor_catalog.h; the Lumber
    /// Milling vendor's third inventory was open at Joeva when Knotbane Oil was bought from it).
    std::set<uint64_t> enabled_expansions(int64_t node, int64_t plot) const;

    /// `node`'s PlotOverview at `level`: every plot `layouts.plots(node,
    /// level)` places, stored or design default, its own raw fields --
    /// never the `runtime_states()` display transform. A plot's `building`/
    /// `state` and its expansion fields are independent leaves on the wire
    /// (`FAoCNodeSummaryPlot`), exactly as retail's own wood1008 capture
    /// shows for Plot_18_Service (building/state unchanged while its own
    /// expansion fields carry a separate, in-progress story). The
    /// contribution lists are the stored crate progress; votes are not
    /// modeled and are always zero here.
    std::vector<aoc::protocol::emit::NodeSummaryPlot> overview(int64_t node, uint8_t level) const;

    /// One purchase-building/-expansion/demolition RPC (751/749/441),
    /// already known to be one of `NodePlotRpcCodec`'s own fields
    /// (`NodePlotRpcCodec::handles(field)`, checked by the caller before
    /// this is). Must never throw -- the same contract every RPC handler on
    /// the receive path carries (the inbound content-block parsing in game_server_inbound.inl): a parse
    /// failure or a refused transition both come back as
    /// `Outcome{changed: false}`, logged (`[Plots] ...`) either way, never
    /// as an exception. Always refused, "plot state unavailable", once the
    /// constructor's own `load` has thrown.
    struct Outcome {
        bool changed = false;
        std::string text;
        /// Set by `refuse`: the command or RPC was turned down (the dev API's "refused", devtools/console/dev_api.h),
        /// not merely a show that changed nothing.
        bool refused = false;
        /// Set by the `!plot ... contribute` command: what the 123 feed to the issuing player names
        /// (building read before the contribution, as ConstructionDelivery::finish does).
        struct Fed { int64_t node = 0, plot = 0, building = 0, item = 0; };
        std::optional<Fed> fed;
    };
    Outcome handle_rpc(uint32_t field, const uint8_t* data, size_t bit_count, size_t pos, int64_t mayor_node,
                       uint8_t mayor_level, int64_t now);

    /// One crate delivered to a plot's building (UnderConstruction) or expansion (xstate 4): the resource must
    /// be one of its player construction cost's (RC_*) and not yet complete. Every resource reaching its total
    /// completes the project -- the lead's decision (protocol notes, "Construction
    /// contributions"): a building -> Operational (bte kept), an expansion -> xstate 0, ranks kept, xid/xend 0;
    /// the contribution list is cleared with it. Saved and notified like every other change.
    /// `count` > 1 (the `!plot ... contribute` form) adds that many, clamped to what is still missing.
    /// `goods`, when set, is the crate leaving the player (ConstructionDelivery): it runs only once the contribution
    /// is accepted, in the same transaction as the plot's new state (`PairedSaveFn`), and memory takes the state
    /// after that commit. Refused, the crate stays where it was: a refusal (complete, wrong item) never runs it, a
    /// failed commit rolls it back.
    struct Contributed {
        bool accepted = false;
        bool completed = false;
        int32_t added = 0;
        std::string text;
    };
    /// `also` rides the same transaction (`PairedSaveFn`): with it the crate, the plot's state and the reward are one
    /// commit. Only with `goods`.
    Contributed contribute(int64_t node, int64_t plot, int64_t item, int32_t count = 1,
                           const std::function<void()>& goods = {}, const Also& also = {});

    /// 527's answer, 216: the plot's progress as the client's panel reads it. nullopt for a node/plot
    /// this catalog does not know. BuildingState is 0 while UnderConstruction (deliver_mining f800; the
    /// 232 says 1); the list is the expansion's in xstate 4, else the building's.
    std::optional<aoc::protocol::emit::BuildingConstructionProgress> progress_reply(int64_t node, int64_t plot) const;

    /// 262's values for the running crate project of `node`/`plot` (npc left null); nullopt: unknown plot or no
    /// project with a cost runs. BuildingId is the plot's building (the base building of an expansion), EndTime the
    /// phase end of the project (xend for an expansion, bte for the building), cost_ids the project's RC_ guid.
    std::optional<aoc::protocol::emit::ConstructionCodec::ContributionWindow> contribution_window(int64_t node,
                                                                                                   int64_t plot) const;

    /// A crate project is running on `state`: the building under construction (`expansion_phase` false) or the
    /// expansion in xstate 4 (true); `active_crate_cost` is its RC_ cost, nullptr when no project with a cost runs.
    static bool expansion_phase(const aoc::world::NodePlotState& state) {
        return state.state != aoc::world::building_state::kUnderConstruction &&
               state.expansion_state == aoc::world::expansion_state::kPlayerContribution;
    }
    const aoc::world::NodeLayoutCatalog::ResourceCost* active_crate_cost(const aoc::world::NodePlotState& state) const;
    /// The crate items the running project still lacks (its total not yet reached), in cost order.
    std::vector<int64_t> missing_crates(const aoc::world::NodePlotState& state) const;

    /// Multiplies the duration of every phase started from now on (751/749/
    /// 441, `!plot`); 1.0 = retail's own design duration. Phases already
    /// running keep their stored end time. Set once at start-up from
    /// config/plots-tuning.json (`world::PlotsTuning`).
    void set_phase_duration_scale(double scale) { phase_duration_scale_ = scale; }

    /// The lead's decision (protocol notes, "The lead's
    /// decisions"; retail's own captures show no expiry): a timed phase whose
    /// end time is <= `now` finishes by itself -- UnderConstruction ->
    /// Operational, Demolition -> the plot's design default (what `!plot
    /// <plot> empty` does), expansion states 4/5/6 -> 0 with ranks kept and
    /// xid/xend 0 (retail's own finished Plot_18, sum_gm_armorsmithi:3).
    /// A building or expansion with a player construction cost (crates) is exempt from the
    /// UnderConstruction / xstate 4 rule: it completes only by contribute().
    /// Saved through the same commit() every other change uses. Notifies each
    /// changed node (`notify_changed`) and returns them.
    /// Checks at most once per distinct `now` second; a no-op once `load`
    /// has thrown.
    std::vector<int64_t> expire_phases(int64_t now);

    /// ServerRequestNodeInventoryData's own answer (805 -> 256,
    /// protocol notes "805/256 layout"): nullopt for `node`
    /// 0 or a node this catalog does not know (the caller's own "is this
    /// sender a mayor" gate -- `inventory_reply(roles.mayor)` already
    /// answers nullopt when `roles.mayor` is 0). Walks every CommodityDef in
    /// `layouts_.commodity_defs()` in ascending guid order and emits those
    /// whose produced item the node holds, quantity = the item's own held
    /// quantity -- this is what reproduces retail's two mirrored defs
    /// (Commodity_Materials_T1/Test_Nicolae_CommodityDef) carrying the same
    /// number, since both read the one item entry -- then copper.
    std::optional<aoc::protocol::emit::BunchWriter> inventory_reply(int64_t node) const;

    /// Everyone who mirrors a node's plots: called with the node's guid after
    /// every change to them -- 751/749/441 (`handle_rpc`), `!plot`
    /// (NodePlotCommands), a phase expiring, and GameServer's `!nodelevel`,
    /// which re-renders the node's plots at its new level. The one fan-out;
    /// GameServer registers the layout view and the plot actors at start().
    void subscribe(std::function<void(int64_t node)> listener) { listeners_.push_back(std::move(listener)); }
    /// A building was finished (UnderConstruction -> Operational, by the last crate or by its timer) whose record carries a
    /// completion_node_experience: `grant(node, building, experience)`, once per completion, and only for a non-zero value
    /// (Public Works, docs/node-growth.md "Sources built"). GameServer feeds it to the node's level service. An
    /// expansion finishing, a GM's `!plot` state set and a restart never fire it.
    using CompletionGrant = std::function<void(int64_t node, int64_t building, int64_t experience)>;
    void set_completion_grant(CompletionGrant grant) { completion_grant_ = std::move(grant); }
    void notify_changed(int64_t node) const;

    // What NodePlotCommands (`!plot`, `!nodeinv`) builds on: the same commit/
    // refuse/latch every RPC above goes through, so a chat command can never
    // take a shortcut the RPC path is refused.
    const aoc::world::CityNodeCatalog& catalog() const { return catalog_; }
    const aoc::world::NodeLayoutCatalog& layouts() const { return layouts_; }
    const aoc::abilities::SkillTreeCatalog& skills() const { return skills_; }
    bool unavailable() const { return unavailable_; }
    /// `node`'s own inventory, or an empty one (0 copper, nothing held) for a
    /// node `inventories_` has no entry for -- the same no-row-means-default
    /// rule `state` follows for a plot.
    aoc::world::NodeInventory current_inventory(int64_t node) const;
    /// Saves first; `stored_`/`inventories_` change only once `save_`
    /// returns without throwing -- a throwing save leaves memory exactly as
    /// it was. `inv` nullptr: inventory untouched (441, every `!plot` write). With `inv`, `copper_debit` is what
    /// the database takes from the treasury; memory takes `inv`'s items and the STORED copper `save_` returned.
    bool commit(int64_t node, int64_t plot, const aoc::world::NodePlotState* state, std::string& error,
                const aoc::world::NodeInventory* inv = nullptr, const std::function<void()>& goods = {},
                int64_t copper_debit = 0, const Also& also = {});
    /// `!nodeinv`'s own commit (a GM tool that sets an absolute copper value): no plot involved, so `save_inventory_`
    /// (its own standalone transaction) rather than `save_`. `actor` is the game master's character id, booked in the money ledger.
    bool commit_inventory(int64_t node, const aoc::world::NodeInventory& inv, const std::string& actor, std::string& error);
    /// The most copper a node's treasury holds: an int64 on the wire (FNodeInventory's Copper at +0x58,
    /// protocol notes) and in node.node_inventories.copper (migration 63). FResourceCostRecordBase::CopperCost's
    /// int32 bounds one cost (a debit), not this.
    static constexpr int64_t kMaxCopper = std::numeric_limits<int64_t>::max();
    /// The station tax's surcharge (features/crafting) reaches the treasury inside the craft's fee transaction
    /// (docs/persistence.md "Node writes"), so this class only plans and adopts: `creditable` is how much of `amount`
    /// (> 0) the node's treasury can take now, clamped at kMaxCopper -- 0 for a node the catalog does not know, once
    /// `load` has failed (the stored copper is unknown then) or when it is full -- and `adopt_copper` takes the stored
    /// total after that transaction committed. Memory never gets ahead of the database.
    int64_t creditable(int64_t node, int64_t amount) const;
    void adopt_copper(int64_t node, int64_t stored_total) {
        inventories_[node].copper = stored_total;
        ++copper_writes_[node];
    }
    /// How many times memory's copper of `node`'s treasury was written (`adopt_copper`, `commit_inventory`): the
    /// treasury's counterpart of WorldState::purse_generation. A worker that planned against the copper it read
    /// compares the number it saw then with this one when it is done; a different number means memory moved in
    /// between and the plan is read again. 0 for a node never written.
    uint64_t copper_generation(int64_t node) const {
        const auto it = copper_writes_.find(node);
        return it == copper_writes_.end() ? 0 : it->second;
    }
    /// `!nodegold`'s write: `delta` copper (a minus takes) as one adjustment of the stored treasury, memory taking the
    /// stored total only after it committed. A credit is clamped to what `creditable` allows (so the caller sees the
    /// treasury's new copper differ from the asked delta; a full treasury is refused); a debit the treasury cannot
    /// cover, an unknown node, a failed `load` (the stored copper is unknown) or a missing store are refused, and so is
    /// a store that throws. False, `error` set, and memory exactly as it was, in every refusal. Notifies nobody: the
    /// listeners (`subscribe`) re-render plots and never read copper -- `!nodeinv` skips them for the same reason.
    /// `actor` is the game master's character id, booked with the change in the money ledger (gm_node_gold).
    bool adjust_copper(int64_t node, int64_t delta, const std::string& actor, std::string& error);
    /// Node Resource Generation (docs/settlement-building-boons.md): every item of `gifts` (each > 0) more in the node's stockpile
    /// in ONE transaction, each only up to `cap` (> 0); memory takes the stored quantities only after the store committed, and
    /// `added` says per item what the stockpile took and holds. Refused -- false, `error` set, `added` and memory as they were --
    /// for a latched store, an unknown node, no store, nothing to add or a store that throws. Notifies nobody, as `adjust_copper`.
    bool add_stock(int64_t node, const std::map<int64_t, int32_t>& gifts, int32_t cap,
                   std::map<int64_t, aoc::world::NodeStockAdded>& added, std::string& error);
    /// The same for one item of the stockpile after a transaction that raised it (BuyOrderStore::fulfil): the quantity stored.
    void adopt_stock(int64_t node, int64_t item, int32_t stored_quantity) {
        if (stored_quantity > 0) inventories_[node].items[item] = stored_quantity;
        else inventories_[node].items.erase(item);
    }
    Outcome refuse(const std::string& reason) const;
    /// `ms` of design duration times the tuning scale (and dynamic settlement_build_time when `scale_dynamic`),
    /// floored once to whole seconds.
    int64_t phase_seconds(int64_t ms, bool scale_dynamic = true) const;

private:
    aoc::world::NodePlotState current_state(int64_t node, int64_t plot) const;
    /// Whether `state`'s building (UnderConstruction) / expansion (xstate 4) has a player construction cost and so
    /// completes by contribute() only, never by its timer (expire_phases).
    bool building_needs_crates(const aoc::world::NodePlotState& state) const;
    bool expansion_needs_crates(const aoc::world::NodePlotState& state) const;
    /// The RC_ cost a building (UnderConstruction) or expansion (xstate 4) of `state` is completed by; nullptr: none.
    std::optional<int64_t> crate_cost_id(const aoc::world::NodePlotState& state, bool expansion) const;
    const aoc::world::NodeLayoutCatalog::ResourceCost* crate_cost(const aoc::world::NodePlotState& state,
                                                                  bool expansion) const;
    aoc::world::PlotRuntimeState runtime_state_of(const aoc::world::NodePlotState& state) const;
    /// 749's node-point check: the refusal text when `rank` costs more of some node point type than `node` has free (granted
    /// by its standing buildings minus the cost of every rank bought on `plots_here`, ranks still being built included),
    /// empty when it fits or no check is set (`set_node_points`).
    std::string node_points_shortfall(int64_t node, const std::vector<int64_t>& plots_here, int64_t rank) const;
    Outcome notified(Outcome outcome, int64_t node) const;

    Outcome purchase_building(const aoc::protocol::emit::PurchaseServiceBuilding& rpc, int64_t mayor_node,
                              uint8_t mayor_level, int64_t now);
    Outcome purchase_expansion(const aoc::protocol::emit::PurchaseExpansion& rpc, int64_t mayor_node,
                               uint8_t mayor_level, int64_t now);
    Outcome commence_demolition(const aoc::protocol::emit::CommenceDemolition& rpc, int64_t mayor_node,
                                uint8_t mayor_level, int64_t now);

    const aoc::world::CityNodeCatalog& catalog_;
    const aoc::world::NodeLayoutCatalog& layouts_;
    const aoc::abilities::SkillTreeCatalog& skills_;
    std::map<std::pair<int64_t, int64_t>, aoc::world::NodePlotState> stored_;
    std::map<int64_t, aoc::world::NodeInventory> inventories_;
    std::map<int64_t, uint64_t> copper_writes_;  // copper_generation
    const aoc::world::BuildingNodeModCatalog* node_point_mods_ = nullptr;  // set_node_points
    SettlementPlotsFn settlement_plots_;
    SaveFn save_;
    SaveInventoryFn save_inventory_;
    PairedSaveFn paired_save_;
    AdjustCopperFn adjust_copper_;
    AddStockFn add_stock_;
    // Set once, in the constructor, when `load` or `load_inventories`
    // throws: every plot/inventory then reads as its design default
    // (`stored_`/`inventories_` stay empty) and every write through
    // `handle_rpc`/`command`/`inventory_command` is refused, for as long as
    // this object lives -- never cleared, there is no retry path for a
    // boot-time load.
    bool unavailable_ = false;
    double phase_duration_scale_ = 1.0;
    int64_t last_expiry_check_ = 0;
    std::vector<std::function<void(int64_t)>> listeners_;
    CompletionGrant completion_grant_;
    /// Fires `completion_grant_` for the building `building` finished on `node`.
    void grant_completion(int64_t node, int64_t building) const;
};

}  // namespace aoc::net
