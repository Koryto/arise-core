// Out-of-line GameServer members split from vendors.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "world/baghorn_husbandry_gate.h"
#include "world/plot_sportfishing_vendor.h"
#include "world/vendor_item_costs.h"


/// AOC_CITIZEN_VENDOR (config/dev_settings.h): off leaves these settlement vendors standing with no F, their store
/// never opened, as before the store was imported.
bool GameServer::citizen_vendor_on() { return aoc::config::dev_settings::choice("AOC_CITIZEN_VENDOR") != "off"; }

/// Whether `icd`'s inputs open a store this server opens on F: one that names a VendorDef, and not the citizen store
/// while AOC_CITIZEN_VENDOR is off.
bool GameServer::opens_vendor_store(const aoc::world::VendorIcd& icd) {
    return std::any_of(icd.inputs.begin(), icd.inputs.end(), [](const aoc::world::VendorInput& input) {
        return input.vendor_def != 0 && (input.vendor_def != kCitizenVendorDef || citizen_vendor_on());
    });
}

const aoc::world::VendorCatalog& GameServer::vendor_catalog() { return catalogs_.vendor_catalog(config_.design_directory); }


/// The maps a vendor's IC opens with, config/trade.json's `vendor_ic_maps`.
aoc::world::VendorIcMaps GameServer::vendor_ic_maps() {
    return aoc::world::vendor_ic_maps_named(trade_settings().vendor_ic_maps).value_or(aoc::world::VendorIcMaps::Viewer);
}


/// config/trade.json's "treasury_income" (world/treasury_income.h): the copper a treasury is credited for a tax, or a fee's tax,
/// paid in Glint or Node_Currency, and a settlement's cut of a commodity crate sold at it (round 18 bugs 5 and 14, every value
/// INFERRED; docs/node-taxes.md "Treasury"). Read again whenever the file changes, as `trade_settings()` is; a file that cannot be
/// read keeps the rules read before, or the defaults.
const aoc::world::TreasuryIncome& GameServer::treasury_income() {
    const auto now = std::chrono::steady_clock::now();
    if (treasury_income_ && now < treasury_income_checked_ + std::chrono::seconds(2)) return *treasury_income_;
    treasury_income_checked_ = now;
    const auto path = aoc::util::resolve_runtime_directory("config") / "trade.json";
    std::error_code error;
    const auto written = std::filesystem::last_write_time(path, error);
    const auto stamp = error ? std::nullopt : std::optional<std::filesystem::file_time_type>(written);
    if (treasury_income_ && stamp == treasury_income_written_) return *treasury_income_;
    treasury_income_written_ = stamp;
    try {
        treasury_income_ = aoc::world::TreasuryIncome::load(path);
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] The treasury income in {} could not be read ({}); {}", path.string(), ex.what(),
                     treasury_income_ ? "the rules read before stay" : "the defaults apply");
        if (!treasury_income_) treasury_income_.emplace();
        return *treasury_income_;
    }
    const auto& income = *treasury_income_;
    std::string rates;
    for (const auto& [tier, copper] : income.copper_per_unit)
        rates += fmt::format("{}{:#x} at {} copper", rates.empty() ? "" : ", ", tier, copper);
    spdlog::info("[Trade] A treasury takes a tax paid in another tier: {}; a commodity crate sale credits its settlement {} of its {} "
                 "rate of the payout ({})",
                 rates.empty() ? std::string("none") : rates, income.crate_sale_share, income.crate_sale_tax_tag, path.string());
    return *treasury_income_;
}


/// "the Herbalism Vendor of Aven's End", for the log and a callout.
std::string GameServer::vendor_words(const aoc::world::VendorNpc& npc) {
    const auto* place = vendor_catalog().place(npc.place);
    return "the " + npc.name + " of " + (place ? place->display_name : npc.place);
}


/// Gives a vendor's population row its InteractableComponent: its ICD's
/// inputs, the maps config/trade.json names, its spawn record and asset;
/// and its place's node as the AssociatedNode its open names, whose tax
/// table the store asks for (530) and shows the tax from
/// (world::stamp_vendor_placement, which the tests stamp with too). False
/// for a row that is no vendor's.
bool GameServer::stamp_vendor(aoc::world::NpcPlacement& placement) {
    // A sale's input left to its predicate unless config/harbours.json says
    // "viewer" (docs/harbours.md 4.3).
    return aoc::world::stamp_vendor_placement(placement, vendor_catalog(), vendor_ic_maps(),
                                              harbour_settings().sale_input_visible == "viewer");
}


/// The vendor standing as population actor `actor`, or nothing.
const GameServer::VendorSite* GameServer::vendor_site_of(uint64_t actor) const {
    for (const auto& [interactable, site] : vendor_sites_)
        if (site.actor.ObjectId == actor) return &site;
    return nullptr;
}


/// A vendor's open is about to be built for this connection
/// (tick_monster_population): its InteractableComponent in the maps
/// config/trade.json names now.
void GameServer::vendor_opens_for(ClientState& cs, const std::string& client_key, uint64_t actor,
                      aoc::world::NpcPlacement& standing) {
    const auto* site = vendor_site_of(actor);
    if (!site) return;
    const auto& catalog = vendor_catalog();
    const auto* npc = catalog.vendor_for(site->population_id);
    const auto* icd = npc ? catalog.icd(npc->icd) : nullptr;
    if (!icd) return;
    const auto maps = vendor_ic_maps();
    standing.interactable = aoc::world::vendor_interactable(*icd, maps,
                                                            harbour_settings().sale_input_visible == "viewer");
    const auto state = character_states_.snapshot(client_key);
    std::string inputs;
    for (const auto& input : icd->inputs)
        inputs += fmt::format("{}{} {}", inputs.empty() ? "" : ", ", input.zone,
                              aoc::world::vendor_action_name(input.action));
    spdlog::info("[Vendor] {} opens for {} ({} {:#x}: {}; maps {}; InteractInfo {:#x} {:#x}{})", vendor_words(*npc),
                 state ? state->identity.name : client_key, icd->name, icd->id, inputs,
                 aoc::world::vendor_ic_maps_name(maps), npc->spawn, npc->asset,
                 npc->exact_location ? ", bExactLocationSpawn" : "");
}


/// At start-up, once the population stands: one line per vendor, and one
/// for each the catalog names that the population did not stand up.
void GameServer::log_vendors_standing() {
    const auto& catalog = vendor_catalog();
    size_t nodeless = 0;
    for (const auto& [interactable, site] : vendor_sites_) {
        const auto* npc = catalog.vendor_for(site.population_id);
        const auto* icd = npc ? catalog.icd(npc->icd) : nullptr;
        const auto* vd = npc ? catalog.vendor_def(npc->vendor_def) : nullptr;
        if (!npc || !icd || !vd) continue;
        const auto* input = icd->input(0);
        const auto node = catalog.associated_node(site.population_id);
        nodeless += node == 0;
        spdlog::info("[Vendor] {} stands as {} actor={:#x} interactable={:#x}: F {} (VendorDef {} {:#x}, {} "
                     "listings; AssociatedNode {:#x})", vendor_words(*npc), site.population_id, site.actor.ObjectId,
                     interactable,
                     input && input->action == aoc::world::VendorAction::Dialogue ? "opens its dialogue, which opens"
                                                                                   : "opens",
                     vd->name, vd->id, vd->listing_count(), node);
    }
    // A vendor with no node opens a store that asks for no tax table and shows no tax.
    if (nodeless)
        spdlog::warn("[Vendor] {} standing vendors have no node; their store shows no tax", nodeless);
    // None at all is one line: a population named on the command line, or
    // no vendors.json.
    if (vendor_sites_.empty() && !catalog.empty()) {
        spdlog::warn("[Vendor] None of the {} vendors is in the population (config/monsters/populations/"
                     "vendors.json and trading.json); none stands", catalog.vendors().size());
        return;
    }
    for (const auto& npc : catalog.vendors())
        if (std::none_of(vendor_sites_.begin(), vendor_sites_.end(),
                         [&](const auto& site) { return site.second.population_id == npc.population_id; }))
            spdlog::warn("[Vendor] {} is not in the population; {} does not stand", npc.population_id,
                         vendor_words(npc));
    if (!catalog.empty())
        spdlog::info("[Vendor] {} of {} vendors stand; a purchase is taxed its node's root NodeTax (NodeTaxes, "
                     "0.5 by default)", vendor_sites_.size(), catalog.vendors().size());
}


