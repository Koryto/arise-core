// Out-of-line GameServer members split from harbours.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows

const aoc::world::HarbourCatalog& GameServer::harbour_catalog() {
    if (harbour_catalog_) return *harbour_catalog_;
    const auto path = config_.design_directory / "harbours.json";
    try {
        harbour_catalog_ = aoc::world::HarbourCatalog::load(path);
    } catch (const std::exception& ex) {
        spdlog::warn("[Harbour] {} could not be read ({}); no harbour stands", path.string(), ex.what());
        harbour_catalog_.emplace();
        return *harbour_catalog_;
    }
    const auto& c = *harbour_catalog_;
    if (c.empty())
        spdlog::warn("[Harbour] No {}; no harbour stands", path.string());
    else
        spdlog::info("[Harbour] Design data loaded: {} harbours, {} NPCs, {} stations, {} crate recipes, {} ICDs, "
                     "{} dialogue roots ({})", c.harbours().size(), c.npcs().size(), c.stations().size(),
                     c.crate_trade().recipes.size(), c.icd_count(), c.dialogue_roots().size(), path.string());
    return c;
}

const aoc::world::HarbourSettings& GameServer::harbour_settings() {
    const auto now = std::chrono::steady_clock::now();
    if (harbour_settings_ && now < harbour_settings_checked_ + std::chrono::seconds(2)) return *harbour_settings_;
    harbour_settings_checked_ = now;
    const auto path = aoc::util::resolve_runtime_directory("config") / "harbours.json";
    std::error_code error;
    const auto written = std::filesystem::last_write_time(path, error);
    const auto stamp = error ? std::nullopt : std::optional<std::filesystem::file_time_type>(written);
    if (harbour_settings_ && stamp == harbour_settings_written_) return *harbour_settings_;
    harbour_settings_written_ = stamp;
    try {
        harbour_settings_ = aoc::world::HarbourSettings::load(path);
    } catch (const std::exception& ex) {
        spdlog::warn("[Harbour] {} could not be read ({}); {}", path.string(), ex.what(),
                     harbour_settings_ ? "the switches read before stay" : "the defaults apply");
        if (!harbour_settings_) harbour_settings_.emplace();
        return *harbour_settings_;
    }
    const auto& s = *harbour_settings_;
    const auto& t = s.crate_trade;
    spdlog::info("[Harbour] Harbormaster window {}, caravan window {}, reset ships {}, Requisition Agent's F "
                 "\"{}\", sale inputs \"{}\"; crate trade {}: packing {}, materials {}, {} s, fee {} ({} copper "
                 "when copper), a payout with{} a callout, sell window nodes \"{}\" ({}{})",
                 s.harbor_master_window ? "on" : "off", s.caravan_master_window ? "on" : "off",
                 s.reset_ships ? "on" : "off", s.requisition_agent_input, s.sale_input_visible,
                 t.enabled ? "on" : "off", t.packing ? "on" : "off", t.requires_materials ? "required" : "not required",
                 t.craft_seconds, t.fee_mode, t.fee_copper, t.payout_callout ? "" : "out",
                 t.sell_window_nodes, path.string(), stamp ? "" : ", absent: the defaults");
    return s;
}

std::string GameServer::harbour_npc_words(const aoc::world::HarbourNpc& npc) {
    const auto* here = harbour_catalog().harbour(npc.harbour);
    return "the " + npc.name + " of " + (here ? here->display_name : npc.harbour);
}

void GameServer::refuse_at_harbour(ClientState& cs, const std::string& client_key, const std::string& who,
                       const std::string& callout, const std::string& why) {
    const bool shown = send_trade_callout(cs, client_key, callout);
    spdlog::info("[Harbour] {} is refused: {} -- \"{}\"{}", who, why, callout,
                 shown ? "" : " (the callout could not be sent)");
}

bool GameServer::stamp_harbour_npc(aoc::world::NpcPlacement& placement) {
    if (placement.interactable) return false;
    const auto& catalog = harbour_catalog();
    const auto* npc = catalog.npc(placement.id);
    if (!npc || vendor_catalog().vendor_for(placement.id)) return false;
    const auto* icd = catalog.icd(npc->icd);
    if (!icd) return false;
    placement.interactable = aoc::world::harbour_interactable(*icd, vendor_ic_maps(),
                                                              harbour_settings().sale_input_visible == "viewer");
    placement.interact_info = aoc::world::harbour_interact_info(*npc);
    return true;
}

bool GameServer::harbour_npc_standing(const std::string& population_id) const {
    for (const auto& [interactable, site] : harbour_sites_)
        if (site.population_id == population_id) return true;
    for (const auto& [interactable, site] : vendor_sites_)
        if (site.population_id == population_id) return true;
    return false;
}

const GameServer::HarbourNpcSite* GameServer::harbour_site_of(uint64_t actor) const {
    for (const auto& [interactable, site] : harbour_sites_)
        if (site.actor.ObjectId == actor) return &site;
    return nullptr;
}

void GameServer::harbour_opens_for(ClientState&, const std::string&, uint64_t actor, aoc::world::NpcPlacement& standing) {
    const auto* site = harbour_site_of(actor);
    if (!site) return;
    const auto& catalog = harbour_catalog();
    const auto* npc = catalog.npc(site->population_id);
    const auto* icd = npc ? catalog.icd(npc->icd) : nullptr;
    if (!icd) return;
    standing.interactable = aoc::world::harbour_interactable(*icd, vendor_ic_maps(),
                                                             harbour_settings().sale_input_visible == "viewer");
}

void GameServer::log_harbours_standing() {
    const auto& catalog = harbour_catalog();
    if (catalog.empty()) return;
    for (const auto& [interactable, site] : harbour_sites_) {
        const auto* npc = catalog.npc(site.population_id);
        const auto* icd = npc ? catalog.icd(npc->icd) : nullptr;
        if (!npc || !icd) continue;
        const auto* input = icd->input(0);
        spdlog::info("[Harbour] {} stands as {} actor={:#x} interactable={:#x}: F {}{}", harbour_npc_words(*npc),
                     site.population_id, site.actor.ObjectId, interactable,
                     input ? std::string(aoc::world::harbour_input_action_name(input->action)) : std::string("?"),
                     npc->dialogue_root ? fmt::format(", {} {:#x}", npc->dialogue_root_name, npc->dialogue_root)
                                        : std::string{});
    }
    size_t vendors = 0, others = 0, missing = 0;
    for (const auto& npc : catalog.npcs()) {
        if (!harbour_npc_standing(npc.population_id)) {
            ++missing;
            spdlog::warn("[Harbour] {} is not in the population; {} does not stand", npc.population_id,
                         harbour_npc_words(npc));
            continue;
        }
        if (vendor_catalog().vendor_for(npc.population_id)) ++vendors;
        else ++others;
    }
    // Dialogue roots design/dialogues.json lacks: design generator
    // has not run since make_harbours.py (docs/harbours.md).
    std::string roots;
    for (const auto& [root, name] : catalog.dialogue_roots())
        if (!dialogue_catalog().root(root)) roots += (roots.empty() ? "" : ", ") + name;
    if (!roots.empty())
        spdlog::warn("[Harbour] design/dialogues.json has not {}: F on those NPCs opens nothing until "
                     "tools/re/cachedb_dialogues.py runs (docs/harbours.md)", roots);
    spdlog::info("[Harbour] {} harbours stand: {} NPCs ({} vendors, {} others, {} of them talk), {} stations; {} of "
                 "the catalog's rows missing", catalog.harbours().size(), vendors + others, vendors, others,
                 harbour_sites_.size(), catalog.stations().size(), missing);
}

