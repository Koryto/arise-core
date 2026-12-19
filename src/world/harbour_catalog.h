#pragma once
// The ten harbours as the design data has them (docs/harbours.md):
// design/harbours.json, written by design generator from the
// CL439850 client's CacheDB.
//
// What it holds:
// * the harbours -- Breezewater Bay, Eastern and Western Anvils, Jundark South
//   and West, Sandsquall Eastern and River, Eastern Harbor, Southern Harbor and
//   the Turquoise Sea Trading Post -- each with its node record, its layout and
//   its economic region;
// * the eleven ICDs their NPCs carry (t155), every input with its PID, icon,
//   FailMessage and what it does here;
// * the 131 NPCs (13 at each Layout_Harbor_A harbour, 14 at the Trading Post),
//   each by the population row it stands as (config/monsters/populations/
//   harbours.json), with its role, spawn record, asset, ICD and dialogue root;
// * the ten Harbor Commodity Stations;
// * the harbour crate trade (H6, INFERRED end to end, every number from
//   CacheDB): the recipes each station packs, what they take, the 80 Glint
//   fee (what a crate pays is src/features/commodity_crates/, design/commodity-crates.json);
// * the dialogue roots the NPCs open and the action responses their choices
//   fire.
// Its "vendor_catalog" section is design/vendors.json's own schema and is read
// by world/vendor_catalog.h, merged into the VendorCatalog at load
// (net/design_library.cpp): the 31 harbour vendors' stores go through
// vendors.inl like every other vendor's.
//
// `HarbourSettings` is config/harbours.json: every switch of the parts retail
// never showed (docs/harbours.md 4.3).
#include "protocol/emit/npc_interaction.h"
#include "world/crate_recipe.h"
#include "world/npc.h"
#include "world/trade_catalog.h"
#include "world/vendor_interactable.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

/// What one of a harbour ICD's inputs does here.
enum class HarbourInputAction {
    Dialogue,               // OpenDialogueV2
    OpenVendor,             // a store (the lures, the commodity vendors' certificates)
    HarbourCrateSale,       // Sell Crate at a Harbor Commodity or Smugglers vendor (8.3)
    SportfishCrateSale,     // the Sportfishing Vendor's "Fishing Crate Vendor" (the sport lane's)
    ConstructionCrateSale,  // the Construction Crate Vendor's (not on this server)
    Unknown,                // the Requisition Agent's buy-order window (OpenBuyOrderFulfillmentWindow)
};

inline std::string_view harbour_input_action_name(HarbourInputAction action) {
    switch (action) {
    case HarbourInputAction::Dialogue: return "Dialogue";
    case HarbourInputAction::OpenVendor: return "Open Vendor";
    case HarbourInputAction::HarbourCrateSale: return "Sell Crate";
    case HarbourInputAction::SportfishCrateSale: return "Fishing Crate Vendor";
    case HarbourInputAction::ConstructionCrateSale: return "Sell Construction Crate";
    case HarbourInputAction::Unknown: break;
    }
    return "the buy-order window";
}

inline std::optional<HarbourInputAction> harbour_input_action_named(std::string_view does) {
    if (does == "dialogue") return HarbourInputAction::Dialogue;
    if (does == "open_vendor") return HarbourInputAction::OpenVendor;
    if (does == "harbour_crate_sale") return HarbourInputAction::HarbourCrateSale;
    if (does == "sportfish_crate_sale") return HarbourInputAction::SportfishCrateSale;
    if (does == "construction_crate_sale") return HarbourInputAction::ConstructionCrateSale;
    if (does == "unknown") return HarbourInputAction::Unknown;
    return std::nullopt;
}

/// An input's FailMessage (h14 leaf 25, an FText): what the client says when
/// the input's predicate fails. CacheDB keeps the source string; the namespace
/// and key are retail's (Corsair docking pkt232, pkt131).
struct HarbourFailMessage {
    std::string source, text_namespace, key;
};

