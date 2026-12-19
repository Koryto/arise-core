// Out-of-line GameServer members split from marketplace.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "features/mail/data/mail_texts.h"

bool GameServer::MarketplaceRelay::send_controller_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) {
    auto* cs = server.clients_.find(key);
    return cs && server.send_controller_rpc(*cs, cs->addr, key, field, parameters).has_value();
}

std::vector<aoc::protocol::emit::NodeTaxEntry> GameServer::MarketplaceRelay::tax_rows(int64_t node) {
    return server.node_taxes_ ? server.node_taxes_->rows(node) : std::vector<aoc::protocol::emit::NodeTaxEntry>{};
}

float GameServer::MarketplaceRelay::tax_modifier(const std::string& character, int64_t node) { return server.node_tax_modifier(character, node); }

std::string GameServer::MarketplaceRelay::node_name(int64_t node) { return server.city_node_catalog().label(node); }

std::string GameServer::MarketplaceRelay::player_name(const std::string& key) {
    const auto state = server.character_states_.snapshot(key);
    return state ? state->identity.name : key;
}

std::optional<double> GameServer::MarketplaceRelay::distance_to_manager(const std::string& key, uint64_t actor) {
    auto* cs = server.clients_.find(key);
    if (!cs) return std::nullopt;
    // The one bend for the dev verbs (`!market`, docs/marketplace.md): nothing streams to the logged-in test bot, so no NPC is ever open on its
    // connection. The bot's reach is still measured. Its key starts with "bot:" (net/test_player.h), which no client key can: a client key is
    // "<ip>:<port>" (pinned in test_marketplace_dev_command).
    if (!cs->bot && !server.npc_observed(*cs, actor)) return std::nullopt;
    return server.distance_to_trader(*cs, actor);
}

aoc::protocol::emit::MarketplaceGuid GameServer::MarketplaceRelay::new_guid() {
    // 128 random bits as a UUID v4 (retail's: ec77a3a8-2173-417b-a133-..., version nibble 4, variant 10).
    aoc::protocol::emit::MarketplaceGuid guid{};
    const auto hex = GameServer::random_item_instance_id();
    for (size_t i = 0; i < 4; ++i) guid[i] = static_cast<uint32_t>(std::stoul(hex.substr(i * 8, 8), nullptr, 16));
    guid[1] = (guid[1] & 0xFFFF0FFFu) | 0x00004000u;
    guid[2] = (guid[2] & 0x3FFFFFFFu) | 0x80000000u;
    return guid;
}

// RUNS ON THE WORKER: one statement on the shared pool (Database's own mutex), nothing of the world.
std::vector<std::string> GameServer::MarketplaceRelay::expire(double now) { return server.marketplace_store_.expire(now); }

// RUNS ON THE WORKER (the dev command's job): one statement on the shared pool.
std::vector<aoc::storage::pg::MarketplaceExpiredRow> GameServer::MarketplaceRelay::expire_now(const std::string& seller, int64_t node, double now) {
    return server.marketplace_store_.expire_now(seller, node, now);
}

std::optional<std::string> GameServer::MarketplaceRelay::probation(const std::string& key) {
    return server.probation_refusal(key, "use the marketplace");
}

std::optional<std::string> GameServer::MarketplaceRelay::corrupted_refusal(const std::string& key) {
    return server.corrupted_service_refusal(key, "use the marketplace");
}

std::optional<std::string> GameServer::MarketplaceRelay::corrupted_drop_return_refusal(const std::string& key,
                                                                                      const aoc::items::ItemInstance& item) {
    return server.corrupted_drop_return_refusal(key, item);
}

void GameServer::MarketplaceRelay::send_callout(const std::string& key, const std::string& text) { server.send_player_callout(key, text); }

// RUNS ON THE WORKER (the purchase prefetch): the account the store holds for the seller. account_of_character reads the database
// for a seller who is not online, so the read is made here and finish_purchase (the game thread) is handed its answer.
std::string GameServer::MarketplaceRelay::seller_account_in_store(const std::string& seller) {
    if (seller.empty()) return {};
    try {
        return server.character_repository_.account_of(seller).value_or(std::string());
    } catch (const std::exception& error) {
        spdlog::warn("[Probation] the account of character {} could not be read: {}", seller, error.what());
        return {};
    }
}

bool GameServer::MarketplaceRelay::seller_on_probation(const std::string& seller, const std::string& stored_account) {
    // Only a seller KNOWN to be restricted refuses (its facts are queued if not loaded): a buyer's first question about a seller nobody has read is not refused for want of a read.
    // GAME THREAD, no database: an online seller's account is the connection's, an offline one's was read by the prefetch.
    std::string account = stored_account;
    for (const auto& [key, client] : server.clients_)
        if (client.char_id == seller) {
            account = client.account;
            break;
        }
    return server.probation_account_refusal(account, "sell", false).has_value();
}

std::optional<aoc::net::MarketplaceCharacter> GameServer::MarketplaceRelay::character(const std::string& key) {
    const auto state = server.character_states_.snapshot(key);
    if (!state) return std::nullopt;
    aoc::net::MarketplaceCharacter out;
    out.id = state->identity.id;
    out.name = state->identity.name;
    out.level = state->identity.level;
    out.alive = state->health.current > 0.0f;
    out.wallet_read = server.stored_.wallet_restored(out.id);
    out.copper = server.stored_.copper(out.id);
    return out;
}

std::optional<aoc::net::MarketplaceHeld> GameServer::MarketplaceRelay::held(const std::string& key, const std::string& instance) {
    return server.marketplace_held(key, instance);
}

bool GameServer::MarketplaceRelay::locked(const std::string& key, const std::string& instance) {
    // The slot lock of a trade (docs/player-trade.md:3275-3294): an item in the offer of the connection's open trade is locked. Asked
    // outside AOC_MARKETPLACE_ITEM_LOCKS, since the trade service is part of every build; the mounts' item locks follow.
    if (server.trade_service_.offered(key, instance)) return true;
#if AOC_MARKETPLACE_ITEM_LOCKS
    const auto words = aoc::protocol::emit::CharacterGuidCodec::parse(instance);
    if (!words) return false;
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    return aoc::items::ItemLocks::instance().running(*words, now).has_value();
#else
    return false;  // a branch without the mounts' item locks has no lock but the trade's
#endif
}