bool GameServer::handle_harbour_interact(ClientState& cs, const std::string& client_key,
                             const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    using Action = aoc::world::HarbourInputAction;
    const auto found = harbour_sites_.find(request.interactable.ObjectId);
    if (found == harbour_sites_.end() || request.interactable.ServerId != found->second.interactable.ServerId ||
        request.interactable.Randomizer != found->second.interactable.Randomizer)
        return false;
    const auto& site = found->second;
    const auto& catalog = harbour_catalog();
    const auto* npc = catalog.npc(site.population_id);
    const auto* icd = npc ? catalog.icd(npc->icd) : nullptr;
    if (!icd) return false;
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const std::string words = harbour_npc_words(*npc);
    const uint16_t zone = request.zone_id.value_or(0);
    const auto* input = icd->input(zone);
    const auto action = input ? input->action : Action::Unknown;
    spdlog::info("[Harbour] {} presses {} on {}: ZoneID {}{}, {}{}", who,
                 action == Action::Dialogue && zone ? "G" : "F", words, zone, request.zone_id ? "" : " (none sent)",
                 input ? aoc::world::harbour_input_action_name(action) : "an input its ICD does not have",
                 action == Action::Dialogue && npc->dialogue_root
                     ? fmt::format(", dialogue {} {:#x}", npc->dialogue_root_name, npc->dialogue_root)
                     : std::string{});
    if (!input) return true;
    if (!npc_observed(cs, site.actor.ObjectId)) {
        spdlog::info("[Harbour] {} asks {}, and it is not open here; ignored", who, words);
        return true;
    }
    const double reach = icd->reach_cm();
    const auto distance = distance_to_trader(cs, site.actor.ObjectId);
    if (!distance || *distance > reach) {
        spdlog::info("[Harbour] {} asks {} from {}; refused", who, words,
                     distance ? fmt::format("{:.0f} cm, past its {:.0f} ({:.0f} radius + {:.0f} tolerance)", *distance,
                                            reach, icd->interact_radius_cm, icd->interact_tolerance_cm)
                              : std::string("where one of them stands, which is not known"));
        return true;
    }
    count_destiny_interact(client_key, icd->id);
    const auto open_dialogue = [&] {
        if (!npc->dialogue_root) {
            spdlog::info("[Harbour] {} talks to {}, which names no dialogue; nothing sent", who, words);
            return;
        }
        // The harbour's node goes with it, so the Storage Clerk's "access my storage" opens that node's warehouse
        // (warehouse.inl; all ten harbour nodes are in design/warehouses.json) and node requirements read it.
        const auto* here = catalog.harbour(npc->harbour);
        open_npc_dialogue(cs, client_key, who, site.actor, words, npc->dialogue_root, "", reach,
                          here ? here->node : 0);
    };
    switch (action) {
    case Action::Dialogue:
        open_dialogue();
        break;
    case Action::Unknown:
        // The Requisition Agent: retail's input opens the buy-order window
        // (OpenBuyOrderFulfillmentWindow), which this server has not.
        if (harbour_settings().requisition_agent_input == "dialogue") {
            spdlog::info("[Harbour] {}'s input opens the buy-order window (OpenBuyOrderFulfillmentWindow), not on "
                         "this server; its dialogue opens instead (requisition_agent_input \"dialogue\")", words);
            open_dialogue();
        } else {
            spdlog::info("[Harbour] {}'s input opens the buy-order window (OpenBuyOrderFulfillmentWindow), not on "
                         "this server; nothing opens (requisition_agent_input \"none\")", words);
        }
        break;
    case Action::ConstructionCrateSale:
        close_dialogue(cs, client_key, "the player opens a crate sale with F");
        open_construction_crate_sale(client_key, *npc, words, site.actor);
        break;
    case Action::OpenVendor:
    case Action::HarbourCrateSale:
    case Action::SportfishCrateSale:
        // A vendor's input on a row the VendorCatalog does not hold: its store
        // section (design/harbours.json's vendor_catalog) was not merged.
        spdlog::warn("[Harbour] {}'s {} is the VendorCatalog's, which has no harbour vendors (design/harbours.json's "
                     "vendor_catalog was not merged at load); nothing sent", words,
                     aoc::world::harbour_input_action_name(action));
        break;
    }
    return true;
}

void GameServer::open_vendor_crate_sale(ClientState& cs, const std::string& client_key, const std::string& who,
                            const VendorSite& site, const aoc::world::VendorNpc& npc,
                            const aoc::world::VendorInput& input) {
    using Action = aoc::world::HarbourInputAction;
    const auto& catalog = harbour_catalog();
    const auto* hnpc = catalog.npc(site.population_id);
    const auto* icd = hnpc ? catalog.icd(hnpc->icd) : nullptr;
    const auto* hinput = icd ? icd->input(input.zone) : nullptr;
    const auto action = hinput ? hinput->action : Action::Unknown;
    const std::string words = vendor_words(npc);
    switch (action) {
    case Action::HarbourCrateSale:
        open_harbour_crate_sale(client_key, site, npc);
        return;
    case Action::SportfishCrateSale:
        if (sportfish_crate_sale_hook_) {
            if (!sportfish_crate_sale_hook_(cs, client_key, who, site, npc))
                spdlog::info("[Harbour] {} asks {} for its sport-fish crate sale; the sport fishing lane's hook did "
                             "not answer it", who, words);
            return;
        }
        refuse_at_harbour(cs, client_key, who, "The Sportfishing Vendor cannot buy fish crates yet.",
                          words + "'s sport-fish crate sale: not built (the sport fishing lane's hook is unset)");
        return;
    case Action::ConstructionCrateSale:
        if (hnpc) open_construction_crate_sale(client_key, *hnpc, words, site.actor);
        return;
    default:
        spdlog::info("[Harbour] {} asks {} for a crate sale on input {}, which the harbour catalog does not "
                     "sell crates on; ignored", who, words, input.zone);
        return;
    }
}

const aoc::world::HarbourNpc* GameServer::harbour_npc_of_actor(uint64_t actor) {
    std::string population_id;
    if (const auto* site = harbour_site_of(actor)) population_id = site->population_id;
    else if (const auto* vendor = vendor_site_of(actor)) population_id = vendor->population_id;
    return population_id.empty() ? nullptr : harbour_catalog().npc(population_id);
}

