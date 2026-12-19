// Included inside install_dev_api. The database checks account powers and resolves the target itself.
// Live authority comes only from the scoped operator; the file inbox retains its trusted-process fallback.
const auto gm_moderate = [this, text](const Params& p, bool kick) {
    const auto actor_id = p.value("actor", std::string()), target_id = text(p, "target"), reason = text(p, "reason");
    const auto valid_id = [](const std::string& id) {
        return id.size() == 32 && std::all_of(id.begin(), id.end(), [](unsigned char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        });
    };
    const auto* principal = dev_->live_operator();
    // A live request never supplies its authority as a parameter. A file request already has machine authority,
    // but may use an authenticated account to receive the same durable capability check and audit attribution.
    const auto actor_account = dev_->live() ? (principal ? principal->account_id : std::string())
                                            : p.value("operator_account", std::string());
    const auto valid_account = [&valid_id](const std::string& id) {
        if (valid_id(id)) return true;
        if (id.size() != 36) return false;
        std::string compact;
        for (size_t i = 0; i < id.size(); ++i) {
            if (i == 8 || i == 13 || i == 18 || i == 23) { if (id[i] != '-') return false; }
            else compact += id[i];
        }
        return valid_id(compact);
    };
    const auto status = kick ? std::string("kick") : text(p, "status");
    const auto minutes = p.value("minutes", int64_t{0});
    if ((!actor_account.empty() ? !valid_account(actor_account) : !valid_id(actor_id)) ||
        (dev_->live() && !principal) || !valid_id(target_id) || reason.empty() || reason.size() > 200 ||
        std::any_of(reason.begin(), reason.end(), [](unsigned char c) { return c < 32 || c == 127; }) ||
        (!kick && status != "active" && status != "suspended" && status != "banned") ||
        minutes < 0 || minutes > 525600 || (status == "suspended" && minutes < 1))
        return CommandAnswer::refused("bad_params", "Moderation needs character ids, a one-line reason, and a valid status/duration");
    CommandAnswer refusal;
    auto actor_name = std::string("account ") + actor_account;
    if (actor_account.empty()) {
        const auto actor_key = dev_api_player_key({{"target", actor_id}}, refusal);
        if (!actor_key) return refusal;
        const auto actor = character_states_.snapshot(*actor_key);
        if (!actor || !actor->identity.game_master)
            return CommandAnswer::refused("not_gm", "The selected operator is not a game master");
        actor_name = actor->identity.name;
    }
    std::optional<std::string> kicked_key;
    if (kick) {
        kicked_key = dev_api_player_key({{"target", target_id}}, refusal);
        if (!kicked_key) return refusal;
        const auto* target = clients_.find(*kicked_key);
        if (!target || target->bot) return CommandAnswer::refused("protected", "Use the bot controls for a bot");
    }
    std::string result;
    std::vector<std::string> account_chars;
    try {
        aoc::gm_tools::GmModerationStore store(config_.require_database());
        result = actor_account.empty()
            ? store.moderate(actor_id, target_id, status, static_cast<uint32_t>(minutes), reason)
            : store.moderate_as_account(actor_account, target_id, status, static_cast<uint32_t>(minutes), reason);
        if (result == "ok" && !kick && (status == "banned" || status == "suspended")) {
            try {
                account_chars = store.account_characters(target_id);
            } catch (const std::exception&) {
                account_chars = {target_id};
            }
        }
    } catch (const aoc::storage::pg::DatabaseError& error) {
        spdlog::warn("[GM] Moderation could not be stored (SQLSTATE {})", error.sqlstate());
        return CommandAnswer::refused("unavailable", "Moderation could not be stored; check the database and the GM function grant (tools/db/roles.sql)");
    }
    if (result != "ok")
        return CommandAnswer::refused(result, result == "protected" ? "You cannot moderate yourself or a staff account here"
                                                   : result == "none" ? "No character with that id" : "The active account does not have permission");
    size_t disconnected = 0;
    if (kick) {
        auto* target = clients_.find(*kicked_key);
        if (!target) return CommandAnswer::refused("not_online", "The player disconnected before the kick");
        target->gm_disconnect_requested = true;  // reaped between packets, never while an RPC holds a ClientState&
        disconnected = 1;
    } else if (status == "banned" || status == "suspended") {
        if (std::find(account_chars.begin(), account_chars.end(), target_id) == account_chars.end())
            account_chars.push_back(target_id);
        std::string banned_account;
        for (const auto& [key, client] : clients_) {
            if (client.bot) continue;
            const auto snap = character_states_.snapshot(key);
            const auto& cid = !client.char_id.empty() ? client.char_id : (snap ? snap->identity.id : std::string());
            if (!cid.empty() && std::find(account_chars.begin(), account_chars.end(), cid) != account_chars.end()) {
                const auto acct = aoc::gm_tools::chat_account_id(client.account);
                if (!acct.empty() && acct != aoc::accounts::kDevAccountId) banned_account = acct;
            }
        }
        for (auto& [key, client] : clients_) {
            if (client.bot) continue;
            const auto snap = character_states_.snapshot(key);
            const auto& cid = !client.char_id.empty() ? client.char_id : (snap ? snap->identity.id : std::string());
            const bool match_char = !cid.empty() && std::find(account_chars.begin(), account_chars.end(), cid) != account_chars.end();
            const bool match_account = !banned_account.empty() && aoc::gm_tools::same_chat_account(client.account, banned_account);
            if (match_char || match_account) {
                client.gm_disconnect_requested = true;
                ++disconnected;
            }
        }
    }
    spdlog::info("[GM] {} by {} {} character {}: {}", actor_name,
                 principal ? principal->describe() : std::string("local tools"), status, target_id,
                 aoc::anticheat::escape_log_text(reason));
    CommandAnswer out;
    out.data = {{"character_id", target_id}, {"status", status}, {"disconnected", disconnected}};
    out.say(kick ? "Player disconnect queued"
                 : status == "active" ? "Account reinstated"
                 : disconnected > 0 ? "Account moderation saved; sessions revoked and player disconnect queued"
                                    : "Account moderation saved; sessions revoked");
    return out;
};
api.add({"player.moderate", "bans, suspends or reinstates a character's account; staff and one's own account are protected",
         {target_param, {"actor", Type::Text, false, "an online GM character id for legacy local tools"},
          {"operator_account", Type::Text, false, "verified account for local file tools; ignored on live"},
          {"status", Type::Text, true, "banned, suspended or active"}, {"minutes", Type::Integer, false, "suspension minutes, 1-525600"},
          {"reason", Type::Text, true, "one-line reason, at most 200 bytes"}}, "player",
         [gm_moderate](const Params& p, const std::string&) { return gm_moderate(p, false); }});
