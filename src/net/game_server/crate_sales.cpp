// Out-of-line GameServer members split from crate_sales.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows

std::optional<GameServer::CrateSaleRelay::Player> GameServer::CrateSaleRelay::player(const std::string& key) {
    const auto state = server.character_states_.snapshot(key);
    if (!state) return std::nullopt;
    return Player{state->identity.id, state->identity.name, state->identity.class_name};
}

std::optional<aoc::items::InventorySnapshot> GameServer::CrateSaleRelay::inventory(
    const Player& player, const aoc::commodity_crates::SaleVendor& vendor) {
    try {
        return server.inventory_repository().load(player.id).value_or(aoc::items::InventorySnapshot{});
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] Inventory of {} not read for a crate sale at {}: {}", player.name, vendor.name, ex.what());
        return std::nullopt;
    }
}

std::optional<GameServer::CrateSaleRelay::Refusal> GameServer::CrateSaleRelay::may_sell(
    const Player& player, const aoc::commodity_crates::SaleVendor& vendor) {
    // The Guild Commodity Vendor takes a guild member only; the guilds' registry says who is one (docs/guilds.md "The Guild Commodity Vendor").
    const auto* buys = server.commodity_crates().vendor_for_icd(vendor.icd);
    if (!buys || !buys->members_only || server.in_guild(player.id)) return std::nullopt;
    return Refusal{buys->sell_fail_message, player.name + " is in no guild"};
}

std::string GameServer::CrateSaleRelay::no_crate_callout(const aoc::commodity_crates::SaleVendor& vendor) {
    // The Construction Crate Vendor's sell input says its own when nothing sellable is on the back (its ICD's FailMessage, retail's text).
    const auto* buys = server.commodity_crates().vendor_for_icd(vendor.icd);
    return buys && buys->chain ? buys->sell_fail_message : "You carry no crate to sell.";
}

std::optional<GameServer::CrateSaleRelay::Refusal> GameServer::CrateSaleRelay::refuses(
    const aoc::items::ItemInstance& crate, const aoc::commodity_crates::SaleVendor& vendor) {
    // The reads are the server's; whether the vendor takes the crate is crate_sale.h's `sale_refusal`.
    aoc::commodity_crates::SaleReads reads;
    reads.name = server.item_display_name(crate.variant.item_id);
    try {
        reads.tags = &server.design_catalogs().definitions.at(crate.variant.item_id).item_type_tags;
    } catch (const std::exception&) {   // no item of the design data: sale_refusal says so
    }
    reads.harbour_trade_open = server.harbour_settings().crate_trade.enabled;
    reads.home_sale_refused = server.home_sale_refused(crate, vendor.node);
    return aoc::commodity_crates::sale_refusal(server.commodity_crates(), vendor, crate, reads);
}

std::optional<aoc::commodity_crates::CratePrice> GameServer::CrateSaleRelay::price(
    const aoc::items::ItemInstance& crate, const aoc::commodity_crates::SaleVendor& vendor, std::string& why) {
    // The Construction Crate Vendor prices by the vendor sell chain (flat, no origin, distance or turn-in term); every other crate vendor by the equation.
    if (const auto* chain = server.commodity_crates().vendor_for_icd(vendor.icd); chain && chain->chain)
        return aoc::commodity_crates::price_chain_crate(*chain, crate.variant.item_id, why);
    return server.price_crate(crate, vendor.node, why);
}

GameServer::CrateSaleRelay::Window GameServer::CrateSaleRelay::window(const aoc::commodity_crates::SaleVendor& vendor) {
    // The starter trader's VendorDef is config/trade.json's choice (crate_sale.h's `sell_window_vendor_def`), asked of the outpost it stands at; `sale_window` decides the rest.
    const auto* outpost = server.trade_catalog().outpost_by_node(vendor.node);
    std::optional<uint64_t> trader_vendor_def;
    if (outpost)
        trader_vendor_def = aoc::commodity_crates::sell_window_vendor_def(server.trade_settings(), server.trade_catalog().vendor().vendor_def, *outpost);
    const auto spec = aoc::commodity_crates::sale_window(server.commodity_crates(), vendor, server.trade_catalog().vendor().interaction_def, trader_vendor_def);
    return Window{spec.vendor_def, spec.harbour_nodes ? server.harbour_sell_window_nodes() : server.sell_window_nodes()};
}