bool GameServer::harbour_action_response(ClientState& cs, const std::string& client_key, const std::string& who,
                             const ClientState::DialogueReplication::Active& active,
                             const aoc::world::DialogueOutcome& outcome) {
    namespace emit = aoc::protocol::emit;
    using Codec = emit::StabledVehicleWindowCodec;
    if (!outcome.response) return false;
    const auto& catalog = harbour_catalog();
    if (catalog.empty()) return false;
    const auto* npc = harbour_npc_of_actor(active.npc);
    const auto* here = npc ? catalog.harbour(npc->harbour) : nullptr;
    if (!here) return false;
    const auto& settings = harbour_settings();
    const auto window = [&](uint8_t type, bool on, const char* switch_name) {
        if (!on) {
            spdlog::info("[Harbour] {} asks {} for the {} window: {} is off, the dialogue only closes", who,
                         harbour_npc_words(*npc), Codec::type_name(type), switch_name);
            return false;
        }
        // Offer the harbour's warehouse BEFORE sending 283: UCaravanMenu is shared with the
        // Caravan Master and its Storage button immediately prefetches 1012/158/814 (#2076).
        const bool storage = caravan_master_offer_storage(client_key, here->node);
        const auto parameters = Codec::window_parameters(here->node, type);
        if (type == Codec::kBoat) cs.boats.window_node = here->node;
        if (!send_controller_rpc(cs, cs.addr, client_key, Codec::kClientShowStabledVehicleWindow, parameters)) {
            if (type == Codec::kBoat) cs.boats.window_node = 0;
            if (storage)
                if (auto* w = warehouse()) w->withdraw(client_key);
            spdlog::warn("[Harbour] The {} window could not be sent to {}", Codec::type_name(type), who);
            return false;
        }
        spdlog::info("[Harbour] {} opens the {} window at {} (ClientShowStabledVehicleWindow {}, node {:#x}, {}, {} "
                     "bits; storage {})", who, type == Codec::kBoat ? "Harbormaster" : "Caravansary", here->display_name,
                     Codec::kClientShowStabledVehicleWindow, here->node, Codec::type_name(type), parameters.bit_pos(),
                     storage ? "offered" : "unavailable");
        return true;
    };
    if (outcome.response == catalog.action_response("harbor_master_window"))
        return window(Codec::kBoat, settings.harbor_master_window, "harbor_master_window");
    if (outcome.response == catalog.action_response("caravan_management")) {
        if (settings.caravan_master_window) return false;  // the caravans' window (caravan_master.inl)
        spdlog::info("[Harbour] {} asks {} for the Caravan window: caravan_master_window is off, the dialogue only "
                     "closes", who, harbour_npc_words(*npc));
        return true;
    }
    if (outcome.response == catalog.action_response("reset_ships")) {
        if (!settings.reset_ships) {
            spdlog::info("[Harbour] {} asks {} to destroy their ships: reset_ships is off; nothing done", who,
                         harbour_npc_words(*npc));
        } else if (harbour_reset_ships_hook_) {
            spdlog::info("[Harbour] {} asks {} to destroy their active or deploying ships (AR_ResetShips {:#x}); the "
                         "boats lane does it", who, harbour_npc_words(*npc), outcome.response);
            harbour_reset_ships_hook_(cs, client_key, who, here->node);
        } else {
            spdlog::info("[Harbour] {} asks {} to destroy their ships: no ship system on this server, nothing to "
                         "destroy", who, harbour_npc_words(*npc));
        }
        return true;  // the choice leads back to the greeting either way
    }
    // AR_ResetCaravans: the caravans' (dialogue.inl's Send case, CaravanMaster::reset).
    return false;
}

std::optional<GameServer::HarbourQuote> GameServer::quote_harbour_crate(const aoc::items::ItemInstance& crate, const aoc::world::Harbour& at,
                                                std::string& why) {
    const auto& catalog = harbour_catalog();
    HarbourQuote quote;
    quote.recipe = catalog.recipe_for_crate(crate.variant.item_id);
    if (!quote.recipe) {
        why = item_display_name(crate.variant.item_id) + " is no harbour crate";
        return std::nullopt;
    }
    const auto priced = price_crate(crate, at.node, why);
    if (!priced) return std::nullopt;
    quote.origin = priced->origin;
    quote.at = priced->at;
    quote.origin_region = priced->origin_region;
    quote.at_region = priced->at_region;
    quote.payout = priced->payout;
    quote.flux = priced->payout.paid;  // the category's tier is Seal_of_Design: Verdant Flux
    return quote;
}

std::string GameServer::harbour_quote_text(const HarbourQuote& quote) {
    const auto& p = quote.payout;
    if (quote.recipe && quote.recipe->smuggler())
        return fmt::format("base {:.4f} -> {} x 1.0 (a smuggler's crate pays its base anywhere) = {:.2f} -> {} Verdant "
                           "Flux", p.base, p.unit, p.price, quote.flux);
    if (p.same_node)
        return fmt::format("base {:.4f} -> {} x {} at its own node = {:.2f} -> {} Verdant Flux", p.base, p.unit, p.mult,
                           p.price, quote.flux);
    return fmt::format("base {:.4f} -> {} x {:.4f} = {:.2f} -> {} Verdant Flux: {:.1f} m (x{:.4f}), region {}-{} x{}, {} "
                       "turn-in(s) here x{}", p.base, p.unit, p.mult, p.price, quote.flux, p.distance_m, p.distance_mult,
                       quote.origin_region, quote.at_region, p.econ_mult, p.turn_ins, p.turn_in_mult);
}

std::vector<aoc::protocol::emit::VendorCodec::NodeCosts> GameServer::harbour_sell_window_nodes() {
    std::vector<aoc::protocol::emit::VendorCodec::NodeCosts> nodes;
    if (harbour_settings().crate_trade.sell_window_nodes == "harbours")
        for (const auto& h : harbour_catalog().harbours()) nodes.push_back({h.node, {}});
    return nodes;
}

void GameServer::open_harbour_crate_sale(const std::string& client_key, const VendorSite& site, const aoc::world::VendorNpc& npc) {
    const auto& catalog = harbour_catalog();
    const auto* hnpc = catalog.npc(site.population_id);
    const auto* here = hnpc ? catalog.harbour(hnpc->harbour) : nullptr;
    if (!here) return;
    crate_sales_.open(client_key, aoc::commodity_crates::SaleVendor{vendor_words(npc), here->node, site.actor, 0, hnpc->icd});
}

void GameServer::open_construction_crate_sale(const std::string& client_key, const aoc::world::HarbourNpc& npc, const std::string& words,
                                  const aoc::protocol::emit::FIntrepidNetworkGUID& actor) {
    const auto* here = harbour_catalog().harbour(npc.harbour);
    if (!here) return;
    crate_sales_.open(client_key, aoc::commodity_crates::SaleVendor{words, here->node, actor, 0, npc.icd});
}

std::optional<std::pair<uint64_t, uint64_t>> GameServer::harbour_plot_ids(const std::string& plot_name) {
    static const std::map<std::string, std::pair<uint64_t, uint64_t>> by_name = [this] {
        std::map<std::string, std::pair<uint64_t, uint64_t>> out;
        try {
            std::ifstream in(config_.design_directory / "service-building-plots.json");
            const auto doc = nlohmann::json::parse(in);
            for (const auto& record : doc.at("records")) {
                const auto buildings = record.value("buildings", nlohmann::json::array());
                if (buildings.empty() || !record.contains("guid") || !record.contains("name")) continue;
                out[record.at("name").get<std::string>()] = {
                    std::stoull(record.at("guid").get<std::string>(), nullptr, 16),
                    std::stoull(buildings.front().at("guid").get<std::string>(), nullptr, 16)};
            }
        } catch (const std::exception& ex) {
            spdlog::warn("[Harbour] design/service-building-plots.json could not be read: {}", ex.what());
        }
        return out;
    }();
    if (const auto found = by_name.find(plot_name); found != by_name.end()) return found->second;
    return std::nullopt;
}

