// Out-of-line GameServer members split from crafting_stations.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "features/crafting/data/output_capacity.h"
#include "items/store_refusal.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <vector>

std::string GameServer::station_label(const StationSite& site) {
    return site.place_name + "'s " + site.window + " station";
}

const aoc::world::CraftingCatalog& GameServer::crafting_catalog() {
    return catalogs_.crafting_catalog(config_.design_directory);
}

const aoc::world::CraftingRecipes& GameServer::crafting_recipes() {
    return catalogs_.crafting_station_recipes(config_.design_directory);
}

const aoc::world::CraftingStationDef* GameServer::packing_def(const StationSite& site) {
    if (site.def)
        return site.def->category == aoc::world::StationCategory::Trading && site.def->word == "cratepacking"
                   ? &*site.def : nullptr;
    if (site.kind == aoc::world::StationKind::CommodityStarter) return nullptr;
    const auto* station_class = trade_catalog().crafting().station_class(site.kind);
    return station_class && station_class->station_def ? crafting_catalog().definition(station_class->station_def)
                                                       : nullptr;
}

const aoc::world::CraftingStationDef* GameServer::recipes_def(const StationSite& site) {
    if (const auto* packing = packing_def(site)) return packing;
    return site.def ? &*site.def : nullptr;
}

const aoc::world::CraftingSettings& GameServer::crafting_settings() {
    // The file is looked at once in two seconds, not at every heartbeat, as `story_settings()`: it is asked for every
    // connection on every world-object pass (a file-system call each, docs/load-test.md).
    const auto now = std::chrono::steady_clock::now();
    if (crafting_settings_ && now < crafting_settings_checked_ + std::chrono::seconds(2)) return *crafting_settings_;
    crafting_settings_checked_ = now;
    const auto path = aoc::util::resolve_runtime_directory("config") / "crafting.json";
    std::error_code error;
    const auto written = std::filesystem::last_write_time(path, error);
    const auto stamp = error ? std::nullopt : std::optional<std::filesystem::file_time_type>(written);
    if (crafting_settings_ && stamp == crafting_settings_written_) return *crafting_settings_;
    crafting_settings_written_ = stamp;
    try {
        crafting_settings_ = aoc::world::CraftingSettings::load(path);
    } catch (const std::exception& ex) {
        spdlog::warn("[Craft] {} could not be read ({}); {}", path.string(), ex.what(),
                     crafting_settings_ ? "the switches read before stay" : "the defaults apply");
        if (!crafting_settings_) crafting_settings_.emplace();
        return *crafting_settings_;
    }
    const auto& s = *crafting_settings_;
    std::string places;
    for (const auto& key : s.station_places) places += (places.empty() ? "" : ", ") + key;
    spdlog::info("[Craft] Profession stations {}, at {}; a processing station's h15 is \"{}\", a crafting "
                 "station's \"{}\", pitch {}; FastCraft "
                 "{} at {}x the recipe's time, materials {}, Learnable recipes {}, tools to the {}; processing {} at "
                 "{}x the recipe's time, {} waiting a station, a cancel gives back {}; profession XP {}, Adventuring "
                 "XP {}, {}, level-up effects {}, experience ids {}; commission boards {}{}, their lists {}, kill "
                 "credit {}, map circles {}, their ICs' h3 {}, reported placements {} ({})",
                 s.profession_stations ? "on" : "off", places.empty() ? std::string("every place") : places,
                 s.processing_input_states, s.crafting_input_states, s.send_pitch ? "sent" : "not sent",
                 s.fast_craft ? "on" : "off",
                 s.craft_time_scale, s.materials_required ? "required" : "not required", s.learnable_recipes,
                 s.tool_destination, s.processing ? "on" : "off", s.processing_time_scale,
                 s.processing_queue_size ? std::to_string(s.processing_queue_size)
                                         : std::string("the definition's queue_size"),
                 s.processing_cancel_refund == "materials" ? "the materials" : "nothing",
                 s.grant_profession_xp ? "granted" : "not granted", s.grant_adventuring_xp ? "granted" : "not granted",
                 s.certification_cap ? "capped at the certification" : "not capped",
                 s.level_up_effects ? "on" : "off", s.stable_xp_ids ? "fixed" : "sorted places (as before C4)",
                 s.commission_boards ? "on" : "off",
                 s.commission_board_class_fallback.empty()
                     ? std::string(" as their own classes")
                     : " as " + s.commission_board_class_fallback.substr(s.commission_board_class_fallback.rfind('.') + 1),
                 s.commission_board_list ? "sent" : "not sent", s.commission_kill_credit ? "on" : "off",
                 s.commission_map_markers ? "sent" : "not sent", s.commission_ic_h3 ? "sent" : "not sent",
                 s.commission_reported_placements ? "stood" : "held back", path.string());
    return *crafting_settings_;
}

std::vector<aoc::net::CraftingStationInputState> GameServer::station_input_states(const StationSite& site) {
    if (!site.def) return {};
    return aoc::net::CraftingStationEmitter::states_for(crafting_settings().input_states_for(*site.def));
}

std::string GameServer::station_h15_said(const StationSite& site) {
    if (!site.def) return {};
    return fmt::format(", h15 {}",
                       aoc::world::station_input_states_name(crafting_settings().input_states_for(*site.def)));
}

double GameServer::station_reach_cm(const StationSite& site) {
    return site.def ? crafting_catalog().interaction().reach_cm() : trade_catalog().crafting().reach_cm();
}

std::vector<GameServer::StationSite> GameServer::profession_station_sites() {
    std::vector<StationSite> sites;
    const auto& settings = crafting_settings();
    const auto& catalog = crafting_catalog();
    if (!settings.profession_stations) {
        spdlog::info("[Craft] No profession station stands: config/crafting.json's profession_stations is off");
        return sites;
    }
    if (catalog.empty()) return sites;  // DesignLibrary has said why
    if (const auto shared = catalog.shared_with(trade_catalog()); !shared.empty()) {
        std::string listed;
        for (const auto& each : shared) listed += (listed.empty() ? "" : "; ") + each;
        throw std::runtime_error("crafting-stations.json stands what trade-routes.json stands: " + listed);
    }
    for (const auto& key : settings.station_places)
        if (!catalog.place(key))
            spdlog::warn("[Craft] config/crafting.json names a place {} the catalog has not ({})", key,
                         catalog.place_keys(", "));
    for (const auto& row : catalog.stations()) {
        if (!settings.stands_at(row.place)) continue;
        const auto* place = catalog.place(row.place);
        const auto& def = catalog.definition_of(row);
        // Keyed by place and spawn: the Bonfire and Hammerrest villages share
        // their spawn records, and a place may have two stations of a kind.
        const auto allocation = allocate_player_block(fmt::format("station:{}:{:#x}", row.place, row.spawn));
        if (!allocation.is_valid()) throw std::runtime_error(row.id + ": NetGUID allocation failed");
        StationSite site;
        site.place = row.place;
        site.place_name = place->display_name;
        site.def = def;
        site.window = def.window;
        site.word = def.word;
        site.spawn_name = row.spawn_name;
        site.spawn = row.spawn;
        if (def.processing()) site.job_key = aoc::world::processing_station_key(row.place, row.spawn);
        auto& placement = site.placement;
        placement.actor = aoc::net::CraftingStationEmitter::mint(allocation);
        placement.class_path = def.class_path;
        placement.class_checksum = def.class_checksum;
        const auto at = row.stand_cm();
        placement.x_cm = at[0];
        placement.y_cm = at[1];
        placement.z_cm = at[2];
        placement.yaw_deg = row.yaw_deg;
        if (settings.send_pitch) {
            placement.pitch_deg = row.pitch_deg;
            placement.roll_deg = row.roll_deg;
        }
        placement.station_guid = aoc::net::CraftingStationEmitter::station_guid_for(row.spawn, place->node);
        placement.node = place->node;
        placement.plot = place->plot;
        placement.building = place->building;
        placement.input = catalog.interaction().input;
        placement.mounted_interaction_mode = catalog.interaction().mounted_interaction_mode;
        placement.processing = def.processing();
        placement.input_states = station_input_states(site);
        aoc::net::CraftingStationEmitter::build_open(placement, aoc::net::kPopulationFirstChannel,
                                                     aoc::net::NpcEmitter::kFirstChannelSequence, {});
        sites.push_back(std::move(site));
    }
    return sites;
}

bool GameServer::initialize_crafting_stations() {
    if (stations_initialized_) return true;
    if (!config_.native_mode || is_relay_mode()) return true;
    try {
        const auto& catalog = trade_catalog();
        const auto& crafting = catalog.crafting();
        std::vector<StationSite> sites;
        for (const auto& outpost : catalog.outposts())
            for (const auto& row : outpost.stations) {
                const auto* station_class = crafting.station_class(row.kind);
                if (!station_class) continue;  // the catalog refuses this already
                const auto allocation = allocate_player_block(
                    "station:" + outpost.key + ":" + std::string(aoc::world::station_kind_name(row.kind)));
                if (!allocation.is_valid())
                    throw std::runtime_error(outpost.key + " station: NetGUID allocation failed");
                StationSite site;
                site.outpost = outpost.key;
                site.place = outpost.key;
                site.place_name = outpost.display_name;
                site.kind = row.kind;
                site.window = station_class->window.empty() ? row.spawn_name : station_class->window;
                site.word = aoc::world::station_class_word(station_class->class_path);
                site.spawn_name = row.spawn_name;
                auto& placement = site.placement;
                placement.actor = aoc::net::CraftingStationEmitter::mint(allocation);
                placement.class_path = station_class->class_path;
                if (crafting.class_checksum) placement.class_checksum = crafting.class_checksum;
                placement.x_cm = row.position_cm[0];
                placement.y_cm = row.position_cm[1];
                placement.z_cm = row.position_cm[2];
                placement.yaw_deg = row.yaw_deg;
                placement.station_guid = aoc::net::CraftingStationEmitter::station_guid_for(row.spawn, outpost.node);
                placement.node = outpost.node;
                placement.plot = outpost.node_plot;
                placement.building = outpost.node_building;
                placement.input = crafting.input;
                placement.mounted_interaction_mode = crafting.mounted_interaction_mode;
                aoc::net::CraftingStationEmitter::build_open(placement, aoc::net::kPopulationFirstChannel,
                                                             aoc::net::NpcEmitter::kFirstChannelSequence, {});
                sites.push_back(std::move(site));
            }
        const size_t trade_sites = sites.size();
        for (auto& site : profession_station_sites()) sites.push_back(std::move(site));
        // The ten harbours' Commodity Stations (docs/harbours.md 8.2, harbours.inl).
        for (auto& site : harbour_station_sites()) sites.push_back(std::move(site));
        station_sites_ = std::move(sites);
        stations_initialized_ = true;
        std::map<std::string, std::array<size_t, 3>> per_place;  // processing, crafting, trade
        for (const auto& site : station_sites_) {
            const auto& p = site.placement;
            if (!site.harbour.empty()) {
                spdlog::info("[Harbour] Station {} ({}) stands at {} (actor={:#x} interactable={:#x}, at ({:.1f}, "
                             "{:.1f}, {:.1f}) yaw {:.1f})", site.window, site.class_name(), site.place_name,
                             p.actor.ObjectId, aoc::net::CraftingStationEmitter::interactable(p.actor).ObjectId,
                             p.x_cm, p.y_cm, p.z_cm, p.yaw_deg);
                ++per_place[site.place_name][2];
                continue;
            }
            if (site.trade()) {
                spdlog::info("[Trade] Station {} stands at {} ({}, {}, actor={:#x} interactable={:#x}, at ({}, {}, "
                             "{}) yaw {})", site.window, site.place_name, site.spawn_name,
                             aoc::world::station_kind_name(site.kind), p.actor.ObjectId,
                             aoc::net::CraftingStationEmitter::interactable(p.actor).ObjectId, p.x_cm, p.y_cm, p.z_cm,
                             p.yaw_deg);
                ++per_place[site.place_name][2];
                continue;
            }
            ++per_place[site.place_name][site.processing() ? 0
                                         : site.def->category == aoc::world::StationCategory::Crafting ? 1 : 2];
            spdlog::info("[Craft] Station {} stands at {} ({}, {}{}, {} recipes ({} basic), actor={:#x} "
                         "interactable={:#x}, at ({}, {}, {}) yaw {}{})", site.window, site.place_name,
                         site.class_name(), aoc::world::station_category_name(site.def->category),
                         station_h15_said(site), site.def->recipes, site.def->basic_recipes, p.actor.ObjectId,
                         aoc::net::CraftingStationEmitter::interactable(p.actor).ObjectId, p.x_cm, p.y_cm, p.z_cm,
                         p.yaw_deg, p.pitch_deg ? fmt::format(" pitch {}", p.pitch_deg) : std::string{});
        }
        for (const auto& [place, counts] : per_place)
            spdlog::info("[Craft] {}: {} stations stand -- {} processing, {} crafting, {} packing crates", place,
                         counts[0] + counts[1] + counts[2], counts[0], counts[1], counts[2]);
        if (station_sites_.size() > trade_sites) {
            spdlog::info("[Craft] {} profession stations stand at {} places beside the crate trade's {}",
                         station_sites_.size() - trade_sites, per_place.size(), trade_sites);
            // Their recipes, read now so the startup log says whether they
            // came (DesignLibrary logs the count, or why not), not at the
            // first craft. And the full recipe export beside them: its type-4
            // formulas name each recipe's artisan rating factor
            // (artisan_xp_factor_of).
            (void)crafting_recipes();
            (void)catalogs_.crafting_recipes(config_.design_directory);
        }
        if (station_sites_.empty())
            spdlog::info("[Trade] No crafting station stands: design/trade-routes.json places none");
        if (population_initialized_ && !world_objects_initialized_) {
            world_object_radius_cm_ = population_file_radius_cm_;
            world_object_opens_per_tick_ = population_opens_per_tick_;
            world_object_tick_ms_ = population_tick_ms_;
        }
        return true;
    } catch (const std::exception& error) {
        spdlog::error("[Trade] Crafting stations rejected (startup aborted): {}", error.what());
        return false;
    }
}