aoc::net::MarketplaceItemFacts GameServer::MarketplaceRelay::item_facts(uint64_t item, uint32_t quality) {
    aoc::net::MarketplaceItemFacts out;
    try {
        const auto& definitions = server.design_catalogs().definitions;
        const auto& definition = definitions.at(item);
        out.known = true;
        out.name = definition.display_name.empty() ? definition.name : definition.display_name;
        out.rarity = definitions.rarity(item, quality);
        out.level = definition.level;
    } catch (const std::exception&) {
        out.known = false;
    }
    return out;
}

bool GameServer::MarketplaceRelay::bags_cached(const std::string& character) {
    return server.postgres_inventory().cache().get(character).has_value();
}

void GameServer::MarketplaceRelay::adopt_prefetched_bags(const std::string& character, std::optional<aoc::items::InventorySnapshot> bags) {
    (void)character;
    if (bags) server.postgres_inventory().adopt_stored(std::move(*bags));  // an entry that is not attached ignores it
}

// RUNS ON THE WORKER: read_bags, store and read_wallet, on the worker's one connection (MarketplaceStoreReads::database), nothing of the world.
// (read_wallet's Unread kind is the exception: it goes to unread_of, which uses the pool.)
std::optional<aoc::items::InventorySnapshot> GameServer::MarketplaceRelay::read_bags(const std::string& character) {
    return aoc::marketplace::read_stored_bags(server.marketplace_reads_->database(), character);
}

aoc::marketplace::MarketplaceWriteResult GameServer::MarketplaceRelay::store(const aoc::marketplace::MarketplaceWriteJob& job) {
    return aoc::marketplace::run_marketplace_write(server.marketplace_reads_->database(), job);
}

int64_t GameServer::MarketplaceRelay::read_wallet(const aoc::marketplace::MarketplaceReread& read) {
    auto& database = server.marketplace_reads_->database();
    if (read.kind == aoc::marketplace::MarketplaceReread::Kind::Unread) {
        const auto unread = unread_of(read.character);  // the pool's own statement; a failure throws, and the read is tried again later
        if (!unread) throw std::runtime_error("the unread mail count could not be read");
        return *unread;
    }
    return read.kind == aoc::marketplace::MarketplaceReread::Kind::Treasury
               ? aoc::marketplace::read_stored_treasury(database, read.node)
               : aoc::marketplace::read_stored_purse(database, read.character, read.currency);
}

// The pool's own statement (Database's mutex): the mail store, as the mail service reads it.
std::optional<int32_t> GameServer::MarketplaceRelay::unread_of(const std::string& character) {
    try {
        return server.mail_store_.unread(character);
    } catch (const std::exception& ex) {
        spdlog::warn("[Marketplace] The unread mail count of {} could not be read: {}", character, ex.what());
        return std::nullopt;
    }
}

aoc::marketplace::MarketplacePlan GameServer::MarketplaceRelay::plan_listing(const aoc::net::MarketplaceListingOrder& order) {
    return server.marketplace_plan_listing(order);
}

aoc::marketplace::MarketplacePlan GameServer::MarketplaceRelay::plan_purchase(const aoc::net::MarketplacePurchaseOrder& order) {
    return server.marketplace_plan_purchase(order);
}

aoc::marketplace::MarketplacePlan GameServer::MarketplaceRelay::plan_removal(const aoc::net::MarketplaceRemovalOrder& order) {
    return server.marketplace_plan_removal(order);
}

std::vector<aoc::marketplace::MarketplaceReread> GameServer::MarketplaceRelay::adopt_listing(
    const aoc::net::MarketplaceListingOrder& order, const aoc::marketplace::MarketplacePlan& plan,
    const aoc::marketplace::MarketplaceWriteResult& result) {
    return server.marketplace_adopt_listing(order, plan, result);
}

std::vector<aoc::marketplace::MarketplaceReread> GameServer::MarketplaceRelay::adopt_purchase(
    const aoc::net::MarketplacePurchaseOrder& order, const aoc::marketplace::MarketplacePlan& plan,
    const aoc::marketplace::MarketplaceWriteResult& result) {
    return server.marketplace_adopt_purchase(order, plan, result);
}

std::vector<aoc::marketplace::MarketplaceReread> GameServer::MarketplaceRelay::adopt_removal(
    const aoc::net::MarketplaceRemovalOrder& order, const aoc::marketplace::MarketplacePlan& plan,
    const aoc::marketplace::MarketplaceWriteResult& result) {
    return server.marketplace_adopt_removal(order, plan, result);
}

std::optional<aoc::marketplace::MarketplaceReread> GameServer::MarketplaceRelay::adopt_wallet_read(
    const aoc::marketplace::MarketplaceReread& read, int64_t stored) {
    return server.marketplace_adopt_wallet_read(read, stored);
}

std::optional<aoc::marketplace::MarketplaceReread> GameServer::MarketplaceRelay::begin_resync(const std::string& character) {
    return server.marketplace_adoption_.begin_purse_read(character, server.copper_currency());
}

std::optional<aoc::marketplace::MarketplaceReread> GameServer::MarketplaceRelay::begin_treasury_read(int64_t node) {
    return server.marketplace_adoption_.begin_treasury_read(node);
}

std::optional<aoc::marketplace::MarketplaceReread> GameServer::MarketplaceRelay::adopt_resync(
    const std::string& character, std::optional<aoc::items::InventorySnapshot> bags,
    const aoc::marketplace::MarketplaceReread& purse, int64_t stored_purse) {
    return server.marketplace_adopt_resync(character, std::move(bags), purse, stored_purse);
}

