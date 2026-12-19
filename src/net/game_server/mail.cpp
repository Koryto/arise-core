// Out-of-line GameServer members split from mail.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "features/mail/data/mail_texts.h"

bool GameServer::MailRelay::send_controller_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) {
    auto* cs = server.clients_.find(key);
    return cs && server.send_controller_rpc(*cs, cs->addr, key, field, parameters).has_value();
}

bool GameServer::MailRelay::send_component_block(const std::string& key, const aoc::protocol::emit::BunchWriter& block) {
    auto* cs = server.clients_.find(key);
    return cs && server.send_reliable_blocks(*cs, cs->addr, key, kControllerChannel, block);
}

aoc::protocol::emit::FIntrepidNetworkGUID GameServer::MailRelay::component(const std::string& key) {
    return {server.social_component_guid(key), 0, 0};
}

bool GameServer::MailRelay::export_component(const std::string& key) { return server.mail_export(key); }

std::optional<aoc::net::MailCharacter> GameServer::MailRelay::character(const std::string& key) {
    const auto state = server.character_states_.snapshot(key);
    if (!state || state->identity.id.empty()) return std::nullopt;
    return aoc::net::MailCharacter{state->identity.id, state->identity.name, state->identity.world_id};
}

std::optional<double> GameServer::MailRelay::distance_to(const std::string& key, const std::array<double, 3>& at) {
    auto* cs = server.clients_.find(key);
    return cs ? server.distance_to_point(*cs, at) : std::nullopt;
}

std::optional<std::string> GameServer::MailRelay::client_of(const std::string& character) {
    for (auto& [key, cs] : server.clients_)
        if (cs.char_id == character) return key;
    return std::nullopt;
}

bool GameServer::MailRelay::send_callout(const std::string& key, const std::string& text) {
    auto* cs = server.clients_.find(key);
    return cs && server.send_trade_callout(*cs, key, text);
}

std::optional<std::string> GameServer::MailRelay::corrupted_refusal(const std::string& key) {
    return server.corrupted_service_refusal(key, "use mail");
}

std::optional<std::string> GameServer::MailRelay::corrupted_drop_return_refusal(const std::string& key,
                                                                               const aoc::items::ItemInstance& item) {
    return server.corrupted_drop_return_refusal(key, item);
}

std::vector<aoc::storage::pg::MailRow> GameServer::MailRelay::headers(const std::string& character, size_t limit) {
    return server.mail_store_.headers(character, limit);
}

std::optional<aoc::storage::pg::MailRow> GameServer::MailRelay::mail(const std::string& character, const std::string& id) {
    return server.mail_store_.mail(character, id);
}

int32_t GameServer::MailRelay::unread(const std::string& character) { return server.mail_store_.unread(character); }

std::vector<aoc::storage::pg::MailStore::Flagged> GameServer::MailRelay::or_flags(
    const std::string& character, const std::vector<std::string>& ids, uint32_t bits, bool skip_attached) {
    return server.mail_store_.or_flags(character, ids, bits, skip_attached);
}

aoc::net::MailClaimed GameServer::MailRelay::store_claim(const aoc::net::MailClaimOrder& order) { return server.mail_store_claim(order); }

void GameServer::MailRelay::announce_items(const std::string& key) { server.mail_announce_items(key); }

void GameServer::MailRelay::announce_copper(const std::string& key, uint64_t copper) { server.mail_announce_copper(key, copper); }

std::vector<std::string> GameServer::MailRelay::sweep() { return server.mail_sweep(); }

std::string GameServer::MailRelay::new_item_id() { return GameServer::random_item_instance_id(); }

int64_t GameServer::MailRelay::now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

double GameServer::MailRelay::steady_seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

uint64_t GameServer::social_component_guid(const std::string& client_key) {
    return allocate_player_block(client_key).base + kSocialComponentOffset;
}


/// A fresh MailGuid: 128 random bits shaped as a UUID v4, as retail's (960ca381-d0b6-4350-..., 7a712b29-c988-4895-...).
std::string GameServer::new_mail_id() {
    auto id = GameServer::random_item_instance_id();
    const auto set_hex = [&](size_t at, uint32_t value, uint32_t mask) {
        const auto word = static_cast<uint32_t>(std::stoul(id.substr(at, 8), nullptr, 16));
        id.replace(at, 8, fmt::format("{:08x}", (word & ~mask) | value));
    };
    set_hex(8, 0x00004000u, 0x0000F000u);   // the version nibble 4
    set_hex(16, 0x80000000u, 0xC0000000u);  // the variant bits 10
    return id;
}