std::optional<double> GameServer::distance_to_station(const ClientState& cs, const StationSite& site) {
    if (!cs.position_current) return std::nullopt;
    const auto& at = *cs.position_current;
    const auto& p = site.placement;
    return std::sqrt((at[0] - p.x_cm) * (at[0] - p.x_cm) + (at[1] - p.y_cm) * (at[1] - p.y_cm) +
                     (at[2] - p.z_cm) * (at[2] - p.z_cm));
}

void GameServer::tick_crafting_stations(ClientState& cs, const std::string& client_key) {
    if (station_sites_.empty() || !cs.position_current) return;
    const double close_radius = world_object_radius_cm_ * aoc::world::MonsterPopulation::kCloseRadiusScale;
    std::vector<size_t> close, open;
    // Only a station within the close radius on the ground or one this connection holds a view of can change anything
    // below, as the quest objects' (`quest_object_grid_`). In index order, as the walk over every station was.
    station_grid_.ensure(station_sites_.data(), station_sites_.size(), close_radius, [&](size_t i) {
        return std::pair{station_sites_[i].placement.x_cm, station_sites_[i].placement.y_cm};
    });
    std::vector<size_t> nearby;
    station_grid_.for_each_near((*cs.position_current)[0], (*cs.position_current)[1], close_radius,
                                [&](size_t i) { nearby.push_back(i); });
    for (const auto& [i, view] : cs.station_views)
        if (i < station_sites_.size()) nearby.push_back(i);   // a view of a station no longer listed was never walked
    std::sort(nearby.begin(), nearby.end());
    nearby.erase(std::unique(nearby.begin(), nearby.end()), nearby.end());
    for (const auto i : nearby) {
        const auto distance = distance_to_station(cs, station_sites_[i]);
        const auto view = cs.station_views.find(i);
        if (view != cs.station_views.end() && view->second.opened) {
            if (distance && *distance > close_radius) close.push_back(i);
        } else if (view != cs.station_views.end() || (distance && *distance <= world_object_radius_cm_)) {
            open.push_back(i);
        }
    }
    // Nothing to close or open, nothing to say: the character is read only then, not copied whole every pass.
    if (close.empty() && open.empty()) return;
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    for (const auto index : close) let_go_of_station(cs, client_key, index, who);
    int attempted = 0;
    for (const auto index : open) {
        if (attempted >= world_object_opens_per_tick_) break;
        const auto& site = station_sites_[index];
        if (!cs.population_channels.may_open(site.placement.actor.ObjectId)) continue;
        // The first station of a place this connection opens says how full
        // the channel pool is (docs/crafting.md R7: a place is up to 19
        // stations, its boards and its NPCs).
        const bool first_here = std::none_of(cs.station_views.begin(), cs.station_views.end(), [&](const auto& v) {
            return v.second.opened && station_sites_[v.first].place == site.place;
        });
        const auto channel = acquire_channel(cs, site.placement.actor.ObjectId);
        if (!channel) {
            if (!cs.station_channel_refused)
                spdlog::warn("{} {} waits for a channel for {}: the pool gives none (open {}, closing {}, retired {}, "
                             "stranded {}); config/crafting.json's station_places can stand fewer", site.tag(),
                             station_label(site), who, cs.population_channels.open(), cs.population_channels.closing(),
                             cs.population_channels.retired(), cs.population_channels.stranded());
            cs.station_channel_refused = true;
            break;
        }
        auto& view = cs.station_views[index];
        std::string said;
        if (view.fragments.empty()) {
            const auto sequence = next_open_sequence(cs, channel, view.reopen);
            aoc::net::CraftingStationMaps maps;
            if (trade_settings().station_ic_maps == "viewer" && state)
                maps.viewer = aoc::protocol::emit::CharacterGuidCodec::parse(state->identity.id);
            said = maps.viewer ? "the viewer in the IC maps" : "the IC maps empty";
            // A profession station's h15 as config/crafting.json says now,
            // and which it is: without one a Scribing or Weaponsmithing
            // station stays Busy and F sends nothing.
            auto placement = site.placement;
            if (site.def) {
                placement.input_states = station_input_states(site);
                said += station_h15_said(site);
            }
            view.fragments = aoc::net::CraftingStationEmitter::build_open(placement, channel, sequence, maps);
        }
        ++attempted;
        if (deliver_open(cs, client_key, channel, view)) {
            cs.station_channel_refused = false;
            spdlog::info("{} {} opens for {} ch={} actor={:#x}{}{}", site.tag(), station_label(site), who, channel,
                         site.placement.actor.ObjectId, said.empty() ? "" : " (" + said + ")",
                         view.reopen ? " (reopen)" : "");
            if (first_here)
                spdlog::info("[Craft] {} reaches {}'s stations: population channels open {}, closing {}, retired "
                             "{}, stranded {}", who, site.place_name, cs.population_channels.open(),
                             cs.population_channels.closing(), cs.population_channels.retired(),
                             cs.population_channels.stranded());
        } else {
            spdlog::warn("{} {} to {} paused after {} fragments; retry next tick", site.tag(), station_label(site),
                         who, view.next);
        }
    }
}

bool GameServer::let_go_of_station(ClientState& cs, const std::string& client_key, size_t index, const std::string& who) {
    const auto& site = station_sites_[index];
    const auto actor = site.placement.actor.ObjectId;
    const auto channel = channel_for(cs, actor, 0);
    if (!channel || !send_channel_close(cs, cs.addr, client_key, channel, CloseKept::Kept)) return false;
    spdlog::info("{} {} closes for {} ch={} actor={:#x}", site.tag(), station_label(site), who, channel, actor);
    release_channel(cs, actor);
    cs.station_views.erase(index);
    if (cs.station_window && cs.station_window->station == index) cs.station_window.reset();
    return true;
}

aoc::protocol::emit::RuntimeTaxDetails GameServer::station_tax(const StationSite& site, const std::string& character_id) {
    const auto& crafting = trade_catalog().crafting();
    aoc::protocol::emit::RuntimeTaxDetails tax{.unlocked = true, .use_override = true};
    tax.record = crafting.tax_record ? static_cast<int64_t>(crafting.tax_record) : aoc::protocol::emit::CraftingCodec::kTaxDefaultValue;
    double percent = trade_settings().craft_tax_percent;
    if (node_taxes_ && site.placement.node) {
        const auto node_id = static_cast<int64_t>(site.placement.node);
        percent = static_cast<double>(node_taxes_->station_tax(node_id, site.placement.class_path).tax_percent) *
                  static_cast<double>(node_tax_modifier(character_id, node_id));
    }
    tax.tax_percent = aoc::protocol::emit::CraftingCodec::wire_tax_percent(percent);
    tax.owning_node_tax_percent = 0;
    return tax;
}

bool GameServer::handle_station_interact(ClientState& cs, const std::string& client_key,
                             const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    namespace emit = aoc::protocol::emit;
    size_t index = station_sites_.size();
    for (size_t i = 0; i < station_sites_.size(); ++i) {
        const auto ic = aoc::net::CraftingStationEmitter::interactable(station_sites_[i].placement.actor);
        if (ic.ObjectId == request.interactable.ObjectId && ic.ServerId == request.interactable.ServerId &&
            ic.Randomizer == request.interactable.Randomizer)
            index = i;
    }
    if (index == station_sites_.size()) return false;
    const auto& site = station_sites_[index];
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    spdlog::info("{} {} presses F on {} (ZoneID {})", site.tag(), who, station_label(site),
                 request.zone_id ? std::to_string(*request.zone_id) : std::string("none sent"));
    const auto view = cs.station_views.find(index);
    if (view == cs.station_views.end() || !view->second.opened) {
        spdlog::info("{} {} is not open to {}; ignored", site.tag(), station_label(site), who);
        return true;
    }
    const auto& crafting = trade_catalog().crafting();
    const auto distance = distance_to_station(cs, site);
    const double reach = station_reach_cm(site);
    if (!distance || *distance > reach) {
        spdlog::info("{} {} asks {} for its window from {}, past its {:.0f} cm; refused", site.tag(), who,
                     station_label(site), distance ? fmt::format("{:.0f} cm", *distance) : std::string("nowhere known"),
                     reach);
        return true;
    }
    // The window: the client lists a profession station's recipes itself,
    // from the station definition its class names. At a processing station
    // the 192 carries the player's jobs there, each as it is now (C3,
    // processing_jobs.inl); with none it is retail's empty open
    // (design generator).
    const auto tax = station_tax(site, state ? state->identity.id : std::string{});
    std::vector<emit::StationCraftItemState> jobs;
    std::string jobs_said;
    if (site.processing() && state) jobs_said = processing_states_at(cs, client_key, *state, index, jobs);
    const auto parameters = emit::CraftingCodec::open_station_ui_parameters(site.placement.actor, tax, jobs);
    if (!send_controller_rpc(cs, cs.addr, client_key, emit::CraftingCodec::kClientOpenCraftingStationUI, parameters)) {
        spdlog::warn("{} The window of {} could not be sent to {}", site.tag(), station_label(site), who);
        return true;
    }
    cs.station_window = ClientState::StationWindow{index, std::chrono::steady_clock::now()};
    // Retail's processing station F lists the node's warehouse after its 192 (ranger pkt101, then pkt110): the claim dialog's Warehouse
    // button needs it (processing_warehouse.inl). The starting places have one too (design/warehouses.json's _StartingArea defs).
    if (site.processing())
        list_station_warehouse(cs, client_key, site.placement.node, {site.placement.x_cm, site.placement.y_cm, site.placement.z_cm});
    std::string what;
    if (const auto* packing = packing_def(site)) {
        // The construction crates: every recipe 225 copper before tax.
        const auto listed = crafting_recipes().recipes_of(packing->id);
        what = fmt::format("{} ({}), {} construction-crate recipes from recipe set {} {:#x}, listed by the client; "
                           "the fee {} a crate", site.class_name(), packing->name, listed.size(),
                           packing->recipe_set_name, packing->recipe_set,
                           listed.empty() ? std::string("unknown: no recipe is loaded")
                                          : money_text(emit::CraftingCodec::unit_fee(listed.front()->fee_copper, tax)));
    } else if (site.def) {
        what = fmt::format("{}, {} recipes ({} basic) from recipe set {} {:#x}, listed by the client{}",
                           site.class_name(), site.def->recipes, site.def->basic_recipes, site.def->recipe_set_name,
                           site.def->recipe_set, jobs_said.empty() ? std::string{} : "; " + jobs_said);
    } else if (!site.harbour.empty()) {
        what = harbour_station_words(site);  // docs/harbours.md 8.2
    } else if (site.kind == aoc::world::StationKind::CommodityStarter) {
        what = "the starter crate's fee is " + money_text(emit::CraftingCodec::unit_fee(crafting.fee_copper, tax));
    } else {
        what = "its construction crates cannot be packed: design/crafting-stations.json has not its class's "
               "definition (design/trade-routes.json station_def)";
    }
    spdlog::info("{} {} opens {} (ClientOpenCraftingStationUI, {} bits, station actor={:#x}, TaxPercent {} "
                 "({:#010x})): {}",
                 site.tag(), who, station_label(site), parameters.bit_pos(), site.placement.actor.ObjectId,
                 tax.tax_percent, std::bit_cast<uint32_t>(tax.tax_percent), what);
    return true;
}

