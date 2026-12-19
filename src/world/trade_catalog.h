#pragma once
// The crate trade between Aven's End and Briarmoor Workshops, and the Anvils
// starter villages Bonfire and Hammerrest, as the design data has it
// (docs/trading.md, sections 2 and 5, "The starter villages"): the Artisan
// Commodity Vendor -- its VendorDef, its interaction and the store's four
// certificate inventories -- and the four outposts it stands at, one for
// each inventory.
//
// `design generator` writes
// `trade-routes.json` from the design-data lane's CacheDB export. Read here:
// the trader, what M1 needs to stand the two traders up and open their
// stores; the currency, the six rarities and the certificate prices a
// purchase is charged by (M2); and what a sale pays by (M4): each rarity's
// crate base value, the turn-in curve, the tag "Sell Crate" asks for, and the
// node records' positions and VendorDef (world/trade_payout.h). And M6: the
// two crafting stations at each outpost, the starter recipe each outpost's
// station packs its crate by, and what that recipe takes (TradeCrafting).
//
// Which trader is which is the population's id: `trader_population_ids`
// names the rows of config/monsters/populations/trading.json, and the server
// stamps those placements with the trader's InteractableComponent
// (monster_population.inl, trading.inl).
#include "world/trade_payout.h"
#include "world/trader_ic_variant.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

/// What one of the trader's inputs does, by the design's own input list
/// (ICD_Node_Vendor_StarterCommodities_InteractionResponse, CacheDB t155).
enum class TradeAction { SellCrate, OpenVendor, Dialogue, Unknown };

inline std::string_view trade_action_name(TradeAction action) {
    switch (action) {
    case TradeAction::SellCrate: return "Sell Crate";
    case TradeAction::OpenVendor: return "Open Vendor";
    case TradeAction::Dialogue: return "Dialogue";
    case TradeAction::Unknown: break;
    }
    return "an input it does not have";
}

struct TradeInput {
    uint16_t zone = 0;   // the input's index: the ZoneID a 78 on the trader carries
    uint64_t id = 0;     // its PlayerInteractDefinition (an interaction response, t223)
    std::string name;
    TradeAction action = TradeAction::Unknown;
    /// The icon the ICD gives the input, its DisplayIcon soft path split in
    /// two as h14 sends it: "/Game/UI/Icons/InteractPrompt/
    /// TUI_Icon_Interaction_SellCrate" and "TUI_Icon_Interaction_SellCrate".
    /// Empty when the file names none.
    std::string icon_package, icon_asset;
};

struct TradeInventory {
    int32_t index = 0;   // its place in the VendorDef, which a 205 names it by
    uint64_t id = 0;     // FVendorInventoryDefRecord (t339)
    std::string name;
};

struct TradeVendor {
    std::string name;             // Node_Vendor_StarterCommodities
    std::string display_name;     // what the nameplate says
    uint64_t spawn = 0;           // its population record (t230): InteractInfo's PopInstanceId
    uint64_t vendor_def = 0;      // the 205's MerchSetId
    uint64_t interaction_def = 0; // its InteractableComponent's ComponentDefId
    std::vector<TradeInput> inputs;
    std::vector<TradeInventory> inventories;
    /// The ICD's InteractRadius and InteractTolerance: the client offers the
    /// prompt inside the radius, and the server takes a 78 or a 684 from as
    /// far as both together (`reach_cm`). 400 and 100 in the trader's ICD
    /// and its six retail siblings' (design generator/
    /// icd_records.txt); the server's own 600 before they were read.
    double interact_radius_cm = 400;
    double interact_tolerance_cm = 100;
    double reach_cm() const { return interact_radius_cm + interact_tolerance_cm; }
    /// What "Sell Crate" asks of the item in the CargoHold, its interaction
    /// response's own predicate (EquippedItemInSlotHasTag).
    std::string sell_crate_tag = "Item.Crate.Commodity.Starter";
    /// What its "Dialogue" input (G, OpenDialogueV2) opens: its population
    /// record's DialogueRootId, whose graph is design/dialogues.json
    /// (world/dialogue_catalog.h, docs/trading.md "Dialogue"). 0: none.
    uint64_t dialogue_root = 0;
    std::string dialogue_root_name;
};

/// Which kind of crafting station stands at an outpost (docs/trading.md "M6
/// as built"): the starter commodity station, whose recipe set packs the
/// outpost's starter crate, or the crate packer beside it, whose recipes
/// are construction crates -- the artisan outposts' T1 packer, or the
/// starter villages' T0 one (CraftingStation_CratePacking_T0, its own
/// StationDef and recipe list; docs/trading.md "The starter villages").
enum class StationKind { CommodityStarter, CratePacking, CratePackingT0 };

inline std::string_view station_kind_name(StationKind kind) {
    switch (kind) {
    case StationKind::CommodityStarter: return "commodity_starter";
    case StationKind::CratePacking: return "crate_packing";
    case StationKind::CratePackingT0: return "crate_packing_t0";
    }
    return "crate_packing";
}

/// A station class: its Blueprint and what its window and recipes are.
struct TradeStationClass {
    StationKind kind = StationKind::CommodityStarter;
    std::string window;        // the window's title: "Commodity Crate Packing"
    std::string class_path;    // "/Game/.../CraftingStation_Commodity_Starter.CraftingStation_Commodity_Starter_C"
    uint64_t station_def = 0;  // its StationDef (t76)
    uint64_t recipe_set = 0;   // the StationDef's recipe set (t75)
    bool starter_crates = false;
};

