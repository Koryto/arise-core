// Included inside GameServer (game_server.h), after trading.inl (send_trade_callout's neighbour).
//
// The operator's two GM notices (docs/chat-commands.md "!announce", "!restart"): a free-text line top-centre on every
// player's screen, and a scheduled restart that warns the same way before it shuts the server down. The schedule is
// features/operations/net/restart_schedule.h; this file is the sends, the commands and the shutdown request.
//
// The line is a callout (protocol/emit/callout_codec.h, controller field 115) with bIsMessageSentByGM set and Title empty.
// What the client draws for that flag is not seen live; retail's own free-text callout (capture 237 frame 141) is the same
// entry with the flag clear.

/// Staff text is bounded by the transport budget, not the ordinary player chat limit.
static constexpr size_t kAnnounceMaxBytes = aoc::gm_tools::kGmChatMessageBytes;

aoc::operations::RestartSchedule restart_schedule_;

/// One GM callout to one connection (ECalloutType::General, EChatCategory::DEFAULT, bIsMessageSentByGM). True when sent.
bool send_gm_callout(ClientState& cs, const std::string& client_key, const std::string& text) {
    namespace emit = aoc::protocol::emit;
    if (cs.callouts.full()) return false;
    emit::Callout callout;
    callout.message = text;
    callout.sent_by_gm = true;
    callout.creation_ticks = emit::CalloutCodec::ticks_of(std::chrono::system_clock::now());
    // The queue's key: a GUID of the server's making, as retail's are.
    static std::mt19937_64 guids{aoc::util::random_seed64()};
    const uint64_t high = guids(), low = guids();
    callout.key = {static_cast<uint32_t>(high >> 32), static_cast<uint32_t>(high), static_cast<uint32_t>(low >> 32),
                   static_cast<uint32_t>(low)};
    const auto next = cs.callouts.next();
    const auto payload = emit::CalloutCodec::added(next.array_key, next.base_key, next.item_id, callout);
    if (!send_reliable_blocks(cs, cs.addr, client_key, kControllerChannel,
                              controller_rpc_block(emit::CalloutCodec::kCalloutQueueReplicationField, payload)))
        return false;
    cs.callouts.added();
    return true;
}

/// The callout to every connection that is in the world (the test the crate tick uses: connected and bootstrapped).
/// Returns how many got it.
size_t announce_to_world(const std::string& text) {
    namespace emit = aoc::protocol::emit;
    // SYSBROADCAST appears in the chat backlog (captured discovery line, test_chat_message_codec:234),
    // while the existing GM callout still supplies the centre-screen notice. The SDK's bGM marks both staff chat paths.
    const auto chat = emit::ChatMessageCodec::receive_messages(emit::ChatMessageCodec::message_parts(
        {text, "Server", static_cast<uint8_t>(emit::ChatCategory::SysBroadcast), "", true}));
    const size_t reached = aoc::operations::deliver_announcement(clients_,
        [this, &text](auto& cs, const auto& key) { return send_gm_callout(cs, key, text); },
        [this, &chat](auto& cs, const auto& key) {
            return send_controller_rpc(cs, cs.addr, key, kClientReceiveChatMessages, chat).has_value();
        });
    gm_chat_feed_.append("announcement", "", "Server", text, {}, std::chrono::system_clock::now(), {}, {}, true);
    return reached;
}

/// The server tick's step: the warning that is due, or the shutdown. The shutdown is the SIGTERM path (src/main.cpp's
/// watcher thread, then GameServer::stop), asked for through the config's callback with the restart exit code.
void tick_restart_schedule() {
    const auto due = restart_schedule_.poll(aoc::operations::RestartSchedule::Clock::now());
    if (!due) return;
    namespace ops = aoc::operations;
    if (due->kind == ops::RestartSchedule::Due::Kind::Warn) {
        const auto text = ops::RestartSchedule::warning_text(due->remaining);
        spdlog::info("[Restart] {} (to {})", text, announce_to_world(text));
        return;
    }
    if (!config_.request_shutdown) {
        spdlog::error("[Restart] The restart is due, but this server has no way to shut itself down; it keeps running");
        return;
    }
    spdlog::warn("[Restart] The scheduled restart is due: shutting down with exit code {}", ops::kRestartExitCode);
    announce_to_world("Server restarting now");
    config_.request_shutdown(ops::kRestartExitCode);
}

/// !announce and !restart. `name` is the GM's character name, for the log.
void add_announce_commands(ChatCommandTable& table, const std::string& name) {
    namespace ops = aoc::operations;
    table.add({"!announce", "<text>", "puts a notice on screen and in every online player's chat",
               [this, name](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto text = in.join();
                   if (text.empty()) return in.reply("Usage: !announce <text>");
                   if (text.size() > kAnnounceMaxBytes)
                       return in.reply("The text is " + std::to_string(text.size()) + " UTF-8 bytes; the transport budget is " +
                                       std::to_string(kAnnounceMaxBytes));
                   const size_t reached = announce_to_world(text);
                   spdlog::info("[GM] {} announces: {} (to {})", name, text, reached);
                   in.reply("Announced to " + std::to_string(reached) + (reached == 1 ? " player" : " players"));
               }});
    table.add({"!restart", "<minutes 1-60> | cancel",
               "restarts the server after the minutes, warning every player; cancel withdraws it",
               [this, name](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto now = ops::RestartSchedule::Clock::now();
                   if (in.empty()) {
                       const auto left = restart_schedule_.remaining(now);
                       return in.reply(left ? ops::RestartSchedule::warning_text(*left) + " (!restart cancel withdraws it)"
                                            : std::string("No restart is scheduled"));
                   }
                   if (in.size() == 1 && in.arguments[0] == "cancel") {
                       if (!restart_schedule_.cancel()) return in.reply("No restart is scheduled");
                       const size_t reached = announce_to_world("Server restart cancelled");
                       spdlog::info("[GM] {} cancels the scheduled restart (to {})", name, reached);
                       return in.reply("Restart cancelled; announced to " + std::to_string(reached) + " players");
                   }
                   const auto minutes = in.number(0);
                   if (in.size() != 1 || !minutes || *minutes < ops::RestartSchedule::kMinMinutes ||
                       *minutes > ops::RestartSchedule::kMaxMinutes)
                       return in.reply("Usage: !restart <minutes 1-60> | cancel");
                   restart_schedule_.schedule(now, static_cast<int>(*minutes));
                   const size_t reached =
                       announce_to_world(ops::RestartSchedule::warning_text(std::chrono::minutes(*minutes)));
                   spdlog::info("[GM] {} schedules a restart in {} minutes (to {})", name, *minutes, reached);
                   in.reply("Restart in " + std::to_string(*minutes) + " minutes; announced to " +
                            std::to_string(reached) + " players");
               }});
}
