// Included in GameServer's class body. The friends list (features/friends, docs/friends.md): the server's hooks for
// FriendsService. Every rule is the service's; these are one-line forwards.

aoc::storage::pg::FriendStore friend_store_{config_.require_database()};
std::set<std::string> friends_exported_;   // connections whose SocialComponent the friends list exported itself (mail off)

/// The connection's SocialComponent, the one the mail exports at login; with the mail off, exported here once per connection.
/// 0 when it cannot be (the friends list and the party members' stats, PartyFrameRelay::send_member_stats).
uint64_t social_component(const std::string& key) {
    if (!clients_.find(key)) return 0;
    if (mail_) {
        if (!mail_->ensure_exported(key)) return 0;
    } else if (!friends_exported_.count(key)) {
        if (!mail_export(key)) return 0;
        friends_exported_.insert(key);
    }
    return social_component_guid(key);
}

aoc::friends::FriendsService::Hooks friends_hooks() {
    aoc::friends::FriendsService::Hooks hooks;
    hooks.now = [] {
        return static_cast<int64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    };
    hooks.character_of = [this](const std::string& key) -> std::optional<std::string> {
        const auto* cs = clients_.find(key);
        if (!cs || cs->bot || cs->char_id.empty()) return std::nullopt;
        return cs->char_id;
    };
    // The live connection of a character: its seated WorldState owner first (so a dying socket not yet reaped
    // cannot outrank the replacement connection that took over the character, #1101), then the one active last.
    hooks.connection_of = [this](const std::string& character) -> std::optional<std::string> {
        if (const auto seated = caster_of(character)) return seated;
        const ClientState* best = nullptr;
        std::string best_key;
        for (const auto& [key, cs] : clients_) {
            if (cs.bot || cs.char_id != character || cs.phase < ClientState::CONNECTED) continue;
            if (!best || cs.last_activity > best->last_activity) {
                best = &cs;
                best_key = key;
            }
        }
        return best ? std::optional<std::string>(best_key) : std::nullopt;
    };
    hooks.ready = [this](const std::string& key) {
        auto* cs = clients_.find(key);
        return cs && cs->world_bootstrap_complete && cs->world_traffic_ready(key);
    };
    hooks.social_component = [this](const std::string& key) { return social_component(key); };
    hooks.send_block = [this](const std::string& key, const aoc::protocol::emit::BunchWriter& block) {
        auto* cs = clients_.find(key);
        return cs && send_reliable_blocks(*cs, cs->addr, key, kControllerChannel, block);
    };
    hooks.send_controller = [this](const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& p) {
        auto* cs = clients_.find(key);
        return cs && send_controller_rpc(*cs, cs->addr, key, field, p).has_value();
    };
    hooks.tell = [this](const std::string& key, const std::string& text) { item_action_tell(key, text); };
    hooks.callout = [this](const std::string& key, const aoc::protocol::emit::Callout& callout) {
        return send_stamped_callout(key, callout);
    };
    hooks.archetype = [](const std::string& class_name) { return aoc::world::archetype_number(class_name); };
    hooks.on_unfriend = [this](const std::string& a, const std::string& b) {
        recent_allies_.note_unfriended(a, b, synchronized_seconds());
    };
    return hooks;
}
aoc::friends::FriendsService friends_{friend_store_, friends_hooks()};
