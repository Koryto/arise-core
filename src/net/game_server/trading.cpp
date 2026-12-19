// Out-of-line GameServer members split from trading.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows


const aoc::world::TradeCatalog& GameServer::trade_catalog() { return catalogs_.trade_catalog(config_.design_directory); }

const aoc::commodity_crates::CommodityCrateCatalog& GameServer::commodity_crates() {
    return catalogs_.commodity_crates(config_.design_directory);
}


/// Gives a trader's population row its InteractableComponent, InteractInfo,
/// and its outpost's node as AssociatedNode (world::stamp_trader_placement),
/// in the IC variant the server is set to, for nobody in particular: what
/// the startup validation builds. Each connection's open is built again for
/// its own viewer and back (`trader_opens_for`). False for a row that is no
/// trader.
bool GameServer::stamp_trader(aoc::world::NpcPlacement& placement) {
    return aoc::world::stamp_trader_placement(placement, trade_catalog(), trader_ic_variant());
}


// ---- The trader's IC variants (docs/trading.md "No prompt: IC variants") ----

/// The IC variant a trader's open goes out in: `!tradeic`'s, until
/// config/trade.json's `vendor_ic_variant` changes again, else the file's.
aoc::world::TraderIcVariant GameServer::trader_ic_variant() {
    const auto& settings = trade_settings();
    return trader_ic_override_ ? *trader_ic_override_ : settings.vendor_ic_variant;
}


/// The trader standing as population actor `actor`, or nothing.
const GameServer::TraderSite* GameServer::trader_site_of(uint64_t actor) const {
    for (const auto& [interactable, site] : trader_sites_)
        if (site.actor.ObjectId == actor) return &site;
    return nullptr;
}


/// The crate on this back, as every trader's "Sell Crate" sees it.
aoc::world::BackCrate GameServer::trader_back_of(const aoc::items::InventorySnapshot& inventory) {
    const auto crate = inventory.equipment.find(aoc::items::EquipSlot::CargoHold);
    if (crate == inventory.equipment.end()) return {};
    return {true, sellable_crate(crate->second), crate->second.crate ? crate->second.crate->node_purchased_from : 0};
}

/// The same, from the character's snapshot (CharacterEquipmentSync keeps the CargoHold item there), so a trader's
/// open and its Sell Crate hint cost no database read; an empty back when the snapshot has none.
aoc::world::BackCrate GameServer::stored_trader_back(const aoc::world::CharacterSnapshot& state) {
    if (!state.cargo_hold) return {};
    return {true, sellable_item(state.cargo_hold->item_id), state.cargo_hold->origin_node};
}

/// That crate at the trader of `outpost`: one packed there is not sold there
/// unless config/trade.json's `allow_home_sale` says so.
aoc::world::TraderBack GameServer::trader_back_at(const aoc::world::BackCrate& crate, const aoc::world::TradeOutpost* outpost) {
    return aoc::world::trader_back(crate, outpost ? outpost->node : 0, trade_settings().allow_home_sale);
}

/// Whether `crate` is refused a sale at `node` for having been packed there:
/// crate_sale.h's home_sale_refused, handed config/trade.json's `allow_home_sale`.
bool GameServer::home_sale_refused(const aoc::items::ItemInstance& crate, uint64_t node) {
    return aoc::commodity_crates::home_sale_refused(crate, node, trade_settings().allow_home_sale);
}


std::string_view GameServer::trader_back_name(aoc::world::TraderBack back) {
    switch (back) {
    case aoc::world::TraderBack::Empty: return "nothing on the back";
    case aoc::world::TraderBack::SellableCrate: return "a starter crate on the back";
    case aoc::world::TraderBack::OtherCrate: return "a crate Sell Crate does not take on the back";
    case aoc::world::TraderBack::HomeCrate: return "a crate packed at this outpost on the back, sold only elsewhere";
    }
    return "";
}


/// A trader's open is about to be built for this connection
/// (tick_monster_population): `standing`'s InteractableComponent becomes the
/// current variant's, for this viewer and what is on their back, and the
/// connection keeps which variant it was sent and what its map said of Sell
/// Crate (ClientState::trader_ics).
void GameServer::trader_opens_for(ClientState& cs, const std::string& client_key, uint64_t actor,
                      aoc::world::NpcPlacement& standing) {
    const auto* site = trader_site_of(actor);
    if (!site) return;
    const auto& catalog = trade_catalog();
    const auto* outpost = catalog.outpost(site->outpost);
    const auto variant = trader_ic_variant();
    const auto state = character_states_.snapshot(client_key);
    // Only "retail" says anything of the back, and only it pays for a read.
    const auto back = trader_back_at(variant == aoc::world::TraderIcVariant::Retail && state
                                         ? stored_trader_back(*state) : aoc::world::BackCrate{},
                                     outpost);
    standing.interactable = aoc::world::trader_interactable(variant, catalog.vendor(), back);
    // The variant decides whether InteractInfo names the trader's population record; what else it says stays.
    const auto pop = aoc::world::trader_interact_info(variant, catalog.vendor(), standing.definition_guid);
    standing.interact_info.pop_instance = pop.pop_instance;
    standing.interact_info.pop_asset = pop.pop_asset;
    auto& view = cs.trader_ics[actor];
    view = {};
    view.variant = std::string(aoc::world::trader_ic_variant_name(variant));
    view.visible_array_key = aoc::protocol::emit::GuidBoolMapCodec::kLiveArrayKey;
    if (const auto zone = aoc::world::sell_crate_zone(catalog.vendor()))
        view.sell_crate_replication_id = aoc::world::sell_crate_replication_id(*standing.interactable, *zone);
    if (variant == aoc::world::TraderIcVariant::Retail) view.sell_crate = aoc::world::retail_sell_crate_shown(back);
    spdlog::info("[Trade] {} trader opens for {} with IC variant {} ({}{})",
                 outpost ? outpost->display_name : site->outpost, state ? state->identity.name : client_key,
                 view.variant, aoc::world::trader_ic_variant_summary(variant),
                 variant == aoc::world::TraderIcVariant::Retail
                     ? fmt::format("; {}, Sell Crate {}", trader_back_name(back),
                                   view.sell_crate ? (*view.sell_crate ? "listed true" : "listed false") : "not listed")
                     : std::string{});
}


/// The trader's open has landed on this connection: a crate that went on
/// or off the back while it was going out is told now.
void GameServer::trader_view_opened(ClientState& cs, const std::string& client_key, uint64_t actor) {
    const auto view = cs.trader_ics.find(actor);
    if (view == cs.trader_ics.end() || !view->second.resync) return;
    const auto state = character_states_.snapshot(client_key);
    if (state) sync_trader_sell_crate(cs, client_key, stored_trader_back(*state), actor);
}


/// Tells this connection's "retail" trader ICs what is on the back now:
/// InteractVisibleStateMap's Sell Crate item (key 0) for the viewer, as a
/// delta on the IC with no rep layout -- retail's Sportfishing vendor's
/// shape (pkt265, pkt566): the map's next ArrayReplicationKey against the
/// one the client holds, the one item, the viewer's bool. Called after
/// every crate onto or off the back (a purchase, !givecrate, !takecrate, a
/// saddle bag, a sale). Each trader judges the crate by its own outpost: one
/// packed there is not offered there. `only`: one trader.
void GameServer::sync_trader_sell_crate(ClientState& cs, const std::string& client_key, const aoc::world::BackCrate& crate,
                            std::optional<uint64_t> only) {
    namespace emit = aoc::protocol::emit;
    // A crate onto or off the back also changes which scaffolds offer UseConstructionCrate (retail wakes the
    // scaffold 50 ms after a pick-up, deliver_mining f355 -> f360).
    if (!only && plot_actors_) plot_actors_->refresh_scaffolds(cs);
    if (cs.trader_ics.empty()) return;
    const auto state = character_states_.snapshot(client_key);
    const auto viewer = state ? emit::CharacterGuidCodec::parse(state->identity.id) : std::nullopt;
    const auto& catalog = trade_catalog();
    const int64_t sell_zone = aoc::world::sell_crate_zone(catalog.vendor()).value_or(-1);
    for (auto it = cs.trader_ics.begin(); it != cs.trader_ics.end();) {
        const uint64_t actor = it->first;
        auto& view = it->second;
        // Let go of since: the next open writes the view again.
        if (!cs.population_views.count(actor)) { it = cs.trader_ics.erase(it); continue; }
        ++it;
        if ((only && *only != actor) || view.variant != aoc::world::trader_ic_variant_name(
                                                            aoc::world::TraderIcVariant::Retail))
            continue;
        const auto* site = trader_site_of(actor);
        const auto back = trader_back_at(crate, site ? catalog.outpost(site->outpost) : nullptr);
        const auto update = aoc::world::retail_sell_crate_update(view.sell_crate, back);
        if (!update) { view.resync = false; continue; }
        const auto* npc = npc_combat_.find(actor);
        const auto channel = npc ? watching(cs, *npc) : 0;
        // Still going out: told once it lands (trader_view_opened).
        if (!npc_observed(cs, actor) || !channel) { view.resync = true; continue; }
        if (!site || !viewer || sell_zone < 0 || !view.sell_crate_replication_id) continue;
        const auto fields = emit::NpcInteractableCodec::map_delta(
            emit::GuidBoolMapCodec::kInteractVisibleStateMap, view.visible_array_key,
            emit::StateMapItem{view.sell_crate_replication_id, sell_zone, {{*viewer, *update}}});
        emit::BunchWriter block;
        emit::NpcInteractableCodec::append_update_block(block, site->interactable, fields);
        const auto* outpost = catalog.outpost(site->outpost);
        const std::string where = outpost ? outpost->display_name : site->outpost;
        if (!send_reliable_blocks(cs, cs.addr, client_key, channel, block)) {
            spdlog::warn("[Trade] The {} trader's Sell Crate for {} could not be sent; tried again at the next crate",
                         where, state ? state->identity.name : client_key);
            view.resync = true;
            continue;
        }
        spdlog::info("[Trade] {} trader tells {} Sell Crate is {} ({}; InteractVisibleStateMap key {} = {}, "
                     "ReplicationID {}, array key {} against {}, {} bits)", where,
                     state ? state->identity.name : client_key, *update ? "offered" : "not offered",
                     trader_back_name(back), sell_zone, *update, view.sell_crate_replication_id,
                     view.visible_array_key + 1, view.visible_array_key, fields.bit_pos());
        view.visible_array_key += 1;
        view.sell_crate = *update;
        view.resync = false;
    }
}


/// Lets this connection's trader views go, so the population tick opens
/// them again in the current variant: every one, or (`stale_only`) those
/// opened in another. The count let go.
size_t GameServer::reopen_trader_views(ClientState& cs, const std::string& client_key, bool stale_only) {
    const std::string current(aoc::world::trader_ic_variant_name(trader_ic_variant()));
    size_t closed = 0;
    for (const auto& [interactable, site] : trader_sites_) {
        const auto actor = site.actor.ObjectId;
        if (!cs.population_views.count(actor)) continue;
        const auto view = cs.trader_ics.find(actor);
        if (stale_only && view != cs.trader_ics.end() && view->second.variant == current) continue;
        let_go_of_population_view(cs, client_key, actor);
        cs.trader_ics.erase(actor);
        ++closed;
    }
    return closed;
}


