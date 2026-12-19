#include "features/nodes/data/node_layout_catalog.h"
#include "items/biome.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <utility>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace aoc::world {
namespace {

using nlohmann::json;

int64_t guid_of(const std::string& hex) { return static_cast<int64_t>(std::stoull(hex, nullptr, 0)); }

// A `{guid, type, name}` object-id reference (or null): the guid, or nullopt.
std::optional<int64_t> id_ref(const json& node) {
    if (node.is_null()) return std::nullopt;
    const auto guid = node.value("guid", std::string{});
    if (guid.empty() || guid == "0x0") return std::nullopt;
    return guid_of(guid);
}

std::array<double, 9> transform_of(const json& node) {
    std::array<double, 9> out{};
    size_t i = 0;
    for (const char* key : {"rotation", "translation", "scale"}) {
        const auto& values = node.at(key);
        for (size_t axis = 0; axis < 3; ++axis) out[i++] = values.at(axis).get<double>();
    }
    return out;
}

std::vector<uint8_t> byte_list(const json& record, const char* key) {
    std::vector<uint8_t> out;
    for (const auto& v : record.value(key, json::array())) out.push_back(v.get<uint8_t>());
    return out;
}

// `record.value(key, std::string{})`, but safe against an explicit JSON
// `null` (9 of design/buildings.json's 71 `display_name` values) --
// `.value()` only falls back to its default when the key is absent, and
// throws `type_error.302` when it is present but the wrong type.
std::string text_or_empty(const json& record, const char* key) {
    const auto it = record.find(key);
    return it != record.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

// A plain hex-string reference (or null) -- design/commodity-defs.json's own
// `produced_item` shape, unlike `id_ref` above which reads a
// `{guid, type, name}` object (buildings.json's `node_construction_cost_id`,
// resource-costs.json's own `item_ids` entries).
std::optional<int64_t> hex_or_null(const json& node) {
    if (node.is_null()) return std::nullopt;
    return guid_of(node.get<std::string>());
}

json load_file(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open " + path.string());
    json doc;
    in >> doc;
    return doc;
}

// Like `load_file`, but a missing file is not fatal to the whole catalog --
// resource-costs.json/commodity-defs.json/biome-recipe-modifications.json are
// the three files `load()` added after its original eight (protocol notes
// "Costs"); every one of those eight still throws-and-aborts on absence
// (`load_file` above) because without any of them there is no layout left to
// place at all, but a deployment missing only the cost data should not also
// lose every node's own buildings and ground over it
// (net/design_library.h's `node_layouts()` serves an empty catalog on ANY
// exception from `load()`). One warning, then the caller's own map stays
// empty -- `resource_cost()` then answers nullptr for everything (751
// refuses "no resolvable cost"), `commodity_defs()` stays empty (256 lists no
// commodities) and `lists_biome_recipes()` is false for every building.
std::optional<json> load_file_if_present(const std::filesystem::path& path,
                                         const char* lost = "building costs and commodities unavailable") {
    std::ifstream in(path);
    if (!in) {
        spdlog::warn("[NodeLayoutCatalog] {} not found; {}", path.string(), lost);
        return std::nullopt;
    }
    json doc;
    in >> doc;
    return doc;
}

} // namespace

NodeLayoutCatalog NodeLayoutCatalog::load(const std::filesystem::path& design_dir) {
    NodeLayoutCatalog catalog;

    // Every `load_file(...)` below is bound to a named local before its
    // `"records"` array is iterated. nlohmann::json's `.at()`/`.items()`
    // return references or reference-holding proxies into the object they
    // were called on; chaining straight off `load_file(path).at("records")`
    // as the range-for's own init-expression looks ordinary and is not --
    // it read every file as zero records (once, silently) and segfaulted
    // (once, on the first nested `.items()`) before this fix.
    const auto layouts_doc = load_file(design_dir / "node-layouts.json");
    for (const auto& record : layouts_doc.at("records")) {
        Layout layout;
        for (const auto& prop : record.value("props", json::array()))
            layout.props.push_back({id_ref(prop.at("asset_set")), transform_of(prop.at("transform"))});
        const auto plots_per_level = record.value("plots_per_node_level", json::object());
        for (const auto& [level_str, plots] : plots_per_level.items()) {
            std::vector<PlotPlacement> placements;
            for (const auto& plot : plots)
                placements.push_back({id_ref(plot.at("plot")), transform_of(plot.at("transform"))});
            layout.plots_per_level[std::stoi(level_str)] = std::move(placements);
        }
        catalog.layouts_[guid_of(record.at("guid").get<std::string>())] = std::move(layout);
    }

    const auto asset_sets_doc = load_file(design_dir / "node-asset-sets.json");
    for (const auto& record : asset_sets_doc.at("records")) {
        std::vector<int64_t> definitions;
        for (const auto& entry : record.value("contained_asset_definitions", json::array()))
            if (const auto id = id_ref(entry.at("asset"))) definitions.push_back(*id);
        catalog.asset_sets_[guid_of(record.at("guid").get<std::string>())] = std::move(definitions);
    }

    const auto definitions_doc = load_file(design_dir / "node-asset-definitions.json");
    for (const auto& record : definitions_doc.at("records")) {
        AssetDefinition def;
        def.level_minimum = record.value("node_level_minimum", 0);
        def.level_maximum = record.value("node_level_maximum", 0);
        def.all_biomes = record.value("all_biomes", false);
        def.valid_biomes = byte_list(record, "valid_biomes");
        def.valid_cultures = byte_list(record, "valid_cultures");
        def.valid_node_types = byte_list(record, "valid_node_types");
        def.valid_seasons = byte_list(record, "valid_seasons");
        for (const auto& a : record.value("actors", json::array())) {  // absent in a file from before `actors`
            const auto parse_u64 = [](const json& obj, const char* key) -> uint64_t {
                const auto it = obj.find(key);
                if (it == obj.end() || it->is_null()) return 0;
                if (it->is_number_unsigned()) return it->get<uint64_t>();
                const auto text = it->get<std::string>();
                return text.empty() ? 0 : std::stoull(text, nullptr, 0);
            };
            def.actors.push_back({a.at("class_path").get<std::string>(), a.at("type").get<int>(),
                                  a.at("kind").get<std::string>(), transform_of(a.at("transform")),
                                  parse_u64(a, "package_id"), parse_u64(a, "cdo_id"),
                                  a.value("torch_default", false)});
        }
        catalog.definitions_[guid_of(record.at("guid").get<std::string>())] = std::move(def);
    }

    static constexpr const char* kStateFields[NodeLayoutCatalog::kBuildingStates] = {
        "construction_asset_set_ids", "operational_asset_set_ids", "disarray_asset_set_ids",
        "damaged_asset_set_ids", "repairing_asset_set_ids", "destroyed_asset_set_ids", "demolition_asset_set_ids"};
    const auto bnas_doc = load_file(design_dir / "building-node-asset-sets.json");
    for (const auto& record : bnas_doc.at("records")) {
        BuildingNodeAssetSets sets;
        for (size_t state = 0; state < kBuildingStates; ++state)
            for (const auto& entry : record.value(kStateFields[state], json::array()))
                if (const auto id = id_ref(entry)) sets.by_state[state].push_back(*id);
        catalog.building_asset_sets_[guid_of(record.at("guid").get<std::string>())] = std::move(sets);
    }

    const auto expansions_doc = load_file(design_dir / "expansions.json");
    for (const auto& record : expansions_doc.at("records")) {
        NodeLayoutCatalog::ExpansionRecord expansion;
        expansion.name = text_or_empty(record, "name");
        expansion.player_construction_ms = record.value("player_construction_phase_duration", int64_t{0});
        expansion.player_construction_cost =
            id_ref(record.value("post_initiation_player_construction_cost_id", json()));
        expansion.added_maintenance = id_ref(record.value("added_maintenance_id", json()));
        // 64 of 263 records carry no asset set at all -- no Operational
        // asset the placement rule can ever reach (`items()`'s own
        // Kind::Expansion branch), but still a real expansion a rank can
        // name (protocol notes, "the construction-only
        // overlay" -- an in-progress one with no asset set falls back to
        // the building rule, a `NodePlots` choice, not this catalog's).
        const auto& sets = record.value("expansion_asset_sets", json::array());
        if (!sets.empty()) {
            expansion.first_asset_set = id_ref(sets.at(0).at("id"));
            expansion.replace_building = sets.at(0).value("replace_building", false);
        }
        catalog.expansions_[guid_of(record.at("guid").get<std::string>())] = std::move(expansion);
    }

    const auto zois_doc = load_file(design_dir / "zois.json");
    for (const auto& record : zois_doc.at("records")) {
        if (record.at("city_node_id").is_null()) continue;
        if (const auto node = id_ref(record.at("city_node_id")))
            catalog.biome_by_node_[*node] = record.at("biome").get<uint8_t>();
    }

    const auto buildings_doc = load_file(design_dir / "buildings.json");
    for (const auto& record : buildings_doc.at("records")) {
        NodeLayoutCatalog::BuildingRecord building;
        building.name = text_or_empty(record, "name");
        building.display_name = text_or_empty(record, "display_name");
        building.asset_set = id_ref(record.value("asset_set_id", json()));
        building.construction_ms = record.value("construction_phase_duration", int64_t{0});
        building.demolition_ms = record.value("demolition_phase_duration", int64_t{0});
        building.expansion_tree = id_ref(record.value("expansion_skill_tree_id", json())).value_or(0);
        building.node_construction_cost = id_ref(record.value("node_construction_cost_id", json()));
        building.player_construction_cost = id_ref(record.value("player_construction_cost_id", json()));
        building.can_construction_time_out = record.value("can_construction_time_out", true);
        building.maintenance_cost = id_ref(record.value("maintenance_cost_id", json()));
        building.completion_node_experience = record.value("completion_node_experience", int64_t{0});
        building.service_building_type = record.value("service_building_type", uint8_t{0});
        for (const auto& entry : record.value("node_modifications", json::array()))
            if (const auto id = id_ref(entry)) building.node_modifications.push_back(*id);
        catalog.buildings_[guid_of(record.at("guid").get<std::string>())] = std::move(building);
    }

    // design/resource-costs.json (CacheDB table 252, FResourceCostRecordBase,
    // structs.hpp:28267-28274): a record where any cost_entries[] element
    // names more than one item_ids guid is not loaded at all --
    // `resource_cost()` then returns nullptr for it, so a building that
    // happened to reference one refuses the purchase outright rather than
    // being handed out for whichever single item the code guessed
    // (protocol notes, "Costs"). True for none of the 14
    // records buildings.json actually references, but a blanket rule at
    // load time rather than a per-building special case. Missing entirely:
    // `resource_costs_` stays empty (`load_file_if_present` above), not
    // fatal to the rest of this catalog.
    if (const auto resource_costs_doc = load_file_if_present(design_dir / "resource-costs.json")) {
        for (const auto& record : resource_costs_doc->at("records")) {
            NodeLayoutCatalog::ResourceCost cost;
            cost.copper = record.value("copper_cost", int32_t{0});
            bool multi_item = false;
            for (const auto& entry : record.value("cost_entries", json::array())) {
                const auto& item_ids = entry.at("item_ids");
                if (item_ids.size() != 1) { multi_item = true; break; }
                const auto item = id_ref(item_ids.at(0));
                if (!item) { multi_item = true; break; }
                cost.items.emplace_back(*item, entry.value("quantity", int32_t{0}));
            }
            if (multi_item) continue;
            catalog.resource_costs_[guid_of(record.at("guid").get<std::string>())] = std::move(cost);
        }
    }

    // Missing entirely: `commodity_defs_` stays empty, not fatal (same as
    // resource-costs.json above) -- `inventory_reply()` then lists no
    // commodities for any node.
    if (const auto commodity_defs_doc = load_file_if_present(design_dir / "commodity-defs.json")) {
        for (const auto& record : commodity_defs_doc->at("records")) {
            NodeLayoutCatalog::CommodityDef def;
            def.name = text_or_empty(record, "name");
            def.produced_item = hex_or_null(record.value("produced_item", json()));
            catalog.commodity_defs_[guid_of(record.at("guid").get<std::string>())] = std::move(def);
        }
    }

    // Per EBiomeType by name, the NodeModifications its biome-gated recipes also ask for (`lists_biome_recipes()`).
    // Missing entirely: empty, not fatal (the same), and `!nodebuild ... stations` keeps the plots' own order. Malformed
    // (cut short, no "biomes", a key that is no guid): one warning and empty as well, all or nothing -- unlike the two
    // above, whose parse errors still throw, since this file only orders a GM command.
    const auto biome_path = design_dir / "biome-recipe-modifications.json";
    const char* const no_preference = "no building is preferred for its biome's own recipes";
    try {
        if (const auto biome_doc = load_file_if_present(biome_path, no_preference)) {
            for (const auto& [biome_name, mods] : biome_doc->at("biomes").items()) {
                const auto biome = aoc::items::biome_value(biome_name);
                if (!biome) {
                    spdlog::warn("[NodeLayoutCatalog] biome-recipe-modifications.json: {} is no EBiomeType; skipped",
                                 biome_name);
                    continue;
                }
                for (const auto& mod : mods.items()) catalog.biome_recipe_modifications_[*biome].insert(guid_of(mod.key()));
            }
        }
    } catch (const std::exception& ex) {
        catalog.biome_recipe_modifications_.clear();
        spdlog::warn("[NodeLayoutCatalog] {} unreadable ({}); {}", biome_path.string(), ex.what(), no_preference);
    }

    const auto plots_doc = load_file(design_dir / "service-building-plots.json");
    for (const auto& record : plots_doc.at("records")) {
        NodeLayoutCatalog::ServiceBuildingPlot plot;
        plot.name = text_or_empty(record, "name");
        for (const auto& b : record.value("buildings", json::array()))
            if (const auto id = id_ref(b)) plot.buildings.push_back(*id);
        plot.empty_building = id_ref(record.value("empty_building", json()));
        plot.pre_construct = record.value("pre_construct", false);
        plot.starting_state = record.value("starting_state", 0);
        catalog.plots_by_guid_[guid_of(record.at("guid").get<std::string>())] = std::move(plot);
    }

    return catalog;
}

std::optional<uint8_t> NodeLayoutCatalog::biome(int64_t node_guid) const {
    const auto it = biome_by_node_.find(node_guid);
    if (it == biome_by_node_.end()) {
        warn_once(node_guid, "ZOIRecord for node");
        return std::nullopt;
    }
    return it->second;
}

bool NodeLayoutCatalog::definition_valid(const AssetDefinition& def, uint8_t level, uint8_t culture,
                                        uint8_t node_type, uint8_t season, uint8_t biome) const {
    if (level < def.level_minimum || level > def.level_maximum) return false;
    if (!def.all_biomes &&
        std::find(def.valid_biomes.begin(), def.valid_biomes.end(), biome) == def.valid_biomes.end())
        return false;
    if (std::find(def.valid_cultures.begin(), def.valid_cultures.end(), culture) == def.valid_cultures.end())
        return false;
    if (std::find(def.valid_node_types.begin(), def.valid_node_types.end(), node_type) == def.valid_node_types.end())
        return false;
    return std::find(def.valid_seasons.begin(), def.valid_seasons.end(), season) != def.valid_seasons.end();
}

// The first valid definition of the set. The real client's pick among several
// valid ones (the records carry a weight) is not known; every set this repo
// has a capture of has exactly one valid definition.
std::optional<size_t> NodeLayoutCatalog::valid_definition(int64_t asset_set_guid, uint8_t level, uint8_t culture,
                                                          uint8_t node_type, uint8_t season, uint8_t biome) const {
    const auto set_it = asset_sets_.find(asset_set_guid);
    if (set_it == asset_sets_.end()) {
        warn_once(asset_set_guid, "NodeAssetSetRecord");
        return std::nullopt;
    }
    for (size_t i = 0; i < set_it->second.size(); ++i) {
        const auto definition_guid = set_it->second[i];
        const auto def_it = definitions_.find(definition_guid);
        if (def_it == definitions_.end()) {
            warn_once(definition_guid, "NodeAssetDefinitionRecord");
            continue;
        }
        if (definition_valid(def_it->second, level, culture, node_type, season, biome)) return i;
    }
    return std::nullopt;
}

std::optional<std::pair<size_t, int64_t>> NodeLayoutCatalog::chosen_definition(
    const CityNodeRecord& node, uint8_t level, uint8_t culture, uint8_t season, int64_t asset_set) const {
    if (!node.node_type) return std::nullopt;
    const auto index = valid_definition(asset_set, level, culture, *node.node_type, season,
                                        biome(node.guid).value_or(0xFF));  // 0xFF as in items()
    if (!index) return std::nullopt;
    return std::pair{*index, asset_sets_.at(asset_set)[*index]};
}

const std::vector<NodeLayoutCatalog::DefinitionActor>* NodeLayoutCatalog::definition_actors(
    int64_t definition) const {
    const auto it = definitions_.find(definition);
    return it == definitions_.end() ? nullptr : &it->second.actors;
}

PlotRuntimeState NodeLayoutCatalog::default_plot_state(int64_t plot_guid) const {
    const auto it = plots_by_guid_.find(plot_guid);
    if (it == plots_by_guid_.end()) {
        warn_once(plot_guid, "ServiceBuildingPlotRecord");
        return PlotRuntimeState{PlotRuntimeState::Kind::Building, 0, 0};
    }
    const auto& plot = it->second;
    // default_plot_state(): the plot's sole building if it is pre-construct
    // and has exactly one candidate, else its empty building; either way,
    // falling back to the sole candidate if that left nothing (nlr_rule.py).
    std::optional<int64_t> building;
    if (plot.pre_construct && plot.buildings.size() == 1) building = plot.buildings.front();
    else building = plot.empty_building;
    if (!building && plot.buildings.size() == 1) building = plot.buildings.front();
    return PlotRuntimeState{PlotRuntimeState::Kind::Building, building.value_or(0), plot.starting_state};
}

const NodeLayoutCatalog::ServiceBuildingPlot* NodeLayoutCatalog::plot(int64_t plot_guid) const {
    const auto it = plots_by_guid_.find(plot_guid);
    return it == plots_by_guid_.end() ? nullptr : &it->second;
}

std::vector<int64_t> NodeLayoutCatalog::plots(const CityNodeRecord& node, uint8_t level) const {
    std::vector<int64_t> out;
    const auto layout_it = layouts_.find(node.layout);
    if (layout_it == layouts_.end()) return out;
    const auto level_it = layout_it->second.plots_per_level.find(level);
    if (level_it == layout_it->second.plots_per_level.end()) return out;
    for (const auto& placement : level_it->second)
        if (placement.plot) out.push_back(*placement.plot);
    return out;
}

uint8_t NodeLayoutCatalog::placed_level(const CityNodeRecord& node, uint8_t level) const {
    const auto layout_it = layouts_.find(node.layout);
    if (layout_it == layouts_.end()) return level;
    const auto& per_level = layout_it->second.plots_per_level;
    auto it = per_level.upper_bound(level);  // the first level above `level`
    if (it == per_level.begin()) return level;
    --it;  // the highest level at or below `level` the layout places plots at
    return static_cast<uint8_t>(it->first);
}

const NodeLayoutCatalog::BuildingRecord* NodeLayoutCatalog::building(int64_t building_guid) const {
    const auto it = buildings_.find(building_guid);
    return it == buildings_.end() ? nullptr : &it->second;
}

bool NodeLayoutCatalog::lists_biome_recipes(int64_t building_guid, uint8_t biome) const {
    const auto mods = biome_recipe_modifications_.find(biome);
    const auto* record = building(building_guid);
    if (mods == biome_recipe_modifications_.end() || !record) return false;
    return std::any_of(record->node_modifications.begin(), record->node_modifications.end(),
                       [&](int64_t mod) { return mods->second.count(mod) != 0; });
}

bool NodeLayoutCatalog::lists_biome_recipes(int64_t building_guid) const {
    return std::any_of(biome_recipe_modifications_.begin(), biome_recipe_modifications_.end(),
                       [&](const auto& biome) { return lists_biome_recipes(building_guid, biome.first); });
}

std::optional<std::array<double, 9>> NodeLayoutCatalog::plot_transform(const CityNodeRecord& node, uint8_t level,
                                                                        int64_t plot) const {
    const auto layout_it = layouts_.find(node.layout);
    if (layout_it == layouts_.end()) return std::nullopt;
    const auto level_it = layout_it->second.plots_per_level.find(level);
    if (level_it == layout_it->second.plots_per_level.end()) return std::nullopt;
    for (const auto& placement : level_it->second)
        if (placement.plot && *placement.plot == plot) return placement.transform;
    return std::nullopt;
}

const NodeLayoutCatalog::ExpansionRecord* NodeLayoutCatalog::expansion(int64_t expansion_guid) const {
    const auto it = expansions_.find(expansion_guid);
    return it == expansions_.end() ? nullptr : &it->second;
}

const NodeLayoutCatalog::ResourceCost* NodeLayoutCatalog::resource_cost(int64_t guid) const {
    const auto it = resource_costs_.find(guid);
    return it == resource_costs_.end() ? nullptr : &it->second;
}

void NodeLayoutCatalog::warn_once(int64_t guid, const char* what) const {
    if (warned_.insert(guid).second)
        spdlog::warn("[NodeLayoutCatalog] unknown {} {:#x}", what, static_cast<uint64_t>(guid));
}

std::vector<protocol::emit::NodeLayoutItem> NodeLayoutCatalog::items(
    const CityNodeRecord& node, uint8_t level, uint8_t culture, uint8_t season,
    const std::map<int64_t, PlotRuntimeState>& plots) const {
    std::vector<protocol::emit::NodeLayoutItem> out;
    if (!node.node_type) {
        warn_once(node.guid, "node_type");
        return out;
    }
    const uint8_t node_type = *node.node_type;
    const auto node_biome = biome(node.guid);
    // A definition with all_biomes=true never needs this; one that does and
    // finds no biome here simply never matches (definition_valid's own
    // check), so an unresolved biome does not blank out an all_biomes node.
    const uint8_t biome_value = node_biome.value_or(0xFF);

    const auto layout_it = layouts_.find(node.layout);
    if (layout_it == layouts_.end()) {
        if (node.layout != 0) warn_once(node.layout, "LayoutRecord");
        return out;
    }
    const auto& layout = layout_it->second;

    auto emit = [&](int64_t owner, int32_t secondary, int32_t array_index, int64_t asset_set,
                    const std::array<double, 9>& transform) {
        protocol::emit::NodeLayoutItem item;
        item.owner = owner;
        item.secondary = secondary;
        item.array_index = array_index;
        item.asset_set = asset_set;
        item.transform = transform;
        out.push_back(item);
    };

    for (size_t i = 0; i < layout.props.size(); ++i) {
        const auto& prop = layout.props[i];
        if (!prop.asset_set) continue;
        if (set_valid(*prop.asset_set, level, culture, node_type, season, biome_value))
            emit(node.guid, 0, static_cast<int32_t>(i), *prop.asset_set, prop.transform);
    }

    const auto level_it = layout.plots_per_level.find(level);
    if (level_it == layout.plots_per_level.end()) return out;
    for (const auto& placement : level_it->second) {
        if (!placement.plot) continue;
        const int64_t plot_guid = *placement.plot;
        const auto state_it = plots.find(plot_guid);
        const PlotRuntimeState state = state_it != plots.end() ? state_it->second : default_plot_state(plot_guid);

        int64_t owner, building_node_asset_set;
        int32_t secondary;
        uint8_t building_state;
        if (state.kind == PlotRuntimeState::Kind::Expansion) {
            const auto exp_it = expansions_.find(state.building_or_expansion);
            if (exp_it == expansions_.end() || !exp_it->second.first_asset_set) {
                warn_once(state.building_or_expansion, "ExpansionRecord with an asset set");
                continue;
            }
            owner = state.building_or_expansion;
            secondary = static_cast<int32_t>(static_cast<uint32_t>(plot_guid & 0xFFFFFFFFu));
            building_node_asset_set = *exp_it->second.first_asset_set;
            // 1 = BNAS construction list (in progress), 2 = operational
            // (finished) -- `state.state` is `PlotRuntimeState::runtime_
            // states()`'s own choice, live-verified against the mayor3/
            // wood1008 captures (protocol notes, "Rule
            // extension").
            building_state = state.state;
        } else {
            if (state.building_or_expansion == 0) continue; // no building at all: nothing to place
            const auto building_it = buildings_.find(state.building_or_expansion);
            if (building_it == buildings_.end() || !building_it->second.asset_set)
                continue; // a building with no asset_set_id is a normal, designed case, not an unknown one
            owner = plot_guid;
            secondary = state.state;
            building_node_asset_set = *building_it->second.asset_set;
            building_state = state.state;
        }
        if (building_state < 1 || building_state > kBuildingStates) {
            warn_once(building_node_asset_set, "BuildingState out of range for");
            continue;
        }
        const auto bnas_it = building_asset_sets_.find(building_node_asset_set);
        if (bnas_it == building_asset_sets_.end()) {
            warn_once(building_node_asset_set, "BuildingNodeAssetSetsRecord");
            continue;
        }
        const auto& candidates = bnas_it->second.by_state[building_state - 1];
        for (size_t j = 0; j < candidates.size(); ++j)
            if (set_valid(candidates[j], level, culture, node_type, season, biome_value))
                emit(owner, secondary, static_cast<int32_t>(j), candidates[j], placement.transform);
    }
    return out;
}
}