std::optional<double> GameServer::CrateSaleRelay::distance(const std::string& key, uint64_t actor) {
    const auto* cs = server.clients_.find(key);
    return cs ? server.distance_to_trader(*cs, actor) : std::nullopt;
}

double GameServer::CrateSaleRelay::reach_cm() {
    return server.anticheat_tuning_.reach.enabled ? server.anticheat_tuning_.reach.interact_cm : 1000.0;
}

bool GameServer::CrateSaleRelay::dead(const std::string& key) {
    auto* cs = server.clients_.find(key);
    return cs && server.refused_while_dead(*cs, key, "sell a crate");
}

bool GameServer::CrateSaleRelay::wallet_ready(const Player& player) { return server.stored_.wallet_restored(player.id); }

std::string GameServer::CrateSaleRelay::item_name(uint64_t item_id) { return server.item_display_name(item_id); }

void GameServer::CrateSaleRelay::refuse(const std::string& key, const Player& player, const Refusal& refusal) {
    if (auto* cs = server.clients_.find(key)) server.refuse_sale(*cs, key, player.name, refusal.callout, refusal.why);
}

void GameServer::CrateSaleRelay::suspect(const std::string& key, const std::string& detail) {
    aoc::anticheat::report(aoc::anticheat::Kind::sale, key, detail);
}

std::optional<size_t> GameServer::CrateSaleRelay::send_window(
    const std::string& key, const aoc::protocol::emit::VendorCodec::CrateSellWindow& window) {
    auto* cs = server.clients_.find(key);
    if (!cs) return std::nullopt;
    const auto parameters = aoc::protocol::emit::VendorCodec::crate_sell_window_parameters(window);
    if (!server.send_controller_rpc(*cs, cs->addr, key, aoc::protocol::emit::VendorCodec::kClientOpenCrateSellWindow, parameters))
        return std::nullopt;
    return parameters.bit_pos();
}

GameServer::CrateSaleRelay::Committed GameServer::CrateSaleRelay::commit(
    const std::string& key, const Player& player, const aoc::items::InventorySnapshot& before, const aoc::items::ItemInstance& crate,
    const aoc::commodity_crates::CratePrice& price, const aoc::commodity_crates::SaleVendor& vendor) {
    return server.commit_crate_sale(key, player, before, crate, price, vendor);
}


/// What a settlement's treasury is credited for a commodity crate sold at its vendor for `paid` units of `tier` (round 18 bug 5, "Town income missing":
/// docs/node-taxes.md "Treasury"): config/trade.json treasury_income's crate_sale_share of the TaxPercent its crate_sale_tax_tag entry has at `node`
/// (NodeTaxes::tag_tax: 0.5 untaxed, the mayor's rate once set; 0.5 with no tax table loaded), of the payout's copper (TreasuryIncome::copper_of: a
/// Node_Currency payout at its rate, an item payout -- Seals of Valor, Verdant Flux -- nothing), capped by what the treasury can still take. MINTED
/// beside the payout, never withheld from it: retail's captured sales paid the seller the whole price (docs/trading.md "Commodity crate sale price:
/// the rounding chain"). INFERRED: retail's ECoffersChangedReason names no crate sale, and the share is ours.
int64_t GameServer::crate_sale_treasury_cut(uint64_t node, uint64_t tier, uint64_t paid) {
    if (!node_plots_ || !node) return 0;
    const auto& income = treasury_income();
    const double tax_percent =
        node_taxes_ ? static_cast<double>(node_taxes_->tag_tax(static_cast<int64_t>(node), income.crate_sale_tax_tag).tax_percent) : 0.5;
    const int64_t cut = aoc::live_rates::scale_settlement_treasury_credit(
        income.crate_sale_cut(income.copper_of(tier, paid), tax_percent));
    return cut > 0 ? node_plots_->creditable(static_cast<int64_t>(node), cut) : 0;
}