/// One station standing at an outpost.
struct TradeStation {
    StationKind kind = StationKind::CommodityStarter;
    uint64_t spawn = 0;        // its population spawn (t230)
    std::string spawn_name;
    std::array<double, 3> position_cm{};
    double yaw_deg = 0;
};

/// One of the starter recipe's tag costs: a commodity category, the two
/// tags the client names it by in a 943 (harvesting type, biome), how many
/// it takes, and the items that fill it.
struct TradeCommodityCategory {
    uint64_t id = 0;
    std::string name;          // Commodity_RVR_Ore
    std::vector<std::string> tags;
    uint32_t count = 0;
    std::vector<uint64_t> items;
    std::vector<std::string> item_names;
    bool takes(uint64_t item) const { return std::find(items.begin(), items.end(), item) != items.end(); }
};

/// The category of `categories` a 943's tag entry fills: the one whose
/// harvesting type (its first tag) the entry names.
inline const TradeCommodityCategory* category_tagged_in(const std::vector<TradeCommodityCategory>& categories,
                                                        const std::vector<std::string>& tags) {
    if (tags.empty()) return nullptr;
    for (const auto& category : categories)
        if (!category.tags.empty() && category.tags.front() == tags.front()) return &category;
    return nullptr;
}

/// The stations and the starter recipe (docs/trading.md "M6 as built",
/// design generator): their interactable's one input,
/// its reach, the classes' checksum, the tax record a 192 names, and what
/// the starter crate costs -- the outpost's certificate, three tag costs and
/// the fee -- and asks of the crafter.
struct TradeCrafting {
    uint64_t interaction_def = 0;   // ICD_OpenArtisanStation, the Blueprint's own (not sent)
    uint64_t input = 0;             // OpenArtisanStation, h14[0]'s PlayerInteractDefinition
    std::string input_name;
    uint8_t mounted_interaction_mode = 3;  // DismountAndInteract
    double interact_radius_cm = 400;
    double interact_tolerance_cm = 100;
    double reach_cm() const { return interact_radius_cm + interact_tolerance_cm; }
    uint32_t class_checksum = 0;    // ACraftingStationBase's, 568768125
    std::vector<TradeStationClass> classes;
    uint64_t tax_record = 0;        // TaxDefaultValue
    uint64_t fee_record = 0;        // Crate_StarterCommodity_T1
    uint64_t fee_copper = 0;        // its 100 Money
    uint64_t profession = 0;        // LumberMilling
    uint64_t certification = 0;     // Novice
    uint32_t certificate_count = 1;
    std::vector<TradeCommodityCategory> categories;

    bool empty() const { return classes.empty(); }
    const TradeStationClass* station_class(StationKind kind) const {
        for (const auto& each : classes)
            if (each.kind == kind) return &each;
        return nullptr;
    }
    /// The category a 943's tag entry fills: the one whose harvesting type
    /// (its first tag) the entry names.
    const TradeCommodityCategory* category_tagged(const std::vector<std::string>& tags) const {
        return category_tagged_in(categories, tags);
    }
};

struct TradeOutpost {
    std::string key;           // avens_end, briarmoor, bonfire, hammerrest
    std::string display_name;  // Aven's End
    uint64_t node = 0;         // its node record (t57): what a crate bought here names as its origin
    std::string node_name;
    uint64_t node_vendor_def = 0;  // the VendorDef its node record names, a sell window's alternative
    uint64_t certificate = 0;  // the certificate its store sells
    std::string certificate_name;
    uint64_t crate = 0;        // the crate packed here
    std::string crate_name;
    uint64_t recipe = 0;       // the starter recipe that packs it (t73), at this outpost's station
    std::string recipe_name;
    uint64_t inventory = 0;    // its certificate list in the VendorDef
    int32_t inventory_index = -1;
    std::vector<std::string> trader_population_ids;
    /// The NodePlotComponent its stations carry: the plot and building of
    /// the artisan POI (the node is `node`).
    uint64_t node_plot = 0, node_building = 0;
    std::vector<TradeStation> stations;
    /// Its starter recipe's tag costs, when they are not the crafting
    /// block's: the Anvils villages' recipes take Commodity_ANV_Ore, _Plants
    /// and _Animals, tagged "Anvils" where the Riverlands outposts' are
    /// tagged "Riverlands" (TradeCatalog::tag_costs_at). Empty: the crafting
    /// block's.
    std::vector<TradeCommodityCategory> tag_costs;
};

/// A rarity a certificate is sold at: the record a 684 names it by (array
/// A of the cart, Bonfire pkt685), the quality what it buys is made at, and
/// its price (docs/trading.md 4.3).
struct TradeRarity {
    uint64_t record = 0;         // Rarity_1_Common 0x5429e405c30c0001 ...
    std::string name;
    uint32_t quality = 0;        // 1, 6, 16, 31, 51, 71: each band's floor
    double vendor_rarity = 1.0;  // the Vendor_Rarity curve
    uint64_t price_copper = 0;   // 500 x Vendor_Rarity: 500 ... 1750
};

/// A record id as the file writes it, "0x5429e8fe37ef0001"; never 0.
inline uint64_t trade_record_id(const std::string& text) {
    size_t used = 0;
    const uint64_t id = std::stoull(text, &used, 0);
    if (used != text.size() || !id) throw std::runtime_error("not a record id: " + text);
    return id;
}

