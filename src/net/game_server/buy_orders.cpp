// Out-of-line GameServer members split from buy_orders.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "features/nodes/data/buy_order_warehouse.h"

aoc::storage::pg::BuyOrderStore::Snapshot GameServer::BuyOrderRelay::load_open(int64_t now) {
    return server.buy_order_store_.load_open(now);
}

// The reserve leaves the treasury in the order's transaction (BuyOrderStore::add); memory takes the stored total only after the commit.
void GameServer::BuyOrderRelay::store_order(const aoc::world::BuyOrder& order) {
    const auto treasury = server.buy_order_store_.add(order);
    if (treasury && server.node_plots_) server.node_plots_->adopt_copper(order.node, *treasury);
}

// The unspent reserves return in the sweep's transaction; memory takes each node's stored total after the commit.
std::vector<std::string> GameServer::BuyOrderRelay::sweep(int64_t now) {
    auto swept = server.buy_order_store_.sweep(now);
    for (const auto& refund : swept.refunds) {
        if (server.node_plots_) server.node_plots_->adopt_copper(refund.node, refund.treasury);
        spdlog::info("[BuyOrders] {:#x}: {} copper of the swept orders' reserves returns to the treasury ({} now)",
                     static_cast<uint64_t>(refund.node), refund.copper, refund.treasury);
    }
    return std::move(swept.ids);
}

int64_t GameServer::BuyOrderRelay::treasury_copper(int64_t node) {
    return server.node_plots_ ? server.node_plots_->current_inventory(node).copper : 0;
}

std::optional<uint8_t> GameServer::BuyOrderRelay::node_biome(int64_t node) { return server.buy_order_node_biome(node); }

std::optional<double> GameServer::BuyOrderRelay::distance_to_agent(const std::string& key, uint64_t actor) {
    auto* cs = server.clients_.find(key);
    if (!cs || !server.npc_observed(*cs, actor)) return std::nullopt;
    return server.distance_to_trader(*cs, actor);
}

std::map<std::string, aoc::net::BuyOrderHeldStack> GameServer::BuyOrderRelay::held_stacks(const std::string& key, int64_t node) {
    return server.buy_order_held_stacks(key, node);
}

aoc::storage::pg::BuyOrderFulfilled GameServer::BuyOrderRelay::settle(const aoc::net::BuyOrderTurnIn& turn_in) {
    return server.buy_order_settle(turn_in);
}

bool GameServer::BuyOrderRelay::citizen_of(const std::string& key, int64_t node) {
    const auto state = server.character_states_.snapshot(key);
    return state && server.node_citizen_of(state->identity.id, node);
}

uint8_t GameServer::BuyOrderRelay::reputation_rank(const std::string& key, int64_t node) {
    const auto state = server.character_states_.snapshot(key);
    return state ? server.node_reputations_.rank(state->identity.id, node) : uint8_t{0};
}

void GameServer::BuyOrderRelay::announce_payment(const std::string& key, int64_t node, int64_t reward, int64_t reputation) {
    server.buy_order_announce_payment(key, node, reward, reputation);
}

bool GameServer::BuyOrderRelay::send_controller_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) {
    auto* cs = server.clients_.find(key);
    return cs && server.send_controller_rpc(*cs, cs->addr, key, field, parameters).has_value();
}

int64_t GameServer::BuyOrderRelay::now_unix() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}


/// Native mode, after the database and the node inventories are up (start()): the catalog and the stored orders. A design file or a
/// table that cannot be read leaves the service off with a warning (a server that does not know the node's orders would let a mayor
/// schedule past its slots).
void GameServer::buy_orders_start() {
    try {
        buy_order_catalog_.emplace(aoc::world::BuyOrderCatalog::load(config_.design_directory / "buy-order-commodities.json"));
    } catch (const std::exception& ex) {
        spdlog::warn("[BuyOrders] design/buy-order-commodities.json could not be read ({}); the buy orders are off", ex.what());
        buy_order_catalog_.reset();
        return;
    }
    buy_orders_.emplace(*buy_order_catalog_, buy_order_relay_);
    // AOC_BUY_ORDER_RESERVE (docs/buy-orders.md "Money"): take = a scheduled order's cost leaves the treasury and its unspent share
    // returns at the sweep; gate = the treasury must hold it and nothing moves, as the ten captured schedulings showed.
    const bool gate = aoc::config::dev_settings::choice("AOC_BUY_ORDER_RESERVE") == "gate";
    buy_orders_->set_reserve(gate ? aoc::net::BuyOrderReserve::Gate : aoc::net::BuyOrderReserve::Take);
    spdlog::info("[BuyOrders] A scheduled order's cost is {} (AOC_BUY_ORDER_RESERVE={})",
                 gate ? "a gate on the treasury, nothing taken" : "taken from the treasury, its unspent share returned at the sweep",
                 gate ? "gate" : "take");
}