api.add({"player.kick", "disconnects an online character; staff and one's own account are protected",
         {target_param, {"actor", Type::Text, false, "an online GM character id for legacy local tools"},
          {"operator_account", Type::Text, false, "verified account for local file tools; ignored on live"},
          {"reason", Type::Text, true, "one-line reason, at most 200 bytes"}}, "player",
         [gm_moderate](const Params& p, const std::string&) { return gm_moderate(p, true); }});

const auto gm_chatban = [this, text](const Params& p, bool clear) {
    const auto actor_id = p.value("actor", std::string()), target = text(p, "target"), reason = text(p, "reason");
    const auto valid_id = [](const std::string& id) {
        return id.size() == 32 && std::all_of(id.begin(), id.end(), [](unsigned char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        });
    };
    const auto* principal = dev_->live_operator();
    const auto actor_account = dev_->live() ? (principal ? principal->account_id : std::string())
                                            : p.value("operator_account", std::string());
    const auto valid_account = [&valid_id](const std::string& id) {
        if (valid_id(id)) return true;
        if (id.size() != 36) return false;
        std::string compact;
        for (size_t i = 0; i < id.size(); ++i) {
            if (i == 8 || i == 13 || i == 18 || i == 23) { if (id[i] != '-') return false; }
            else compact += id[i];
        }
        return valid_id(compact);
    };
    const auto minutes = p.value("minutes", int64_t{0});
    if ((!actor_account.empty() ? !valid_account(actor_account) : !valid_id(actor_id)) ||
        (dev_->live() && !principal) || target.empty() || target.size() > 64 ||
        reason.empty() || reason.size() > 200 ||
        std::any_of(reason.begin(), reason.end(), [](unsigned char c) { return c < 32 || c == 127; }) ||
        (!clear && (minutes < 0 || minutes > static_cast<int64_t>(aoc::gm_tools::kMaxChatBanMinutes))))
        return CommandAnswer::refused("bad_params", "Chat ban needs a target name or character id, a one-line reason, and minutes 0-525600 (0 = permanent)");
    CommandAnswer refusal;
    auto actor_name = std::string("account ") + actor_account;
    if (actor_account.empty()) {
        const auto actor_key = dev_api_player_key({{"target", actor_id}}, refusal);
        if (!actor_key) return refusal;
        const auto actor = character_states_.snapshot(*actor_key);
        if (!actor || !actor->identity.game_master)
            return CommandAnswer::refused("not_gm", "The selected operator is not a game master");
        actor_name = actor->identity.name;
    }
    aoc::gm_tools::ChatBanMutationResult res;
    try {
        aoc::gm_tools::GmChatBanStore store(config_.require_database());
        if (clear) {
            res = actor_account.empty()
                ? store.clear_by_character(actor_id, target, reason)
                : store.clear_by_account(actor_account, target, reason);
        } else {
            res = actor_account.empty()
                ? store.set_by_character(actor_id, target, static_cast<uint32_t>(minutes), reason)
                : store.set_by_account(actor_account, target, static_cast<uint32_t>(minutes), reason);
        }
    } catch (const aoc::storage::pg::DatabaseError& error) {
        spdlog::warn("[ChatBan] Dev-API {} failed (SQLSTATE {})", clear ? "unchatban" : "chatban", error.sqlstate());
        return CommandAnswer::refused("unavailable", "Chat ban could not be stored; check migration 219 and tools/db/roles.sql");
    }
    if (res.outcome != "ok") {
        if (res.outcome == "not_banned") {
            gm_chat_bans_.clear(res.account_id);
            return CommandAnswer::refused("not_banned", "That account is not currently chat-banned");
        }
        return CommandAnswer::refused(res.outcome, res.outcome == "protected" ? "You cannot chat-ban yourself or a staff account"
                                                 : res.outcome == "none" ? "No character matching that target"
                                                                         : "The active account does not have permission");
    }
    const int64_t now_epoch = std::chrono::duration_cast<std::chrono::seconds>(
                                  std::chrono::system_clock::now().time_since_epoch()).count();
    size_t notified = 0;
    if (clear) {
        gm_chat_bans_.clear(res.account_id);
        notified = notify_account_chat_status(res.account_id, "Your chat ban has been lifted.");
    } else {
        aoc::gm_tools::ChatBanEntry entry;
        entry.account_id = res.account_id;
        entry.characters = res.character_name;
        entry.reason = res.reason.empty() ? reason : res.reason;
        entry.actor = principal ? principal->describe() : actor_name;
        entry.created_epoch = now_epoch;
        entry.until_epoch = res.until_epoch;
        gm_chat_bans_.set(entry);
        const auto dur_label = aoc::gm_tools::format_chatban_duration_minutes(static_cast<uint32_t>(minutes));
        const auto notice = minutes == 0
            ? ("You have been permanently chat-banned. Reason: " + entry.reason)
            : ("You have been chat-banned for " + dur_label + ". Reason: " + entry.reason);
        notified = notify_account_chat_status(res.account_id, notice);
    }
    spdlog::info("[ChatBan] {} by {} {} target {} (account {}): {}", actor_name,
                 principal ? principal->describe() : std::string("local tools"),
                 clear ? "unchatbanned" : "chatbanned", res.character_name, res.account_id,
                 aoc::anticheat::escape_log_text(reason));
    CommandAnswer out;
    out.data = {{"account_id", res.account_id}, {"character_name", res.character_name}, {"notified", notified}};
    if (!clear) {
        out.data["minutes"] = minutes;
        out.data["reason"] = res.reason.empty() ? reason : res.reason;
        if (res.until_epoch) out.data["until_epoch"] = *res.until_epoch;
        else out.data["until_epoch"] = nullptr;
    }
    out.say(clear ? "Chat ban lifted" : "Account chat ban saved");
    return out;
};
api.add({"player.chatban", "chat-bans a character's account across all chat channels; staff and one's own account are protected",
         {{"target", Type::Text, true, "character id or name"},
          {"actor", Type::Text, false, "an online GM character id for legacy local tools"},
          {"operator_account", Type::Text, false, "verified account for local file tools; ignored on live"},
          {"minutes", Type::Integer, true, "0 for permanent, or 1-525600 minutes"},
          {"reason", Type::Text, true, "one-line reason, at most 200 bytes"}}, "player",
         [gm_chatban](const Params& p, const std::string&) { return gm_chatban(p, false); }});