/// Which nodes a sell window's CommodityCostsPerNode lists (docs/trading.md
/// risk 6): the 26 retail's windows list (VendorCodec::kRetailSaleNodes),
/// none (the Sportfishing window's empty map), the two outposts, or both.
enum class SaleNodes { Retail, None, Outposts, RetailAndOutposts };

inline std::string_view sale_nodes_name(SaleNodes nodes) {
    switch (nodes) {
    case SaleNodes::Retail: return "retail";
    case SaleNodes::None: return "none";
    case SaleNodes::Outposts: return "outposts";
    case SaleNodes::RetailAndOutposts: return "retail_and_outposts";
    }
    return "retail";
}

/// The server's own trade rules, config/trade.json; an absent file is the
/// defaults.
struct TradeSettings {
    /// M2's shortcut (docs/trading.md 4.3): buying the outpost's certificate
    /// hands out the outpost's crate, packed, onto the back. Off (the
    /// default since the stations stand, the user's call of 2026-09-29), the
    /// certificate goes to the backpack as retail's does, to be packed at the
    /// outpost's station (M6, crafting_stations.inl).
    bool pack_on_purchase = false;
    /// Whether a crate may be sold at the node it was packed at. Retail's price equation has a branch for it (a tenth of the crate's value, or all of
    /// it under 10: Commodity_Sell_PriceMult), so on, which is the default since the user's call of 2026-10-15 (it was off from 2026-09-29, to make a crate
    /// travel). Off: "Sell Crate" is hidden at its own trader and a sale there is refused.
    bool allow_home_sale = true;
    /// How the payout's Clamp(1.0, 1.2, x) is read (world/trade_payout.h).
    /// value_first is the client's: its expression Clamp (protocol-ref) is
    /// max(min(a, c), b), a flat 1.2 here, and its sell window shows that
    /// (docs/trading.md "Which Clamp the client runs"). The others pay less
    /// than the window shows.
    PayoutReading payout_reading = PayoutReading::ValueFirst;
    /// How many days of a node's turn-ins price a crate
    /// (GetTurnInOverPreviousDays; retail keeps a day-of-week map, seven).
    uint32_t turn_in_days = 7;
    /// The VendorDef a sell window names (docs/trading.md risk 6): "starter"
    /// the trader's own Node_Vendor_StarterCommodities_VendorDef, whose sell
    /// filters take starter commodities; "node" the one the outpost's node
    /// record names (Node_Vendor_MarketCommodities_VendorDef, retail's
    /// Market sale); or a record id.
    std::string sell_window_vendor_def = "starter";
    SaleNodes sell_window_nodes = SaleNodes::Retail;
    /// The shape the trader's InteractableComponent goes out in
    /// (world/trader_ic_variant.h, docs/trading.md "No prompt: IC
    /// variants"): "retail" unless the file says otherwise.
    TraderIcVariant vendor_ic_variant = TraderIcVariant::Retail;
    /// M6 (docs/trading.md "M6 as built"): whether a craft at the station
    /// needs the recipe's commodities -- 12 ore, 12 plants, 5 animals. Off
    /// (the default, for testing), only the certificate and the fee are
    /// required: the materials the 943 names are taken where the player
    /// holds them and skipped where not. On, retail's rule: all of them.
    bool station_requires_materials = false;
    /// How long a craft takes, from the 943 to its results: retail's were
    /// 2.4 s, 2.9 s and 4.3 s, with nothing sent in between.
    double craft_seconds = 2.0;
    /// The TaxPercent a 192 sends and the fee is charged by when no node tax
    /// table is loaded (replay, relay) or the station names no node: since
    /// develop-sync a starting-place station pays develop's NodeTaxes entry
    /// for its class at its node (0.5 untaxed, the mayor's rate once set;
    /// crafting_stations.inl `station_tax`). 0.1 charges 110 copper for the
    /// starter crate's 100, 0 charges 100. No node owner is sent, so no
    /// OwningNodeTaxPercent.
    double craft_tax_percent = 0.1;
    /// The stations' InteractableComponent maps: "viewer", {input 0:
    /// {viewer: true}} in both as the Emberspring's (a used station's
    /// shape, discover pkt155), or "empty", both maps empty (an unused
    /// station's, tankdying pkt3002).
    std::string station_ic_maps = "viewer";
    /// The reagent and equipment vendors' InteractableComponent maps
    /// (world/vendor_interactable.h, docs/trading.md "Vendors"): "viewer",
    /// each input {viewer: true} in both, the shape the traders and the
    /// stations prompt with here; or "empty", both maps empty as retail's
    /// service vendors open. Read at each vendor's next open.
    std::string vendor_ic_maps = "viewer";
    /// Speed multiplier applied to a crate mule by EMuleStorageState (0 = Empty, 1 = Half, 2 = Full).
    /// All 1.0 restores unpenalized mount speed.
    std::array<double, 3> loaded_mule_speed_mult = {1.0, 1.0, 1.0};
    /// Record names of items that vendors buy at full base value (1.0x instead of universal Sell modifier),
    /// e.g. "Resource_PlayerCommodity_Stolen" (missing item_type_tags in retail export).
    std::vector<std::string> full_price_vendor_items;
    /// Multiplier on a crowbar's crate loot share when breaking open a dropped crate (1.0 = retail).
    double crowbar_loot_mult = 1.0;
    /// Owner rule (2026-12-13): when true, Alpine Baghorn Crate Mule purchase and training require
    /// Master Animal Husbandry Supply I + Master/Grand Master Animal Husbandry station (T4/T5).
    /// When false, restores retail default (Farming_Vendor_T3 / Master Farming Supply I + T3 station).
    bool baghorn_requires_master_husbandry = true;