// RUNS ON THE WORKER (a return job): the store half; the node's name was resolved on the game thread.
aoc::net::MarketplaceStored GameServer::MarketplaceRelay::return_expired(
    const aoc::net::MarketplaceListing& listing, const std::string& node_name, double cutoff) {
    return server.marketplace_return_expired(listing, node_name, cutoff);
}

// ---- the closure of a market (Marketplace::node_changed). The first three run on the GAME THREAD, under client_mu_. ----
std::optional<bool> GameServer::MarketplaceRelay::manager_stands(int64_t node) { return server.marketplace_manager_stands(node); }

std::optional<bool> GameServer::MarketplaceRelay::any_manager_stands() { return server.marketplace_any_manager_stands(); }

std::optional<uint8_t> GameServer::MarketplaceRelay::node_level(int64_t node) {
    // nullopt, never 0, for "not known": a level service that has not loaded its table (level_if_loaded would say Wilderness for every
    // node) and a node the city node catalog does not know.
    if (!server.node_levels_.levels_loaded() || !server.city_node_catalog().record(node)) return std::nullopt;
    return server.node_levels_.level_if_loaded(node);
}

// RUNS ON THE WORKER (the closure pass's two reads): one statement each on the reads' own connection, as read_bags; nothing of the world.
// A row is a MarketplaceListing as it is (the alias of the store's row); a throw takes the pass's refused path.
std::vector<std::pair<int64_t, int32_t>> GameServer::MarketplaceRelay::listing_nodes() {
    auto session = server.marketplace_reads_->database().session();
    return aoc::storage::pg::MarketplaceStore::listing_nodes(session);
}

std::vector<aoc::net::MarketplaceListing> GameServer::MarketplaceRelay::listings_at(int64_t node) {
    auto session = server.marketplace_reads_->database().session();
    return aoc::storage::pg::MarketplaceStore::listings_at(session, node);
}

// RUNS ON THE WORKER (a return job): the store half of a closed market's listing; the node's name was resolved on the game thread.
aoc::net::MarketplaceStored GameServer::MarketplaceRelay::return_closed(const aoc::net::MarketplaceListing& listing, const std::string& node_name) {
    return server.marketplace_return_closed(listing, node_name);
}

// The game-thread half, in the return job's continuation: an online seller's unread pip.
std::optional<uint64_t> GameServer::MarketplaceRelay::mail_generation(const std::string& character) {
    return server.marketplace_adoption_edges_.mail_generation(character);
}

std::optional<aoc::marketplace::MarketplaceReread> GameServer::MarketplaceRelay::announce_unread(
    const std::string& character, std::optional<uint64_t> stamp, std::optional<int32_t> unread) {
    if (!unread) return std::nullopt;
    return server.marketplace_adoption_.adopt_unread(character, stamp, *unread).reread;  // the count the return job read: no read here
}

double GameServer::MarketplaceRelay::now_unix() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string GameServer::MarketplaceRelay::new_item_id() { return GameServer::random_item_instance_id(); }

uint64_t GameServer::MarketplaceRelay::now_ticks() { return GameServer::fdatetime_now_ticks(); }

std::optional<std::string> GameServer::MarketplaceAdoptionEdges::connection_of(const std::string& character) const {
    std::string key;
    if (server.marketplace_client_of(character, key)) return key;
    return std::nullopt;
}

std::optional<uint64_t> GameServer::MarketplaceAdoptionEdges::bags_revision(const std::string& character) const {
    return server.postgres_inventory().cache().revision(character);
}

std::optional<uint64_t> GameServer::MarketplaceAdoptionEdges::mail_generation(const std::string& character) const {
    return server.mail_ && server.mail_->available() ? std::optional<uint64_t>(server.mail_->generation(character)) : std::nullopt;
}

void GameServer::MarketplaceAdoptionEdges::announce_unread(const std::string& character, int32_t unread) {
    if (server.mail_) server.mail_->delivered(character, unread);
}

void GameServer::MarketplaceAdoptionEdges::put_bags(aoc::items::InventorySnapshot stored) {
    server.postgres_inventory().adopt_stored(std::move(stored));
}

void GameServer::MarketplaceAdoptionEdges::resend_containers(const std::string& client_key) {
    if (auto* cs = server.clients_.find(client_key)) cs->equipment_restore_sent = false;  // the containers go out again on the next heartbeat
}

std::optional<uint64_t> GameServer::MarketplaceAdoptionEdges::purse_generation(const std::string& character) const {
    return server.character_states_.purse_generation(character);
}

void GameServer::MarketplaceAdoptionEdges::adopt_purse(const std::string& character, uint64_t currency, int64_t stored) {
    if (server.stored_.wallet_restored(character)) server.stored_.apply_adjusted(character, currency, stored);
}

uint64_t GameServer::MarketplaceAdoptionEdges::treasury_generation(int64_t node) const {
    return server.node_plots_ ? server.node_plots_->copper_generation(node) : 0;
}

void GameServer::MarketplaceAdoptionEdges::adopt_treasury(int64_t node, int64_t stored) {
    if (server.node_plots_) server.node_plots_->adopt_copper(node, stored);
}


