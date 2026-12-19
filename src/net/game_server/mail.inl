// Included inside GameServer (game_server.h), after marketplace.inl.
//
// Retail's in-game mail (src/features/mail/net/mail.h, docs/mail.md): the server's side of IMailSink -- the sends, the world, the
// store and the claim's stored step -- and the entrances: the login (the SocialComponent's export and the unread count), F on a
// town mailbox (the 78 of a PlotActors Mailbox's IC), the SocialComponent's own RPCs (dispatch_client_rpcs' subobject chain),
// the connection's teardown and the tick (the 30-day expiry and the marketplace's owed sales). The decisions are the service's.
// Replay and relay modes never build the service, nor does AOC_MAIL=off: every entrance checks `mail_`.
//
// A claim is ONE transaction (CharacterPersistence::store_with_money, docs/persistence.md): the inventory save that grants the
// items, the purse's economy.adjust, and the mail's guarded item deletes, its guarded copper update and its claimed flag in the
// save's `also`. The money alone is its own transaction (MailStore::claim_copper), since an inventory save that saves nothing
// cannot carry a companion. Memory -- the bags, the wallet -- adopts only after the commit, then the client is told in retail's
// order. A COMMIT in doubt is logged at error level and the bags are read again and re-sent, as the marketplace's are.

/// The controller's SocialComponent (Default__AoCPlayerController.SocialComponent, a stably named default subobject the client
/// builds itself): exported by name under the controller at login, as the QuestConsumerComponent (29) and XPTracker are, at an
/// odd offset of the player's block nothing else mints (guild 129, the AlignmentComponent 127; docs/mail.md M13). Retail's own
/// ObjectId is its allocator's (588070 and 79890 in the captures), which the client only echoes.
static constexpr uint64_t kSocialComponentOffset = 131;
uint64_t social_component_guid(const std::string& client_key);

aoc::storage::pg::MailStore mail_store_{config_.require_database()};

/// What a claim's stored step leaves for its announcement (the 240 of its items), per connection.
struct MailPendingItems {
    aoc::items::InventorySnapshot before, after;
    std::string character;
};
std::map<std::string, MailPendingItems> mail_pending_items_;
/// The marketplace pays its sales by mail this run (AOC_MARKETPLACE_PROCEEDS=mail with the mail available): the sweep mails the
/// sales a `hold` run left owed.
bool mail_pays_sales_ = false;
static std::string new_mail_id();

/// IMailSink: the service's edges.
struct MailRelay final : aoc::net::IMailSink {
    GameServer& server;
    explicit MailRelay(GameServer& owner) : server(owner) {}
    bool send_controller_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override;
    bool send_component_block(const std::string& key, const aoc::protocol::emit::BunchWriter& block) override;
    aoc::protocol::emit::FIntrepidNetworkGUID component(const std::string& key) override;
    bool export_component(const std::string& key) override;
    std::optional<aoc::net::MailCharacter> character(const std::string& key) override;
    std::optional<double> distance_to(const std::string& key, const std::array<double, 3>& at) override;
    std::optional<std::string> client_of(const std::string& character) override;
    bool send_callout(const std::string& key, const std::string& text) override;
    std::optional<std::string> corrupted_refusal(const std::string& key) override;
    std::optional<std::string> corrupted_drop_return_refusal(const std::string& key,
                                                             const aoc::items::ItemInstance& item) override;
    std::vector<aoc::storage::pg::MailRow> headers(const std::string& character, size_t limit) override;
    std::optional<aoc::storage::pg::MailRow> mail(const std::string& character, const std::string& id) override;
    int32_t unread(const std::string& character) override;
    std::vector<aoc::storage::pg::MailStore::Flagged> or_flags(const std::string& character, const std::vector<std::string>& ids,
                                                               uint32_t bits, bool skip_attached) override;
    aoc::net::MailClaimed store_claim(const aoc::net::MailClaimOrder& order) override;
    void announce_items(const std::string& key) override;
    void announce_copper(const std::string& key, uint64_t copper) override;
    std::vector<std::string> sweep() override;
    std::string new_item_id() override;
    int64_t now_ms() override;
    double steady_seconds() override;
};
MailRelay mail_relay_{*this};
std::optional<aoc::net::Mail> mail_;
void mail_start();
bool mail_available() const;
bool mail_export(const std::string& client_key);
bool handle_mailbox_interact(ClientState& cs, const std::string& client_key,
                             const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);
bool handle_mail_component_rpc(const std::string& key, const uint8_t* data, size_t pos, size_t end);
void mail_heal(ClientState* cs, const std::string& character);
aoc::net::MailStored mail_failure(const std::exception& failure, ClientState* cs, const std::string& character, bool no_room);
aoc::net::MailClaimed mail_store_claim(const aoc::net::MailClaimOrder& order);
void mail_announce_items(const std::string& client_key);
void mail_announce_copper(const std::string& client_key, uint64_t copper);
bool mail_deliver(aoc::storage::pg::MailRow mail);
static aoc::storage::pg::MailRow system_mail(const std::string& character, std::string title, std::string body,
                                             int64_t now_ms);
static aoc::storage::pg::MailRow sold_mail(const std::string& seller, int32_t quantity, const std::string& item,
                                           const std::string& node, uint64_t subtotal, int64_t sold_ms);
std::vector<std::string> mail_sweep();
