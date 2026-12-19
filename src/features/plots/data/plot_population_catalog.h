#pragma once
// A plot's own service NPC(s), crafting/processing station and commission
// board: design/plot-populations.json's own data chain
// (BuildingLevelSpawn -> PopulationSet -> PopulationInstance -> AssetSet,
// docs/plot-actors.md "RE finding A"), composed with `NodeLayoutCatalog`'s
// own node/plot placement into a world-space spawn list. `design generator
// plot_population_records.py` already resolved every entry's own class_path
// (population-assets.json), so this class reads only design/plot-
// populations.json -- building a plot's own spawn list costs a handful of
// map lookups, the same reasoning `NodeLayoutCatalog`'s own header gives
// for itself.
#include "abilities/skill_tree_catalog.h"
#include "features/nodes/data/node_layout_catalog.h"
#include "features/plots/data/node_plot_state.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace aoc::world {

// Scaffold and Light are not population actors: they are the instances of an
// NLR item's asset definition (`item_spawns`), see protocol notes
// "Building states and their actors". Board is any CommissionBoard_*_C and
// TurnInBox the `TurnInBox_C` drop box; both carry `CommissionRefs`. Mailbox is
// the town mailbox `Mailbox_C` (docs/mail.md "The mailbox"), on the Warehouse plot of
// every Village and Town and in the starting areas' sets.
enum class PlotActorKind { Crafting, Processing, Board, TurnInBox, Npc, Scaffold, Light, Mailbox };

// The NLR item an actor was opened for: its NodeLayoutRegistration block
// (protocol notes, same section). `set_index` is the index of
// the chosen definition inside `asset_set`.
struct LayoutRegistration {
    int64_t owner = 0;
    int32_t secondary = 0;
    int32_t array_index = 0;
    int64_t asset_set = 0;
    size_t set_index = 0;
    int64_t definition = 0;
    std::string class_path;
};

// The 225-bit `UAoCNodePlotComponent` every plot actor carries
// (docs/plot-actors.md "RE finding B"): the node and plot the actor belongs
// to, and the plot's *base* building -- never the expansion that may be
// replacing its spawns, `BuildingRecordGuid` is the plot's own design
// default building regardless (live-verified field, docs/plot-actors.md).
// A commission board or drop box the node's LAYOUT names (`layout_spawns`)
// belongs to the node alone: `plot` and `building` are 0, and its component
// is the 81-bit node-only form -- commission_node_plot_state's, src/net/
// emitters/commission_board_emitter.cpp:98-114; all four Joeva re-opens
// carry it (design generator*_pkt{89,28,53,35}_*).
struct NodePlotRef {
    int64_t node = 0;
    int64_t plot = 0;
    int64_t building = 0;
};

// The refs of a commission board's or drop box's population instance, in the
// ids design/plot-populations.json spells them (hex; 0 = none). Read out of
// CacheDB's FPopulationInstanceRecord by design generator
// (INSTANCE_REFS there holds the SDK lines): `icd` InteractComponentDefId (t155),
// `pid` the player interaction (InteractResponseId, else the ICD's InteractInput1;
// t223), `definition` CommissionBoardId (t61; the Mayoral and Hall Default boards
// have none), `iad` InteractableActorDefId (t154). A board's `commission` object
// names icd/pid/definition, a box's iad/icd/pid (the legacy box, iad
// 0x5429e6ec32ec0003, only the iad).
struct CommissionRefs {
    int64_t icd = 0;
    int64_t pid = 0;
    int64_t definition = 0;
    int64_t iad = 0;
};