/// Native mode, after the node taxes are up (start()): the service, unless AOC_MARKETPLACE is off -- then the Marketplace Manager
/// stands with no IC and the marketplace RPCs go to log_unhandled_rpc, as before the marketplace existed. The service reads the stored
/// market itself; a store that cannot be read (no migration 110, no database) leaves the window open and empty and every write
/// refused with SERVICE_MAINTENANCE.
void GameServer::marketplace_start() {
    if (aoc::config::dev_settings::choice("AOC_MARKETPLACE") == "off") {
        spdlog::info("[Marketplace] AOC_MARKETPLACE=off: the Marketplace Manager stands with no F and the market is closed");
        return;
    }
    aoc::net::MarketplaceSettings settings;
    settings.open_tax = aoc::config::dev_settings::flag("AOC_MARKETPLACE_OPEN_TAX");
    // mail is retail's delivery (docs/mail.md); with the mail off or its store unreadable this run holds the sales owed instead --
    // never the purse silently -- and a later mail run mails them (mail_sweep).
    const auto proceeds = aoc::config::dev_settings::choice("AOC_MARKETPLACE_PROCEEDS");
    settings.proceeds = proceeds == "wallet" ? aoc::net::MarketplaceProceeds::Wallet
                        : proceeds == "hold" ? aoc::net::MarketplaceProceeds::Hold
                                             : aoc::net::MarketplaceProceeds::Mail;
    if (settings.proceeds == aoc::net::MarketplaceProceeds::Mail && !mail_available()) {
        settings.proceeds = aoc::net::MarketplaceProceeds::Hold;
        spdlog::warn("[Marketplace] AOC_MARKETPLACE_PROCEEDS=mail, but the mail is {}: this run holds the sales owed for a mail run",
                     mail_ ? "not available (its store cannot be read)" : "off (AOC_MAIL=off)");
    }
    mail_pays_sales_ = settings.proceeds == aoc::net::MarketplaceProceeds::Mail;
    // An expired listing stays EXPIRED in escrow until its seller's Cancel (AOC_MARKETPLACE_EXPIRED=keep, the default: the user's rules
    // of 2026-10-28 and 2026-11-20). Only an explicit AOC_MARKETPLACE_EXPIRED=mail, an opt-in, sends it back by mail once it has been
    // EXPIRED for the grace (docs/mail.md; retail's handling is UNKNOWN, and so is the 7 days: OUR CHOICE); without the mail it stays.
    settings.expired_grace_seconds = static_cast<double>(aoc::config::dev_settings::uint("AOC_MARKETPLACE_EXPIRED_GRACE_SECONDS"));
    const bool mail_back = aoc::config::dev_settings::choice("AOC_MARKETPLACE_EXPIRED") == "mail";
    settings.return_expired = mail_back && mail_available();
    // The listings of a market whose Manager is gone come back by mail (the user, 2026-11-18; docs/marketplace.md "When the Manager goes"):
    // the same mail test the expired returns use, and no AOC_MARKETPLACE_EXPIRED -- that is about EXPIRED listings.
    settings.return_closed = mail_available();
    if (mail_back && !mail_available())
        spdlog::warn("[Marketplace] AOC_MARKETPLACE_EXPIRED=mail, but the mail is not available: expired listings stay in escrow until Cancel");
    marketplace_reads_ = std::make_unique<aoc::storage::pg::MarketplaceStoreReads>(config_.require_database().url());
    try {
        marketplace_reads_->database();  // only to say so at start; nothing latches on it
    } catch (const std::exception& ex) {
        spdlog::warn("[Marketplace] The reads' connection cannot be opened ({}); every read is an empty window and every write "
                     "SERVICE_MAINTENANCE until the database answers, no restart needed",
                     ex.what());
    }
    marketplace_.emplace(marketplace_relay_, *marketplace_reads_, settings);
    marketplace_->start_reads();
    spdlog::info("[Marketplace] The market is open: F on a Marketplace Manager opens it ({}; expired listings {}; a node with no Manager {}; seller proceeds {})",
                 settings.open_tax ? "with the node's tax table" : "AOC_MARKETPLACE_OPEN_TAX=0: no tax table, no buyer tax",
                 settings.return_expired ? fmt::format("come back by mail after {} s EXPIRED (AOC_MARKETPLACE_EXPIRED=mail, non-retail)",
                                                       static_cast<uint64_t>(settings.expired_grace_seconds))
                                         : std::string("stay in escrow until Cancel"),
                 settings.return_closed ? "returns its listings by mail" : "keeps its listings (no mail)",
                 settings.proceeds == aoc::net::MarketplaceProceeds::Mail   ? "by mail (retail's \"Marketplace item sold at <node>\")"
                 : settings.proceeds == aoc::net::MarketplaceProceeds::Hold ? "held owed for a mail run"
                                                                            : "into the purse at the sale (stand-in)");
}


/// GameServer::stop, after the combat thread joined: the worker finishes the job it runs, the queued ones take their refused path
/// (nothing is stored) and their continuations run now, under client_mu_ as tick() would have run them.
void GameServer::marketplace_stop() {
    if (!marketplace_) return;
    std::lock_guard<std::mutex> lock(client_mu_);
    marketplace_->stop_reads();
}


/// The RPCs of the marketplace window (game_server.cpp's channel-3 dispatch, for a MarketplaceCodec::is_request_field). False for a
/// field that is not one, or with no service.
bool GameServer::handle_marketplace_rpc(ClientState& cs, const std::string& client_key, uint32_t field, const uint8_t* data, size_t end, size_t pos) {
    using aoc::protocol::emit::MarketplaceCodec;
    if (!marketplace_ || !MarketplaceCodec::is_request_field(field)) return false;
    // A row the wire cannot carry (an item encode_plain refuses) throws from a writer: one log line, not the RPC loop.
    try {
        switch (field) {
        case MarketplaceCodec::kDataRequestField: marketplace_->request_data(client_key, cs.char_id, data, end, pos); break;
        case MarketplaceCodec::kHeadersRequestField: marketplace_->request_headers(client_key, cs.char_id, data, end, pos); break;
        case MarketplaceCodec::kHeaderUpdateField: marketplace_->update_header(client_key, cs.char_id, data, end, pos); break;
        case MarketplaceCodec::kPurchaseField: marketplace_->purchase(client_key, cs.char_id, data, end, pos); break;
        case MarketplaceCodec::kRegistrationField: marketplace_->register_item(client_key, cs.char_id, data, end, pos); break;
        case MarketplaceCodec::kRemovalField: marketplace_->remove(client_key, cs.char_id, data, end, pos); break;
        case MarketplaceCodec::kSearchField: marketplace_->search(client_key, cs.char_id, data, end, pos); break;
        default: break;
        }
    } catch (const std::exception& ex) {
        spdlog::error("[Marketplace] RPC {} from {} failed: {}", field, client_key, ex.what());
    }
    return true;
}


