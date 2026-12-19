// Included globally in game_server.cpp's chat shard. Both the game and the dashboard operator chat use the existing
// route_chat/ClientReceiveChatMessages path; this does not run the command dispatcher or invent a chat packet.
aoc::gm_tools::ChatDelivery GameServer::deliver_operator_chat(const std::string& sender_name, const std::string& sender_account,
                                                              const std::string& channel, const std::string& to,
                                                              const std::string& text) {
    namespace emit = aoc::protocol::emit;
    using emit::ChatCategory;
    aoc::gm_tools::ChatDelivery out;
    const std::string sender_char;  // nobody's: every real connection may hear the dashboard operator
    const auto key_of = [this](const std::string& name) -> std::optional<std::string> {
        std::optional<std::string> found;
        for (auto& [key, cs] : clients_) {
            if (cs.bot || cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete) continue;
            const auto seated = character_states_.name_of(key);
            if (seated && aoc::guilds::GuildRegistry::fold(*seated) == aoc::guilds::GuildRegistry::fold(name)) {
                if (found) return std::nullopt;  // two connections share the name: refuse rather than pick one
                found = key;
            }
        }
        return found;
    };
    ChatCategory category;
    std::vector<std::string> listeners;
    std::string target_name, target_id;
    if (channel == "global") {
        category = ChatCategory::Global;
        for (auto& [key, cs] : clients_)
            if (aoc::net::can_hear_chat(cs, sender_char)) listeners.push_back(key);
    } else if (channel == "say" || channel == "shout") {
        category = channel == "say" ? ChatCategory::Say : ChatCategory::Shout;
        const auto at = key_of(to);
        if (!at) { out.code = "not_online"; out.error = "Name one online player to speak beside"; return out; }
        const uint64_t radius_cm = channel == "say" ? aoc::config::dev_settings::uint("AOC_SAY_RADIUS_CM")
                                                    : aoc::config::dev_settings::uint("AOC_SHOUT_RADIUS_CM");
        listeners = aoc::net::say_listeners(clients_, *at, static_cast<double>(radius_cm));
        listeners.push_back(*at);
    } else if (channel == "guild") {
        category = ChatCategory::GuildSay;
        const auto wanted = aoc::guilds::GuildRegistry::fold(to);
        for (auto& [key, cs] : clients_) {
            if (!aoc::net::can_hear_chat(cs, sender_char)) continue;
            const auto* guild = guild_registry_.guild_of(cs.char_id);
            if (guild && aoc::guilds::GuildRegistry::fold(guild->name) == wanted) listeners.push_back(key);
        }
        if (listeners.empty()) { out.code = "not_online"; out.error = "No online member of a guild by that name"; return out; }
    } else if (channel == "party") {
        category = ChatCategory::GroupSay;
        const auto at = key_of(to);
        const auto* member = at ? clients_.find(*at) : nullptr;
        const auto ids = member && config_.native_mode && !is_relay_mode() ? party_service_.member_ids(member->char_id) : std::nullopt;
        if (!ids) { out.code = "not_online"; out.error = "Name one online player who is in a party"; return out; }
        const std::set<std::string> wanted(ids->begin(), ids->end());
        for (auto& [key, cs] : clients_)
            if (wanted.count(cs.char_id) && aoc::net::can_hear_chat(cs, sender_char)) listeners.push_back(key);
    } else if (channel == "tell") {
        category = ChatCategory::Tell;
        const auto at = key_of(to);
        if (!at) { out.code = "not_online"; out.error = "Name one online player to whisper to"; return out; }
        listeners.push_back(*at);
        if (const auto recipient = character_states_.snapshot(*at)) {
            target_name = recipient->identity.name;
            target_id = recipient->identity.id;
        }
    } else {
        out.code = "bad_params";
        out.error = "Pick global, shout, say, guild, party or tell";
        return out;
    }
    const emit::ChatLine line{text, sender_name, static_cast<uint8_t>(category), "", true};
    std::vector<std::string> audience;
    if (!sender_account.empty()) audience.push_back(sender_account);
    for (const auto& key : listeners) {
        auto* heard = clients_.find(key);
        if (heard && send_controller_rpc(*heard, heard->addr, key, kClientReceiveChatMessages,
                                         emit::ChatMessageCodec::receive_messages(emit::ChatMessageCodec::message_parts(line))).has_value()) {
            ++out.reached;
            audience.push_back(heard->account);
        }
    }
    if (!out.reached) { out.code = "not_delivered"; out.error = "Nobody could be reached on that channel"; return out; }
    if (!sender_account.empty())
        dashboard_chat_senders_[aoc::guilds::GuildRegistry::fold(sender_name)] = {sender_name, sender_account};
    out.accepted = true;
    if (const auto routed = aoc::gm_tools::routed_chat_channel(static_cast<uint8_t>(category)))
        gm_chat_feed_.append(*routed, "", sender_name, text, audience,
                             std::chrono::system_clock::now(), target_name, target_id, true);
    return out;
}