struct HarbourInput {
    uint16_t zone = 0;  // the input's index: the ZoneID a 78 carries (none sent: 0)
    uint64_t pid = 0;   // its PlayerInteractDefinition, h14[zone]
    std::string name;
    HarbourInputAction action = HarbourInputAction::Unknown;
    /// The icon, split as h14 sends it, and whether the ICD keeps it in
    /// PointSpecificChannelAnimation (leaves 9/10, the Harbor Commodity
    /// Vendor's Sell Crate) rather than DisplayIcon (1/2).
    std::string icon_package, icon_asset;
    bool icon_channel_animation = false;
    std::optional<HarbourFailMessage> fail_message;
    std::string mounted_interaction_mode;
    bool sale() const {
        return action == HarbourInputAction::HarbourCrateSale || action == HarbourInputAction::SportfishCrateSale ||
               action == HarbourInputAction::ConstructionCrateSale;
    }
};

struct HarbourIcd {
    uint64_t id = 0;
    std::string name;
    std::string display_name;
    double interact_radius_cm = 200;
    double interact_tolerance_cm = 100;
    double discovery_distance_cm = 200;
    std::vector<HarbourInput> inputs;
    /// How far a 78 is taken from: the radius and the tolerance (200 + 30 for
    /// the Harbor Master, 400 + 50 for the warehouse staff).
    double reach_cm() const { return interact_radius_cm + interact_tolerance_cm; }
    const HarbourInput* input(uint16_t zone) const {
        for (const auto& input : inputs)
            if (input.zone == zone) return &input;
        return nullptr;
    }
};

struct Harbour {
    std::string key;           // western_anvils
    std::string display_name;  // Western Anvils Harbor
    uint64_t node = 0;         // its node record (t57): what a crate packed here names as its origin
    std::string node_name;
    std::string layout;        // Layout_Harbor_A, Layout_Lawless_A_Harbor
    std::string region;        // RVR, ANV, JUN, SAN, TUR: its DT_EconomicRegions key
    std::array<double, 3> node_location_cm{};
    double node_yaw_deg = 0;
};

struct HarbourNpc {
    std::string key;            // western_anvils:harbor_master, western_anvils:storage_clerk:2
    std::string harbour;        // Harbour::key
    std::string role;           // harbor_master, caravan_master, ..., construction_crate_vendor
    std::string population_id;  // population:HARBOUR_western_anvils:1
    std::string name;           // Harbor Master
    int32_t level = 25;
    uint64_t spawn = 0;         // t230: InteractInfo's PopInstanceId
    std::string spawn_name;
    uint64_t asset = 0;         // t229: PopAssetId
    std::string class_path;
    std::array<double, 3> position_cm{};
    double yaw_deg = 0;
    std::string snapping;       // SnapToGround, ExactLocation
    std::string z_source;       // retail, or how it was inferred
    uint64_t icd = 0;
    std::string icd_name;
    uint64_t dialogue_root = 0;  // 0: none
    std::string dialogue_root_name;
    uint64_t store_vendor_def = 0, sale_vendor_def = 0;
    bool exact_location() const { return snapping == "ExactLocation"; }
};

struct HarbourStation {
    std::string harbour;
    std::string kind;           // commodity_harbor
    uint64_t spawn = 0;
    std::string spawn_name;
    uint64_t asset = 0;
    std::string class_path;
    std::array<double, 3> position_cm{};
    double yaw_deg = 0;
    std::string snapping, z_source;
    // The plot and building it stands on, by name ("Plot_01_Harbor_Caravansary",
    // "Harbor_Caravansary"); their record ids come from
    // design/service-building-plots.json (harbours.inl harbour_plot_ids).
    std::string plot, building;
};

/// One recipe a harbour's Commodity Station packs (t73): its certificate, the
/// crate, the three tag costs (12 ore, 12 plants and 5 animals of the
/// harbour's region, or of any region for the smugglers'), and its fee record.
struct HarbourRecipe : CrateRecipe {
    std::string harbour;
    uint64_t recipe_list = 0;
    std::string recipe_list_name;
    uint64_t fee_record = 0;
    std::string fee_record_name;
    double base_duration_s = 3.0;
    bool smuggler() const { return crate_tag == "Item.Crate.Commodity.Smugglers"; }
};