/// Says no at a vendor: the callout, and the log line with why. Nothing
/// else goes out -- no 266, no 236, no wallet.
void GameServer::refuse_at_vendor(ClientState& cs, const std::string& client_key, const std::string& who,
                      const std::string& callout, const std::string& why) {
    const bool shown = send_trade_callout(cs, client_key, callout);
    spdlog::info("[Vendor] {} is refused: {} -- \"{}\"{}", who, why, callout,
                 shown ? "" : " (the callout could not be sent)");
}


/// Pawn field 78 on a vendor's InteractableComponent (handle_interact):
/// ZoneID, none sent on every retail vendor F, is the input; the vendor's
/// ICD says what it does -- the store, or its dialogue. Only a vendor open
/// on this connection, and from within the ICD's radius and tolerance. True
/// when the 78 named a vendor, whatever came of it.
bool GameServer::handle_vendor_interact(ClientState& cs, const std::string& client_key,
                            const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    const auto found = vendor_sites_.find(request.interactable.ObjectId);
    if (found == vendor_sites_.end() || request.interactable.ServerId != found->second.interactable.ServerId ||
        request.interactable.Randomizer != found->second.interactable.Randomizer)
        return false;
    const auto& site = found->second;
    const auto& catalog = vendor_catalog();
    const auto* npc = catalog.vendor_for(site.population_id);
    const auto* icd = npc ? catalog.icd(npc->icd) : nullptr;
    if (!icd) return false;
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const uint16_t zone = request.zone_id.value_or(0);
    const auto* input = icd->input(zone);
    const auto action = input ? input->action : aoc::world::VendorAction::Unknown;
    const std::string words = vendor_words(*npc);
    spdlog::info("[Vendor] {} presses F on {}: ZoneID {}{}, {}", who, words, zone,
                 request.zone_id ? "" : " (none sent)", aoc::world::vendor_action_name(action));
    if (!npc_observed(cs, site.actor.ObjectId)) {
        spdlog::info("[Vendor] {} asks {} for {}, and it is not open here; ignored", who, words,
                     aoc::world::vendor_action_name(action));
        return true;
    }
    const auto distance = distance_to_trader(cs, site.actor.ObjectId);
    if (!distance || *distance > icd->reach_cm()) {
        spdlog::info("[Vendor] {} asks {} for {} from {}; refused", who, words, aoc::world::vendor_action_name(action),
                     distance ? fmt::format("{:.0f} cm, past its {:.0f} ({:.0f} radius + {:.0f} tolerance)",
                                            *distance, icd->reach_cm(), icd->interact_radius_cm,
                                            icd->interact_tolerance_cm)
                              : std::string("where one of them stands, which is not known"));
        return true;
    }
    count_destiny_interact(client_key, icd->id);
    switch (action) {
    case aoc::world::VendorAction::OpenVendor:
        close_dialogue(cs, client_key, "the player opens a store with F");
        open_vendor_store(cs, client_key, who, site, *npc, npc->vendor_def);
        break;
    case aoc::world::VendorAction::Dialogue:
        // A quest's first, as F on a starting-area character asks it (starter_npcs.inl): a talk objective whose
        // source this vendor's spawn is -- Ways of the Past's SpeakHerbVendor names the Herbalism Vendor of Aven's
        // End on a dynamic node its greeting has no choice to (#159) -- else its greeting.
        if (!open_story_dialogue(cs, client_key, who, site.actor, npc->spawn, words, npc->dialogue_root,
                                 icd->reach_cm()))
            open_npc_dialogue(cs, client_key, who, site.actor, words, npc->dialogue_root, "", icd->reach_cm());
        break;
    case aoc::world::VendorAction::SellCrate:
        // A harbour vendor's Sell Crate or the Sportfishing Vendor's Fishing
        // Crate Vendor (docs/harbours.md 5.1, harbours.inl).
        close_dialogue(cs, client_key, "the player opens a crate sale with F");
        open_vendor_crate_sale(cs, client_key, who, site, *npc, *input);
        break;
    case aoc::world::VendorAction::Unknown:
        spdlog::info("[Vendor] {} interacts with {} in zone {}, an input its ICD does not have; ignored", who, words,
                     zone);
        break;
    }
    return true;
}


/// The buyer's side of a place, filled on a copy of the catalog's: the roles (Node_IsPlayerMayor and the own-node test) from the
/// stored node roles and the standing with the place's node (GetNodeToPlayerReputationRank) from NodeReputations, both as they stand
/// now. The one fill for every site that opens a store on a node's place or checks a purchase at it (handle_plot_vendor_interact,
/// handle_plot_sportfishing_interact, open_node_vendor, vendor_of_open_store), so a store and its purchase judge the same buyer. `place.node` is the vendor's node.
void GameServer::apply_buyer_standing(aoc::world::VendorPlace& place, const std::string& character_id) {
    const auto roles = stored_.node_roles(character_id);
    aoc::world::apply_buyer(place, roles.mayor, roles.citizen,
                            node_reputations_.rank(character_id, static_cast<int64_t>(place.node)));
}


/// A plot vendor's place for one buyer: the node's place with the plot's enabled expansions (Node_IsPlotExpansionEnabled), the node's level
/// (Node_InLevelRangeInclusive) and the buyer's roles and rank (Node_IsPlayerMayor, the own-node test, GetNodeToPlayerReputationRank). Every plot vendor's store
/// (handle_plot_vendor_interact, handle_plot_sportfishing_interact) opens on this one fill; an empty `character_id` leaves the buyer's side unset.
aoc::world::VendorPlace GameServer::plot_vendor_place(const aoc::world::VendorPlace& base, const aoc::net::PlotActors::Npc& plot, const std::string& character_id) {
    auto here = base;
    here.expansions = node_plots_->enabled_expansions(plot.node, plot.plot);
    here.node_level = node_levels_.level_if_loaded(static_cast<int64_t>(plot.node));
    if (!character_id.empty()) apply_buyer_standing(here, character_id);
    return here;
}


/// Pawn field 78 on a plot vendor's InteractableComponent (handle_interact): the ServiceBuilding vendor an operational
/// plot stands (PlotActors), whose ICD's input names a VendorDef. F opens its store, from within the ICD's reach, on a
/// vendor open on this connection, at the biome of its plot's node and with the expansions the plot has purchased.
/// False for a plot NPC whose ICD is no vendor's (its dialogue is handle_starter_npc_interact's).
bool GameServer::handle_plot_vendor_interact(ClientState& cs, const std::string& client_key,
                                 const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    if (!plot_actors_ || !node_plots_) return false;
    const auto plot = plot_actors_->npc_for_ic(request.interactable);
    if (!plot) return false;
    const auto& catalog = vendor_catalog();
    const auto* entry = starter_npc_catalog().plot_npc(plot->spawn_record);
    const auto* icd = entry && entry->icd ? catalog.icd(entry->icd->id) : nullptr;
    const uint16_t zone = request.zone_id.value_or(0);
    const auto* input = icd ? icd->input(zone) : nullptr;
    if (!input || input->action != aoc::world::VendorAction::OpenVendor || !input->vendor_def) return false;
    // AOC_CITIZEN_VENDOR=off: the settlement vendors stand with no IC (plot_npc_placement); a 78 naming one anyway opens
    // nothing, as before its store was imported.
    if (input->vendor_def == kCitizenVendorDef && !citizen_vendor_on()) return false;
    const auto* vd = catalog.vendor_def(input->vendor_def);  // stocked: the catalog refuses an input it does not
    const auto* place = catalog.place_of_node(static_cast<uint64_t>(plot->node));
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const std::string words = fmt::format("the {} of {}", vd->display_name,
                                          place ? place->display_name : fmt::format("node {:#x}", plot->node));
    spdlog::info("[Vendor] {} presses F on {}: ZoneID {}{}, {}", who, words, zone,
                 request.zone_id ? "" : " (none sent)", aoc::world::vendor_action_name(input->action));
    if (!npc_observed(cs, plot->actor.ObjectId)) {
        spdlog::info("[Vendor] {} asks {} for its store, and it is not open here; ignored", who, words);
        return true;
    }
    const auto distance = distance_to_trader(cs, plot->actor.ObjectId);
    if (!distance || *distance > icd->reach_cm()) {
        spdlog::info("[Vendor] {} asks {} for its store from {}; refused", who, words,
                     distance ? fmt::format("{:.0f} cm, past its {:.0f} ({:.0f} radius + {:.0f} tolerance)",
                                            *distance, icd->reach_cm(), icd->interact_radius_cm,
                                            icd->interact_tolerance_cm)
                              : std::string("where one of them stands, which is not known"));
        return true;
    }
    count_destiny_interact(client_key, icd->id);
    if (!place) {
        spdlog::info("[Vendor] {} asks {} for its store, and node {:#x} is not in design/vendors.json; nothing sent",
                     who, words, plot->node);
        return true;
    }
    const auto here = plot_vendor_place(*place, *plot, state ? state->identity.id : std::string{});
    close_dialogue(cs, client_key, "the player opens a store with F");
    open_vendor_store(cs, client_key, who, plot->actor, here, words, std::string{}, input->vendor_def);
    return true;
}