api.add({"player.unchatban", "lifts an account-wide chat ban",
         {{"target", Type::Text, true, "character id, character name, or account uuid"},
          {"actor", Type::Text, false, "an online GM character id for legacy local tools"},
          {"operator_account", Type::Text, false, "verified account for local file tools; ignored on live"},
          {"reason", Type::Text, true, "one-line reason, at most 200 bytes"}}, "player",
         [gm_chatban](const Params& p, const std::string&) { return gm_chatban(p, true); }});
api.add({"player.chatbans", "lists active account-wide chat bans", {}, "player",
         [this](const Params&, const std::string&) {
             const int64_t now_epoch = std::chrono::duration_cast<std::chrono::seconds>(
                                           std::chrono::system_clock::now().time_since_epoch()).count();
             try {
                 aoc::gm_tools::GmChatBanStore store(config_.require_database());
                 if (store.permitted()) gm_chat_bans_.replace_all(store.list_active());
             } catch (const std::exception&) {}
             const auto active = gm_chat_bans_.list_active(now_epoch);
             nlohmann::json arr = nlohmann::json::array();
             for (const auto& b : active) {
                 nlohmann::json row = {{"account_id", b.account_id}, {"username", b.username},
                                       {"characters", b.characters}, {"reason", b.reason},
                                       {"actor", b.actor}, {"created_epoch", b.created_epoch},
                                       {"remaining", aoc::gm_tools::format_chatban_remaining(b.until_epoch, now_epoch)}};
                 if (b.until_epoch) row["until_epoch"] = *b.until_epoch;
                 else row["until_epoch"] = nullptr;
                 arr.push_back(std::move(row));
             }
             CommandAnswer out;
             out.data = {{"count", active.size()}, {"bans", std::move(arr)}};
             out.say(fmt::format("{} active chat ban(s)", active.size()));
             return out;
         }});
