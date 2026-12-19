// Included inside GameServer (game_server.h), after commissions.inl.
//
// The settlement player marketplace (src/features/marketplace/net/marketplace.h, docs/marketplace.md): the server's side of
// IMarketplaceSink -- the sends, the world, the store and the three stored steps -- and the one entrance that is not an RPC of the
// controller, the Marketplace Manager's F (the 78 of a plot NPC whose ICD's input is ID_MarketplaceVendor). The decisions are the
// service's. Replay and relay modes never build the service, nor does AOC_MARKETPLACE=off: every entrance checks `marketplace_`.
//
// Each stored step is ONE transaction on the market worker's own connection (run_marketplace_write, marketplace_write.h): the staged
// bags, the purse's adjust, and the marketplace rows, the seller's purse and the treasury. The game thread only PLANS it from the bags in
// memory (marketplace_plan.h, marketplace_plan_*) and ADOPTS its result in the continuation (marketplace_adoption.h, marketplace_adopt_*):
// memory -- the bags, the wallets, the treasury -- takes the absolute values the commit returned, then the client is told in retail's
// order. Nothing here stores a step, saves a character or reads the database on the game thread. A step the bags' revision refuses (a
// game save got there first) or whose COMMIT is in doubt is answered after the worker read the stored bags and purse again
// (marketplace_adopt_resync).
//
// The CLOSURE of a market (Marketplace::node_changed, docs/marketplace.md "When the Manager goes"): the relay answers what the rule asks
// of the world -- whether a Manager stands at a node (marketplace_manager_stands, from the plot actors, only for a node stood at the level
// the table holds now), the node's level, whether one stands anywhere (the guard) -- and does the stored half, the same one transaction
// the expired return is (marketplace_return_by_mail). GameServer calls node_changed from the two places a node's level or plots change
// (start()'s NodePlots subscription and NodeLevelRelay::level_changed, game_server.cpp).

aoc::storage::pg::MarketplaceStore marketplace_store_{config_.require_database()};

/// A plot NPC that is a Marketplace Manager: its t230 instance's starter-npcs row, and the input of that row's ICD whose
/// PlayerInteractionDef is the marketplace window's (ID_MarketplaceVendor, aoc::marketplace::kMarketplaceWindowPid). Empty (false) for
/// every other NPC.
struct MarketplaceManagerNpc {
    const aoc::world::StarterNpc* entry = nullptr;
    const aoc::world::StarterNpcIcd::Input* input = nullptr;
    explicit operator bool() const { return input != nullptr; }
};
/// THE Manager test, one for F (handle_marketplace_interact), `!market open` (marketplace_commands.inl) and the closing rule
/// (marketplace_manager_stands). `spawn_record` is PlotActors::Npc::spawn_record, the t230 instance.
MarketplaceManagerNpc marketplace_manager_of(uint64_t spawn_record) {
    const auto* entry = starter_npc_catalog().plot_npc(spawn_record);
    const auto* input = entry && entry->icd ? entry->icd->input_with(aoc::marketplace::kMarketplaceWindowPid) : nullptr;
    return input ? MarketplaceManagerNpc{entry, input} : MarketplaceManagerNpc{};
}