bool GameServer::send_interrupt_craft(ClientState& cs, const std::string& client_key) {
    namespace emit = aoc::protocol::emit;
    return send_controller_rpc(cs, cs.addr, client_key, emit::CraftingCodec::kClientInterruptCraft,
                               emit::CraftingCodec::interrupt_craft_parameters())
        .has_value();
}

void GameServer::refuse_craft(ClientState& cs, const std::string& client_key, const std::string& who, const std::string& callout,
                  const std::string& why, bool interrupt, std::string_view tag) {
    const bool shown = send_trade_callout(cs, client_key, callout);
    const bool interrupted = interrupt && send_interrupt_craft(cs, client_key);
    spdlog::info("{} {} is refused a craft: {} -- \"{}\"{}{}", tag, who, why, callout,
                 shown ? "" : " (the callout could not be sent)",
                 !interrupt ? "" : interrupted ? " (174 sent)" : " (174 could not be sent)");
}

uint8_t GameServer::item_rarity(uint64_t item, uint32_t quality) {
    try {
        return design_catalogs().definitions.rarity(item, quality);
    } catch (const std::exception&) {
        return 0;
    }
}

aoc::world::StationCraftOutcome GameServer::plan_craft(size_t index, const aoc::protocol::emit::StartCraft& request,
                                           const aoc::items::InventorySnapshot& inventory) {
    const auto& site = station_sites_[index];
    const auto& catalog = trade_catalog();
    const auto* outpost = catalog.outpost(site.outpost);
    return aoc::world::plan_station_craft(catalog, *outpost, site.kind, request, inventory,
                                          trade_settings().station_requires_materials,
                                          [this](uint64_t item, uint32_t quality) { return item_rarity(item, quality); },
                                          [this](uint64_t item) { return item_display_name(item); });
}

std::string GameServer::craft_takes_text(const aoc::world::StationCraftPlan& plan) {
    std::string out;
    for (const auto& taken : plan.takes)
        out += (out.empty() ? "" : ", ") + item_display_name(taken.item) +
               (taken.certificate ? fmt::format(" (quality {})", taken.quality)
                                  : fmt::format(" x{}", taken.quantity));
    return out;
}

std::optional<size_t> GameServer::crafting_station_of(const ClientState& cs, const aoc::protocol::emit::StartCraft& request,
                                          std::string& why) const {
    if (!cs.station_window) {
        why = "no station's window is open to this connection";
        return std::nullopt;
    }
    const auto index = cs.station_window->station;
    if (index >= station_sites_.size()) {
        why = "the station's window is gone";
        return std::nullopt;
    }
    const auto& actor = station_sites_[index].placement.actor;
    if (!request.station || request.station->ObjectId != actor.ObjectId || request.station->ServerId != actor.ServerId ||
        request.station->Randomizer != actor.Randomizer) {
        why = request.station ? fmt::format("the 943 names station {:#x}, the window is {:#x}'s",
                                            request.station->ObjectId, actor.ObjectId)
                              : std::string("the 943 names no station");
        return std::nullopt;
    }
    const auto view = cs.station_views.find(index);
    if (view == cs.station_views.end() || !view->second.opened) {
        why = "the station is no longer open to this connection";
        return std::nullopt;
    }
    return index;
}

void GameServer::handle_start_craft(ClientState& cs, const sockaddr_in&, const std::string& client_key, const uint8_t* data,
                        size_t data_len, size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    const std::string who = state->identity.name;
    const auto request = emit::CraftingCodec::read_start_craft(data, data_len, pos, payload_bits);
    if (!request)
        return refuse_craft(cs, client_key, who, "The craft could not be read.",
                            fmt::format("a ServerStartCraft (943) of {} bits this server cannot read", payload_bits),
                            true);
    const std::string transaction =
        request->transaction ? emit::CraftingCodec::transaction_hex(*request->transaction) : std::string("none");
    std::string why;
    const auto index = crafting_station_of(cs, *request, why);
    const auto* at = index ? &station_sites_[*index] : nullptr;
    const auto* recipe = at && recipes_def(*at) ? crafting_recipes().recipe(request->recipe) : nullptr;
    spdlog::info("{} {} asks to craft recipe {:#x}{} x{} (ServerStartCraft, transaction {}, {} general, {} tag "
                 "cost(s)){}", at ? at->tag() : "[Trade]", who, request->recipe,
                 recipe ? " " + recipe->name : std::string{}, request->quantity, transaction, request->general.size(),
                 request->tags.size(), request->quantity > 1 ? "; one is made now, the client asks for the next" : "");
    if (!index) return refuse_craft(cs, client_key, who, "The station's window is closed.", why, true);
    const auto& site = station_sites_[*index];
    if (refused_while_dead(cs, client_key, "craft")) {
        if (!site.processing()) send_interrupt_craft(cs, client_key);
        return;
    }
    // A harbour's Commodity Station packs a harbour crate (docs/harbours.md 8.2).
    if (!site.harbour.empty()) return start_harbour_craft(cs, client_key, *state, *index, *request);
    // A Crate Packing station packs a construction crate as a crafting
    // station makes an item (C2, docs/crafting.md "Construction crates as
    // built"): planned by its definition's recipes, the crate onto the back.
    // A profession station: a crafting one makes the item (C2); a processing
    // one queues a job (C3, processing_jobs.inl) -- its refusals send no 174,
    // its window holds no craft under way to interrupt.
    if (packing_def(site)) return start_fast_craft(cs, client_key, *state, *index, *request);
    if (!site.def && site.kind != aoc::world::StationKind::CommodityStarter)
        return refuse_craft(cs, client_key, who, "This station cannot pack crates.",
                            fmt::format("{} ({}): design/crafting-stations.json has not its class's definition; "
                                        "recipe {:#x}", station_label(site), site.class_name(), request->recipe),
                            true, "[Craft]");
    if (site.def) {
        if (site.def->category == aoc::world::StationCategory::Crafting)
            return start_fast_craft(cs, client_key, *state, *index, *request);
        if (site.processing()) return start_processing_job(cs, client_key, *state, *index, *request);
        return refuse_craft(cs, client_key, who, "This station crafts nothing.",
                            fmt::format("{} ({}) is a {} station with no recipe this server makes; recipe {:#x}",
                                        station_label(site), site.class_name(),
                                        aoc::world::station_category_name(site.def->category), request->recipe),
                            true, "[Craft]");
    }
    const auto& crafting = trade_catalog().crafting();
    const auto distance = distance_to_station(cs, site);
    if (!distance || *distance > crafting.reach_cm())
        return refuse_craft(cs, client_key, who, "You are too far from the station.",
                            distance ? fmt::format("{:.0f} cm from {}, past its {:.0f}", *distance,
                                                   station_label(site), crafting.reach_cm())
                                     : "where the player stands is not known",
                            true);
    if (cs.station_craft)
        return refuse_craft(cs, client_key, who, "A craft is under way already.", "one at a time", true);
    if (!request->transaction)
        return refuse_craft(cs, client_key, who, "The craft could not be read.", "the 943 names no transaction", true);
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(state->identity.id);
    } catch (const std::exception& ex) {
        return refuse_craft(cs, client_key, who, "Your bags could not be read.",
                            std::string("the inventory was not read: ") + ex.what(), true);
    }
    if (!inventory)
        return refuse_craft(cs, client_key, who, "Your bags could not be read.", "no stored inventory", true);
    const auto outcome = plan_craft(*index, *request, *inventory);
    if (const auto* refusal = std::get_if<aoc::world::StationCraftRefusal>(&outcome))
        return refuse_craft(cs, client_key, who, refusal->callout, refusal->why, true);
    const auto& plan = std::get<aoc::world::StationCraftPlan>(outcome);
    const auto fee = emit::CraftingCodec::unit_fee(crafting.fee_copper, station_tax(site, state->identity.id));  // one crate
    if (!stored_.wallet_restored(state->identity.id))
        return refuse_craft(cs, client_key, who, "Your purse could not be read; nothing was crafted.",
                            "the stored wallet was not read this session", true);
    const uint64_t copper = copper_currency();
    const auto held = state->currencies.contains(copper) ? state->currencies.at(copper) : 0;
    if (held < fee)
        return refuse_craft(cs, client_key, who, aoc::net::StationCraft::short_of_copper(static_cast<int64_t>(fee)),
                            fmt::format("the fee {} and the purse holds {}", money_text(fee), money_text(held)), true);
    const auto now = std::chrono::steady_clock::now();
    const auto seconds = trade_settings().craft_seconds;
    cs.station_craft = ClientState::StationCraft{
        *index, *request, fee, now,
        now + std::chrono::milliseconds(static_cast<int64_t>(std::llround(seconds * 1000.0)))};
    spdlog::info("[Trade] {} starts packing {} at {}: transaction {}, quality {} from {}{}, the fee {}; done in {} s",
                 who, plan.outpost->crate_name, station_label(site), transaction, plan.crate_quality,
                 craft_takes_text(plan),
                 plan.skipped.empty() ? std::string{}
                                      : fmt::format(" ({} named and not taken: materials are not required)",
                                                    plan.skipped.size()),
                 money_text(fee), seconds);
    if (seconds <= 0) settle_station_craft(cs, client_key);
}

