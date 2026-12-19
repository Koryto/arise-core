// Out-of-line GameServer members split from citizenship.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows

// Included inside GameServer (game_server.h), after crate_drop.inl.
//
// Citizenship through the Citizenship Manager (docs/citizenship.md): the server's side of
// ICitizenshipSink (CitizenshipRelay, game_server.h) and the two entrances -- the dialogue's
// ActionResponses (dialogue.inl) and the client's 836 / 778 / 522 (dispatch_client_rpcs). The rules are
// config/citizenship.json, read once on first use; the service itself is features/citizenship/net.

/// The service, built on first use; null (and a warning, once per call) when the rules cannot be read.
aoc::net::world_state::CitizenshipService* GameServer::citizenship() {
    if (citizenship_service_) return &*citizenship_service_;
    const auto path = aoc::util::resolve_runtime_directory("config") / "citizenship.json";
    try {
        citizenship_rules_ = aoc::world::CitizenshipRules::load(path);
    } catch (const std::exception& ex) {
        spdlog::warn("[Citizenship] {} could not be read ({}); citizenship is off", path.string(), ex.what());
        return nullptr;
    }
    citizenship_service_.emplace(*citizenship_rules_, citizenship_relay_);
    // One town per account (docs/citizenship.md section 8): on unless AOC_CITIZENSHIP_PER_ACCOUNT=off.
    const bool per_account = aoc::config::dev_settings::choice("AOC_CITIZENSHIP_PER_ACCOUNT") != "off";
    if (per_account)
        citizenship_service_->per_account([this](const std::string& key) { return citizenship_account_citizenships(key); });
    wire_mayor_renounce();  // elections.inl: with the elections on, a mayor may renounce
    spdlog::info("[Citizenship] Rules read from {}; {}", path.string(),
                 per_account ? "one town per account" : "each character its own town (AOC_CITIZENSHIP_PER_ACCOUNT=off)");
    return &*citizenship_service_;
}


std::string GameServer::citizenship_character_id(const std::string& key) {
    const auto state = character_states_.snapshot(key);
    return state ? state->identity.id : std::string{};
}


aoc::storage::pg::NodeRoles GameServer::citizenship_roles(const std::string& key) {
    return stored_.node_roles(citizenship_character_id(key));
}


bool GameServer::citizenship_save_roles(const std::string& key, const aoc::storage::pg::NodeRoles& roles) {
    const auto id = citizenship_character_id(key);
    const bool ok = !id.empty() && stored_.save_node_roles(id, roles);  // the cache follows; the heartbeat's offer reads it
    if (ok) {
        if (auto* cs = clients_.find(key)) cs->node_roles.sent = false;
        if (roles.citizen) {
            destinies_.on_event(key, aoc::destinies::event::variable("HasBecomeCitizen", 1, true));
        }
    }
    return ok;
}


int32_t GameServer::citizenship_level(const std::string& key) {
    const auto state = character_states_.snapshot(key);
    return state ? static_cast<int32_t>(state->identity.level) : 0;
}


/// The highest level among the account's characters (player.characters.account_id, migration 74; the development
/// account's rows for a server without AOC_AUTH, docs/account-identity.md): the stored levels of the account's characters, and the
/// character's own live level, which the stored column may trail.
int32_t GameServer::citizenship_highest_level(const std::string& key) {
    int32_t highest = citizenship_level(key);
    try {
        highest = std::max(highest, character_repository_.highest_account_level(citizenship_character_id(key)));
    } catch (const std::exception& ex) {
        spdlog::warn("[Citizenship] The account's levels of {} could not be read: {}", key, ex.what());
    }
    return highest;
}


std::optional<aoc::net::world_state::CitizenIdentity> GameServer::citizenship_identity(const std::string& key) {
    const auto state = character_states_.snapshot(key);
    if (!state) return std::nullopt;
    const auto words = aoc::protocol::emit::CharacterGuidCodec::parse(state->identity.id);
    return aoc::net::world_state::CitizenIdentity{words.value_or(aoc::protocol::emit::CitizenshipGuid{}),
                                                  state->identity.name};
}


int32_t GameServer::citizenship_vouchers_held(const std::string& key) {
    const auto state = character_states_.snapshot(key);
    if (!state || !citizenship_rules_) return 0;
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(state->identity.id);
    } catch (const std::exception& ex) {
        spdlog::warn("[Citizenship] The bags of {} could not be read: {}", key, ex.what());
        return 0;
    }
    if (!inventory) return 0;
    int64_t held = 0;
    const auto count = [&](const aoc::items::ItemInstance& stack) {
        if (stack.variant.item_id == citizenship_rules_->tax_voucher_item) held += stack.quantity;
    };
    for (const auto& [slot, stack] : inventory->backpack) count(stack);
    for (const auto& [bag, cells] : inventory->resource_bags)
        for (const auto& [cell, stack] : cells) count(stack);
    return static_cast<int32_t>(held);
}