/// The harbour crate trade's numbers (docs/harbours.md 8.1).
struct HarbourCrateTrade {
    uint64_t payout_tier = 0;      // Seal_of_Design: the 266 a payout names
    uint64_t payout_currency = 0;  // VerdantFlux (t82), item-backed
    uint64_t payout_item = 0;      // Resource_Reagent_VerdantFlux: what is paid
    std::string payout_item_name;
    uint64_t fee_tier = 0;         // Certificate_Glint_CurrencyTier
    uint64_t fee = 80;
    // The Glint tiers the fee is paid in (Certificate_T1_Glint .. T6) are the loot catalog's (design/creature-loot.json
    // glint_tiers, items::GlintTier): the table a corpse pays out of. design/harbours.json still lists them as
    // `glint_items` and `glint_rate`; nothing reads those two keys.
    uint64_t station_def = 0, recipe_set = 0, station_interaction = 0;
    std::string station_class, station_window = "Crate Packing";
    double interact_radius_cm = 400, interact_tolerance_cm = 100;
    double reach_cm() const { return interact_radius_cm + interact_tolerance_cm; }
    std::vector<HarbourRecipe> recipes;
};

class HarbourCatalog {
public:
    static uint64_t record_id(const nlohmann::json& value) {
        const auto text = value.get<std::string>();
        size_t used = 0;
        const uint64_t id = std::stoull(text, &used, 0);
        if (used != text.size() || !id) throw std::runtime_error("not a record id: " + text);
        return id;
    }
    static uint64_t optional_id(const nlohmann::json& row, const char* key) {
        const auto it = row.find(key);
        return it == row.end() || it->is_null() ? 0 : record_id(*it);
    }
    static std::array<double, 3> position(const nlohmann::json& at, const std::string& who) {
        std::array<double, 3> out{};
        for (size_t i = 0; i < 3; ++i) {
            out[i] = at.at(i).get<double>();
            if (!std::isfinite(out[i]) || std::abs(out[i]) > 10000000.0)
                throw std::runtime_error(who + ": stands inside the world");
        }
        return out;
    }
    /// "/Game/UI/Icons/.../TUI_Icon_X.TUI_Icon_X" as h14 sends it: package and asset.
    static std::pair<std::string, std::string> icon_parts(const std::string& icon) {
        const auto dot = icon.rfind('.');
        if (dot == std::string::npos || !dot || dot + 1 == icon.size())
            throw std::runtime_error("an input's icon is /Game/<package>.<asset>: " + icon);
        return {icon.substr(0, dot), icon.substr(dot + 1)};
    }

