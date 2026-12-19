#include "features/nodes/net/buy_orders.h"

#include "items/biome.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/guid_hex.h"
#include "util/random_hex.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <limits>
#include <map>

namespace aoc::net {

namespace emit = aoc::protocol::emit;
using aoc::world::BuyOrder;
using aoc::world::kBuyOrderContributionWindowSeconds;
using aoc::world::kBuyOrderMaterialCooldownSeconds;

namespace {

std::string hex_of(const emit::BuyOrderGuid& guid) { return emit::GuidHex::format(guid); }

emit::BuyOrderGuid words_of(const std::string& hex) {
    return emit::CharacterGuidCodec::parse(hex).value_or(emit::BuyOrderGuid{});
}

/// recipe -> material -> the end of its cooldown, for a node's orders at `now`: every material of an order scheduled less than
/// kBuyOrderMaterialCooldownSeconds ago is cooled for that recipe until the order's created_at + that (docs/buy-orders.md "Cooldowns"). The
/// orders are the node's cache, filled ones included (a filled order stays until it expires, migration 192); an entry is derived, never stored.
/// Two orders cooling one (recipe, material) leave the later end.
using Cooled = std::map<uint64_t, std::map<uint64_t, int64_t>>;
Cooled cooled(const std::vector<BuyOrder>& orders, int64_t now) {
    Cooled out;
    for (const auto& order : orders) {
        const int64_t end = order.created_at + kBuyOrderMaterialCooldownSeconds;
        if (end <= now) continue;
        for (const auto& material : order.materials) {
            auto& at = out[order.recipe][material.item];
            at = std::max(at, end);
        }
    }
    return out;
}

}  // namespace

BuyOrders::BuyOrders(const aoc::world::BuyOrderCatalog& catalog, IBuyOrderSink& sink, int32_t slots)
    : catalog_(catalog), sink_(sink), slots_(slots) {
    for (const auto& commodity : catalog.commodities())
        for (const auto& recipe : commodity.recipes)
            for (const auto biome : recipe.biomes)
                if (!commodities_.count(biome)) commodities_.emplace(biome, commodities_wire(catalog, biome));
    try {
        auto snapshot = sink_.load_open(sink_.now_unix());
        for (auto& order : snapshot.orders) orders_[order.node].push_back(std::move(order));
        contributions_ = std::move(snapshot.contributions);
        size_t total = 0, open = 0;
        const auto now = sink_.now_unix();
        for (const auto& [node, list] : orders_) {
            total += list.size();
            open += static_cast<size_t>(std::count_if(list.begin(), list.end(), [now](const auto& o) { return o.open(now); }));
        }
        spdlog::info("[BuyOrders] {} open orders on {} nodes, {} kept in all (filled ones until they expire: their materials cool down)", open,
                     orders_.size(), total);
    } catch (const std::exception& ex) {
        unavailable_ = true;
        spdlog::warn("[BuyOrders] Stored orders unavailable ({}); answering 533 with the possible orders only, refusing every 387 and 521",
                     ex.what());
    }
}

std::vector<emit::BuyOrderCommodityWire> BuyOrders::commodities_wire(const aoc::world::BuyOrderCatalog& catalog,
                                                                     const std::optional<uint8_t>& biome) {
    std::vector<emit::BuyOrderCommodityWire> out;
    for (const auto& commodity : catalog.commodities()) {
        emit::BuyOrderCommodityWire wire;
        wire.item = commodity.item;
        wire.category = commodity.category;
        for (const auto& recipe : commodity.recipes) {
            if (!recipe.offered_at(biome)) continue;
            emit::BuyOrderRecipeWire r;
            r.id = recipe.id;
            r.min_quantity = static_cast<uint16_t>(recipe.min_quantity);
            r.max_quantity = static_cast<uint16_t>(recipe.max_quantity);
            r.min_days = static_cast<uint8_t>(recipe.min_days);
            r.max_days = static_cast<uint8_t>(recipe.max_days);
            r.min_reward = static_cast<uint16_t>(recipe.min_reward);
            r.max_reward = static_cast<uint16_t>(recipe.max_reward);
            r.min_cost = recipe.min_cost;
            r.max_cost = recipe.max_cost;
            r.min_limit = static_cast<uint16_t>(recipe.min_limit);
            r.max_limit = static_cast<uint16_t>(recipe.max_limit);
            for (const auto& requirement : recipe.requirements) r.requirements.push_back({requirement.options, requirement.quantity});
            wire.recipes.push_back(std::move(r));
        }
        if (!wire.recipes.empty()) out.push_back(std::move(wire));
    }
    return out;
}

const std::vector<emit::BuyOrderCommodityWire>& BuyOrders::commodities_at(const std::optional<uint8_t>& biome) const {
    static const std::vector<emit::BuyOrderCommodityWire> none;
    const auto it = biome ? commodities_.find(*biome) : commodities_.end();
    return it == commodities_.end() ? none : it->second;
}

BuyOrder* BuyOrders::find(int64_t node, const std::string& id) {
    const auto list = orders_.find(node);
    if (list == orders_.end()) return nullptr;
    for (auto& order : list->second)
        if (order.id == id) return &order;
    return nullptr;
}

std::vector<BuyOrder> BuyOrders::orders(int64_t node) const {
    const auto list = orders_.find(node);
    return list == orders_.end() ? std::vector<BuyOrder>{} : list->second;
}

int32_t BuyOrders::contributed(const std::string& order, const std::string& character, int64_t now) const {
    const auto by_order = contributions_.find(order);
    if (by_order == contributions_.end()) return 0;
    const auto it = by_order->second.find(character);
    return it == by_order->second.end() ? 0 : it->second.counted(now);
}

emit::BuyOrderUpdateWire BuyOrders::update_for(int64_t node, const std::string& character, int64_t now) const {
    emit::BuyOrderUpdateWire update;
    update.node = node;
    update.commodities = commodities_at(sink_.node_biome(node));
    update.max_slots = slots_;
    int64_t refresh = now + kBuyOrderContributionWindowSeconds;
    if (const auto list = orders_.find(node); list != orders_.end())
        for (const auto& order : list->second) {
            if (!order.open(now)) continue;
            emit::BuyOrderWire wire;
            const auto id = words_of(order.id);
            wire.id = id;
            wire.commodity = order.commodity;
            wire.recipe = order.recipe;
            wire.reward = order.reward;
            wire.created = order.created_at;
            for (const auto& material : order.materials) wire.materials.push_back({material.item, material.quantity});
            wire.limit = order.limit;
            wire.requested = order.requested;
            wire.fulfilled = order.filled;
            wire.cost = order.cost;
            wire.reward_quantity = order.reward_quantity;
            wire.remaining = static_cast<int32_t>(std::min<int64_t>(order.expires_at - now, std::numeric_limits<int32_t>::max()));
            wire.expiry = static_cast<int32_t>(order.expires_at);
            update.orders.push_back(std::move(wire));
            if (const auto units = contributed(order.id, character, now)) {
                update.contributions.push_back({id, units});
                const auto& mine = contributions_.at(order.id).at(character);
                refresh = std::min(refresh, mine.window_start + kBuyOrderContributionWindowSeconds);
            }
        }
    if (const auto list = orders_.find(node); list != orders_.end())
        // key == recipe in all 7 captured entries (test_buy_order_codec); the TMap's own order is unknown, so the map's.
        for (const auto& [recipe, materials] : cooled(list->second, now)) update.cooldowns.push_back({recipe, recipe, {materials.begin(), materials.end()}});
    update.refresh = static_cast<int32_t>(refresh);
    return update;
}

bool BuyOrders::send_update(const std::string& client_key, const std::string& character, int64_t node, int64_t now) {
    return sink_.send_controller_rpc(client_key, emit::BuyOrderCodec::kUpdateField,
                                     emit::BuyOrderCodec::update_parameters(update_for(node, character, now)));
}

void BuyOrders::push_update(int64_t node, const std::string& also, const std::string& also_character, int64_t now) {
    bool sent_to_also = false;
    for (const auto& [key, window] : windows_)
        if (window.node == node) {
            send_update(key, window.character, node, now);
            sent_to_also = sent_to_also || key == also;
        }
    if (!sent_to_also && !also.empty()) send_update(also, also_character, node, now);
}

void BuyOrders::request(const std::string& client_key, const std::string& character, const uint8_t* data, size_t bit_count, size_t pos) {
    const auto node = emit::BuyOrderCodec::read_node(data, bit_count, pos);
    if (!node || !*node) {
        spdlog::warn("[BuyOrders] {}: 533 refused, the node cannot be read", client_key);
        return;
    }
    const auto now = sink_.now_unix();
    const bool sent = send_update(client_key, character, *node, now);
    const auto list = orders_.find(*node);
    const auto biome = sink_.node_biome(*node);
    spdlog::info("[BuyOrders] {} asks for the orders of {:#x} (biome {}: {} commodities offered): {} open{}", client_key,
                 static_cast<uint64_t>(*node), biome ? aoc::items::biome_name(*biome) : std::string_view("none"),
                 commodities_at(biome).size(),
                 list == orders_.end() ? size_t{0} : static_cast<size_t>(std::count_if(list->second.begin(), list->second.end(),
                                                                                       [now](const auto& o) { return o.open(now); })),
                 sent ? " -> 298" : " (the 298 could not be sent)");
}

void BuyOrders::open_window(const std::string& client_key, const std::string& character, int64_t node, uint64_t agent, double reach_cm) {
    windows_[client_key] = {node, character, agent, reach_cm};
    const bool sent = sink_.send_controller_rpc(client_key, emit::BuyOrderCodec::kOpenWindowField, emit::BuyOrderCodec::open_window_parameters(node));
    spdlog::info("[BuyOrders] {} opens the Requisition Agent's window of {:#x}{}", client_key, static_cast<uint64_t>(node),
                 sent ? " (189)" : ": the 189 could not be sent");
}

void BuyOrders::add_order(const std::string& client_key, const std::string& character, int64_t mayor_node, const uint8_t* data,
                          size_t bit_count, size_t pos) {
    const auto request = emit::BuyOrderCodec::read_add_order(data, bit_count, pos);
    if (!request) {
        spdlog::warn("[BuyOrders] {}: 387 refused, the parameter cannot be read", client_key);
        return;
    }
    const auto refuse = [&](const std::string& why) {
        spdlog::warn("[BuyOrders] {}: 387 for recipe {:#x} refused, {}", client_key, request->recipe, why);
    };
    if (!mayor_node) return refuse("the sender is not a mayor");
    if (unavailable_) return refuse("the stored orders are unavailable");
    if (!catalog_.recipe(request->recipe)) return refuse("no such recipe");
    const auto* recipe = catalog_.recipe(request->recipe, request->commodity);
    if (!recipe) return refuse("the recipe does not make that commodity");
    // The node is offered its own biome's recipes alone (the 298's commodity block): another region's is no order of this node.
    if (const auto biome = sink_.node_biome(mayor_node); !recipe->offered_at(biome))
        return refuse(std::string("the recipe is not offered at the node's biome (") +
                      std::string(biome ? aoc::items::biome_name(*biome) : std::string_view("none")) + ")");
    aoc::world::BuyOrderChoice choice;
    for (const auto& material : request->materials) choice.materials.push_back({material.item, material.quantity});
    choice.quantity = request->requested;
    choice.reward = request->reward_quantity;
    choice.limit = request->limit;
    choice.duration_seconds = request->remaining;
    if (const auto why = aoc::world::BuyOrderCatalog::check(*recipe, choice); !why.empty()) return refuse(why);
    const auto now = sink_.now_unix();
    const auto open = static_cast<int32_t>(std::count_if(orders_[mayor_node].begin(), orders_[mayor_node].end(),
                                                         [now](const auto& o) { return o.open(now); }));
    if (open >= slots_) return refuse("every one of the node's " + std::to_string(slots_) + " slots holds an open order");
    // The price is the server's, whatever the client wrote, and it is the client's own formula (FUN_14658c4c0, docs/buy-orders.md
    // "Price"), so the two differ only for a forged 387; the treasury must hold it (the panel's "Total Reserve Required"). Under
    // BuyOrderReserve::Take it is taken, in the transaction that stores the order, and the undelivered share returns at the sweep;
    // under Gate nothing is taken, as all ten captured schedulings left the Treasury tab's copper as it was (docs/buy-orders.md "Money").
    const auto cost = aoc::world::BuyOrderCatalog::cost(*recipe, choice.quantity, choice.reward, choice.duration_seconds);
    if (cost != request->cost)
        spdlog::info("[BuyOrders] {}: the client priced the order at {}, the server at {}", client_key, request->cost, cost);
    if (sink_.treasury_copper(mayor_node) < cost) return refuse("the treasury holds less than the order's cost of " + std::to_string(cost));
    // A material of an order scheduled less than kBuyOrderMaterialCooldownSeconds ago is cooled for this recipe at this node: any one of the
    // new order's materials cooled refuses it (retail's own answer is not captured, docs/buy-orders.md "Cooldowns").
    const auto node_cooled = cooled(orders_[mayor_node], now);
    if (const auto by_recipe = node_cooled.find(recipe->id); by_recipe != node_cooled.end())
        for (const auto& material : choice.materials)
            if (const auto at = by_recipe->second.find(material.item); at != by_recipe->second.end())
                return refuse(fmt::format("material {:#x} of the recipe is on cooldown until {}", material.item, at->second));

    BuyOrder order;
    order.id = aoc::util::random_hex(32);
    order.node = mayor_node;
    order.commodity = recipe->commodity;
    order.recipe = recipe->id;
    order.reward = aoc::world::kBuyOrderRewardTable;
    order.materials = choice.materials;
    order.requested = choice.quantity;
    order.limit = choice.limit;
    order.reward_quantity = choice.reward;
    order.cost = cost;
    order.reserved = reserve_ == BuyOrderReserve::Take ? cost : 0;
    order.created_by = character;
    order.created_at = now;
    order.expires_at = now + choice.duration_seconds;
    try {
        sink_.store_order(order);
    } catch (const std::exception& ex) {
        spdlog::warn("[BuyOrders] {:#x}: the order could not be stored{}: {}", static_cast<uint64_t>(mayor_node),
                     order.reserved > 0 ? " nor its reserve taken" : "", ex.what());
        return refuse("it could not be stored");
    }
    orders_[mayor_node].push_back(order);
    spdlog::info("[BuyOrders] {:#x}'s mayor schedules {:#x} x{} (recipe {:#x}) for {} Node_Currency each, cost {} ({}), until {} ({} of {} slots)",
                 static_cast<uint64_t>(mayor_node), order.commodity, order.requested, order.recipe, order.reward_quantity, order.cost,
                 order.reserved > 0 ? fmt::format("{} taken from the treasury", order.reserved) : std::string("nothing taken"),
                 order.expires_at, open + 1, slots_);
    push_update(mayor_node, client_key, character, now);
}

void BuyOrders::reject(const std::string& client_key, const emit::BuyOrderFulfilWire& request) {
    sink_.send_controller_rpc(client_key, emit::BuyOrderCodec::kRejectionField, emit::BuyOrderCodec::rejection_parameters(request.order, request));
}

void BuyOrders::fulfil(const std::string& client_key, const std::string& character, const uint8_t* data, size_t bit_count, size_t pos) {
    const auto request = emit::BuyOrderCodec::read_fulfil(data, bit_count, pos);
    if (!request) {
        spdlog::warn("[BuyOrders] {}: 521 refused, the parameters cannot be read", client_key);
        return;
    }
    const auto order_id = hex_of(request->order);
    const auto refuse = [&](const std::string& why) {
        spdlog::warn("[BuyOrders] {}: 521 for order {} refused, {}", client_key, order_id, why);
        reject(client_key, *request);
    };
    if (unavailable_) return refuse("the stored orders are unavailable");
    const auto window = windows_.find(client_key);
    if (window == windows_.end() || window->second.node != request->node)
        return refuse("no Requisition Agent window of that node is open");
    // The window belongs to the character that opened it: another one on the same connection (a relog, a character switch) starts over.
    if (window->second.character != character) {
        windows_.erase(window);
        return refuse("the window was opened by another character");
    }
    // F is taken from within the agent's reach, and so is the turn-in: walking away with the window open does not keep it usable.
    const auto distance = sink_.distance_to_agent(client_key, window->second.agent);
    if (!distance || *distance > window->second.reach_cm) return refuse("the player is not within reach of the Requisition Agent");
    // A transaction id is spent once: a 521 sent again is not a second turn-in.
    if (std::find(transactions_.begin(), transactions_.end(), request->transaction) != transactions_.end()) {
        spdlog::warn("[BuyOrders] {}: 521 for order {} ignored, its transaction was seen before", client_key, order_id);
        return;
    }
    transactions_.push_back(request->transaction);
    if (transactions_.size() > kRememberedTransactions) transactions_.pop_front();

    const auto now = sink_.now_unix();
    auto* order = find(request->node, order_id);
    if (!order || !order->open(now)) return refuse("the order is gone");
    const auto* recipe = catalog_.recipe(order->recipe);
    if (!recipe) return refuse("its recipe is not in the design data");
    if (request->original <= 0) return refuse("no combination is asked for");

    // The stacks: each must be in the bags or in this settlement's storage (including global item chunks), in the quantity named,
    // and be the very material the mayor picked for one of the order's slots -- not merely another option of the recipe's slot
    // (a cheaper one would fill the order and be paid). Two slots that picked the same item share it. Together the stacks of an
    // item must be exactly what the combinations need of it.
    if (order->materials.empty() || order->materials.size() != recipe->requirements.size()) return refuse("the order's materials do not match its recipe");
    const auto held = sink_.held_stacks(client_key, request->node);
    std::map<std::string, int64_t> named;
    for (const auto& item : request->items) {
        if (item.quantity <= 0) return refuse("a stack of no items");
        named[hex_of(item.instance)] += item.quantity;
    }
    std::map<uint64_t, int64_t> need, offered;  // the order's material -> units needed / units named
    for (const auto& material : order->materials) need[material.item] += static_cast<int64_t>(material.quantity) * request->original;
    struct Stack {
        std::string instance;
        uint64_t item = 0;
        uint32_t quantity = 0;
    };
    std::vector<Stack> stacks;
    for (const auto& [instance, quantity] : named) {
        const auto stack = held.find(instance);
        if (stack == held.end()) return refuse("stack " + instance + " is not in the bags or settlement storage");
        if (quantity > stack->second.quantity) return refuse("stack " + instance + " holds fewer than named");
        if (!need.count(stack->second.item)) return refuse("stack " + instance + " is not a material this order asks for");
        offered[stack->second.item] += quantity;
        stacks.push_back({instance, stack->second.item, static_cast<uint32_t>(quantity)});
    }
    if (offered != need) return refuse("the stacks do not make " + std::to_string(request->original) + " combinations of the order");

    // How many combinations go in: what was asked, at most what the order lacks and the player's limit leaves.
    const int32_t lacking = order->requested - order->filled;
    const int32_t limit_left = order->limit - contributed(order->id, character, now);
    const int32_t units = std::min({request->original, lacking, limit_left});
    if (units <= 0) return refuse(lacking <= 0 ? "the order is full" : "the player's limit on the order is reached");

    aoc::net::BuyOrderTurnIn turn_in;
    turn_in.client_key = client_key;
    turn_in.character = character;
    turn_in.order = *order;
    turn_in.units = units;
    turn_in.now = now;
    // Retail's reward table (data/buy_order.h): reputation 25 per reward for a citizen, the Node_Currency x1.5 from the Noble rank up.
    const int64_t base = static_cast<int64_t>(order->reward_quantity) * units;
    turn_in.reward = aoc::world::buy_order_node_currency(base, sink_.reputation_rank(client_key, request->node));
    turn_in.reputation = aoc::world::buy_order_reputation(base, sink_.citizen_of(client_key, request->node));
    std::map<uint64_t, int64_t> left;  // what the combinations that go in take of each material
    for (const auto& material : order->materials) left[material.item] += static_cast<int64_t>(material.quantity) * units;
    for (const auto& stack : stacks) {
        auto& wanted = left[stack.item];
        if (wanted <= 0) continue;
        const auto take = static_cast<uint32_t>(std::min<int64_t>(wanted, stack.quantity));
        turn_in.takes.push_back({stack.instance, take});
        wanted -= take;
    }

    aoc::storage::pg::BuyOrderFulfilled done;
    try {
        done = sink_.settle(turn_in);
    } catch (const aoc::storage::pg::BuyOrderRefused& ex) {
        return refuse(std::string("the database refused it: ") + ex.what());
    } catch (const std::exception& ex) {
        return refuse(std::string("it could not be stored, nothing was taken: ") + ex.what());
    }
    // Memory takes the stored counts after the commit.
    order->filled = done.filled;
    contributions_[order->id][character] = {done.contributed, done.window_start};
    spdlog::info("[BuyOrders] {} delivers {} of order {} ({:#x}, {} of {} filled), paid {} Node_Currency and {} reputation{}", client_key, units, order_id,
                 order->commodity, order->filled, order->requested, turn_in.reward, turn_in.reputation,
                 units < request->original ? ", capped from " + std::to_string(request->original) : std::string{});
    push_update(request->node, client_key, character, now);
    sink_.announce_payment(client_key, request->node, turn_in.reward, turn_in.reputation);
}

void BuyOrders::tick() {
    if (unavailable_) return;
    const auto now = sink_.now_unix();
    if (now < next_sweep_) return;
    next_sweep_ = now + kSweepSeconds;
    try {
        for (const auto& id : sink_.sweep(now)) {
            contributions_.erase(id);
            for (auto& [node, list] : orders_) std::erase_if(list, [&](const BuyOrder& o) { return o.id == id; });
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[BuyOrders] Expired orders could not be removed: {}", ex.what());
    }
}

}  // namespace aoc::net