// One actor this plot spawns, world space. `key` is stable across a
// restart and across expansion purchases -- "node:plot:set:key", the ids
// that select this exact population-set entry plus the entry's own `key`
// field. The BuildingLevelSpawn is deliberately not part of it: two BLSs
// naming the same population set (a base building and an expansion that
// keeps its stations) place the same actor, so it keeps its key. A layout
// set's actor (`layout_spawns`) has plot 0, which no plot has: "node:0:set:key".
struct PlotActorSpawn {
    std::string key;
    PlotActorKind kind = PlotActorKind::Npc;
    std::string class_path;
    double x = 0.0, y = 0.0, z = 0.0;
    double yaw_deg = 0.0;
    NodePlotRef node_plot;
    int64_t pop_instance_id = 0;
    int64_t asset_id = 0;
    // The base building's own `node_modifications` (NodeLayoutCatalog::
    // BuildingRecord) -- a station's own `StationModifications` handle, to
    // which PlotActors::sync adds the plot's finished expansions' (#1169);
    // meaningless for `Npc`/`Board` but populated the same for every kind,
    // the caller reads it only where the wire shape has the field.
    std::vector<int64_t> modifications;
    // Set for Scaffold/Light only (`item_spawns`).
    std::optional<LayoutRegistration> registration;
    // Retail export ids for Light actors from design/node-asset-definitions.json (0 = derive from path).
    uint64_t package_id = 0;
    uint64_t cdo_id = 0;
    bool torch_default = false;
    // Set for Board/TurnInBox only (the population instance's refs).
    CommissionRefs commission;
};

class PlotPopulationCatalog {
public:
    // A missing design/plot-populations.json is one warning and an empty
    // catalog (every plot spawns nothing), the way NodeLayoutCatalog treats
    // resource-costs.json.
    static PlotPopulationCatalog load(const std::filesystem::path& design_dir);

    // Empty unless `state.state == building_state::kOperational` (2) --
    // nothing spawns on a plot still under construction, in disarray, or
    // demolished (docs/plot-actors.md "The data chain"; `NodePlotState`,
    // src/features/plots/data/node_plot_state.h). Otherwise: `state.purchased` holds
    // skill-tree *rank* ids, resolved to ExpansionRecord guids through
    // `skills` (SkillRank::expansion, the same lookup
    // NodePlots::runtime_state_of makes). The BLS is the expansion of the
    // *last* purchased rank with a `bReplacement` pop-spawn in
    // design/plot-populations.json, else the plot's base building's own
    // entry at `level`'s name (src/features/nodes/data/node_level_names.h); every
    // purchased rank's non-replacement pop-spawn BLS adds its sets on top.
    // A population set named twice (in one BLS, or by the chosen BLS and an
    // additive one) spawns once. Every entry is composed through
    // `node o layouts.plot_transform(node, level, plot) o instance`
    // (`NodeLayoutCatalog` reused, never re-derived) and returned as
    // world-space xyz/yaw. A multi-asset population-set entry or one whose
    // `kind` this batch could not place (`"unsupported"` in the design
    // record) is skipped, one spdlog warning per class path, not per entry.
    //
    // A board or drop box whose population instance snaps to the ground
    // (SnappingRule SnapToGround) stands at the z design/plot-population-
    // ground.json gives its spawn key at `level`: its node platform's
    // landscape under it plus its root's half-height, where retail's opens
    // put it (design generator; docs/plot-actors.md "Node
    // boards: heights"). A row whose authored z is not the composed one (more
    // than 1 cm off: written for other design data) is not used, one warning
    // per key; x, y and yaw are always the composed ones.
    //
    // A set (or one of its instances) whose FilteringOverrideRecord does not
    // hold for `node` at `level` stands nothing (design/plot-population-
    // gates.json, design generator; docs/plot-actors.md
    // "Stage gates"): retail hangs a town's rank-gated content -- the L3/L4
    // service-building rosters, the one-per-node-type layout variants, a
    // named node's own quest NPC -- on the set's filter, not on the building.
    std::vector<PlotActorSpawn> spawns(const CityNodeRecord& node, uint8_t level, int64_t plot,
                                        const NodePlotState& state, const aoc::abilities::SkillTreeCatalog& skills,
                                        const NodeLayoutCatalog& layouts) const;