/// Pawn field 78, `ServerInteractWithInteractableComponent`, whatever it
/// names (docs/trading.md 4.2). The player's own mount first -- a ride, or a
/// crate mule's saddle bag (4.6) -- then a trader, then a crafting station
/// (M6, crafting_stations.inl), then an Emberspring: the shrine path exactly
/// as it was, which asks the mount again and finds it is not one --
/// `interact_own_mount` does nothing when it answers false. A 78 that
/// cannot be read goes to the shrine path too, which says so. A freehold's
/// well (`FreeholdBuildings::well_named`) and its furniture, the storage chest
/// and the bed (`FreeholdBuildings::furniture_named`), are the freeholds'
/// before the quest objects are asked (docs/freeholds.md, "What stands").
void GameServer::handle_interact(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) {
    const auto request = aoc::protocol::emit::HomeAttunementCodec::read_interact(data, data_len, pos, payload_bits);
    // Any interaction but one with a trader or a vendor ends a dialogue in
    // progress (dialogue.inl); their own 78 decides for itself.
    if (!request || (!trader_sites_.count(request->interactable.ObjectId) &&
                     !vendor_sites_.count(request->interactable.ObjectId) &&
                     !starter_npc_sites_.count(request->interactable.ObjectId) &&
                     !(item_givers_ && item_givers_->owns_interactable(request->interactable)) &&
                     !harbour_sites_.count(request->interactable.ObjectId) &&
                     !(plot_actors_ && plot_actors_->npc_for_ic(request->interactable))))
        close_dialogue(cs, client_key, "the player interacts with something else");
    if (request) {
        if (interact_own_mount(cs, client_key, request->interactable, request->zone_id)) return;
        if (handle_boat_interact(cs, client_key, *request)) return;  // a boat's helm, a fish tank (boats.inl)
        if (handle_trader_interact(cs, client_key, *request)) return;
        // A reagent or equipment vendor (docs/trading.md "Vendors", vendors.inl).
        if (handle_vendor_interact(cs, client_key, *request)) return;
        // A harbour's Harbor Master, Caravan Master or warehouse staff (docs/harbours.md 5.1, harbours.inl).
        if (handle_harbour_interact(cs, client_key, *request)) return;
        // A plot's ServiceBuilding vendor (vendors.inl): its ICD's input opens a VendorDef.
        if (handle_plot_vendor_interact(cs, client_key, *request)) return;
        // A node's commodity vendor: Sell Crate, or its certificates' store (crate_sales.inl).
        if (handle_commodity_vendor_interact(cs, client_key, *request)) return;
        // A plot's Sportfishing Vendor: the fish crate sale and the lure store, no Talk (vendors.inl).
        if (handle_plot_sportfishing_interact(cs, client_key, *request)) return;
        // The Requisition Agent: F opens the buy-order window (buy_orders.inl).
        if (handle_buy_order_interact(cs, client_key, *request)) return;
        // The Marketplace Manager: F opens the settlement player marketplace (marketplace.inl).
        if (handle_marketplace_interact(cs, client_key, *request)) return;
        // A town mailbox: F opens the mail window (mail.inl, docs/mail.md).
        if (handle_mailbox_interact(cs, client_key, *request)) return;
        // An item giver's dialogue (features/item_givers, item_givers.inl).
        if (item_givers_ && item_givers_->on_interact(client_key, request->interactable, request->zone_id.value_or(0))) return;
        // A starting-area character's dialogue (docs/starter-quests.md, starter_npcs.inl).
        if (handle_starter_npc_interact(cs, client_key, *request)) return;
        // A weapon or tool lying at a starting area (docs/starter-quests.md, world_pickups.inl).
        if (handle_pickup_interact(cs, client_key, *request)) return;
        // A freehold's well (docs/freeholds.md, "What stands"): the InteractableComponent FreeholdBuildings opened with it. The
        // service takes the use from here. No reach check on F: a server choice.
        if (const auto well = freehold_buildings_.well_named(request->interactable)) {
            freeholds_.well_used(client_key, well->estate, well->actor);
            return;
        }
        // A freehold's furniture (docs/freeholds.md, "The storage chest", "The bed"): its InteractableComponent, opened by
        // FreeholdBuildings the way the well's is. Each kind goes to its own call and to no other: a bed never reaches chest_used,
        // nor a chest bed_used. The chest's service opens the owner's storage window from here -- the estate's, area 2 -- with no
        // reach check on F, as for the well: a server choice; the window is held to the chest's
        // reach by settle_warehouse. The bed's service puts the rest on its owner, within the reach plots use (plot_reach_cm: 0
        // while the reach check is off), so it is handed how far the player stands from the bed: nothing for a bed that is none
        // here, -1 for one this connection has not got open or a player whose place is not known.
        if (const auto furniture = freehold_buildings_.furniture_named(request->interactable)) {
            using Kind = aoc::freeholds::FreeholdBuildings::Kind;
            if (furniture->kind == Kind::Chest) freeholds_.chest_used(client_key, furniture->estate, furniture->actor);
            if (furniture->kind == Kind::Bed) {
                const auto distance = freehold_furniture_distance(cs, furniture->actor.ObjectId, Kind::Bed);
                freeholds_.bed_used(client_key, furniture->estate, distance, plot_reach_cm());
            }
            return;
        }
        // A quest object or a starting area's interactable (docs/starter-quests.md, quest_objects.inl).
        if (handle_quest_object_interact(cs, client_key, *request)) return;
        // A world event's reward chest (features/dynamic_events/README.md, dynamic_event_chests.inl).
        if (handle_dynamic_event_chest_interact(cs, client_key, *request)) return;
        if (handle_cargo_interact(cs, client_key, *request)) return;  // a crate on the ground (M5, crate_drop.inl)
        if (handle_corpse_interact(cs, client_key, *request)) return;  // a creature's loot (mob_loot.inl)
        if (handle_station_interact(cs, client_key, *request)) return;
        // A commission board or a drop box (docs/crafting.md C5, commissions.inl).
        if (handle_commission_interact(cs, client_key, *request)) return;
        // A trade wagon's interactable: the ride, or its crate store (docs/caravans.md M7.2, caravans.inl).
        if (handle_caravan_interact(cs, client_key, *request)) return;
    }
    handle_shrine_interact(cs, addr, client_key, data, data_len, pos, payload_bits);
}


/// A 78 on a trader's InteractableComponent: its ZoneID is the input, read
/// by the IC variant this connection was sent (world/trader_interactable.h,
/// `trader_action`) -- in the trader's own ICD, 1 "Open Vendor" opens the
/// store; 0 "Sell Crate" opens the crate sell window (M4); 2 "Dialogue",
/// the G key, opens the trader's dialogue (dialogue.inl, docs/trading.md
/// "Dialogue"); the carcass control's one input opens the store, or the
/// sale with a starter crate on the back, as it always has -- it is the
/// Caravan Master's OpenDialogueV2, standing in for the store there. The
/// store and the sale end a dialogue in progress. A ZoneID the client
/// leaves unwritten is its default, 0: retail's crate sales carry none
/// (captured_trade_interact_sell_coa_sell_pkt78). True when the 78 named a
/// trader, whatever came of it.
bool GameServer::handle_trader_interact(ClientState& cs, const std::string& client_key,
                            const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    const auto site = trader_sites_.find(request.interactable.ObjectId);
    if (site == trader_sites_.end() || request.interactable.ServerId != site->second.interactable.ServerId ||
        request.interactable.Randomizer != site->second.interactable.Randomizer)
        return false;
    const auto& trader = site->second;
    const auto& catalog = trade_catalog();
    const auto* outpost = catalog.outpost(trader.outpost);
    if (!outpost) return false;
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const uint16_t zone = request.zone_id.value_or(0);
    const auto sent = cs.trader_ics.find(trader.actor.ObjectId);
    const auto variant = sent != cs.trader_ics.end()
                             ? aoc::world::trader_ic_variant_named(sent->second.variant).value_or(trader_ic_variant())
                             : trader_ic_variant();
    // The carcass control's one input means the sale only with a crate the
    // sale takes on the back, which is read for it alone.
    const auto back = trader_back_at(variant == aoc::world::TraderIcVariant::Carcass && state
                                         ? stored_trader_back(*state) : aoc::world::BackCrate{},
                                     outpost);
    const auto action = aoc::world::trader_action(variant, catalog.vendor(), zone, back);
    spdlog::info("[Trade] {} presses {} on the {} trader: ZoneID {}{} in IC variant {}, {}", who,
                 action == aoc::world::TradeAction::Dialogue ? "G" : "F", outpost->display_name, zone,
                 request.zone_id ? "" : " (none sent)",
                 aoc::world::trader_ic_variant_name(variant), aoc::world::trade_action_name(action));
    // Only a trader this connection has open: the client cannot have pressed
    // F on one it was never sent.
    if (!npc_observed(cs, trader.actor.ObjectId)) {
        spdlog::info("[Trade] {} asks the {} trader for {} (ZoneID {}), and it is not open here; ignored",
                     who, outpost->display_name, aoc::world::trade_action_name(action), zone);
        return true;
    }
    // And only from beside it: the ICD's InteractRadius, where the client
    // offers the prompt, and its InteractTolerance (docs/trading.md 4.2).
    const auto distance = distance_to_trader(cs, trader.actor.ObjectId);
    if (!distance) {
        spdlog::info("[Trade] {} asks the {} trader for {}, and where one of them stands is not known; ignored",
                     who, outpost->display_name, aoc::world::trade_action_name(action));
        return true;
    }
    if (*distance > catalog.vendor().reach_cm()) {
        spdlog::info("[Trade] {} asks the {} trader for {} from {:.0f} cm, past its {:.0f} ({:.0f} radius + {:.0f} "
                     "tolerance); refused", who, outpost->display_name, aoc::world::trade_action_name(action),
                     *distance, catalog.vendor().reach_cm(), catalog.vendor().interact_radius_cm,
                     catalog.vendor().interact_tolerance_cm);
        return true;
    }
    switch (action) {
    case aoc::world::TradeAction::OpenVendor:
        close_dialogue(cs, client_key, "the player opens the store with F");
        open_trader_store(cs, client_key, who, trader, *outpost);
        break;
    case aoc::world::TradeAction::SellCrate:
        close_dialogue(cs, client_key, "the player opens the crate sale with F");
        crate_sales_.open(client_key, aoc::commodity_crates::SaleVendor{"the " + outpost->display_name + " trader", outpost->node,
                                                                        trader.actor, 0,
                                                                        catalog.vendor().interaction_def});
        break;
    case aoc::world::TradeAction::Dialogue:
        open_trader_dialogue(cs, client_key, who, trader, *outpost);
        break;
    case aoc::world::TradeAction::Unknown:
        spdlog::info("[Trade] {} interacts with the {} trader in zone {}, an input its ICD does not have; ignored",
                     who, outpost->display_name, zone);
        break;
    }
    return true;
}


/// 205 `ClientOpenVendor`: the trader's store, with every certificate list
/// but this outpost's sent hidden (VendorCodec, TradeCatalog::
/// hidden_inventories). The client shows the outpost's certificate at its
/// six rarities, priced from its own design data.
bool GameServer::open_trader_store(ClientState& cs, const std::string& client_key, const std::string& who,
                       const TraderSite& trader, const aoc::world::TradeOutpost& outpost) {
    namespace emit = aoc::protocol::emit;
    const auto& catalog = trade_catalog();
    const auto hidden = catalog.hidden_inventories(outpost);
    const auto parameters = emit::VendorCodec::open_vendor_parameters(catalog.vendor().vendor_def, trader.actor, hidden);
    if (!send_controller_rpc(cs, cs.addr, client_key, emit::VendorCodec::kClientOpenVendor, parameters)) {
        spdlog::warn("[Trade] The {} store could not be sent to {}", outpost.display_name, who);
        return false;
    }
    if (node_taxes_ && aoc::config::dev_settings::flag("AOC_VENDOR_TAX_PUSH"))
        node_taxes_->send_table(cs, cs.addr, client_key, static_cast<int64_t>(outpost.node));
    // What a 684 from this connection buys from: it names the VendorDef
    // alone, which both outposts share.
    cs.trader_store = ClientState::TraderStore{outpost.key, trader.actor.ObjectId};
    spdlog::info("[Trade] {} opens the {} store (ClientOpenVendor, VendorDef {:#x}, inventory {} shown, "
                 "{} hidden, vendor actor={:#x})", who, outpost.display_name, catalog.vendor().vendor_def,
                 outpost.inventory_index, hidden.size(), trader.actor.ObjectId);
    return true;
}