void GameServer::settle_station_craft(ClientState& cs, const std::string& client_key) {
    namespace emit = aoc::protocol::emit;
    if (!cs.station_craft || std::chrono::steady_clock::now() < cs.station_craft->due) return;
    const auto craft = *cs.station_craft;
    cs.station_craft.reset();
    const auto state = character_states_.snapshot(client_key);
    if (!state || craft.station >= station_sites_.size()) return;
    const std::string who = state->identity.name;
    const std::string& id = state->identity.id;
    const auto& site = station_sites_[craft.station];
    // A profession station's (C2), and a construction crate's.
    if (recipes_def(site)) return settle_fast_craft(cs, client_key, *state, craft);
    const std::string transaction = emit::CraftingCodec::transaction_hex(*craft.request.transaction);
    // Retail's crafting actor stops a craft when its crafter walks off
    // (OnCrafterMovementUpdate, and 174); the sale's 10 m is the rule here.
    const auto distance = distance_to_station(cs, site);
    if (!distance || *distance > 1000)
        return refuse_craft(cs, client_key, who, "You walked away from the station; nothing was crafted.",
                            distance ? fmt::format("{:.0f} cm from {} when the craft was due", *distance,
                                                   station_label(site))
                                     : "where the player stands is not known",
                            true);
    if (refused_while_dead(cs, client_key, "finish a craft")) {
        send_interrupt_craft(cs, client_key);
        return;
    }
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(id);
    } catch (const std::exception& ex) {
        return refuse_craft(cs, client_key, who, "Your bags could not be read; nothing was crafted.",
                            std::string("the inventory was not read when the craft was due: ") + ex.what(), true);
    }
    if (!inventory)
        return refuse_craft(cs, client_key, who, "Your bags could not be read; nothing was crafted.",
                            "no stored inventory when the craft was due", true);
    const auto outcome = plan_craft(craft.station, craft.request, *inventory);
    if (const auto* refusal = std::get_if<aoc::world::StationCraftRefusal>(&outcome))
        return refuse_craft(cs, client_key, who, refusal->callout, "when the craft was due, " + refusal->why, true);
    const auto& plan = std::get<aoc::world::StationCraftPlan>(outcome);
    // The fee and the crate in ONE transaction (docs/persistence.md "Database functions"): the inventory save
    // carries economy.adjust(-fee), so the materials, the crate and the fee are stored together or not at all. The
    // purse takes the stored balance after the commit.
    const uint64_t copper = copper_currency();
    std::vector<aoc::items::InventorySession::Take> takes;
    for (const auto& taken : plan.takes) takes.push_back({taken.instance_id, taken.quantity});
    aoc::items::EquipmentService::SlotGrant made;
    uint64_t purse = 0;
    try {
        purse = stored_.store_with_money(postgres_inventory(), id, copper, -static_cast<int64_t>(craft.fee), {aoc::storage::pg::MoneyReason::StationFee}, [&] {
            postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Craft}, [&] {
                made = equipment_service().craft_equipped(id, state->identity.class_name, kBackpackStorage.capacity, takes,
                                                          plan.outpost->crate, aoc::items::EquipSlot::CargoHold,
                                                          plan.crate_quality,
                                                          aoc::items::CrateOrigin{random_item_instance_id(), plan.origin_node},
                                                          &GameServer::random_item_instance_id, fdatetime_now_ticks());
            });
        });
    } catch (const aoc::storage::pg::DatabaseError& ex) {
        if (ex.is(aoc::storage::pg::kInsufficientFunds))
            return refuse_craft(cs, client_key, who, aoc::net::StationCraft::short_of_copper(static_cast<int64_t>(craft.fee)),
                                "the stored purse no longer covers the fee when the craft was due (AR001)", true);
        return refuse_craft(cs, client_key, who, "The station could not pack the crate.",
                            std::string("the craft could not be stored, the fee neither: ") + ex.what(), true);
    } catch (const std::exception& ex) {
        // The store's refusal is told by the mapping a node's pack and a harbour's use (net::store_refusal_callout). The fast
        // craft's taken slot, "Only one crate may be carried.", is the plan's: plan_station_craft refuses a crate on the back
        // first, in those words, against the bags read above.
        return refuse_craft(cs, client_key, who, aoc::net::store_refusal_callout(ex.what()),
                            std::string("the inventory refused the craft: ") + ex.what(), true);
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);
    if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Craft, id, plan.outpost->crate_name, plan.outpost->crate_name, aoc::drop_log::items_of(made.item));

    // The events: the Removes in the plan's order, then the crate's Add with the 943's transaction. They are a craft's events
    // as every station tells them (aoc::world::craft_storage_events, as settle_fast_craft calls it): the character the
    // instigator, the Removes ranked by the plan's takes, the toast saying the count moved. This function ranks, toasts and
    // diffs nothing of its own. A pack has one Remove a stack taken and one Add, the crate, in a slot of its own.
    const std::string instigator = emit::CharacterGuidCodec::parse(id) ? id : "";
    const std::vector<std::string> taken_ids = aoc::world::craft_taken_ids(plan.takes);
    std::vector<std::string> made_ids{made.item.id};   // the crate first: its Add carries the 943's transaction
    for (const auto& item : made.made) made_ids.push_back(item.id);
    std::vector<emit::BunchWriter> removes, adds;
    bool described = true;
    try {
        const auto events = aoc::world::craft_storage_events(
            storage_event_replies(cs, client_key), made.before, made.inventory, instigator, taken_ids, made_ids,
            transaction, [this](const emit::PlainItemWireState& item, uint8_t type) { return loot_toast(item, type); });
        for (const auto& event : events) {
            const bool add = event.event_type == static_cast<uint8_t>(emit::ItemStorageEventCodec::EventType::Add);
            (add ? adds : removes).push_back(emit::ItemStorageEventCodec::encode(event));
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] What {}'s craft moved cannot be described as storage events: {}", who, ex.what());
        described = false;
    }
    const auto send_all = [&](const std::vector<emit::BunchWriter>& events) {
        for (const auto& parameters : events)
            if (!send_controller_rpc(cs, cs.addr, client_key, kClientReceiveStorageEvent, parameters)) return false;
        return true;
    };
    if (described) described = send_all(removes);
    const auto& catalog = trade_catalog();
    const bool called = send_controller_rpc(cs, cs.addr, client_key, emit::VendorCodec::kClientShowCurrencyCallout,
                                            emit::VendorCodec::currency_callout_parameters(
                                                catalog.money_tier() ? catalog.money_tier()
                                                                     : emit::VendorCodec::kMoneyTier,
                                                -static_cast<int64_t>(craft.fee)))
                            .has_value();
    // The Drop Crate button brackets the crate's Add, after the 266, as a node pack's does (INFERRED: design generator:38 and :43; docs/trading.md
    // "The Drop Crate button"). Asked once, stored nowhere; a 213 the client did not get leaves the pack as it is.
    described = bracket_crate_add(cs, cs.addr, client_key, id, [&] { return described && send_all(adds); }).added;
    if (!described) cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
    if (const auto now = character_states_.snapshot(client_key)) replicate_wallet(cs, cs.addr, client_key, *now);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                          craft.started_at);
    spdlog::info("[Trade] {} packs {} (quality {}, crate {}) at {}: took {}{}, the fee {}, {} left; transaction {}, "
                 "{} ms after the 943{}", who, plan.outpost->crate_name, plan.crate_quality,
                 made.item.crate ? made.item.crate->crate_guid : "", station_label(site), craft_takes_text(plan),
                 plan.skipped.empty() ? std::string{} : fmt::format(" ({} named and not held)", plan.skipped.size()),
                 money_text(craft.fee), money_text(purse), transaction, ms.count(),
                 called ? "" : " (the 266 callout could not be sent)");
    for (const auto& skipped : plan.skipped) spdlog::info("[Trade]   not taken: {}", skipped);
    sync_trader_sell_crate(cs, client_key, trader_back_of(made.inventory));
}

void GameServer::handle_interrupt_station_craft(ClientState& cs, const std::string& client_key, const uint8_t* data,
                                    size_t data_len, size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const auto interrupt = emit::CraftingCodec::read_interrupt_station_craft(data, data_len, pos, payload_bits);
    if (!interrupt) {
        spdlog::warn("[Trade] {} sent a ServerInterruptStationCraft (696) of {} bits this server cannot read; ignored",
                     who, payload_bits);
        return;
    }
    const auto named = interrupt->station ? fmt::format("station {:#x}", interrupt->station->ObjectId)
                                          : std::string("no station");
    // A harbour crate being packed (docs/harbours.md 8.2, harbours.inl).
    if (cs.harbour_craft && cs.harbour_craft->station < station_sites_.size()) {
        const auto& packing = station_sites_[cs.harbour_craft->station];
        const auto& at = packing.placement.actor;
        if (!interrupt->station || (interrupt->station->ObjectId == at.ObjectId &&
                                    interrupt->station->ServerId == at.ServerId &&
                                    interrupt->station->Randomizer == at.Randomizer)) {
            cs.harbour_craft.reset();
            spdlog::info("[Harbour] {} closes the packing window mid-craft at {} (696, {}); the crate is not packed",
                         who, station_label(packing), named);
            return;
        }
    }
    if (!cs.station_craft || cs.station_craft->station >= station_sites_.size()) {
        spdlog::info("[Trade] {} interrupts the craft (696, {}), but none is under way", who, named);
        cs.station_craft.reset();
        return;
    }
    const auto& actor = station_sites_[cs.station_craft->station].placement.actor;
    if (interrupt->station && (interrupt->station->ObjectId != actor.ObjectId ||
                               interrupt->station->ServerId != actor.ServerId ||
                               interrupt->station->Randomizer != actor.Randomizer)) {
        spdlog::info("[Trade] {} interrupts the craft (696) at {}, but the craft under way is at {:#x}; kept", who,
                     named, actor.ObjectId);
        return;
    }
    const std::string transaction = cs.station_craft->request.transaction
                                        ? emit::CraftingCodec::transaction_hex(*cs.station_craft->request.transaction)
                                        : std::string("none");
    const auto& interrupted = station_sites_[cs.station_craft->station];
    const auto site = station_label(interrupted);
    cs.station_craft.reset();
    spdlog::info("{} {} interrupts the craft (696) at {}: transaction {} dropped, nothing {} or taken",
                 interrupted.tag(), who, site, transaction, interrupted.def ? "made" : "packed");
}

aoc::world::RecipeCraftItems GameServer::recipe_craft_items() {
    aoc::world::RecipeCraftItems items;
    items.rarity_of = [this](uint64_t item, uint32_t quality) { return item_rarity(item, quality); };
    items.name_of = [this](uint64_t item) { return item_display_name(item); };
    items.tags_of = [this](uint64_t item) -> const std::vector<std::string>* {
        try {
            return &design_catalogs().definitions.at(item).item_type_tags;
        } catch (const std::exception&) {
            return nullptr;
        }
    };
    items.filter_tags_of = [this](uint64_t item) { return crafting_recipes().filter_tags(item); };
    items.is_crate = [this](uint64_t item) { return item_goes_on_back(item); };
    items.definition_of = [this](uint64_t item) -> const aoc::items::ItemDefinition* {
        try {
            return &design_catalogs().definitions.at(item);
        } catch (const std::exception&) {
            return nullptr;
        }
    };
    return items;
}

bool GameServer::item_goes_on_back(uint64_t item) {
    try {
        return aoc::items::carried_on_back(design_catalogs().definitions, item);
    } catch (const std::exception&) {
        return false;
    }
}

aoc::world::RecipeCraftOutcome GameServer::plan_profession_craft(size_t index, const std::string& character_id,
                                                     const aoc::protocol::emit::StartCraft& request,
                                                     const aoc::items::InventorySnapshot& inventory,
                                                     std::optional<uint64_t> purse, uint32_t units,
                                                     const std::function<uint32_t(uint32_t)>* preflight_pick) {
    const auto& site = station_sites_[index];
    const auto* place = crafting_catalog().place(site.place);
    const auto* def = recipes_def(site);
    if (!def || !place)
        return aoc::world::RecipeCraftRefusal{"This station cannot craft.",
                                              station_label(site) + (def ? " stands at no place design/crafting-stations.json has"
                                                                         : " has no definition")};
    if (crafting_recipes().empty())
        return aoc::world::RecipeCraftRefusal{"This station's recipes are not loaded.",
                                              "design/crafting-station-recipes.json was not loaded"};
    const auto& settings = crafting_settings();
    aoc::world::RecipeCraftRules rules;
    rules.materials_required = settings.materials_required;
    rules.allow_learnable = settings.learnable_recipes == "allow";
    rules.known_recipes = &stored_.known_recipes(character_id);  // the recipe book, read at login (recipe_book.inl)
    rules.tax = station_tax(site, character_id);
    rules.purse = purse;
    rules.units = units;
    rules.pick = [](uint32_t n) {
        static std::mt19937 picks{static_cast<uint32_t>(aoc::util::random_seed64())};
        return std::uniform_int_distribution<uint32_t>(0, n - 1)(picks);
    };
    if (preflight_pick) rules.pick = *preflight_pick;
    rules.money = [](uint64_t copper) { return money_text(copper); };
    auto outcome = aoc::world::plan_recipe_craft(crafting_recipes(), *def, *place, request, inventory, rules,
                                                 recipe_craft_items());
    // Artisan_Crafting_*_Quality raises the made item, not the XP band and
    // not a crate (those stay at the captured quality). A processing plan
    // has no _Quality sibling, so this adds nothing there.
    if (auto* plan = std::get_if<aoc::world::RecipeCraftPlan>(&outcome)) {
        if (!plan->recipe) return outcome;
        const auto bonus = crafting_quality_bonus(character_id, *plan->recipe);
        if (bonus > 0)
            for (auto& output : plan->outputs)
                if (!output.crate && output.quality > 0) output.quality = aoc::world::crafted_quality(output.quality, bonus);
    }
    return outcome;
}

