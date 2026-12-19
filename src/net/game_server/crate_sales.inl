// Included inside GameServer (game_server.h), after trading.inl and harbours.inl.
//
// Selling a commodity crate (src/features/commodity_crates/net/crate_sale.h, docs/trading.md 4.7): the server's side of ICrateSaleSink, the reads
// and the one transaction. The decisions -- the window, the cart, the reach -- are CrateSale's; the price is price_crate's (trading.inl).

/// ICrateSaleSink: the sale's edges.
struct CrateSaleRelay final : aoc::commodity_crates::ICrateSaleSink {
    GameServer& server;
    explicit CrateSaleRelay(GameServer& owner) : server(owner) {}

    std::optional<Player> player(const std::string& key) override;
    std::optional<aoc::items::InventorySnapshot> inventory(const Player& player, const aoc::commodity_crates::SaleVendor& vendor) override;
    std::optional<Refusal> may_sell(const Player& player, const aoc::commodity_crates::SaleVendor& vendor) override;
    std::string no_crate_callout(const aoc::commodity_crates::SaleVendor& vendor) override;
    std::optional<Refusal> refuses(const aoc::items::ItemInstance& crate, const aoc::commodity_crates::SaleVendor& vendor) override;
    std::optional<aoc::commodity_crates::CratePrice> price(const aoc::items::ItemInstance& crate, const aoc::commodity_crates::SaleVendor& vendor,
                                                           std::string& why) override;
    Window window(const aoc::commodity_crates::SaleVendor& vendor) override;
    std::optional<double> distance(const std::string& key, uint64_t actor) override;
    double reach_cm() override;
    bool dead(const std::string& key) override;
    bool wallet_ready(const Player& player) override;
    std::string item_name(uint64_t item_id) override;
    void refuse(const std::string& key, const Player& player, const Refusal& refusal) override;
    void suspect(const std::string& key, const std::string& detail) override;
    std::optional<size_t> send_window(const std::string& key, const aoc::protocol::emit::VendorCodec::CrateSellWindow& window) override;
    Committed commit(const std::string& key, const Player& player, const aoc::items::InventorySnapshot& before, const aoc::items::ItemInstance& crate,
                     const aoc::commodity_crates::CratePrice& price, const aoc::commodity_crates::SaleVendor& vendor) override;
};
CrateSaleRelay crate_sale_relay_{*this};
aoc::commodity_crates::CrateSale crate_sales_{crate_sale_relay_};
int64_t crate_sale_treasury_cut(uint64_t node, uint64_t tier, uint64_t paid);
aoc::commodity_crates::ICrateSaleSink::Committed commit_crate_sale(const std::string& client_key, const aoc::commodity_crates::ICrateSaleSink::Player& player,
                                                                   const aoc::items::InventorySnapshot& before, const aoc::items::ItemInstance& crate,
                                                                   const aoc::commodity_crates::CratePrice& price,
                                                                   const aoc::commodity_crates::SaleVendor& vendor);
bool handle_commodity_vendor_interact(ClientState& cs, const std::string& client_key,
                                      const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);