/// How far the player stands from a trader: in 3D, from the player's last
/// position to where the trader stands. Nothing when either is not known.
std::optional<double> GameServer::distance_to_trader(const ClientState& cs, uint64_t actor) {
    if (!cs.position_current) return std::nullopt;
    const auto& at = *cs.position_current;
    const auto* npc = npc_combat_.find(actor);
    // A plot's NPC is not in the combat world: PlotActors knows where it stands.
    const auto plot = !npc && plot_actors_ ? plot_actors_->npc_position(actor) : std::nullopt;
    if (!npc && !plot) return std::nullopt;
    const double x = npc ? npc->x : (*plot)[0], y = npc ? npc->y : (*plot)[1], z = npc ? npc->z : (*plot)[2];
    return std::sqrt((at[0] - x) * (at[0] - x) + (at[1] - y) * (at[1] - y) + (at[2] - z) * (at[2] - z));
}


// 530 `ServerGetNodeTaxTable(int64 NodeGuid)`, which the client asks right
// after a store opens (the store fills its lists only when the 259 arrives),
// is answered by develop's NodeTaxes (features/nodes/net/node_taxes.h) with
// the node's own table, a mayor's overrides included (develop-sync). The
// captured-Bonfire answer that stood here is gone with it.

// ---- M2: the wallet, and buying a crate (docs/trading.md 4.3, 4.4) ----

/// The server's own trade rules (config/trade.json, world/trade_catalog.h),
/// read again whenever the file changes, so the sale's variants
/// (docs/trading.md risks 6, 7) can be switched while the server runs: edit
/// the copy beside the server, and the next purchase or sale reads it. A
/// missing file is the defaults; a broken one says so and keeps what was read
/// before, or the defaults.
const aoc::world::TradeSettings& GameServer::trade_settings() {
    // The file is looked at once in two seconds, not at every heartbeat, as `story_settings()`: it is asked for every
    // connection on every world-object pass (a file-system call each, docs/load-test.md).
    const auto now = std::chrono::steady_clock::now();
    if (trade_settings_ && now < trade_settings_checked_ + std::chrono::seconds(2)) return *trade_settings_;
    trade_settings_checked_ = now;
    const auto path = aoc::util::resolve_runtime_directory("config") / "trade.json";
    std::error_code error;
    const auto written = std::filesystem::last_write_time(path, error);
    const auto stamp = error ? std::nullopt : std::optional<std::filesystem::file_time_type>(written);
    if (trade_settings_ && stamp == trade_settings_written_) return *trade_settings_;
    trade_settings_written_ = stamp;
    const auto variant_before =
        trade_settings_ ? std::optional(trade_settings_->vendor_ic_variant) : std::nullopt;
    try {
        trade_settings_ = aoc::world::TradeSettings::load(path);
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] {} could not be read ({}); {}", path.string(), ex.what(),
                     trade_settings_ ? "the rules read before stay" : "the defaults apply");
        if (!trade_settings_) trade_settings_.emplace();
        return *trade_settings_;
    }
    const auto& settings = *trade_settings_;
    spdlog::info("[Trade] Pack on purchase is {} ({})", settings.pack_on_purchase ? "on" : "off", path.string());
    spdlog::info("[Trade] A starter sale pays by the {} reading, turn-ins over {} day(s); its "
                 "window names VendorDef \"{}\" and lists the {} nodes",
                 aoc::world::payout_reading_name(settings.payout_reading), settings.turn_in_days,
                 settings.sell_window_vendor_def, aoc::world::sale_nodes_name(settings.sell_window_nodes));
    // A `vendor_ic_variant` the file changes wins over `!tradeic`'s; each
    // trader opens in it from its next open (`!tradeic` opens yours again).
    if (variant_before != settings.vendor_ic_variant) trader_ic_override_.reset();
    spdlog::info("[Trade] The traders' InteractableComponent goes out in IC variant {}{}",
                 aoc::world::trader_ic_variant_name(settings.vendor_ic_variant),
                 trader_ic_override_ ? fmt::format(" in the file; {} set by !tradeic stays",
                                                   aoc::world::trader_ic_variant_name(*trader_ic_override_))
                                     : std::string{});
    return *trade_settings_;
}


/// CurrencyDef Copper: the catalog's, or the codec's own when the catalog
/// was not deployed.
uint64_t GameServer::copper_currency() {
    const auto copper = trade_catalog().copper();
    return copper ? copper : aoc::protocol::emit::WalletCodec::kCopper;
}


/// The character's copper as the database holds it, taken into memory and sent to the client when it differs. For after
/// a transaction that moved coin ended with an exception: `store_with_money` adopts a balance only after a commit it
/// saw, and a connection that died around the COMMIT may have stored the change, so the old balance would stay in
/// memory and on the client until a relog.
void GameServer::reread_purse(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state) {
    try {
        const auto wallet = aoc::storage::pg::WalletStore(config_.require_database()).load(state.identity.id);
        const auto held = wallet.find(copper_currency());
        const uint64_t stored = held == wallet.end() ? 0 : held->second;
        const uint64_t was = state.currencies.contains(copper_currency())
                                 ? static_cast<uint64_t>(state.currencies.at(copper_currency()))
                                 : 0;
        stored_.apply_adjusted(state.identity.id, copper_currency(), static_cast<int64_t>(stored));
        if (stored != was)
            if (const auto now = character_states_.snapshot(client_key)) replicate_wallet(cs, cs.addr, client_key, *now);
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] The purse of {} could not be read again after a failed transaction: {}",
                     state.identity.name, ex.what());
    }
}


/// Copper as the client counts it, in words: aoc::util::money_text (util/money_text.h). A using-declaration cannot stand in a
/// class body, and this file is spliced into GameServer's, so the callers keep their name through this one-line forward.
std::string GameServer::money_text(uint64_t copper) { return aoc::util::money_text(copper); }


/// OwnerInfo's Currencies (protocol/emit/wallet_codec.h): whatever the
/// client does not hold yet, on the chain net/character/wallet_replication.h
/// keeps -- the whole map once the pawn's OwnerInfo is out and the pawn is
/// up, then each change. Reliable, where retail's is not (wallet_codec.h
/// says why). False when a send failed, which leaves it owed.
///
/// `with_properties`, when given, is a property stream of the same OwnerInfo
/// block that goes out WITH the wallet's field in one content block, as retail's
/// launch sends h69, h70, h72 and the wallet (the Caravan Master,
/// caravan_master.inl; WalletCodec::after_properties). It goes out whether or
/// not the wallet is due, and a pawn that cannot take it yet is a failure and
/// not "nothing owed": the properties would be lost.
bool GameServer::replicate_wallet(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                      const aoc::world::CharacterSnapshot& state,
                      const aoc::protocol::emit::BunchWriter* with_properties) {
    namespace emit = aoc::protocol::emit;
    if (!cs.owner_info_exported || !cs.character_replication.ready()) return !with_properties;
    const auto due = cs.wallet.due(state.currencies);
    if (!due && !with_properties) return true;
    emit::BunchWriter block;
    if (!with_properties) {
        block = emit::WalletCodec::block(owner_info_guid(client_key), due->array_key, due->base_key, due->changed);
    } else {
        const auto payload = due ? emit::WalletCodec::after_properties(*with_properties, due->array_key, due->base_key, due->changed)
                                 : emit::BunchWriter(*with_properties);
        block = emit::OwnerInfoCodec::subobject_block(owner_info_guid(client_key), payload);
    }
    if (!send_pawn_blocks(cs, addr, client_key, block)) {
        spdlog::warn("[Trade] The wallet of {} could not be sent; it goes out on the next heartbeat",
                     state.identity.name);
        return false;
    }
    if (!due) return true;
    cs.wallet.sent(*due);
    std::string what;
    for (const auto& entry : due->changed)
        what += (what.empty() ? "" : ", ") +
                (entry.currency == copper_currency() ? money_text(entry.amount)
                                                     : fmt::format("{} of {:#x}", entry.amount, entry.currency));
    spdlog::info("[Trade] {} wallet of {} sent (OwnerInfo Currencies, key {} against {}): {}",
                 due->whole ? "The whole" : "The changed", state.identity.name, due->array_key, due->base_key, what);
    return true;
}


/// A line in the middle of the screen, which is how retail refuses at a
/// saddle bag and how this server refuses at the trader: the controller's
/// callout queue, ECalloutType::Action (4) -- the shape of
/// fish_crates_mule_to_backpack pkt529's "Storage is Empty". True when it
/// went out.
bool GameServer::send_trade_callout(ClientState& cs, const std::string& client_key, const std::string& text) {
    namespace emit = aoc::protocol::emit;
    if (cs.callouts.full()) return false;
    emit::Callout callout;
    callout.message = text;
    callout.type = 4;  // ECalloutType::Action
    callout.creation_ticks = emit::CalloutCodec::ticks_of(std::chrono::system_clock::now());
    // The queue's key: a GUID of the server's making, as retail's are.
    static std::mt19937_64 guids{aoc::util::random_seed64()};
    const uint64_t high = guids(), low = guids();
    callout.key = {static_cast<uint32_t>(high >> 32), static_cast<uint32_t>(high), static_cast<uint32_t>(low >> 32),
                   static_cast<uint32_t>(low)};
    const auto next = cs.callouts.next();
    const auto payload = emit::CalloutCodec::added(next.array_key, next.base_key, next.item_id, callout);
    if (!send_reliable_blocks(cs, cs.addr, client_key, kControllerChannel,
                              controller_rpc_block(emit::CalloutCodec::kCalloutQueueReplicationField, payload)))
        return false;
    cs.callouts.added();
    return true;
}


/// Says no at the trader: the callout, and the log line with why. Nothing
/// else goes out -- no 266, no 236, no wallet (docs/trading.md 4.3).
void GameServer::refuse_purchase(ClientState& cs, const std::string& client_key, const std::string& who,
                     const std::string& callout, const std::string& why) {
    const bool shown = send_trade_callout(cs, client_key, callout);
    spdlog::info("[Trade] {} is refused: {} -- \"{}\"{}", who, why, callout,
                 shown ? "" : " (the callout could not be sent)");
}


/// The loot toast of `item` as retail writes it (ItemStorageEventCodec::
/// loot_text): its display name, and its rarity's style by its own quality
/// curve.
aoc::protocol::emit::LootCalloutWire GameServer::loot_toast(const aoc::protocol::emit::PlainItemWireState& item, uint8_t type) {
    namespace emit = aoc::protocol::emit;
    const auto& definitions = design_catalogs().definitions;
    std::string name = fmt::format("{:#x}", item.instance.variant.item_id);
    uint8_t tier = 0;
    try {
        const auto& definition = definitions.at(item.instance.variant.item_id);
        name = definition.display_name.empty() ? definition.name : definition.display_name;
        tier = definitions.rarity(item.instance.variant.item_id, item.quality);
    } catch (const std::exception&) {}
    emit::LootCalloutWire toast;
    toast.type = type;
    toast.quantity = item.quantity;
    toast.ticks = emit::CalloutCodec::ticks_of(std::chrono::system_clock::now());
    toast.text = emit::ItemStorageEventCodec::loot_text(emit::ItemStorageEventCodec::loot_verb(type),
                                                       emit::ItemStorageEventCodec::rarity_style(tier),
                                                       item.instance.variant.item_id, item.quality, item.durability,
                                                       name, item.quantity);
    return toast;
}