    // The commission boards and drop boxes `node`'s layout names, at `level`
    // (design/plot-populations.json `layout_sets`: FLayoutRecordBase.
    // PopulationSetsIds, client type layout, of the sets that
    // hold boards and drop boxes only; design generator).
    // Layout_Flat_D's two L4 sets stand Joeva's four, at level 4 only: their
    // FO_Node_N4 is Town..Town (design/plot-population-gates.json). Each entry
    // is composed `node o entry`, no plot between: a layout set's entries are in
    // the node's frame, and Joeva's yaw -67.3745 plus the Artisan board's -78.08
    // is the 214.547 of the captured open (design generator/
    // board_blocks.txt:72-76). `node_plot` is {node, 0, 0}, the key
    // "node:0:set:key". No plot state is asked: nothing here is a plot's building.
    // Empty for a node whose layout lists no such set.
    std::vector<PlotActorSpawn> layout_spawns(const CityNodeRecord& node, uint8_t level) const;

    // Static crafting and processing stations placed directly by Verra_World_Master
    // FWorldSpawnRecord entries outside any node or plot (design/plot-populations.json
    // `world_stations`, design generator; e.g. the Befallen
    // Forge metalworking station and Befallen Anvil combo crafting station). Each
    // spawn keeps its exact authored world coordinates (never landscape-raycast),
    // carries `key` "world:<set_hex>:<entry_key>", `node_plot` {0, 0, 0}, and empty
    // `modifications`. Empty when the design file omits `world_stations`.
    std::vector<PlotActorSpawn> world_spawns() const;

    // Whether population set `set_guid` (or, when `instance_id` carries a
    // filter of its own, that instance) stands at `node` at ENodeLevel
    // `level`: the filter's node level range, its node list and its node
    // types. True for a set no filter names. Its cultures and required tags
    // are not held (docs/plot-actors.md "Stage gates").
    bool gate_open(int64_t set_guid, int64_t instance_id, const CityNodeRecord& node, uint8_t level) const;

    // Stands an actor the design data stands somewhere else here too: copies entry `entry_key` of population set
    // `from_set` into the EMPTY set `to_set`, so every plot whose level spawn names `to_set` spawns that actor at the
    // entry's own plot-local spot, composed with the plot's transform at that level like any entry (append_set_spawns).
    // The copy keeps the entry's population instance, so an instance gate (gate_open: it overrides its set's) holds for
    // it as before, and `to_set`'s own gate, if it has one, holds for the copy; its spawn key is
    // "node:plot:to_set:entry_key". Nothing about `to_set` or the entry is known here: a caller says where its choice
    // comes from. Refuses -- false, one spdlog warning, nothing copied -- a `to_set` or `from_set` the catalog does not
    // hold, a `to_set` that already holds an entry (the design data's rosters are not edited, only its empty sets
    // filled), and a `from_set` with no entry `entry_key`.
    bool lend_entry(int64_t to_set, int64_t from_set, int64_t entry_key);

    // How many sets and instances design/plot-population-gates.json gates
    // (0 when the file is missing: every set stands, as before it existed).
    size_t gated_count() const { return set_gates_.size() + instance_gates_.size(); }

    // How many (level, spawn key) rows design/plot-population-ground.json stands on their node platform (0 when the
    // file is missing or unreadable: every board and drop box keeps its authored height, as before the file existed).
    size_t ground_count() const { return grounds_.size(); }

    // How many population-set entries design/plot-populations.json gives `kind`
    // ("mailbox": 0 in a file that predates the kind, docs/mail.md).
    size_t entries_of_kind(const std::string& kind) const {
        size_t n = 0;
        for (const auto& [set, entries] : sets_)
            for (const auto& entry : entries) n += entry.kind == kind;
        return n;
    }