/// Native mode, before marketplace_start() (which asks whether the mail can pay its sales): the service, unless AOC_MAIL is off --
/// then PlotActors stands no mailbox (start()) and the SocialComponent is never exported, as before mail. The store is probed
/// once; a store that cannot be read (no migration 111, no database) leaves the mailboxes standing, F answering "Mail is
/// disabled." and every request unanswered.
void GameServer::mail_start() {
    if (aoc::config::dev_settings::choice("AOC_MAIL") == "off") {
        spdlog::info("[Mail] AOC_MAIL=off: no mailbox stands and nothing is mailed");
        return;
    }
    bool available = true;
    try {
        mail_store_.probe();
    } catch (const std::exception& ex) {
        available = false;
        spdlog::warn("[Mail] The mail store cannot be read ({}): the mailboxes stand and F answers \"Mail is disabled.\" (migration "
                     "111 applies at start; docs/mail.md)", ex.what());
    }
    mail_.emplace(mail_relay_, available);
    if (available) spdlog::info("[Mail] In-game mail is on: F on a town mailbox opens the inbox; mails live 30 days");
}


/// Whether the mail can carry a marketplace sale's proceeds this run (marketplace_start).
bool GameServer::mail_available() const { return mail_ && mail_->available(); }


/// The SocialComponent, exported by name under the controller, in an exports-only bunch on the controller's channel before any
/// block names it (export_quest_component's shape).
bool GameServer::mail_export(const std::string& client_key) {
    namespace emit = aoc::protocol::emit;
    auto* cs = clients_.find(client_key);
    if (!cs) return false;
    const auto block = allocate_player_block(client_key);
    auto entry = emit::ExportEntry::asset(social_component_guid(client_key), aoc::protocol::emit::MailCodec::kComponentPath);
    entry.outer = std::make_unique<emit::ExportEntry>();
    entry.outer->guid.ObjectId = block.player_controller;
    entry.outer->guid.ServerId = 60;
    entry.outer->guid.Randomizer = aoc::protocol::randomizer_for(block.player_controller);
    std::vector<emit::ExportEntry> entries;
    entries.push_back(std::move(entry));
    emit::BunchWriter exports;
    emit::PackageMapExporter::write_export_section(exports, entries);
    const bool sent = send_export_bunch(*cs, cs->addr, client_key, kControllerChannel, exports);
    spdlog::info("[Mail] SocialComponent {:#x} exported under the controller for {}{}", social_component_guid(client_key),
                 client_key, sent ? "" : ": NOT sent, tried again at the next send");
    return sent;
}


/// Pawn field 78 on a town mailbox's IC (handle_interact): F opens the mail window -- the 199, the header list and the count --
/// from within 10 m (retail's own mail check, kReachCm; the town mailbox's IC reach is UNKNOWN), on a mailbox open on this
/// connection. True when the 78 named a mailbox, whatever came of it.
bool GameServer::handle_mailbox_interact(ClientState& cs, const std::string& client_key,
                             const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    if (!mail_ || !plot_actors_) return false;
    const auto mailbox = plot_actors_->mailbox_for_ic(request.interactable);
    if (!mailbox) return false;
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const uint16_t zone = request.zone_id.value_or(0);
    if (zone != 0) {
        spdlog::info("[Mail] {} asks the mailbox {} for input {}, which is not its one (0); ignored", who, mailbox->key, zone);
        return true;
    }
    if (!cs.plot_actors.views.count(mailbox->actor.ObjectId)) {
        spdlog::info("[Mail] {} presses F on the mailbox {}, which is not open here; ignored", who, mailbox->key);
        return true;
    }
    const auto distance = distance_to_point(cs, mailbox->at);
    if (!distance || *distance > aoc::mail::kReachCm) {
        spdlog::info("[Mail] {} opens the mailbox {} from {}; refused", who, mailbox->key,
                     distance ? fmt::format("{:.0f} cm, past {:.0f}", *distance, aoc::mail::kReachCm)
                              : std::string("where the player stands, which is not known"));
        return true;
    }
    if (cs.char_id.empty()) return true;
    close_dialogue(cs, client_key, "the player opens the mail window with F");
    try {
        mail_->open(client_key, aoc::net::MailMailbox{mailbox->guid, mailbox->key, mailbox->node, mailbox->at});
        spdlog::info("[Mail] {} opens the mailbox at {}", who, city_node_catalog().label(mailbox->node));
    } catch (const std::exception& ex) {
        spdlog::error("[Mail] The mailbox {} could not be opened for {}: {}", mailbox->key, who, ex.what());
    }
    return true;
}