/// Pawn field 78 on a plot's Sportfishing Vendor (handle_interact): input 0, Fishing Crate Vendor, opens the sport lane's sale of the fish crate on the back, input 1 its lure
/// store (the VendorDef of the vendor rows of its ICD, world/plot_sportfishing_vendor.h) at the plot's node as any plot vendor's store opens. It has no Talk. From within the ICD's
/// reach, on a vendor open on this connection. True when the 78 was one of its two inputs, whatever came of it; false for any other NPC.
bool GameServer::handle_plot_sportfishing_interact(ClientState& cs, const std::string& client_key,
                                       const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    if (!plot_actors_ || !node_plots_) return false;
    const auto plot = plot_actors_->npc_for_ic(request.interactable);
    if (!plot) return false;
    const auto* entry = starter_npc_catalog().plot_npc(plot->spawn_record);
    const auto* harbour_icd = entry && entry->icd ? harbour_catalog().icd(entry->icd->id) : nullptr;
    const auto sport = harbour_icd ? aoc::world::plot_sportfishing_vendor(vendor_catalog(), *harbour_icd) : std::nullopt;
    if (!sport) return false;
    const uint16_t zone = static_cast<uint16_t>(request.zone_id.value_or(0));
    if (zone != sport->sale_zone && !(sport->store_zone && zone == *sport->store_zone)) return false;
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const auto* place = vendor_catalog().place_of_node(static_cast<uint64_t>(plot->node));
    const std::string words = fmt::format("the {} of {}", entry->name, place ? place->display_name : fmt::format("node {:#x}", plot->node));
    const bool sells = zone == sport->sale_zone;
    spdlog::info("[Vendor] {} presses F on {}: ZoneID {}{}, {}", who, words, zone, request.zone_id ? "" : " (none sent)", sells ? "Fishing Crate Vendor" : "Open Vendor");
    if (!npc_observed(cs, plot->actor.ObjectId)) {
        spdlog::info("[Vendor] {} asks {}, and it is not open here; ignored", who, words);
        return true;
    }
    const auto distance = distance_to_trader(cs, plot->actor.ObjectId);
    if (!distance || *distance > harbour_icd->reach_cm()) {
        spdlog::info("[Vendor] {} asks {} from {}; refused", who, words,
                     distance ? fmt::format("{:.0f} cm, past its {:.0f}", *distance, harbour_icd->reach_cm()) : std::string("where one of them stands, which is not known"));
        return true;
    }
    count_destiny_interact(client_key, harbour_icd->id);
    close_dialogue(cs, client_key, sells ? "the player opens a crate sale with F" : "the player opens a store with F");
    if (sells) {
        if (!sport_fishing_open_crate_sale(cs, client_key, who, plot->actor))
            send_trade_callout(cs, client_key, "The Sportfishing Vendor cannot buy fish crates yet.");
        return true;
    }
    if (!place) {
        spdlog::info("[Vendor] {} asks {} for its store, and node {:#x} is not in design/vendors.json; nothing sent", who, words, plot->node);
        return true;
    }
    const auto here = plot_vendor_place(*place, *plot, state ? state->identity.id : std::string{});
    open_vendor_store(cs, client_key, who, plot->actor, here, words, std::string{}, sport->store_vendor_def);
    return true;
}


/// 205 `ClientOpenVendor`: `vendor_def`'s store at the vendor, with the
/// listings and inventories that are not sold at its place listed as the
/// design says (hidden, or with their failed predicates). The client then
/// asks for the node tax table (530), and fills the store when it comes.
bool GameServer::open_vendor_store(ClientState& cs, const std::string& client_key, const std::string& who,
                       const VendorSite& site, const aoc::world::VendorNpc& npc, uint64_t vendor_def) {
    const auto* place = vendor_catalog().place(npc.place);
    if (!place) {
        spdlog::info("[Vendor] {} would open VendorDef {:#x} at {}, which is not stocked here; nothing sent", who,
                     vendor_def, vendor_words(npc));
        return false;
    }
    return open_vendor_store(cs, client_key, who, site.actor, *place, vendor_words(npc), npc.population_id,
                             vendor_def);
}


/// The store as a connection opens it, whoever the vendor is: `vendor_id` is a catalog vendor's population row, empty
/// for a vendor that is no row of the catalog's -- the Citizenship Manager (open_node_vendor), a plot's vendor
/// (handle_plot_vendor_interact) --, whose `place` is its node (place_of_node) and, for a plot's, its expansions.
bool GameServer::open_vendor_store(ClientState& cs, const std::string& client_key, const std::string& who,
                       const aoc::protocol::emit::FIntrepidNetworkGUID& actor, const aoc::world::VendorPlace& place,
                       const std::string& words, const std::string& vendor_id, uint64_t vendor_def) {
    namespace emit = aoc::protocol::emit;
    if (const auto refusal = corrupted_service_refusal(client_key, "use vendors")) {
        send_player_callout(client_key, *refusal);
        spdlog::info("[Vendor] {} refused vendor {}: Corrupted", who, words);
        return false;
    }
    const auto* vd = vendor_catalog().vendor_def(vendor_def);
    if (!vd || vd->trade) {
        spdlog::info("[Vendor] {} would open VendorDef {:#x} at {}, which is not stocked here; nothing sent", who,
                     vendor_def, words);
        return false;
    }
    // AOC_CITIZEN_VENDOR=off: the citizen store opens nowhere -- not on F at a plot vendor, not from a Citizenship Manager's 727
    // or dialogue, not at an item giver -- as before it was imported. Here, the one function every store open passes.
    if (vendor_def == kCitizenVendorDef && !citizen_vendor_on()) {
        spdlog::info("[Vendor] {} would open VendorDef {} {:#x} at {}, and AOC_CITIZEN_VENDOR is off; nothing sent", who,
                     vd->name, vendor_def, words);
        return false;
    }
    std::vector<emit::VendorCodec::UnavailableList> lists;
    size_t hidden_listings = 0, hidden_inventories = 0;
    const bool baghorn_husbandry_gate = trade_settings().baghorn_requires_master_husbandry;
    for (const auto& list : aoc::world::BaghornHusbandryGate::vendor_unavailable(*vd, place, baghorn_husbandry_gate)) {
        emit::VendorCodec::UnavailableList out;
        for (const auto& listing : list.listings) {
            out.listings.push_back({listing.index, listing.predicate_failures, listing.hidden});
            hidden_listings += listing.hidden;
        }
        out.inventory = {list.inventory.index, list.inventory.predicate_failures, list.inventory.hidden};
        hidden_inventories += list.inventory.hidden;
        lists.push_back(std::move(out));
    }
    const auto parameters = emit::VendorCodec::open_vendor_lists_parameters(vd->id, actor, lists);
    if (!send_controller_rpc(cs, cs.addr, client_key, emit::VendorCodec::kClientOpenVendor, parameters)) {
        spdlog::warn("[Vendor] The store of {} could not be sent to {}", words, who);
        return false;
    }
    if (node_taxes_ && aoc::config::dev_settings::flag("AOC_VENDOR_TAX_PUSH"))
        node_taxes_->send_table(cs, cs.addr, client_key, static_cast<int64_t>(place.node));
    cs.vendor_store = ClientState::VendorStore{vendor_id, actor.ObjectId, vd->id, place.node, words, place.expansions};
    std::string inventories;
    for (const auto& inventory : vd->inventories)
        inventories += (inventories.empty() ? "" : ", ") + inventory.name;
    spdlog::info("[Vendor] {} opens the store of {} (ClientOpenVendor, VendorDef {} {:#x}: {} listings in {}; at {} "
                 "({}) {} listing(s) and {} inventory(ies) hidden; {} bits, vendor actor={:#x})", who, words, vd->name,
                 vd->id, vd->listing_count(), inventories, place.display_name, place.biome, hidden_listings,
                 hidden_inventories, parameters.bit_pos(), actor.ObjectId);
    return true;
}