aoc::world::RecipeCraftOutcome GameServer::preflight_profession_craft(size_t index, const std::string& character_id,
        const std::string& class_name, const aoc::protocol::emit::StartCraft& request,
        const aoc::items::InventorySnapshot& inventory, uint64_t purse, uint32_t units, bool processing) {
    using Service = aoc::items::EquipmentService;
    using Refusal = aoc::world::RecipeCraftRefusal;
    try {
        const auto* recipe = crafting_recipes().recipe(request.recipe);
        if (!recipe) return Refusal{"This station does not make that.", "Unknown recipe"};
        if (recipe->outputs.size() > Service::kMaxCapacityOutputs)
            throw std::invalid_argument("Too many capacity outputs");
        // Every non-All output is reachable in the legacy fast selector. Processing's weighted
        // selector can have unreachable rows; validate only its enumerated selections below.
        if (!processing)
            for (const auto& output : recipe->outputs)
                if (!units || !output.count || static_cast<uint64_t>(output.count) * units > UINT32_MAX)
                    throw std::invalid_argument("Invalid or overflowing MAIN output quantity");
        const auto random_count = static_cast<size_t>(std::count_if(recipe->outputs.begin(), recipe->outputs.end(), [](const auto& output) {
            return output.selection != "All";
        }));
        std::vector<std::vector<size_t>> scenarios;
        if (processing) {
            std::vector<aoc::world::CraftRewardSelection> selections;
            for (const auto& output : recipe->outputs)
                selections.push_back({output.selection, output.reward_group, output.reward_index, output.weight, output.number_to_select});
            scenarios = aoc::net::StationCraft::main_output_scenarios(selections);
        } else if (random_count) {
            for (size_t i = 0; i < random_count; ++i) scenarios.push_back({i});
        } else scenarios.emplace_back();
        std::optional<aoc::world::RecipeCraftPlan> witness;
        for (const auto& selected : scenarios) {
            if (processing)
                for (const auto i : selected)
                    if (!units || !recipe->outputs[i].count ||
                        static_cast<uint64_t>(recipe->outputs[i].count) * units > UINT32_MAX)
                        throw std::invalid_argument("Invalid or overflowing MAIN output quantity");
            const std::function<uint32_t(uint32_t)> pick = [&](uint32_t n) {
                const auto branch = processing || selected.empty() ? 0 : selected.front();
                if (branch >= n) throw std::invalid_argument("Invalid legacy MAIN branch");
                return static_cast<uint32_t>(branch);
            };
            auto outcome = plan_profession_craft(index, character_id, request, inventory, purse, units, &pick);
            if (const auto* refusal = std::get_if<Refusal>(&outcome)) return *refusal;
            auto plan = std::get<aoc::world::RecipeCraftPlan>(std::move(outcome));
            if (!processing) {
                // FastCraft (AFastCraftingActor::CanPlayerCraft protocol-ref -> protocol-ref(..., dl=1)):
                // check bag space at placement, building each output as settle_fast_craft does (fast_craft_output)
                // with the plan's takes taken off first (#1584). Processing queues skip this check: retail's
                // AProcessingStationActor::CanPlayerCraft (protocol-ref) passes edx=0 to protocol-ref, which jumps
                // past Failed_InventorySpace (protocol-ref: cmp dil, 1; jne protocol-ref); claim-time checks stay
                // authoritative (#1584/#1589/#1592/#1596/#1603).
                std::vector<Service::CraftOutput> main;
                const bool tools_worn = crafting_settings().tool_destination == "equipment";
                for (const auto& output : plan.outputs) {
                    std::optional<aoc::items::EquipSlot> tool_slot;
                    if (output.equipment && !output.crate && tools_worn)
                        tool_slot = equipment_service().equip_slot_for(class_name, {output.item, 0}, &inventory);
                    main.push_back(aoc::world::fast_craft_output(output.item, output.count, output.quality, output.crate, tool_slot));
                }
                std::vector<aoc::items::InventorySession::Take> takes;
                for (const auto& taken : plan.takes) takes.push_back({taken.instance_id, taken.quantity});
                if (const auto why = aoc::world::craft_output_capacity_refusal(equipment_service(), inventory, class_name,
                        main, nullptr, units, plan.quality, aoc::world::kWorldProcessingClaim, takes))
                    return Refusal{"Your bags have no room for it; nothing was crafted.", *why};
            }
            if (!witness) witness = std::move(plan);
        }
        if (!witness) throw std::invalid_argument("No reachable MAIN output");
        return std::move(*witness);
    } catch (const std::invalid_argument& ex) {
        // Not a capacity answer: a recipe this preflight cannot enumerate or plan (a quantity no craft takes, a reward
        // selection it does not model). Told as the planner tells it, the words it had before the preflight stood in
        // front of it; where the planner makes it, the recipe cannot be crafted here, and is not a full bag.
        try {
            const std::function<uint32_t(uint32_t)> first = [](uint32_t) { return 0u; };   // no draw: only its refusal is read
            const auto outcome = plan_profession_craft(index, character_id, request, inventory, purse, units, &first);
            if (const auto* refusal = std::get_if<Refusal>(&outcome)) return *refusal;
        } catch (const std::invalid_argument&) {
        }
        return Refusal{"This recipe cannot be crafted here.", ex.what()};   // world/recipe_craft.h:304's words
    }
}

std::string GameServer::recipe_takes_text(const aoc::world::RecipeCraftPlan& plan) {
    std::string out;
    for (const auto& taken : plan.takes)
        out += (out.empty() ? "" : ", ") + item_display_name(taken.item) + fmt::format(" x{}", taken.quantity);
    return out.empty() ? std::string("nothing") : out;
}

std::string GameServer::recipe_makes_text(const aoc::world::RecipeCraftPlan& plan) {
    std::string out;
    for (const auto& output : plan.outputs)
        out += (out.empty() ? "" : ", ") + item_display_name(output.item) + fmt::format(" x{}", output.count);
    return out;
}

void GameServer::start_fast_craft(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                      size_t index, const aoc::protocol::emit::StartCraft& request) {
    namespace emit = aoc::protocol::emit;
    const auto& site = station_sites_[index];
    const std::string& who = state.identity.name;
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        refuse_craft(cs, client_key, who, callout, why, true, "[Craft]");
    };
    const auto& settings = crafting_settings();
    if (!settings.fast_craft)
        return refuse("Crafting is switched off on this server.", "config/crafting.json's fast_craft is off");
    const auto distance = distance_to_station(cs, site);
    const double reach = station_reach_cm(site);
    if (!distance || *distance > reach)
        return refuse("You are too far from the station.",
                      distance ? fmt::format("{:.0f} cm from {}, past its {:.0f}", *distance, station_label(site), reach)
                               : std::string("where the player stands is not known"));
    if (cs.station_craft) return refuse("A craft is under way already.", "one at a time");
    if (!request.transaction) return refuse("The craft could not be read.", "the 943 names no transaction");
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(state.identity.id);
    } catch (const std::exception& ex) {
        return refuse("Your bags could not be read.", std::string("the inventory was not read: ") + ex.what());
    }
    if (!inventory) return refuse("Your bags could not be read.", "no stored inventory");
    if (!stored_.wallet_restored(state.identity.id))
        return refuse("Your purse could not be read; nothing was crafted.",
                      "the stored wallet was not read this session");
    const uint64_t copper = copper_currency();
    const uint64_t held = state.currencies.contains(copper) ? state.currencies.at(copper) : 0;
    const auto outcome = preflight_profession_craft(index, state.identity.id, state.identity.class_name, request,
        *inventory, held, 1, false);
    if (const auto* refusal = std::get_if<aoc::world::RecipeCraftRefusal>(&outcome))
        return refuse(refusal->callout, refusal->why);
    const auto& plan = std::get<aoc::world::RecipeCraftPlan>(outcome);
    const auto now = std::chrono::steady_clock::now();
    const double seconds = plan.recipe->base_duration_s * settings.craft_time_scale;
    cs.station_craft = ClientState::StationCraft{
        index, request, plan.fee, now, now + std::chrono::milliseconds(static_cast<int64_t>(std::llround(seconds * 1000.0)))};
    spdlog::info("[Craft] {} starts crafting {} ({} {:#x}) at {}: transaction {}, takes {}, quality {}, the fee {}{}; "
                 "done in {} s", who, recipe_makes_text(plan), plan.recipe->name, plan.recipe->id, station_label(site),
                 emit::CraftingCodec::transaction_hex(*request.transaction), recipe_takes_text(plan), plan.quality,
                 money_text(plan.fee),
                 plan.skipped.empty() ? std::string{}
                                      : fmt::format(" ({} not taken: materials are not required)", plan.skipped.size()),
                 seconds);
    if (seconds <= 0) settle_station_craft(cs, client_key);
}