/// A content block addressed to a subobject (dispatch_client_rpcs): the SocialComponent's own RPCs go to the service. The
/// component is named by the GUID it was exported with, or -- a client that did not bind that export -- by the default GUID
/// with the path "SocialComponent" under this player's controller, as the client names the FTUE Component
/// (docs/subobject-block-header.md). `pos` is just past the block's two flag bits; `end` the end of the bunch. False when the
/// block is another subobject's.
bool GameServer::handle_mail_component_rpc(const std::string& key, const uint8_t* data, size_t pos, size_t end) {
    if (!mail_ || pos < 2) return false;
    const auto call = aoc::protocol::emit::MailCodec::read_call(data, end, pos - 2);
    if (!call) return false;
    const bool ours = call->by_path ? call->path == aoc::protocol::emit::MailCodec::kComponentPath &&
                                          (!call->outer || call->outer == allocate_player_block(key).player_controller)
                                    : call->object.ObjectId == social_component_guid(key);
    if (!ours) return false;
    if (call->by_path) spdlog::info("[Mail] {} names the SocialComponent by its path (field {})", key, call->field);
    try {
        mail_->on_call(key, *call, data, end);
    } catch (const std::exception& ex) {
        spdlog::error("[Mail] SocialComponent field {} from {} failed: {}", call->field, key, ex.what());
    }
    return true;
}


/// After a claim's stored step that ended in doubt, or on a stale inventory: the bags read again and re-sent (the mail claim's own; the
/// marketplace's writes re-read on the worker). The purse in memory is the one before the step; a doubtful COMMIT that landed shows at
/// the next login.
void GameServer::mail_heal(ClientState* cs, const std::string& character) {
    postgres_inventory().resync(character);
    if (cs) cs->equipment_restore_sent = false;  // the containers go out again on the next heartbeat
}


/// How a claim's stored step that threw ended, and its log line: the store's own guard (Gone), no room in the bags, a rollback the
/// database reported, or a COMMIT in doubt (logged as an error, the bags read again and re-sent).
aoc::net::MailStored GameServer::mail_failure(const std::exception& failure, ClientState* cs, const std::string& character, bool no_room) {
    using Stored = aoc::net::MailStored;
    if (dynamic_cast<const aoc::storage::pg::MailRefused*>(&failure)) {
        spdlog::info("[Mail] A claim of {} found the mail's attachment gone in the store ({}); nothing was stored", character,
                     failure.what());
        return Stored::Gone;
    }
    if (no_room) return Stored::NoRoom;
    if (aoc::net::CharacterPersistence::nothing_committed(failure)) {
        spdlog::warn("[Mail] A claim of {} was refused by the database ({}); nothing was stored", character, failure.what());
        if (const auto* database = dynamic_cast<const aoc::storage::pg::DatabaseError*>(&failure); database && database->sqlstate() == "AR002")
            mail_heal(cs, character);  // a stale inventory: read again and re-sent
        return Stored::Failed;
    }
    spdlog::error("[Mail] A claim of {} ended in DOUBT ({}): the bags are read again and re-sent; the mail shows what the store "
                  "holds at its next read", character, failure.what());
    mail_heal(cs, character);
    return Stored::Failed;
}


