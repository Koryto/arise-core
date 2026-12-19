// Included inside GameServer (game_server.h), after guild.inl.
//
// A node's buy orders (src/features/nodes/net/buy_orders.h, docs/buy-orders.md): the server's side of IBuyOrderSink, the store and the
// catalog the service works on, and the two entrances that are not an RPC of the controller -- the Requisition Agent's F (the 78 of a plot
// NPC whose ICD's input is Idef_ServiceNPC_BuyOrder_Window) and the turn-in's one transaction. The decisions are the service's; this file
// is the sends, the database and the inventory. Replay and relay modes never build the service: every entrance checks `buy_orders_`.

/// Idef_ServiceNPC_BuyOrder_Window, the PlayerInteractionDef of the Requisition Agent's one ICD input (design/starter-npcs.json: the
/// two Node_Manager_BuyOrder plot NPCs' `icd.inputs[0].pid`). Retail answers F on it with ClientOpenBuyOrderFulfillmentWindow (189) and no
/// dialogue (captured_buy_order_open_189_f159: the 189 follows the client's 78 by 3 frames).
static constexpr uint64_t kBuyOrderWindowPid = 0x5429e93569d50001ULL;

aoc::storage::pg::BuyOrderStore buy_order_store_{config_.require_database()};
std::optional<aoc::world::BuyOrderCatalog> buy_order_catalog_;

/// IBuyOrderSink: the service's edges.
struct BuyOrderRelay final : aoc::net::IBuyOrderSink {
    GameServer& server;
    explicit BuyOrderRelay(GameServer& owner) : server(owner) {}
    aoc::storage::pg::BuyOrderStore::Snapshot load_open(int64_t now) override;
    void store_order(const aoc::world::BuyOrder& order) override;
    std::vector<std::string> sweep(int64_t now) override;
    int64_t treasury_copper(int64_t node) override;
    std::optional<uint8_t> node_biome(int64_t node) override;
    std::optional<double> distance_to_agent(const std::string& key, uint64_t actor) override;
    std::map<std::string, aoc::net::BuyOrderHeldStack> held_stacks(const std::string& key, int64_t node) override;
    aoc::storage::pg::BuyOrderFulfilled settle(const aoc::net::BuyOrderTurnIn& turn_in) override;
    bool citizen_of(const std::string& key, int64_t node) override;
    uint8_t reputation_rank(const std::string& key, int64_t node) override;
    void announce_payment(const std::string& key, int64_t node, int64_t reward, int64_t reputation) override;
    bool send_controller_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override;
    int64_t now_unix() override;
};
BuyOrderRelay buy_order_relay_{*this};
std::optional<aoc::net::BuyOrders> buy_orders_;
void buy_orders_start();
std::optional<uint8_t> buy_order_node_biome(int64_t node);
std::map<std::string, aoc::net::BuyOrderHeldStack> buy_order_held_stacks(const std::string& client_key, int64_t node);
aoc::storage::pg::BuyOrderFulfilled buy_order_settle(const aoc::net::BuyOrderTurnIn& turn_in);
void buy_order_announce_payment(const std::string& client_key, int64_t node, int64_t reward, int64_t reputation);
bool handle_buy_order_interact(ClientState& cs, const std::string& client_key,
                               const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);