    // The scaffold and light actors of every NLR item `layouts.items(node, level,
    // culture, season, plots)` yields whose owner is a plot or an expansion
    // (not the node's own props): one spawn per `kind` scaffold/light actor of
    // the item's chosen definition, world pose node o plot o instance. For an
    // expansion item the plot is the one whose low 32 bits equal the item's
    // secondary id. `plot_buildings` maps plot -> the plot's base building
    // (NodePlotState::building), the `node_plot.building` retail sends even
    // during an expansion; a plot missing from it falls back to the design
    // default. Key: "nlr:node:owner:secondary:array_index:def:instance_index"
    // (hex, unpadded, secondary as uint32).
    std::vector<PlotActorSpawn> item_spawns(const CityNodeRecord& node, uint8_t level, uint8_t culture,
                                            uint8_t season, const std::map<int64_t, PlotRuntimeState>& plots,
                                            const std::map<int64_t, int64_t>& plot_buildings,
                                            const NodeLayoutCatalog& layouts) const;

private:
    struct SetEntry {
        int64_t key = 0;
        int64_t instance_id = 0;
        std::array<double, 3> loc{};
        double yaw_deg = 0.0;
        std::vector<int64_t> asset_ids;
        std::optional<std::string> class_path;
        std::string kind;  // "crafting"|"processing"|"board"|"turn_in_box"|"mailbox"|"npc"|"unsupported", as written
        CommissionRefs commission;  // "board"/"turn_in_box" only: the entry's `commission` object
    };
    // One FilteringOverrideRecord, the fields of it this server holds.
    struct Gate {
        uint8_t level_min = 0;
        uint8_t level_max = 6;
        std::vector<int64_t> node_ids;    // empty: any node
        std::vector<uint8_t> node_types;  // ENodeType; empty: any type
    };
    struct ExpansionPopSpawn {
        bool replacement = false;
        int64_t bls = 0;
    };

    struct WorldStationEntry {
        int64_t set = 0;
        SetEntry entry;
    };

    // Every level name a building's own BuildingPopSpawnMapIds carries,
    // keyed by building guid -> level name -> BLS guid.
    std::map<int64_t, std::map<std::string, int64_t>> buildings_;
    std::map<int64_t, std::vector<ExpansionPopSpawn>> expansions_;
    std::map<int64_t, std::vector<int64_t>> level_spawns_;  // BLS guid -> population-set guids (operational)
    std::map<int64_t, std::vector<int64_t>> layout_sets_;   // layout guid -> its board and drop-box set guids
    std::map<int64_t, std::vector<SetEntry>> sets_;         // population-set guid -> its own entries
    std::vector<WorldStationEntry> world_stations_;         // static world crafting/processing stations (t361)
    std::map<int64_t, Gate> set_gates_;                     // population-set guid -> its FilterOverrideId's gate
    std::map<int64_t, Gate> instance_gates_;                // population-instance guid -> its FilteringOverrideId's
    static bool holds(const Gate& gate, const CityNodeRecord& node, uint8_t level);

    // One row of design/plot-population-ground.json: the composed z it was written for and the z retail stands at.
    struct Ground {
        double authored_z = 0.0;
        double z = 0.0;
    };
    std::map<std::pair<uint8_t, std::string>, Ground> grounds_;  // (node level, spawn key) -> its ground
    mutable std::set<std::string> warned_grounds_;

    // The entries of `set_guids` whose gate holds at `node` at `level`, appended to `out`: the one loop
    // spawns() and layout_spawns() share. Each is composed `node o plot_transform o entry` (`plot_transform`
    // is NodeLayoutCatalog::plot_transform's, none for a layout set: node o entry) and carries `node_plot`
    // and `modifications`; a spawn `grounds_` holds at `level` stands at its row's z.
    void append_set_spawns(std::vector<PlotActorSpawn>& out, const std::vector<int64_t>& set_guids,
                           const CityNodeRecord& node, uint8_t level,
                           const std::optional<std::array<double, 9>>& plot_transform, const NodePlotRef& node_plot,
                           const std::vector<int64_t>& modifications) const;

    mutable std::set<std::string> warned_classes_;
    void warn_class_once(const std::string& class_path_or_empty) const;
    static std::string spawn_key(int64_t node, int64_t plot, int64_t set_guid, int64_t entry_key);
    static std::string world_spawn_key(int64_t set_guid, int64_t entry_key);
};

}  // namespace aoc::world