/// GetNodeBiome() for a node's buy orders (docs/buy-orders.md "Biomes"): the Biome of the ZOIRecord whose city_node_id is the node
/// (design/zois.json, NodeLayoutCatalog::biome -- Vhalgadim's Verra_ANV_Node_Vhalgadim is TabletopMountains, Winstead's Riverlands).
/// AOC_BUY_ORDER_RECIPES=riverlands answers Riverlands for every node: the captured Winstead recipes everywhere, as before.
std::optional<uint8_t> GameServer::buy_order_node_biome(int64_t node) {
    static const bool riverlands = aoc::config::dev_settings::choice("AOC_BUY_ORDER_RECIPES") == "riverlands";
    if (riverlands) return aoc::items::biome_value("Riverlands");
    return catalogs_.node_layouts(config_.design_directory).biome(node);
}


/// The backpack's, resource bags', settlement warehouse's (`node`), and global item storage's stacks by instance id
/// (what a 521 may name, #1978); empty when the bags or warehouse cannot be read.
std::map<std::string, aoc::net::BuyOrderHeldStack> GameServer::buy_order_held_stacks(const std::string& client_key, int64_t node) {
    std::map<std::string, aoc::net::BuyOrderHeldStack> out;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return out;
    try {
        const auto inventory = inventory_repository().load(state->identity.id);
        if (!inventory) return out;
        for (const auto& [slot, stack] : inventory->backpack) out[stack.id] = {stack.variant.item_id, stack.quantity};
        for (const auto& [bag, cells] : inventory->resource_bags)
            for (const auto& [cell, stack] : cells) out[stack.id] = {stack.variant.item_id, stack.quantity};
        // Load global item chunks first so item.warehouse_merge_items moves any legacy node-keyed chunk rows to node 0
        // before reading the settlement's own material/crate tabs.
        std::map<std::string, std::pair<uint64_t, uint32_t>> stored_stacks;
        aoc::world::collect_warehouse_buy_order_stacks(
            warehouse_store().load(state->identity.id, aoc::storage::pg::WarehouseStore::kGlobalItems), stored_stacks);
        if (node > 0)
            aoc::world::collect_warehouse_buy_order_stacks(
                warehouse_store().load(state->identity.id, static_cast<uint64_t>(node)), stored_stacks);
        for (const auto& [instance, item_qty] : stored_stacks) out[instance] = {item_qty.first, item_qty.second};
    } catch (const std::exception& ex) {
        spdlog::warn("[BuyOrders] The bags or storage of {} could not be read: {}", client_key, ex.what());
        out.clear();
    }
    return out;
}