std::vector<GameServer::StationSite> GameServer::harbour_station_sites() {
    std::vector<StationSite> sites;
    const auto& catalog = harbour_catalog();
    if (catalog.empty()) return sites;
    const auto& trade = catalog.crate_trade();
    for (const auto& row : catalog.stations()) {
        const auto* here = catalog.harbour(row.harbour);
        if (!here) continue;
        const auto allocation = allocate_player_block("station:harbour:" + row.harbour);
        if (!allocation.is_valid()) throw std::runtime_error(row.harbour + " harbour station: NetGUID allocation failed");
        StationSite site;
        site.harbour = row.harbour;
        site.place = row.harbour;
        site.place_name = here->display_name;
        site.kind = aoc::world::StationKind::CommodityStarter;  // for the code that switches on it; `harbour` decides
        site.window = trade.station_window;
        site.word = "commodity";
        site.spawn_name = row.spawn_name;
        site.spawn = row.spawn;
        auto& p = site.placement;
        p.actor = aoc::net::CraftingStationEmitter::mint(allocation);
        p.class_path = row.class_path.empty() ? trade.station_class : row.class_path;
        if (const auto checksum = trade_catalog().crafting().class_checksum) p.class_checksum = checksum;
        p.x_cm = row.position_cm[0];
        p.y_cm = row.position_cm[1];
        p.z_cm = row.position_cm[2];
        p.yaw_deg = row.yaw_deg;
        p.station_guid = aoc::net::CraftingStationEmitter::station_guid_for(row.spawn, here->node);
        p.node = here->node;
        if (const auto ids = harbour_plot_ids(row.plot)) {
            p.plot = ids->first;
            p.building = ids->second;
        } else {
            spdlog::warn("[Harbour] {}'s Commodity Station is not placed: its plot {} is not in "
                         "design/service-building-plots.json", here->display_name, row.plot);
            continue;
        }
        p.input = trade.station_interaction;
        p.mounted_interaction_mode = 3;  // DismountAndInteract, retail pkt218's
        aoc::net::CraftingStationEmitter::build_open(p, aoc::net::kPopulationFirstChannel,
                                                     aoc::net::NpcEmitter::kFirstChannelSequence, {});
        sites.push_back(std::move(site));
    }
    return sites;
}

std::string GameServer::harbour_station_words(const StationSite& site) {
    const auto& catalog = harbour_catalog();
    const auto& trade = catalog.crate_trade();
    const auto& settings = harbour_settings().crate_trade;
    std::string out = "packs ";
    const auto recipes = catalog.recipes_at(site.harbour);
    for (size_t i = 0; i < recipes.size(); ++i) {
        const auto* r = recipes[i];
        std::string counts, tags;
        for (const auto& cost : r->tag_costs) {
            counts += (counts.empty() ? "" : "/") + std::to_string(cost.count);
            if (tags.empty() && cost.tags.size() > 1) tags = cost.tags[1];
        }
        out += (i ? "; or " : "") + r->crate_name + " from " + r->certificate_name + " and " + counts + " " +
               (tags.empty() ? std::string("commodities of any region") : tags + " commodities");
    }
    if (recipes.empty()) out += "nothing";
    out += settings.fee_mode == "glint"   ? fmt::format("; the fee is {} Glint (+tax)", trade.fee)
           : settings.fee_mode == "copper" ? "; the fee is " + money_text(settings.fee_copper) + " (+tax)"
                                           : std::string("; no fee (fee_mode none)");
    if (!settings.enabled || !settings.packing) out += " -- packing is off (config/harbours.json)";
    return out;
}

uint64_t GameServer::harbour_fee(const StationSite& site, const std::string& mode, const std::string& character_id) {
    namespace emit = aoc::protocol::emit;
    if (mode == "none") return 0;
    const auto base = mode == "copper" ? harbour_settings().crate_trade.fee_copper : harbour_catalog().crate_trade().fee;
    return emit::CraftingCodec::unit_fee(base, station_tax(site, character_id));
}

aoc::world::HarbourCraftOutcome GameServer::plan_harbour_pack(size_t index, const aoc::protocol::emit::StartCraft& request,
                                                  const aoc::items::InventorySnapshot& inventory) {
    const auto& site = station_sites_[index];
    const auto& catalog = harbour_catalog();
    const auto* here = catalog.harbour(site.harbour);
    if (!here)
        return aoc::world::StationCraftRefusal{"This station packs nothing yet.", "its harbour is not in the catalog"};
    return aoc::world::plan_harbour_craft(
        catalog, *here, request, inventory, harbour_settings().crate_trade.requires_materials,
        [this](uint64_t item, uint32_t quality) { return item_rarity(item, quality); },
        [this](uint64_t item) { return item_display_name(item); });
}

std::string GameServer::harbour_takes_text(const std::vector<aoc::world::StationCraftTake>& takes) {
    std::string out;
    for (const auto& taken : takes)
        out += (out.empty() ? "" : ", ") + item_display_name(taken.item) +
               (taken.certificate ? fmt::format(" (quality {})", taken.quality) : fmt::format(" x{}", taken.quantity));
    return out.empty() ? std::string("nothing") : out;
}

