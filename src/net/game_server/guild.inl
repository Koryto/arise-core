// Included inside GameServer (game_server.h), after warehouse.inl.
//
// The guilds (src/features/guilds/net/guild_service.h, docs/guilds.md "Storage", "Creation"): the server's side of IGuildSink, the registry
// and the store the service works on, and the entrances -- the login (replicate_stat_array: the guild state after the alignments), the
// connection's teardown, the dev command `!guild` and, from the client, the guild component's own RPCs (dispatch_client_rpcs).
// The decisions are the service's; this file is the sends, the database and the inventory. Replay and relay modes never build the
// service: every entrance checks `guild_service_`.
//
// The component is a stably named subobject of the player's pawn, exported once per connection at login (the client needs its NetGUID to
// send ServerCreateGuild and the like to it), under the pawn the way the AlignmentComponent is.

/// The guild component of the pawn: past the AlignmentComponent (127), at an offset the warehouse's dynamic range (128..254, even) and the
/// resource bags' (26..224, even) never mint.
static constexpr uint64_t kGuildComponentOffset = 129;
uint64_t guild_component_guid(const std::string& client_key) {
    return allocate_player_block(client_key).base + kGuildComponentOffset;
}

aoc::guilds::GuildRegistry guild_registry_;
std::optional<aoc::storage::pg::GuildStore> guild_store_;
std::optional<aoc::guilds::GuildCatalog> guild_catalog_;                    // design/guilds.json
std::optional<aoc::storage::pg::GuildProgressStore> guild_progress_store_;  // level, XP and points, written in batches

/// IGuildSink: the service's edges.
struct GuildRelay final : aoc::guilds::IGuildSink {
    GameServer& server;
    explicit GuildRelay(GameServer& owner) : server(owner) {}
    std::optional<aoc::guilds::GuildCharacter> character(const std::string& key) override { return server.guild_character(key); }
    std::vector<aoc::protocol::emit::Alignment> alignments(const std::string& key) override { return server.pawn_alignments(key); }
    bool export_component(const std::string& key) override { return server.guild_export(key); }
    bool send_state(const std::string& key, const aoc::protocol::emit::GuildComponentState& state,
                    const std::vector<aoc::protocol::emit::Alignment>& alignments) override {
        return server.guild_send_state(key, state, alignments);
    }
    bool send_guild_data(const std::string& key, const aoc::protocol::emit::GuildComponentState& state) override {
        return server.guild_send_data(key, state);
    }
    std::optional<std::string> client_of(const std::string& character_id) override { return server.guild_client_of(character_id); }
    void queue_progress(const aoc::guilds::GuildRecord& guild) override {
        if (server.guild_progress_store_) server.guild_progress_store_->add(guild);
    }
    bool store_skills(const aoc::guilds::GuildRecord& guild) override { return server.guild_store_skills(guild); }
    bool send_component_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override {
        return server.guild_send_rpc(key, field, parameters);
    }
    bool send_controller_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override {
        auto* cs = server.clients_.find(key);
        return cs && server.send_controller_rpc(*cs, cs->addr, key, field, parameters).has_value();
    }
    bool send_callout(const std::string& key, const aoc::protocol::emit::Callout& callout) override {
        return server.send_stamped_callout(key, callout);
    }
    bool holds_scroll(const std::string& key) override { return server.guild_holds_scroll(key); }
    aoc::guilds::GuildErrorType store_new_guild(const std::string& key, const aoc::guilds::GuildRecord& guild, bool consume_scroll) override {
        return server.guild_store_new(key, guild, consume_scroll);
    }
    bool store_disband(const aoc::guilds::Guid& guild, const std::optional<MemberCooldown>& cooldown) override {
        std::vector<std::string> prior_members;
        if (const auto* rec = server.guild_registry_.find(guild)) {
            prior_members.reserve(rec->members.size());
            for (const auto& m : rec->members) prior_members.push_back(m.character_id);
        }
        const bool ok = server.guild_store_disband(guild, cooldown);
        if (ok) {
            const double now = server.synchronized_seconds();
            for (const auto& cid : prior_members) server.recent_allies_.note_left_guild(cid, guild, now);
        }
        return ok;
    }
    std::optional<std::string> client_by_name(const std::string& name) override {
        // The party's lookup (game_server.cpp PartyRelay::player_by_name): the ASCII-folded name of a seated character on a real connection, a bot skipped.
        const auto player = server.party_relay_.player_by_name(name);
        return player ? std::optional<std::string>(player->key) : std::nullopt;
    }
    /// The guild's leader, ranks and members and the optional cooldown in ONE transaction (GuildStore::save_membership, ::set_cooldown); like
    /// store_arrangement, a failure rolls back and stores nothing.
    bool store_membership(const aoc::guilds::GuildRecord& guild, const std::optional<MemberCooldown>& cooldown) override {
        try {
            auto session = server.config_.require_database().session();
            aoc::storage::pg::Transaction transaction(session);
            aoc::storage::pg::GuildStore::save_membership(session, guild);
            if (cooldown) aoc::storage::pg::GuildStore::set_cooldown(session, cooldown->character_id, cooldown->until);
            transaction.commit();
            return true;
        } catch (const std::exception& ex) {
            spdlog::warn("[Guild] The members of \"{}\" could not be stored: {}", guild.name, ex.what());
            return false;
        }
    }
    bool online(const std::string& character_id) override { return server.guild_online(character_id); }
    uint8_t class_number(const std::string& class_name) override { return aoc::net::PartyFrame::class_number(class_name); }
    aoc::guilds::Guid new_guid() override {
        // aoc::util::random_seed64: the standard random device returns zero words on some CPUs (util/random_hex.h).
        aoc::guilds::Guid guid{};
        for (auto& word : guid) word = static_cast<uint32_t>(aoc::util::random_seed64());
        return guid;
    }
    int64_t now_unix() override {
        return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }
    void reply(const std::string& key, const std::string& text) override { server.cast_relay_.reply(key, text); }
    void guild_changed(const std::string& character_id, const std::string& guild_name) override {
        std::optional<aoc::world::PlayerBodyGroup> alignment;
        if (const auto* guild = server.guild_registry_.guild_of(character_id))
            alignment = aoc::world::PlayerBodyGroup{aoc::guilds::GuildService::kGuildMemberAlignment, guild->guid};
        server.remote_players_.guild_changed(server.clients_, character_id, guild_name, alignment);
    }
    void member_left_guild(const std::string& character_id, const aoc::guilds::Guid& guild) override {
        server.recent_allies_.note_left_guild(character_id, guild, server.synchronized_seconds());
    }
};
GuildRelay guild_relay_{*this};
std::optional<aoc::guilds::GuildService> guild_service_;