/// A claim's stored step (MailClaimOrder): with items, the inventory save that grants them under new ids, the purse's adjust
/// for the money claimed with them, and the mail's guarded deletes, copper update and claimed flag in its `also` -- ONE
/// transaction, under the ledger reason mail_claim, each new id booked with the attachment's; the money alone, its own transaction (MailStore::claim_copper), then the
/// purse adopts the stored balance. Memory adopts after the commit; the service announces it.
aoc::net::MailClaimed GameServer::mail_store_claim(const aoc::net::MailClaimOrder& order) {
    using Stored = aoc::net::MailStored;
    auto* cs = clients_.find(order.client_key);
    const auto state = character_states_.snapshot(order.client_key);
    if (!cs || !state || state->identity.id != order.character) return {Stored::Failed};
    const std::string& id = order.character;
    if (order.copper && !stored_.wallet_restored(id)) {
        spdlog::warn("[Mail] A claim of {} copper by {}: the stored wallet was not read this session; refused", order.copper,
                     state->identity.name);
        return {Stored::Failed};
    }
    if (order.items.empty()) {
        if (!order.copper) return {Stored::Failed};
        aoc::storage::pg::MailStore::CopperClaim claim;
        try {
            claim = mail_store_.claim_copper(id, order.mail, copper_currency());
        } catch (const std::exception& ex) {
            return {mail_failure(ex, cs, id, false)};
        }
        stored_.apply_adjusted(id, copper_currency(), claim.balance);
        return {Stored::Done, claim.flags, claim.copper};
    }
    aoc::items::EquipmentService::GrantAllResult made;
    uint32_t flags = 0;
    // Each granted instance was made from the attachment it came with (the service minted the new ids before the order was made; items[i] -> granted[i]).
    aoc::storage::pg::ItemTag claim_tag{aoc::storage::pg::ItemReason::MailClaim};
    for (size_t i = 0; i < order.items.size() && i < order.granted.size(); ++i) claim_tag.from.emplace(order.granted[i].id, order.items[i].item.id);
    try {
        postgres_inventory().with_reason(std::move(claim_tag), [&] {
            std::vector<aoc::net::CharacterPersistence::MoneyChange> money;
            if (order.copper) money.push_back({copper_currency(), static_cast<int64_t>(order.copper), {aoc::storage::pg::MoneyReason::MailClaim}});
            stored_.store_with_money(
                postgres_inventory(), id, money,
                [&] {
                    made = equipment_service().grant_all(id, state->identity.class_name, kBackpackStorage.capacity, order.granted,
                                                         &GameServer::random_item_instance_id);
                },
                [&](aoc::storage::pg::Session& session) {
                    aoc::storage::pg::MailStore::take_items(session, id, order.mail, order.items, order.now_ms);
                    if (order.copper && aoc::storage::pg::MailStore::take_copper(session, id, order.mail) != order.copper)
                        throw aoc::storage::pg::MailRefused(aoc::storage::pg::MailRefused::Reason::Gone,
                                                            "the mail's money is not what the claim was planned on");
                    flags = aoc::storage::pg::MailStore::mark_claimed_if_done(session, order.mail);
                });
        });
    } catch (const std::exception& ex) {
        return {mail_failure(ex, cs, id, made.status == aoc::items::EquipmentService::GrantAllResult::Status::NoRoom)};
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);
    if (cs) refresh_item_casts(*cs, cs->addr, order.client_key);
    mail_pending_items_[order.client_key] = MailPendingItems{made.before, made.inventory, id};
    return {Stored::Done, flags, order.copper};
}


/// A claim's items, told: the 240 Add into the bags with retail's "Acquired" toast (SEEN f339).
void GameServer::mail_announce_items(const std::string& client_key) {
    const auto pending = mail_pending_items_.find(client_key);
    auto* cs = clients_.find(client_key);
    if (pending == mail_pending_items_.end() || !cs) return;
    if (!send_storage_change(*cs, cs->addr, client_key, pending->second.before, pending->second.after, pending->second.character,
                             "Mail", true, "", true))
        cs->equipment_restore_sent = false;  // the containers go out again on the next heartbeat
    mail_pending_items_.erase(pending);
}


/// A claim's money, told: the 266 (+copper, the Money tier) and the wallet (SEEN: SOLD f260).
void GameServer::mail_announce_copper(const std::string& client_key, uint64_t copper) {
    namespace emit = aoc::protocol::emit;
    auto* cs = clients_.find(client_key);
    if (!cs) return;
    if (!send_controller_rpc(*cs, cs->addr, client_key, emit::VendorCodec::kClientShowCurrencyCallout,
                             emit::VendorCodec::currency_callout_parameters(emit::VendorCodec::kMoneyTier,
                                                                            static_cast<int64_t>(copper))))
        spdlog::warn("[Mail] The claim's 266 for {} could not be sent", client_key);
    if (const auto now = character_states_.snapshot(client_key)) replicate_wallet(*cs, cs->addr, client_key, *now);
}