/// Pawn field 78 on the Marketplace Manager's InteractableComponent (handle_interact): F opens the marketplace window -- the 200 and
/// the header list's 227 -- from within the ICD's reach (200 + 100 cm), on an NPC open on this connection, the buy orders' checks.
/// True when the 78 named the Manager, whatever came of it.
bool GameServer::handle_marketplace_interact(ClientState& cs, const std::string& client_key,
                                 const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    if (!marketplace_ || !plot_actors_) return false;
    const auto plot = plot_actors_->npc_for_ic(request.interactable);
    if (!plot) return false;
    const auto manager = marketplace_manager_of(plot->spawn_record);
    if (!manager) return false;
    const auto* entry = manager.entry;
    const auto* input = manager.input;
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const uint16_t zone = request.zone_id.value_or(0);
    if (zone != input->zone) {
        spdlog::info("[Marketplace] {} asks the Marketplace Manager for input {}, which is not his window's ({}); ignored", who, zone,
                     input->zone);
        return true;
    }
    if (!npc_observed(cs, plot->actor.ObjectId)) {
        spdlog::info("[Marketplace] {} talks to the Marketplace Manager of {:#x}, and he is not open here; ignored", who, plot->node);
        return true;
    }
    const auto distance = distance_to_trader(cs, plot->actor.ObjectId);
    if (!distance || *distance > entry->icd->reach_cm()) {
        spdlog::info("[Marketplace] {} opens the market of {:#x} from {}; refused", who, plot->node,
                     distance ? fmt::format("{:.0f} cm, past the Manager's {:.0f}", *distance, entry->icd->reach_cm())
                              : std::string("where one of them stands, which is not known"));
        return true;
    }
    if (cs.char_id.empty()) return true;
    close_dialogue(cs, client_key, "the player opens the marketplace window with F");
    try {
        marketplace_->open(client_key, cs.char_id, static_cast<int64_t>(plot->node), plot->actor.ObjectId);
    } catch (const std::exception& ex) {
        spdlog::error("[Marketplace] The market of {:#x} could not be opened for {}: {}", plot->node, who, ex.what());
    }
    return true;
}


/// What the connection's character holds of `instance` (the 802's Item): where, and whether it is a quest item or a crate (player
/// trade's rules, trade_settlement.h: a crate is an item the CargoHold slot takes or one with a CrateGuid).
std::optional<aoc::net::MarketplaceHeld> GameServer::marketplace_held(const std::string& client_key, const std::string& instance) {
    using Where = aoc::net::MarketplaceHeld::Where;
    const auto state = character_states_.snapshot(client_key);
    if (!state || instance.empty()) return std::nullopt;
    // The cache only, never a load: a miss was filled by the write's prefetch job (bags_cached, read_bags), on the worker.
    const auto inventory = postgres_inventory().cache().get(state->identity.id);
    if (!inventory) return std::nullopt;
    const auto* cs = clients_.find(client_key);
    auto made = [&](const aoc::items::ItemInstance& item, Where where) {
        aoc::net::MarketplaceHeld out;
        out.item = item;
        out.where = where;
        out.quest_item = equipment_service().is_quest_item(item.variant);
        out.crate = aoc::items::is_crate(design_catalogs().definitions, item);
        out.untradeable = aoc::items::is_untradeable(design_catalogs(), item);
        out.in_use = cs && active_mount_uses_item(*cs, item.id);
        return out;
    };
    for (const auto& [slot, item] : inventory->backpack)
        if (item.id == instance) return made(item, Where::Backpack);
    for (const auto& [bag, cells] : inventory->resource_bags)
        for (const auto& [cell, item] : cells)
            if (item.id == instance) return made(item, Where::ResourceBag);
    for (const auto& [slot, item] : inventory->quest)
        if (item.id == instance) return made(item, Where::Quest);
    for (const auto& [slot, item] : inventory->equipment)
        if (item.id == instance) return made(item, Where::Worn);
    return std::nullopt;
}


// ---- the stored steps as values (the async writes; marketplace_plan.h, marketplace_adoption.h): planned here, stored on the worker
// (MarketplaceRelay::store), adopted here again. ----

/// The bags the plan reads: the inventory cache's copy, never the database. Empty when the character is not attached or its entry is empty.
aoc::marketplace::MarketplaceBags GameServer::marketplace_bags(const std::string& character, const std::string& class_name) {
    return aoc::marketplace::MarketplaceBags{design_catalogs(), postgres_inventory().cache().get(character), class_name,
                                             kBackpackStorage.capacity, &GameServer::random_item_instance_id, copper_currency()};
}


/// What the plan stamps for the continuation to compare: the connection, the purses' and the treasury's generations.
aoc::marketplace::MarketplaceStamps GameServer::marketplace_stamps(const std::string& client_key, const std::string& buyer, const std::string& seller, int64_t node) {
    aoc::marketplace::MarketplaceStamps stamps;
    stamps.client_key = client_key;
    stamps.buyer_purse = character_states_.purse_generation(buyer);
    if (!seller.empty()) stamps.seller_purse = character_states_.purse_generation(seller);
    if (node_plots_ && node != 0) stamps.treasury = node_plots_->copper_generation(node);
    return stamps;
}


/// The checks the synchronous steps make first: the connection's character is the order's, (a coin moves) its wallet was read,
/// and no carried crate drop of it waits on an unknown outcome. `what` says why not, empty when it is.
bool GameServer::marketplace_plannable(const std::string& client_key, const std::string& character, bool needs_wallet, std::string& what,
                           std::string& class_name) {
    const auto state = character_states_.snapshot(client_key);
    if (!clients_.find(client_key) || !state || state->identity.id != character) what = "the character is not on the connection";
    else if (needs_wallet && !stored_.wallet_restored(character)) what = "the stored wallet was not read";
    // The worker stores a plan through the static store_staged, which cannot ask the repository's write block: it is
    // asked here, on the game thread, which holds the drop (CarriedCrateDrop::writes_blocked).
    else if (carried_crate_drop_.writes_blocked(character)) what = "a carried crate drop is not yet reconciled";
    else class_name = state->identity.class_name;
    return what.empty();
}