void GameServer::start_harbour_craft(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                         size_t index, const aoc::protocol::emit::StartCraft& request) {
    namespace emit = aoc::protocol::emit;
    const std::string& who = state.identity.name;
    const auto& site = station_sites_[index];
    const auto& catalog = harbour_catalog();
    const auto& trade = catalog.crate_trade();
    const auto& settings = harbour_settings().crate_trade;
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        refuse_craft(cs, client_key, who, callout, why, true, "[Harbour]");
    };
    if (!settings.enabled || !settings.packing)
        return refuse("Harbour crates cannot be packed here yet.",
                      "config/harbours.json crate_trade." + std::string(settings.enabled ? "packing" : "enabled") +
                          " is off");
    const auto distance = distance_to_station(cs, site);
    if (!distance || *distance > trade.reach_cm())
        return refuse("You are too far from the station.",
                      distance ? fmt::format("{:.0f} cm from {}, past its {:.0f}", *distance, station_label(site),
                                             trade.reach_cm())
                               : "where the player stands is not known");
    if (cs.harbour_craft || cs.station_craft) return refuse("A craft is under way already.", "one at a time");
    if (!request.transaction) return refuse("The craft could not be read.", "the 943 names no transaction");
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(state.identity.id);
    } catch (const std::exception& ex) {
        return refuse("Your bags could not be read.", std::string("the inventory was not read: ") + ex.what());
    }
    if (!inventory) return refuse("Your bags could not be read.", "no stored inventory");
    const auto outcome = plan_harbour_pack(index, request, *inventory);
    if (const auto* refusal = std::get_if<aoc::world::StationCraftRefusal>(&outcome))
        return refuse(refusal->callout, refusal->why);
    const auto& plan = std::get<aoc::world::HarbourCraftPlan>(outcome);
    const std::string mode = settings.fee_mode;
    const uint64_t fee = harbour_fee(site, mode, state.identity.id);
    std::string fee_said = "none";
    std::optional<aoc::world::GlintFeePayment> glint;   // retail's rule (GlintPayment), kept for the room check below: the takes in order and the change they overpay
    if (mode == "glint") {
        const auto& glint_tiers = creature_loot().glint_tiers();   // the table a corpse pays out of
        glint = aoc::world::plan_glint_payment(*inventory, glint_tiers, fee);
        if (!glint)
            return refuse(fmt::format("Not enough Glint: the fee is {}.", fee),
                          fmt::format("the fee {} Glint and the bags hold {}", fee,
                                      aoc::world::glint_held(*inventory, glint_tiers)));
        fee_said = fmt::format("{} Glint", fee);
    } else if (mode == "copper") {
        if (!stored_.wallet_restored(state.identity.id))
            return refuse("Your purse could not be read; nothing was crafted.",
                          "the stored wallet was not read this session");
        const uint64_t copper = copper_currency();
        const auto held = state.currencies.contains(copper) ? state.currencies.at(copper) : 0;
        if (held < fee)
            return refuse(aoc::net::StationCraft::short_of_copper(static_cast<int64_t>(fee)),
                          fmt::format("the fee {} and the purse holds {}", money_text(fee), money_text(held)));
        fee_said = money_text(fee);
    }
    // Room, asked now as the store asks it when the pack is due (settle_harbour_craft): net::crate_pack_room_refusal (src/features/crafting/net/station_craft.h), the function a node's pack asks in
    // StationCraft::plan_crate -- the dry run of the one store over the takes, the materials' and the Glint fee's, with the crate onto the back and the Glint's change beside it, the arguments craft_equipped
    // is handed there (net::crate_pack_store_args). A pack the bags cannot hold is refused when the 943 comes, not after the player has waited the craft out for it, as a node's is: a callout and a 174,
    // nothing pending, taken or charged. The callout is that function's: net::store_refusal_callout of the store's words, the one mapping of a store's refusal that the node pack and settle_harbour_craft tell
    // it by (the no-room words, the user's answer of 2026-10-17, for a store with no room, the pack's own for any other). The store asks again when the pack is due, from the bags as they are then.
    std::vector<aoc::world::StationCraftTake> takes = plan.takes;
    if (glint) takes.insert(takes.end(), glint->takes.begin(), glint->takes.end());
    if (const auto no_room = aoc::net::crate_pack_room_refusal(
            equipment_service(), *inventory, state.identity.class_name, takes, glint, plan.recipe->crate, plan.crate_quality))
        return refuse(no_room->callout, no_room->why);
    const auto now = std::chrono::steady_clock::now();
    const double seconds = settings.craft_seconds;
    cs.harbour_craft = ClientState::HarbourCraft{
        index, request, mode, fee, now,
        now + std::chrono::milliseconds(static_cast<int64_t>(std::llround(seconds * 1000.0)))};
    spdlog::info("[Harbour] {} starts packing {} at {}: transaction {}, quality {} from {}{}, the fee {}; done in {} s",
                 who, plan.recipe->crate_name, station_label(site),
                 emit::CraftingCodec::transaction_hex(*request.transaction), plan.crate_quality,
                 harbour_takes_text(plan.takes),
                 plan.skipped.empty() ? std::string{}
                                      : fmt::format(" ({} named and not taken: materials are not required)",
                                                    plan.skipped.size()),
                 fee_said, seconds);
    if (seconds <= 0) settle_harbours(cs, client_key);
}