    double mule_speed_mult_for(uint8_t storage_state) const {
        return loaded_mule_speed_mult[std::min<size_t>(storage_state, 2)];
    }

    bool is_full_price_item_name(std::string_view name) const {
        for (const auto& entry : full_price_vendor_items)
            if (entry == name) return true;
        return false;
    }

    static TradeSettings from_json(const nlohmann::json& document) {
        TradeSettings settings;
        if (!document.is_object()) throw std::runtime_error("trade settings are a JSON object");
        if (const auto it = document.find("pack_on_purchase"); it != document.end()) {
            if (!it->is_boolean()) throw std::runtime_error("pack_on_purchase is true or false");
            settings.pack_on_purchase = it->get<bool>();
        }
        if (const auto it = document.find("allow_home_sale"); it != document.end()) {
            if (!it->is_boolean()) throw std::runtime_error("allow_home_sale is true or false");
            settings.allow_home_sale = it->get<bool>();
        }
        if (const auto it = document.find("payout_reading"); it != document.end()) {
            const auto reading = it->is_string() ? payout_reading_named(it->get<std::string>()) : std::nullopt;
            if (!reading) throw std::runtime_error("payout_reading is designer, value_first or stat_sheet");
            settings.payout_reading = *reading;
        }
        if (const auto it = document.find("turn_in_days"); it != document.end()) {
            if (!it->is_number_integer() || it->get<int64_t>() < 1 || it->get<int64_t>() > 366)
                throw std::runtime_error("turn_in_days is a whole number of days, 1 to 366");
            settings.turn_in_days = static_cast<uint32_t>(it->get<int64_t>());
        }
        if (const auto it = document.find("sell_window_vendor_def"); it != document.end()) {
            const auto text = it->is_string() ? it->get<std::string>() : std::string{};
            if (text != "starter" && text != "node") {
                try { trade_record_id(text); }
                catch (const std::exception&) {
                    throw std::runtime_error("sell_window_vendor_def is starter, node or a record id");
                }
            }
            settings.sell_window_vendor_def = text;
        }
        if (const auto it = document.find("sell_window_nodes"); it != document.end()) {
            const auto text = it->is_string() ? it->get<std::string>() : std::string{};
            bool known = false;
            for (const auto nodes : {SaleNodes::Retail, SaleNodes::None, SaleNodes::Outposts,
                                     SaleNodes::RetailAndOutposts})
                if (sale_nodes_name(nodes) == text) { settings.sell_window_nodes = nodes; known = true; }
            if (!known) throw std::runtime_error("sell_window_nodes is retail, none, outposts or retail_and_outposts");
        }
        if (const auto it = document.find("vendor_ic_variant"); it != document.end()) {
            const auto variant = it->is_string() ? trader_ic_variant_named(it->get<std::string>()) : std::nullopt;
            if (!variant)
                throw std::runtime_error("vendor_ic_variant is retail, carcass, retail_unlisted, single, m1_icons or m1");
            settings.vendor_ic_variant = *variant;
        }
        if (const auto it = document.find("station_requires_materials"); it != document.end()) {
            if (!it->is_boolean()) throw std::runtime_error("station_requires_materials is true or false");
            settings.station_requires_materials = it->get<bool>();
        }
        if (const auto it = document.find("craft_seconds"); it != document.end()) {
            if (!it->is_number() || !(it->get<double>() >= 0) || it->get<double>() > 60)
                throw std::runtime_error("craft_seconds is 0 to 60 seconds");
            settings.craft_seconds = it->get<double>();
        }
        if (const auto it = document.find("craft_tax_percent"); it != document.end()) {
            if (!it->is_number() || !(it->get<double>() >= 0) || it->get<double>() > 1)
                throw std::runtime_error("craft_tax_percent is 0 to 1");
            settings.craft_tax_percent = it->get<double>();
        }
        if (const auto it = document.find("station_ic_maps"); it != document.end()) {
            const auto text = it->is_string() ? it->get<std::string>() : std::string{};
            if (text != "viewer" && text != "empty") throw std::runtime_error("station_ic_maps is viewer or empty");
            settings.station_ic_maps = text;
        }
        if (const auto it = document.find("vendor_ic_maps"); it != document.end()) {
            const auto text = it->is_string() ? it->get<std::string>() : std::string{};
            if (text != "viewer" && text != "empty") throw std::runtime_error("vendor_ic_maps is viewer or empty");
            settings.vendor_ic_maps = text;
        }
        if (const auto it = document.find("loaded_mule_speed_mult"); it != document.end()) {
            if (!it->is_array() || it->size() != 3)
                throw std::runtime_error("loaded_mule_speed_mult is a 3-element array [empty, half, full]");
            for (size_t i = 0; i < 3; ++i) {
                if (!(*it)[i].is_number() || !((*it)[i].get<double>() > 0.0) || (*it)[i].get<double>() > 2.0)
                    throw std::runtime_error("loaded_mule_speed_mult entries must be in (0, 2]");
                settings.loaded_mule_speed_mult[i] = (*it)[i].get<double>();
            }
        }
        if (const auto it = document.find("full_price_vendor_items"); it != document.end()) {
            if (!it->is_array()) throw std::runtime_error("full_price_vendor_items is an array of item names");
            for (const auto& entry : *it) {
                if (!entry.is_string()) throw std::runtime_error("full_price_vendor_items entries must be strings");
                if (!entry.get<std::string>().empty()) settings.full_price_vendor_items.push_back(entry.get<std::string>());
            }
        }
        if (const auto it = document.find("crowbar_loot_mult"); it != document.end()) {
            if (!it->is_number() || !(it->get<double>() > 0.0) || it->get<double>() > 10.0)
                throw std::runtime_error("crowbar_loot_mult must be in (0, 10]");
            settings.crowbar_loot_mult = it->get<double>();
        }
        if (const auto it = document.find("baghorn_requires_master_husbandry"); it != document.end()) {
            if (!it->is_boolean()) throw std::runtime_error("baghorn_requires_master_husbandry is true or false");
            settings.baghorn_requires_master_husbandry = it->get<bool>();
        }
        return settings;
    }
    /// The sell window's VendorDef as a record id, when it is one; nothing
    /// for "starter" and "node", which the trader and the outpost answer.
    std::optional<uint64_t> sell_window_vendor_def_id() const {
        if (sell_window_vendor_def == "starter" || sell_window_vendor_def == "node") return std::nullopt;
        return trade_record_id(sell_window_vendor_def);
    }
    static TradeSettings load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }
};