    static HarbourCatalog from_json(const nlohmann::json& document) {
        HarbourCatalog catalog;
        std::set<std::string> keys;
        for (const auto& row : document.at("harbours")) {
            Harbour h;
            h.key = row.at("key").get<std::string>();
            if (h.key.empty() || !keys.insert(h.key).second) throw std::runtime_error("harbour keys are unique");
            h.display_name = row.at("display_name").get<std::string>();
            h.node = record_id(row.at("node"));
            h.node_name = row.value("node_name", std::string{});
            h.layout = row.value("layout", std::string{});
            h.region = row.value("region", std::string{});
            h.node_location_cm = position(row.at("node_location_cm"), h.key);
            h.node_yaw_deg = row.value("node_yaw_deg", 0.0);
            catalog.harbours_.push_back(std::move(h));
        }
        for (const auto& row : document.at("icds")) {
            HarbourIcd icd;
            icd.id = record_id(row.at("id"));
            icd.name = row.value("name", std::string{});
            icd.display_name = row.value("display_name", std::string{});
            icd.interact_radius_cm = row.at("interact_radius_cm").get<double>();
            icd.interact_tolerance_cm = row.at("interact_tolerance_cm").get<double>();
            icd.discovery_distance_cm = row.value("discovery_distance_cm", 200.0);
            if (!(icd.interact_radius_cm > 0) || !(icd.interact_tolerance_cm >= 0))
                throw std::runtime_error(icd.name + ": its reach is positive");
            std::set<uint16_t> zones;
            for (const auto& entry : row.at("inputs")) {
                HarbourInput input;
                const int zone = entry.at("zone").get<int>();
                if (zone < 0 || zone > 3 || !zones.insert(static_cast<uint16_t>(zone)).second)
                    throw std::runtime_error(icd.name + ": four inputs at most, each index once");
                input.zone = static_cast<uint16_t>(zone);
                input.pid = record_id(entry.at("pid"));
                input.name = entry.value("name", std::string{});
                const auto action = harbour_input_action_named(entry.value("does", std::string{}));
                if (!action) throw std::runtime_error(icd.name + ": an input does what this server does not know");
                input.action = *action;
                if (const auto icon = entry.value("icon", std::string{}); !icon.empty()) {
                    std::tie(input.icon_package, input.icon_asset) = icon_parts(icon);
                    input.icon_channel_animation = entry.value("icon_slot", std::string{}) == "channel_animation";
                }
                if (entry.contains("fail_message")) {
                    const auto& fail = entry.at("fail_message");
                    input.fail_message = HarbourFailMessage{fail.value("source", std::string{}),
                                                            fail.value("namespace", std::string{}),
                                                            fail.value("key", std::string{})};
                }
                input.mounted_interaction_mode = entry.value("mounted_interaction_mode", std::string{});
                icd.inputs.push_back(std::move(input));
            }
            if (icd.inputs.empty()) throw std::runtime_error(icd.name + ": an ICD with no input");
            if (!catalog.icds_.emplace(icd.id, std::move(icd)).second)
                throw std::runtime_error("an ICD is listed once");
        }
        std::set<std::string> ids;
        for (const auto& row : document.at("npcs")) {
            HarbourNpc npc;
            npc.population_id = row.at("population_id").get<std::string>();
            if (npc.population_id.rfind("population:", 0) != 0 || !ids.insert(npc.population_id).second)
                throw std::runtime_error("an NPC stands as one population row of its own: " + npc.population_id);
            npc.key = row.at("key").get<std::string>();
            npc.harbour = row.at("harbour").get<std::string>();
            if (!catalog.harbour(npc.harbour)) throw std::runtime_error(npc.population_id + ": no harbour " + npc.harbour);
            npc.role = row.at("role").get<std::string>();
            npc.name = row.at("name").get<std::string>();
            npc.level = row.value("level", 25);
            npc.spawn = record_id(row.at("spawn"));
            npc.spawn_name = row.value("spawn_name", std::string{});
            npc.asset = record_id(row.at("asset"));
            npc.class_path = row.value("class_path", std::string{});
            npc.position_cm = position(row.at("position_cm"), npc.population_id);
            npc.yaw_deg = row.value("yaw_deg", 0.0);
            npc.snapping = row.value("snapping", std::string{});
            npc.z_source = row.value("z_source", std::string{});
            npc.icd = record_id(row.at("icd"));
            if (!catalog.icd(npc.icd)) throw std::runtime_error(npc.population_id + ": an ICD the file does not list");
            npc.icd_name = row.value("icd_name", std::string{});
            npc.dialogue_root = optional_id(row, "dialogue_root");
            npc.dialogue_root_name = row.value("dialogue_root_name", std::string{});
            npc.store_vendor_def = optional_id(row, "store_vendor_def");
            npc.sale_vendor_def = optional_id(row, "sale_vendor_def");
            for (const auto& input : catalog.icd(npc.icd)->inputs)
                if (input.action == HarbourInputAction::Dialogue && !npc.dialogue_root)
                    throw std::runtime_error(npc.population_id + ": its dialogue input opens no dialogue");
            catalog.npc_index_[npc.population_id] = catalog.npcs_.size();
            catalog.npcs_.push_back(std::move(npc));
        }
        for (const auto& row : document.at("stations")) {
            HarbourStation station;
            station.harbour = row.at("harbour").get<std::string>();
            if (!catalog.harbour(station.harbour))
                throw std::runtime_error("a station stands at no harbour: " + station.harbour);
            station.kind = row.value("kind", std::string{"commodity_harbor"});
            station.spawn = record_id(row.at("spawn"));
            station.spawn_name = row.value("spawn_name", std::string{});
            station.asset = optional_id(row, "asset");
            station.class_path = row.at("class_path").get<std::string>();
            station.position_cm = position(row.at("position_cm"), station.spawn_name);
            station.yaw_deg = row.value("yaw_deg", 0.0);
            station.snapping = row.value("snapping", std::string{});
            station.z_source = row.value("z_source", std::string{});
            station.plot = row.value("plot", std::string{});
            station.building = row.value("building", std::string{});
            catalog.stations_.push_back(std::move(station));
        }
        if (document.contains("crate_trade")) catalog.trade_ = crate_trade(document.at("crate_trade"), catalog);
        for (const auto& row : document.value("dialogue_roots", nlohmann::json::array()))
            catalog.dialogue_roots_.emplace_back(record_id(row.at("id")), row.value("name", std::string{}));
        // Bound first: iterating items() of the temporary value() returns
        // would read a destroyed object.
        const auto responses = document.value("action_responses", nlohmann::json::object());
        for (const auto& [name, id] : responses.items()) catalog.action_responses_[name] = record_id(id);
        return catalog;
    }