/// The 236s that tell the client what a trade moved, each with its loot
/// toast and the player's own character GUID as the instigator: an Add per
/// item handed over, "Acquired", as retail's crate and certificate Adds are
/// (captured_trade_crate_add_pickup_pkt225, captured_trade_certificate_add_
/// bonfire_pkt690), and a Remove per item taken, "Removed", as a sold
/// crate's is (captured_trade_crate_remove_coa_sell_pkt308). An Add onto a
/// stack held carries the stack's total in ItemData and toasts the share
/// that joined it. False when one
/// could not be described or sent; the caller then has the containers
/// delivered again. `only` sends the Removes or the Adds alone, for a trade
/// whose 266 goes between them (a Glint purchase, vendors.inl).
/// `instigator_override` replaces the player's own GUID as the instigator of
/// every event sent, "" being the zero GUID (GuidHex): the Adds of a player
/// trade carry it, its Removes the giver's own (docs/player-trade.md:958,
/// :2994-3017).
bool GameServer::send_trade_storage_events(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               const aoc::world::CharacterSnapshot& state, const aoc::items::InventorySnapshot& before,
                               const aoc::items::InventorySnapshot& after,
                               std::optional<aoc::protocol::emit::ItemStorageEventCodec::EventType> only,
                               const std::optional<std::string>& instigator_override) {
    namespace emit = aoc::protocol::emit;
    using EventType = emit::ItemStorageEventCodec::EventType;
    const std::string own_guid = emit::CharacterGuidCodec::parse(state.identity.id) ? state.identity.id : "";
    const std::string& instigator = instigator_override ? *instigator_override : own_guid;
    std::vector<emit::BunchWriter> encoded;
    try {
        for (auto event : storage_event_replies(cs, client_key).events(before, after, instigator)) {
            if (only && event.event_type != static_cast<uint8_t>(*only)) continue;  // one kind of them, the caller's order
            // The toast says what moved (moved_quantity): an Add that topped a
            // stack up says the share, not the stack's new total in ItemData.
            auto shown = event.item;
            if (shown) shown->quantity = emit::ItemStorageEventCodec::moved_quantity(event);
            if (event.event_type == static_cast<uint8_t>(EventType::Add) && shown)
                event.loot = loot_toast(*shown, emit::LootCalloutWire::kLoot);
            else if (event.event_type == static_cast<uint8_t>(EventType::Remove) && shown)
                event.loot = loot_toast(*shown, emit::LootCalloutWire::kLootRemoved);
            encoded.push_back(emit::ItemStorageEventCodec::encode(event));
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] What {} was handed cannot be described as storage events: {}", state.identity.name,
                     ex.what());
        return false;
    }
    for (const auto& parameters : encoded)
        if (!send_controller_rpc(cs, addr, client_key, kClientReceiveStorageEvent, parameters)) {
            spdlog::warn("[Trade] A storage event to {} could not be sent", state.identity.name);
            return false;
        }
    return true;
}


/// Stores `outpost`'s crate in the player's CargoHold at `quality`: a new instance stamped with the outpost's node
/// and a CrateGuid of its own (docs/trading.md 4.3). One inventory save, which a caller may give a companion write
/// (`CharacterPersistence::store_with_money`); the equipment sync and the Add are the caller's.
/// Throws when the inventory refuses it; nothing has changed then.
aoc::items::EquipmentService::SlotGrant GameServer::grant_crate(const aoc::world::CharacterSnapshot& state,
                                                    const aoc::world::TradeOutpost& outpost, uint32_t quality) {
    return equipment_service().grant_equipped(
        state.identity.id, state.identity.class_name, kBackpackStorage.capacity, outpost.crate,
        aoc::items::EquipSlot::CargoHold, quality, aoc::items::CrateOrigin{random_item_instance_id(), outpost.node},
        &GameServer::random_item_instance_id, fdatetime_now_ticks());
}


/// 684 `ServerHandleVendorPurchase` (docs/trading.md 4.3): a cart bought
/// from the store this connection opened -- the 684 names only the
/// VendorDef, which both outposts share (`ClientState::trader_store`).
///
/// Every unit must be this outpost's certificate at one of the six
/// rarities, priced by VendorPricing::buy_unit with the Money BuyTaxMod
/// and the outpost node's tax (vendor_node_tax_percent, matching the vendor
/// window and retail Bonfire pkt690: 6754 for the six rarities at T = 0.5),
/// with the tax credited to the outpost node's treasury when
/// AOC_VENDOR_TAX_TREASURY is enabled. With pack_on_purchase (the
/// default) the cart is one certificate and it buys the outpost's crate,
/// packed, onto the back at that rarity's quality; without it each
/// certificate goes to the backpack as retail's do, stamped with the
/// outpost's node. Retail's order follows: 266 the cost in the Money tier,
/// the 236 Add(s) with their "Acquired" toast, the wallet. A refusal -- the
/// back already carries a crate, the purse does not cover it, the wrong
/// outpost's certificate -- is a callout and nothing else.
void GameServer::handle_vendor_purchase(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    const std::string who = state->identity.name;
    const std::string& id = state->identity.id;
    const auto cart = emit::VendorCodec::read_purchase(data, data_len, pos, payload_bits);
    if (!cart) {
        spdlog::warn("[Trade] {} sent a purchase (ServerHandleVendorPurchase, 684) of {} bits this server cannot "
                     "read; ignored", who, payload_bits);
        return;
    }
    const auto& catalog = trade_catalog();
    if (cart->vendor_def != catalog.vendor().vendor_def) {
        // A reagent or equipment vendor's store (docs/trading.md "Vendors", vendors.inl).
        if (buy_from_vendor(cs, addr, client_key, *state, *cart)) return;
        spdlog::info("[Trade] {} buys from VendorDef {:#x}, which is no trader's or vendor's here; ignored", who,
                     cart->vendor_def);
        return;
    }
    const auto* outpost = cs.trader_store ? catalog.outpost(cs.trader_store->outpost) : nullptr;
    if (!outpost) {
        spdlog::info("[Trade] {} buys from the trader's store without one open to this connection; ignored", who);
        return;
    }
    const auto distance = distance_to_trader(cs, cs.trader_store->trader);
    if (!distance || *distance > catalog.vendor().reach_cm()) {
        refuse_purchase(cs, client_key, who, "You are too far from the trader.",
                        distance ? fmt::format("{:.0f} cm from the {} trader, past its {:.0f}", *distance,
                                               outpost->display_name, catalog.vendor().reach_cm())
                                 : "where the player or the " + outpost->display_name + " trader stands is not known");
        return;
    }
    // Every unit, and what it costs. Retail's cart gives each line its
    // rarity in the first array, one record for the line (Bonfire pkt685);
    // one record per unit is read the same way.
    const uint64_t money_tier = catalog.money_tier() ? catalog.money_tier() : emit::VendorCodec::kMoneyTier;
    const double buy_modifier = vendor_catalog().buy_modifier(money_tier);
    const double tax = vendor_node_tax_percent(outpost->node, id);
    std::vector<const aoc::world::TradeRarity*> units;
    aoc::world::VendorPricing::Cart charged;
    for (const auto& line : cart->items) {
        if (line.item != outpost->certificate) {
            refuse_purchase(cs, client_key, who,
                            "The " + outpost->display_name + " trader sells the " + outpost->certificate_name +
                                " only.",
                            fmt::format("{:#x} is not the {} certificate", line.item, outpost->display_name));
            return;
        }
        if (!line.quantity || line.quantity > 100 ||
            (line.rarities.size() != 1 && line.rarities.size() != line.quantity)) {
            spdlog::info("[Trade] {} buys {} of the {} certificate at {} rarities, a cart line this server does "
                         "not read; ignored", who, line.quantity, outpost->display_name, line.rarities.size());
            return;
        }
        for (uint32_t unit = 0; unit < line.quantity; ++unit) {
            const auto record = line.rarities[line.rarities.size() == 1 ? 0 : unit];
            const auto* rarity = catalog.rarity(record);
            if (!rarity) {
                spdlog::info("[Trade] {} buys the {} certificate at rarity {:#x}, which it is not sold at; ignored",
                             who, outpost->display_name, record);
                return;
            }
            units.push_back(rarity);
            charged.add(
                aoc::world::VendorPricing::buy_unit(static_cast<int64_t>(rarity->price_copper), buy_modifier, tax), 1);
        }
    }
    if (units.empty()) {
        spdlog::info("[Trade] {} sends an empty cart; ignored", who);
        return;
    }
    const uint64_t price = charged.total;
    const bool pack = trade_settings().pack_on_purchase;
    const auto inventory = inventory_repository().load(id);
    if (!inventory) {
        spdlog::warn("[Trade] {} has no stored inventory to take a purchase; ignored", who);
        return;
    }
    if (pack && (units.size() > 1 || inventory->equipment.contains(aoc::items::EquipSlot::CargoHold))) {
        // ICD_CargoActor's own words: "Cannot pickup crate.  Only one crate may be carried."
        refuse_purchase(cs, client_key, who, "Only one crate may be carried.",
                        units.size() > 1 ? fmt::format("{} certificates would be {} crates", units.size(), units.size())
                                         : "a crate is on the back already");
        return;
    }
    if (!pack) {
        size_t free = 0;
        for (uint32_t slot = 0; slot < inventory->backpack_capacity; ++slot)
            if (!inventory->backpack.contains(slot)) ++free;
        if (free < units.size()) {
            refuse_purchase(cs, client_key, who, "Your backpack is full.",
                            fmt::format("{} certificates, {} free backpack slots", units.size(), free));
            return;
        }
    }
    if (!stored_.wallet_restored(id)) {
        refuse_purchase(cs, client_key, who, "Your purse could not be read; nothing was bought.",
                        "the stored wallet was not read this session");
        return;
    }
    const uint64_t copper = copper_currency();
    const auto held = state->currencies.contains(copper) ? state->currencies.at(copper) : 0;
    if (held < price) {  // refused without asking the database; its AR001 below is the authority
        refuse_purchase(cs, client_key, who, "Not enough copper: it costs " + money_text(price) + ".",
                        fmt::format("{} for {}, and the purse holds {}", money_text(price),
                                    outpost->certificate_name, money_text(held)));
        return;
    }
    // The goods, the coin and the outpost node's tax credit in ONE transaction (docs/persistence.md "Database functions"):
    // the inventory save carries economy.adjust(-price) and NodePlotStore::credit_copper (when AOC_VENDOR_TAX_TREASURY is
    // on), so the crate/certificates, the debit and the treasury credit commit together or not at all.
    const auto node = static_cast<int64_t>(outpost->node);
    const auto to_treasury = aoc::live_rates::scale_settlement_treasury_credit(
        charged.to_treasury(money_tier, treasury_income(), aoc::config::dev_settings::flag("AOC_VENDOR_TAX_TREASURY")));
    const int64_t credited = node_plots_ && to_treasury > 0 ? node_plots_->creditable(node, to_treasury) : 0;
    int64_t treasury = 0;
    const auto before = *inventory;
    auto after = before;
    std::string bought;
    uint64_t left = 0;
    std::vector<aoc::drop_log::DropItem> made_items;   // what the purchase made, for the drop log once it is stored
    try {
        postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Outpost}, [&] {
            left = stored_.store_with_money(
                              postgres_inventory(), id,
                              {{copper, -static_cast<int64_t>(price), {aoc::storage::pg::MoneyReason::OutpostBuy}}},
                              [&] {
                                  if (pack) {
                                      const auto crate = grant_crate(*state, *outpost, units[0]->quality);
                                      after = crate.inventory;
                                      made_items = aoc::drop_log::items_of(crate.item);
                                      bought = fmt::format("{} ({}, quality {}) onto the back, crate {}", outpost->crate_name,
                                                           units[0]->name, units[0]->quality,
                                                           crate.item.crate ? crate.item.crate->crate_guid : "");
                                  } else {
                                      std::vector<aoc::items::EquipmentService::CraftOutput> outputs;
                                      for (const auto* rarity : units) {
                                          aoc::items::EquipmentService::CraftOutput output;
                                          output.item_id = outpost->certificate;
                                          output.quality = rarity->quality;
                                          output.origin = aoc::items::CrateOrigin{"", outpost->node};
                                          outputs.push_back(output);
                                      }
                                      const auto crafted = equipment_service().craft_items(id, state->identity.class_name, kBackpackStorage.capacity, {},
                                                                                           outputs, &GameServer::random_item_instance_id,
                                                                                           fdatetime_now_ticks());
                                      after = crafted.inventory;
                                      made_items = aoc::drop_log::items_of(crafted.made);
                                      bought = fmt::format("{} x{} into the backpack", outpost->certificate_name, units.size());
                                  }
                              },
                              [&](aoc::storage::pg::Session& session) {
                                  if (credited > 0)
                                      treasury = aoc::storage::pg::NodePlotStore::credit_copper(
                                          session, node, credited,
                                          {aoc::storage::pg::MoneyReason::VendorTax, aoc::storage::pg::PartyKind::Character, id});
                              })
                       .front();
        });
    } catch (const std::exception& ex) {
        // Neither the goods nor the coin were stored.
        const auto* database = dynamic_cast<const aoc::storage::pg::DatabaseError*>(&ex);
        const bool poor = database && database->is(aoc::storage::pg::kInsufficientFunds);
        spdlog::error("[Trade] Handing {} their purchase at {} failed, nothing was stored: {}", who,
                      outpost->display_name, ex.what());
        if (poor)
            send_trade_callout(cs, client_key, "Not enough copper: it costs " + money_text(price) + ".");
        else
            send_trade_callout(cs, client_key, "The trader could not hand it over.");
        return;
    }
    if (credited > 0) node_plots_->adopt_copper(node, treasury);
    if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Outpost, id, outpost->display_name, outpost->display_name, std::move(made_items));
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, after);
    // Retail's order (Bonfire pkt690-696): the cost in the Money tier, the
    // Adds with their toasts, the wallet.
    const bool called = send_controller_rpc(cs, addr, client_key, emit::VendorCodec::kClientShowCurrencyCallout,
                                            emit::VendorCodec::currency_callout_parameters(
                                                money_tier, -static_cast<int64_t>(price)))
                            .has_value();
    // A packed purchase is a crate's Add onto the back, which the Drop Crate button goes around after the 266 (INFERRED from the node pack and the pickup: no trader's purchase of a crate is captured; the
    // certificates of an unpacked one are no crate's Add). Asked once, stored nowhere.
    const auto send_adds = [&] { return send_trade_storage_events(cs, addr, client_key, *state, before, after); };
    if (!(pack ? bracket_crate_add(cs, addr, client_key, id, send_adds).added : send_adds()))
        cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
    if (const auto now = character_states_.snapshot(client_key)) replicate_wallet(cs, addr, client_key, *now);
    spdlog::info("[Trade] {} buys at {}: {} for {}, {} left{}{}", who, outpost->display_name, bought,
                 money_text(price), money_text(left),
                 credited > 0 ? fmt::format(" ({} to the treasury of {})", credited, outpost->display_name) : std::string{},
                 called ? "" : " (the 266 callout could not be sent)");
    if (pack) sync_trader_sell_crate(cs, client_key, trader_back_of(after));
}


