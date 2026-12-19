#pragma once
// The T1 processing and crafting stations of the six starting areas
// (docs/crafting.md, section 2 and C1): Aven's End, Briarmoor Workshops, the
// Bonfire and Hammerrest starter villages, and the two Anvils trade outposts.
//
// `design generator` writes
// `design/crafting-stations.json` from the stations lane's table as its
// verifier corrected it. Read here:
//
//  * the places: each one's node, and the plot and building every station
//    there carries in its NodePlotComponent; and Lionhold, a place with
//    commission boards (world/commission_catalog.h) and no station, read
//    from its node's own records;
//  * the 20 station definitions (t76): the Blueprint class, the class
//    checksum (AProcessingStationActor's 2431377375, ACraftingStationBase's
//    568768125), which h15 CurrentInputStates a class sends (every
//    processing class, and the crafting classes whose Blueprint IC template
//    leaves the states Busy: Scribing_T1 and Weaponsmithing_T1), the
//    window's title, and the recipe set the client lists recipes from -- the
//    server sends no recipe data (docs/crafting.md 2.2);
//  * the 104 station rows: the 17 T1 profession stations at each place and
//    the CratePacking_T1 at each trade outpost. The 8 rows the crate trade
//    stands already stay in trade-routes.json (world/trade_catalog.h), and
//    `shared_with` names any (node, spawn) the two files both list.
//
// And config/crafting.json, the server's own switches (CraftingSettings,
// docs/crafting.md section 7): which places stand, and which h15 goes out.
#include "world/station_input_states.h"
#include "world/trade_catalog.h"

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
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

/// What a station does: a processing station queues timed jobs
/// (AProcessingStationActor), a crafting station makes an item a unit at a
/// time (AFastCraftingActor), and a trading one packs crates (a FastCraft
/// class too: CraftingStation_CratePacking_T1).
enum class StationCategory { Processing, Crafting, Trading };

inline std::string_view station_category_name(StationCategory category) {
    switch (category) {
    case StationCategory::Processing: return "processing";
    case StationCategory::Crafting: return "crafting";
    case StationCategory::Trading: return "trading";
    }
    return "crafting";
}