/// IMarketplaceSink: the service's edges.
struct MarketplaceRelay final : aoc::net::IMarketplaceSink {
    GameServer& server;
    explicit MarketplaceRelay(GameServer& owner) : server(owner) {}
    bool send_controller_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override;
    std::vector<aoc::protocol::emit::NodeTaxEntry> tax_rows(int64_t node) override;
    float tax_modifier(const std::string& character, int64_t node) override;
    std::string node_name(int64_t node) override;
    std::string player_name(const std::string& key) override;
    std::optional<double> distance_to_manager(const std::string& key, uint64_t actor) override;
    aoc::protocol::emit::MarketplaceGuid new_guid() override;
    std::vector<std::string> expire(double now) override;
    std::vector<aoc::storage::pg::MarketplaceExpiredRow> expire_now(const std::string& seller, int64_t node, double now) override;
    std::optional<std::string> probation(const std::string& key) override;
    std::optional<std::string> corrupted_refusal(const std::string& key) override;
    std::optional<std::string> corrupted_drop_return_refusal(const std::string& key,
                                                             const aoc::items::ItemInstance& item) override;
    void send_callout(const std::string& key, const std::string& text) override;
    std::string seller_account_in_store(const std::string& seller) override;
    bool seller_on_probation(const std::string& seller, const std::string& stored_account) override;
    std::optional<aoc::net::MarketplaceCharacter> character(const std::string& key) override;
    std::optional<aoc::net::MarketplaceHeld> held(const std::string& key, const std::string& instance) override;
    bool locked(const std::string& key, const std::string& instance) override;
    aoc::net::MarketplaceItemFacts item_facts(uint64_t item, uint32_t quality) override;
    bool bags_cached(const std::string& character) override;
    void adopt_prefetched_bags(const std::string& character, std::optional<aoc::items::InventorySnapshot> bags) override;
    std::optional<aoc::items::InventorySnapshot> read_bags(const std::string& character) override;
    aoc::marketplace::MarketplaceWriteResult store(const aoc::marketplace::MarketplaceWriteJob& job) override;
    int64_t read_wallet(const aoc::marketplace::MarketplaceReread& read) override;
    std::optional<int32_t> unread_of(const std::string& character) override;
    aoc::marketplace::MarketplacePlan plan_listing(const aoc::net::MarketplaceListingOrder& order) override;
    aoc::marketplace::MarketplacePlan plan_purchase(const aoc::net::MarketplacePurchaseOrder& order) override;
    aoc::marketplace::MarketplacePlan plan_removal(const aoc::net::MarketplaceRemovalOrder& order) override;
    std::vector<aoc::marketplace::MarketplaceReread> adopt_listing(const aoc::net::MarketplaceListingOrder& order, const aoc::marketplace::MarketplacePlan& plan,
                                                                  const aoc::marketplace::MarketplaceWriteResult& result) override;
    std::vector<aoc::marketplace::MarketplaceReread> adopt_purchase(const aoc::net::MarketplacePurchaseOrder& order, const aoc::marketplace::MarketplacePlan& plan,
                                                                   const aoc::marketplace::MarketplaceWriteResult& result) override;
    std::vector<aoc::marketplace::MarketplaceReread> adopt_removal(const aoc::net::MarketplaceRemovalOrder& order, const aoc::marketplace::MarketplacePlan& plan,
                                                                  const aoc::marketplace::MarketplaceWriteResult& result) override;
    std::optional<aoc::marketplace::MarketplaceReread> adopt_wallet_read(const aoc::marketplace::MarketplaceReread& read, int64_t stored) override;
    std::optional<aoc::marketplace::MarketplaceReread> begin_resync(const std::string& character) override;
    std::optional<aoc::marketplace::MarketplaceReread> begin_treasury_read(int64_t node) override;
    std::optional<aoc::marketplace::MarketplaceReread> adopt_resync(const std::string& character, std::optional<aoc::items::InventorySnapshot> bags,
                                                                   const aoc::marketplace::MarketplaceReread& purse, int64_t stored_purse) override;
    aoc::net::MarketplaceStored return_expired(const aoc::net::MarketplaceListing& listing, const std::string& node_name, double cutoff) override;
    std::optional<bool> manager_stands(int64_t node) override;
    std::optional<bool> any_manager_stands() override;
    std::optional<uint8_t> node_level(int64_t node) override;
    std::vector<std::pair<int64_t, int32_t>> listing_nodes() override;
    std::vector<aoc::net::MarketplaceListing> listings_at(int64_t node) override;
    aoc::net::MarketplaceStored return_closed(const aoc::net::MarketplaceListing& listing, const std::string& node_name) override;
    std::optional<uint64_t> mail_generation(const std::string& character) override;
    std::optional<aoc::marketplace::MarketplaceReread> announce_unread(const std::string& character, std::optional<uint64_t> stamp, std::optional<int32_t> unread) override;
    double now_unix() override;
    std::string new_item_id() override;
    uint64_t now_ticks() override;
};
MarketplaceRelay marketplace_relay_{*this};

/// IMarketplaceAdoptionEdges: the game thread's memory, for the adoption of a stored step (marketplace_adoption.h).
struct MarketplaceAdoptionEdges final : aoc::marketplace::IMarketplaceAdoptionEdges {
    GameServer& server;
    explicit MarketplaceAdoptionEdges(GameServer& owner) : server(owner) {}
    std::optional<std::string> connection_of(const std::string& character) const override;
    std::optional<uint64_t> bags_revision(const std::string& character) const override;
    std::optional<uint64_t> mail_generation(const std::string& character) const override;
    void announce_unread(const std::string& character, int32_t unread) override;
    void put_bags(aoc::items::InventorySnapshot stored) override;
    void resend_containers(const std::string& client_key) override;
    std::optional<uint64_t> purse_generation(const std::string& character) const override;
    void adopt_purse(const std::string& character, uint64_t currency, int64_t stored) override;
    uint64_t treasury_generation(int64_t node) const override;
    void adopt_treasury(int64_t node, int64_t stored) override;
};
MarketplaceAdoptionEdges marketplace_adoption_edges_{*this};
aoc::marketplace::MarketplaceAdoption marketplace_adoption_{marketplace_adoption_edges_};
/// The market's reads on a connection of their own (MarketplaceStoreReads: Database(url, 1), not the pool), opened by the first read on the
/// worker and again after a failed open. Only the worker calls it once the worker runs.
/// Before marketplace_ so the worker that uses it is joined first.
std::unique_ptr<aoc::storage::pg::MarketplaceStoreReads> marketplace_reads_;
std::optional<aoc::net::Marketplace> marketplace_;
void marketplace_start();
void marketplace_stop();
bool handle_marketplace_rpc(ClientState& cs, const std::string& client_key, uint32_t field, const uint8_t* data, size_t end, size_t pos);
bool handle_marketplace_interact(ClientState& cs, const std::string& client_key,
                                 const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);