/// IGuildStorageSink (features/guilds/net/guild_storage_service.h): the Guild Storage Clerk's edges. Every move with the bags rides the
/// warehouse's commit path (warehouse.inl `carried_commit` with EquipmentService::exchange_carried): the guild's container rows and the ledger
/// rows are the companion of the inventory save, ONE transaction.
std::optional<aoc::guilds::GuildStorageCatalog> guild_storage_catalog_;
std::optional<aoc::storage::pg::GuildStorageStore> guild_storage_store_;
struct GuildStorageRelay final : aoc::guilds::IGuildStorageSink {
    using Location = aoc::net::world_state::WarehouseLocation;
    using Commit = aoc::net::world_state::Commit;
    GameServer& server;
    explicit GuildStorageRelay(GameServer& owner) : server(owner) {}
    std::optional<aoc::guilds::GuildCharacter> character(const std::string& key) override { return server.guild_character(key); }
    std::optional<std::string> probation(const std::string& key) override { return server.probation_refusal(key, "use the guild storage"); }
    std::optional<std::string> corrupted_refusal(const std::string& key) override {
        return server.corrupted_service_refusal(key, "use the guild storage");
    }
    std::optional<std::string> corrupted_drop_return_refusal(const std::string& key,
                                                             const aoc::items::ItemInstance& item) override {
        return server.corrupted_drop_return_refusal(key, item);
    }
    void send_callout(const std::string& key, const std::string& text) override { server.send_player_callout(key, text); }
    std::optional<std::map<uint64_t, aoc::guilds::StorageSlots>> load_containers(const std::string& guild, uint64_t node) override {
        try {
            return server.guild_storage_store_->load(guild, node);
        } catch (const std::exception& ex) {
            spdlog::warn("[GuildStorage] The containers of {} at {:#x} could not be read: {}", guild, node, ex.what());
            return std::nullopt;
        }
    }
    bool guild_has_items(const std::string& guild) override {
        try {
            return server.guild_storage_store_->has_items(guild);
        } catch (const std::exception& ex) {
            spdlog::warn("[GuildStorage] Whether {} keeps items could not be read: {}", guild, ex.what());
            return true;
        }
    }
    std::optional<std::vector<aoc::guilds::LedgerEntry>> load_ledger(const std::string& guild) override {
        try {
            return server.guild_storage_store_->load_ledger(guild);
        } catch (const std::exception& ex) {
            spdlog::warn("[GuildStorage] The ledger of {} could not be read: {}", guild, ex.what());
            return std::nullopt;
        }
    }
    bool send_pawn_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& p) override {
        auto* cs = server.clients_.find(key);
        return cs && server.send_pawn_rpc(*cs, cs->addr, key, field, p);
    }
    bool send_component_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& p) override {
        return server.guild_send_rpc(key, field, p);
    }
    bool send_controller_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& p) override {
        auto* cs = server.clients_.find(key);
        return cs && server.send_controller_rpc(*cs, cs->addr, key, field, p).has_value();
    }
    std::optional<Location> carried_location(const std::string&, uint8_t location, uint32_t slot) override {
        if (location == aoc::guilds::kLocationBackpack) return Location{Location::Kind::Backpack, {}, slot};
        if (location >= aoc::guilds::kLocationResource0 && location <= aoc::guilds::kLocationResource2)
            return Location{Location::Kind::ResourceBag, aoc::items::kResourceBagSlots[location - aoc::guilds::kLocationResource0], slot};
        return std::nullopt;
    }
    std::optional<aoc::items::ItemInstance> carried(const std::string& key, const Location& at) override { return server.warehouse_carried(key, at); }
    bool is_resource(const aoc::items::ItemVariant& variant) override { return server.equipment_service().is_resource(variant); }
    bool is_personal(const aoc::items::ItemInstance& item) override { return aoc::items::custom_item_of(server.custom_items_, item) != nullptr; }
    uint32_t max_stack(const aoc::items::ItemVariant& variant) override { return server.equipment_service().max_stack_of(variant); }
    uint32_t carried_max_stack(const std::string& key, const Location& at, const aoc::items::ItemVariant& variant) override {
        return server.warehouse_carried_max_stack(key, at, variant);
    }
    std::string new_instance_id() override { return GameServer::random_item_instance_id(); }
    Commit store_arrangement(const aoc::guilds::GuildStorageWrite& write) override {
        try {
            auto session = server.config_.require_database().session();
            aoc::storage::pg::Transaction transaction(session);
            companion(write)(session);
            transaction.commit();
            return Commit::Done;
        } catch (const std::exception& ex) {
            spdlog::warn("[GuildStorage] A move in {:#x} could not be stored: {}", write.container, ex.what());
            return aoc::net::CharacterPersistence::nothing_committed(ex) ? Commit::Failed : Commit::Unknown;
        }
    }
    /// The warehouse's carried path (warehouse_commit): EquipmentService::exchange_carried saves the bags, the guild's container and its ledger
    /// rows are the companion of that save.
    Commit exchange(const std::string& key, const std::vector<aoc::net::world_state::CarriedTake>& takes,
                    const std::vector<aoc::net::world_state::CarriedPut>& puts, const aoc::guilds::GuildStorageWrite& write) override {
        const auto state = server.character_states_.snapshot(key);
        if (!state) return Commit::Failed;
        bool in_doubt = false;
        const bool done = server.carried_commit(key, companion(write), [&] {
            std::vector<aoc::items::InventorySession::Take> taken;
            for (const auto& take : takes) taken.push_back({take.instance_id, take.quantity});
            std::vector<aoc::items::EquipmentService::CarriedPut> placed;
            for (const auto& put : puts) placed.push_back({GameServer::warehouse_container(put.to), put.to.slot, put.item, put.onto});
            return server.postgres_inventory().with_reason({takes.empty() ? aoc::storage::pg::ItemReason::GuildWithdraw : aoc::storage::pg::ItemReason::GuildDeposit}, [&] {
                return server.equipment_service().exchange_carried(state->identity.id, state->identity.class_name, kBackpackStorage.capacity, taken, placed);
            });
        }, "GuildStorage", &in_doubt);
        return done ? Commit::Done : in_doubt ? Commit::Unknown : Commit::Failed;
    }
    bool send_inventory_events(const std::string& key, const std::string&) override { return server.warehouse_send_inventory_events(key); }
    int64_t now_unix() override {
        return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }

private:
    static std::function<void(aoc::storage::pg::Session&)> companion(const aoc::guilds::GuildStorageWrite& write) {
        return [&write](aoc::storage::pg::Session& session) {
            aoc::storage::pg::GuildStorageStore::write_container(session, write.guild, write.node, write.container, write.slots);
            for (const auto& row : write.ledger) aoc::storage::pg::GuildStorageStore::append_ledger(session, write.guild, row);
        };
    }
};
GuildStorageRelay guild_storage_relay_{*this};
std::optional<aoc::guilds::GuildStorageService> guild_storage_service_;

/// IGuildBankSink (features/guilds/net/guild_bank_service.h): the guild bank's edges. A transfer is GuildBankStore::transfer, ONE transaction with the
/// wallet (economy.adjust, then guild.bank_adjust); the character's purse takes the stored balance and the wallet goes out only after the commit,
/// the way warehouse_purchase does it.
std::optional<aoc::storage::pg::GuildBankStore> guild_bank_store_;
struct GuildBankRelay final : aoc::guilds::IGuildBankSink {
    GameServer& server;
    explicit GuildBankRelay(GameServer& owner) : server(owner) {}
    std::optional<aoc::guilds::GuildCharacter> character(const std::string& key) override { return server.guild_character(key); }
    std::optional<std::string> probation(const std::string& key) override { return server.probation_refusal(key, "use the guild bank"); }
    std::optional<std::string> corrupted_refusal(const std::string& key) override {
        return server.corrupted_service_refusal(key, "use the guild bank");
    }
    void send_callout(const std::string& key, const std::string& text) override { server.send_player_callout(key, text); }
    std::optional<int64_t> wallet(const std::string& key) override {
        const auto id = server.warehouse_character_id(key);
        const auto state = server.character_states_.snapshot(key);
        if (!state || id.empty() || !server.stored_.wallet_restored(id)) return std::nullopt;  // not read yet: the service answers `wallet`
        const auto held = state->currencies.find(server.copper_currency());
        return held == state->currencies.end() ? 0 : static_cast<int64_t>(held->second);
    }
    std::optional<aoc::guilds::BankBalances> transfer(const std::string& key, const std::string& guild, int64_t to_bank) override {
        auto* cs = server.clients_.find(key);
        const auto state = server.character_states_.snapshot(key);
        if (!cs || !state || state->identity.id.empty()) return std::nullopt;
        const auto& id = state->identity.id;
        aoc::guilds::BankBalances balances;
        try {
            balances = server.guild_bank_store_->transfer(guild, id, state->identity.name, server.copper_currency(), to_bank);
        } catch (const std::exception& ex) {
            spdlog::warn("[GuildBank] A transfer of {} copper for {} was not stored: {}", to_bank, key, ex.what());
            return std::nullopt;
        }
        server.stored_.apply_adjusted(id, server.copper_currency(), balances.wallet);
        if (const auto now = server.character_states_.snapshot(key)) server.replicate_wallet(*cs, cs->addr, key, *now);
        return balances;
    }
    std::vector<aoc::guilds::BankLedgerRow> ledger(const std::string& guild, int64_t before_id, int limit) override {
        try {
            return server.guild_bank_store_->ledger(guild, before_id, limit);
        } catch (const std::exception& ex) {
            spdlog::warn("[GuildBank] The ledger of {} could not be read: {}", guild, ex.what());
            return {};
        }
    }
    bool save_settings(const std::string& guild, int percent, int sources) override {
        try {
            server.guild_bank_store_->save_settings(guild, percent, sources);
            return true;
        } catch (const std::exception& ex) {
            spdlog::warn("[GuildBank] The tax settings of {} were not stored: {}", guild, ex.what());
            return false;
        }
    }
    std::optional<std::string> client_of(const std::string& character_id) override { return server.guild_client_of(character_id); }
    int64_t now_unix() override {
        return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }
    /// The mod channel's reply (ClientOutputStringToChatLog, 208) as answer_mod_request sends it, without a request: a client without the mod shows it nowhere.
    bool push(const std::string& key, const std::string& reply) override {
        auto* cs = server.clients_.find(key);
        return cs && server.send_controller_rpc(*cs, cs->addr, key, aoc::client_mod::kReplyField, aoc::client_mod::reply_parameters(reply)).has_value();
    }
};
GuildBankRelay guild_bank_relay_{*this};
std::optional<aoc::guilds::GuildBankService> guild_bank_service_;
aoc::client_mod::RequestGate mod_request_gate_;  // the mod channel's rate limit, every request (answer_mod_request)