/// A word as a game master types it, for matching: lower case, letters and
/// digits only ("Aven's End" -> "avensend", "hammers_rest" -> "hammersrest").
inline std::string crafting_word(std::string_view text) {
    std::string out;
    for (const char c : text)
        if (std::isalnum(static_cast<unsigned char>(c)))
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

/// The profession word of a station class: ".../ProcessingStation_Metal-
/// working_T1.ProcessingStation_Metalworking_T1_C" -> "metalworking",
/// "CraftingStation_Commodity_Starter_C" -> "commodity".
inline std::string station_class_word(std::string_view class_path) {
    std::string_view name = class_path.substr(class_path.rfind('.') == std::string_view::npos
                                                  ? 0 : class_path.rfind('.') + 1);
    if (name.size() > 2 && name.substr(name.size() - 2) == "_C") name.remove_suffix(2);
    const auto first = name.find('_'), last = name.rfind('_');
    if (first == std::string_view::npos || first == last) return crafting_word(name);
    return crafting_word(name.substr(first + 1, last - first - 1));
}

struct CraftingPlace {
    std::string key;           // avens_end, briarmoor, bonfire, hammerrest, bonfire_outpost, hammers_rest_outpost,
                               // lionhold
    std::string display_name;  // Aven's End
    std::string kind;          // riverlands_artisan_outpost, anvils_starter_village, anvils_trade_outpost,
                               // riverlands_node (Lionhold: boards, no station)
    uint64_t node = 0;         // the node record (t57) the place is
    std::string node_record;
    /// The NodePlotComponent every station here carries: the POI's plot and
    /// building (retail's Briarmoor Carpentry_T1 and CratePacking_T1, discover
    /// pkt99/155).
    uint64_t plot = 0, building = 0;
    std::string biome;         // Riverlands, TabletopMountains: which gear pair the client lists
    std::string region;        // Riverlands, Anvils
    std::array<double, 3> node_location_cm{};
};

struct CraftingStationDef {
    uint64_t id = 0;               // its StationDef (t76)
    std::string name;              // ProcessingStation_Metalworking_T1
    StationCategory category = StationCategory::Crafting;
    std::string word;              // metalworking
    std::string class_path;        // "/Game/.../ProcessingStation_Metalworking_T1.ProcessingStation_Metalworking_T1_C"
    uint32_t class_checksum = 0;   // 2431377375 processing, 568768125 the rest
    StationInputStates input_states = StationInputStates::None;
    std::string window;            // "Metalworking - Novice"
    uint64_t profession = 0;       // t49; 0 for a trading station
    std::string profession_name;
    uint64_t leveling_type = 0;    // t177
    uint64_t certification = 0;    // Novice
    uint64_t recipe_set = 0;       // t75: what the client lists
    std::string recipe_set_name;
    uint32_t recipes = 0, basic_recipes = 0;
    uint32_t queue_size = 1;
    bool individual = true;

    bool processing() const { return category == StationCategory::Processing; }
    /// ProcessingStation_Metalworking_T1_C.
    std::string class_name() const { return class_path.substr(class_path.rfind('.') + 1); }
};

struct CraftingStationRow {
    std::string id;                // avens_end:ProcessingStation_Metalworking_T1
    std::string place;             // CraftingPlace::key
    uint64_t definition = 0;       // CraftingStationDef::id
    uint64_t spawn = 0;            // its population spawn (t230)
    std::string spawn_name;
    std::array<double, 3> position_cm{};
    double yaw_deg = 0, pitch_deg = 0, roll_deg = 0;
    std::string snapping;          // ExactLocation, SnapToGround
    /// Retail's z, where a capture shows a SnapToGround station off the
    /// set's pre-snap value (Bonfire Trade Outpost Tanning_T1: +13.7 cm).
    std::optional<double> retail_z_cm;

    /// Where the station stands: the set's position, at retail's z where it
    /// is known.
    std::array<double, 3> stand_cm() const {
        return {position_cm[0], position_cm[1], retail_z_cm ? *retail_z_cm : position_cm[2]};
    }
};

/// The stations' interactable: ICD_OpenArtisanStation, the Blueprints' own,
/// with its one input OpenArtisanStation, and its reach.
struct CraftingInteraction {
    uint64_t interaction_def = 0;
    uint64_t input = 0;
    std::string input_name;
    uint8_t mounted_interaction_mode = 3;   // DismountAndInteract
    double interact_radius_cm = 400;
    double interact_tolerance_cm = 100;
    double reach_cm() const { return interact_radius_cm + interact_tolerance_cm; }
};

class CraftingCatalog {
public:
    /// A record id as the file writes it, "0x5429e8fe34900000"; never 0.
    static uint64_t record_id(const nlohmann::json& value) { return trade_record_id(value.get<std::string>()); }
    static uint64_t optional_record(const nlohmann::json& row, const char* key) {
        const auto it = row.find(key);
        return it == row.end() || it->is_null() ? 0 : record_id(*it);
    }

    static CraftingCatalog from_json(const nlohmann::json& document) {
        CraftingCatalog catalog;
        if (!document.is_object()) throw std::runtime_error("crafting stations are a JSON object");
        if (const auto it = document.find("interaction"); it != document.end()) {
            auto& i = catalog.interaction_;
            i.interaction_def = record_id(it->at("interaction_def"));
            i.input = record_id(it->at("input"));
            i.input_name = it->value("input_name", std::string{});
            const int mode = it->value("mounted_interaction_mode", 3);
            if (mode < 0 || mode > 7) throw std::runtime_error("MountedInteractionMode is three bits");
            i.mounted_interaction_mode = static_cast<uint8_t>(mode);
            i.interact_radius_cm = it->value("interact_radius_cm", i.interact_radius_cm);
            i.interact_tolerance_cm = it->value("interact_tolerance_cm", i.interact_tolerance_cm);
            if (!(i.interact_radius_cm > 0) || !(i.interact_tolerance_cm >= 0))
                throw std::runtime_error("a station's reach is positive");
        }
        for (const auto& row : document.value("places", nlohmann::json::array())) {
            CraftingPlace place;
            place.key = row.at("key").get<std::string>();
            place.display_name = row.value("display_name", place.key);
            place.kind = row.value("kind", std::string{});
            place.node = record_id(row.at("node"));
            place.node_record = row.value("node_record", std::string{});
            place.plot = record_id(row.at("plot"));
            place.building = record_id(row.at("building"));
            place.biome = row.value("biome", std::string{});
            place.region = row.value("region", std::string{});
            if (const auto at = row.find("node_location_cm"); at != row.end())
                place.node_location_cm = at->get<std::array<double, 3>>();
            if (place.key.empty() || catalog.place(place.key))
                throw std::runtime_error("a place has a key of its own: " + place.key);
            catalog.places_.push_back(std::move(place));
        }
        for (const auto& row : document.value("definitions", nlohmann::json::array())) {
            CraftingStationDef def;
            def.id = record_id(row.at("id"));
            def.name = row.at("name").get<std::string>();
            const auto category = row.at("category").get<std::string>();
            bool known = false;
            for (const auto each : {StationCategory::Processing, StationCategory::Crafting, StationCategory::Trading})
                if (station_category_name(each) == category) { def.category = each; known = true; }
            if (!known) throw std::runtime_error(def.name + ": a category is processing, crafting or trading");
            def.class_path = row.at("class").get<std::string>();
            const auto dot = def.class_path.rfind('.');
            if (def.class_path.rfind("/Game/", 0) != 0 || dot == std::string::npos ||
                def.class_path.compare(def.class_path.size() - 2, 2, "_C") != 0)
                throw std::runtime_error(def.name + ": a station class is /Game/<package>.<Class>_C");
            def.word = row.value("word", station_class_word(def.class_path));
            def.class_checksum = row.at("class_checksum").get<uint32_t>();
            if (!def.class_checksum) throw std::runtime_error(def.name + ": a class checksum is not 0");
            const auto states = station_input_states_named(row.value("input_states", std::string("none")));
            if (!states)
                throw std::runtime_error(def.name +
                                         ": input_states is none, template_override, four_public or crafting_public");
            def.input_states = *states;
            // Every processing class sends one of its two h15s; a crafting
            // class none or crafting_public, as its Blueprint template holds
            // the states or not; a trade class none.
            const bool fits = def.processing() ? def.input_states == StationInputStates::TemplateOverride ||
                                                     def.input_states == StationInputStates::FourPublic
                              : def.category == StationCategory::Crafting
                                  ? def.input_states == StationInputStates::None ||
                                        def.input_states == StationInputStates::CraftingPublic
                                  : def.input_states == StationInputStates::None;
            if (!fits)
                throw std::runtime_error(def.name + ": a " + std::string(station_category_name(def.category)) +
                                         " station's h15 is not " +
                                         std::string(station_input_states_name(def.input_states)) +
                                         " (processing: template_override or four_public; crafting: none or "
                                         "crafting_public; trading: none)");
            def.window = row.value("window", def.name);
            def.profession = optional_record(row, "profession");
            def.profession_name = row.value("profession_name", nlohmann::json()).is_string()
                                      ? row.at("profession_name").get<std::string>() : std::string{};
            def.leveling_type = optional_record(row, "leveling_type");
            def.certification = optional_record(row, "certification");
            def.recipe_set = record_id(row.at("recipe_set"));
            def.recipe_set_name = row.value("recipe_set_name", nlohmann::json()).is_string()
                                      ? row.at("recipe_set_name").get<std::string>() : std::string{};
            def.recipes = row.value("recipes", 0u);
            def.basic_recipes = row.value("basic_recipes", 0u);
            if (def.basic_recipes > def.recipes) throw std::runtime_error(def.name + ": more basic recipes than recipes");
            def.queue_size = row.value("queue_size", 1u);
            def.individual = row.value("individual", true);
            if (def.category != StationCategory::Trading && (!def.profession || !def.leveling_type))
                throw std::runtime_error(def.name + ": a profession station names its profession and leveling type");
            if (catalog.definition(def.id)) throw std::runtime_error(def.name + ": a definition is listed once");
            catalog.definitions_.push_back(std::move(def));
        }
        std::set<std::pair<uint64_t, uint64_t>> spawns;
        std::set<std::string> ids;
        for (const auto& row : document.value("stations", nlohmann::json::array())) {
            CraftingStationRow station;
            station.id = row.at("id").get<std::string>();
            if (!ids.insert(station.id).second) throw std::runtime_error(station.id + ": a station is listed once");
            station.place = row.at("place").get<std::string>();
            const auto* place = catalog.place(station.place);
            if (!place) throw std::runtime_error(station.id + ": no place " + station.place);
            station.definition = record_id(row.at("definition"));
            if (!catalog.definition(station.definition))
                throw std::runtime_error(station.id + ": its definition " + row.at("definition").get<std::string>() +
                                         " is not listed");
            station.spawn = record_id(row.at("spawn"));
            station.spawn_name = row.value("spawn_name", std::string{});
            station.position_cm = row.at("position_cm").get<std::array<double, 3>>();
            station.yaw_deg = row.value("yaw_deg", 0.0);
            station.pitch_deg = row.value("pitch_deg", 0.0);
            station.roll_deg = row.value("roll_deg", 0.0);
            for (const double v : {station.position_cm[0], station.position_cm[1], station.position_cm[2],
                                   station.yaw_deg, station.pitch_deg, station.roll_deg})
                if (!std::isfinite(v) || std::abs(v) > 10000000.0)
                    throw std::runtime_error(station.id + ": a finite transform inside the world");
            station.snapping = row.value("snapping", std::string("ExactLocation"));
            if (const auto z = row.find("retail_z_cm"); z != row.end() && !z->is_null())
                station.retail_z_cm = z->get<double>();
            // The NodePlot it carries is its place's.
            if (const auto plot = row.find("node_plot"); plot != row.end()) {
                if (record_id(plot->at("node")) != place->node || record_id(plot->at("plot")) != place->plot ||
                    record_id(plot->at("building")) != place->building)
                    throw std::runtime_error(station.id + ": its NodePlot is not " + place->display_name + "'s");
            }
            // (node, spawn) makes its StationGuid (CraftingStationEmitter::
            // station_guid_for): once.
            if (!spawns.insert({place->node, station.spawn}).second)
                throw std::runtime_error(station.id + ": its spawn stands twice at " + place->display_name);
            catalog.stations_.push_back(std::move(station));
        }
        if (!catalog.stations_.empty() && !catalog.interaction_.input)
            throw std::runtime_error("stations need the interaction block");
        return catalog;
    }

    /// An absent file is an empty catalog: no profession station, and the
    /// server says so.
    static CraftingCatalog load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }

    bool empty() const { return stations_.empty(); }
    const CraftingInteraction& interaction() const { return interaction_; }
    const std::vector<CraftingPlace>& places() const { return places_; }
    const std::vector<CraftingStationDef>& definitions() const { return definitions_; }
    const std::vector<CraftingStationRow>& stations() const { return stations_; }

    const CraftingPlace* place(const std::string& key) const {
        for (const auto& each : places_)
            if (each.key == key) return &each;
        return nullptr;
    }
    const CraftingStationDef* definition(uint64_t id) const {
        for (const auto& each : definitions_)
            if (each.id == id) return &each;
        return nullptr;
    }
    const CraftingStationDef& definition_of(const CraftingStationRow& row) const { return *definition(row.definition); }

    /// The place a game master names: its key or display name whole ("avens
    /// end", "bonfire"), else the one place it begins ("avens", "hammers").
    /// Nothing when none or several match.
    const CraftingPlace* place_named(std::string_view text) const {
        const auto word = crafting_word(text);
        if (word.empty()) return nullptr;
        for (const auto& each : places_)
            if (crafting_word(each.key) == word || crafting_word(each.display_name) == word) return &each;
        const CraftingPlace* found = nullptr;
        for (const auto& each : places_) {
            const auto key = crafting_word(each.key), name = crafting_word(each.display_name);
            if (key.rfind(word, 0) == 0 || name.rfind(word, 0) == 0) {
                if (found) return nullptr;
                found = &each;
            }
        }
        return found;
    }
    /// "avens_end|briarmoor|...", for a usage line.
    std::string place_keys(const std::string& separator) const {
        std::string out;
        for (const auto& each : places_) out += (out.empty() ? "" : separator) + each.key;
        return out;
    }

    /// The rows standing here that design/trade-routes.json stands too, by
    /// (node, spawn): their StationGuids would be the same. None, or the
    /// server refuses the file.
    std::vector<std::string> shared_with(const TradeCatalog& trade) const {
        std::vector<std::string> out;
        for (const auto& row : stations_) {
            const auto* here = place(row.place);
            for (const auto& outpost : trade.outposts())
                for (const auto& station : outpost.stations)
                    if (outpost.node == here->node && station.spawn == row.spawn)
                        out.push_back(row.id + " (" + outpost.key + "'s " + station.spawn_name + ")");
        }
        return out;
    }

private:
    CraftingInteraction interaction_;
    std::vector<CraftingPlace> places_;
    std::vector<CraftingStationDef> definitions_;
    std::vector<CraftingStationRow> stations_;
};