/// One mail stored for `character` on its own transaction (a GM's, a returned listing's when it is not a companion): the
/// service tells an online character.
bool GameServer::mail_deliver(aoc::storage::pg::MailRow mail) {
    try {
        auto session = config_.require_database().session();
        aoc::storage::pg::Transaction transaction(session);
        aoc::storage::pg::MailStore::insert(session, mail);
        transaction.commit();
    } catch (const std::exception& ex) {
        spdlog::warn("[Mail] A mail \"{}\" to {} was not stored: {}", mail.title, mail.character, ex.what());
        return false;
    }
    if (mail_) mail_->delivered(mail.character);
    return true;
}


/// A system mail of this server's making, issued now and living 30 days.
aoc::storage::pg::MailRow GameServer::system_mail(const std::string& character, std::string title, std::string body,
                                             int64_t now_ms) {
    aoc::storage::pg::MailRow mail;
    mail.id = new_mail_id();
    mail.character = character;
    mail.sender = aoc::mail::kSystemSender;
    mail.title = std::move(title);
    mail.body = std::move(body);
    mail.issued_ms = now_ms;
    mail.expires_ms = now_ms + aoc::mail::kLifetimeMs;
    return mail;
}


/// The marketplace sale's mail (docs/mail.md M25), exactly as retail's: System, "Marketplace item sold at <Node>", "You sold
/// <qty> <ItemName> at <Node>.", 30 days, the subtotal as its one Money attachment.
aoc::storage::pg::MailRow GameServer::sold_mail(const std::string& seller, int32_t quantity, const std::string& item,
                                           const std::string& node, uint64_t subtotal, int64_t sold_ms) {
    auto mail = system_mail(seller, aoc::mail::sold_title(node), aoc::mail::sold_body(quantity, item, node), sold_ms);
    mail.copper = subtotal;
    mail.kind = aoc::storage::pg::MailKind::MarketplaceSale;
    return mail;
}


/// The expiry sweep (at most every 60 s, and once at start): mails past their 30 days that are deleted or hold nothing left are
/// removed, a deleted one's attachments logged one by one; then, while the marketplace pays by mail, the sales a `hold` run left
/// owed are mailed, each in its own transaction behind its paid_at guard. The characters whose mails changed.
std::vector<std::string> GameServer::mail_sweep() {
    std::vector<std::string> changed;
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::system_clock::now().time_since_epoch()).count();
    try {
        const auto swept = mail_store_.sweep(now, aoc::mail::kSweepLimit);
        for (const auto& mail : swept) {
            changed.push_back(mail.character);
            if (mail.copper_discarded || !mail.discarded.empty())
                spdlog::warn("[Mail] The deleted mail {} of {} expired with {} unclaimed copper and {} unclaimed item(s): discarded",
                             mail.id, mail.character, mail.copper_discarded, mail.discarded.size());
            for (const auto& item : mail.discarded)
                spdlog::warn("[Mail]   discarded: instance {} item {:#x} x{}", item.id, item.variant.item_id, item.quantity);
        }
        if (!swept.empty()) spdlog::info("[Mail] The expiry sweep removed {} mail(s)", swept.size());
    } catch (const std::exception& ex) {
        spdlog::warn("[Mail] The expiry sweep failed: {}", ex.what());
    }
    if (mail_pays_sales_) {
        try {
            const auto owed = mail_store_.owed_sales(aoc::mail::kOwedSalesPerSweep);
            size_t mailed = 0;
            for (const auto& sale : owed) {
                const auto node = city_node_catalog().label(sale.node);
                const auto sold_ms = static_cast<int64_t>(sale.sold_at * 1000.0);
                const auto mail = sold_mail(sale.seller, sale.quantity, sale.item_name, node,
                                            sale.price * static_cast<uint64_t>(sale.quantity), sold_ms);
                const double now_s = static_cast<double>(now) / 1000.0;
                if (mail_store_.mail_owed_sale(sale, mail, now_s)) {
                    ++mailed;
                    changed.push_back(sale.seller);
                }
            }
            if (mailed) spdlog::info("[Mail] {} owed marketplace sale(s) mailed to their sellers", mailed);
        } catch (const std::exception& ex) {
            spdlog::warn("[Mail] The owed marketplace sales could not be mailed: {}", ex.what());
        }
    }
    return changed;
}