/// The Citizenship Manager's store (docs/trading.md "TaxVouchers"): `vendor_def` at the node NPC standing as actor
/// `actor_id`, selling for `node` -- what a purchase is stamped with and taxed by. Opened by the dialogue's
/// OpenWindow Vendor (43c1#12) and by the 261 dialog's 727.
bool GameServer::open_node_vendor(ClientState& cs, const std::string& client_key, const std::string& who, uint64_t actor_id,
                      uint64_t node, uint64_t vendor_def) {
    aoc::protocol::emit::FIntrepidNetworkGUID actor{actor_id};
    for (const auto& [interactable, site] : starter_npc_sites_)
        if (site.actor.ObjectId == actor_id) actor = site.actor;  // its full GUID, as its other RPCs name it
    // The Citizenship and Guild Managers stand only on a plot (design/starter-npcs.json "stands": "plot"), which
    // starter_npc_sites_ never holds: PlotActors has their whole GUID. Retail's 205 names the Manager whole
    // (buy_1_tax_cert f411: 13486, ServerId 36, its Randomizer; test_vendor_codec), and a package-map lookup matches
    // the whole triple (docs/abilities.md). Named by its ObjectId alone it was likely not found, and the window reads
    // the node whose tax table it asks for (AssociatedNode, h21: the plot's) from that vendor actor.
    if (!actor.ServerId && plot_actors_)
        if (const auto whole = plot_actors_->npc_actor(actor_id)) actor = *whole;
    if (!actor.ServerId)
        spdlog::warn("[Vendor] The node vendor actor={:#x} of node {:#x} is not a standing NPC here; its store names "
                     "it by its ObjectId alone", actor_id, node);
    aoc::world::VendorPlace place;
    if (const auto* known = vendor_catalog().place_of_node(node)) place = *known;
    place.node = node;
    if (place.display_name.empty()) place.display_name = fmt::format("node {:#x}", node);
    // GetNodeToPlayerReputationRank: the commodity certificates' upper rarities, listed but not buyable below their rank. The
    // buyer's mayoralty and citizenship as well, as the purchase asks them again (vendor_of_open_store).
    if (const auto state = character_states_.snapshot(client_key)) apply_buyer_standing(place, state->identity.id);
    const auto* named = vendor_catalog().vendor_def(vendor_def);
    return open_vendor_store(cs, client_key, who, actor, place,
                             fmt::format("{} of node {:#x}", named ? named->name : "?", node), std::string{},
                             vendor_def);
}


/// The vendor whose store this connection has open for `vendor_def`, and
/// how far the player stands from it; a refusal said when there is none or
/// the player has walked away. Nothing then.
std::optional<GameServer::StoreVendor> GameServer::vendor_of_open_store(ClientState& cs, const std::string& client_key,
                                                const std::string& who, const aoc::world::VendorDef& vd,
                                                std::string_view what) {
    const auto& catalog = vendor_catalog();
    std::optional<StoreVendor> vendor;
    if (cs.vendor_store && cs.vendor_store->vendor_def == vd.id) {
        if (cs.vendor_store->vendor.empty()) {  // no row of the catalog's: the Citizenship Manager's, a plot vendor's
            vendor = StoreVendor{vd.display_name.empty() ? vd.name : vd.display_name, cs.vendor_store->words, {}};
            if (const auto* known = catalog.place_of_node(cs.vendor_store->node)) vendor->place = *known;
            vendor->place.node = cs.vendor_store->node;
            if (vendor->place.display_name.empty())
                vendor->place.display_name = fmt::format("node {:#x}", cs.vendor_store->node);
            vendor->place.expansions = cs.vendor_store->expansions;
            vendor->place.node_level = node_levels_.level_if_loaded(static_cast<int64_t>(cs.vendor_store->node));
            // Node_IsPlayerMayor, the own-node test (a citizen of the vendor's node) and GetNodeToPlayerReputationRank: asked again at
            // each purchase, of the roles and the standing as they stand now, so a buyer who is no citizen cannot buy a citizen's
            // listing by sending the purchase.
            if (const auto state = character_states_.snapshot(client_key))
                apply_buyer_standing(vendor->place, state->identity.id);
        } else if (const auto* npc = catalog.vendor_for(cs.vendor_store->vendor)) {
            if (const auto* place = catalog.place(npc->place)) vendor = StoreVendor{npc->name, vendor_words(*npc), *place};
        }
    }
    if (!vendor) {
        refuse_at_vendor(cs, client_key, who, "The store is closed.",
                         fmt::format("{} {} {} {:#x}, and no store of it is open to this connection", who, what,
                                     vd.name, vd.id));
        return std::nullopt;
    }
    // A members-only crate vendor's store (the Guild Commodity Vendor's, whichever way it was opened) is for guild members at every purchase and sale: membership is the
    // guilds' registry, asked now, so a member who left with the store open is refused too (an honest client does that: no report).
    {
        const auto state = character_states_.snapshot(client_key);
        if (const auto text = commodity_crates().store_refusal(vd.id, state && in_guild(state->identity.id))) {
            refuse_at_vendor(cs, client_key, who, *text, fmt::format("{} is in no guild; {}'s store is for guild members", who, vendor->words));
            return std::nullopt;
        }
    }
    const auto distance = distance_to_trader(cs, cs.vendor_store->actor);
    if (!distance || *distance > kVendorStoreReachCm) {
        refuse_at_vendor(cs, client_key, who, "You are too far from the vendor.",
                         distance ? fmt::format("{:.0f} cm from {}, past the store's {:.0f}", *distance, vendor->words,
                                                kVendorStoreReachCm)
                                  : "where the player or " + vendor->words + " stands is not known");
        return std::nullopt;
    }
    return vendor;
}


