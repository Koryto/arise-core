// Included inside install_dev_api. Chat is structured game state, not a process-log search.
const auto gm_chat_channels = [](bool can_send) {
    auto channels = Params::array();
    for (const auto& [id, label] : std::vector<std::pair<std::string, std::string>>{
            {"say", "Say / local"}, {"shout", "Shout"}, {"global", "Global"},
            {"guild", "Guild (private)"}, {"party", "Party (private)"}, {"tell", "Whisper (private)"},
            {"announcement", "Announcements"}})
        channels.push_back({{"id", id}, {"label", label}, {"can_send", can_send && id != "announcement"}});
    return channels;
};
api.add({"chat.list", "reads public chat and one's own private conversations; investigating others needs chat.read_private",
         {{"after", Type::Integer, false, "nonnegative cursor"}, {"limit", Type::Integer, false, "1-100 messages"},
          {"mode", Type::Text, false, "tail (newest), after (new messages), or before (older live messages)"},
          {"before", Type::Integer, false, "exclusive message id for an older live page"},
          {"channel", Type::Text, false, "a listed channel, or empty for all visible channels"},
          {"player", Type::Text, false, "exact participant name or character id, at most 128 bytes"},
          {"direction", Type::Text, false, "any, from, or to the participant"},
          {"other", Type::Text, false, "exact second participant for a two-person conversation"},
          {"text", Type::Text, false, "text search, at most 128 bytes"},
          {"own_only", Type::Boolean, false, "further restrict private messages to one's own conversations"},
          {"operator_account", Type::Text, false, "verified account for local file tools; ignored on live"}}, "chat",
         [this, gm_chat_channels](const Params& p, const std::string&) {
             const auto* principal = dev_->live_operator();
             const bool trusted = !dev_->live() && !p.contains("operator_account");
             const auto account = dev_->live() ? (principal ? principal->account_id : std::string())
                                                : p.value("operator_account", std::string());
             if (!trusted && (aoc::gm_tools::chat_account_id(account).empty() || !gm_permissions_.allows(account, "chat.read")))
                 return CommandAnswer::refused("forbidden", "This account cannot read chat");
             if ((p.contains("after") && p.at("after") < 0) ||
                 (p.contains("before") && p.at("before") < 0) ||
                 (p.contains("limit") && (p.at("limit") < 1 || p.at("limit") > aoc::gm_tools::kChatPageMessages)))
                 return CommandAnswer::refused("bad_params", "after is nonnegative and limit is 1-100");
             aoc::gm_tools::ChatQuery query;
             query.after = p.value("after", uint64_t{0});
             query.limit = p.value("limit", size_t{50});
             query.channel = p.value("channel", std::string());
             query.player = p.value("player", std::string());
             query.text = p.value("text", std::string());
             query.mode = p.value("mode", std::string("after"));
             query.before = p.value("before", uint64_t{0});
             query.direction = p.value("direction", std::string("any"));
             query.other = p.value("other", std::string());
             query.account = account;
             const bool own_only = p.value("own_only", false);
             query.read_private = !own_only && (trusted || gm_permissions_.allows(account, "chat.read_private"));
             aoc::gm_tools::ChatPage page;
             try { page = gm_chat_feed_.read(query); }
             catch (const std::invalid_argument& error) { return CommandAnswer::refused("bad_params", error.what()); }
             auto messages = Params::array();
             for (const auto& message : page.messages)
                 messages.push_back({{"id", message.id}, {"time", message.time}, {"channel", message.channel},
                                     {"sender", message.sender}, {"character_id", message.character_id}, {"text", message.text},
                                     {"target", message.target}, {"target_character_id", message.target_character_id}, {"gm", message.gm}});
             const auto archive = gm_chat_feed_.archive_status();
             CommandAnswer out;
             out.data = {{"messages", std::move(messages)}, {"next", page.next}, {"oldest", page.oldest}, {"lost", page.lost},
                         {"first", page.first}, {"has_more", page.has_more}, {"has_older", page.has_older}, {"reset", page.reset}, {"paging_version", 2}, {"feed_id", page.feed_id},
                         {"archive", {{"enabled", archive.enabled}, {"healthy", archive.healthy}, {"queued", archive.queued},
                                      {"written", archive.written}, {"dropped", archive.dropped}, {"retention_days", 7}, {"max_bytes", archive.max_bytes}}},
                         {"channels", gm_chat_channels(trusted || gm_permissions_.allows(account, "chat.send"))},
                         {"max_message_bytes", aoc::gm_tools::kGmChatMessageBytes}, {"max_announcement_bytes", aoc::gm_tools::kGmChatMessageBytes},
                         {"read_scope", query.read_private ? "all_private" : "public_and_own_private"}};
             return out;
         }, kRead});

