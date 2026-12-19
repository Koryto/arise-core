#pragma once
// A node's buildings and its Landscape_Platforms level instance: which
// NodeAssetSets a `CityNodeRecord`'s own layout places, at a given level,
// culture, season and (through `PlotRuntimeState`) construction state
// (docs/node-layout-wire.md, "Selection rule"). The rule is
// `S/nlr-rule/nlr_rule.py` verbatim, reproduced exactly against all 8
// retail lists this repo has a capture of (test_node_layout_catalog.cpp);
// this class only reads design/{node-layouts,node-asset-sets,
// node-asset-definitions,building-node-asset-sets,zois,expansions,buildings,service-building-plots,
// resource-costs,commodity-defs,biome-recipe-modifications}.json, so a build of
// `NodeLayoutItem`s costs nothing more than a handful of map lookups.
#include "features/nodes/wire/node_layout_codec.h"
#include "world/city_node_catalog.h"
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace aoc::world {

// A plot's current state, the one piece of this rule the design data alone
// never answers (docs/node-layout-wire.md, "no plot runtime state exists
// yet"): a building at a construction state, or an expansion that has
// replaced the plot's normal building entirely (nlr_rule.py `build()`,
// the `st[0] == 'expansion'` branch). Left at its default for a plot
// `items()` is not told about, the rule falls back to that plot's own
// design-time default (`default_plot_state()`).
struct PlotRuntimeState {
    enum class Kind { Building, Expansion };
    Kind kind = Kind::Building;
    // Kind::Building: a BuildingRecord guid (design/buildings.json) and its
    // BuildingState, 1 (Construction) through 7 (Demolition).
    // Kind::Expansion: an ExpansionRecord guid (design/expansions.json) and
    // which of its two BNAS lists to read: 1 (construction) while the
    // expansion is still in progress, 2 (operational) once it is finished
    // -- live-verified, `re-plot-state/verify2.py`'s own "in-progress
    // expansion shows its construction list" ablation
    // (protocol notes, "Rule extension").
    int64_t building_or_expansion = 0;
    uint8_t state = 2;
};

class NodeLayoutCatalog {
public:
    static NodeLayoutCatalog load(const std::filesystem::path& design_dir);

    // ZOIRecord.biome for the ZOIRecord whose city_node_id names `node_guid`,
    // or nullopt when none does -- a biome this server cannot resolve is
    // absent, not zero (docs/code-conventions.md, "Data").
    std::optional<uint8_t> biome(int64_t node_guid) const;

    // The rule, verbatim: `node`'s own layout's `props` (unconditional on
    // plot state) in declaration order, then each level-`level` plot's own
    // asset sets at its current (`plots`) or design-default state, in
    // `plots_per_node_level[level]`'s own order. Every item's ReplicationID
    // is left 0: retail's ids are a node's history, not its design data --
    // its lists run N+1..2N, Aithanahr's further (docs/node-layout-wire.md,
    // "The 8 retail lists, reproduced exactly") -- so NodeLayoutReplicators
    // hands them out (`apply_items`). An asset set, definition or biome
    // this catalog cannot resolve is invalid for that placement (the
    // placement is skipped, nothing else is) and warned about once per
    // catalog instance, not once per call (the .cpp logs it; this header
    // stays free of that dependency, the same reasoning leveling_types.h
    // gives for its own CertificationOverrideResult).
    std::vector<protocol::emit::NodeLayoutItem> items(
        const CityNodeRecord& node, uint8_t level, uint8_t culture, uint8_t season,
        const std::map<int64_t, PlotRuntimeState>& plots = {}) const;

    // A plot's design-time default -- always `Kind::Building`, since nothing
    // is mid-expansion until a mayor starts one (`NodePlots::runtime_states`,
    // protocol notes "Plot model"). Public: `NodePlots` needs
    // it for every plot `overview()` reports with no stored row.
    PlotRuntimeState default_plot_state(int64_t plot_guid) const;

    // design/service-building-plots.json, one record: its name
    // ("Plot_18_Service", what `!plot`'s grammar and a log line name it by)
    // alongside the fields `default_plot_state()` already reads. Null for an
    // unknown guid.
    struct ServiceBuildingPlot {
        std::string name;
        std::vector<int64_t> buildings;
        std::optional<int64_t> empty_building;
        bool pre_construct = false;
        uint8_t starting_state = 0;
    };
    const ServiceBuildingPlot* plot(int64_t plot_guid) const;

    // Every plot guid `node`'s own layout places at `level`, in
    // `plots_per_node_level[level]`'s own order -- the same order `items()`
    // walks, and what `NodePlots::handle_rpc`/`overview` check a plot
    // against ("the plot in plots(node, level)").
    std::vector<int64_t> plots(const CityNodeRecord& node, uint8_t level) const;

    // The level of `node`'s layout whose plots stand while the node is at
    // `level`: `level` itself where the layout places plots there, else the
    // highest level below it that it does, else `level`. A layout drawn for
    // one level only (the Anvils starting villages and the artisan outposts,
    // `plots_per_node_level` {"0"}) keeps its plots and their population when
    // config/nodes.json's minimum_level lifts the node to Crossroads; a
    // settlement's layout, which places nothing below its first level, stays
    // empty there as before. The level the node holds is not changed.
    uint8_t placed_level(const CityNodeRecord& node, uint8_t level) const;

    // design/buildings.json, one record: everything a purchase or a
    // demolition needs beyond the asset placement `items()` already reads
    // `asset_set` for. `expansion_tree` is 0 for a building with no
    // expansions (`ServiceBuilding_..._EXP_*` empty).
    struct BuildingRecord {
        std::string name, display_name;
        std::optional<int64_t> asset_set;   // asset_set_id -- a BuildingNodeAssetSetsRecord guid
        int64_t construction_ms = 0;        // construction_phase_duration
        int64_t demolition_ms = 0;          // demolition_phase_duration
        int64_t expansion_tree = 0;         // expansion_skill_tree_id
        // node_construction_cost_id -- FBuildingRecordBase::NodeConstructionCostId
        // (client type layout, +0x158,
        // an FResourceCostId), a reference into `resource_cost()` below.
        // nullopt for a building 751 never prices (most of buildings.json's
        // 71 records; only 14 carry one, protocol notes
        // "Costs").
        std::optional<int64_t> node_construction_cost;
        // player_construction_cost_id -- FBuildingRecordBase::PlayerConstructionCostId,
        // a `resource_cost()` reference: the crate totals players contribute
        // while the building is UnderConstruction (protocol notes,
        // "Construction contributions"). nullopt for a building without one.
        std::optional<int64_t> player_construction_cost;
        bool can_construction_time_out = true;  // FBuildingRecordBase::CanConstructionTimeOut
        // maintenance_cost_id -- FBuildingRecordBase::MaintenanceCostId (client type layout,
        // +0x228, an FResourceCostId), a `resource_cost()` reference: what the building costs its node each maintenance period
        // (features/nodes/data/node_maintenance.h). nullopt for the 57 of 71 buildings without one.
        std::optional<int64_t> maintenance_cost;
        // completion_node_experience -- the node experience a finished building gives its node: the Public Works projects'
        // 100,000 / 1,000,000 / 5,000,000 (design/buildings.json; protocol notes "Node experience"); 0 for the rest.
        int64_t completion_node_experience = 0;
        // node_modifications_ids -- FBuildingRecordBase's own list of
        // NodeModificationRecord guids (design/buildings.json's own
        // `node_modifications`), a station actor's own
        // `StationModifications` handle (docs/plot-actors.md, "RE finding
        // B"). Empty for a building with none, same as every other
        // optional-array field this catalog reads.
        std::vector<int64_t> node_modifications;
        // service_building_type -- FBuildingRecordBase::ServiceBuildingType
        // (client type layout, +0xC9,
        // EServiceBuildingType :9755). `kArtisan` (1) marks the Artisan buildings.
        // Among what Verra's service plots offer they are the eight a mayor buys
        // whose operational population stands the Journeyman crafting and
        // processing stations (Smithy, Laboratory, Textile Mill, Hideworks,
        // Stoneworks, Woodshop, Cookhouse, Agricultural Supply): what
        // `!nodebuild ... stations` stands. Eighteen records carry the type; the
        // other ten (Academy landmarks, Novice Artisanship Stations) are on no
        // free plot of any Verra node. 0 when absent.
        uint8_t service_building_type = 0;
        static constexpr uint8_t kArtisan = 1;
    };
    const BuildingRecord* building(int64_t building_guid) const;

    // Whether `building`'s benches list `biome`'s own gear (an EBiomeType): the building carries one of the
    // NodeModifications (`node_modifications`) that the recipes gated on that biome also ask for, which only a bench
    // carrying it on StationModifications (handle 24) lists. design/biome-recipe-modifications.json, from CacheDB t73 by
    // design generator: in every biome of Verra the Smithy, Hideworks, Stoneworks,
    // Woodshop and Laboratory, and the Textile Mill outside the Tropics; never the Agricultural Supply or the Cookhouse.
    // `!nodebuild ... stations` stands these first where too few plots are free (NodePlotCommands::build_stations).
    // False for every building when the file is missing or malformed (one warning).
    bool lists_biome_recipes(int64_t building_guid, uint8_t biome) const;
    // The same for any biome. Of the eight Artisan buildings false only for the Agricultural Supply and the Cookhouse,
    // whose processing benches list no biome's gear anywhere: they give way first where the node's own gear needs a plot.
    bool lists_biome_recipes(int64_t building_guid) const;

    // The plot's own placement transform at `level` -- the same one
    // `items()` walks `plots_per_node_level[level]` for, looked up by plot
    // guid instead of iterated in order. `nullopt` when `node`'s layout has
    // no plot named `plot` at `level` (a plot only some levels place, or an
    // unknown plot guid) -- `PlotPopulationCatalog::spawns` treats that the
    // same as `state.kind != Operational`: nothing to compose, nothing
    // spawns (docs/plot-actors.md, "The data chain").
    std::optional<std::array<double, 9>> plot_transform(const CityNodeRecord& node, uint8_t level,
                                                          int64_t plot) const;

    // design/resource-costs.json, one record (CacheDB table 252,
    // FResourceCostRecordBase): what `purchase_building` charges
    // (protocol notes, "Costs"). `copper` is
    // FResourceCostRecordBase::CopperCost (structs.hpp:28270, int32);
    // `items` is one (item guid, quantity) pair per FServiceBuildingCostEntry
    // (structs.hpp:28256-28263) -- always exactly one item per entry among
    // the 14 records a real building references, but a record where any
    // entry names more than one item is not loaded at all (`load()` below),
    // so a building that happened to reference one refuses the purchase
    // outright rather than being handed out for whatever single item the
    // code guessed.
    struct ResourceCost {
        int32_t copper = 0;
        std::vector<std::pair<int64_t, int32_t>> items;  // item guid -> quantity
    };
    const ResourceCost* resource_cost(int64_t guid) const;

    // design/commodity-defs.json, one record (CacheDB table 62,
    // FCommodityDefRecordBase): the wire's own NodeInventoryEntry::
    // commodity_def (features/nodes/wire/node_inventory_codec.h) names one of
    // these. `produced_item` is FCommodityDefRecordBase::CommodityProducedId
    // (structs.hpp:34607, +0x40) -- the item a node's inventory actually
    // counts (world::NodeInventory); nullopt for the one record with none
    // (Test_Kyle_CommodityDef1). Two different defs can name the same
    // produced item and so always carry the same quantity
    // (protocol notes, "Retail stores this inventory per
    // item, not per CommodityDef").
    struct CommodityDef {
        std::string name;
        std::optional<int64_t> produced_item;
    };
    // Every CommodityDef this catalog knows, guid keyed (ascending order,
    // the same order retail's own 256 reply lists entries in) --
    // NodePlots::inventory_reply's own walk needs every one of them, not
    // only the ones a node happens to hold.
    const std::map<int64_t, CommodityDef>& commodity_defs() const { return commodity_defs_; }

    // design/expansions.json, one record.
    struct ExpansionRecord {
        std::string name;                         // "Construction_Active_Smithy_EXP_2B_Armorsmithing"
        std::optional<int64_t> first_asset_set;  // expansion_asset_sets[0].id -- a BNAS guid
        bool replace_building = false;            // expansion_asset_sets[0].replace_building
        int64_t player_construction_ms = 0;       // player_construction_phase_duration
        // post_initiation_player_construction_cost_id -- FExpansionRecordBase::
        // PostInitiationPlayerConstructionCostId, a `resource_cost()` reference:
        // the crate totals contributed during xstate 4. nullopt for none.
        std::optional<int64_t> player_construction_cost;
        // added_maintenance_id -- FExpansionRecordBase::AddedMaintenanceId (client type layout, +0x1B8, an
        // FResourceCostId), a `resource_cost()` reference: what a finished expansion adds to its building's maintenance. nullopt
        // for the 64 of 263 expansions without one.
        std::optional<int64_t> added_maintenance;
    };
    const ExpansionRecord* expansion(int64_t expansion_guid) const;

    // Every ExpansionRecord this catalog knows, guid keyed -- `NodePlots::
    // find_expansion_by_name`'s own lookup (a GM/test override, unrestricted
    // by building) needs every one of them, not only the ones a skill
    // tree's own ranks happen to name.
    const std::map<int64_t, ExpansionRecord>& expansions() const { return expansions_; }

    // One actor an asset definition's instance list asks the server to open
    // (instance type 0 ENodeAssetVariantType::None or 64 MasterLight, `_C`
    // class paths only; design/node-asset-definitions.json `actors`,
    // design generator). `kind` is "scaffold", "light" or
    // "unsupported" (protocol notes, "Building states and
    // their actors"). `transform` is rotation.xyz, translation.xyz,
    // scale.xyz in the definition's own frame.
    struct DefinitionActor {
        std::string class_path;
        int type = 0;
        std::string kind;
        std::array<double, 9> transform{};
        uint64_t package_id = 0;
        uint64_t cdo_id = 0;
        bool torch_default = false;
    };

    // Which definition `items()` picked for `asset_set` (an item's own
    // `asset_set`) under the same validity rule: {index inside the set, the
    // definition's guid}. nullopt when none is valid.
    std::optional<std::pair<size_t, int64_t>> chosen_definition(const CityNodeRecord& node, uint8_t level,
                                                                uint8_t culture, uint8_t season,
                                                                int64_t asset_set) const;

    // `definition`'s actors in declaration order; null for an unknown guid.
    const std::vector<DefinitionActor>* definition_actors(int64_t definition) const;

private:
    struct Prop {
        std::optional<int64_t> asset_set;
        std::array<double, 9> transform{};
    };
    struct PlotPlacement {
        std::optional<int64_t> plot;
        std::array<double, 9> transform{};
    };
    struct Layout {
        std::vector<Prop> props;
        std::map<int, std::vector<PlotPlacement>> plots_per_level;
    };
    struct AssetDefinition {
        int32_t level_minimum = 0, level_maximum = 0;
        bool all_biomes = false;
        std::vector<uint8_t> valid_biomes, valid_cultures, valid_node_types, valid_seasons;
        std::vector<DefinitionActor> actors;
    };
    static constexpr size_t kBuildingStates = 7; // construction..demolition, BuildingState 1..7
    struct BuildingNodeAssetSets {
        std::array<std::vector<int64_t>, kBuildingStates> by_state;
    };

    std::optional<size_t> valid_definition(int64_t asset_set_guid, uint8_t level, uint8_t culture,
                                           uint8_t node_type, uint8_t season, uint8_t biome) const;
    bool set_valid(int64_t asset_set_guid, uint8_t level, uint8_t culture, uint8_t node_type,
                   uint8_t season, uint8_t biome) const {
        return valid_definition(asset_set_guid, level, culture, node_type, season, biome).has_value();
    }
    bool definition_valid(const AssetDefinition& def, uint8_t level, uint8_t culture, uint8_t node_type,
                          uint8_t season, uint8_t biome) const;
    void warn_once(int64_t guid, const char* what) const;

    std::map<int64_t, Layout> layouts_;
    std::map<int64_t, std::vector<int64_t>> asset_sets_;       // NodeAssetSetRecord guid -> contained definition guids
    std::map<int64_t, AssetDefinition> definitions_;
    std::map<int64_t, BuildingNodeAssetSets> building_asset_sets_;
    std::map<int64_t, ExpansionRecord> expansions_;             // ExpansionRecord guid -> design/expansions.json
    std::map<int64_t, BuildingRecord> buildings_;               // BuildingRecord guid -> design/buildings.json
    std::map<int64_t, ServiceBuildingPlot> plots_by_guid_;      // design/service-building-plots.json
    std::map<int64_t, uint8_t> biome_by_node_;                  // ZOIRecord.city_node_id.guid -> biome
    std::map<int64_t, ResourceCost> resource_costs_;             // design/resource-costs.json (single-item rows only)
    std::map<int64_t, CommodityDef> commodity_defs_;             // design/commodity-defs.json
    std::map<uint8_t, std::set<int64_t>> biome_recipe_modifications_;  // design/biome-recipe-modifications.json

    mutable std::set<int64_t> warned_;
};
}