/// A turn-in, in ONE transaction (docs/persistence.md "Node writes"): the stacks leave the bags (the inventory save, item.replace_inventory)
/// and/or the settlement's personal storage (item.warehouse_replace_container, AR004 CAS guard, #1978), the player is paid in Node_Currency
/// (economy.adjust, store_with_money's or store_money_with_also's companion), a citizen's reputation with the node is added
/// (NodeReputations::grant, the same transaction as the crate delivery's) and BuyOrderStore::fulfil raises the order, the player's
/// contribution and the node's stock (its `also`). A failed half stores neither: the order's guard (full, gone, over the player's limit)
/// throws BuyOrderRefused, a stale inventory is AR002, a changed warehouse container is AR004, goods that do not fit throw. Memory takes
/// the stored counts, the bags, the warehouse cache, the wallet and reputation only after the commit; the 236 Removes and refreshed 237
/// warehouse payloads go out last (retail: the Removes, then the 298 the service sends, then the 266).
aoc::storage::pg::BuyOrderFulfilled GameServer::buy_order_settle(const aoc::net::BuyOrderTurnIn& turn_in) {
    namespace emit = aoc::protocol::emit;
    auto* cs = clients_.find(turn_in.client_key);
    const auto state = character_states_.snapshot(turn_in.client_key);
    if (!cs || !state) throw std::runtime_error("the character is not in the world");
    if (const auto refusal = corrupted_service_refusal(turn_in.client_key, "fulfill buy orders")) {
        send_player_callout(turn_in.client_key, *refusal);
        throw std::runtime_error("the character is Corrupted");
    }
    const std::string& id = state->identity.id;
    if (!stored_.wallet_restored(id)) throw std::runtime_error("the stored wallet was not read this session");
    // The stock's quantity in memory is replaced by what the database returns, so the stored inventories must have been read.
    if (!node_plots_ || node_plots_->unavailable()) throw std::runtime_error("the stored node inventories are unavailable");
    const auto before = inventory_repository().load(id);
    if (!before) throw std::runtime_error("the bags could not be read");
    std::vector<aoc::world::BuyOrderTakeRequest> requested;
    requested.reserve(turn_in.takes.size());
    for (const auto& take : turn_in.takes) requested.push_back({take.instance, take.quantity});
    const auto global_holding = warehouse_store().load(id, aoc::storage::pg::WarehouseStore::kGlobalItems);
    const auto node_holding = turn_in.order.node > 0
        ? warehouse_store().load(id, static_cast<uint64_t>(turn_in.order.node))
        : aoc::storage::pg::WarehouseHolding{};
    const auto plan = aoc::world::plan_buy_order_takes(
        *before, static_cast<uint64_t>(std::max<int64_t>(0, turn_in.order.node)), node_holding, global_holding, requested);
    std::vector<aoc::items::InventorySession::Take> bag_takes;
    bag_takes.reserve(plan.bag_takes.size());
    for (const auto& take : plan.bag_takes) bag_takes.push_back({take.instance, take.quantity});

    aoc::items::EquipmentService::CraftResult made;
    aoc::storage::pg::BuyOrderFulfilled done;
    const aoc::storage::pg::BuyOrderFulfilment fulfilment{turn_in.order.id, id, turn_in.order.node, turn_in.order.commodity,
                                                          turn_in.units, turn_in.order.limit, turn_in.now};
    // A non-citizen's turn-in carries no reputation (turn_in.reputation == 0): no grant, nothing to adopt after the commit.
    const auto reputation = turn_in.reputation > 0
        ? node_reputations_.grant(id, turn_in.order.node, static_cast<float>(turn_in.reputation))
        : aoc::net::NodeReputations::Also{};
    const auto also = [&](aoc::storage::pg::Session& session) {
        for (const auto& change : plan.warehouse_changes)
            aoc::storage::pg::WarehouseStore::replace_container(session, id, change.store_node, change.container,
                                                                change.before, change.after);
        done = aoc::storage::pg::BuyOrderStore::fulfil(session, fulfilment);
        if (reputation) reputation(session);
    };
    if (!bag_takes.empty()) {
        stored_.store_with_money(
            postgres_inventory(), id, {{emit::ConstructionCodec::kRewardCurrency, turn_in.reward, {aoc::storage::pg::MoneyReason::BuyOrderTurnIn}}},
            [&] {
                postgres_inventory().with_reason({aoc::storage::pg::ItemReason::BuyOrderTurnIn}, [&] {
                    made = equipment_service().craft_items(id, state->identity.class_name, kBackpackStorage.capacity, bag_takes, {},
                                                           &GameServer::random_item_instance_id, fdatetime_now_ticks());
                });
            },
            also);
    } else {
        stored_.store_money_with_also(
            id, {{emit::ConstructionCodec::kRewardCurrency, turn_in.reward, {aoc::storage::pg::MoneyReason::BuyOrderTurnIn}}}, also);
    }
    if (reputation) node_reputations_.committed(id, turn_in.order.node);
    node_plots_->adopt_stock(turn_in.order.node, static_cast<int64_t>(turn_in.order.commodity), done.stock);
    if (!bag_takes.empty()) {
        aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);
        if (!send_storage_change(*cs, cs->addr, turn_in.client_key, made.before, made.inventory, id, "BuyOrder"))
            cs->equipment_restore_sent = false;  // the containers go out again on the next heartbeat
    }
    if (warehouse_service_)
        for (const auto& change : plan.warehouse_changes)
            warehouse_service_->adopt_and_refresh(turn_in.client_key, change.store_node, change.container, change.after);
    // The Destinies' ten buy orders count every combination delivered, the same `units` the payout and the reputation are paid for
    // (#1014: a 7-combination turn-in paid 7x but counted 1).
    destinies_.on_event(turn_in.client_key, aoc::destinies::event::variable("ContributeToBuyOrder", turn_in.units));
    return done;
}