/// 684 `ServerHandleVendorPurchase` naming a vendor's VendorDef
/// (handle_vendor_purchase): the cart bought from the store this connection
/// opened. Each line must be a listing of that VendorDef sold at the
/// vendor's place, with the listing's own variation (array A) and offer
/// (array B). False when the VendorDef is no vendor's here, which leaves
/// the 684 to the trader's path.
bool GameServer::buy_from_vendor(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     const aoc::world::CharacterSnapshot& state,
                     const aoc::protocol::emit::VendorCodec::PurchaseCart& cart) {
    namespace emit = aoc::protocol::emit;
    const auto& catalog = vendor_catalog();
    const auto* vd = catalog.vendor_def(cart.vendor_def);
    if (!vd || vd->trade) return false;
    const std::string& who = state.identity.name;
    const std::string& id = state.identity.id;
    const auto vendor = vendor_of_open_store(cs, client_key, who, *vd, "buys from");
    if (!vendor) return true;
    const auto* place = &vendor->place;
    const std::string& words = vendor->words;
    if (refused_while_dead(cs, client_key, "buy")) return true;
    if (const auto refusal = corrupted_service_refusal(client_key, "buy from vendors")) {
        refuse_at_vendor(cs, client_key, who, *refusal, "the character is Corrupted");
        return true;
    }
    // Every line, and what it costs: ceil(B * M) + ceil(that * T) a unit, in the listing's own currency tier -- Money,
    // Glint at the Citizenship Manager, or the harbour certificates' Node_Currency_Tier (docs/harbours.md 6.1) -- and
    // one tier a cart.
    const double tax = vendor_node_tax_percent(place->node, id, vd->tax_tag);
    std::optional<uint64_t> cart_tier;
    std::vector<aoc::items::EquipmentService::CraftOutput> outputs;
    std::string bought;
    aoc::world::VendorPricing::Cart charged;  // what the purse pays, and the node tax in it
    std::vector<aoc::world::VendorItemNeed> item_needs;  // the items the cart takes besides its coin (item_costs)
    for (const auto& line : cart.items) {
        const auto name = item_display_name(line.item);
        const auto found = aoc::world::VendorCatalog::find_listing(*vd, line.item, line.rarities, line.other);
        if (!found.listing) {
            std::string named;
            for (const auto record : line.rarities) named += fmt::format(" variation {:#x}", record);
            for (const auto record : line.other) named += fmt::format(" offer {:#x}", record);
            refuse_at_vendor(cs, client_key, who, "The " + vendor->name + " does not sell that.",
                             fmt::format("{} {:#x}{} is no listing of {} at {}", name, line.item, named, vd->name,
                                         words));
            return true;
        }
        const auto purchase_gate = aoc::world::BaghornHusbandryGate::can_purchase(
            *vd, *found.inventory, *found.listing, *place, trade_settings().baghorn_requires_master_husbandry);
        if (!purchase_gate.allowed) {
            if (!purchase_gate.callout.empty()) {
                refuse_at_vendor(cs, client_key, who, purchase_gate.callout,
                                 fmt::format("{} (inventory {} {}, listing {}) refused at {}: {}", name,
                                             found.inventory->index, found.inventory->name, found.listing->index,
                                             place->display_name, purchase_gate.reason));
                return true;
            }
            // The Barracks' siege contracts are refused to the target node's own citizens, in retail's words
            // ("Must not be a citizen of <node>", VendorInventoryDef Barracks_Inventory's failure text).
            const auto* failed = found.listing->failing_at(*place);
            if (failed && failed->not_citizen_of) {
                const auto node_label = city_node_catalog().label(static_cast<int64_t>(failed->not_citizen_of));
                refuse_at_vendor(cs, client_key, who, "Must not be a citizen of " + node_label,
                                 fmt::format("{} is refused to a citizen of {} ({:#x})", name, node_label,
                                             failed->not_citizen_of));
                return true;
            }
            refuse_at_vendor(cs, client_key, who, name + " is not sold here.",
                             fmt::format("{} (inventory {} {}, listing {}) is unavailable at {} ({})", name,
                                         found.inventory->index, found.inventory->name, found.listing->index,
                                         place->display_name, place->biome));
            return true;
        }
        if (!line.quantity || line.quantity > kMaxVendorQuantity) {
            spdlog::info("[Vendor] {} buys {} of {} at {}, a quantity this server does not take; ignored", who,
                         line.quantity, name, words);
            return true;
        }
        const uint64_t line_tier = found.listing->currency_tier ? found.listing->currency_tier : catalog.money_tier();
        if (cart_tier && *cart_tier != line_tier) {
            refuse_at_vendor(cs, client_key, who, "Buy these one currency at a time.",
                             fmt::format("the cart mixes currency tiers {:#x} and {:#x}", *cart_tier, line_tier));
            return true;
        }
        cart_tier = line_tier;
        // A def with its own buy modifier (the Barracks' BarracksBuyModifiers > BuyReagentMod) prices its listings
        // by it in place of the universal one; a def whose TaxTag is None adds no node tax.
        const double modifier = vd->buy_modifier ? *vd->buy_modifier : catalog.buy_modifier(line_tier);
        const auto unit = aoc::world::VendorPricing::buy_unit(found.listing->base, modifier, vd->taxed ? tax : 0.0);
        charged.add(unit, line.quantity);
        aoc::world::add_vendor_item_costs(item_needs, *found.listing, line.quantity);
        aoc::items::EquipmentService::CraftOutput output;
        output.item_id = line.item;
        output.quantity = line.quantity;
        output.quality = found.listing->grant_quality;
        output.origin = aoc::items::CrateOrigin{"", place->node};
        // Onto an equal stack held first -- the same item and rarity tier bought
        // at this same node (EquipmentService::tops_up) -- as retail's server
        // adds a catch, a condensed Glint or a reward. Inferred for a
        // purchase: no capture shows one made with such a stack held
        // (docs/inventory-domain.md "Grants top up an equal stack").
        output.top_up = true;
        outputs.push_back(output);
        bought += fmt::format("{}{} x{} (quality {}; {} {} each: B {} x {} = {} + tax {} at {})",
                              bought.empty() ? "" : ", ", name, line.quantity, found.listing->grant_quality,
                              unit.total(), catalog.currency_name(line_tier), found.listing->base, modifier,
                              unit.price, unit.tax, tax);
    }
    if (outputs.empty()) {
        spdlog::info("[Vendor] {} sends an empty cart to {}; ignored", who, words);
        return true;
    }
    const uint64_t total = charged.total;
    // A tier with no wallet currency is Glint's, paid from the bags (the Citizenship Manager's TaxVouchers). A listing
    // priced 0 in a tier of its own (the Mayor Vendor's mounts, Node_Currency_Tier) takes nothing from the bags: it goes
    // through the wallet path below, whose economy.adjust then moves the wallet by 0 in the same transaction as the
    // goods.
    const uint64_t tier = cart_tier.value_or(catalog.money_tier());
    if (tier != catalog.money_tier() && !catalog.currency_of(tier) && total) {
        if (!item_needs.empty()) {  // no retail offer pairs Glint with an item; nothing is taken
            refuse_at_vendor(cs, client_key, who, "This cannot be bought here yet.",
                             fmt::format("{} asks Glint and an item together", bought));
            return true;
        }
        return buy_with_glint(cs, addr, client_key, state, *vendor, tier, total, charged.tax, bought, outputs);
    }
    if (!stored_.wallet_restored(id)) {
        refuse_at_vendor(cs, client_key, who, "Your purse could not be read; nothing was bought.",
                         "the stored wallet was not read this session");
        return true;
    }
    // The currency the cart's tier is charged in: copper for Money, node
    // currency for the harbour certificates (Node_Currency_Def). A free
    // listing in a tier with no wallet currency (the Mayor Vendor's mounts,
    // above) moves the copper by 0, as develop's Money path does.
    const bool in_copper = tier == catalog.money_tier() || !catalog.currency_of(tier);
    const uint64_t copper = in_copper ? copper_currency() : catalog.currency_of(tier);
    if (!copper) {
        refuse_at_vendor(cs, client_key, who, "This cannot be bought here yet.",
                         fmt::format("no currency is known for tier {:#x}", tier));
        return true;
    }
    const auto amount_text = [&](uint64_t amount) {
        return in_copper ? money_text(amount) : fmt::format("{} {}", amount, catalog.currency_name(tier));
    };
    const auto held = state.currencies.contains(copper) ? state.currencies.at(copper) : 0;
    if (held < total) {  // refused without asking the database; its AR001 below is the authority
        refuse_at_vendor(cs, client_key, who,
                         in_copper ? "Not enough copper: it costs " + money_text(total) + "."
                                   : fmt::format("Not enough {}: it costs {}.", catalog.currency_name(tier), total),
                         fmt::format("{} for {}, and the purse holds {}", amount_text(total), bought, amount_text(held)));
        return true;
    }
    // The items the cart takes besides its coin (the Barracks' Notarized Siege Contract): planned off the stacks held
    // now, and taken in the stored step of the debit and the goods below, so a short bag takes neither.
    std::vector<aoc::items::InventorySession::Take> item_takes;
    if (!item_needs.empty()) {
        std::optional<aoc::items::InventorySnapshot> inventory;
        try {
            inventory = inventory_repository().load(id);
        } catch (const std::exception& ex) {
            spdlog::warn("[Vendor] The bags of {} could not be read: {}", who, ex.what());
        }
        if (!inventory) {
            refuse_at_vendor(cs, client_key, who, "Your bags could not be read; nothing was bought.", "the bags were not read");
            return true;
        }
        uint64_t short_item = 0;
        auto takes = aoc::world::plan_vendor_item_takes(*inventory, item_needs, &short_item);
        if (!takes) {
            const auto it = std::find_if(item_needs.begin(), item_needs.end(),
                                         [&](const aoc::world::VendorItemNeed& n) { return n.item == short_item; });
            const auto short_name = item_display_name(short_item);
            refuse_at_vendor(cs, client_key, who, fmt::format("It also costs {} x{}.", short_name, it->quantity),
                             fmt::format("{} needs {} x{} and the bags hold {}; nothing was taken", bought, short_name,
                                         it->quantity, aoc::world::vendor_item_held(*inventory, short_item)));
            return true;
        }
        item_takes = std::move(*takes);
    }
    // The goods and the coin in ONE transaction (docs/persistence.md "Database functions"): the inventory save
    // carries economy.adjust as its companion, so the items are stored together with the debit or neither is. The
    // database refuses a debit past the stored balance (AR001), which the checks above cannot see if the purse in
    // memory ever drifted from it. The character's purse takes the stored balance only after the commit.
    // The node tax in the cart goes to the vendor node's treasury in that same transaction, as a station's fee
    // and a marketplace sale's tax do (docs/node-taxes.md "Treasury"; retail's ECoffersChangedReason has
    // RevenueVendorPurchase), capped by what the treasury can still take (NodePlots::creditable); the treasury in
    // memory takes the stored total only after the commit. A Money cart's tax as it is; a Node_Currency cart's (a
    // settlement's commodity certificates, round 18 bugs 5 and 14) at config/trade.json's copper rate for its tier
    // (treasury_income). AOC_VENDOR_TAX_TREASURY=0: the tax goes nowhere, as before.
    const auto node = static_cast<int64_t>(place->node);
    const auto to_treasury = aoc::live_rates::scale_settlement_treasury_credit(
        charged.to_treasury(tier, treasury_income(), aoc::config::dev_settings::flag("AOC_VENDOR_TAX_TREASURY")));
    const int64_t credited = node_plots_ && to_treasury > 0 ? node_plots_->creditable(node, to_treasury) : 0;
    int64_t treasury = 0;
    aoc::items::EquipmentService::CraftResult made;
    uint64_t left = 0;
    try {
        left = stored_.store_with_money(
                          postgres_inventory(), id, {{copper, -static_cast<int64_t>(total), {aoc::storage::pg::MoneyReason::VendorBuy}}},
                          [&] {
                              postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Vendor}, [&] {
                                  made = equipment_service().craft_items(id, state.identity.class_name,
                                                                         kBackpackStorage.capacity, item_takes, outputs,
                                                                         &GameServer::random_item_instance_id,
                                                                         fdatetime_now_ticks());
                              });
                          },
                          [&](aoc::storage::pg::Session& session) {
                              if (credited > 0)
                                  treasury = aoc::storage::pg::NodePlotStore::credit_copper(
                                      session, node, credited, {aoc::storage::pg::MoneyReason::VendorTax, aoc::storage::pg::PartyKind::Character, id});
                          })
                   .front();
    } catch (const aoc::storage::pg::DatabaseError& ex) {
        if (ex.is(aoc::storage::pg::kInsufficientFunds)) {
            refuse_at_vendor(cs, client_key, who,
                             in_copper ? "Not enough copper: it costs " + money_text(total) + "."
                                       : fmt::format("Not enough {}: it costs {}.", catalog.currency_name(tier), total),
                             fmt::format("{} for {}, and the stored purse holds less (AR001); nothing was stored",
                                         amount_text(total), bought));
        } else {
            refuse_at_vendor(cs, client_key, who, "The vendor could not hand it over.",
                             fmt::format("{} could not be stored ({}); nothing was stored", bought, ex.what()));
        }
        return true;
    } catch (const std::exception& ex) {
        const std::string what = ex.what();
        const std::string callout = what == "Backpack full" ? "Your backpack is full."
            : what.find("resource bag") != std::string::npos ? "Your resource bags have no room for it."
            : "The vendor could not hand it over.";
        refuse_at_vendor(cs, client_key, who, callout,
                         fmt::format("{} does not fit ({}); no {} was taken", bought, what,
                                     in_copper ? std::string("copper") : catalog.currency_name(tier)));
        return true;
    }
    if (credited > 0) node_plots_->adopt_copper(node, treasury);
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);
    refresh_item_casts(cs, addr, client_key);
    // Retail's order (Bonfire herbalist pkt596): the cost in the cart's tier
    // (Money, or the harbour certificates' Node_Currency_Tier), a 236 Add per
    // stack made or topped up, the wallet.
    const bool called = !total ||  // nothing was paid: no callout
                        send_controller_rpc(cs, addr, client_key, emit::VendorCodec::kClientShowCurrencyCallout,
                                            emit::VendorCodec::currency_callout_parameters(
                                                tier, -static_cast<int64_t>(total)))
                            .has_value();
    if (!send_trade_storage_events(cs, addr, client_key, state, made.before, made.inventory))
        cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
    if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Vendor, state.identity.id, place->display_name, words, aoc::drop_log::items_of(made.made));
    if (const auto now = character_states_.snapshot(client_key)) replicate_wallet(cs, addr, client_key, *now);
    size_t in_bags = 0;
    for (const auto& item : made.made)
        for (const auto& [bag, entries] : made.inventory.resource_bags)
            for (const auto& [slot, held_item] : entries)
                if (held_item.id == item.id) ++in_bags;
    const size_t joined = aoc::items::joined_stacks(made);
    spdlog::info("[Vendor] {} buys {} at {} for {}, {} left; {} new stack(s) and {} onto a stack held, {} into the "
                 "backpack and {} into resource bags, stamped with {} {:#x}{}{}", who, bought, words, amount_text(total),
                 amount_text(left), made.made.size() - joined, joined, made.made.size() - in_bags, in_bags,
                 place->display_name, place->node,
                 credited > 0 ? fmt::format(" ({} to the treasury of {})", credited, place->display_name) : std::string{},
                 called ? "" : " (the 266 callout could not be sent)");
    // What was bought may be a Collect objective's (1110's Drawtwine Wax and
    // strap set), and a material a story quest's MaterialItemAcquisition
    // (story_quests.inl).
    std::vector<uint64_t> bought_items;
    for (const auto& item : made.made) bought_items.push_back(item.variant.item_id);
    story_items_changed(cs, client_key, "a purchase", bought_items);
    for (const auto& item : made.made)
        destinies_.on_items(client_key, "Purchase", item.variant.item_id, item.quantity, item.creation ? item.creation->quality : 0);
    return true;
}