aoc::marketplace::MarketplacePlan GameServer::marketplace_plan_listing(const aoc::net::MarketplaceListingOrder& order) {
    aoc::marketplace::MarketplacePlan plan;
    std::string class_name;
    if (!marketplace_plannable(order.client_key, order.character, true, plan.what, class_name)) return plan;
    plan = aoc::marketplace::plan_listing(marketplace_bags(order.character, class_name),
                                          {order.character, order.listing, order.taken, order.quantity, order.fee, order.storefront_description});
    plan.stamps = marketplace_stamps(order.client_key, order.character, {}, 0);
    return plan;
}

aoc::marketplace::MarketplacePlan GameServer::marketplace_plan_purchase(const aoc::net::MarketplacePurchaseOrder& order) {
    aoc::marketplace::MarketplacePlan plan;
    std::string class_name;
    if (!marketplace_plannable(order.client_key, order.buyer, true, plan.what, class_name)) return plan;
    const auto& listing = order.listing;
    const bool pay_now = order.proceeds == aoc::net::MarketplaceProceeds::Wallet;
    const bool by_mail = order.proceeds == aoc::net::MarketplaceProceeds::Mail;
    aoc::marketplace::PurchaseStep step;
    step.buyer = order.buyer;
    step.listing = listing;
    step.quantity = order.quantity;
    step.subtotal = order.subtotal;
    step.tax = order.tax;
    step.granted = order.granted;
    step.pay_now = pay_now;
    step.by_mail = by_mail;
    const int64_t scaled_tax = aoc::live_rates::scale_settlement_treasury_credit(static_cast<int64_t>(order.tax));
    step.credited = node_plots_ && scaled_tax > 0 ? node_plots_->creditable(listing.node, scaled_tax) : 0;
    step.now = order.now;
    // Retail's sold mail (docs/mail.md M25, SEEN f81): the subtotal, no seller's cut, issued at the sale.
    if (by_mail)
        step.sold = sold_mail(listing.seller, order.quantity, listing.item_name, order.node_name, order.subtotal,
                              static_cast<int64_t>(order.now * 1000.0));
    plan = aoc::marketplace::plan_purchase(marketplace_bags(order.buyer, class_name), step);
    plan.stamps = marketplace_stamps(order.client_key, order.buyer, pay_now ? listing.seller : std::string(), listing.node);
    if (mail_ && mail_->available()) plan.stamps.seller_mail = mail_->generation(listing.seller);  // the seller's pip, if the sale goes by mail
    return plan;
}

aoc::marketplace::MarketplacePlan GameServer::marketplace_plan_removal(const aoc::net::MarketplaceRemovalOrder& order) {
    aoc::marketplace::MarketplacePlan plan;
    std::string class_name;
    if (!marketplace_plannable(order.client_key, order.character, false, plan.what, class_name)) return plan;
    plan = aoc::marketplace::plan_removal(marketplace_bags(order.character, class_name), {order.character, order.listing, order.returned});
    plan.stamps = marketplace_stamps(order.client_key, order.character, {}, 0);
    return plan;
}


/// The online connection of `character`, found by id: the one the plan was made for may be gone or replaced by a relog.
ClientState* GameServer::marketplace_client_of(const std::string& character, std::string& key) {
    for (auto& [candidate, client] : clients_)
        if (client.char_id == character) {
            key = candidate;
            return &client;
        }
    return nullptr;
}


/// A purse's absolute value, adopted if its generation holds; else the wallet read to post goes into `rereads`.
void GameServer::marketplace_adopt_purse(const std::string& character, std::optional<uint64_t> planned, const std::optional<int64_t>& balance,
                             std::vector<aoc::marketplace::MarketplaceReread>& rereads) {
    if (!balance) return;
    if (const auto adopted = marketplace_adoption_.adopt_purse(character, copper_currency(), planned, *balance); adopted.reread)
        rereads.push_back(*adopted.reread);
}


/// The stored bags of the plan at the revision the commit returned.
aoc::marketplace::BagsFate GameServer::marketplace_adopt_bags(const std::string& character, const aoc::marketplace::MarketplacePlan& plan,
                                                  const aoc::marketplace::MarketplaceWriteResult& result) {
    auto stored = plan.after;
    if (result.bag_revision) stored.revision = *result.bag_revision;
    return marketplace_adoption_.adopt_bags(character, plan.stamps.client_key, std::move(stored));
}


/// 802: the buyer's purse, the bags, the 236 Remove, the 266 -fee and the wallet.
std::vector<aoc::marketplace::MarketplaceReread> GameServer::marketplace_adopt_listing(const aoc::net::MarketplaceListingOrder& order,
                                                                           const aoc::marketplace::MarketplacePlan& plan,
                                                                           const aoc::marketplace::MarketplaceWriteResult& result) {
    namespace emit = aoc::protocol::emit;
    std::vector<aoc::marketplace::MarketplaceReread> rereads;
    const std::string& id = order.character;
    marketplace_adopt_purse(id, plan.stamps.buyer_purse, result.buyer_balance, rereads);
    const auto fate = marketplace_adopt_bags(id, plan, result);
    if (fate == aoc::marketplace::BagsFate::Absent) return rereads;
    // Newer: the cache holds a newer revision than this commit's; the older bags are not applied to the worn stats.
    if (fate != aoc::marketplace::BagsFate::Newer)
        aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, plan.after);
    std::string key;
    auto* cs = marketplace_client_of(id, key);
    const auto state = cs ? character_states_.snapshot(key) : std::nullopt;
    if (!cs || !state) return rereads;
    if (fate == aoc::marketplace::BagsFate::Adopted) {
        reconcile_active_mount(*cs, key, plan.after, "its mount item was listed");
        if (!send_trade_storage_events(*cs, cs->addr, key, *state, plan.before, plan.after, emit::ItemStorageEventCodec::EventType::Remove))
            cs->equipment_restore_sent = false;
        if (!send_controller_rpc(*cs, cs->addr, key, emit::VendorCodec::kClientShowCurrencyCallout,
                                 emit::VendorCodec::currency_callout_parameters(emit::VendorCodec::kMoneyTier, -static_cast<int64_t>(order.fee))))
            spdlog::warn("[Marketplace] The listing fee's 266 for {} could not be sent", state->identity.name);
    }
    replicate_wallet(*cs, cs->addr, key, *state);
    return rereads;
}