/// Whether the character is in a guild, by the server's own registry (never by anything a client sent). False while the guilds are off: nobody is in one then.
bool in_guild(const std::string& character_id) const { return guild_registry_.guild_of(character_id) != nullptr; }

/// What storing a taxed copper income left: the character's purse after it, the copper it was credited (`net`) and the share that went to its guild's bank.
struct TaxedIncome {
    uint64_t purse = 0;
    int64_t net = 0;
    int64_t tax = 0;
};

/// A copper income of the character -- a vendor sale or a trade crate sale, the only incomes that pay copper and are taxed (docs/guilds.md "The tax";
/// loot and quests pay Glint items, loot-box copper is not taxed) -- stored together with its `goods` like CharacterPersistence::store_with_money, the
/// guild's share of it in the same transaction: economy.adjust(income - share) first, then `also` (a row of the same event, may be empty), then
/// guild.bank_adjust with a ledger row of `kind` (the lock order is the wallet row, then the bank row). All of it commits or none of it does. The bank's
/// cached balance is adopted after the commit. `source` is a BankSource bit. With the guild bank off, for a character in no guild, a source that is
/// switched off, a share of 0 or a member on probation (`client_key` is its connection) it is exactly store_with_money(+income). Throws what store_with_money throws, nothing stored.
/// `reason` is the money ledger's reason of the income's wallet leg; the bank's row (`kind`) shares its transfer id.
TaxedIncome store_taxed_income(const std::string& client_key, const std::string& id, const std::string& name, int source, std::string_view kind, int64_t income,
                               aoc::storage::pg::MoneyReason reason, const std::function<void()>& goods, const std::function<void(aoc::storage::pg::Session&)>& also = {}) {
    // A member on probation (docs/accounts.md "Probation") pays no tax: the bank is closed to it, and the full income stays with the member.
    const auto share = guild_bank_service_ ? guild_bank_service_->tax_for(id, source, income, client_key) : std::nullopt;
    const int64_t to_bank = share ? share->to_bank : 0;
    int64_t bank_after = 0;
    TaxedIncome out;
    out.net = income - to_bank;
    out.tax = to_bank;
    out.purse = stored_.store_with_money(postgres_inventory(), id, {{copper_currency(), out.net, {reason}}}, goods,
                                         [&](aoc::storage::pg::Session& session) {
                                             if (also) also(session);
                                             if (share) bank_after = aoc::storage::pg::GuildBankStore::tax(session, share->guild, id, name, to_bank, kind);
                                         }).front();
    if (share) {  // committed
        guild_bank_service_->adopt(share->guild, bank_after);
        const auto* guild = guild_registry_.guild_of(id);
        spdlog::info("[GuildBank] {} pays {} of {} copper ({}) to {}", name, to_bank, income, kind, guild ? guild->name : share->guild);
    }
    return out;
}

/// Native mode, after the database is up: the guild rules (design/guilds.json), every guild into the registry, the progress writer, then the
/// service. Rules or a guild table that cannot be read leave the service off (a warning), never half on: a server that does not know its guilds
/// would let a name be taken twice.
void guild_start() {
    try {
        guild_catalog_.emplace(aoc::guilds::GuildCatalog::load(config_.design_directory / "guilds.json"));
        // Our tuning, not retail's (docs/dev-settings.md): 0 drops the cooldown a leave or a kick starts. One a character already has stays in
        // guild.cooldowns until it runs out.
        if (aoc::config::dev_settings::uint("AOC_GUILD_LEAVE_COOLDOWN") == 0) guild_catalog_->cooldown_seconds = 0;
        guild_store_.emplace(config_.require_database());
        guild_registry_.load(guild_store_->load_all());
        guild_progress_store_.emplace(config_.require_database().url(),
                                      std::chrono::seconds(aoc::config::dev_settings::uint("AOC_GUILD_XP_FLUSH_INTERVAL_S")));
    } catch (const std::exception& ex) {
        spdlog::error("[Guild] The guilds could not be read ({}); guilds are off", ex.what());
        guild_store_.reset();
        guild_progress_store_.reset();
        guild_catalog_.reset();
        return;
    }
    guild_service_.emplace(guild_relay_, guild_registry_, *guild_catalog_);
    // #1786: guilds levelled on the per-level records are set down to their curve level, stored through the progress store (no login yet).
    if (const auto corrected = guild_service_->correct_levels()) spdlog::info("[Guild] {} guilds set down to their curve level (#1786)", corrected);
    // The earner's line after a guild XP grant, Social/PlayerGuildExperience (GuildService::experience_callout): on unless AOC_GUILD_XP_LINE=0.
    guild_service_->set_experience_line(aoc::config::dev_settings::uint("AOC_GUILD_XP_LINE") == 1);
    spdlog::info("[Guild] {} guilds loaded", guild_registry_.size());
    // The guild bank (docs/guilds.md "Guild bank"): every balance read once, then cached. Off with AOC_GUILD_BANK=0, or when the balances cannot be read
    // (the mod's requests are then answered `bank:error off` and a disband is not held back).
    if (aoc::config::dev_settings::uint("AOC_GUILD_BANK") == 1) {
        try {
            guild_bank_store_.emplace(config_.require_database());
            guild_bank_service_.emplace(guild_registry_, guild_bank_relay_, guild_bank_store_->balances(), guild_bank_store_->settings());
            spdlog::info("[GuildBank] The guild bank is on");
            // AOC_GUILD_BANK_CLOSES_AT (docs/guilds.md "Guild bank", "Closing"): 0 = not closing.
            guild_bank_service_->set_closes_at(aoc::config::dev_settings::uint("AOC_GUILD_BANK_CLOSES_AT"));
        } catch (const std::exception& ex) {
            spdlog::warn("[GuildBank] The guild bank is off: {}", ex.what());
            guild_bank_service_.reset();
            guild_bank_store_.reset();
        }
    }
    // The Guild Storage Clerk: its design data and the store; without either the clerk's choice does nothing (a warning), guilds stay on.
    try {
        guild_storage_catalog_.emplace(aoc::guilds::GuildStorageCatalog::load((config_.design_directory / "guild-storage.json").string()));
        guild_storage_store_.emplace(config_.require_database());
        guild_storage_service_.emplace(*guild_storage_catalog_, guild_registry_, guild_storage_relay_, &design_catalogs().definitions);
        spdlog::info("[GuildStorage] {} nodes with a guild storage", guild_storage_catalog_->node_count());
    } catch (const std::exception& ex) {
        spdlog::warn("[GuildStorage] The guild storage is off: {}", ex.what());
        guild_storage_service_.reset();
    }
    // A guild goes only empty: the bank's copper and the storage's items would cascade away with it. Each is checked while its service is on.
    guild_service_->set_disband_guard([this](const aoc::guilds::Guid& guild) -> std::string {
        if (guild_bank_service_ && !guild_bank_service_->may_disband(guild)) return aoc::guilds::GuildService::kBankHoldsGold;
        if (guild_storage_service_ && !guild_storage_service_->is_empty(guild)) return aoc::guilds::GuildService::kStorageHoldsItems;
        return {};
    });
}