/// A purchase priced in Glint, the rest of buy_from_vendor's (docs/trading.md "TaxVouchers"): the Citizenship
/// Manager's TaxVouchers. `total` is in Dull Glint, the tier's lowest item. The Glint items are taken from the bags
/// as a crate's Glint fee is, by plan_glint_payment (world/glint_fee.h; the rule it reads is GlintPayment's,
/// the same header), and the takes, the change they leave and the goods are one stored step, so a
/// purchase that does not fit takes nothing -- no wallet is touched. Retail's order, captured with no change
/// (buy_1_tax_cert f598 -> f6xx, buy_taxvouchers_20 f789): the 236 Removes of the Glint, the 266 on the Glint tier,
/// the 236 Add of the goods. With change the order sent is a node crate's pack's (Inventory__aoc_inventory_CRAFT_item_Commodity_CRATE.txt:24-39,
/// INFERRED: no Glint purchase is captured with change): the 236 Removes of the Glint and the 236 Adds of the change, the 266,
/// then the 236 Add of the goods; net::goods_made_of splits the stacks made into the goods and the change.
bool GameServer::buy_with_glint(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                    const aoc::world::CharacterSnapshot& state, const StoreVendor& vendor, uint64_t tier,
                    uint64_t total, uint64_t tax, const std::string& bought,
                    std::vector<aoc::items::EquipmentService::CraftOutput> outputs) {
    namespace emit = aoc::protocol::emit;
    using EventType = emit::ItemStorageEventCodec::EventType;
    const std::string& who = state.identity.name;
    const std::string& id = state.identity.id;
    const auto& glint = story_catalog().glint_tiers();
    if (glint.empty()) {
        refuse_at_vendor(cs, client_key, who, "The vendor takes no Glint here.", "no Glint tiers are loaded");
        return true;
    }
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(id);
    } catch (const std::exception& ex) {
        spdlog::warn("[Vendor] The bags of {} could not be read: {}", who, ex.what());
    }
    if (!inventory) {
        refuse_at_vendor(cs, client_key, who, "Your bags could not be read; nothing was bought.", "the bags were not read");
        return true;
    }
    // What pays and what comes back: the rule over the stacks held, as a crate's Glint fee has it
    // (plan_glint_payment, world/glint_fee.h): the takes in retail's order of Removes, the covering item last,
    // and the overshoot as change in the tiers below it. Nothing when the bags do not hold the price.
    const auto payment = aoc::world::plan_glint_payment(*inventory, glint, total);
    if (!payment) {
        refuse_at_vendor(cs, client_key, who, fmt::format("Not enough Glint: it costs {} Dull Glint.", total),
                         fmt::format("{} for {}, and the bags hold {} Dull Glint", total, bought,
                                     aoc::world::glint_held(*inventory, glint)));
        return true;
    }
    // The store takes each of these from its stack (a stack may be named twice: Kal Torhum's T2 x10 gives 8, then
    // the covering item is one more off the same stack). The Removes below are the difference between the bags
    // before and after (send_trade_storage_events), so the order and split of the takes never reach the wire.
    std::vector<aoc::items::InventorySession::Take> takes;
    for (const auto& take : payment->takes) takes.push_back({take.instance_id, take.quantity});
    // What the log says was paid: the items of each tier, the lowest tier first.
    std::string paid, given_back;
    for (const auto& each : glint) {
        uint64_t quantity = 0;
        for (const auto& take : payment->takes)
            if (take.item == each.item_id) quantity += take.quantity;
        if (quantity) paid += fmt::format("{}{} x{}", paid.empty() ? "" : ", ", each.name, quantity);
    }
    // The change is made beside the goods, new stacks each (no change: no output).
    const auto change_outputs = aoc::net::craft_outputs_of(payment->change);
    outputs.insert(outputs.end(), change_outputs.begin(), change_outputs.end());
    for (const auto& item : payment->change)
        given_back += fmt::format("{}{} x{}", given_back.empty() ? "" : ", ", item_display_name(item.item_id), item.quantity);
    // The node tax in the price (`tax`, in Dull Glint) goes to the vendor node's treasury at config/trade.json's copper rate for the
    // Glint tier (treasury_income; round 18 bugs 5 and 14, INFERRED), in the transaction of the takes and the goods: the companion
    // of the one inventory save, as a Money cart's credit rides economy.adjust's (buy_from_vendor). Capped by what the treasury can
    // take; memory takes the stored total only after the commit. AOC_VENDOR_TAX_TREASURY=0: nothing, as before.
    const auto node = static_cast<int64_t>(vendor.place.node);
    const int64_t to_treasury = aoc::live_rates::scale_settlement_treasury_credit(
        aoc::config::dev_settings::flag("AOC_VENDOR_TAX_TREASURY") ? treasury_income().copper_of(tier, tax) : int64_t{0});
    const int64_t credited = node_plots_ && to_treasury > 0 ? node_plots_->creditable(node, to_treasury) : 0;
    int64_t treasury = 0;
    aoc::items::EquipmentService::CraftResult made;
    try {
        const auto store = [&] {
            postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Vendor}, [&] {
                made = equipment_service().craft_items(id, state.identity.class_name, kBackpackStorage.capacity, takes, outputs,
                                                       &GameServer::random_item_instance_id, fdatetime_now_ticks());
            });
        };
        if (credited > 0)
            postgres_inventory().with_companion(
                [&](aoc::storage::pg::Session& session) {
                    treasury = aoc::storage::pg::NodePlotStore::credit_copper(
                        session, node, credited, {aoc::storage::pg::MoneyReason::VendorTax, aoc::storage::pg::PartyKind::Character, id});
                },
                store);
        else
            store();
    } catch (const std::exception& ex) {
        const std::string what = ex.what();
        const std::string callout = what == "Backpack full" ? "Your backpack is full."
            : what.find("resource bag") != std::string::npos ? "Your resource bags have no room for it."
            : "The vendor could not hand it over.";
        refuse_at_vendor(cs, client_key, who, callout, fmt::format("{} does not fit ({}); no Glint was taken", bought, what));
        return true;
    }
    if (credited > 0) node_plots_->adopt_copper(node, treasury);
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);
    refresh_item_casts(cs, addr, client_key);
    // The order of a Glint fee is a node crate's pack (design generator:24-39): the Glint's Removes, the change's Adds, the 266,
    // then the item bought. INFERRED for a vendor: no Glint purchase is captured with change, the pack's order is the model (docs/trading.md "TaxVouchers"). The bags between the change and the goods
    // are `with_change`, the stored step's with the goods taken back off (CraftResult::without_made): the first sends tell before -> with_change, the goods' Adds with_change -> after the 266. Which
    // of `made.made` are the goods is net::goods_made_of's (the change was made last).
    const auto goods_made = aoc::net::goods_made_of(made.made, change_outputs);
    const auto with_change = aoc::items::EquipmentService::CraftResult{goods_made, made.before, made.inventory}.without_made();
    bool sent = send_trade_storage_events(cs, addr, client_key, state, made.before, with_change, EventType::Remove);
    if (sent) sent = send_trade_storage_events(cs, addr, client_key, state, made.before, with_change, EventType::Add);  // the change's, only while every send before it went (as the crate packs')
    const bool called = send_controller_rpc(cs, addr, client_key, emit::VendorCodec::kClientShowCurrencyCallout,
                                            emit::VendorCodec::currency_callout_parameters(
                                                tier, -static_cast<int64_t>(total)))
                            .has_value();
    if (sent) sent = send_trade_storage_events(cs, addr, client_key, state, with_change, made.inventory, EventType::Add);  // the goods', likewise
    if (!sent) cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
    if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Vendor, state.identity.id, vendor.words, vendor.words, aoc::drop_log::items_of(goods_made));
    spdlog::info("[Vendor] {} buys {} at {} for {} Dull Glint ({}){}{}{}", who, bought, vendor.words, total, paid,
                 given_back.empty() ? "" : "; change " + given_back,
                 credited > 0 ? fmt::format(" ({} copper of its {} Dull Glint of tax to the treasury of {})", credited, tax,
                                            vendor.place.display_name)
                              : std::string{},
                 called ? "" : " (the 266 callout could not be sent)");
    std::vector<uint64_t> bought_items;
    for (const auto& item : made.made) bought_items.push_back(item.variant.item_id);
    story_items_changed(cs, client_key, "a purchase", bought_items);
    for (const auto& item : made.made)
        destinies_.on_items(client_key, "Purchase", item.variant.item_id, item.quantity, item.creation ? item.creation->quality : 0);
    return true;
}