/// 801: the buyer's purse, the treasury, the bags, the 266 -total, the 240 Add, the wallet, then the seller (the mail's pip or the purse).
std::vector<aoc::marketplace::MarketplaceReread> GameServer::marketplace_adopt_purchase(const aoc::net::MarketplacePurchaseOrder& order,
                                                                            const aoc::marketplace::MarketplacePlan& plan,
                                                                            const aoc::marketplace::MarketplaceWriteResult& result) {
    namespace emit = aoc::protocol::emit;
    std::vector<aoc::marketplace::MarketplaceReread> rereads;
    const std::string& id = order.buyer;
    const auto& listing = order.listing;
    const int64_t total = static_cast<int64_t>(order.subtotal + order.tax);
    marketplace_adopt_purse(id, plan.stamps.buyer_purse, result.buyer_balance, rereads);
    if (plan.job.credited > 0 && result.treasury)
        if (const auto adopted = marketplace_adoption_.adopt_treasury(listing.node, plan.stamps.treasury, *result.treasury); adopted.reread)
            rereads.push_back(*adopted.reread);
    const auto fate = marketplace_adopt_bags(id, plan, result);
    if (fate != aoc::marketplace::BagsFate::Absent) {
        if (fate != aoc::marketplace::BagsFate::Newer)  // the newer cache wins: the older bags do not touch the worn stats
            aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, plan.after);
        std::string key;
        auto* cs = marketplace_client_of(id, key);
        const auto state = cs ? character_states_.snapshot(key) : std::nullopt;
        if (cs && state) {
            if (fate == aoc::marketplace::BagsFate::Adopted) {
                if (!send_controller_rpc(*cs, cs->addr, key, emit::VendorCodec::kClientShowCurrencyCallout,
                                         emit::VendorCodec::currency_callout_parameters(emit::VendorCodec::kMoneyTier, -total)))
                    spdlog::warn("[Marketplace] The purchase's 266 for {} could not be sent", state->identity.name);
                if (!send_storage_change(*cs, cs->addr, key, plan.before, plan.after, id, "Marketplace", true, "", true))
                    cs->equipment_restore_sent = false;
            }
            replicate_wallet(*cs, cs->addr, key, *state);
        }
    }
    // The seller by mail: an online one's unread pip; the mail itself is the notice (no chat line: retail's is the mail, SEEN).
    // A mailbox request of the seller since the job was posted (Mail::generation moved) makes that count the older one: it is read again then.
    if (plan.job.mail && result.unread)
        if (const auto adopted = marketplace_adoption_.adopt_unread(listing.seller, plan.stamps.seller_mail, *result.unread); adopted.reread)
            rereads.push_back(*adopted.reread);
    // The seller in the purse (the stand-in): online, the purse adopts the stored balance and is told, with retail's mail text as a chat line.
    if (plan.job.pay_seller != 0 && result.seller_balance) {
        marketplace_adopt_purse(listing.seller, plan.stamps.seller_purse, result.seller_balance, rereads);
        std::string key;
        if (auto* seller = marketplace_client_of(listing.seller, key)) {
            if (const auto seller_state = character_states_.snapshot(key)) replicate_wallet(*seller, seller->addr, key, *seller_state);
            send_chat_line(*seller, seller->addr, key, fmt::format("You sold {} {} at {}.", order.quantity, listing.item_name, order.node_name));
        }
    }
    return rereads;
}


/// 803: the bags and the 240 Add.
std::vector<aoc::marketplace::MarketplaceReread> GameServer::marketplace_adopt_removal(const aoc::net::MarketplaceRemovalOrder& order,
                                                                           const aoc::marketplace::MarketplacePlan& plan,
                                                                           const aoc::marketplace::MarketplaceWriteResult& result) {
    std::vector<aoc::marketplace::MarketplaceReread> rereads;
    const std::string& id = order.character;
    const auto fate = marketplace_adopt_bags(id, plan, result);
    if (fate == aoc::marketplace::BagsFate::Absent || fate == aoc::marketplace::BagsFate::Newer) return rereads;
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, plan.after);
    std::string key;
    auto* cs = marketplace_client_of(id, key);
    if (cs && fate == aoc::marketplace::BagsFate::Adopted &&
        !send_storage_change(*cs, cs->addr, key, plan.before, plan.after, id, "Marketplace", true, "", true))
        cs->equipment_restore_sent = false;
    return rereads;
}


/// The continuation of a wallet read: the purse or the treasury takes the stored balance if its generation holds, and an online purse is told.
std::optional<aoc::marketplace::MarketplaceReread> GameServer::marketplace_adopt_wallet_read(const aoc::marketplace::MarketplaceReread& read, int64_t stored) {
    const auto adopted = marketplace_adoption_.adopt_read(read, stored);
    if (adopted.applied && read.kind == aoc::marketplace::MarketplaceReread::Kind::Purse) marketplace_replicate_wallet_of(read.character);
    return adopted.reread;
}


/// After a Stale or a doubtful commit: the stored bags and purse the worker read, adopted; the containers are sent again.
std::optional<aoc::marketplace::MarketplaceReread> GameServer::marketplace_adopt_resync(const std::string& character,
                                                                            std::optional<aoc::items::InventorySnapshot> bags,
                                                                            const aoc::marketplace::MarketplaceReread& purse, int64_t stored_purse) {
    const auto adopted = marketplace_adoption_.adopt_resync(character, std::move(bags), purse, stored_purse);
    if (adopted.applied) marketplace_replicate_wallet_of(character);
    return adopted.reread;
}

void GameServer::marketplace_replicate_wallet_of(const std::string& character) {
    std::string key;
    if (auto* cs = marketplace_client_of(character, key))
        if (const auto state = character_states_.snapshot(key)) replicate_wallet(*cs, cs->addr, key, *state);
}