std::optional<aoc::guilds::GuildCharacter> guild_character(const std::string& key) {
    const auto state = character_states_.snapshot(key);
    if (!state) return std::nullopt;
    aoc::guilds::GuildCharacter who;
    who.id = state->identity.id;
    who.name = state->identity.name;
    who.guid = aoc::protocol::emit::CharacterGuidCodec::parse(state->identity.id).value_or(aoc::guilds::Guid{});
    who.class_name = state->identity.class_name;
    who.level = static_cast<uint8_t>(std::min<uint32_t>(state->identity.level, 255));
    return who;
}

bool guild_export(const std::string& key) {
    namespace emit = aoc::protocol::emit;
    auto* cs = clients_.find(key);
    if (!cs) return false;
    auto entry = emit::ExportEntry::asset(guild_component_guid(key), "GuildComponent");
    entry.outer = std::make_unique<emit::ExportEntry>();
    entry.outer->guid = player_guid(allocate_player_block(key).pawn);
    std::vector<emit::ExportEntry> entries;
    entries.push_back(std::move(entry));
    emit::BunchWriter exports;
    emit::PackageMapExporter::write_export_section(exports, entries);
    return send_export_bunch(*cs, cs->addr, key, kPawnChannel, exports);
}

bool guild_send_state(const std::string& key, const aoc::protocol::emit::GuildComponentState& state,
                      const std::vector<aoc::protocol::emit::Alignment>& alignments) {
    namespace emit = aoc::protocol::emit;
    auto* cs = clients_.find(key);
    if (!cs) return false;
    const auto block = emit::GuildDataCodec::component_block({guild_component_guid(key), 0, 0}, state);
    if (!send_pawn_blocks(*cs, cs->addr, key, block)) return false;
    const bool sent = send_pawn_blocks(*cs, cs->addr, key,
                                       emit::AlignmentCodec::alignments_block(alignment_component_guid(key), alignments,
                                                                              pawn_alignment_timers(key)));
    if (sent) {
        refresh_mount_alignment(key);
        remote_players_.reread_alignments(clients_, key, {aoc::guilds::GuildService::kGuildMemberAlignment});
    }
    return sent;
}

bool guild_send_data(const std::string& key, const aoc::protocol::emit::GuildComponentState& state) {
    auto* cs = clients_.find(key);
    if (!cs) return false;
    return send_pawn_blocks(*cs, cs->addr, key, aoc::protocol::emit::GuildDataCodec::component_block({guild_component_guid(key), 0, 0}, state));
}

std::optional<std::string> guild_client_of(const std::string& character_id) {
    for (auto& [key, cs] : clients_)
        if (cs.char_id == character_id) return key;
    return std::nullopt;
}

/// A skill purchase or respec: the guild's progress and its whole rank set in one transaction (GuildProgressStore::save_now).
bool guild_store_skills(const aoc::guilds::GuildRecord& guild) {
    if (!guild_progress_store_) return false;
    try {
        guild_progress_store_->save_now(guild);
        return true;
    } catch (const std::exception& ex) {
        spdlog::warn("[Guild] The skills of \"{}\" could not be stored: {}", guild.name, ex.what());
        return false;
    }
}