void GameServer::settle_harbour_craft(ClientState& cs, const std::string& client_key) {
    namespace emit = aoc::protocol::emit;
    const auto craft = *cs.harbour_craft;
    cs.harbour_craft.reset();
    const auto state = character_states_.snapshot(client_key);
    if (!state || craft.station >= station_sites_.size()) return;
    const std::string who = state->identity.name;
    const std::string& id = state->identity.id;
    const auto& site = station_sites_[craft.station];
    const auto& catalog = harbour_catalog();
    const auto& trade = catalog.crate_trade();
    const auto* here = catalog.harbour(site.harbour);
    if (!here) return;
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        refuse_craft(cs, client_key, who, callout, why, true, "[Harbour]");
    };
    const std::string transaction = emit::CraftingCodec::transaction_hex(*craft.request.transaction);
    const auto distance = distance_to_station(cs, site);
    if (!distance || *distance > 1000)
        return refuse("You walked away from the station; nothing was packed.",
                      distance ? fmt::format("{:.0f} cm from {} when the pack was due", *distance, station_label(site))
                               : "where the player stands is not known");
    if (refused_while_dead(cs, client_key, "finish a craft")) {
        send_interrupt_craft(cs, client_key);
        return;
    }
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(id);
    } catch (const std::exception& ex) {
        return refuse("Your bags could not be read; nothing was packed.",
                      std::string("the inventory was not read when the pack was due: ") + ex.what());
    }
    if (!inventory) return refuse("Your bags could not be read; nothing was packed.", "no stored inventory");
    const auto outcome = plan_harbour_pack(craft.station, craft.request, *inventory);
    if (const auto* refusal = std::get_if<aoc::world::StationCraftRefusal>(&outcome))
        return refuse(refusal->callout, "when the pack was due, " + refusal->why);
    const auto& plan = std::get<aoc::world::HarbourCraftPlan>(outcome);
    std::vector<aoc::world::StationCraftTake> takes = plan.takes;
    std::optional<aoc::world::GlintFeePayment> glint;   // retail's rule (GlintPayment): the takes in order and the change they overpay
    if (craft.fee_mode == "glint") {
        const auto& glint_tiers = creature_loot().glint_tiers();
        glint = aoc::world::plan_glint_payment(*inventory, glint_tiers, craft.fee);
        if (!glint)
            return refuse(fmt::format("Not enough Glint: the fee is {}.", craft.fee),
                          fmt::format("when the pack was due the bags hold {} Glint",
                                      aoc::world::glint_held(*inventory, glint_tiers)));
        takes.insert(takes.end(), glint->takes.begin(), glint->takes.end());
    }
    // The takes and the change, built as a node crate's are (net::crate_pack_store_args, StationCraft::finish_crate): the change is new stacks in the worn bags, made by the same store as the takes and the crate
    // (EquipmentService::craft_equipped, `beside`), as a vendor's is (buy_with_glint). A bag with no room for it refuses the whole pack: nothing is taken.
    const auto store_args = aoc::net::crate_pack_store_args(takes, glint);
    // Copper: the fee and the crate in ONE transaction (docs/persistence.md "Database functions"): the inventory save
    // carries economy.adjust(-fee), so the materials, the crate and the fee are stored together or not at all. The
    // purse takes the stored balance after the commit. Glint is among the takes, items like the materials.
    const uint64_t copper = copper_currency();
    std::optional<uint64_t> purse;
    if (craft.fee_mode == "copper") {
        const auto held = state->currencies.contains(copper) ? state->currencies.at(copper) : 0;
        if (held < craft.fee)  // refused without asking the database; its AR001 below is the authority
            return refuse(aoc::net::StationCraft::short_of_copper(static_cast<int64_t>(craft.fee)),
                          "the purse no longer covers the fee when the pack was due");
    }
    aoc::items::EquipmentService::SlotGrant made;
    const auto pack = [&] {
        postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Harbour}, [&] {
            made = equipment_service().craft_equipped(id, state->identity.class_name, kBackpackStorage.capacity,
                                                      store_args.takes, plan.recipe->crate, aoc::items::EquipSlot::CargoHold,
                                                      plan.crate_quality,
                                                      aoc::items::CrateOrigin{random_item_instance_id(), plan.origin_node},
                                                      &GameServer::random_item_instance_id, fdatetime_now_ticks(), store_args.change);
        });
    };
    try {
        if (craft.fee_mode == "copper")
            purse = stored_.store_with_money(postgres_inventory(), id, copper, -static_cast<int64_t>(craft.fee), {aoc::storage::pg::MoneyReason::StationFee}, pack);
        else
            pack();
    } catch (const aoc::storage::pg::DatabaseError& ex) {
        // An outcome in doubt (a connection that died around the COMMIT) is read again, never left on a guess (docs/anticheat.md entry 11).
        if (!aoc::net::CharacterPersistence::nothing_committed(ex)) {
            postgres_inventory().resync(id);
            cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
        }
        if (ex.is(aoc::storage::pg::kInsufficientFunds))
            return refuse(aoc::net::StationCraft::short_of_copper(static_cast<int64_t>(craft.fee)),
                          "the stored purse no longer covers the fee when the pack was due (AR001)");
        return refuse("The station could not pack the crate.",
                      std::string("the pack could not be stored, the fee neither: ") + ex.what());
    } catch (const std::exception& ex) {
        // The store's refusal when the pack is due (a bag filled within the 3 s since the 943 asked, a stack that is gone): nothing was taken or made. Told by the mapping a node's finish_crate tells it by
        // (net::store_refusal_callout, src/features/crafting/net/station_craft.h:314; station_craft.cpp:1016), so bags with no room hear the no-room words here as there. The DatabaseError above is a failure of the
        // database, no verdict of the store's: it says the pack's words as finish_crate does (station_craft.cpp:1013).
        return refuse(aoc::net::store_refusal_callout(ex.what()), std::string("the inventory refused the pack: ") + ex.what());
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);
    // The events, in the order retail sends a node crate's pack (design generator:8-42): the
    // materials' Removes, the Glint's Removes (one a take, each naming the stack as it was before the pack: no toast, no instigator), the change's Add (a storage
    // change of its own: a toast, no instigator, no transaction), the fee's 266, the crate's Add with the 943's transaction. INFERRED for a harbour: that order is
    // read from the node crate captures, no harbour pack was ever captured (docs/trading.md "Packing a node's commodity crates"). The inventories between them are
    // `stages` (CratePackStages), the same a node's pack is told between: the diff from the bags as they were to its `materials_taken` is the materials' Removes
    // alone, the Glint's own are its `glint_takes`, `removed` to `with_change` is the change's Add and `with_change` to `with_crate` the crate's.
    // The materials' Removes and the crate's Add are a craft's events (aoc::world::craft_storage_events, the builder the node pack's relay and every station's craft use): the character is their instigator
    // (lines 11, 15, 19, 23 and 42), the Removes are ordered by the plan's takes with the certificate last, the toast says the count moved and the crate's Add carries the 943's transaction. The change's Add is built
    // by it too, naming nobody, ordering nothing and with no transaction (lines 26-36). This function holds no ordering and no toast of its own.
    const auto stages = aoc::net::stage_crate_pack(made, glint);
    const std::string instigator = emit::CharacterGuidCodec::parse(id) ? id : "";
    // The stacks the materials' Removes are ordered by: the plan's takes in the order it makes them, a stack named once however many takes it gave, as finish_crate names them. The Glint's takes are no Removes of
    // that group (stages.materials_taken leaves them to `glint_removed`), so they rank nothing.
    const std::vector<std::string> taken_ids = aoc::world::craft_taken_ids(plan.takes);
    std::vector<emit::ItemStorageEventWire> materials_removed, glint_removed, change_added, crate_added;
    bool described = true;
    try {
        const auto replies = storage_event_replies(cs, client_key);
        const auto toast = [this](const emit::PlainItemWireState& item, uint8_t type) { return loot_toast(item, type); };
        materials_removed = aoc::world::craft_storage_events(replies, stages.before, stages.materials_taken, instigator, taken_ids, {}, "", toast);
        if (!stages.glint_takes.empty()) glint_removed = replies.removals(stages.before, stages.glint_takes, "");
        change_added = aoc::world::craft_storage_events(replies, stages.removed, stages.with_change, "", {}, {}, "", toast);
        crate_added = aoc::world::craft_storage_events(replies, stages.with_change, stages.with_crate, instigator, {}, {made.item.id}, transaction, toast);
    } catch (const std::exception& ex) {
        spdlog::warn("[Harbour] What {}'s pack moved cannot be described as storage events: {}", who, ex.what());
        described = false;
    }
    const auto send_group = [&](const std::vector<emit::ItemStorageEventWire>& events) {
        return events.empty() || send_storage_events(cs, cs.addr, client_key, events, "Harbour", id);
    };
    if (described) described = send_group(materials_removed) && send_group(glint_removed) && send_group(change_added);
    bool called = true;
    if (craft.fee_mode != "none" && craft.fee) {
        const uint64_t tier = craft.fee_mode == "glint" ? trade.fee_tier
                              : trade_catalog().money_tier() ? trade_catalog().money_tier()
                                                             : emit::VendorCodec::kMoneyTier;
        called = send_controller_rpc(cs, cs.addr, client_key, emit::VendorCodec::kClientShowCurrencyCallout,
                                     emit::VendorCodec::currency_callout_parameters(tier,
                                                                                    -static_cast<int64_t>(craft.fee)))
                     .has_value();
    }
    // The Drop Crate button, INFERRED from the node pack (StationCraft::finish_crate; design generator:38 and :43): a 213 after the 266 and another
    // after the crate's Add, the same slot, to a bar that lacks the button. Asked once, and only asked: nothing is stored (drop_crate_button). A 213 the client did not get leaves the pack as it is, only logged.
    const auto crate_told = bracket_crate_add(cs, cs.addr, client_key, id, [&] { return described && send_group(crate_added); });
    described = crate_told.added;
    const bool button_told = crate_told.told;
    if (!described) cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
    if (purse)
        if (const auto now = character_states_.snapshot(client_key)) replicate_wallet(cs, cs.addr, client_key, *now);
    // The recipe's Adventuring XP follows the crate's Add and the wallet, as a node pack's does (StationCraft::finish_crate; retail follows the Add with an XPTracker Adventuring update,
    // design generator:43-44): the node pack's own member, once, and only for a pack that went through -- every refusal above returned before
    // this line. INFERRED: no harbour pack was ever captured, and the amount is the recipe's own entry, not a measured delta; each of the 11 harbour recipes carries the same xp entry as the node pack's, type 1
    // (Adventuring), design/crafting-recipes.json:127647-127652 and ten more (docs/trading.md "Packing a node's commodity crates", "Crafting XP").
    const auto xp_log = station_craft().grant_crate_experience(*plan.recipe, client_key, id, plan.crate_quality);
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - craft.started);
    std::string fee_said = "none";
    if (craft.fee_mode == "glint") {
        std::string change_said;
        for (const auto& item : glint->change)
            change_said += (change_said.empty() ? "" : ", ") + item_display_name(item.item_id) + fmt::format(" x{}", item.quantity);
        fee_said = fmt::format("{} Glint ({}{})", craft.fee, harbour_takes_text(glint->takes),
                               glint->paid > craft.fee ? fmt::format(", {} more than the fee, given back as {}", glint->paid - craft.fee,
                                                                     change_said.empty() ? std::string("nothing") : change_said)
                                                       : std::string{});
    } else if (craft.fee_mode == "copper")
        fee_said = money_text(craft.fee) + (purse ? ", " + money_text(*purse) + " left" : std::string{});
    spdlog::info("[Harbour] {} packs {} (quality {}, crate {}) at {}: took {}{}, the fee {}; transaction {}, {} ms after "
                 "the 943{}{}{}", who, plan.recipe->crate_name, plan.crate_quality,
                 made.item.crate ? made.item.crate->crate_guid : "", station_label(site), harbour_takes_text(plan.takes),
                 plan.skipped.empty() ? std::string{} : fmt::format(" ({} named and not held)", plan.skipped.size()),
                 fee_said, transaction, ms.count(), xp_log, called ? "" : " (the 266 callout could not be sent)",
                 button_told ? "" : " (the Drop Crate button could not be sent)");
    if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Harbour, id, plan.recipe->crate_name, station_label(site), aoc::drop_log::items_of(made.item));
    for (const auto& skipped : plan.skipped) spdlog::info("[Harbour]   not taken: {}", skipped);
    sync_trader_sell_crate(cs, client_key, trader_back_of(made.inventory));
}