    static HarbourCrateTrade crate_trade(const nlohmann::json& row, const HarbourCatalog& catalog) {
        HarbourCrateTrade t;
        t.payout_tier = record_id(row.at("payout_tier"));
        t.payout_currency = record_id(row.at("payout_currency"));
        t.payout_item = record_id(row.at("payout_item"));
        t.payout_item_name = row.value("payout_item_name", std::string{"Verdant Flux"});
        t.fee_tier = record_id(row.at("fee_tier"));
        t.fee = row.at("fee").get<uint64_t>();
        t.station_def = record_id(row.at("station_def"));
        t.recipe_set = record_id(row.at("recipe_set"));
        t.station_interaction = record_id(row.at("station_interaction"));
        t.station_class = row.at("station_class").get<std::string>();
        t.station_window = row.value("station_window", t.station_window);
        t.interact_radius_cm = row.value("interact_radius_cm", t.interact_radius_cm);
        t.interact_tolerance_cm = row.value("interact_tolerance_cm", t.interact_tolerance_cm);
        std::set<uint64_t> recipe_ids;
        for (const auto& entry : row.at("recipes")) {
            HarbourRecipe r;
            r.harbour = entry.at("harbour").get<std::string>();
            if (!catalog.harbour(r.harbour)) throw std::runtime_error("a recipe of no harbour: " + r.harbour);
            r.recipe_list = record_id(entry.at("recipe_list"));
            r.recipe_list_name = entry.value("recipe_list_name", std::string{});
            r.recipe = record_id(entry.at("recipe"));
            if (!recipe_ids.insert(r.recipe).second) throw std::runtime_error("a recipe is listed once");
            r.recipe_name = entry.value("recipe_name", std::string{});
            r.certificate = record_id(entry.at("certificate"));
            r.certificate_name = entry.value("certificate_name", std::string{});
            r.crate = record_id(entry.at("crate"));
            r.crate_name = entry.value("crate_name", std::string{});
            r.crate_tag = entry.at("crate_tag").get<std::string>();
            for (const auto& cost : entry.at("tag_costs")) {
                TradeCommodityCategory category;
                category.id = record_id(cost.at("filter"));
                category.name = cost.value("filter_name", std::string{});
                for (const auto& tag : cost.at("tags")) category.tags.push_back(tag.get<std::string>());
                category.count = cost.at("count").get<uint32_t>();
                for (const auto& item : cost.value("items", nlohmann::json::array())) {
                    category.items.push_back(record_id(item.at("id")));
                    category.item_names.push_back(item.value("name", std::string{}));
                }
                if (category.tags.empty() || !category.count)
                    throw std::runtime_error(r.recipe_name + ": a tag cost names its tags and a count");
                r.tag_costs.push_back(std::move(category));
            }
            r.fee_record = optional_id(entry, "fee_record");
            r.fee_record_name = entry.value("fee_record_name", std::string{});
            r.base_duration_s = entry.value("base_duration_s", 3.0);
            t.recipes.push_back(std::move(r));
        }
        return t;
    }