/// The crate off the back, the payout and the node's turn-in count in ONE transaction (docs/persistence.md "Database functions", "Node writes", docs/anticheat.md
/// entry 11), whatever the tier pays in (`Payout::Kind`):
///   copper:   the inventory save carries economy.adjust(+payout) and the counter's upsert; a guild's tax on the payout (docs/guilds.md "The tax") rides the
///             same transaction and the purse is credited what is left of it;
///   currency: the same without the tax, in the tier's CurrencyDef (Node_Currency_Def);
///   items:    the crate is given up and the items granted by one inventory save (`craft_items`' given_up), the counter its companion -- the Seal of Valor
///             items of a guild crate, the Verdant Flux of a harbour's. A payout the bags cannot hold leaves the crate on the back: nothing was stored.
/// A commodity sale also credits the settlement's treasury its cut (crate_sale_treasury_cut) in that transaction, the count's companion in every tier.
/// The purse takes the stored balance, the turn-in memory the count, the treasury its stored copper and the sheet the new bags, only after the commit. Then the
/// 236 Remove of the crate with its toast (and the Adds of the items, retail's order, CoA SELL pkt308-309 and the guild sale's pkt590-595), the 266 in the tier,
/// the wallet for a purse.
aoc::commodity_crates::ICrateSaleSink::Committed GameServer::commit_crate_sale(const std::string& client_key, const aoc::commodity_crates::ICrateSaleSink::Player& player,
                                                                   const aoc::items::InventorySnapshot& before, const aoc::items::ItemInstance& crate,
                                                                   const aoc::commodity_crates::CratePrice& price,
                                                                   const aoc::commodity_crates::SaleVendor& vendor) {
    namespace emit = aoc::protocol::emit;
    using Committed = aoc::commodity_crates::ICrateSaleSink::Committed;
    using Kind = aoc::commodity_crates::Payout::Kind;
    auto* cs = clients_.find(client_key);
    const auto state = character_states_.snapshot(client_key);
    if (!cs || !state) return Committed{{}, {"The vendor could not take the crate.", "the connection is gone"}};
    const auto* payout = commodity_crates().payout(price.tier_id);
    if (!payout) return Committed{{}, {"The vendor cannot pay for the crate.", "no payout is known for the tier " + price.tier}};
    const std::string& id = player.id;
    const uint64_t paid = price.payout.paid;
    if (paid == 0 || paid > static_cast<uint64_t>(aoc::world::kMaxPayout))
        return Committed{{}, {"The vendor cannot price this crate.", "its payout is no amount a sale can pay"}};
    const auto today = aoc::world::CommodityTurnIns::day_of(std::chrono::system_clock::now());
    // A commodity sale counts as a turn-in at the vendor's node; the Construction Crate Vendor's (vendor sell chain) writes no counter.
    const bool counted = price.counts_as_turn_in();
    auto* turn_ins = counted ? commodity_turn_ins() : nullptr;  // read before the sale: a first read after it would count this crate twice
    // The settlement's cut of a commodity sale (round 18 bug 5): booked crate_sale on the node, naming the seller.
    const auto town = static_cast<int64_t>(vendor.node);
    const int64_t cut = counted ? crate_sale_treasury_cut(vendor.node, price.tier_id, paid) : 0;
    int64_t treasury = 0;
    const auto count = [&](aoc::storage::pg::Session& session) {
        if (counted) aoc::storage::pg::CommodityTurnInStore::add(session, vendor.node, today, crate.variant.item_id);
        if (cut > 0)
            treasury = aoc::storage::pg::NodePlotStore::credit_copper(
                session, town, cut, {aoc::storage::pg::MoneyReason::CrateSale, aoc::storage::pg::PartyKind::Character, id});
    };
    const auto remove_crate = [&](aoc::items::InventorySnapshot& after) {
        postgres_inventory().with_reason({aoc::storage::pg::ItemReason::CrateSale}, [&] {
            after = equipment_service().remove_item(id, player.class_name, kBackpackStorage.capacity, crate.id);
        });
    };
    aoc::items::InventorySnapshot after_crate, after;
    uint64_t purse = 0;
    int64_t net = static_cast<int64_t>(paid);
    std::string text;
    try {
        if (payout->kind == Kind::Copper) {
            const auto credit = store_taxed_income(client_key, id, player.name, aoc::guilds::kSourceCrate, aoc::guilds::kKindTaxCrate, net,
                                                   aoc::storage::pg::MoneyReason::CrateSale,
                                                   [&] { remove_crate(after); }, count);
            purse = credit.purse;
            net = credit.net;
            after_crate = after;
            text = money_text(static_cast<uint64_t>(net));
        } else if (payout->kind == Kind::Currency) {
            purse = stored_.store_with_money(postgres_inventory(), id, {{payout->currency, net, {aoc::storage::pg::MoneyReason::CrateSale}}}, [&] { remove_crate(after); }, count).front();
            after_crate = after;
            text = fmt::format("{} {}", net, payout->tier);
        } else {
            // The items, biggest unit first: 1196337 Seal of Valor units are 11 T6, 9 T5, 6 T4, 3 T3, 3 T2 and 7 T1 (docs/trading.md section 5).
            const auto split = payout->split(paid);
            if (!split) throw std::runtime_error("the payout items cannot make the amount whole");
            std::vector<aoc::items::EquipmentService::CraftOutput> outputs;
            for (const auto& [item, count] : *split) {
                aoc::items::EquipmentService::CraftOutput output;
                output.item_id = item;
                output.quantity = count;
                if (item == harbour_catalog().crate_trade().payout_item) output.origin = aoc::items::CrateOrigin{"", vendor.node};
                outputs.push_back(output);
            }
            aoc::items::EquipmentService::CraftResult made;
            postgres_inventory().with_companion(count, [&] {
                postgres_inventory().with_reason({aoc::storage::pg::ItemReason::CrateSale}, [&] {
                    made = equipment_service().craft_items(id, player.class_name, kBackpackStorage.capacity, {}, outputs,
                                                           &GameServer::random_item_instance_id, fdatetime_now_ticks(), {crate.id});
                });
            });
            after = made.inventory;
            after_crate = made.before;
            after_crate.equipment.erase(aoc::items::EquipSlot::CargoHold);
            text = fmt::format("{} ({})", net, payout->tier);
        }
    } catch (const std::exception& ex) {
        // A verdict of the server stored nothing; a connection that died around the COMMIT may have stored the whole sale and the exception cannot say
        // which. The inventory's cache and the node counts are read again, so memory is never left on a guess (`turn_ins` is not used after this).
        if (payout->kind == Kind::Items || !aoc::net::CharacterPersistence::nothing_committed(ex)) {
            postgres_inventory().resync(id);
            commodity_turn_ins_.reset();
            cs->equipment_restore_sent = false;  // the containers go out again on the next heartbeat
        }
        const std::string what = ex.what();
        return Committed{{}, {aoc::commodity_crates::payout_refusal_callout(what),
                              fmt::format("{} {} {} could not be handed over, nothing was stored: {}", item_display_name(crate.variant.item_id),
                                          paid, payout->tier, what)}};
    }
    // One more of this crate taken in at this node, today (stored above).
    if (turn_ins) turn_ins->add(vendor.node, today, crate.variant.item_id);
    if (cut > 0) {
        node_plots_->adopt_copper(town, treasury);
        spdlog::info("[CrateSale] {} sells {} for {} {}: {} copper to the treasury of node {:#x} ({} now)", player.name,
                     item_display_name(crate.variant.item_id), paid, payout->tier, cut, vendor.node, treasury);
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, after);
    bool described = send_trade_storage_events(*cs, cs->addr, client_key, *state, before, after_crate);
    if (payout->kind == Kind::Items) described = send_trade_storage_events(*cs, cs->addr, client_key, *state, after_crate, after) && described;
    if (!described) cs->equipment_restore_sent = false;  // the containers go out again on the next heartbeat
    // The flux callout is a switch of config/harbours.json (INFERRED: whether retail sends it); the Seal of Valor one is captured (pkt595).
    bool called = true;
    if (!(price.tier_id == harbour_catalog().crate_trade().payout_tier && !harbour_settings().crate_trade.payout_callout))
        called = send_controller_rpc(*cs, cs->addr, client_key, emit::VendorCodec::kClientShowCurrencyCallout,
                                     emit::VendorCodec::currency_callout_parameters(price.tier_id, net))
                     .has_value();
    if (payout->kind != Kind::Items)
        if (const auto now = character_states_.snapshot(client_key)) replicate_wallet(*cs, cs->addr, client_key, *now);
    sync_trader_sell_crate(*cs, client_key, trader_back_of(after));
    // The crate type this turn-in counts as for the Destinies: the commodity crate's CrateId from the loaded catalog, a construction crate (the Construction Crate Vendor's
    // sell filter) the one type the scaffold delivery turns them in as.
    if (const uint64_t crate_type = commodity_crates().turn_in_crate_id(crate.variant.item_id, aoc::net::ConstructionDelivery::kCrateType)) {
        destinies_.on_event(client_key, aoc::destinies::event::with_id(aoc::destinies::DestinyEvent::Kind::TurnInCrate, crate_type));
    }
    return Committed{aoc::commodity_crates::ICrateSaleSink::Paid{net, purse, called, text}, {}};
}