void GameServer::settle_fast_craft(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                       const ClientState::StationCraft& craft) {
    namespace emit = aoc::protocol::emit;
    const std::string& who = state.identity.name;
    const std::string& id = state.identity.id;
    const auto& site = station_sites_[craft.station];
    const std::string transaction = emit::CraftingCodec::transaction_hex(*craft.request.transaction);
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        refuse_craft(cs, client_key, who, callout, why, true, "[Craft]");
    };
    // Retail's crafting actor stops a craft when its crafter walks off
    // (OnCrafterMovementUpdate, and 174); the crate trade's 10 m here too.
    const auto distance = distance_to_station(cs, site);
    if (!distance || *distance > 1000)
        return refuse("You walked away from the station; nothing was crafted.",
                      distance ? fmt::format("{:.0f} cm from {} when the craft was due", *distance, station_label(site))
                               : std::string("where the player stands is not known"));
    if (refused_while_dead(cs, client_key, "finish a craft")) {
        send_interrupt_craft(cs, client_key);
        return;
    }
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(id);
    } catch (const std::exception& ex) {
        return refuse("Your bags could not be read; nothing was crafted.",
                      std::string("the inventory was not read when the craft was due: ") + ex.what());
    }
    if (!inventory) return refuse("Your bags could not be read; nothing was crafted.", "no stored inventory when due");
    const uint64_t copper = copper_currency();
    const uint64_t held = state.currencies.contains(copper) ? state.currencies.at(copper) : 0;
    const auto outcome = plan_profession_craft(craft.station, id, craft.request, *inventory, held);
    if (const auto* refusal = std::get_if<aoc::world::RecipeCraftRefusal>(&outcome))
        return refuse(refusal->callout, "when the craft was due, " + refusal->why);
    const auto& plan = std::get<aoc::world::RecipeCraftPlan>(outcome);
    std::vector<aoc::items::InventorySession::Take> takes;
    for (const auto& taken : plan.takes) takes.push_back({taken.instance_id, taken.quantity});
    std::vector<aoc::items::EquipmentService::CraftOutput> outputs;
    const bool tools_worn = crafting_settings().tool_destination == "equipment";
    bool crate = false;
    for (const auto& output : plan.outputs) {
        // preflight_profession_craft builds each output the same way (fast_craft_output): onto an equal stack held first
        // -- five Novice Scrolls of Strength crafted are one stack of 5. Inferred, as for a vendor's goods: no capture
        // shows a craft made while an equal stack was held, but retail's server puts a catch, a condensed Glint and a
        // reward onto the stack held (docs/inventory-domain.md "Grants top up an equal stack"). A crate never joins one
        // (its CrateGuid), nor a tool (MaxStackSize 1).
        std::optional<aoc::items::EquipSlot> tool_slot;
        if (output.equipment && !output.crate && tools_worn)
            tool_slot = equipment_service().equip_slot_for(state.identity.class_name, {output.item, 0}, &*inventory);
        auto made = aoc::world::fast_craft_output(output.item, output.count, output.quality, output.crate, tool_slot);
        if (output.crate) {
            // Onto the back or nowhere, at quality 0, with a CrateGuid of
            // its own and the station's node: retail's Winstead crate
            // (lumber pkt991) and Bonfire Trade Outpost's (pkt943).
            made.origin = aoc::items::CrateOrigin{random_item_instance_id(), site.placement.node};
            crate = true;
        }
        outputs.push_back(made);
    }
    // The fee and the outputs in ONE transaction (docs/persistence.md "Database functions"): the inventory save
    // carries economy.adjust(-fee). The purse takes the stored balance after the commit.
    aoc::items::EquipmentService::CraftResult made;
    uint64_t purse = 0;
    try {
        purse = stored_.store_with_money(postgres_inventory(), id, copper, -static_cast<int64_t>(plan.fee), {aoc::storage::pg::MoneyReason::StationFee}, [&] {
            postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Craft}, [&] {
                made = equipment_service().craft_items(id, state.identity.class_name, kBackpackStorage.capacity, takes,
                                                       outputs, &GameServer::random_item_instance_id,
                                                       fdatetime_now_ticks());
            });
        });
    } catch (const aoc::storage::pg::DatabaseError& ex) {
        if (ex.is(aoc::storage::pg::kInsufficientFunds))
            return refuse(aoc::net::StationCraft::short_of_copper(static_cast<int64_t>(plan.fee)),
                          "the stored purse no longer covers the fee when the craft was due (AR001)");
        return refuse("The station could not make it; nothing was crafted.",
                      std::string("the craft could not be stored, the fee neither: ") + ex.what());
    } catch (const std::exception& ex) {
        const std::string what = ex.what();
        return refuse(what == "The equipment slot it goes into is taken" ? "Only one crate may be carried."
                      : aoc::items::store_says_no_room(what)
                          ? "Your bags have no room for it; nothing was crafted."
                          : "The station could not make it; nothing was crafted.",
                      "the inventory refused the craft: " + what);
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);

    // The events: the Removes in the plan's order, then the Adds, the main
    // output's first with the transaction.
    const std::string instigator = emit::CharacterGuidCodec::parse(id) ? id : "";
    const std::vector<std::string> taken_ids = aoc::world::craft_taken_ids(plan.takes);
    std::vector<std::string> made_ids;
    for (const auto& item : made.made) made_ids.push_back(item.id);
    std::vector<emit::BunchWriter> removes, adds;
    bool described = true;
    try {
        const auto events = aoc::world::craft_storage_events(
            storage_event_replies(cs, client_key), made.before, made.inventory, instigator, taken_ids, made_ids,
            transaction, [this](const emit::PlainItemWireState& item, uint8_t type) { return loot_toast(item, type); });
        for (const auto& event : events) {
            const bool add = event.event_type == static_cast<uint8_t>(emit::ItemStorageEventCodec::EventType::Add);
            (add ? adds : removes).push_back(emit::ItemStorageEventCodec::encode(event));
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Craft] What {}'s craft moved cannot be described as storage events: {}", who, ex.what());
        described = false;
    }
    const auto send_all = [&](const std::vector<emit::BunchWriter>& events) {
        for (const auto& parameters : events)
            if (!send_controller_rpc(cs, cs.addr, client_key, kClientReceiveStorageEvent, parameters)) return false;
        return true;
    };
    if (described) described = send_all(removes);
    const auto& catalog = trade_catalog();
    const bool called = send_controller_rpc(cs, cs.addr, client_key, emit::VendorCodec::kClientShowCurrencyCallout,
                                            emit::VendorCodec::currency_callout_parameters(
                                                catalog.money_tier() ? catalog.money_tier()
                                                                     : emit::VendorCodec::kMoneyTier,
                                                -static_cast<int64_t>(plan.fee)))
                            .has_value();
    // A craft whose recipe makes a crate puts it onto the back (`crate`, above): that Add is bracketed by the Drop Crate button, after the 266 (INFERRED from the node pack and the pickup, docs/trading.md
    // "The Drop Crate button"; no profession station's crate craft is a source of the rule). Any other craft tells its Adds as it did.
    const auto send_adds = [&] { return described && send_all(adds); };
    described = crate ? bracket_crate_add(cs, cs.addr, client_key, id, send_adds).added : send_adds();
    if (!described) cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
    if (const auto now = character_states_.snapshot(client_key)) replicate_wallet(cs, cs.addr, client_key, *now);
    // The unit's XP, after its Add (docs/crafting.md C4, artisan_xp.inl): the
    // profession's and Adventuring's at the band of the craft's quality, the
    // profession's x the crafter's artisan rating factor as it stands now (a
    // crafting XP scroll's buff, docs/crafting.md "XP scrolls and the artisan
    // rating factor"); the heartbeat stores and replicates it.
    const auto [kill, tier] = adventuring_curves_at(
        state.identity.level, std::max(0, aoc::world::certification_rank(plan.recipe->certification)));
    const auto factor = artisan_xp_factor_of(state.identity.id, *plan.recipe);
    const auto xp = aoc::world::craft_xp_grant(*plan.recipe, plan.quality, kill, tier, factor.value);
    const std::string xp_said =
        grant_artisan_xp(state, xp.leveling_type, xp.profession, xp.adventuring, aoc::telemetry::XpSource::Craft) + artisan_xp_factor_text(factor);
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - craft.started_at);
    std::string where;
    for (const auto& item : made.made) {
        std::string at = "the backpack";
        for (const auto& [slot, worn] : made.inventory.equipment)
            if (worn.id == item.id) at = fmt::format("equipment slot {}", static_cast<int>(slot));
        for (const auto& [bag, cells] : made.inventory.resource_bags)
            for (const auto& [cell, stack] : cells)
                if (stack.id == item.id) at = fmt::format("resource bag {} cell {}", static_cast<int>(bag), cell);
        for (const auto& [slot, stack] : made.inventory.backpack)
            if (stack.id == item.id) at = fmt::format("backpack slot {}", slot);
        for (const auto& [slot, stack] : made.inventory.quest)
            if (stack.id == item.id) at = fmt::format("quest storage slot {}", slot);
        if (item.crate && !item.crate->crate_guid.empty())
            at += fmt::format(" (crate {}, node {:#x})", item.crate->crate_guid, item.crate->node_purchased_from);
        // A share that joined a stack held (`top_up`, or a quest item onto its
        // quest stack, as a Scribe's treasure map does) carries that stack's id.
        bool joined = false;
        for (const auto& [slot, stack] : made.before.backpack) joined = joined || stack.id == item.id;
        for (const auto& [slot, stack] : made.before.quest) joined = joined || stack.id == item.id;
        for (const auto& [bag, cells] : made.before.resource_bags)
            for (const auto& [cell, stack] : cells) joined = joined || stack.id == item.id;
        if (joined) at += " (onto its stack)";
        where += (where.empty() ? "" : ", ") + fmt::format("{} x{} in {}", item_display_name(item.variant.item_id),
                                                           item.quantity, at);
    }
    spdlog::info("[Craft] {} crafts {} (quality {}) at {}: {}; took {}, the fee {}, {} left; {} storage event(s), "
                 "transaction {} on the first Add, {} ms after the 943{}{}; XP {}", who, plan.recipe->name,
                 plan.outputs.empty() ? plan.quality : plan.outputs.front().quality, station_label(site), where,
                 recipe_takes_text(plan), money_text(plan.fee), money_text(purse), removes.size() + adds.size(),
                 transaction, ms.count(), described ? "" : " (the containers go again)",
                 called ? "" : " (the 266 callout could not be sent)", xp_said);
    if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Craft, id, plan.recipe->name, station_label(site), aoc::drop_log::items_of(made.made));
    for (const auto& skipped : plan.skipped) spdlog::info("[Craft]   not taken: {}", skipped);
    // A crate on the back now: every trader's Sell Crate sees it (a
    // construction crate is no starter commodity crate: not for sale).
    if (crate) sync_trader_sell_crate(cs, client_key, trader_back_of(made.inventory));
    // The craft is what a story quest's EventNotification waits for
    // (SuccessfulCraft, of its recipe: 1441's "Craft a finished Item"), and
    // what it made may be a Collect objective's (1110's rucksack): both asked
    // now (story_quests.inl).
    story_event(cs, client_key, "SuccessfulCraft", plan.recipe->id);
    story_items_changed(cs, client_key, "a craft");
    // And the Destinies' crafting tasks: what it made (features/destinies).
    for (const auto& item : made.made)
        destinies_.on_items(client_key, "Craft", item.variant.item_id, item.quantity, item.creation ? item.creation->quality : 0);
}

void GameServer::add_station_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key,
                          const std::string& id) {
    // Puts `quantity` of `item` in the bags (a resource into a worn resource
    // bag, anything else into the backpack) at `quality`, stamped `origin`;
    // the Add goes out with its toast. The reason on failure.
    const auto give = [this, &cs, client_key, id](uint64_t item, uint32_t quantity, std::optional<uint32_t> quality,
                                                  std::optional<aoc::items::CrateOrigin> origin) -> std::string {
        const auto state = character_states_.find(id);
        if (!state) return "Character is no longer in the world";
        try {
            const auto before = inventory_repository().load(id);
            if (!before) return "no stored inventory";
            const auto grant = postgres_inventory().with_reason({aoc::storage::pg::ItemReason::GmGive, id}, [&] {
                return equipment_service().grant_item(
                    id, state->identity.class_name, kBackpackStorage.capacity, item, quantity, std::nullopt,
                    &GameServer::random_item_instance_id, fdatetime_now_ticks(), quality, std::move(origin));
            });
            aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id,
                                                                                                         grant.inventory);
            // The Add with its "Acquired" toast, as !givecrate's; the whole
            // containers again on the next heartbeat when it cannot go.
            if (!send_trade_storage_events(cs, cs.addr, client_key, *state, *before, grant.inventory))
                cs.equipment_restore_sent = false;
            if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Gm, id, "!givecert, !givematerials", "", {{item, quantity, quality.value_or(0), -1}});
            return {};
        } catch (const std::exception& ex) {
            return ex.what();
        }
    };
    // The outposts by the word a game master names each by, from the catalog:
    // "avens|briarmoor|bonfire|hammerrest".
    const std::string outposts = trade_catalog().outpost_words("|");
    table.add({"!givecert", "<" + outposts + "> [rarity 1-6|name]",
               "puts an outpost's commodity certificate in your backpack, to pack a crate with at its station",
               [this, give, outposts](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto& catalog = trade_catalog();
                   if (in.empty() || catalog.empty() || catalog.rarities().empty())
                       return in.reply(catalog.empty() ? std::string("No trade routes are loaded")
                                                       : "Usage: !givecert <" + outposts + "> [rarity 1-6|name]");
                   const aoc::world::TradeRarity* rarity = &catalog.rarities().front();
                   size_t words = in.size();
                   if (in.size() > 1) {
                       std::string last = in.arguments.back();
                       for (auto& c : last) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                       const aoc::world::TradeRarity* named = nullptr;
                       if (const auto number = in.number(in.size() - 1))
                           named = *number >= 1 && *number <= catalog.rarities().size()
                                       ? &catalog.rarities()[*number - 1] : nullptr;
                       else
                           for (const auto& candidate : catalog.rarities()) {
                               std::string name = candidate.name;
                               for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                               if (name.size() >= last.size() && name.compare(name.size() - last.size(), last.size(), last) == 0)
                                   named = &candidate;
                           }
                       if (named) { rarity = named; --words; }
                       else if (in.number(in.size() - 1))
                           return in.reply("A rarity is 1 to " + std::to_string(catalog.rarities().size()));
                   }
                   const auto* outpost = catalog.outpost_named(in.join(0, words));
                   if (!outpost)
                       return in.reply("No outpost \"" + in.join(0, words) + "\": " + catalog.outpost_words(", ", " or "));
                   const auto failed = give(outpost->certificate, 1, rarity->quality,
                                            aoc::items::CrateOrigin{"", outpost->node});
                   if (!failed.empty()) return in.reply("The certificate could not be given: " + failed);
                   spdlog::info("[Trade] A game master is given the {} ({}, quality {}) (!givecert)",
                                outpost->certificate_name, rarity->name, rarity->quality);
                   in.reply(outpost->certificate_name + " (" + rarity->name + ", quality " +
                            std::to_string(rarity->quality) + ") in your backpack: F on the " + outpost->display_name +
                            " Commodity Crate Packing station to pack it");
               }});
    table.add({"!givematerials", "<" + outposts + ">",
               "puts a starter crate's certificate and commodities (12 ore, 12 plants, 5 animals) in your bags",
               [this, give, outposts](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto& catalog = trade_catalog();
                   const auto& crafting = catalog.crafting();
                   if (in.empty() || crafting.empty())
                       return in.reply(crafting.empty() ? std::string("No recipe is loaded")
                                                        : "Usage: !givematerials <" + outposts + ">");
                   const auto* outpost = catalog.outpost_named(in.join(0, in.size()));
                   if (!outpost)
                       return in.reply("No outpost \"" + in.join(0, in.size()) + "\": " +
                                       catalog.outpost_words(", ", " or "));
                   std::string given, failed;
                   const auto certificate = give(outpost->certificate, 1, catalog.rarities().empty()
                                                                             ? std::optional<uint32_t>{}
                                                                             : catalog.rarities().front().quality,
                                                 aoc::items::CrateOrigin{"", outpost->node});
                   if (certificate.empty()) given = outpost->certificate_name;
                   else failed = outpost->certificate_name + ": " + certificate;
                   // The first item of each of the outpost's tag costs, as many
                   // as the cost takes: Riverlands commodities for Aven's End
                   // and Briarmoor, Anvils ones for Bonfire and Hammerrest.
                   for (const auto& category : catalog.tag_costs_at(*outpost)) {
                       const auto item = category.items.front();
                       const auto why = give(item, category.count, std::nullopt, std::nullopt);
                       const auto name = item_display_name(item) + " x" + std::to_string(category.count);
                       if (why.empty()) given += (given.empty() ? "" : ", ") + name;
                       else failed += (failed.empty() ? "" : "; ") + name + ": " + why;
                   }
                   spdlog::info("[Trade] A game master is given the {} recipe's materials (!givematerials): {}{}",
                                outpost->display_name, given.empty() ? std::string("nothing") : given,
                                failed.empty() ? std::string{} : " -- not given: " + failed);
                   if (!given.empty()) in.reply("In your bags: " + given);
                   if (!failed.empty())
                       in.reply("Not given: " + failed + " (commodities go in a worn resource bag: wear one)");
               }});
    add_profession_station_commands(table, cs, client_key);
    add_processing_commands(table, cs, client_key);
    add_profession_xp_commands(table, cs, client_key);
    add_commission_commands(table, cs, client_key);
    add_sport_fishing_commands(table, cs, client_key);   // !sf (sport_fishing.inl)
}