    /// An absent file is an empty catalog: no harbour stands.
    static HarbourCatalog load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }

    bool empty() const { return harbours_.empty(); }
    const std::vector<Harbour>& harbours() const { return harbours_; }
    const std::vector<HarbourNpc>& npcs() const { return npcs_; }
    const std::vector<HarbourStation>& stations() const { return stations_; }
    const HarbourCrateTrade& crate_trade() const { return trade_; }
    size_t icd_count() const { return icds_.size(); }
    const std::vector<std::pair<uint64_t, std::string>>& dialogue_roots() const { return dialogue_roots_; }

    const Harbour* harbour(std::string_view key) const {
        for (const auto& h : harbours_)
            if (h.key == key) return &h;
        return nullptr;
    }
    const Harbour* harbour_by_node(uint64_t node) const {
        if (!node) return nullptr;
        for (const auto& h : harbours_)
            if (h.node == node) return &h;
        return nullptr;
    }
    /// The harbour a game master names: its key, or a word of its name
    /// ("western", "trading post", "breezewater").
    const Harbour* harbour_named(std::string_view text) const {
        const auto squash = [](std::string_view s) {
            std::string out;
            for (const char c : s) {
                const auto u = static_cast<unsigned char>(c);
                if (std::isalnum(u)) out.push_back(static_cast<char>(std::tolower(u)));
            }
            return out;
        };
        const std::string want = squash(text);
        if (want.empty()) return nullptr;
        for (const auto& h : harbours_)
            if (squash(h.key) == want || squash(h.display_name) == want) return &h;
        const Harbour* found = nullptr;
        for (const auto& h : harbours_)
            if (squash(h.key).find(want) != std::string::npos || squash(h.display_name).find(want) != std::string::npos) {
                if (found) return nullptr;  // two match: say none
                found = &h;
            }
        return found;
    }
    const HarbourIcd* icd(uint64_t id) const {
        const auto it = icds_.find(id);
        return it == icds_.end() ? nullptr : &it->second;
    }
    /// The NPC a population row stands as, or nothing.
    const HarbourNpc* npc(std::string_view population_id) const {
        const auto it = npc_index_.find(std::string(population_id));
        return it == npc_index_.end() ? nullptr : &npcs_[it->second];
    }
    std::vector<const HarbourNpc*> npcs_at(std::string_view harbour) const {
        std::vector<const HarbourNpc*> out;
        for (const auto& npc : npcs_)
            if (npc.harbour == harbour) out.push_back(&npc);
        return out;
    }
    const HarbourNpc* npc_at(std::string_view harbour, std::string_view role) const {
        for (const auto& npc : npcs_)
            if (npc.harbour == harbour && npc.role == role) return &npc;
        return nullptr;
    }
    const HarbourStation* station_at(std::string_view harbour) const {
        for (const auto& station : stations_)
            if (station.harbour == harbour) return &station;
        return nullptr;
    }
    const HarbourRecipe* recipe(uint64_t id) const {
        for (const auto& r : trade_.recipes)
            if (r.recipe == id) return &r;
        return nullptr;
    }
    std::vector<const HarbourRecipe*> recipes_at(std::string_view harbour) const {
        std::vector<const HarbourRecipe*> out;
        for (const auto& r : trade_.recipes)
            if (r.harbour == harbour) out.push_back(&r);
        return out;
    }
    /// The recipe that packs `crate`, which says where it is from and what it
    /// is: a harbour's crate or the smugglers'.
    const HarbourRecipe* recipe_for_crate(uint64_t crate) const {
        for (const auto& r : trade_.recipes)
            if (r.crate == crate) return &r;
        return nullptr;
    }
    /// An action response by this file's name for it (harbor_master_window,
    /// reset_ships, caravan_management, ...); 0 when it names none.
    uint64_t action_response(std::string_view name) const {
        const auto it = action_responses_.find(std::string(name));
        return it == action_responses_.end() ? 0 : it->second;
    }
    const std::map<std::string, uint64_t>& action_responses() const { return action_responses_; }

    /// The harbour nearest (x, y) and how far from its node, in cm (the boats
    /// lane's "within range of the Harbor"); nothing when none is loaded.
    std::optional<std::pair<const Harbour*, double>> nearest(double x_cm, double y_cm) const {
        std::optional<std::pair<const Harbour*, double>> best;
        for (const auto& h : harbours_) {
            const double d = std::hypot(h.node_location_cm[0] - x_cm, h.node_location_cm[1] - y_cm);
            if (!best || d < best->second) best = std::pair<const Harbour*, double>{&h, d};
        }
        return best;
    }