void GameServer::settle_harbours(ClientState& cs, const std::string& client_key) {
    if (cs.harbour_craft && std::chrono::steady_clock::now() >= cs.harbour_craft->due)
        settle_harbour_craft(cs, client_key);
}

std::string GameServer::harbour_goto(const std::array<double, 3>& at, double yaw_deg) {
    const double radians = yaw_deg * 3.14159265358979323846 / 180.0;
    const double x = at[0] + 150.0 * std::cos(radians), y = at[1] + 150.0 * std::sin(radians);
    double face = yaw_deg + 180.0;
    while (face > 180.0) face -= 360.0;
    return fmt::format("!goto {:.0f} {:.0f} {:.0f} {:.0f}", x, y, at[2], face);
}

std::string GameServer::give_harbour_items(ClientState& cs, const std::string& client_key, uint64_t item, uint32_t quantity,
                               std::optional<uint32_t> quality, std::optional<aoc::items::CrateOrigin> origin) {
    const auto state = character_states_.snapshot(client_key);
    if (!state) return "Character is no longer in the world";
    const auto& id = state->identity.id;
    const uint32_t chunk = std::max<uint32_t>(1, equipment_service().max_stack_of({item, 0}));
    try {
        for (uint32_t left = quantity; left;) {
            const uint32_t n = std::min(left, chunk);
            const auto before = inventory_repository().load(id);
            if (!before) return "no stored inventory";
            const auto grant = postgres_inventory().with_reason({aoc::storage::pg::ItemReason::GmGive, id}, [&] {
                return equipment_service().grant_item(id, state->identity.class_name, kBackpackStorage.capacity,
                                                      item, n, std::nullopt, &GameServer::random_item_instance_id,
                                                      fdatetime_now_ticks(), quality, origin);
            });
            aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(
                id, grant.inventory);
            if (!send_trade_storage_events(cs, cs.addr, client_key, *state, *before, grant.inventory))
                cs.equipment_restore_sent = false;
            if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Gm, id, "!harbour", "", {{item, n, quality.value_or(0), -1}});
            left -= n;
        }
    } catch (const std::exception& ex) {
        return ex.what();
    }
    return {};
}