size_t GameServer::notify_account_chat_status(const std::string& account_id, const std::string& text) {
    namespace emit = aoc::protocol::emit;
    if (account_id.empty()) return 0;
    size_t notified = 0;
    for (auto& [key, client] : clients_) {
        if (client.bot || client.phase < ClientState::CONNECTED || !client.world_bootstrap_complete) continue;
        if (!aoc::gm_tools::same_chat_account(client.account, account_id)) continue;
        if (send_controller_rpc(client, client.addr, key, kClientReceiveChatMessages,
                                emit::ChatMessageCodec::receive_messages({server_line(text, emit::ChatCategory::Status)})).has_value())
            ++notified;
    }
    return notified;
}

aoc::gm_tools::ChatDelivery GameServer::deliver_player_chat(ClientState& cs, const std::string& client_key,
                                 const aoc::protocol::emit::ChatMessage& message, bool check_budget) {
    namespace emit = aoc::protocol::emit;
    aoc::gm_tools::ChatDelivery out;
    const auto speaker = character_states_.snapshot(client_key);
    // Account-wide in-game chat ban (migration 219): blocks all player chat channels (public, tell, guild, party, citizen)
    // before rate-limit, chat filter, echo, or fan-out. Zero DB queries on the chat hot path.
    if (!cs.bot && (!speaker || !speaker->identity.game_master)) {
        const auto account = aoc::gm_tools::chat_account_id(cs.account);
        if (!account.empty()) {
            const int64_t now_epoch = std::chrono::duration_cast<std::chrono::seconds>(
                                          std::chrono::system_clock::now().time_since_epoch()).count();
            if (const auto ban = gm_chat_bans_.active(account, now_epoch)) {
                out.code = "chat_banned";
                out.error = aoc::gm_tools::format_chatban_notice(*ban, now_epoch);
                out.echo_sent = send_controller_rpc(cs, cs.addr, client_key, kClientReceiveChatMessages,
                    emit::ChatMessageCodec::receive_messages({server_line(out.error, emit::ChatCategory::Status)})).has_value();
                spdlog::info("[ChatBan] Blocked chat from {} (account {}) cat {}",
                             speaker ? speaker->identity.name : client_key, account, static_cast<unsigned>(message.category));
                return out;
            }
        }
    }
    if (check_budget && (!speaker || !speaker->identity.game_master)) {
        const auto& budget = anticheat_tuning_.chat;
        const double now_s = steady_seconds(std::chrono::steady_clock::now());
        if (!cs.anticheat.chat.take(now_s, budget.per_s, budget.burst) ||
            (message.category == static_cast<uint8_t>(emit::ChatCategory::Global) &&
             !cs.anticheat.global_chat.take(now_s, 1.0 / budget.global_every_s, 1.0))) {
            out.code = "rate_limited";
            out.error = "You are sending messages too quickly";
            return out;
        }
    }
    // The same policy judges native and website chat before either echo or fan-out. Server-owned GM state
    // does not exempt it. Matching events never include the text or private recipient in general logs.
    const auto filter_channel = aoc::gm_tools::routed_chat_channel(message.category).value_or("other");
    const auto filtered = gm_chat_filter_.apply(message.quote, filter_channel, speaker ? speaker->identity.id : std::string(),
        [&](const std::string& actor, const std::string& reason) {
            const auto account = aoc::gm_tools::chat_account_id(cs.account);
            if (!speaker || cs.bot || account.empty() || account == aoc::accounts::kDevAccountId)
                return std::string("protected");
            // A ban/kick already queued for this connection is reaped between packets. Further RPCs in
            // this packet remain blocked without repeating database writes or moderation audit events.
            if (cs.gm_disconnect_requested) return std::string("disconnect_pending");
            // Recheck the activating operator now; an old saved rule cannot retain a revoked ban power.
            if (!gm_permissions_.allows(actor, "access.manage") || !gm_permissions_.allows(actor, "moderate.ban"))
                return std::string("forbidden");
            aoc::gm_tools::GmModerationStore store(config_.require_database());
            const auto result = store.moderate_as_account(actor, speaker->identity.id, "banned", 0, reason);
            if (result == "ok")
                for (auto& [key, client] : clients_)
                    if (aoc::gm_tools::same_chat_account(client.account, account)) client.gm_disconnect_requested = true;
            return result;
        });
    if (filtered.blocked) {
        out.code = "chat_filtered";
        out.error = "Your message was blocked by the server chat policy";
        out.echo_sent = send_controller_rpc(cs, cs.addr, client_key, kClientReceiveChatMessages,
            emit::ChatMessageCodec::receive_messages({server_line(out.error, emit::ChatCategory::Status)})).has_value();
        spdlog::info("[ChatFilter] Rule {} character {} channel {} outcome {}", filtered.rule_id,
                     speaker ? speaker->identity.id : std::string(), filter_channel, filtered.outcome);
        return out;
    }
    if (message.category == static_cast<uint8_t>(emit::ChatCategory::Tell) && speaker) {
        const auto folded_target = aoc::guilds::GuildRegistry::fold(message.target_name);
        if (const auto dash = dashboard_chat_senders_.find(folded_target); dash != dashboard_chat_senders_.end()) {
            bool online_char = false;
            for (const auto& [other_key, other] : clients_) {
                if (other.bot || other.phase < ClientState::CONNECTED || !other.world_bootstrap_complete) continue;
                const auto name = character_states_.name_of(other_key);
                if (name && aoc::guilds::GuildRegistry::fold(*name) == folded_target) { online_char = true; break; }
            }
            if (!online_char) {
                out.echo_sent = send_controller_rpc(cs, cs.addr, client_key, kClientReceiveChatMessages,
                    emit::ChatMessageCodec::receive_messages(emit::ChatMessageCodec::message_parts(
                        {message.quote, speaker->identity.name, message.category, "", false}))).has_value();
                gm_chat_feed_.append("tell", speaker->identity.id, speaker->identity.name, message.quote,
                                     {cs.account, dash->second.account}, std::chrono::system_clock::now(),
                                     dash->second.name, "", speaker->identity.game_master);
                spdlog::info("[Chat] {} whispers to dashboard operator {}", speaker->identity.name, dash->second.name);
                out.accepted = true;
                out.reached = 1;
                return out;
            }
        }
    }
    const auto route = aoc::net::route_chat(
        clients_, [this, &speaker, &client_key](const std::string& key) {
            return key == client_key ? speaker : character_states_.snapshot(key);
        },
        [this](const std::string& key) { return character_states_.name_of(key); },
        [this](const std::string& id) { return guild_registry_.guild_of(id); }, client_key, message,
        aoc::config::dev_settings::uint("AOC_SAY_RADIUS_CM"), aoc::config::dev_settings::uint("AOC_SHOUT_RADIUS_CM"),
        config_.native_mode && !is_relay_mode()
            ? aoc::net::PartyMembersOf([this](const std::string& id) { return party_service_.member_ids(id); })
            : aoc::net::PartyMembersOf{},
        config_.native_mode && !is_relay_mode()
            ? aoc::net::PartyMembersOf([this](const std::string& id) { return party_service_.squad_member_ids(id); })
            : aoc::net::PartyMembersOf{},
        config_.native_mode && !is_relay_mode()
            ? aoc::net::GroupChatAllows([this](const std::string& id, uint8_t category) { return party_service_.can_chat(id, category); })
            : aoc::net::GroupChatAllows{},
        aoc::net::roll_routing_named(aoc::config::dev_settings::choice("AOC_CHAT_ROLL")), [](uint64_t max) {
            // The server's own /roll (AOC_CHAT_ROLL=server): 1..the range the client named (chat_roll.h).
            thread_local std::mt19937_64 dice{aoc::util::random_seed64()};   // util/random_hex.h, as every engine seed here
            return std::uniform_int_distribution<uint64_t>(1, std::max<uint64_t>(1, max))(dice);
        },
        // CITIZENSHIP (the Citizen tab): the cached citizen node of each online character, no database read per line.
        config_.native_mode && !is_relay_mode()
            ? aoc::net::CitizenNodeOf([this](const std::string& id) { return stored_.node_roles(id).citizen; })
            : aoc::net::CitizenNodeOf{});
    if (aoc::net::is_roll_chat_category(message.category)) {
        // The localized words remain player text even after replacing the number. Log only numeric roll metadata.
        const auto rolled = aoc::net::parse_roll_quote(route.self.message);
        const auto bytes = message.quote.size();
        spdlog::info("[Chat] {} rolls ({}): {} bytes, range {}, value {}, to {} other(s)",
                     speaker ? speaker->identity.name : client_key, aoc::config::dev_settings::choice("AOC_CHAT_ROLL"),
                     bytes, rolled ? rolled->max : 0, rolled ? rolled->value : 0, route.line ? route.to.size() : 0);
    }
    out.echo_sent = send_controller_rpc(cs, cs.addr, client_key, kClientReceiveChatMessages,
                                        emit::ChatMessageCodec::receive_messages(emit::ChatMessageCodec::message_parts(route.self))).has_value();
    if (!route.line || route.self.category != message.category) {
        out.code = "not_routed";
        out.error = route.self.category != message.category ? route.self.message : "This chat channel is unavailable";
        return out;
    }
    std::vector<std::string> audience{cs.account};
    std::string target_name, target_id;
    out.reached = out.echo_sent ? 1 : 0;
    for (const auto& listener : route.to) {
        auto* heard = clients_.find(listener);
        if (heard && send_controller_rpc(*heard, heard->addr, listener, kClientReceiveChatMessages,
                                         emit::ChatMessageCodec::receive_messages(emit::ChatMessageCodec::message_parts(*route.line))).has_value()) {
            ++out.reached;
            audience.push_back(heard->account);
            if (message.category == static_cast<uint8_t>(emit::ChatCategory::Tell)) {
                if (const auto recipient = character_states_.snapshot(listener)) {
                    target_name = recipient->identity.name;
                    target_id = recipient->identity.id;
                }
            }
        } else {
            spdlog::warn("[Chat] Line to {} could not be sent", listener);
        }
    }
    if (!out.reached || (message.category == static_cast<uint8_t>(emit::ChatCategory::Tell) && target_id.empty())) {
        out.code = "not_delivered";
        out.error = "The message could not be delivered to a player";
        return out;
    }
    out.accepted = true;
    if (const auto channel = aoc::gm_tools::routed_chat_channel(message.category))
        gm_chat_feed_.append(*channel, speaker ? speaker->identity.id : std::string(), route.line->from, route.line->message,
                             audience, std::chrono::system_clock::now(), target_name, target_id, route.line->gm);
    spdlog::info("[Chat] {} from {} reaches {}", static_cast<unsigned>(message.category), route.line->from,
                 out.reached - (out.echo_sent ? 1 : 0));
    return out;
}