/// Experience of the type a reward table names (RewardExperienceEntry::type): "GuildActivity" is the guild's. The amount is the entry's expression
/// priced by guild_activity_amount: a plain number (the Seals of Valor: 1, 10 ... 100000, through Guild_SealOfValor_XP) or
/// GetActivatedItemRarity() on one of the three valor curves (Medallion, Trophy, Lawless). Anything else is logged and skipped.
/// False for another type, which is the caller's. A character in no guild earns nothing. `activated_rarity` is the used item's tier (0..5).
bool guild_activity_experience(const std::string& client_key, const std::string& type, const std::string& expression, const std::string& source,
                               uint64_t context = 0, uint8_t activated_rarity = 0) {
    if (type != "GuildActivity") return false;
    const auto amount = aoc::guilds::guild_activity_amount(expression, context, activated_rarity);
    if (!amount) {
        spdlog::warn("[Guild] {} names {} experience as the expression \"{}\", which this server cannot price: skipped", source, type, expression);
        return true;
    }
    // The operator's live xp_guild factor (features/live_rates). Here and not in GuildService::grant_experience, which `!guild xp` shares.
    const auto earned = static_cast<uint64_t>(aoc::live_rates::scaled(static_cast<int64_t>(*amount), aoc::live_rates::Rate::XpGuild));
    if (earned == 0) return true;   // the factor is 0: nothing to grant, and not a character in no guild
    if (!guild_service_ || !guild_service_->grant_experience(client_key, earned, source))
        spdlog::info("[Guild] {} would earn {} guild XP, but the character is in no guild", source, earned);
    return true;
}

bool guild_send_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) {
    auto* cs = clients_.find(key);
    if (!cs) return false;
    return send_pawn_blocks(*cs, cs->addr, key,
                            aoc::protocol::emit::GuildRpcCodec::block({guild_component_guid(key), 0, 0}, field, parameters));
}

bool guild_online(const std::string& character_id) {
    for (auto& [key, cs] : clients_)
        if (cs.char_id == character_id) return true;
    return false;
}

bool guild_holds_scroll(const std::string& key) {
    const auto state = character_states_.snapshot(key);
    if (!state) return false;
    try {
        const auto inventory = inventory_repository().load(state->identity.id);
        if (!inventory) return false;
        const auto is_scroll = [](const aoc::items::ItemInstance& stack) {
            return stack.variant.item_id == aoc::guilds::kCreationScroll && stack.quantity > 0;
        };
        for (const auto& [slot, stack] : inventory->backpack)
            if (is_scroll(stack)) return true;
        for (const auto& [bag, cells] : inventory->resource_bags)
            for (const auto& [cell, stack] : cells)
                if (is_scroll(stack)) return true;
    } catch (const std::exception& ex) {
        spdlog::warn("[Guild] The bags of {} could not be read: {}", key, ex.what());
    }
    return false;
}

/// The guild, its ranks and its founder in ONE transaction -- with `consume_scroll` the same one that takes the scroll
/// (take_story_items: the inventory save, the guild as its companion), without it a transaction of its own. A refusal stores neither.
aoc::guilds::GuildErrorType guild_store_new(const std::string& key, const aoc::guilds::GuildRecord& guild, bool consume_scroll) {
    using Error = aoc::guilds::GuildErrorType;
    auto* cs = clients_.find(key);
    const auto state = character_states_.snapshot(key);
    if (!cs || !state || !guild_store_) return Error::General;
    std::string refused;  // what the database said to the guild's insert
    const auto write = [&](aoc::storage::pg::Session& session) {
        try {
            aoc::storage::pg::GuildStore::create(session, guild);
        } catch (const aoc::storage::pg::DatabaseError& error) {
            refused = error.what();
            throw;
        }
    };
    const auto why = [&]() {
        // The unique indexes of migration 38 name themselves in the message; the registry checked both first, so this is a race.
        if (refused.find("guilds_name_lower") != std::string::npos) return Error::GuildNameTaken;
        if (refused.find("members_pkey") != std::string::npos) return Error::AlreadyInAGuild;
        return Error::General;
    };
    try {
        if (consume_scroll) {
            const auto outcome = take_story_items(*cs, key, *state, aoc::guilds::kCreationScroll, 1, false, "guild creation", write);
            if (outcome.rfind("x", 0) != 0) {
                spdlog::warn("[Guild] {}'s guild was not stored, the scroll stays: {}", state->identity.name, outcome);
                return why();
            }
        } else {
            auto session = config_.require_database().session();
            aoc::storage::pg::Transaction transaction(session);
            write(session);
            transaction.commit();
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Guild] {}'s guild was not stored: {}", state->identity.name, ex.what());
        return why();
    }
    return Error::None;
}

/// The delete and the optional cooldown in ONE transaction (like store_membership); false when there was no such guild, then nothing is stored.
bool guild_store_disband(const aoc::guilds::Guid& guild, const std::optional<aoc::guilds::IGuildSink::MemberCooldown>& cooldown) {
    if (!guild_store_) return false;
    try {
        auto session = config_.require_database().session();
        aoc::storage::pg::Transaction transaction(session);
        if (!aoc::storage::pg::GuildStore::disband(session, guild)) return false;
        if (cooldown) aoc::storage::pg::GuildStore::set_cooldown(session, cooldown->character_id, cooldown->until);
        transaction.commit();
        return true;
    } catch (const std::exception& ex) {
        spdlog::warn("[Guild] A guild could not be deleted: {}", ex.what());
        return false;
    }
}

/// The Guild Creation scroll was used (note_item_use, consumables.inl): activation action 13 OpenGuildCreationMenu asks for the panel.
void guild_item_used(const std::string& key) {
    if (!guild_service_) {
        spdlog::info("[Guild] {} used the Guild Creation scroll, but guilds are off (native mode with a readable guild table only)", key);
        return;
    }
    guild_service_->open_creation_panel(key);
}