void GameServer::add_harbour_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key) {
    // The harbour a word names, else the nearest one.
    const auto harbour_for = [this, &cs](const std::string& text) -> const aoc::world::Harbour* {
        const auto& catalog = harbour_catalog();
        if (!text.empty()) return catalog.harbour_named(text);
        if (!cs.position_current) return nullptr;
        const auto nearest = catalog.nearest((*cs.position_current)[0], (*cs.position_current)[1]);
        return nearest ? nearest->first : nullptr;
    };
    // A rarity named by number (1-6) or by name, from the last word.
    const auto rarity_of = [](const ChatCommandInvocation& in, size_t& words) -> std::optional<size_t> {
        if (in.size() <= 1) return std::nullopt;
        std::string last = in.arguments.back();
        for (auto& c : last) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (const auto number = in.number(in.size() - 1); number && *number >= 1 && *number <= 6) {
            --words;
            return *number - 1;
        }
        for (size_t i = 0; i < aoc::items::kRarityNames.size(); ++i) {
            std::string name = aoc::items::kRarityNames[i];
            for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (name == last) {
                --words;
                return i;
            }
        }
        return std::nullopt;
    };
    table.add({"!harbours", "", "the ten harbours, nearest first, each with its Harbor Master's !goto",
               [this, &cs](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto& catalog = harbour_catalog();
                   if (catalog.empty()) return in.reply("No harbours are loaded (design/harbours.json)");
                   std::vector<std::pair<double, const aoc::world::Harbour*>> rows;
                   for (const auto& h : catalog.harbours()) {
                       double distance = 0;
                       if (cs.position_current)
                           distance = std::hypot((*cs.position_current)[0] - h.node_location_cm[0],
                                                 (*cs.position_current)[1] - h.node_location_cm[1]);
                       rows.emplace_back(distance, &h);
                   }
                   std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                   for (const auto& [distance, h] : rows) {
                       const auto* master = catalog.npc_at(h->key, "harbor_master");
                       in.reply(fmt::format("{} ({}, {}) {:.0f} m: {}", h->display_name, h->key, h->region,
                                            distance / 100.0,
                                            master ? harbour_goto(master->position_cm, master->yaw_deg)
                                                   : std::string("no Harbor Master")));
                   }
               }});
    table.add({"!harbour",
               "[harbour] | nodecurrency <n> | glint <n> | cert [harbour] [rarity] | materials [harbour] | "
               "crate [harbour] [rarity] | quote | flux",
               "a harbour's NPCs and station with a !goto each (the nearest, or the one named); node currency, Glint, "
               "a certificate, a recipe's materials or a crate to try the harbour crate trade with; what the crate on "
               "your back pays at each harbour; your Verdant Flux",
               [this, &cs, client_key, harbour_for, rarity_of](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto& catalog = harbour_catalog();
                   if (catalog.empty()) return in.reply("No harbours are loaded (design/harbours.json)");
                   const auto& trade = catalog.crate_trade();
                   const std::string sub = in.empty() ? std::string{} : in.arguments[0];
                   const auto state = character_states_.snapshot(client_key);
                   if (!state) return in.reply("Character is no longer in the world");
                   const std::string& id = state->identity.id;
                   if (sub == "nodecurrency") {
                       const auto amount = in.number(1);
                       if (in.size() != 2 || !amount) return in.reply("Usage: !harbour nodecurrency <n>");
                       if (!stored_.wallet_restored(id))
                           return in.reply("Your stored wallet was not read this session; it is not written over");
                       // One economy.adjust, adopted after its commit (CharacterPersistence::adjust_currency).
                       const auto now = stored_.adjust_currency(id, kHarbourNodeCurrency, static_cast<int64_t>(*amount),
                                                                 {aoc::storage::pg::MoneyReason::GmGive, aoc::storage::pg::PartyKind::System, {}, id});
                       if (!now) return in.reply("The wallet refused it");
                       if (const auto after = character_states_.find(id)) replicate_wallet(cs, cs.addr, client_key, *after);
                       spdlog::info("[Harbour] {} is given {} node currency (!harbour nodecurrency), {} held",
                                    state->identity.name, *amount, *now);
                       return in.reply(fmt::format("{} node currency in your wallet", *now));
                   }
                   if (sub == "glint") {
                       const auto amount = in.number(1);
                       if (in.size() != 2 || !amount || !*amount) return in.reply("Usage: !harbour glint <n>");
                       const auto& glint_tiers = creature_loot().glint_tiers();
                       if (glint_tiers.empty())
                           return in.reply("The Glint tiers are not loaded (design/creature-loot.json glint_tiers)");
                       const uint64_t dull = glint_tiers.front().item_id;
                       const auto failed = give_harbour_items(cs, client_key, dull, *amount, std::nullopt, std::nullopt);
                       if (!failed.empty()) return in.reply("The Glint could not be given: " + failed);
                       spdlog::info("[Harbour] {} is given {} {} (!harbour glint)", state->identity.name, *amount,
                                    item_display_name(dull));
                       return in.reply(fmt::format("{} {} in your bags: the harbour crate fee is {} (+tax)", *amount,
                                                   item_display_name(dull), trade.fee));
                   }
                   if (sub == "cert" || sub == "materials" || sub == "crate") {
                       size_t words = in.size();
                       const auto rarity = sub == "materials" ? std::nullopt : rarity_of(in, words);
                       const auto* here = harbour_for(in.join(1, words));
                       if (!here) return in.reply("No harbour \"" + in.join(1, words) + "\": !harbours lists them");
                       const auto recipes = catalog.recipes_at(here->key);
                       if (recipes.empty()) return in.reply(here->display_name + " packs no crate");
                       const auto* recipe = recipes.front();
                       // The Lawless Package is sold Rare to Legendary.
                       const size_t r = rarity ? *rarity
                                               : (recipe->certificate_name == "Lawless Package" ? 2 : 0);
                       if (sub == "crate") {
                           try {
                               auto grant = postgres_inventory().with_reason({aoc::storage::pg::ItemReason::GmGive, id}, [&] {
                                   return equipment_service().grant_equipped(
                                       id, state->identity.class_name, kBackpackStorage.capacity, recipe->crate,
                                       aoc::items::EquipSlot::CargoHold, aoc::items::kRarityQualityFloors[r],
                                       aoc::items::CrateOrigin{random_item_instance_id(), here->node},
                                       &GameServer::random_item_instance_id, fdatetime_now_ticks());
                               });
                               aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}
                                   .apply(id, grant.inventory);
                               if (!send_trade_storage_events(cs, cs.addr, client_key, *state, grant.before,
                                                              grant.inventory))
                                   cs.equipment_restore_sent = false;
                               if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Gm, id, "!harbour", here->display_name, aoc::drop_log::items_of(grant.item));
                               sync_trader_sell_crate(cs, client_key, trader_back_of(grant.inventory));
                           } catch (const std::exception& ex) {
                               return in.reply("The crate could not be put on your back: " + std::string(ex.what()));
                           }
                           spdlog::info("[Harbour] {} is given {} ({}) on the back, from {} (!harbour crate)",
                                        state->identity.name, recipe->crate_name, aoc::items::kRarityNames[r], here->display_name);
                           return in.reply(fmt::format("{} ({}) on your back, packed at {}: sell it at another "
                                                       "harbour's Harbor Commodity Vendor (!harbour quote)",
                                                       recipe->crate_name, aoc::items::kRarityNames[r], here->display_name));
                       }
                       std::string given, failed;
                       const auto cert = give_harbour_items(cs, client_key, recipe->certificate, 1,
                                                            aoc::items::kRarityQualityFloors[r],
                                                            aoc::items::CrateOrigin{"", here->node});
                       if (cert.empty()) given = recipe->certificate_name + " (" + aoc::items::kRarityNames[r] + ")";
                       else failed = recipe->certificate_name + ": " + cert;
                       if (sub == "materials")
                           for (const auto& cost : recipe->tag_costs) {
                               if (cost.items.empty()) continue;
                               const auto why = give_harbour_items(cs, client_key, cost.items.front(), cost.count,
                                                                   std::nullopt, std::nullopt);
                               const auto name = item_display_name(cost.items.front()) + " x" + std::to_string(cost.count);
                               if (why.empty()) given += (given.empty() ? "" : ", ") + name;
                               else failed += (failed.empty() ? "" : "; ") + name + ": " + why;
                           }
                       spdlog::info("[Harbour] {} is given {} for {} (!harbour {}){}", state->identity.name,
                                    given.empty() ? std::string("nothing") : given, here->display_name, sub,
                                    failed.empty() ? std::string{} : " -- not given: " + failed);
                       if (!given.empty()) in.reply("In your bags: " + given);
                       if (!failed.empty())
                           in.reply("Not given: " + failed + " (commodities go in a worn resource bag: wear one)");
                       return;
                   }
                   if (sub == "quote") {
                       std::optional<aoc::items::InventorySnapshot> inventory;
                       try {
                           inventory = inventory_repository().load(id);
                       } catch (const std::exception& ex) {
                           return in.reply(std::string("Your bags could not be read: ") + ex.what());
                       }
                       if (!inventory || !inventory->equipment.contains(aoc::items::EquipSlot::CargoHold))
                           return in.reply("You carry no crate");
                       const auto& crate = inventory->equipment.at(aoc::items::EquipSlot::CargoHold);
                       in.reply(item_display_name(crate.variant.item_id) + " pays, in " + trade.payout_item_name + ":");
                       for (const auto& h : catalog.harbours()) {
                           std::string why;
                           const auto quote = quote_harbour_crate(crate, h, why);
                           in.reply(h.display_name + ": " + (quote ? harbour_quote_text(*quote) : why));
                       }
                       return;
                   }
                   if (sub == "flux") {
                       std::optional<aoc::items::InventorySnapshot> inventory;
                       try {
                           inventory = inventory_repository().load(id);
                       } catch (const std::exception& ex) {
                           return in.reply(std::string("Your bags could not be read: ") + ex.what());
                       }
                       uint64_t held = 0;
                       if (inventory) {
                           for (const auto& [slot, item] : inventory->backpack)
                               if (item.variant.item_id == trade.payout_item) held += item.quantity;
                           for (const auto& [bag, entries] : inventory->resource_bags)
                               for (const auto& [slot, item] : entries)
                                   if (item.variant.item_id == trade.payout_item) held += item.quantity;
                       }
                       return in.reply(fmt::format("You hold {} {}", held, trade.payout_item_name));
                   }
                   // A harbour's NPCs and station.
                   const auto* here = harbour_for(in.join(0));
                   if (!here) return in.reply("No harbour \"" + in.join(0) + "\": !harbours lists them");
                   in.reply(fmt::format("{} ({}, node {:#x}, {}):", here->display_name, here->key, here->node,
                                        here->region));
                   for (const auto* npc : catalog.npcs_at(here->key)) {
                       const bool stands = harbour_npc_standing(npc->population_id);
                       in.reply(fmt::format("{}{}: {}{}", npc->name,
                                            npc->role == "storage_clerk" ? " " + npc->key.substr(npc->key.rfind(':') + 1)
                                                                         : std::string{},
                                            harbour_goto(npc->position_cm, npc->yaw_deg), stands ? "" : " (not standing)"));
                   }
                   if (const auto* station = catalog.station_at(here->key))
                       in.reply(trade.station_window + " station: " + harbour_goto(station->position_cm, station->yaw_deg));
               }});
}