/// The trade's GM commands (docs/chat-commands.md): `!money` shows or sets
/// the copper in the wallet, `!givecrate` puts an outpost's crate on the
/// back without buying it -- to try the mule (M3) and the sale (M4) --,
/// `!takecrate` takes it off again, `!saddlebags` says what the mules carry,
/// and `!trade` what each crate would pay where.
void GameServer::add_trade_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key,
                        const std::string& id) {
    table.add({"!money", "[copper]", "shows or sets the copper in the wallet (10000 is 1 gold)",
               [this, &cs, client_key, id](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const uint64_t copper = copper_currency();
                   const auto state = character_states_.find(id);
                   if (!state) return in.reply("Character is no longer in the world");
                   const auto held = state->currencies.contains(copper) ? state->currencies.at(copper) : 0;
                   if (in.empty()) return in.reply("Your wallet holds " + money_text(held));
                   const auto amount = in.number(0);
                   if (in.size() != 1 || !amount) return in.reply("Usage: !money [copper] -- 10000 is 1 gold");
                   if (!stored_.wallet_restored(id))
                       return in.reply("Your stored wallet was not read this session; it is not written over");
                   // The difference to what the wallet holds, as one economy.adjust; the character takes the stored
                   // balance after the commit (a debit past the stored balance cannot happen: the amount is >= 0).
                   if (*amount > static_cast<uint64_t>(INT64_MAX) ||
                       !stored_.adjust_copper(id, static_cast<int64_t>(*amount) - static_cast<int64_t>(held),
                                              {aoc::storage::pg::MoneyReason::GmSet, aoc::storage::pg::PartyKind::System, {}, id}))
                       return in.reply("Your wallet could not be changed");
                   if (const auto after = character_states_.find(id)) replicate_wallet(cs, cs.addr, client_key, *after);
                   spdlog::info("[Trade] {} sets their wallet to {} (was {})", state->identity.name,
                                money_text(*amount), money_text(held));
                   in.reply("Your wallet holds " + money_text(*amount) + " (was " + money_text(held) + ")");
               }});
    // The outposts by the word a game master names each by:
    // "avens|briarmoor|bonfire|hammerrest".
    const std::string outposts = trade_catalog().outpost_words("|");
    table.add({"!givecrate", "<" + outposts + "> [rarity 1-6|name] | <construction crate kind>",
               "puts an outpost's crate, or a construction crate (mining, lumberjacking, ...), on your back",
               [this, &cs, client_key, id, outposts](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto& catalog = trade_catalog();
                   if (in.empty() || catalog.empty() || catalog.rarities().empty())
                       return in.reply(catalog.empty() ? std::string("No trade routes are loaded")
                                                       : "Usage: !givecrate <" + outposts + "> [rarity 1-6|name]");
                   // A trailing rarity: its number or a word of its name.
                   const aoc::world::TradeRarity* rarity = &catalog.rarities().front();
                   size_t words = in.size();
                   if (in.size() > 1) {
                       const auto& last = in.arguments.back();
                       const aoc::world::TradeRarity* named = nullptr;
                       if (const auto number = in.number(in.size() - 1))
                           named = *number >= 1 && *number <= catalog.rarities().size()
                                       ? &catalog.rarities()[*number - 1] : nullptr;
                       else
                           for (const auto& candidate : catalog.rarities()) {
                               std::string name = candidate.name, word = last;
                               for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                               for (auto& c : word) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                               if (name.size() >= word.size() &&
                                   name.compare(name.size() - word.size(), word.size(), word) == 0)
                                   named = &candidate;
                           }
                       if (named) { rarity = named; --words; }
                       else if (in.number(in.size() - 1))
                           return in.reply("A rarity is 1 to " + std::to_string(catalog.rarities().size()));
                   }
                   const auto* outpost = catalog.outpost_named(in.join(0, words));
                   const auto state = character_states_.find(id);
                   if (!state) return in.reply("Character is no longer in the world");
                   const auto inventory = inventory_repository().load(id);
                   if (inventory && inventory->equipment.contains(aoc::items::EquipSlot::CargoHold))
                       return in.reply("Only one crate may be carried: take the one on your back off first");
                   if (!outpost) {
                       // Not an outpost: a construction crate by its kind ("lumberjacking" names "Lumberjacking
                       // Construction Supplies"), packed onto the back at quality 0 as a Crate Packing station
                       // packs one -- for delivering to a scaffold without the packing round trip.
                       const auto kind = in.join(0, in.size());
                       auto display = kind;
                       if (!display.empty()) display[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(display[0])));
                       const auto matches = design_catalogs().definitions.find_by_display_name(display + " Construction Supplies");
                       if (matches.size() != 1)
                           return in.reply("No outpost or construction crate \"" + kind + "\": " +
                                           catalog.outpost_words(", ", " or ") +
                                           ", or a crate kind such as mining, lumberjacking, metalworking, tanning");
                       aoc::items::EquipmentService::SlotGrant grant;
                       try {
                           grant = postgres_inventory().with_reason({aoc::storage::pg::ItemReason::GmGive, id}, [&] {
                               return equipment_service().grant_equipped(
                                   id, state->identity.class_name, kBackpackStorage.capacity, matches[0],
                                   aoc::items::EquipSlot::CargoHold, 0, aoc::items::CrateOrigin{random_item_instance_id(), 0},
                                   &GameServer::random_item_instance_id, fdatetime_now_ticks());
                           });
                       } catch (const std::exception& ex) {
                           return in.reply(std::string("The crate could not go onto your back: ") + ex.what());
                       }
                       aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(
                           id, grant.inventory);
                       if (!send_trade_storage_events(cs, cs.addr, client_key, *state, grant.before, grant.inventory))
                           cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
                       if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Gm, id, "!givecrate", kind, {{matches[0], 1, 0, -1}});
                       spdlog::info("[Trade] {} is given {} on the back (!givecrate)", state->identity.name,
                                    item_display_name(matches[0]));
                       sync_trader_sell_crate(cs, client_key, trader_back_of(grant.inventory));
                       return in.reply(item_display_name(matches[0]) + " on your back");
                   }
                   // Stored, then the equipment sync (the crate in the appearance list, its MoveSpeedMult -0.5 on the
                   // sheet, which the next heartbeat replicates); the Add is sent below.
                   const auto crate = postgres_inventory().with_reason({aoc::storage::pg::ItemReason::GmGive, id}, [&] {
                       return grant_crate(*state, *outpost, rarity->quality);
                   });
                   aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(
                       id, crate.inventory);
                   if (!send_trade_storage_events(cs, cs.addr, client_key, *state, crate.before, crate.inventory))
                       cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
                   if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Gm, id, "!givecrate", outpost->display_name, aoc::drop_log::items_of(crate.item));
                   spdlog::info("[Trade] {} is given {} ({}, quality {}) from {}, crate {}", state->identity.name,
                                outpost->crate_name, rarity->name, rarity->quality, outpost->display_name,
                                crate.item.crate ? crate.item.crate->crate_guid : "");
                   sync_trader_sell_crate(cs, client_key, trader_back_of(crate.inventory));
                   in.reply(outpost->crate_name + " (" + rarity->name + ", quality " + std::to_string(rarity->quality) +
                            ") on your back, from " + outpost->display_name);
               }});
    // Until the mule (M3) and the sale (M4) take a crate off the back, a game
    // master's way to: a 236 Remove from slot 53 with no toast, the shape of
    // retail's load onto a mule (captured_trade_crate_remove_saddle1_pkt49).
    table.add({"!takecrate", "", "takes the crate off your back (it is gone)",
               [this, &cs, client_key, id](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto inventory = inventory_repository().load(id);
                   if (!inventory || !inventory->equipment.contains(aoc::items::EquipSlot::CargoHold))
                       return in.reply("No crate is on your back");
                   const auto& crate = inventory->equipment.at(aoc::items::EquipSlot::CargoHold);
                   const auto state = character_states_.find(id);
                   if (!state) return in.reply("Character is no longer in the world");
                   const auto after = postgres_inventory().with_reason({aoc::storage::pg::ItemReason::GmTake, id}, [&] {
                       return equipment_service().remove_item(id, state->identity.class_name,
                                                              kBackpackStorage.capacity, crate.id);
                   });
                   aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, after);
                   if (!send_storage_change(cs, cs.addr, client_key, *inventory, after, "", "Trade"))
                       cs.equipment_restore_sent = false;
                   spdlog::info("[Trade] {} has the crate taken off their back (!takecrate)", state->identity.name);
                   sync_trader_sell_crate(cs, client_key, trader_back_of(after));
                   in.reply("The crate is off your back");
               }});
    // Which shape the trader's InteractableComponent goes out in
    // (docs/trading.md "No prompt: IC variants"): shown, or set for the
    // whole server until config/trade.json's `vendor_ic_variant` changes
    // again; either way this connection's traders are let go and opened
    // again in it -- all of them when one is named, those opened in another
    // variant when none is -- so it shows without a relog.
    table.add({"!tradeic", "[retail|carcass|retail_unlisted|single|m1_icons|m1]",
               "shows or sets the trader's IC variant and opens your traders again in it",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto before = trader_ic_variant();
                   if (in.size() > 1) return in.reply("Usage: !tradeic [variant] -- in the order to try: retail, "
                                                      "carcass, retail_unlisted, single, m1_icons (m1: M1's own)");
                   if (!in.empty()) {
                       const auto named = aoc::world::trader_ic_variant_named(in.arguments[0]);
                       if (!named)
                           return in.reply("No IC variant \"" + in.arguments[0] + "\": retail, carcass, "
                                           "retail_unlisted, single, m1_icons or m1");
                       trader_ic_override_ = *named;
                   }
                   const auto variant = trader_ic_variant();
                   const auto reopened = reopen_trader_views(cs, client_key, in.empty());
                   const auto state = character_states_.snapshot(client_key);
                   spdlog::info("[Trade] {} {} the trader's IC variant: {}{} ({} trader view(s) let go to open again)",
                                state ? state->identity.name : client_key, in.empty() ? "asks for" : "sets",
                                aoc::world::trader_ic_variant_name(variant),
                                variant == before ? "" : fmt::format(" (was {})",
                                                                     aoc::world::trader_ic_variant_name(before)),
                                reopened);
                   std::string order;
                   for (const auto each : aoc::world::kTraderIcVariants)
                       order += (order.empty() ? "" : ", ") + std::string(aoc::world::trader_ic_variant_name(each));
                   in.reply("Trader IC variant: " + std::string(aoc::world::trader_ic_variant_name(variant)) + " -- " +
                            std::string(aoc::world::trader_ic_variant_summary(variant)) + ". " +
                            (reopened ? std::to_string(reopened) + " trader(s) open again in it in a moment."
                                      : std::string("No trader of yours to open again.")) +
                            " In order to try: " + order + ".");
               }});
    // What the crate mules carry, whether out or not (M3): the bags belong
    // to the mule item (CharacterPersistence::mule_cargo). And what becomes
    // of them when a mule despawns: on the ground where it stood, unless
    // config/trade.json's `mule_despawn_drops_crates` is off (crate_drop.inl).
    table.add({"!saddlebags", "", "shows what your crate mules carry in their saddle bags",
               [this, id](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (!stored_.mule_cargo_restored(id))
                       return in.reply("Your mules' saddle bags were not read this session");
                   std::string out;
                   for (const auto& mule : mount_catalog().all()) {
                       if (!mule.saddle_bags) continue;
                       const auto& cargo = stored_.mule_cargo(id, mule.item_id);
                       if (cargo.empty()) continue;
                       out += (out.empty() ? "" : "; ") + mule.display_name + ":";
                       for (size_t bag = 0; bag < cargo.bags.size(); ++bag)
                           out += " bag " + std::to_string(bag + 1) + " " +
                                  (cargo.bags[bag] ? item_display_name(cargo.bags[bag]->variant.item_id) : "empty");
                   }
                   in.reply((out.empty() ? std::string("Your crate mules carry nothing") : out) + " -- " +
                            (crate_drop_settings().mule_drops_crates
                                 ? "a mule that despawns lays its crates on the ground"
                                 : "a mule that despawns keeps its crates for the next summon"));
               }});
    // What a crate is worth where (M4, docs/trading.md 4.7): the crate on the
    // back and those in the mules' bags, the nearest trader's turn-ins, and
    // what each crate would pay at either outpost today, with the price's
    // arithmetic -- to set against the client's sell window.
    table.add({"!trade", "[turnins <count>]",
               "shows your crates and what each pays where; turnins sets the nearest trader's count for today",
               [this, &cs, id](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto& catalog = trade_catalog();
                   if (catalog.empty()) return in.reply("No trade routes are loaded");
                   std::optional<aoc::items::InventorySnapshot> inventory;
                   try {
                       inventory = inventory_repository().load(id);
                   } catch (const std::exception& ex) {
                       return in.reply(std::string("Your inventory could not be read: ") + ex.what());
                   }
                   // The nearest trader: "here".
                   const aoc::world::TradeOutpost* here = nullptr;
                   double nearest = 0;
                   for (const auto& [interactable, site] : trader_sites_) {
                       const auto distance = distance_to_trader(cs, site.actor.ObjectId);
                       if (distance && (!here || *distance < nearest)) {
                           here = catalog.outpost(site.outpost);
                           nearest = *distance;
                       }
                   }
                   const auto& settings = trade_settings();
                   const auto today = aoc::world::CommodityTurnIns::day_of(std::chrono::system_clock::now());
                   // `!trade turnins <count>`: today's turn-ins of the crate on
                   // the back at the nearest trader's node, set outright --
                   // retail's own AddCommodityTurnInOverride(NodeRecordName,
                   // CommodityRecordName, Quantity, DayOfWeek) cheat
                   // (client type layout) -- so the sell
                   // window shows what the client prices a count at, and the
                   // Clamp's reading can be told apart (docs/trading.md risk 7).
                   if (!in.empty()) {
                       const auto count = in.number(1);
                       if (in.size() != 2 || in.arguments[0] != "turnins" || !count)
                           return in.reply("Usage: !trade [turnins <count>]");
                       if (!inventory || !inventory->equipment.contains(aoc::items::EquipSlot::CargoHold))
                           return in.reply("Carry the crate whose turn-ins to set");
                       if (!here) return in.reply("No trader stands anywhere this server knows you to be near");
                       auto* turn_ins = commodity_turn_ins();
                       if (!turn_ins) return in.reply("The turn-ins could not be read");
                       const auto item = inventory->equipment.at(aoc::items::EquipSlot::CargoHold).variant.item_id;
                       try {
                           commodity_turn_in_store().set(here->node, today, item, *count);
                       } catch (const std::exception& ex) {
                           return in.reply(std::string("The count could not be stored: ") + ex.what());
                       }
                       turn_ins->set(here->node, today, item, *count);
                       const auto state = character_states_.find(id);
                       spdlog::info("[Trade] {} sets today's turn-ins of {} at {} to {} (!trade turnins)",
                                    state ? state->identity.name : id, item_display_name(item), here->display_name,
                                    *count);
                       return in.reply(fmt::format("Today's turn-ins of {} at {}: {}, {} over {} day(s); F on the "
                                                   "trader, Sell Crate, for the client's price",
                                                   item_display_name(item), here->display_name, *count,
                                                   turn_ins->over_days(here->node, item, today, settings.turn_in_days),
                                                   settings.turn_in_days));
                   }
                   // Every crate, and where it is.
                   std::vector<std::pair<std::string, aoc::items::ItemInstance>> crates;
                   if (inventory && inventory->equipment.contains(aoc::items::EquipSlot::CargoHold))
                       crates.emplace_back("On your back", inventory->equipment.at(aoc::items::EquipSlot::CargoHold));
                   if (stored_.mule_cargo_restored(id))
                       for (const auto& mule : mount_catalog().all()) {
                           if (!mule.saddle_bags) continue;
                           const auto& cargo = stored_.mule_cargo(id, mule.item_id);
                           for (size_t bag = 0; bag < cargo.bags.size(); ++bag)
                               if (cargo.bags[bag])
                                   crates.emplace_back("In saddle bag " + std::to_string(bag + 1) + " of " +
                                                           mule.display_name, *cargo.bags[bag]);
                       }
                   if (crates.empty()) in.reply("You carry no crate, on your back or in a crate mule's saddle bags");
                   for (const auto& [where, crate] : crates) {
                       const auto* origin = crate.crate ? catalog.outpost_by_node(crate.crate->node_purchased_from)
                                                        : nullptr;
                       const uint32_t quality = crate.creation ? crate.creation->quality : 0;
                       const auto* rarity = catalog.rarity_for_quality(quality);
                       in.reply(fmt::format("{}: {} ({}, quality {}), from {}{}", where,
                                            item_display_name(crate.variant.item_id),
                                            rarity ? rarity->name : "no rarity", quality,
                                            origin ? origin->display_name : std::string("no known outpost"),
                                            sellable_crate(crate) ? "" : " -- not a starter commodity crate"));
                   }
                   // What the nearest trader's node has taken in.
                   const auto* turn_ins = commodity_turn_ins();
                   if (!here) {
                       in.reply("No trader stands anywhere this server knows you to be near");
                   } else if (!turn_ins) {
                       in.reply("The " + here->display_name + " trader's turn-ins could not be read");
                   } else {
                       std::string counted;
                       for (const auto& [item, count] : turn_ins->at_node(here->node, today, settings.turn_in_days))
                           counted += (counted.empty() ? "" : ", ") + item_display_name(item) + " x" +
                                      std::to_string(count);
                       in.reply(fmt::format("The {} trader, {:.0f} m away, has taken in {} over {} day(s)",
                                            here->display_name, nearest / 100.0,
                                            counted.empty() ? std::string("no crate") : counted,
                                            settings.turn_in_days));
                   }
                   // What each crate would pay at either outpost.
                   for (const auto& [where, crate] : crates) {
                       if (!sellable_crate(crate)) continue;
                       for (const auto& outpost : catalog.outposts()) {
                           if (home_sale_refused(crate, outpost.node)) {
                               in.reply(fmt::format("{} at {}{}: not sold here -- it was packed here",
                                                    item_display_name(crate.variant.item_id), outpost.display_name,
                                                    &outpost == here ? " (here)" : ""));
                               continue;
                           }
                           std::string why;
                           const auto quote = quote_crate(crate, outpost, why);
                           in.reply(fmt::format("{} at {}{}: {}", item_display_name(crate.variant.item_id),
                                                outpost.display_name, &outpost == here ? " (here)" : "",
                                                quote ? money_text(quote->payout.paid) + " -- " + aoc::commodity_crates::describe(*quote)
                                                      : "not bought: " + why));
                       }
                   }
               }});
    // M6's: a certificate, or a recipe's certificate and commodities, to
    // pack a crate with at a station (crafting_stations.inl).
    add_station_commands(table, cs, client_key, id);
}