/// The citizenships of the account's OTHER characters (CitizenshipService::per_account's reader, account_refusal): the
/// account the connection's ticket names (ClientState::account, the key the elections count a ballot by), every one of its
/// characters (CharacterStore::list_for, player.characters.account_id; not narrowed by world_id, whose local world has two
/// spellings, and the node guids are Verra's whichever) and each one's stored citizen node
/// (CharacterPersistence::stored_citizen_node), read now: an offline character has no cache. The
/// shared development account (AOC_AUTH=allow, docs/accounts.md; its connections carry "local", net::kLocalAccount, which
/// no uuid column reads) and a connection without an account (a bot, a replay) have none -- each character counts as its
/// own account there (accounts::development_or_no_account), as for the elections. Nullopt when the store cannot answer.
/// ponytail: a read, then the join's own transaction; both run under client_mu_, so two characters of one account cannot
/// join two towns between them (only an SQL edit behind the server could).
std::optional<std::vector<aoc::net::world_state::AccountCitizenship>> GameServer::citizenship_account_citizenships(const std::string& key) {
    const auto* cs = clients_.find(key);
    const auto id = citizenship_character_id(key);
    if (!cs || id.empty()) return std::nullopt;
    std::vector<aoc::net::world_state::AccountCitizenship> out;
    if (aoc::accounts::development_or_no_account(cs->account)) return out;
    try {
        for (const auto& character : character_repository_.list_for(cs->account)) {
            if (character.id == id) continue;
            if (const int64_t node = stored_.stored_citizen_node(character.id))
                out.push_back({character.name, node, city_node_catalog().label(node)});
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Citizenship] The account's other characters of {} could not be read: {}", key, ex.what());
        return std::nullopt;
    }
    return out;
}


/// The row and `count` vouchers in ONE transaction (ICitizenshipSink::store_roles_with_vouchers): take_story_items
/// takes the vouchers (with the 236 Removes, after the commit) and the node row -- with the node's next join_order, for
/// a join -- is stored on that take's transaction (CharacterPersistence::node_roles_companion). The cache follows the
/// commit. Nothing changed, nullopt, when any of it fails.
std::optional<aoc::storage::pg::NodeRoles> GameServer::citizenship_store_roles_with_vouchers(
        const std::string& key, int64_t join_node, int32_t count,
        const std::function<aoc::storage::pg::NodeRoles(int64_t)>& build) {
    const auto state = character_states_.snapshot(key);
    auto* cs = clients_.find(key);
    if (!state || !cs || !citizenship_rules_ || count <= 0) return std::nullopt;
    if (citizenship_vouchers_held(key) < count) return std::nullopt;
    aoc::storage::pg::NodeRoles stored;
    const auto outcome = take_story_items(*cs, key, *state, citizenship_rules_->tax_voucher_item,
                                          static_cast<uint32_t>(count), false, "citizenship",
                                          stored_.node_roles_companion(state->identity.id, join_node, build, stored));
    if (outcome.rfind("x", 0) != 0) return std::nullopt;
    stored_.adopt_node_roles(state->identity.id, stored);
    cs->node_roles.sent = false;  // re-arm OwnerInfo so joining a real node replaces any GM test-node projection live
    return stored;
}


bool GameServer::citizenship_send_rpc(const std::string& key, uint32_t field_index, const aoc::protocol::emit::BunchWriter& parameters) {
    auto* cs = clients_.find(key);
    return cs && send_controller_rpc(*cs, cs->addr, key, field_index, parameters).has_value();
}


bool GameServer::citizenship_send_callout(const std::string& key, const std::string& text) {
    auto* cs = clients_.find(key);
    return cs && send_trade_callout(*cs, key, text);
}


bool GameServer::citizenship_send_owner_info(const std::string& key, const aoc::protocol::emit::BunchWriter& properties) {
    auto* cs = clients_.find(key);
    if (!cs) return false;
    return send_pawn_blocks(*cs, cs->addr, key,
                            aoc::protocol::emit::OwnerInfoCodec::subobject_block(owner_info_guid(key), properties));
}


/// 862 for a citizen: the dues window; nullopt without a citizenship (or without the rules).
std::optional<aoc::protocol::emit::EssentialCitizenshipWindowData> GameServer::citizenship_window(const std::string& key) {
    auto* service = citizenship();
    return service ? service->window(key) : std::nullopt;
}