/// 685 `ServerHandleVendorTransaction`, Sell, naming a vendor's VendorDef
/// (handle_vendor_transaction): every item the cart names, by its instance
/// FGuid, held in the backpack or a resource bag, the whole stack of each.
/// A VendorDef with sell filters buys their whitelist alone; any other buys
/// every item with a sell value. False when the VendorDef is no vendor's
/// here, which leaves the 685 to the crate sale.
bool GameServer::sell_to_vendor(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                    const aoc::world::CharacterSnapshot& state,
                    const aoc::protocol::emit::VendorCodec::VendorTransaction& cart) {
    namespace emit = aoc::protocol::emit;
    const auto& catalog = vendor_catalog();
    const auto* vd = catalog.vendor_def(cart.vendor_def);
    if (!vd || vd->trade) return false;
    const std::string& who = state.identity.name;
    const std::string& id = state.identity.id;
    const auto vendor = vendor_of_open_store(cs, client_key, who, *vd, "sells to");
    if (!vendor) return true;
    const std::string& words = vendor->words;
    if (refused_while_dead(cs, client_key, "sell")) return true;
    if (const auto refusal = corrupted_service_refusal(client_key, "sell to vendors")) {
        refuse_at_vendor(cs, client_key, who, *refusal, "the character is Corrupted");
        return true;
    }
    if (cart.items.empty()) {
        spdlog::info("[Vendor] {} sells nothing to {}; ignored", who, words);
        return true;
    }
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(id);
    } catch (const std::exception& ex) {
        spdlog::warn("[Vendor] Inventory of {} not read for a sale to {}: {}", who, words, ex.what());
        return true;
    }
    if (!inventory) return true;
    // Each item where it is held: the backpack, or a worn resource bag.
    const auto held_item = [&](const std::array<uint32_t, 4>& guid) -> const aoc::items::ItemInstance* {
        const auto same = [&](const aoc::items::ItemInstance& item) {
            return emit::CharacterGuidCodec::parse(item.id) == std::optional<std::array<uint32_t, 4>>(guid);
        };
        for (const auto& [slot, item] : inventory->backpack)
            if (same(item)) return &item;
        for (const auto& [bag, entries] : inventory->resource_bags)
            for (const auto& [slot, item] : entries)
                if (same(item)) return &item;
        return nullptr;
    };
    std::vector<aoc::items::InventorySession::Take> takes;
    std::set<std::string> named;
    std::string sold;
    uint64_t paid = 0;
    struct SoldStack { uint64_t item; uint32_t quantity, quality; };
    std::vector<SoldStack> sold_stacks;   // for the Destinies' sell tasks once the sale went through
    for (const auto& guid : cart.items) {
        const auto* item = held_item(guid);
        if (!item) {
            refuse_at_vendor(cs, client_key, who, "Only what is in your bags can be sold.",
                             fmt::format("the cart names {:08x}{:08x}{:08x}{:08x}, which is in no bag of theirs",
                                         guid[0], guid[1], guid[2], guid[3]));
            return true;
        }
        if (!named.insert(item->id).second) {
            spdlog::info("[Vendor] {} names {} twice in one sale to {}; ignored", who, item->id, words);
            return true;
        }
        const auto name = item_display_name(item->variant.item_id);
        const auto& defs = design_catalogs().definitions.all();
        const auto def_it = defs.find(item->variant.item_id);
        // A record that is not Vendorable (design/unvendorable-items.json): retail's EVendorInteractionResult::UnsellableItem
        // (client type layout). The stock client never sends one (it tags the item
        // Unsellable and says "Cannot sell <item> to this Vendor", #1729); only an altered client reaches this.
        if (def_it != defs.end() && def_it->second.unvendorable) {
            refuse_at_vendor(cs, client_key, who, "Cannot sell " + name + " to this Vendor.",
                             fmt::format("{} {:#x} is not Vendorable (UnsellableItem)", name, item->variant.item_id));
            return true;
        }
        if (!vd->buys(item->variant.item_id)) {
            refuse_at_vendor(cs, client_key, who, "The " + vendor->name + " does not buy " + name + ".",
                             fmt::format("{} {:#x} is not on {}'s sell filters", name, item->variant.item_id,
                                         vd->name));
            return true;
        }
        const uint32_t quality = item->creation ? item->creation->quality : 1;
        const auto rarity = item_rarity(item->variant.item_id, quality);
        const bool full_price_override =
            def_it != defs.end() && trade_settings().is_full_price_item_name(def_it->second.name);
        const auto unit = catalog.sell_unit(item->variant.item_id, rarity, full_price_override);
        if (!unit) {
            refuse_at_vendor(cs, client_key, who, name + " cannot be sold.",
                             fmt::format("{} {:#x} has no sell value at rarity {}", name, item->variant.item_id,
                                         rarity));
            return true;
        }
        paid += unit * item->quantity;
        takes.push_back({item->id, item->quantity});
        sold_stacks.push_back({item->variant.item_id, item->quantity, quality});
        const auto base = catalog.sell_base(item->variant.item_id, rarity).value_or(0);
        sold += fmt::format("{}{} x{} (quality {}, rarity {}: {} copper each, B {}{})", sold.empty() ? "" : ", ", name,
                            item->quantity, quality, rarity, unit, base,
                            (full_price_override || catalog.sold_at_full_price(item->variant.item_id))
                                ? std::string(" at full price")
                                : fmt::format(" x {}", catalog.sell_modifier()));
    }
    if (!stored_.wallet_restored(id)) {
        refuse_at_vendor(cs, client_key, who, "Your purse could not be read; nothing was sold.",
                         "the stored wallet was not read this session");
        return true;
    }
    // The items and the payment in ONE transaction (docs/persistence.md "Database functions"): the bags are saved
    // with economy.adjust(+paid) in the same commit, so a sale that cannot be stored takes no item and pays no coin.
    // The purse takes the stored balance after the commit. A guild's tax on the sale (docs/guilds.md "The tax") is taken in the same transaction,
    // so the purse is credited what is left of `paid`.
    aoc::items::EquipmentService::CraftResult made;
    uint64_t purse = 0;
    int64_t net = static_cast<int64_t>(paid);
    try {
        const auto credit = store_taxed_income(client_key, id, who, aoc::guilds::kSourceVendor, aoc::guilds::kKindTaxVendor, net,
                                                   aoc::storage::pg::MoneyReason::VendorSell, [&] {
            postgres_inventory().with_reason({aoc::storage::pg::ItemReason::VendorSell}, [&] {
                made = equipment_service().craft_items(id, state.identity.class_name, kBackpackStorage.capacity, takes, {},
                                                       &GameServer::random_item_instance_id, fdatetime_now_ticks());
            });
        });
        purse = credit.purse;
        net = credit.net;
    } catch (const std::exception& ex) {
        refuse_at_vendor(cs, client_key, who, "The vendor could not take it.",
                         fmt::format("{} could not be taken or paid for, nothing was stored: {}", sold, ex.what()));
        return true;
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);
    refresh_item_casts(cs, addr, client_key);
    reconcile_active_mount(cs, client_key, made.inventory, "its mount item was sold");
    // Retail's order (rogue pkt425): the Remove with its toast, the payment
    // in the Money tier, the wallet.
    if (!send_trade_storage_events(cs, addr, client_key, state, made.before, made.inventory))
        cs.equipment_restore_sent = false;
    const bool called = send_controller_rpc(cs, addr, client_key, emit::VendorCodec::kClientShowCurrencyCallout,
                                            emit::VendorCodec::currency_callout_parameters(
                                                catalog.money_tier(), net))
                            .has_value();
    if (const auto now = character_states_.snapshot(client_key)) replicate_wallet(cs, addr, client_key, *now);
    spdlog::info("[Vendor] {} sells {} at {} for {}{}, {} in the purse{}", who, sold, words, money_text(paid),
                 net == static_cast<int64_t>(paid) ? "" : " (" + money_text(static_cast<uint64_t>(net)) + " after the guild tax)",
                 money_text(purse), called ? "" : " (the 266 callout could not be sent)");
    for (const auto& stack : sold_stacks) destinies_.on_items(client_key, "Sell", stack.item, stack.quantity, stack.quality);
    return true;
}