private:
    std::vector<Harbour> harbours_;
    std::unordered_map<uint64_t, HarbourIcd> icds_;
    std::vector<HarbourNpc> npcs_;
    std::unordered_map<std::string, size_t> npc_index_;
    std::vector<HarbourStation> stations_;
    HarbourCrateTrade trade_;
    std::vector<std::pair<uint64_t, std::string>> dialogue_roots_;
    std::map<std::string, uint64_t> action_responses_;
};

/// A harbour NPC's InteractableComponent (its InteractInfo is `harbour_interact_info`'s): retail's opens of
/// all eleven kinds at the Trading Post (Corsair docking pkt33..248) less h3,
/// which no NPC on this server sends (develop's carcass finding):
/// * h5 the ICD;
/// * h14 each input's PID, its icon in DisplayIcon's leaves (1/2) or, the
///   Harbor Commodity Vendor's Sell Crate, PointSpecificChannelAnimation's
///   (9/10), as retail pkt200 sends it;
/// * h15 Public x4;
/// * the maps as config/trade.json's `vendor_ic_maps` says (world/
///   vendor_interactable.h): "viewer" lists every input {viewer: true} --
///   except a sale's input (Sell Crate, Fishing Crate Vendor, Sell
///   Construction Crate) unless `sale_inputs_listed`, which is left to its own
///   VisiblePredicate, a crate of its kind on the back (config/harbours.json
///   `sale_input_visible`); "empty" sends both maps empty.
/// The input's FailMessage (leaf 25) is written once the codec sends it
/// (docs/harbours.md R14, AOC_NPC_INTERACTION_FAIL_MESSAGES); without R14 the
/// client shows no hint when the input's predicate fails.
inline NpcPlacement::Interactable harbour_interactable(const HarbourIcd& icd, VendorIcMaps maps,
                                                      bool sale_inputs_listed = false) {
    NpcPlacement::Interactable out;
    out.component_def = icd.id;
    std::vector<protocol::emit::InteractionMapEntry> visible, gameplay;
    for (const auto& input : icd.inputs) {
        if (input.zone >= 4) continue;
        out.inputs[input.zone] = input.pid;
        if (!input.icon_package.empty())
            out.icons[input.zone] =
                protocol::emit::InteractionIcon{input.icon_package, input.icon_asset, input.icon_channel_animation};
#ifdef AOC_NPC_INTERACTION_FAIL_MESSAGES
        // Its FailMessage, once the codec writes h14 leaf 25 (docs/harbours.md R14).
        if (input.fail_message && !input.fail_message->source.empty())
            out.fail_messages[input.zone] = protocol::emit::InteractionFailMessage{
                input.fail_message->text_namespace, input.fail_message->key, input.fail_message->source};
#endif
        gameplay.push_back({input.zone, true});
        if (!input.sale() || sale_inputs_listed) visible.push_back({input.zone, true});
    }
    if (maps == VendorIcMaps::Viewer) {
        out.visible = visible;
        out.gameplay = gameplay;
    } else {
        out.visible.emplace();
        out.gameplay.emplace();
    }
    return out;
}

/// A harbour NPC's InteractInfo (NpcPlacement::interact_info): the spawn record and asset, bExactLocationSpawn for an
/// ExactLocation row.
inline protocol::emit::NpcInteractInfo harbour_interact_info(const HarbourNpc& npc) {
    protocol::emit::NpcInteractInfo out;
    out.pop_instance = npc.spawn;
    out.pop_asset = npc.asset;
    out.exact_location_spawn = npc.exact_location();
    return out;
}