/// Pawn field 78 on a node's commodity vendor (handle_interact): the Market, Citizen, Settlement (Node) and Guild Commodity Vendors a plot's Marketplace, Town Hall
/// and NodeType building stand, and the Smugglers and Harbor ones where a plot puts them. Their ICD's inputs by ZoneID (CommodityCrateCatalog::Vendor): 0 sells
/// a crate (CrateSale::open at the plot's node), 1 opens the certificates' store (open_node_vendor, the dialogue's "wares" too), 2 is the dialogue
/// (handle_starter_npc_interact's: this answers false). From within the ICD's reach, on a vendor open on this connection. True when the 78 was a
/// crate vendor's input 0 or 1, whatever came of it.
bool GameServer::handle_commodity_vendor_interact(ClientState& cs, const std::string& client_key,
                                      const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    if (!plot_actors_) return false;
    const auto plot = plot_actors_->npc_for_ic(request.interactable);
    if (!plot) return false;
    const auto* entry = starter_npc_catalog().plot_npc(plot->spawn_record);
    const auto* vendor = entry && entry->icd ? commodity_crates().vendor_for_icd(entry->icd->id) : nullptr;
    if (!vendor) return false;
    const uint16_t zone = static_cast<uint16_t>(request.zone_id.value_or(0));
    if (zone != vendor->sell_zone && zone != vendor->store_zone) return false;
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const auto* place = vendor_catalog().place_of_node(static_cast<uint64_t>(plot->node));
    const std::string words = fmt::format("the {} of {}", entry->name, place ? place->display_name : fmt::format("node {:#x}", plot->node));
    const bool sells = zone == vendor->sell_zone;
    spdlog::info("[Trade] {} presses F on {}: ZoneID {}{}, {}", who, words, zone, request.zone_id ? "" : " (none sent)", sells ? "Sell Crate" : "Open Vendor");
    if (!npc_observed(cs, plot->actor.ObjectId)) {
        spdlog::info("[Trade] {} asks {}, and it is not open here; ignored", who, words);
        return true;
    }
    const auto distance = distance_to_trader(cs, plot->actor.ObjectId);
    if (!distance || *distance > entry->icd->reach_cm()) {
        spdlog::info("[Trade] {} asks {} from {}; refused", who, words,
                     distance ? fmt::format("{:.0f} cm, past its {:.0f}", *distance, entry->icd->reach_cm())
                              : std::string("where one of them stands, which is not known"));
        return true;
    }
    // The Guild Commodity Vendor's store is for guild members (its Vendor input's predicate is Guild_IsMember(GetPlayer())); the sale input is gated in CrateSale.
    if (!sells && vendor->members_only && !(state && in_guild(state->identity.id))) {
        refuse_sale(cs, client_key, who, vendor->store_fail_message, who + " is in no guild; " + words + "'s store is for guild members");
        return true;
    }
    count_destiny_interact(client_key, entry->icd->id);
    close_dialogue(cs, client_key, sells ? "the player opens a crate sale with F" : "the player opens a store with F");
    if (sells)
        crate_sales_.open(client_key, aoc::commodity_crates::SaleVendor{words, static_cast<uint64_t>(plot->node), plot->actor, 0, entry->icd->id});
    else
        open_node_vendor(cs, client_key, who, plot->actor.ObjectId, static_cast<uint64_t>(plot->node), vendor->vendor_def);
    return true;
}