/// A content block addressed to a subobject (dispatch_client_rpcs): the guild component's own RPCs go to the service, which logs every one
/// with its bits and answers ServerCreateGuild. `pos` is just past the block's two flag bits; `end` the end of the bunch. False when the block
/// is another subobject's.
bool handle_guild_component_rpc(const std::string& key, const uint8_t* data, size_t pos, size_t end) {
    if (!guild_service_ || pos < 2) return false;
    const auto call = aoc::protocol::emit::GuildRpcCodec::read_call(data, end, pos - 2);
    if (!call || call->object.ObjectId != guild_component_guid(key)) return false;
    if (call->field == aoc::protocol::emit::GuildRpcCodec::kServerRequestGuildStorageLedger && guild_storage_service_) {
        guild_storage_service_->on_ledger_request(key);  // the open window's second request (open_guild_storage.pcap pkt121)
        return true;
    }
    if (call->field == aoc::protocol::emit::GuildRpcCodec::kServerSendMessageToGuild && answer_mod_request(key, *call, data, end))
        return true;
    guild_service_->on_component_call(key, *call, data, end);
    return true;
}

/// A ServerSendMessageToGuild whose message is the Arise client mod's request ("arise:...", features/client_mod/wire/mod_channel.h):
/// answered with ClientOutputStringToChatLog (208), which the client shows nowhere. "bank:..." requests are the guild bank's, "gm:..." the GM item
/// window's (features/gm_items; answered only to a game master character, the flag `!giveitem` is gated by), "lists:..." the lists the mod appends to
/// (DesignLibrary::list_additions), "rcosts:..." the server-patched recipe general costs (DesignLibrary::recipe_cost_patches). False when the message
/// is not the mod's.
bool answer_mod_request(const std::string& key, const aoc::protocol::emit::GuildRpcCall& call, const uint8_t* data, size_t end) {
    const auto message = aoc::protocol::emit::GuildRpcCodec::read_message(data, call.parameters_pos + call.parameter_bits, call.parameters_pos);
    const auto request = message ? aoc::client_mod::request_of(message->text) : std::nullopt;
    if (!request) return false;
    auto* cs = clients_.find(key);
    const bool bank = request->starts_with("bank:");
    const bool gm = request->starts_with("gm:");
    const bool lists = request->starts_with("lists:");
    const bool rcosts = request->starts_with("rcosts:");
    const bool shop = request->starts_with("shop:");
    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    std::string reply;
    if (!mod_request_gate_.admit(key, now_ms)) {
        // Refused before anything is read or logged at info: a flood costs one debug line each (request_gate.h).
        reply = bank ? "bank:error busy" : gm ? "gm:error busy" : lists ? "lists:error busy" : rcosts ? "rcosts:error busy" : shop ? "shop:error busy" : "error busy";
        if (cs) send_controller_rpc(*cs, cs->addr, key, aoc::client_mod::kReplyField, aoc::client_mod::reply_parameters(reply));
        spdlog::debug("[ClientMod] {} asks again within {} ms: busy", key, aoc::client_mod::RequestGate::kMinGapMs);
        return true;
    }
    if (bank) {
        reply = guild_bank_service_ ? guild_bank_service_->handle(key, request->substr(5)) : "bank:error off";  // guild_bank_service.h
    } else if (gm) {
        // The grant is `!giveitem`'s (grant_item_stacks); handle() checks the flag first and never throws (gm_item_service.h).
        const auto state = character_states_.snapshot(key);
        reply = aoc::gm_items::handle(*request, design_catalogs().definitions, state && state->identity.game_master,
                                      [&](uint64_t item, uint32_t quantity, std::optional<uint32_t> quality) {
                                          if (!cs || !state) throw std::runtime_error("no session");
                                          // The development account on a local dev instance: the GM flag decides (game_server.h).
                                          if (!development_account_gm(*cs) && !gm_permissions_.allows(cs->account, "items.give"))
                                              throw std::runtime_error("items.give permission required");
                                          const auto result = grant_item_stacks(*cs, state->identity.id, item, quantity, quality);
                                          return aoc::gm_items::Granted{result.value("container", std::string("backpack")), result.value("slot", 0)};
                                      });
    } else if (lists) {
        reply = catalogs_.list_additions(config_.design_directory).answer(*request);  // never throws and never says busy: the gate above is the channel's (list_additions.h)
    } else if (rcosts) {
        reply = catalogs_.recipe_cost_patches(config_.design_directory).answer(*request);  // never throws and never says busy: the gate above is the channel's (recipe_cost_patches.h)
    } else if (shop) {
        reply = handle_shop_mod_request(key, *request);
    } else {
        reply = aoc::client_mod::answer(*request);
    }
    const bool sent = cs && send_controller_rpc(*cs, cs->addr, key, aoc::client_mod::kReplyField,
                                                aoc::client_mod::reply_parameters(reply)).has_value();
    spdlog::info("[ClientMod] {} asks '{}': '{}' {}", key, aoc::anticheat::escape_log_text(*request), aoc::anticheat::escape_log_text(reply, 160), sent ? "sent (208)" : "COULD NOT BE SENT");
    return true;
}

/// The pawn's 169 ServerOpenGuildStorage(node), 168 ServerOpenGuildResourceStorage(node) and 153 ServerCloseGuildStorage, and the controller's 810 ServerRequestStorageServiceEvent
/// (dispatch_client_rpcs, native mode only). `bit_count` is the end of the RPC's parameters.
void handle_guild_storage_rpc(const std::string& key, uint32_t field, const uint8_t* data, size_t bit_count, size_t pos) {
    using Codec = aoc::protocol::emit::GuildStorageCodec;
    if (!guild_storage_service_) return spdlog::info("[GuildStorage] {} sent {}, but the guild storage is off", key, field);
    if (field == Codec::kOpenGuildStorage) {
        const auto node = Codec::read_open(data, bit_count, pos);
        if (!node) return spdlog::warn("[GuildStorage] 169 from {} could not be read", key);
        guild_storage_service_->on_open(key, *node);
    } else if (field == Codec::kOpenGuildResourceStorage) {
        const auto node = Codec::read_open_resource(data, bit_count, pos);
        if (!node) return spdlog::warn("[GuildStorage] 168 from {} could not be read", key);
        guild_storage_service_->on_open_resource(key, *node);
    } else if (field == Codec::kCloseGuildStorage) {
        guild_storage_service_->on_close(key);
    } else if (field == Codec::kRequestStorageServiceEvent) {
        const auto request = Codec::read_request(data, bit_count, pos);
        if (!request) return spdlog::warn("[GuildStorage] 810 from {} could not be read ({} bits)", key, bit_count - pos);
        guild_storage_service_->on_request(key, *request);
    }
}