// ---- M3: a crate mule's saddle bags (docs/trading.md 4.5, 4.6) ----

/// An item's name for a log line or a reply: its design record's display
/// name, else its record name, else its id (aoc::net::shown_item_name, the one
/// implementation: StationCraft's refusals call it too).
std::string GameServer::item_display_name(uint64_t item_id) {
    return aoc::net::shown_item_name(design_catalogs().definitions, item_id);
}


/// Whether the instance `instance` is anywhere in `inventory`.
bool GameServer::owns_instance(const aoc::items::InventorySnapshot& inventory, const std::string& instance) {
    for (const auto& [slot, item] : inventory.equipment)
        if (item.id == instance) return true;
    bool owned = false;
    inventory.for_each_carried([&](const aoc::items::ItemInstance& item) { owned = owned || item.id == instance; });
    return owned;
}


/// One mule's bags as they are: the stored copy (CharacterPersistence::mule_cargo). Null when the stored cargo was not
/// read this session -- a bag that failed to load is not an empty bag. A crate moves between the back and a bag in ONE
/// transaction (`load_saddle_bag`, `unload_saddle_bag`) and item.instances refuses an instance in both tables at
/// commit (docs/persistence.md "One place per item"), so the bags never hold what the inventory holds as well: the
/// healing this function once did for a server stopped between the two old steps is gone, and migration 31 settles
/// such a leftover once, in the database.
aoc::items::MuleCargo* GameServer::read_mule_cargo(const std::string& id, uint64_t mule) {
    if (!stored_.mule_cargo_restored(id)) return nullptr;
    return &stored_.mule_cargo(id, mule);
}