std::optional<aoc::net::MarketplaceHeld> marketplace_held(const std::string& client_key, const std::string& instance);
aoc::marketplace::MarketplaceBags marketplace_bags(const std::string& character, const std::string& class_name);
aoc::marketplace::MarketplaceStamps marketplace_stamps(const std::string& client_key, const std::string& buyer, const std::string& seller, int64_t node);
bool marketplace_plannable(const std::string& client_key, const std::string& character, bool needs_wallet, std::string& what,
                           std::string& class_name);
aoc::marketplace::MarketplacePlan marketplace_plan_listing(const aoc::net::MarketplaceListingOrder& order);
aoc::marketplace::MarketplacePlan marketplace_plan_purchase(const aoc::net::MarketplacePurchaseOrder& order);
aoc::marketplace::MarketplacePlan marketplace_plan_removal(const aoc::net::MarketplaceRemovalOrder& order);
ClientState* marketplace_client_of(const std::string& character, std::string& key);
void marketplace_adopt_purse(const std::string& character, std::optional<uint64_t> planned, const std::optional<int64_t>& balance,
                             std::vector<aoc::marketplace::MarketplaceReread>& rereads);
aoc::marketplace::BagsFate marketplace_adopt_bags(const std::string& character, const aoc::marketplace::MarketplacePlan& plan,
                                                  const aoc::marketplace::MarketplaceWriteResult& result);
std::vector<aoc::marketplace::MarketplaceReread> marketplace_adopt_listing(const aoc::net::MarketplaceListingOrder& order,
                                                                           const aoc::marketplace::MarketplacePlan& plan,
                                                                           const aoc::marketplace::MarketplaceWriteResult& result);
std::vector<aoc::marketplace::MarketplaceReread> marketplace_adopt_purchase(const aoc::net::MarketplacePurchaseOrder& order,
                                                                            const aoc::marketplace::MarketplacePlan& plan,
                                                                            const aoc::marketplace::MarketplaceWriteResult& result);
std::vector<aoc::marketplace::MarketplaceReread> marketplace_adopt_removal(const aoc::net::MarketplaceRemovalOrder& order,
                                                                           const aoc::marketplace::MarketplacePlan& plan,
                                                                           const aoc::marketplace::MarketplaceWriteResult& result);
std::optional<aoc::marketplace::MarketplaceReread> marketplace_adopt_wallet_read(const aoc::marketplace::MarketplaceReread& read, int64_t stored);
std::optional<aoc::marketplace::MarketplaceReread> marketplace_adopt_resync(const std::string& character,
                                                                            std::optional<aoc::items::InventorySnapshot> bags,
                                                                            const aoc::marketplace::MarketplaceReread& purse, int64_t stored_purse);
void marketplace_replicate_wallet_of(const std::string& character);
aoc::net::MarketplaceStored marketplace_return_expired(const aoc::net::MarketplaceListing& listing, const std::string& node, double cutoff);
/// What differs between the two returns by mail (marketplace_return_by_mail): the words of the log, the mail's texts and the store's take.
struct MarketplaceReturnKind {
    const char* what;   // "expired listing" / "closed-market listing": the noun the log lines say
    const char* stays;  // what a failed return leaves, and when it is tried again: the end of the warn
    std::string title;  // the mail's title
    std::string (*body)(int32_t quantity, const std::string& item, const std::string& node);  // aoc::mail::expired_body / closed_body
    /// The listing's guarded delete, as the store held it; a MarketplaceRefused (take_expired, take_closed) when it is not there so.
    std::function<aoc::storage::pg::MarketplaceListingRow(aoc::storage::pg::Session&)> take;
};
aoc::net::MarketplaceStored marketplace_return_by_mail(const aoc::net::MarketplaceListing& listing, const std::string& node,
                                                       const MarketplaceReturnKind& kind);
aoc::net::MarketplaceStored marketplace_return_closed(const aoc::net::MarketplaceListing& listing, const std::string& node);
std::optional<bool> marketplace_manager_stands(int64_t node);
std::optional<bool> marketplace_any_manager_stands();