class TradeCatalog {
public:
    static uint64_t record_id(const nlohmann::json& value) { return trade_record_id(value.get<std::string>()); }

    static TradeCatalog from_json(const nlohmann::json& document) {
        TradeCatalog catalog;
        const auto& vendor = document.at("vendor");
        auto& v = catalog.vendor_;
        v.name = vendor.at("name").get<std::string>();
        v.display_name = vendor.at("display_name").get<std::string>();
        if (vendor.contains("spawn")) v.spawn = record_id(vendor.at("spawn"));
        v.vendor_def = record_id(vendor.at("vendor_def"));
        v.interaction_def = record_id(vendor.at("interaction_def"));
        v.interact_radius_cm = vendor.value("interact_radius_cm", v.interact_radius_cm);
        v.interact_tolerance_cm = vendor.value("interact_tolerance_cm", v.interact_tolerance_cm);
        if (!(v.interact_radius_cm > 0)) throw std::runtime_error("the trader's reach must be positive");
        if (!(v.interact_tolerance_cm >= 0)) throw std::runtime_error("the trader's tolerance is not negative");
        v.sell_crate_tag = vendor.value("sell_crate_tag", v.sell_crate_tag);
        if (v.sell_crate_tag.empty()) throw std::runtime_error("Sell Crate asks for a tag");
        if (vendor.contains("dialogue_root")) v.dialogue_root = record_id(vendor.at("dialogue_root"));
        v.dialogue_root_name = vendor.value("dialogue_root_name", std::string{});
        std::set<uint16_t> zones;
        for (const auto& entry : vendor.at("inputs")) {
            TradeInput input;
            const int zone = entry.at("zone").get<int>();
            if (zone < 0 || zone > 3 || !zones.insert(static_cast<uint16_t>(zone)).second)
                throw std::runtime_error("trader inputs are four at most, each index once");
            input.zone = static_cast<uint16_t>(zone);
            input.id = record_id(entry.at("id"));
            input.name = entry.value("name", std::string{});
            const auto does = entry.value("does", std::string{});
            input.action = does == "sell_crate" ? TradeAction::SellCrate
                         : does == "open_vendor" ? TradeAction::OpenVendor
                         : does == "dialogue" ? TradeAction::Dialogue
                         : TradeAction::Unknown;
            // "<package>.<asset>", the ICD's own soft path; h14 sends the
            // two halves as FNames.
            if (const auto icon = entry.value("icon", std::string{}); !icon.empty()) {
                const auto dot = icon.rfind('.');
                if (dot == std::string::npos || !dot || dot + 1 == icon.size() || icon.rfind('/', 0) != 0)
                    throw std::runtime_error("an input's icon is /Game/<package>.<asset>: " + icon);
                input.icon_package = icon.substr(0, dot);
                input.icon_asset = icon.substr(dot + 1);
            }
            v.inputs.push_back(std::move(input));
        }
        for (const auto& entry : vendor.at("inventories")) {
            TradeInventory inventory;
            inventory.index = entry.at("index").get<int32_t>();
            if (inventory.index != static_cast<int32_t>(v.inventories.size()))
                throw std::runtime_error("the VendorDef's inventories are listed in their own order");
            inventory.id = record_id(entry.at("id"));
            inventory.name = entry.value("name", std::string{});
            v.inventories.push_back(std::move(inventory));
        }
        std::set<std::string> keys, traders;
        // Each outpost its own node, certificate list and recipe: a crate's
        // origin, the store's shown list and the station's craft name one.
        std::set<uint64_t> nodes, recipes;
        std::set<int32_t> lists;
        for (const auto& entry : document.at("outposts")) {
            TradeOutpost outpost;
            outpost.key = entry.at("key").get<std::string>();
            if (outpost.key.empty() || !keys.insert(outpost.key).second)
                throw std::runtime_error("outpost keys are unique");
            outpost.display_name = entry.at("display_name").get<std::string>();
            outpost.node = record_id(entry.at("node"));
            outpost.node_name = entry.value("node_name", std::string{});
            if (entry.contains("node_vendor_def")) outpost.node_vendor_def = record_id(entry.at("node_vendor_def"));
            outpost.certificate = record_id(entry.at("certificate"));
            outpost.certificate_name = entry.value("certificate_name", std::string{});
            outpost.crate = record_id(entry.at("crate"));
            outpost.crate_name = entry.value("crate_name", std::string{});
            outpost.inventory = record_id(entry.at("inventory"));
            outpost.inventory_index = entry.at("inventory_index").get<int32_t>();
            if (outpost.inventory_index < 0 ||
                outpost.inventory_index >= static_cast<int32_t>(v.inventories.size()) ||
                v.inventories[static_cast<size_t>(outpost.inventory_index)].id != outpost.inventory)
                throw std::runtime_error(outpost.key + ": its inventory is not the VendorDef's at its index");
            for (const auto& id : entry.at("trader_population_ids")) {
                outpost.trader_population_ids.push_back(id.get<std::string>());
                if (!traders.insert(outpost.trader_population_ids.back()).second)
                    throw std::runtime_error("a trader stands at one outpost");
            }
            // M6: the recipe its station packs the crate by, and the
            // stations themselves.
            if (entry.contains("recipe")) outpost.recipe = record_id(entry.at("recipe"));
            outpost.recipe_name = entry.value("recipe_name", std::string{});
            if (entry.contains("node_plot")) outpost.node_plot = record_id(entry.at("node_plot"));
            if (entry.contains("node_building")) outpost.node_building = record_id(entry.at("node_building"));
            for (const auto& row : entry.value("stations", nlohmann::json::array())) {
                TradeStation station;
                station.kind = station_kind(row.at("kind").get<std::string>());
                station.spawn = record_id(row.at("spawn"));
                station.spawn_name = row.value("spawn_name", std::string{});
                const auto& at = row.at("position_cm");
                for (size_t i = 0; i < 3; ++i) {
                    station.position_cm[i] = at.at(i).get<double>();
                    if (!std::isfinite(station.position_cm[i]) || std::abs(station.position_cm[i]) > 10000000.0)
                        throw std::runtime_error(outpost.key + ": a station stands inside the world");
                }
                station.yaw_deg = row.value("yaw_deg", 0.0);
                for (const auto& other : outpost.stations)
                    if (other.kind == station.kind)
                        throw std::runtime_error(outpost.key + ": one station of each kind");
                outpost.stations.push_back(station);
            }
            if (!outpost.stations.empty() && (!outpost.node_plot || !outpost.node_building))
                throw std::runtime_error(outpost.key + ": its stations need the POI's plot and building");
            if (!nodes.insert(outpost.node).second || !lists.insert(outpost.inventory_index).second ||
                (outpost.recipe && !recipes.insert(outpost.recipe).second))
                throw std::runtime_error(outpost.key + ": another outpost has its node, certificate list or recipe");
            if (entry.contains("tag_costs")) {
                outpost.tag_costs = tag_costs(entry.at("tag_costs"));
                if (outpost.tag_costs.empty()) throw std::runtime_error(outpost.key + ": its own tag costs name none");
            }
            catalog.outposts_.push_back(std::move(outpost));
        }
        if (document.contains("crafting")) {
            const auto& crafting = document.at("crafting");
            auto& c = catalog.crafting_;
            c.interaction_def = record_id(crafting.at("interaction_def"));
            const auto& input = crafting.at("input");
            c.input = record_id(input.at("id"));
            c.input_name = input.value("name", std::string{});
            const int mode = input.value("mounted_interaction_mode", 3);
            if (mode < 0 || mode > 7) throw std::runtime_error("MountedInteractionMode is three bits");
            c.mounted_interaction_mode = static_cast<uint8_t>(mode);
            c.interact_radius_cm = crafting.value("interact_radius_cm", c.interact_radius_cm);
            c.interact_tolerance_cm = crafting.value("interact_tolerance_cm", c.interact_tolerance_cm);
            if (!(c.interact_radius_cm > 0) || !(c.interact_tolerance_cm >= 0))
                throw std::runtime_error("a station's reach is positive");
            c.class_checksum = crafting.value("class_checksum", 0u);
            for (const auto& row : crafting.at("station_classes")) {
                TradeStationClass station_class;
                station_class.kind = station_kind(row.at("kind").get<std::string>());
                station_class.window = row.value("window", std::string{});
                station_class.class_path = row.at("class").get<std::string>();
                const auto dot = station_class.class_path.rfind('.');
                if (station_class.class_path.rfind("/Game/", 0) != 0 || dot == std::string::npos ||
                    station_class.class_path.compare(station_class.class_path.size() - 2, 2, "_C") != 0)
                    throw std::runtime_error("a station class is /Game/<package>.<Class>_C: " +
                                             station_class.class_path);
                if (row.contains("station_def")) station_class.station_def = record_id(row.at("station_def"));
                if (row.contains("recipe_set")) station_class.recipe_set = record_id(row.at("recipe_set"));
                station_class.starter_crates = row.value("starter_crates", false);
                if (c.station_class(station_class.kind)) throw std::runtime_error("a station class is listed once");
                c.classes.push_back(std::move(station_class));
            }
            c.tax_record = record_id(crafting.at("tax_detail_record"));
            const auto& recipe = crafting.at("starter_recipe");
            c.fee_record = record_id(recipe.at("fee_record"));
            c.fee_copper = recipe.at("fee_copper").get<uint64_t>();
            c.profession = record_id(recipe.at("profession"));
            c.certification = record_id(recipe.at("certification"));
            c.certificate_count = recipe.value("certificate_count", 1u);
            if (c.certificate_count != 1) throw std::runtime_error("a starter crate takes one certificate");
            c.categories = tag_costs(recipe.at("tag_costs"));
            for (const auto& outpost : catalog.outposts_) {
                for (const auto& station : outpost.stations)
                    if (!c.station_class(station.kind))
                        throw std::runtime_error(outpost.key + ": a station of a class the file does not list");
                // Its own costs stand in for the recipe's: the same harvesting
                // types, another biome.
                if (!outpost.tag_costs.empty() && outpost.tag_costs.size() != c.categories.size())
                    throw std::runtime_error(outpost.key + ": its tag costs are as many as the recipe's");
                for (const auto& category : outpost.tag_costs)
                    if (!c.category_tagged(category.tags))
                        throw std::runtime_error(outpost.key + ": " + category.name +
                                                 " is a harvesting type the recipe has not");
            }
        } else {
            for (const auto& outpost : catalog.outposts_)
                if (!outpost.stations.empty() || !outpost.tag_costs.empty())
                    throw std::runtime_error("stations and tag costs need the crafting block");
        }
        // What a purchase is charged in and by: the wallet's key, the
        // callout's tier, and the certificate's price at each rarity.
        if (document.contains("currency")) {
            const auto& currency = document.at("currency");
            catalog.copper_ = record_id(currency.at("copper"));
            catalog.money_tier_ = record_id(currency.at("money_tier"));
        }
        if (document.contains("rarities")) {
            const auto& prices = document.at("certificate_price_copper");
            const auto& rarities = document.at("rarities");
            if (!prices.is_array() || prices.size() != rarities.size())
                throw std::runtime_error("a certificate price for every rarity");
            std::set<uint64_t> records;
            for (size_t i = 0; i < rarities.size(); ++i) {
                TradeRarity rarity;
                rarity.record = record_id(rarities[i].at("record"));
                if (!records.insert(rarity.record).second) throw std::runtime_error("a rarity is listed once");
                rarity.name = rarities[i].value("name", std::string{});
                const int quality = rarities[i].at("quality").get<int>();
                if (quality < 1) throw std::runtime_error(rarity.name + ": a rarity's quality is at least 1");
                rarity.quality = static_cast<uint32_t>(quality);
                rarity.vendor_rarity = rarities[i].value("vendor_rarity", 1.0);
                const double price = prices[i].get<double>();
                if (!(price > 0) || price != static_cast<double>(static_cast<uint64_t>(price)))
                    throw std::runtime_error(rarity.name + ": a price is a whole number of copper");
                rarity.price_copper = static_cast<uint64_t>(price);
                catalog.rarities_.push_back(std::move(rarity));
            }
        }
        // What a sale pays by (world/trade_payout.h): the turn-in curve.
        if (document.contains("crate_turn_in_mult")) {
            catalog.turn_in_brackets_.clear();
            for (const auto& entry : document.at("crate_turn_in_mult").at("brackets")) {
                TurnInBracket bracket;
                if (!entry.at("up_to").is_null()) bracket.up_to = entry.at("up_to").get<uint64_t>();
                bracket.mult = entry.at("mult").get<double>();
                if (!(bracket.mult >= 0)) throw std::runtime_error("a turn-in multiplier is not negative");
                const auto& brackets = catalog.turn_in_brackets_;
                if (!brackets.empty() &&
                    (!brackets.back().up_to || (bracket.up_to && *bracket.up_to <= *brackets.back().up_to)))
                    throw std::runtime_error("the turn-in brackets climb, and only the last is open");
                catalog.turn_in_brackets_.push_back(bracket);
            }
            if (catalog.turn_in_brackets_.empty()) throw std::runtime_error("the turn-in curve has a bracket");
        }
        return catalog;
    }