/// A listing back to its seller by mail, ONE transaction: `kind.take`'s guarded delete and a system mail (kind MarketplaceReturn, the
/// listing's id) holding the escrowed item under the same instance id, a move the registry's deferred key allows. No inventory is saved: the
/// item goes from escrow to the mail, both registered. The seller's pip is the caller's (announce_unread). Done: stored. Gone: the store no
/// longer holds the listing so (a Cancel, a last purchase, a return that landed in doubt). Failed: nothing stored.
aoc::net::MarketplaceStored GameServer::marketplace_return_by_mail(const aoc::net::MarketplaceListing& listing, const std::string& node,
                                                                   const MarketplaceReturnKind& kind) {
    using Stored = aoc::net::MarketplaceStored;
    if (!mail_available()) return Stored::Failed;
    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch()).count();
    auto mail = system_mail(listing.seller, kind.title, {}, now_ms);
    mail.kind = aoc::storage::pg::MailKind::MarketplaceReturn;
    mail.listing_id = listing.id;
    aoc::storage::pg::MarketplaceListingRow taken;
    try {
        auto session = config_.require_database().session();
        aoc::storage::pg::Transaction transaction(session);
        taken = kind.take(session);
        mail.body = kind.body(static_cast<int32_t>(taken.item.quantity), taken.item_name, node);
        mail.items.push_back({0, taken.item});
        aoc::storage::pg::MailStore::insert(session, mail);
        transaction.commit();
    } catch (const aoc::storage::pg::MarketplaceRefused& refused) {
        spdlog::info("[Marketplace] The {} {} is no longer in escrow as it was ({}); nothing was mailed", kind.what, listing.id,
                     refused.what());
        return Stored::Gone;
    } catch (const std::exception& ex) {
        spdlog::warn("[Marketplace] The {} {} ({} x{}) of {} could not be returned by mail ({}); {}", kind.what, listing.id,
                     listing.item_name, listing.item.quantity, listing.seller_name, ex.what(), kind.stays);
        return Stored::Failed;
    }
    spdlog::info("[Marketplace] The {} {} x{} of {} at {} came back by mail (\"{}\", instance {})", kind.what, taken.item_name,
                 taken.item.quantity, taken.seller_name.empty() ? taken.seller : taken.seller_name, node, mail.title, taken.item.id);
    return Stored::Done;
}

/// AOC_MARKETPLACE_EXPIRED=mail: an expired listing comes back to its seller by mail -- the user's decision, with no retail evidence
/// (docs/mail.md M26; the client's EXPIRED_CLAIMED hints at a claim in the window instead). `cutoff` is the component's: the sweep's
/// now minus the grace (the dev verb's now); the store takes the listing only when it expired at or before it
/// (MarketplaceStore::take_expired). The mail is "Marketplace listing expired at <node>" (a labelled stand-in text, in the sold mail's shape).
aoc::net::MarketplaceStored GameServer::marketplace_return_expired(const aoc::net::MarketplaceListing& listing, const std::string& node, double cutoff) {
    return marketplace_return_by_mail(
        listing, node,
        {"expired listing", "it stays in escrow, the next sweep tries again", aoc::mail::expired_title(node), &aoc::mail::expired_body,
         [&](aoc::storage::pg::Session& session) {
             return aoc::storage::pg::MarketplaceStore::take_expired(session, listing.id, cutoff);
         }});
}

/// A closed market's listing comes back to its seller by mail (the user's rule of 2026-11-18, docs/marketplace.md "When the Manager goes"):
/// LISTED or EXPIRED, whatever its time, taken from its own node (MarketplaceStore::take_closed), with "Marketplace closed at <node>".
aoc::net::MarketplaceStored GameServer::marketplace_return_closed(const aoc::net::MarketplaceListing& listing, const std::string& node) {
    return marketplace_return_by_mail(
        listing, node,
        {"closed-market listing", "it stays in escrow, a later pass tries again", aoc::mail::closed_title(node), &aoc::mail::closed_body,
         [&](aoc::storage::pg::Session& session) {
             return aoc::storage::pg::MarketplaceStore::take_closed(session, listing.id, listing.node);
         }});
}

/// The closing rule's question of the world (MarketplaceRelay::manager_stands), on the game thread: whether a Marketplace Manager stands at
/// `node` now. nullopt whenever that is not known, each condition BEFORE the plot actors are asked what stands there (npcs_at is empty for
/// a node never stood and for one stood at the wrong level alike): no plot actors, the node levels not loaded, or the node's plots not
/// stood at the level the table holds now (PlotActors::stood_level: a table that loaded after they were stood leaves a Town standing its
/// Wilderness plots, and a "closed" reading there would mail back every listing of a market that is open).
std::optional<bool> GameServer::marketplace_manager_stands(int64_t node) {
    if (!plot_actors_ || !node_levels_.levels_loaded()) return std::nullopt;
    const auto stood = plot_actors_->stood_level(node);
    if (!stood || *stood != node_levels_.level_if_loaded(node)) return std::nullopt;
    for (const auto& npc : plot_actors_->npcs_at(node))
        if (marketplace_manager_of(npc.spawn_record)) return true;
    return false;
}

/// The guard's question (MarketplaceRelay::any_manager_stands), on the game thread: whether a Manager stands at some node of the plot actors'
/// map. true as soon as one node is known to have one; nullopt when none is known to and some node is not known (no plot actors, the levels
/// not loaded, a node not stood at the level of the table); false when every node is known and none has one.
std::optional<bool> GameServer::marketplace_any_manager_stands() {
    if (!plot_actors_ || !node_levels_.levels_loaded()) return std::nullopt;
    bool unknown = false;
    for (const auto node : city_node_catalog().keys_on_map(aoc::net::PlotActors::kMap)) {
        const auto stands = marketplace_manager_stands(node);
        if (stands && *stands) return true;
        unknown = unknown || !stands;
    }
    if (unknown) return std::nullopt;
    return false;
}