/// config/harbours.json (docs/harbours.md 4.3); an absent file is the
/// defaults, a value this server does not know is refused.
struct HarbourSettings {
    /// The Harbor Master's "I'd like to purchase a ship or manage my ships."
    /// sends 283 ClientShowStabledVehicleWindow(node, Boat) before the
    /// dialogue closes (captured, Summoning corsair pkt271); off, the dialogue
    /// closes alone.
    bool harbor_master_window = true;
    /// The Caravan Master's "I'd like to manage my caravans." sends 283 with
    /// type Caravan (captured, tank pkt26261); the window then asks 510 for
    /// caravans, which only the boats lane answers.
    bool caravan_master_window = true;
    /// "Yes, please destroy my active or deploying ships." calls the boats
    /// lane's reset (INFERRED: never captured).
    bool reset_ships = true;
    /// F on the Requisition Agent: "dialogue" opens its BuyOrderManager
    /// dialogue (DEVIATION: retail opens the buy-order window, which this
    /// server has not), "none" only logs.
    std::string requisition_agent_input = "dialogue";
    /// "predicate": a sale's input is left out of InteractVisibleStateMap, so
    /// the client asks its own predicate (a crate of its kind on the back);
    /// "viewer": listed true like every other input.
    std::string sale_input_visible = "predicate";
    struct CrateTrade {
        bool enabled = true;
        /// The stations pack (943); off, they stand and open their window,
        /// and a Craft is refused.
        bool packing = true;
        /// The recipe's 12/12/5 commodities; off, the certificate and the
        /// fee alone (as config/trade.json's station_requires_materials).
        bool requires_materials = true;
        double craft_seconds = 3.0;
        /// "glint": the fee in Glint certificate items, by retail's rule
        /// with change (world/glint_fee.h, GlintPayment); "copper":
        /// `fee_copper` copper with the tax; "none": free.
        std::string fee_mode = "glint";
        uint64_t fee_copper = 80;
        /// Send 266 (Seal_of_Design, +N) after the flux Add.
        bool payout_callout = true;
        /// The 193's CommodityCostsPerNode: "none" (as the Sportfishing
        /// window's) or "harbours" (the ten nodes, no cost).
        std::string sell_window_nodes = "none";
    } crate_trade;

    static HarbourSettings from_json(const nlohmann::json& document) {
        HarbourSettings s;
        if (!document.is_object()) throw std::runtime_error("harbour settings are a JSON object");
        const auto boolean = [](const nlohmann::json& object, const char* key, bool& into) {
            if (const auto it = object.find(key); it != object.end()) {
                if (!it->is_boolean()) throw std::runtime_error(std::string(key) + " is true or false");
                into = it->get<bool>();
            }
        };
        const auto choice = [](const nlohmann::json& object, const char* key, std::string& into,
                               std::initializer_list<const char*> allowed) {
            if (const auto it = object.find(key); it != object.end()) {
                const auto text = it->is_string() ? it->get<std::string>() : std::string{};
                std::string listed;
                for (const auto* each : allowed) {
                    if (text == each) { into = text; return; }
                    listed += (listed.empty() ? "" : ", ") + std::string(each);
                }
                throw std::runtime_error(std::string(key) + " is " + listed);
            }
        };
        boolean(document, "harbor_master_window", s.harbor_master_window);
        boolean(document, "caravan_master_window", s.caravan_master_window);
        boolean(document, "reset_ships", s.reset_ships);
        choice(document, "requisition_agent_input", s.requisition_agent_input, {"dialogue", "none"});
        choice(document, "sale_input_visible", s.sale_input_visible, {"predicate", "viewer"});
        if (const auto it = document.find("crate_trade"); it != document.end()) {
            const auto& t = *it;
            if (!t.is_object()) throw std::runtime_error("crate_trade is a JSON object");
            auto& c = s.crate_trade;
            boolean(t, "enabled", c.enabled);
            boolean(t, "packing", c.packing);
            boolean(t, "requires_materials", c.requires_materials);
            if (const auto seconds = t.find("craft_seconds"); seconds != t.end()) {
                if (!seconds->is_number() || !(seconds->get<double>() >= 0) || seconds->get<double>() > 60)
                    throw std::runtime_error("craft_seconds is 0 to 60 seconds");
                c.craft_seconds = seconds->get<double>();
            }
            choice(t, "fee_mode", c.fee_mode, {"glint", "copper", "none"});
            if (const auto fee = t.find("fee_copper"); fee != t.end()) {
                if (!fee->is_number_integer() || fee->get<int64_t>() < 0 || fee->get<int64_t>() > 100000000)
                    throw std::runtime_error("fee_copper is a whole number of copper");
                c.fee_copper = static_cast<uint64_t>(fee->get<int64_t>());
            }
            boolean(t, "payout_callout", c.payout_callout);
            choice(t, "sell_window_nodes", c.sell_window_nodes, {"none", "harbours"});
        }
        return s;
    }
    static HarbourSettings load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }
};

}  // namespace aoc::world