std::string GameServer::nearest_station_place(const ClientState& cs) {
    std::string place;
    double best = 0;
    for (const auto& site : station_sites_) {
        const auto distance = distance_to_station(cs, site);
        if (distance && (place.empty() || *distance < best)) {
            best = *distance;
            place = site.place;
        }
    }
    return place;
}

std::pair<std::string, std::string> GameServer::station_place_named(const std::string& text) {
    if (const auto* place = crafting_catalog().place_named(text)) return {place->key, place->display_name};
    if (const auto* outpost = trade_catalog().outpost_named(text)) return {outpost->key, outpost->display_name};
    return {};
}

std::vector<size_t> GameServer::stations_named(const std::string& place, const std::string& text) const {
    const auto word = aoc::world::crafting_word(text);
    std::vector<size_t> whole, partial;
    if (word.empty()) return whole;
    for (size_t i = 0; i < station_sites_.size(); ++i) {
        const auto& site = station_sites_[i];
        if (site.place != place) continue;
        if (site.word == word || aoc::world::crafting_word(site.window) == word) whole.push_back(i);
        else if (site.word.rfind(word, 0) == 0 || aoc::world::crafting_word(site.window).rfind(word, 0) == 0 ||
                 aoc::world::crafting_word(site.class_name()).find(word) != std::string::npos)
            partial.push_back(i);
    }
    return whole.empty() ? partial : whole;
}

std::optional<size_t> GameServer::recipes_station(const ClientState& cs, const ChatCommandInvocation& in, size_t& from) {
    from = 0;
    const auto place = nearest_station_place(cs);
    if (!in.empty() && !place.empty()) {
        const auto found = stations_named(place, in.arguments[0]);
        if (found.size() == 1 && recipes_def(station_sites_[found[0]])) {
            from = 1;
            return found[0];
        }
    }
    if (cs.station_window && cs.station_window->station < station_sites_.size() &&
        recipes_def(station_sites_[cs.station_window->station]))
        return cs.station_window->station;
    std::optional<size_t> nearest;
    double best = 0;
    for (size_t i = 0; i < station_sites_.size(); ++i) {
        const auto distance = distance_to_station(cs, station_sites_[i]);
        if (!recipes_def(station_sites_[i]) || !distance || (nearest && *distance >= best)) continue;
        nearest = i;
        best = *distance;
    }
    return nearest;
}

std::string GameServer::recipe_costs_text(const aoc::world::CraftingStationRecipe& recipe) {
    std::string out;
    for (const auto& reagent : recipe.primary)
        out += (out.empty() ? "" : ", ") +
               (reagent.item ? item_display_name(reagent.item) : std::string("(unknown reagent)")) +
               fmt::format(" x{} (reagent)", reagent.count);
    for (const auto& cost : recipe.general) {
        std::string tags;
        for (const auto& tag : cost.tags) tags += (tags.empty() ? "" : " + ") + tag;
        out += (out.empty() ? "" : ", ") +
               (cost.by_tags() ? fmt::format("{} x{} (any {})", aoc::world::recipe_detail::tag_word(cost.tags),
                                             cost.count, tags)
                               : item_display_name(cost.item) + fmt::format(" x{}", cost.count));
    }
    return out.empty() ? std::string("nothing") : out;
}

std::string GameServer::recipe_not_here(const StationSite& site, const aoc::world::CraftingStationRecipe& recipe) {
    const auto* place = crafting_catalog().place(site.place);
    const auto* def = recipes_def(site);
    const auto* list = def ? crafting_recipes().list_holding(def->id, recipe.id) : nullptr;
    if (!place || !list) return "not this station's";
    for (const auto* predicates : {&list->predicates, &recipe.predicates})
        for (const auto& p : *predicates)
            if (const auto why = aoc::world::recipe_detail::predicate_fails(p, *place)) return *why;
    return {};
}

std::optional<uint64_t> GameServer::first_item_tagged(const std::vector<std::string>& tags) {
    return aoc::world::first_item_for(design_catalogs().definitions, recipe_craft_items(), tags);
}

std::string GameServer::give_recipe_stacks(ClientState& cs, const std::string& client_key, uint64_t item, uint32_t quantity,
                               uint32_t quality, const aoc::storage::pg::ItemTag& tag) {
    const auto state = character_states_.snapshot(client_key);
    if (!state) return "Character is no longer in the world";
    const auto& id = state->identity.id;
    const uint32_t chunk = std::max<uint32_t>(1, equipment_service().max_stack_of({item, 0}));
    try {
        if (!inventory_repository().load(id)) return "no stored inventory";
        for (uint32_t left = quantity; left;) {
            aoc::items::EquipmentService::CraftOutput output;
            output.item_id = item;
            output.quantity = std::min(left, chunk);
            output.quality = quality;
            output.top_up = true;
            const auto made = postgres_inventory().with_reason(tag, [&] {
                return equipment_service().craft_items(id, state->identity.class_name,
                                                       kBackpackStorage.capacity, {}, {output},
                                                       &GameServer::random_item_instance_id,
                                                       fdatetime_now_ticks());
            });
            aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(
                id, made.inventory);
            if (!send_trade_storage_events(cs, cs.addr, client_key, *state, made.before, made.inventory))
                cs.equipment_restore_sent = false;
            left -= output.quantity;
        }
    } catch (const std::exception& ex) {
        return ex.what();
    }
    return {};
}