/// A crate mule's MuleStorageState for its summon open (MountLinkCodec::
/// mount_summoning): Half or Full with a crate in its bags. Unset when they
/// hold none or cannot be read, and the open is then every other mount's.
std::optional<uint8_t> GameServer::summoned_mule_storage(const aoc::world::CharacterSnapshot& state, uint64_t mule) {
    const auto* cargo = read_mule_cargo(state.identity.id, mule);
    if (!cargo) {
        spdlog::warn("[Trade] The saddle bags of {}'s mule {:#x} were not read this session; it comes out empty",
                     state.identity.name, mule);
        return std::nullopt;
    }
    if (cargo->empty()) return std::nullopt;
    return aoc::protocol::emit::SaddleBagCodec::storage_state(cargo->loaded());
}


/// One reliable bunch on a mount's channel that carries an export section:
/// NpcEmitter::write_bunch_header's, with bHasPackageMapExports set, at the
/// channel's next sequence, as `send_on_mount_channel` sends a block -- and
/// kept for resending as it keeps one (docs/mounts.md, "Resent").
bool GameServer::send_on_mount_channel_with_exports(ClientState& cs, const std::string& client_key, uint32_t channel,
                                        const aoc::protocol::emit::BunchWriter& payload) {
    const uint32_t sequence = aoc::net::NpcEmitter::first_open_sequence(reliable_sequence_sent(cs, channel));
    aoc::protocol::emit::BunchWriter bunch;
    bunch.write_bit(0);  // bControl
    bunch.write_bit(0);  // bIsReplicationPaused
    bunch.write_bit(1);  // bReliable
    bunch.write_sip(channel);
    bunch.write_bit(1);  // bHasPackageMapExports
    bunch.write_bit(0);  // bHasMustBeMappedGUIDs
    bunch.write_bit(0);  // bPartial
    bunch.write_serialize_int(sequence, 1024);
    bunch.write_bit(1);  // ChName.bIsHardcoded
    bunch.write_sip(aoc::net::NpcEmitter::kNameActor);
    bunch.write_serialize_int(static_cast<uint32_t>(payload.bit_pos()), ue5::kBunchDataBitsMax);
    bunch.write_bit_range(payload.data(), 0, payload.bit_pos());
    const auto sent = send_bunch_packet_locked(cs, client_key, cs.addr, bunch.data(), bunch.bit_pos());
    if (!sent) return false;
    remember_reliable(cs, client_key, *sent, channel, bunch.data(), bunch.bit_pos());
    return true;
}


/// A crate mule's saddle bags, bound right after its open (docs/trading.md
/// 4.5; net/npc/saddle_bag_parts.h says why not in it): one bunch a bag on
/// the mule's channel, the bag's mesh and interactable exported by retail's
/// names under the mule and bound, the interactable open to the owner alone
/// (SaddleBagCodec::interaction, retail's own 3445 bits). False when a bunch
/// could not be sent: the bags stay unbound, and a 78 on the mule rides.
bool GameServer::send_saddle_bags(ClientState& cs, const std::string& client_key, ClientState::ActiveMount& mount,
                      std::optional<uint8_t> storage) {
    std::array<size_t, aoc::net::SaddleBagParts::kBags> bits{};
    for (int bag = 0; bag < aoc::net::SaddleBagParts::kBags; ++bag) {
        const auto payload = aoc::net::SaddleBagParts::payload(mount.actor, bag, mount.owner);
        bits[static_cast<size_t>(bag)] = payload.bit_pos();
        if (!send_on_mount_channel_with_exports(cs, client_key, mount.channel, payload)) {
            spdlog::warn("[Trade] Saddle bag {} of {} could not be sent; its bags are not bound", bag + 1, mount.name);
            return false;
        }
    }
    mount.saddle_bags = true;
    mount.saddle_bag_uses = {};
    using aoc::protocol::emit::SaddleBagCodec;
    spdlog::info("[Trade] {} has its saddle bags bound on channel {} ({} and {} bits after the open), {}", mount.name,
                 mount.channel, bits[0], bits[1],
                 !storage ? "both empty"
                          : *storage == SaddleBagCodec::kFull ? "both loaded (MuleStorageState Full in the open)"
                                                              : "one loaded (MuleStorageState Half in the open)");
    return true;
}


/// What the client is told when a saddle bag is used, on the mule's own
/// channel in retail's order (SADDLE1 pkt49, fish pkt310): the mule's
/// MuleStorageState when `storage` says it changed, then the bag's
/// InputEffectStatuses -- its "Place Crate" input used once more, the count
/// in the status word, and the player's pawn with it the first time
/// (SaddleBagCodec). Every use gets the status, a refusal too (fish pkt531,
/// metalworking pkt1986).
bool GameServer::send_saddle_bag_used(ClientState& cs, const std::string& client_key, ClientState::ActiveMount& mount, int bag,
                          std::optional<uint8_t> storage) {
    namespace emit = aoc::protocol::emit;
    const auto uses = ++mount.saddle_bag_uses[static_cast<size_t>(bag)];
    std::optional<emit::FIntrepidNetworkGUID> player;
    if (uses == 1) {
        const auto pawn = pawn_reference(client_key);
        player = emit::FIntrepidNetworkGUID{pawn.object_id, pawn.server_id, pawn.randomizer};
    }
    emit::BunchWriter blocks;
    if (storage && has_mount_component(mount)) {
        const auto state = emit::SaddleBagCodec::storage_block(mount_part(mount.actor, kMountComponent), *storage);
        blocks.write_bit_range(state.data(), 0, state.bit_pos());
        mount.mule_storage = *storage;
    }
    const auto status = emit::SaddleBagCodec::input_effect_block(
        aoc::net::SaddleBagParts::interactable(mount.actor, bag), emit::SaddleBagCodec::kPlaceCrateInput,
        emit::SaddleBagCodec::effect_status(uses), player);
    blocks.write_bit_range(status.data(), 0, status.bit_pos());
    if (send_on_mount_channel(cs, client_key, mount.channel, blocks)) {
        if (storage) set_mount_speed(cs, client_key, mount, mount_speed(mount));
        return true;
    }
    spdlog::warn("[Trade] Saddle bag {} of {}: its status could not be sent", bag + 1, mount.name);
    return false;
}


/// Says no at a saddle bag, as retail does: the callout -- "Storage is
/// Empty" (fish pkt529) and "Storage is Full" (metalworking pkt1986) are
/// retail's own words -- and the bag's status, nothing else.
void GameServer::refuse_at_saddle_bag(ClientState& cs, const std::string& client_key, const std::string& who,
                          ClientState::ActiveMount& mount, int bag, const std::string& callout, const std::string& why) {
    const bool shown = send_trade_callout(cs, client_key, callout);
    send_saddle_bag_used(cs, client_key, mount, bag, std::nullopt);
    spdlog::info("[Trade] {} at saddle bag {} of {}: {} -- \"{}\"{}", who, bag + 1, mount.name, why, callout,
                 shown ? "" : " (the callout could not be sent)");
}


/// F on one of the player's own crate mule's saddle bags, its "Place Crate"
/// (docs/trading.md 4.6; `interact_own_mount` sends it here). What it does is
/// net::decide_mule_interaction's, from what the back and the bags hold: the
/// crate on the back into this bag, this bag's crate onto the back, or
/// retail's refusal. Always answered: the 78 named the player's own mule.
void GameServer::use_saddle_bag(ClientState& cs, const std::string& client_key, int bag, std::optional<uint16_t> zone_id) {
    if (!cs.active_mount) return;
    auto& mount = *cs.active_mount;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    const std::string who = state->identity.name;
    if (refused_while_dead(cs, client_key, "use a saddle bag")) return;
    if (mount.dissolving_until) {
        spdlog::info("[Trade] {} uses saddle bag {} of {}, which is dismissed and on its way; ignored", who, bag + 1,
                     mount.name);
        return;
    }
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(state->identity.id);
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] Inventory of {} not read at saddle bag {} of {}: {}", who, bag + 1, mount.name, ex.what());
        return;
    }
    if (!inventory) {
        spdlog::warn("[Trade] {} has no stored inventory; saddle bag {} of {} not used", who, bag + 1, mount.name);
        return;
    }
    auto* cargo = read_mule_cargo(state->identity.id, mount.item_id);
    if (!cargo) {
        refuse_at_saddle_bag(cs, client_key, who, mount, bag, "Your mule's saddle bags could not be read.",
                             "its stored cargo was not read this session");
        return;
    }
    const bool carrying = inventory->equipment.contains(aoc::items::EquipSlot::CargoHold);
    const auto decision = aoc::net::decide_mule_interaction(
        zone_id, bag == 0 ? aoc::net::MountPart::SaddleBag1 : aoc::net::MountPart::SaddleBag2, carrying,
        cargo->loaded_bags(), mount.ridden);
    switch (decision.action) {
    case aoc::net::MuleAction::Load:
        load_saddle_bag(cs, client_key, *state, mount, bag, *inventory, *cargo);
        return;
    case aoc::net::MuleAction::Unload:
        unload_saddle_bag(cs, client_key, *state, mount, bag, *cargo);
        return;
    case aoc::net::MuleAction::Empty:
        refuse_at_saddle_bag(cs, client_key, who, mount, bag, "Storage is Empty",
                             "the bag is empty and no crate is on the back");
        return;
    case aoc::net::MuleAction::Full:
        refuse_at_saddle_bag(cs, client_key, who, mount, bag, "Storage is Full",
                             "a crate is on the back and the bag holds one already");
        return;
    default:
        spdlog::info("[Trade] {} uses saddle bag {} of {} in zone {}{}; ignored", who, bag + 1, mount.name,
                     zone_id ? std::to_string(*zone_id) : std::string("(none)"),
                     mount.ridden ? " from the saddle" : ", an input a bag does not have");
    }
}


/// The crate on the back into saddle bag `bag`, retail's load (SADDLE1
/// pkt39-51): the crate off the back -- a 236 Remove from slot 53 with no
/// toast -- and the bag stored in ONE transaction (`store_mule_cargo_with_goods`:
/// the bag is the inventory save's companion, so the crate is never in both
/// tables nor in neither), then the equipment sync, which takes
/// it off the appearance list and its MoveSpeedMult off the sheet (the
/// heartbeat replicates both); then MuleStorageState and the bag's status.
void GameServer::load_saddle_bag(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                     ClientState::ActiveMount& mount, int bag, const aoc::items::InventorySnapshot& inventory,
                     aoc::items::MuleCargo& cargo) {
    const std::string& id = state.identity.id;
    const std::string& who = state.identity.name;
    const auto crate = inventory.equipment.at(aoc::items::EquipSlot::CargoHold);
    auto next = cargo;
    next.bags[static_cast<size_t>(bag)] = crate;
    aoc::items::InventorySnapshot after;
    try {
        if (!stored_.store_mule_cargo_with_goods(postgres_inventory(), id, mount.item_id, next, [&] {
                postgres_inventory().with_reason({aoc::storage::pg::ItemReason::MuleLoad}, [&] {
                    after = equipment_service().remove_item(id, state.identity.class_name, kBackpackStorage.capacity,
                                                            crate.id);
                });
            })) {
            refuse_at_saddle_bag(cs, client_key, who, mount, bag, "The saddle bag could not be packed.",
                                 "the mule's cargo was not read this session");
            return;
        }
    } catch (const std::exception& ex) {
        spdlog::error("[Trade] {}'s crate could not go into saddle bag {} of {}, nothing was stored: {}", who, bag + 1,
                      mount.name, ex.what());
        send_trade_callout(cs, client_key, "The crate could not be put in the saddle bag.");
        return;
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, after);
    // Retail's order: the Remove on the controller, then the mule's channel.
    if (!send_storage_change(cs, cs.addr, client_key, inventory, after, "", "Trade"))
        cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
    const auto storage = aoc::protocol::emit::SaddleBagCodec::storage_state(cargo.loaded());
    send_saddle_bag_used(cs, client_key, mount, bag, storage);
    spdlog::info("[Trade] {} puts {} (quality {}, crate {}) in saddle bag {} of {}: {} of 2 bags loaded "
                 "(MuleStorageState {}), the back free again", who, item_display_name(crate.variant.item_id),
                 crate.creation ? crate.creation->quality : 0, crate.crate ? crate.crate->crate_guid : "", bag + 1,
                 mount.name, cargo.loaded(), storage);
    sync_trader_sell_crate(cs, client_key, trader_back_of(after));
}