/// The server's own crafting switches, config/crafting.json (docs/crafting.md
/// section 7); an absent file is the defaults. C1 reads the first five, C2
/// the next five, C3 the next four, C4 and C5 the rest.
struct CraftingSettings {
    /// Stand the catalog's stations (false: the crate trade's 8 alone).
    bool profession_stations = true;
    /// Which places stand, by key; empty, all of them (the channel budget, R7).
    std::vector<std::string> station_places;
    /// h15 on a processing station: "retail", each class's own (section 1);
    /// "four_public", FourPublic on all nine; "none", no h15 (the C1 probe).
    std::string processing_input_states = "retail";
    /// h15 on a crafting station: "retail", each class's own (crafting_public
    /// for Scribing_T1 and Weaponsmithing_T1, none for the other six);
    /// "none", no h15 on any (as before: those two show no prompt).
    std::string crafting_input_states = "retail";
    /// Pitch and roll in the open: the two pitched Hammerrest stations
    /// (Carpentry_T1 -4.0, Farming_T1 -2.5). Off, every station stands level.
    bool send_pitch = false;
    /// C2 (docs/crafting.md section 7). A crafting station makes what a 943
    /// asks for; off, it refuses every craft.
    bool fast_craft = true;
    /// A FastCraft unit is due after the recipe's BaseDuration times this
    /// (retail's delay was 0.64 to 1.0 of it); 0 makes it at once.
    double craft_time_scale = 1.0;
    /// A profession recipe checks and takes its materials; off (testing),
    /// what is held of them is taken and the rest noted.
    bool materials_required = true;
    /// A Learnable recipe: "refuse" ("You have not learned this recipe.":
    /// PlayerKnownRecipeIds is not sent) or "allow" (testing).
    std::string learnable_recipes = "refuse";
    /// Where the five Novice tools (destination Equipment, never captured)
    /// go: "inventory", the backpack as any crafted item, or "equipment",
    /// their tool slot when it is empty.
    std::string tool_destination = "inventory";
    /// C3. A processing station queues the jobs a 943 asks for; off, it
    /// refuses every one (jobs already queued still finish and are claimed).
    bool processing = true;
    /// A job's Duration is BaseDuration x Quantity times this (0.1 for a
    /// test session); 0 makes it done at once.
    double processing_time_scale = 1.0;
    /// The waiting jobs a player may have at a station behind the running
    /// one: 0, the station definition's queue_size (1 at every T1 station);
    /// otherwise this.
    uint32_t processing_queue_size = 0;
    /// What a cancelled job gives back (842 Cancelled; #1537, R10): "materials"
    /// (shipped default), the general, flexible and tag materials the job took,
    /// while fixed reagents and the fee are kept; "none", nothing given back.
    /// Read at every cancel, by the starting places' stations and by every town
    /// and plot bench.
    std::string processing_cancel_refund = "materials";
    /// C4. A craft and a claim grant the profession's XP, and Adventuring's.
    bool grant_profession_xp = true;
    bool grant_adventuring_xp = true;
    /// Profession XP stops at the certification's cap (Novice 48,399) and
    /// the rest is discarded, as retail does; off, it is not capped.
    bool certification_cap = true;
    /// A clock that reaches a new level -- a profession, a weapon or
    /// Adventuring -- plays the level-up effect (pawn 91
    /// BroadcastPlayLevelUpEffects), on the player and on the views others
    /// hold of them.
    bool level_up_effects = true;
    /// The experience map's fixed replication ids (Adventuring 1, every other
    /// type 2 + its place in leveling-types.json); off, its sorted places as
    /// before C4. Read once, when first needed: a change needs a restart.
    bool stable_xp_ids = true;
    /// C5 (world/commission_catalog.h). Stand the commission boards and
    /// turn-in boxes of design/commissions.json (at the places
    /// `station_places` allows); read at startup.
    bool commission_boards = true;
    /// A board class to open every board as instead of its own, e.g.
    /// "/Game/DesignAssets/Quests/Commissions/CommissionBoard_NodeHunting.
    /// CommissionBoard_NodeHunting_C" -- the captured class -- if the two
    /// never captured (Commission_Board_Lionhold_Temp, NodeAdventure_Dunir)
    /// do not appear (R2). Empty, each board's own. Read at each open.
    std::string commission_board_class_fallback;
    /// F on a board sends its list (CurrentCommissionBoard, handle 56, derived
    /// from the protocol analysis and never seen on the wire: R2) before 190; off,
    /// 190 alone -- if the list is what the client cannot read, the boards'
    /// other steps can still be tried with `!commission accept`.
    bool commission_board_list = true;
    /// A kill of a creature spawned from a commission's target sets counts
    /// toward it.
    bool commission_kill_credit = true;
    /// An accepted commission's map circles go to the client: a kill's, over
    /// where its creatures stand, and a go-to's, the one its override sets (a
    /// turn-in has none). They go in the QuestConsumerComponent's field 3
    /// (docs/crafting.md C5c), on the accept and at world entry; off, fields
    /// 2 and 4 alone, as before C5c. Read at each send.
    bool commission_map_markers = true;
    /// Send h3 InputEffectStatuses in a board's and a box's IC, as every
    /// retail open does. Off by default: no IC this server opens live sends
    /// it, since develop's hunting carcass showed no prompt until its h3
    /// went (npc_interactable_codec.h). Read at each open.
    bool commission_ic_h3 = false;
    /// Stand the boards and boxes whose placement is a player's report of
    /// where they are missing rather than retail's (CommissionBoardRow::
    /// reported: Lionhold's two, R2-7). Off by default: no protocol observations or
    /// population set confirms that spot, so it stands only when the
    /// operator accepts the report. Read at startup.
    bool commission_reported_placements = false;