void GameServer::add_profession_station_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key) {
    table.add({"!recipes", "[station] [words]",
               "lists the recipes of a crafting station -- the one named at the nearest place, the one whose window "
               "is open, or the nearest -- with ids, what each takes and whether it can be made here",
               [this, &cs](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   size_t from = 0;
                   const auto index = recipes_station(cs, in, from);
                   if (!index)
                       return in.reply("No profession station stands near; !gostation <place> <profession> first");
                   const auto& site = station_sites_[*index];
                   const auto listed = crafting_recipes().recipes_of(recipes_def(site)->id);
                   if (listed.empty())
                       return in.reply(station_label(site) + " lists no recipe: design/crafting-station-recipes.json is not "
                                                             "loaded");
                   const auto filter = aoc::world::CraftingRecipes::key(in.join(from));
                   std::vector<std::string> ready, other;
                   for (const auto* recipe : listed) {
                       std::string makes;
                       for (const auto& output : recipe->outputs)
                           makes += (makes.empty() ? "" : " or ") + item_display_name(output.item) +
                                    (output.count > 1 ? fmt::format(" x{}", output.count) : std::string{});
                       if (!filter.empty() && aoc::world::CraftingRecipes::key(recipe->name).find(filter) ==
                                                  std::string::npos &&
                           aoc::world::CraftingRecipes::key(makes).find(filter) == std::string::npos)
                           continue;
                       const auto not_here = recipe_not_here(site, *recipe);
                       const std::string kind = recipe->basic ? "basic"
                                                : recipe->learnable ? "Learnable" : recipe->certification;
                       const auto line = fmt::format(
                           "{:#x} {} ({}, {} s, {}c before tax{}): {} <- {}", recipe->id, recipe->name, kind,
                           recipe->base_duration_s, recipe->fee_copper,
                           not_here.empty() ? std::string{} : "; not here: " + not_here, makes,
                           recipe_costs_text(*recipe));
                       (recipe->basic && not_here.empty() ? ready : other).push_back(line);
                   }
                   constexpr size_t kShown = 20;
                   in.reply(fmt::format("{} ({}): {} recipe(s){}, {} ready to craft here", station_label(site),
                                        site.class_name(), ready.size() + other.size(),
                                        filter.empty() ? std::string{} : " matching \"" + in.join(from) + "\"",
                                        ready.size()));
                   size_t shown = 0;
                   for (const auto* lines : {&ready, &other})
                       for (const auto& line : *lines)
                           if (shown++ < kShown) in.reply(line);
                   if (shown > kShown)
                       in.reply(fmt::format("... and {} more: add a word to narrow them, e.g. !recipes {} sword",
                                            shown - kShown, site.word));
               }});
    table.add({"!giverecipe", "<recipe name|0xid> [units]",
               "puts a recipe's reagents and general costs in your bags at quality 1 (a town bench's recipe at the rarity it names), for [units] crafts (1 by "
               "default); resources go in a worn resource bag",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.empty())
                       return in.reply("Usage: !giverecipe <recipe name|0xid> [units], e.g. !giverecipe "
                                       "Tailoring_T1_Bag_SimpleRucksack 2 (!recipes lists a station's)");
                   uint32_t units = 1;
                   size_t words = in.size();
                   if (in.size() > 1 && in.number(in.size() - 1)) {
                       units = *in.number(in.size() - 1);
                       --words;
                   }
                   if (!units || units > 100) return in.reply("Units are 1 to 100");
                   const auto text = in.join(0, words);
                   const auto found = crafting_recipes().named(text);
                   // A node's crate recipes are the commodity catalog's, not a profession station's (docs/trading.md "Packing a node's commodity
                   // crates"): asked when no station has the name, so only one of the two lists is ever not empty.
                   std::vector<const aoc::commodity_crates::PackRecipe*> packs;
                   if (found.empty()) packs = aoc::commodity_crates::pack_recipes_named(commodity_crates(), text);
                   // A town's or plot's bench crafts from the live export (design/crafting-recipes.json, the catalog StationCraft
                   // plans from), which holds recipes no starting place's station lists -- every T2 and T3 Crush and
                   // StoneFragments among them (docs/crafting.md "Byproducts at every station"): asked when neither list
                   // above has the name, so still only one of the three is ever not empty.
                   const auto& exported = catalogs_.crafting_recipes(config_.design_directory);
                   std::vector<const aoc::world::CraftingRecipe*> plot;
                   if (found.empty() && packs.empty()) plot = exported.named(text);
                   const size_t matches = found.size() + packs.size() + plot.size();
                   if (matches == 0)
                       return in.reply("No recipe \"" + text + "\"; !recipes lists a station's");
                   if (matches > 1) {
                       std::string names;
                       for (size_t i = 0; i < found.size() && i < 8; ++i)
                           names += (names.empty() ? "" : ", ") + found[i]->name;
                       for (size_t i = 0; i < packs.size() && i < 8; ++i)
                           names += (names.empty() ? "" : ", ") + packs[i]->recipe_name;
                       for (size_t i = 0; i < plot.size() && i < 8; ++i)
                           names += (names.empty() ? "" : ", ") + plot[i]->name;
                       return in.reply(fmt::format("{} recipes match \"{}\": {}{}", matches, text,
                                                   names, matches > 8 ? ", ..." : ""));
                   }
                   std::string given, failed;
                   const auto give = [&](uint64_t item, uint32_t count, uint32_t quality) {
                       const auto name = item_display_name(item) + " x" + std::to_string(count) + (quality > 1 ? " q" + std::to_string(quality) : "");
                       const auto why = give_recipe_stacks(cs, client_key, item, count, quality, {aoc::storage::pg::ItemReason::GmGive, character_states_.id_of(client_key).value_or("gm")});
                       if (why.empty() && drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Gm, character_states_.id_of(client_key).value_or("gm"), "!giverecipe", text, {{item, count, quality, -1}});
                       if (why.empty()) given += (given.empty() ? "" : ", ") + name;
                       else failed += (failed.empty() ? "" : "; ") + name + ": " + why;
                   };
                   // The log line and the replies, the same for either kind of recipe: `about` is what the reply calls it.
                   const auto report = [&](const std::string& name, const std::string& about) {
                       spdlog::info("[Craft] A game master is given {} x{}'s inputs (!giverecipe): {}{}", name, units,
                                    given.empty() ? std::string("nothing") : given,
                                    failed.empty() ? std::string{} : " -- not given: " + failed);
                       in.reply(fmt::format("{} ({}{}): {}", name, about,
                                            units > 1 ? fmt::format(", for {} crafts", units) : std::string{},
                                            given.empty() ? std::string("nothing given") : "in your bags: " + given));
                       if (!failed.empty())
                           in.reply("Not given: " + failed + " (resources go in a worn resource bag: wear one)");
                   };
                   if (!packs.empty()) {
                       // As !harbour materials stocks a harbour's pack (harbours.inl): the certificate, and the first item of each tag cost. The
                       // packer takes the station's node as the crate's origin and asks none of the certificate (world/crate_craft.h).
                       const auto& pack = *packs.front();
                       give(pack.certificate, units, 1);
                       for (const auto& cost : pack.tag_costs)
                           if (!cost.items.empty()) give(cost.items.front(), cost.count * units, 1);
                       // The catalog's loader refuses a recipe whose fee tier it does not list.
                       return report(pack.recipe_name, fmt::format("{} crate {:#x}, fee {} {}", pack.category, pack.recipe, pack.fee,
                                                                   commodity_crates().fee_tier(pack.fee_tier)->tier));
                   }
                   if (!plot.empty()) {
                       // Each cost of the export's record: a reagent (fixed) at the rarity it names and a general cost at its
                       // minimum rarity -- the lowest quality of that rarity, quality 1 for rarity 0 (Common) -- and a tag cost's
                       // first item, as for a station's recipe. A town's fee is copper, taken from the purse at the queue.
                       const auto& recipe = *plot.front();
                       const auto quality_of = [&](uint64_t item, uint8_t rarity) -> uint32_t {
                           if (!rarity) return 1;
                           return design_catalogs().definitions.quality_at_rarity(item, rarity).value_or(1);
                       };
                       for (const auto& cost : recipe.costs) {
                           if (cost.kind == aoc::world::CraftingCost::Kind::Tag) {
                               if (const auto item = first_item_tagged(cost.tags)) {
                                   give(*item, cost.quantity * units, quality_of(*item, cost.min_rarity));
                               } else {
                                   std::string tags;
                                   for (const auto& tag : cost.tags) tags += (tags.empty() ? "" : " + ") + tag;
                                   failed += std::string(failed.empty() ? "" : "; ") + "no item carries " + tags;
                               }
                           } else if (!cost.item) {
                               failed += std::string(failed.empty() ? "" : "; ") + "a cost the export names no item for";
                           } else {
                               const auto rarity = cost.kind == aoc::world::CraftingCost::Kind::Fixed ? cost.rarity : cost.min_rarity;
                               give(cost.item, cost.quantity * units, quality_of(cost.item, rarity));
                           }
                       }
                       return report(recipe.name, fmt::format("a town or plot bench's, {:#x}, certification tier {}",
                                                              recipe.id, recipe.certification_tier));
                   }
                   const auto& recipe = *found.front();
                   for (const auto& reagent : recipe.primary) {
                       if (reagent.item) give(reagent.item, reagent.count * units, 1);
                       else failed += std::string(failed.empty() ? "" : "; ") + "a reagent CacheDB names no item for";
                   }
                   for (const auto& cost : recipe.general) {
                       const auto item = cost.by_tags() ? first_item_tagged(cost.tags) : std::optional(cost.item);
                       if (item) give(*item, cost.count * units, 1);
                       else failed += (failed.empty() ? "" : "; ") + fmt::format("no item carries {}",
                                                                                aoc::world::recipe_detail::tag_word(cost.tags));
                   }
                   report(recipe.name, fmt::format("{} {:#x}, {}",
                                                   recipe.basic ? "basic" : recipe.learnable ? "Learnable" : recipe.certification,
                                                   recipe.id, recipe.profession));
               }});
    table.add({"!stations", "[place | reopen]",
               "lists the crafting stations at a place (the nearest by default), with how far and whether open; "
               "reopen opens every station here again",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto state = character_states_.snapshot(client_key);
                   const std::string who = state ? state->identity.name : client_key;
                   if (in.size() == 1 && aoc::world::crafting_word(in.arguments[0]) == "reopen") {
                       // Let go of each; the next tick opens them again, a
                       // profession station's with config/crafting.json's h15
                       // as it is now.
                       std::vector<size_t> open;
                       for (const auto& [index, view] : cs.station_views)
                           if (view.opened) open.push_back(index);
                       size_t closed = 0;
                       for (const auto index : open) closed += let_go_of_station(cs, client_key, index, who);
                       // And the commission boards and drop boxes (C5), so a
                       // changed commission_board_class_fallback or
                       // commission_ic_h3 takes effect.
                       std::vector<size_t> sites;
                       for (const auto& [index, view] : cs.commission_views)
                           if (view.opened) sites.push_back(index);
                       size_t boards = 0;
                       for (const auto index : sites) boards += let_go_of_commission_site(cs, client_key, index, who);
                       spdlog::info("[Craft] {} lets go of {} station(s) and {} commission board(s) or box(es) to open "
                                    "them again (!stations reopen)", who, closed, boards);
                       return in.reply(fmt::format("{} station(s) and {} board(s) or box(es) let go; those in range "
                                                   "open again in a moment", closed, boards));
                   }
                   std::string key, name;
                   if (in.empty()) {
                       key = nearest_station_place(cs);
                       for (const auto& site : station_sites_)
                           if (site.place == key) name = site.place_name;
                   } else {
                       std::tie(key, name) = station_place_named(in.join());
                   }
                   if (key.empty())
                       return in.reply(in.empty() ? std::string("No station stands anywhere near")
                                                  : "No place \"" + in.join() + "\": " +
                                                        crafting_catalog().place_keys(", "));
                   size_t standing = 0, opened = 0;
                   std::vector<std::string> lines;
                   for (size_t i = 0; i < station_sites_.size(); ++i) {
                       const auto& site = station_sites_[i];
                       if (site.place != key) continue;
                       ++standing;
                       const auto view = cs.station_views.find(i);
                       const bool open = view != cs.station_views.end() && view->second.opened;
                       opened += open;
                       const auto distance = distance_to_station(cs, site);
                       std::string kind = site.trade() ? std::string("crate trade")
                                                       : std::string(aoc::world::station_category_name(site.def->category));
                       kind += station_h15_said(site);
                       if (const auto* def = recipes_def(site))
                           kind += fmt::format(", {} recipes{}", def->recipes,
                                               packing_def(site) ? " (construction crates)" : "");
                       lines.push_back(fmt::format("{} ({}; {}): {}, {}", site.window, site.word, kind,
                                                   distance ? fmt::format("{:.0f} m", *distance / 100.0)
                                                            : std::string("distance unknown"),
                                                   open ? "open" : "not open"));
                   }
                   if (!standing) return in.reply("No station stands at " + name);
                   in.reply(fmt::format("{}: {} stations, {} open to you (channels: {} open, {} closing)", name,
                                        standing, opened, cs.population_channels.open(),
                                        cs.population_channels.closing()));
                   for (const auto& line : lines) in.reply(line);
               }});
    table.add({"!gostation", "[place] <profession|class>",
               "moves you 3 m in front of a crafting station at a place (the nearest by default), facing it",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.empty())
                       return in.reply("Which? e.g. !gostation avens metalworking, or !gostation alchemy at the "
                                       "nearest place");
                   std::string key, name;
                   if (in.size() == 1) {
                       key = nearest_station_place(cs);
                   } else {
                       std::tie(key, name) = station_place_named(in.join(0, in.size() - 1));
                       if (key.empty())
                           return in.reply("No place \"" + in.join(0, in.size() - 1) + "\": " +
                                           crafting_catalog().place_keys(", "));
                   }
                   if (key.empty()) return in.reply("Where you are is not known; name the place");
                   const auto& word = in.arguments.back();
                   const auto found = stations_named(key, word);
                   if (found.empty()) {
                       std::string words;
                       for (const auto& site : station_sites_)
                           if (site.place == key) words += (words.empty() ? "" : ", ") + site.word;
                       return in.reply("No station \"" + word + "\" at " + key + ": " + words);
                   }
                   if (found.size() > 1) {
                       std::string names;
                       for (const auto index : found) names += (names.empty() ? "" : ", ") + station_sites_[index].window;
                       return in.reply(fmt::format("{} stations match \"{}\": {}", found.size(), word, names));
                   }
                   const auto& site = station_sites_[found.front()];
                   const auto& p = site.placement;
                   // 3 m along the station's own facing (UE: yaw 0 is +X), 1 m
                   // up, facing back at it: within its 400 + 100 cm.
                   constexpr double kPi = 3.14159265358979323846;
                   const double yaw = p.yaw_deg * kPi / 180.0;
                   const double x = p.x_cm + 300.0 * std::cos(yaw), y = p.y_cm + 300.0 * std::sin(yaw),
                                z = p.z_cm + 100.0;
                   const double facing = std::fmod(p.yaw_deg + 180.0 + 360.0, 360.0);
                   if (const auto refused = teleport_player(client_key, x, y, z, facing)) return in.reply(*refused);
                   spdlog::info("{} !gostation: {} is sent to {} at ({:.1f}, {:.1f}, {:.1f}) yaw {:.1f}; it stands at "
                                "({:.1f}, {:.1f}, {:.1f}) yaw {:.1f}", site.tag(), client_key, station_label(site), x,
                                y, z, facing, p.x_cm, p.y_cm, p.z_cm, p.yaw_deg);
                   in.reply(fmt::format("To {} ({}): 3 m in front of it and 1 m up, facing it; F opens it once it "
                                        "has opened for you", station_label(site), site.class_name()));
               }});
}