api.add({"chat.send", "sends plain GM chat as your signed-in dashboard account (or optionally as your own online GM character)",
         {{"target", Type::Text, false, "optional online GM character name or id; omit to speak as your signed-in dashboard account"},
          {"channel", Type::Text, true, "say, shout, global, guild, party or tell"},
          {"text", Type::Text, true, "a plain UTF-8 GM line within the 8192-byte transport budget"},
          {"recipient", Type::Text, false, "an exact online name or character id, only for tell"},
          {"to", Type::Text, false, "target player (for say, shout, party or tell) or guild name (for guild) when speaking as your dashboard account"},
          {"operator_account", Type::Text, false, "verified account for local file tools; ignored on live"},
          {"operator_name", Type::Text, false, "operator display name for local file tools; ignored on live"}}, "chat",
         [this](const Params& p, const std::string&) {
             const auto channel = p.at("channel").get<std::string>();
             const auto category = aoc::gm_tools::send_chat_category(channel);
             const auto message = p.at("text").get<std::string>();
             if (!category) return CommandAnswer::refused("bad_params", "Pick a listed send channel");
             if (const auto why = aoc::gm_tools::chat_message_error(message, true)) return CommandAnswer::refused("bad_params", *why);
             if (p.contains("recipient") && channel != "tell")
                 return CommandAnswer::refused("bad_params", "Only a whisper has a recipient");
             const auto* principal = dev_->live_operator();
             const bool trusted = !dev_->live() && !p.contains("operator_account");
             const auto account = dev_->live() ? (principal ? principal->account_id : std::string())
                                                : p.value("operator_account", std::string());
             const auto target_value = p.value("target", std::string());
             const auto resolve_tell_recipient = [&](const std::string& recipient, std::string& out_name, CommandAnswer& err) -> bool {
                 if (recipient.empty() || recipient.size() > 128 ||
                     std::any_of(recipient.begin(), recipient.end(), [](unsigned char c) { return c < 32 || c == 127; })) {
                     err = CommandAnswer::refused("bad_params", "A whisper needs an exact online name or character id");
                     return false;
                 }
                 size_t matches = 0;
                 for (const auto& [other_key, other] : clients_) {
                     if (other.bot || other.phase < ClientState::CONNECTED || !other.world_bootstrap_complete) continue;
                     const auto target = character_states_.snapshot(other_key);
                     if (!target || (!aoc::stats::ci_equals(target->identity.id, recipient) && !aoc::stats::ci_equals(target->identity.name, recipient))) continue;
                     out_name = target->identity.name;
                     ++matches;
                 }
                 if (matches != 1) {
                     err = CommandAnswer::refused(matches ? "ambiguous" : "not_online", "Pick one unique online whisper recipient");
                     return false;
                 }
                 // route_chat selects a tell by seated name. An id cannot silently pick the first duplicate name.
                 size_t names = 0;
                 for (const auto& [other_key, other] : clients_) {
                     if (other.bot || other.phase < ClientState::CONNECTED || !other.world_bootstrap_complete) continue;
                     const auto name = character_states_.name_of(other_key);
                     if (name && aoc::stats::ci_equals(*name, out_name)) ++names;
                 }
                 if (names != 1) {
                     err = CommandAnswer::refused("ambiguous", "That whisper recipient's name is not unique");
                     return false;
                 }
                 return true;
             };
             if (target_value.empty()) {
                 if (!trusted && (aoc::gm_tools::chat_account_id(account).empty() || !gm_permissions_.allows(account, "chat.send")))
                     return CommandAnswer::refused("forbidden", "This account cannot send game chat");
                 const std::string sender_name = dev_->live()
                     ? (principal ? principal->username : std::string())
                     : p.value("operator_name", principal ? principal->username : std::string("Console"));
                 if (sender_name.empty() || sender_name.size() > 128 ||
                     std::any_of(sender_name.begin(), sender_name.end(), [](unsigned char c) { return c < 32 || c == 127; }))
                     return CommandAnswer::refused("bad_params", "A signed-in dashboard username is required to send chat without a character");
                 std::string to;
                 if (channel == "tell") {
                     const auto recipient = p.contains("recipient") ? p.value("recipient", std::string()) : p.value("to", std::string());
                     CommandAnswer err;
                     if (!resolve_tell_recipient(recipient, to, err)) return err;
                 } else if (channel != "global") {
                     to = p.value("to", std::string());
                     if (to.empty() || to.size() > 128 ||
                         std::any_of(to.begin(), to.end(), [](unsigned char c) { return c < 32 || c == 127; }))
                         return CommandAnswer::refused("bad_params", "Name the player or guild it goes to");
                 }
                 const auto sent = deliver_operator_chat(sender_name, account, channel, to, message);
                 if (!sent.accepted) return CommandAnswer::refused(sent.code, sent.error);
                 spdlog::info("[GM] {} spoke from dashboard in {}{} (reached {})", sender_name, channel,
                              to.empty() ? std::string() : " to " + to, sent.reached);
                 CommandAnswer out;
                 out.data = {{"channel", channel}, {"sender", sender_name}, {"character_id", ""}, {"reached", sent.reached}};
                 out.say(fmt::format("Sent as {} to {} listener(s)", sender_name, sent.reached));
                 return out;
             }
             CommandAnswer refusal;
             const auto key = dev_api_player_key(p, refusal);
             if (!key) return refusal;
             auto* cs = clients_.find(*key);
             const auto state = character_states_.snapshot(*key);
             if (!cs || !state || cs->bot || !cs->world_bootstrap_complete)
                 return CommandAnswer::refused("not_online", "Choose your online character after it has entered the world");
             if (!state->identity.game_master) return CommandAnswer::refused("not_gm", "Chat from the web console needs your GM character");
             if (!trusted && (!aoc::gm_tools::same_chat_account(account, cs->account) || !gm_permissions_.allows(account, "chat.send")))
                 return CommandAnswer::refused("forbidden", "Choose a GM character belonging to your signed-in account");
             aoc::protocol::emit::ChatMessage outgoing;
             outgoing.subject_name = state->identity.name;  // never a name supplied by the web caller
             outgoing.category = *category;
             outgoing.quote = message;
             if (channel == "tell") {
                 const auto recipient = p.value("recipient", std::string());
                 CommandAnswer err;
                 if (!resolve_tell_recipient(recipient, outgoing.target_name, err)) return err;
             }
             const auto sent = deliver_player_chat(*cs, *key, outgoing, true);
             if (!sent.accepted) return CommandAnswer::refused(sent.code, sent.error);
             CommandAnswer out;
             out.data = {{"channel", channel}, {"sender", state->identity.name}, {"character_id", state->identity.id},
                         {"reached", sent.reached}};
             return out;
         }});