    /// An absent file is an empty catalog: no traders, and the server says so.
    static TradeCatalog load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }

    static StationKind station_kind(const std::string& name) {
        for (const auto kind : {StationKind::CommodityStarter, StationKind::CratePacking, StationKind::CratePackingT0})
            if (station_kind_name(kind) == name) return kind;
        throw std::runtime_error("a station is commodity_starter, crate_packing or crate_packing_t0, not " + name);
    }

    /// A starter recipe's tag costs as the file lists them: each a commodity
    /// category, its two tags (harvesting type, biome), a count and the items
    /// that fill it; each harvesting type once.
    static std::vector<TradeCommodityCategory> tag_costs(const nlohmann::json& rows) {
        std::vector<TradeCommodityCategory> out;
        for (const auto& row : rows) {
            TradeCommodityCategory category;
            category.id = record_id(row.at("category"));
            category.name = row.value("name", std::string{});
            category.tags = row.at("tags").get<std::vector<std::string>>();
            category.count = row.at("count").get<uint32_t>();
            if (category.tags.size() != 2 || !category.count)
                throw std::runtime_error(category.name + ": a tag cost has its two tags and a count");
            for (const auto& item : row.at("items")) {
                category.items.push_back(record_id(item.at("id")));
                category.item_names.push_back(item.value("name", std::string{}));
            }
            if (category.items.empty()) throw std::runtime_error(category.name + ": a tag cost takes some item");
            if (category_tagged_in(out, category.tags))
                throw std::runtime_error(category.name + ": each harvesting type once");
            out.push_back(std::move(category));
        }
        return out;
    }

    bool empty() const { return outposts_.empty(); }
    const TradeVendor& vendor() const { return vendor_; }
    /// The stations and the starter recipe (M6); empty when the file has none.
    const TradeCrafting& crafting() const { return crafting_; }
    /// The tag costs `outpost`'s starter recipe takes: its own (the Anvils
    /// villages'), else the crafting block's (the Riverlands outposts').
    const std::vector<TradeCommodityCategory>& tag_costs_at(const TradeOutpost& outpost) const {
        return outpost.tag_costs.empty() ? crafting_.categories : outpost.tag_costs;
    }
    /// The outpost whose starter recipe `recipe` is, or nothing.
    const TradeOutpost* outpost_by_recipe(uint64_t recipe) const {
        if (!recipe) return nullptr;
        for (const auto& outpost : outposts_)
            if (outpost.recipe == recipe) return &outpost;
        return nullptr;
    }
    const std::vector<TradeOutpost>& outposts() const { return outposts_; }
    const std::vector<TradeRarity>& rarities() const { return rarities_; }
    /// CurrencyDef Copper, the wallet's key; CurrencyTier Money, the 266's.
    uint64_t copper() const { return copper_; }
    uint64_t money_tier() const { return money_tier_; }

    /// The rarity a 684 names by its record, or nothing.
    const TradeRarity* rarity(uint64_t record) const {
        for (const auto& rarity : rarities_)
            if (rarity.record == record) return &rarity;
        return nullptr;
    }
    /// The rarity an item of `quality` is: the last whose floor it reaches
    /// (Common 1-5, Uncommon 6-15, Rare 16-30 ...). Nothing below the first.
    const TradeRarity* rarity_for_quality(uint32_t quality) const {
        const TradeRarity* found = nullptr;
        for (const auto& rarity : rarities_)
            if (quality >= rarity.quality) found = &rarity;
        return found;
    }
    /// Crate_TurnIn_Mult as the file has it; retail's curve without one.
    const std::vector<TurnInBracket>& turn_in_brackets() const { return turn_in_brackets_; }
    /// The outpost whose node record is `node` -- a crate's
    /// NodeGuidPurchasedFrom, its origin -- or nothing.
    const TradeOutpost* outpost_by_node(uint64_t node) const {
        for (const auto& outpost : outposts_)
            if (outpost.node == node) return &outpost;
        return nullptr;
    }
    /// The words a game master names the outposts by, each key up to its
    /// first underscore ("avens", "briarmoor", "bonfire", "hammerrest"),
    /// joined by `separator`, the last by `last` when it is given: the
    /// usage "avens|briarmoor|bonfire|hammerrest", the reply "avens,
    /// briarmoor, bonfire or hammerrest".
    std::string outpost_words(std::string_view separator, std::string_view last = {}) const {
        std::string out;
        for (size_t i = 0; i < outposts_.size(); ++i) {
            if (i) out += i + 1 == outposts_.size() && !last.empty() ? last : separator;
            out += outposts_[i].key.substr(0, outposts_[i].key.find('_'));
        }
        return out;
    }
    /// The outpost a game master means: its key, or a word of its name
    /// ("avens", "briarmoor", "aven's end", "bonfire", "hammerrest"),
    /// case-insensitively.
    const TradeOutpost* outpost_named(std::string_view word) const {
        const auto lower = [](std::string_view text) {
            std::string out;
            for (const char c : text)
                if (c != '\'') out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            return out;
        };
        const auto wanted = lower(word);
        if (wanted.empty()) return nullptr;
        for (const auto& outpost : outposts_)
            if (lower(outpost.key) == wanted || lower(outpost.display_name).rfind(wanted, 0) == 0 ||
                lower(outpost.key).rfind(wanted, 0) == 0)
                return &outpost;
        return nullptr;
    }

    const TradeOutpost* outpost(std::string_view key) const {
        for (const auto& outpost : outposts_)
            if (outpost.key == key) return &outpost;
        return nullptr;
    }
    /// The outpost a population row trades for, or nothing when it is no trader.
    const TradeOutpost* outpost_for_trader(std::string_view population_id) const {
        for (const auto& outpost : outposts_)
            for (const auto& id : outpost.trader_population_ids)
                if (id == population_id) return &outpost;
        return nullptr;
    }
    /// The input a 78's ZoneID names, or nothing.
    const TradeInput* input(uint16_t zone) const {
        for (const auto& input : vendor_.inputs)
            if (input.zone == zone) return &input;
        return nullptr;
    }
    /// The InteractionInputData the trader's component carries, by index;
    /// zero where the ICD has no input.
    std::array<uint64_t, 4> input_ids() const {
        std::array<uint64_t, 4> out{};
        for (const auto& input : vendor_.inputs) out[input.zone] = input.id;
        return out;
    }
    /// The inventories a 205 at `outpost` sends hidden: every one but the
    /// outpost's own, in the VendorDef's order -- retail's Bonfire trader
    /// hid 0, 1 and 3 and showed its own 2 (bonfire_artisan_commodity_vendor
    /// pkt147).
    std::vector<int32_t> hidden_inventories(const TradeOutpost& outpost) const {
        std::vector<int32_t> hidden;
        for (const auto& inventory : vendor_.inventories)
            if (inventory.index != outpost.inventory_index) hidden.push_back(inventory.index);
        return hidden;
    }

private:
    TradeVendor vendor_;
    TradeCrafting crafting_;
    std::vector<TradeOutpost> outposts_;
    std::vector<TradeRarity> rarities_;
    std::vector<TurnInBracket> turn_in_brackets_ = retail_turn_in_brackets();
    uint64_t copper_ = 0, money_tier_ = 0;
};

}  // namespace aoc::world