    /// The waiting jobs a station of `def` allows.
    uint32_t queue_size_for(const CraftingStationDef& def) const {
        return processing_queue_size ? processing_queue_size : std::max<uint32_t>(1, def.queue_size);
    }

    bool stands_at(const std::string& place) const {
        return station_places.empty() ||
               std::find(station_places.begin(), station_places.end(), place) != station_places.end();
    }
    /// Whether a commission board or box row stands (world/commission_catalog.h's
    /// CommissionBoardRow or TurnInBoxRow: its `place`, `reported`): its place
    /// stands, and its placement is retail's, or a player's report
    /// (Lionhold's two, R2-7) that commission_reported_placements accepts.
    /// A template, so this header need not include the commission catalog's.
    template <class Row>
    bool stands(const Row& row) const {
        return stands_at(row.place) && (!row.reported || commission_reported_placements);
    }
    /// The h15 a station of `def` goes out with under these settings.
    StationInputStates input_states_for(const CraftingStationDef& def) const {
        if (def.category == StationCategory::Crafting)
            return crafting_input_states == "none" ? StationInputStates::None : def.input_states;
        if (!def.processing() || processing_input_states == "none") return StationInputStates::None;
        if (processing_input_states == "four_public") return StationInputStates::FourPublic;
        return def.input_states;
    }