/// After the 298, retail's order of a delivery (construction_delivery.cpp finish): OwnerInfo's reputation (field 13, ahead of the wallet's 27),
/// the payout's 266 (Node_Currency_Tier) and the wallet's delta, then the 115 Node/ReputationGained callout when reputation was paid.
void GameServer::buy_order_announce_payment(const std::string& client_key, int64_t node, int64_t reward, int64_t reputation) {
    namespace emit = aoc::protocol::emit;
    auto* cs = clients_.find(client_key);
    if (!cs) return;
    if (reputation > 0)
        if (const auto now = character_states_.snapshot(client_key)) replicate_reputation(*cs, cs->addr, client_key, *now);
    if (!send_controller_rpc(*cs, cs->addr, client_key, emit::VendorCodec::kClientShowCurrencyCallout,
                             emit::VendorCodec::currency_callout_parameters(emit::ConstructionCodec::kRewardTier, reward)))
        spdlog::warn("[BuyOrders] The 266 for {} could not be sent", client_key);
    if (const auto now = character_states_.snapshot(client_key)) replicate_wallet(*cs, cs->addr, client_key, *now);
    if (reputation <= 0) return;
    const auto stamp = aoc::net::new_callout_stamp();
    const auto callout = emit::ConstructionCodec::reputation_gained_callout(city_node_catalog().label(node), reputation, stamp.ticks, stamp.key);
    if (!aoc::net::send_callout(*cs, client_key, callout,
                                [&](ClientState& to, const std::string& key, uint32_t field, const emit::BunchWriter& p) {
                                    return send_controller_rpc(to, to.addr, key, field, p).has_value();
                                }))
        spdlog::warn("[BuyOrders] The reputation callout for {} could not be sent", client_key);
}


/// Pawn field 78 on the Requisition Agent's InteractableComponent (handle_interact): F opens the buy-order window -- retail sends the 189
/// and nothing else (captured_buy_order_open_189_f159) -- from within the ICD's reach, on an NPC open on this connection. True when the 78
/// named the Requisition Agent, whatever came of it.
bool GameServer::handle_buy_order_interact(ClientState& cs, const std::string& client_key,
                               const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    if (!buy_orders_ || !plot_actors_) return false;
    const auto plot = plot_actors_->npc_for_ic(request.interactable);
    if (!plot) return false;
    const auto* entry = starter_npc_catalog().plot_npc(plot->spawn_record);
    const auto* input = entry && entry->icd ? entry->icd->input_with(kBuyOrderWindowPid) : nullptr;
    if (!input) return false;
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const uint16_t zone = request.zone_id.value_or(0);
    if (zone != input->zone) {
        spdlog::info("[BuyOrders] {} asks the Requisition Agent for input {}, which is not its window's ({}); ignored", who, zone, input->zone);
        return true;
    }
    if (!npc_observed(cs, plot->actor.ObjectId)) {
        spdlog::info("[BuyOrders] {} talks to the Requisition Agent of {:#x}, and it is not open here; ignored", who, plot->node);
        return true;
    }
    const auto distance = distance_to_trader(cs, plot->actor.ObjectId);
    if (!distance || *distance > entry->icd->reach_cm()) {
        spdlog::info("[BuyOrders] {} opens the window of the Requisition Agent of {:#x} from {}; refused", who, plot->node,
                     distance ? fmt::format("{:.0f} cm, past its {:.0f}", *distance, entry->icd->reach_cm()) : std::string("where one of them stands, which is not known"));
        return true;
    }
    if (cs.char_id.empty()) return true;
    if (const auto refusal = corrupted_service_refusal(client_key, "use buy orders")) {
        send_player_callout(client_key, *refusal);
        spdlog::info("[BuyOrders] {} refused buy-order window at {:#x}: Corrupted", who, plot->node);
        return true;
    }
    close_dialogue(cs, client_key, "the player opens the buy-order window with F");
    buy_orders_->open_window(client_key, cs.char_id, static_cast<int64_t>(plot->node), plot->actor.ObjectId, entry->icd->reach_cm());
    return true;
}