/// Every pass: the guild storage the clerk offered is taken back once the player stands past AOC_ANTICHEAT_TUNING reach.interact_cm from that
/// clerk, or the clerk's place is not known -- `offered` was never cleared, as the warehouse's was not (docs/anticheat.md "Reach"). The window
/// is only ever opened by the clerk NPC, so it always has a position to measure; a session whose clerk was not said (0) is taken back at once.
/// Off with reach.enabled.
void settle_guild_storage(const ClientState& cs, const std::string& client_key) {
    if (!anticheat_tuning_.reach.enabled || !guild_storage_service_) return;
    const auto clerk = guild_storage_service_->clerk_of(client_key);
    if (!clerk) return;
    const auto distance = *clerk ? distance_to_trader(cs, *clerk) : std::nullopt;
    if (distance && *distance <= anticheat_tuning_.reach.interact_cm) return;
    guild_storage_service_->withdraw(client_key);
    // As settle_warehouse: walking off is closed, not reported; only a window held from farther than half again the reach is a finding.
    if (distance && *distance > 1.5 * anticheat_tuning_.reach.interact_cm)
        aoc::anticheat::report(aoc::anticheat::Kind::reach, client_key,
                               fmt::format("keeps the guild storage window {:.0f} cm from its clerk, past {:.0f}", *distance,
                                           anticheat_tuning_.reach.interact_cm));
    else if (!distance)
        spdlog::info("[GuildStorage] {}'s guild storage window is taken back: where the player or the clerk is is not known", client_key);
}

/// The Guild Storage Clerk's AR_ServiceNPC_GuildStorage (dialogue.inl): 198 for the node the NPC belongs to. False when it is another
/// response, the guild storage is off, or the character or the node cannot have it.
bool guild_storage_action_response(const std::string& key, const std::string& who, uint64_t response, uint64_t node, uint64_t clerk) {
    if (response != aoc::guilds::GuildStorageService::kClerkResponse || !guild_storage_service_) return false;
    if (!guild_storage_service_->open_window(key, node, clerk)) {
        // The reason is the service's own; with none, the window was offered and its 198 did not go out.
        const char* why = guild_storage_service_->open_refusal(key, node);
        spdlog::info("[GuildStorage] {} asks the Guild Storage Clerk of {:#x} for the storage; {}; refused", who, node,
                     why ? why : "the 198 could not be sent");
        return false;
    }
    spdlog::info("[GuildStorage] {} opens the guild storage of {:#x} (198)", who, node);
    return true;
}

static bool is_guild_storage_rpc(uint32_t channel, uint32_t field) {
    using Codec = aoc::protocol::emit::GuildStorageCodec;
    return channel == kPawnChannel ? field == Codec::kOpenGuildStorage || field == Codec::kOpenGuildResourceStorage ||
                                         field == Codec::kCloseGuildStorage
                                   : channel == 3 && field == Codec::kRequestStorageServiceEvent;
}

/// A controller or pawn RPC nothing answers (log_unhandled_rpc), within two minutes of a ClientOpenCreateGuildPanel: the next thing the client
/// sends after the panel opens is the answer to "where does ServerCreateGuild arrive", so it is logged loudly, with its bits.
void guild_unhandled_after_panel(uint32_t channel, uint32_t field, const std::string& name, const std::string& bits) {
    spdlog::warn("[Guild] UNEXPECTED: an RPC with no rule arrived right after ClientOpenCreateGuildPanel: ch={} field {} ({}), {}",
                 channel, field, name, bits);
}

/// `!guild create <name> | info | disband`, behind AOC_DEV_TOOLS like !bot and !reset.
void add_guild_commands(ChatCommandTable& table, const std::string& client_key) {
    // Development commands run for a GM whose account holds commands.dev: the power check before every line (in game
    // and from the GM console, features/gm_tools/data/command_catalog.h) decides, not the AOC_DEV_TOOLS switch, so they
    // work on a live server for the developers and admins it is granted to (2026-11-10).
    const bool dev_tools_enabled = true;
    table.add_dev_command({"!guild", "create <name> | info | disband | xp <n>",
               "dev only: founds a guild for you without a scroll (the default ranks, you as the leader), shows it, deletes it or gives it <n> XP; "
               "the guild is stored and survives a restart (docs/guilds.md)",
               [this, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (!guild_service_) return cast_relay_.reply(client_key, "Guilds are off (native mode with a readable guild table only)");
                   guild_service_->command(client_key, in.arguments);
               }}, dev_tools_enabled);
    // A GM gives every skill rank of a guild back, live: no restart, no SQL (GuildService::respec). Registered with table.add: it must exist on prod.
    table.add({"!guildrespec", "<guild…>", "gives every skill rank of a guild back with its points (a capacity rank its members need stays)",
               [this, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (!guild_service_) return in.reply("Guilds are off (native mode with a readable guild table only)");
                   if (in.size() == 0) return in.reply("Usage: !guildrespec <guild name>, e.g. !guildrespec Famous");
                   const auto gm = character_states_.snapshot(client_key);
                   in.reply(guild_service_->respec(in.join(0, in.size()), gm ? gm->identity.name : client_key));
               }});
}