/// A dialogue's ActionResponse (dialogue.inl); true when it was one of the two citizenship ids.
bool GameServer::citizenship_action_response(const std::string& key, uint64_t response, int64_t node) {
    auto* service = citizenship();
    // ponytail: the 261 InteractionNPCGuid is zero (omitted): no wire source for the server's own, docs/citizenship.md.
    return service && service->on_action_response(key, response, node, aoc::protocol::emit::CitizenshipGuid{});
}


/// 836 / 778 / 522 from a client in native mode.
void GameServer::handle_citizenship_rpc(ClientState&, const std::string& key, uint32_t field, const uint8_t* data,
                            size_t bit_count, size_t pos) {
    using aoc::protocol::emit::CitizenshipRpcCodec;
    auto* service = citizenship();
    if (!service) return;
    if (field == CitizenshipRpcCodec::kSendApplication) {
        const auto application = CitizenshipRpcCodec::read_application(data, bit_count, pos);
        if (!application) return spdlog::warn("[Citizenship] 836 from {} could not be read", key);
        const bool ok = service->on_application(key, application->node);
        spdlog::info("[Citizenship] {} applies for {:#x}: {}", key, static_cast<uint64_t>(application->node),
                     ok ? "a citizen now" : "rejected");
    } else if (field == CitizenshipRpcCodec::kRemoveCitizen) {
        const auto removal = CitizenshipRpcCodec::read_remove_citizen(data, bit_count, pos);
        if (!removal) return spdlog::warn("[Citizenship] 778 from {} could not be read", key);
        const bool ok = service->on_remove_citizen(key, removal->node);
        spdlog::info("[Citizenship] {} renounces {:#x}: {}", key, static_cast<uint64_t>(removal->node),
                     ok ? "done, the cooldown runs" : "ignored");
    } else {
        const auto asked = CitizenshipRpcCodec::read_fulfill_dues(data, bit_count, pos);
        if (!asked) return spdlog::warn("[Citizenship] 522 from {} could not be read", key);
        const bool ok = service->on_pay_dues(key);
        spdlog::info("[Citizenship] {} pays the dues (asked {}): {}", key, *asked, ok ? "paid" : "rejected");
    }
}


/// 727 `ServerOpenVendor`, the buy button of the 261 dialog (docs/citizenship.md section 3, buy_1_tax_cert f404): the
/// Manager's store, named by the VendorDef. The NPC's FGuid is one this server has no source for (its 261 sends a
/// zero one), so the NPC is the Manager the connection last answered at (`ClientState::citizenship_manager`).
void GameServer::handle_server_open_vendor(ClientState& cs, const std::string& key, const uint8_t* data, size_t data_len, size_t pos,
                               uint64_t payload_bits) {
    const auto open = aoc::protocol::emit::VendorCodec::read_server_open_vendor(data, data_len, pos, payload_bits);
    if (!open) return spdlog::warn("[Citizenship] 727 from {} ({} bits) could not be read", key, payload_bits);
    const auto state = character_states_.snapshot(key);
    const std::string who = state ? state->identity.name : key;
    const auto* vd = vendor_catalog().vendor_def(open->vendor_def);
    // The buy button names the Manager's tax-certificate store. No honest client names a members-only crate vendor's store (the Guild Commodity Vendor's) here,
    // member or not: a forged 727 is refused and reported (docs/anticheat.md entry 18).
    if (commodity_crates().members_only_store(open->vendor_def)) {
        aoc::anticheat::report(aoc::anticheat::Kind::sale, key,
                               fmt::format("727 names VendorDef {:#x}, a members-only crate vendor's store, which no Citizenship Manager dialog offers", open->vendor_def));
        return spdlog::info("[Citizenship] {} opens VendorDef {:#x} (727), the guild commodity vendor's store; refused", who, open->vendor_def);
    }
    if (!cs.citizenship_manager || !vd || vd->trade)
        return spdlog::info("[Citizenship] {} opens VendorDef {:#x} (727), {}; ignored", who, open->vendor_def,
                            !vd || vd->trade ? "which is not a store of this server's"
                                             : "with no Citizenship Manager dialogue behind it");
    const auto& manager = *cs.citizenship_manager;
    const auto distance = distance_to_trader(cs, manager.actor);
    if (!distance || *distance > kVendorStoreReachCm)
        return spdlog::info("[Citizenship] {} opens the Manager's store from {}; refused", who,
                            distance ? fmt::format("{:.0f} cm, past the store's {:.0f}", *distance, kVendorStoreReachCm)
                                     : std::string("where the Manager stands, which is not known"));
    open_node_vendor(cs, key, who, manager.actor, manager.node, open->vendor_def);
}