    static CraftingSettings from_json(const nlohmann::json& document) {
        CraftingSettings settings;
        if (!document.is_object()) throw std::runtime_error("crafting settings are a JSON object");
        if (const auto it = document.find("profession_stations"); it != document.end()) {
            if (!it->is_boolean()) throw std::runtime_error("profession_stations is true or false");
            settings.profession_stations = it->get<bool>();
        }
        if (const auto it = document.find("station_places"); it != document.end()) {
            if (!it->is_array()) throw std::runtime_error("station_places is a list of place keys");
            for (const auto& key : *it) {
                if (!key.is_string() || key.get<std::string>().empty())
                    throw std::runtime_error("station_places is a list of place keys");
                settings.station_places.push_back(key.get<std::string>());
            }
        }
        if (const auto it = document.find("processing_input_states"); it != document.end()) {
            const auto text = it->is_string() ? it->get<std::string>() : std::string{};
            if (text != "retail" && text != "four_public" && text != "none")
                throw std::runtime_error("processing_input_states is retail, four_public or none");
            settings.processing_input_states = text;
        }
        if (const auto it = document.find("crafting_input_states"); it != document.end()) {
            const auto text = it->is_string() ? it->get<std::string>() : std::string{};
            if (text != "retail" && text != "none") throw std::runtime_error("crafting_input_states is retail or none");
            settings.crafting_input_states = text;
        }
        if (const auto it = document.find("send_pitch"); it != document.end()) {
            if (!it->is_boolean()) throw std::runtime_error("send_pitch is true or false");
            settings.send_pitch = it->get<bool>();
        }
        for (const auto& [key, flag] : {std::pair<const char*, bool*>{"fast_craft", &settings.fast_craft},
                                        {"materials_required", &settings.materials_required},
                                        {"processing", &settings.processing},
                                        {"grant_profession_xp", &settings.grant_profession_xp},
                                        {"grant_adventuring_xp", &settings.grant_adventuring_xp},
                                        {"certification_cap", &settings.certification_cap},
                                        {"level_up_effects", &settings.level_up_effects},
                                        {"stable_xp_ids", &settings.stable_xp_ids},
                                        {"commission_boards", &settings.commission_boards},
                                        {"commission_board_list", &settings.commission_board_list},
                                        {"commission_kill_credit", &settings.commission_kill_credit},
                                        {"commission_map_markers", &settings.commission_map_markers},
                                        {"commission_ic_h3", &settings.commission_ic_h3},
                                        {"commission_reported_placements",
                                         &settings.commission_reported_placements}}) {
            if (const auto it = document.find(key); it != document.end()) {
                if (!it->is_boolean()) throw std::runtime_error(std::string(key) + " is true or false");
                *flag = it->get<bool>();
            }
        }
        if (const auto it = document.find("craft_time_scale"); it != document.end()) {
            if (!it->is_number() || !(it->get<double>() >= 0) || it->get<double>() > 100)
                throw std::runtime_error("craft_time_scale is a number from 0 to 100");
            settings.craft_time_scale = it->get<double>();
        }
        if (const auto it = document.find("learnable_recipes"); it != document.end()) {
            const auto text = it->is_string() ? it->get<std::string>() : std::string{};
            if (text != "refuse" && text != "allow") throw std::runtime_error("learnable_recipes is refuse or allow");
            settings.learnable_recipes = text;
        }
        if (const auto it = document.find("tool_destination"); it != document.end()) {
            const auto text = it->is_string() ? it->get<std::string>() : std::string{};
            if (text != "inventory" && text != "equipment")
                throw std::runtime_error("tool_destination is inventory or equipment");
            settings.tool_destination = text;
        }
        if (const auto it = document.find("processing_time_scale"); it != document.end()) {
            if (!it->is_number() || !(it->get<double>() >= 0) || it->get<double>() > 100)
                throw std::runtime_error("processing_time_scale is a number from 0 to 100");
            settings.processing_time_scale = it->get<double>();
        }
        if (const auto it = document.find("processing_queue_size"); it != document.end()) {
            if (!it->is_number_integer() || it->get<int64_t>() < 0 || it->get<int64_t>() > 16)
                throw std::runtime_error("processing_queue_size is a whole number from 0 to 16");
            settings.processing_queue_size = it->get<uint32_t>();
        }
        if (const auto it = document.find("processing_cancel_refund"); it != document.end()) {
            const auto text = it->is_string() ? it->get<std::string>() : std::string{};
            if (text != "materials" && text != "none")
                throw std::runtime_error("processing_cancel_refund is materials or none");
            settings.processing_cancel_refund = text;
        }
        if (const auto it = document.find("commission_board_class_fallback"); it != document.end()) {
            const auto text = it->is_string() ? it->get<std::string>() : std::string("!");
            const auto dot = text.rfind('.');
            if (!text.empty() && (text.rfind("/Game/", 0) != 0 || dot == std::string::npos || text.size() < dot + 3 ||
                                  text.compare(text.size() - 2, 2, "_C") != 0))
                throw std::runtime_error("commission_board_class_fallback is empty or /Game/<package>.<Class>_C");
            settings.commission_board_class_fallback = text;
        }
        return settings;
    }
    static CraftingSettings load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }
};

}  // namespace aoc::world