/// Saddle bag `bag`'s crate onto the back, retail's unload (fish pkt304-310):
/// the same instance into slot 53 and the bag stored empty in ONE transaction
/// (`store_mule_cargo_with_goods`), then the 236
/// Add with its "Acquired" toast, the equipment sync (on the back, half
/// speed), then MuleStorageState and the bag's status.
void GameServer::unload_saddle_bag(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                       ClientState::ActiveMount& mount, int bag, aoc::items::MuleCargo& cargo) {
    const std::string& id = state.identity.id;
    const std::string& who = state.identity.name;
    const auto crate = *cargo.bags[static_cast<size_t>(bag)];
    auto next = cargo;
    next.bags[static_cast<size_t>(bag)].reset();
    aoc::items::EquipmentService::SlotGrant grant;
    try {
        if (!stored_.store_mule_cargo_with_goods(postgres_inventory(), id, mount.item_id, next, [&] {
                postgres_inventory().with_reason({aoc::storage::pg::ItemReason::MuleUnload}, [&] {
                    grant = equipment_service().place_equipped(id, state.identity.class_name, kBackpackStorage.capacity,
                                                               crate, aoc::items::EquipSlot::CargoHold);
                });
            })) {
            refuse_at_saddle_bag(cs, client_key, who, mount, bag, "The crate could not be taken out.",
                                 "the mule's cargo was not read this session");
            return;
        }
    } catch (const std::exception& ex) {
        refuse_at_saddle_bag(cs, client_key, who, mount, bag, "The crate could not be taken out.",
                             std::string("the back refused it or the bag could not be stored, nothing was: ") + ex.what());
        return;
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, grant.inventory);
    // A crate taken out of a container sends no Drop Crate 213: KT pkt791 (probe P4, docs/trading.md "The Drop Crate button").
    if (!send_trade_storage_events(cs, cs.addr, client_key, state, grant.before, grant.inventory))
        cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
    const auto storage = aoc::protocol::emit::SaddleBagCodec::storage_state(cargo.loaded());
    send_saddle_bag_used(cs, client_key, mount, bag, storage);
    spdlog::info("[Trade] {} takes {} (quality {}, crate {}) out of saddle bag {} of {}: {} of 2 bags loaded "
                 "(MuleStorageState {}), the crate on the back", who, item_display_name(crate.variant.item_id),
                 crate.creation ? crate.creation->quality : 0, crate.crate ? crate.crate->crate_guid : "", bag + 1,
                 mount.name, cargo.loaded(), storage);
    sync_trader_sell_crate(cs, client_key, trader_back_of(grant.inventory));
}


// ---- M4: selling a crate (docs/trading.md 4.7, section 5) ----


aoc::storage::pg::CommodityTurnInStore& GameServer::commodity_turn_in_store() {
    if (!commodity_turn_in_store_) commodity_turn_in_store_.emplace(config_.require_database());
    return *commodity_turn_in_store_;
}


/// The crates each node has taken in (world/commodity_turn_ins.h): migration
/// 42's counts of the last year -- the longest window config/trade.json
/// allows -- read at the first price asked for, then kept here and written
/// through. Null while the store cannot be read; the next ask tries again,
/// and no crate is priced meanwhile.
aoc::world::CommodityTurnIns* GameServer::commodity_turn_ins() {
    if (commodity_turn_ins_) return &*commodity_turn_ins_;
    const auto today = aoc::world::CommodityTurnIns::day_of(std::chrono::system_clock::now());
    aoc::world::CommodityTurnIns read;
    try {
        const auto rows = commodity_turn_in_store().load(read, today - 365);
        spdlog::info("[Trade] {} turn-in count(s) of the last year read (commodity_turn_ins)", rows);
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] The nodes' crate turn-ins could not be read: {}", ex.what());
        return nullptr;
    }
    commodity_turn_ins_ = std::move(read);
    return &*commodity_turn_ins_;
}


/// Whether `item` is a crate "Sell Crate" takes: its design record carries
/// the tag the input's own predicate asks the CargoHold for
/// (Item.Crate.Commodity.Starter, TradeVendor::sell_crate_tag).
bool GameServer::sellable_crate(const aoc::items::ItemInstance& item) { return sellable_item(item.variant.item_id); }

bool GameServer::sellable_item(uint64_t item_id) {
    try {
        const auto& tags = design_catalogs().definitions.at(item_id).item_type_tags;
        return std::find(tags.begin(), tags.end(), trade_catalog().vendor().sell_crate_tag) != tags.end();
    } catch (const std::exception&) {
        return false;
    }
}


/// Prices one crate sold at the city node `at_node` today (docs/trading.md section 5, world/trade_payout.h crate_payout):
/// the crate is the server's own ItemInstance, the node's turn-ins of that crate over config/trade.json's days are the
/// server's count, the rest is design data. Nothing, with `why`, when it cannot be priced (see price_crate), or the
/// turn-ins are unread.
std::optional<GameServer::CrateQuote> GameServer::price_crate(const aoc::items::ItemInstance& crate, uint64_t at_node, std::string& why) {
    const auto& settings = trade_settings();
    const std::vector<std::string>* tags = nullptr;
    try {
        tags = &design_catalogs().definitions.at(crate.variant.item_id).item_type_tags;
    } catch (const std::exception&) {
        why = item_display_name(crate.variant.item_id) + " is no item of the design data";
        return std::nullopt;
    }
    const auto facts = aoc::commodity_crates::crate_facts(crate, *tags);
    const auto* turn_ins = commodity_turn_ins();
    if (!turn_ins) {
        why = "the node's turn-ins could not be read";
        return std::nullopt;
    }
    const auto today = aoc::world::CommodityTurnIns::day_of(std::chrono::system_clock::now());
    const auto raw_count = turn_ins->over_days(at_node, crate.variant.item_id, today, settings.turn_in_days);
    const auto count = aoc::live_rates::scaled_turn_ins(raw_count);
    const aoc::commodity_crates::CratePriceInputs inputs{commodity_crates(),
                                                         catalogs_.city_nodes(config_.design_directory), trade_catalog(),
                                                         settings.payout_reading};
    return aoc::commodity_crates::price_crate(inputs, facts, at_node, count, why);
}


/// A starter crate sold at `at`: price_crate at the outpost's node.
std::optional<GameServer::CrateQuote> GameServer::quote_crate(const aoc::items::ItemInstance& crate, const aoc::world::TradeOutpost& at,
                                      std::string& why) {
    return price_crate(crate, at.node, why);
}


/// The nodes the sell window's CommodityCostsPerNode lists, each with no
/// cost, as config/trade.json names them: retail's 26
/// (VendorCodec::kRetailSaleNodes), none, the outposts, or both.
std::vector<aoc::protocol::emit::VendorCodec::NodeCosts> GameServer::sell_window_nodes() {
    using aoc::world::SaleNodes;
    const auto listed = trade_settings().sell_window_nodes;
    std::vector<aoc::protocol::emit::VendorCodec::NodeCosts> nodes;
    if (listed == SaleNodes::Retail || listed == SaleNodes::RetailAndOutposts)
        for (const auto node : aoc::protocol::emit::VendorCodec::kRetailSaleNodes) nodes.push_back({node, {}});
    if (listed == SaleNodes::Outposts || listed == SaleNodes::RetailAndOutposts)
        for (const auto& outpost : trade_catalog().outposts()) nodes.push_back({outpost.node, {}});
    return nodes;
}


/// Says no to a sale, as a purchase is refused (`refuse_purchase`): the
/// callout and the log line with why, nothing else -- no 236, no 266, no
/// wallet.
void GameServer::refuse_sale(ClientState& cs, const std::string& client_key, const std::string& who, const std::string& callout,
                 const std::string& why) {
    const bool shown = send_trade_callout(cs, client_key, callout);
    spdlog::info("[Trade] {} is refused a sale: {} -- \"{}\"{}", who, why, callout,
                 shown ? "" : " (the callout could not be sent)");
}


/// 685 `ServerHandleVendorTransaction` (docs/trading.md 4.7): a repair, a sale to a Sportfishing Vendor's or a store's, or "Sell" in
/// the crate sell window this connection has open (`CrateSale::sell`, features/commodity_crates/net/crate_sale.h; the commit is
/// crate_sales.inl's). A 685 no vendor takes is refused as "The sale window is closed.".
void GameServer::handle_vendor_transaction(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    const std::string who = state->identity.name;
    const auto cart = emit::VendorCodec::read_transaction(data, data_len, pos, payload_bits);
    if (!cart) {
        spdlog::warn("[Trade] {} sent a vendor transaction (ServerHandleVendorTransaction, 685) of {} bits this server "
                     "cannot read; ignored", who, payload_bits);
        return;
    }
    // Repair at a vendor (net/durability_service.h, docs/durability.md "Repair"), ahead
    // of the fish crate sale below: that one takes any 685 naming its
    // VendorDef and refuses whatever is not a Sell ("The sale window is
    // closed."), and every VendorDef repairs.
    if (cart->operation == emit::VendorCodec::kRepair) {
        durability().repair_at_vendor(cs, client_key, *state, *cart);
        return;
    }
    // A fish crate sale open at a Sportfishing Vendor (sport_fishing.inl).
    if (sport_fishing_vendor_transaction(cs, addr, client_key, *state, *cart)) return;
    if (cart->operation != emit::VendorCodec::kSell) {
        spdlog::info("[Trade] {} asks VendorDef {:#x} for EVendorOperations {} on {} item(s), which this server does "
                     "not do; ignored", who, cart->vendor_def, cart->operation, cart->items.size());
        return;
    }
    // The slot lock of a trade (docs/player-trade.md:3352-3368): a sale whose cart names an item in the offer of the player's trade is refused whole, whichever vendor would take it. The cart
    // names its items by the words of their guids (VendorCodec::VendorTransaction). Not asked of a repair above: it moves no item, and the settle compares an offered instance's record,
    // quality and creation time, not its durability (features/player_trade/net/trade_settlement.h, "Checked of every item an offer names"). Nor of the fish crate sale above: it sells the
    // crate on the back, which no offer can name (Reason::Equipped in the same header).
    for (const auto& item : cart->items)
        if (trade_service_.offered(client_key, item)) {
            refuse_sale(cs, client_key, who, std::string(aoc::player_trade::kOfferedItemCalloutText),
                        fmt::format("the cart names {}, which is in the offer of its trade", emit::GuidHex::format(item)));
            return;
        }
    // The crate sale open here (a trader's, a node vendor's or a harbour's: its window's VendorDef is also its vendor's store's), unless the cart names another VendorDef than its window's; then a sale to a reagent or equipment
    // vendor's store (docs/trading.md "Vendors", vendors.inl); then the refusal.
    if (crate_sales_.sell(client_key, *cart)) return;
    if (sell_to_vendor(cs, addr, client_key, *state, *cart)) return;
    crate_sales_.refuse_closed(client_key, *cart);
}

