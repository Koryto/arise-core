// Included in GameServer's class body. Node wars (features/wars, docs/node-wars.md): the server's hooks for NodeWarService,
// built in start() beside the lawless zones. Every rule is the service's; these are one-line forwards.

/// The war table, the ZOIs' nodes, the store and the service. A war table that does not load leaves the service with no
/// war to declare (every declaration is refused as "not in the war table"), and a store that cannot be read leaves it
/// with none running; neither stops the server.
void node_wars_start() {
    war_catalog_.emplace(aoc::wars::WarCatalog::load(config_.design_directory / "wars.json"));
    if (!war_catalog_->problem().empty())
        spdlog::error("[NodeWar] design/wars.json {}; no war can be declared", war_catalog_->problem());
    war_zoi_nodes_ = aoc::wars::load_zoi_nodes(config_.design_directory / "zois.json");
    spdlog::info("[NodeWar] {} wars in the war table, {} ZOIs with a node", war_catalog_->size(), war_zoi_nodes_.size());
    node_war_store_.emplace(config_.require_database());
    node_wars_.emplace(*war_catalog_, &*node_war_store_, node_war_hooks());
    node_wars_->load();
}

/// The service's doors into this server: one-line forwards to the connections, the node levels, the commissions and
/// the alignment catalog (a test builds the service with them and a store of its own).
aoc::wars::NodeWarService::Hooks node_war_hooks() {
    aoc::wars::NodeWarService::Hooks hooks;
    hooks.now = [] {
        return static_cast<int64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    };
    hooks.fresh_guid = [] { return new_commission_guid(); };
    // Only the map's settlements (the typed nodes) go to war.
    hooks.node_name = [this](int64_t node) -> std::string {
        const auto* record = city_node_catalog().record(node);
        if (!record || record->map_name != aoc::net::world_state::NodeLevelService::kMap || !record->settlement()) return {};
        return record->label();
    };
    hooks.node_level = [this](int64_t node) -> uint8_t { return node_levels_.level_if_loaded(node); };
    hooks.sovereign_of = [this](int64_t node) -> int64_t { return node_levels_.sovereign_if_loaded(node); };
    hooks.consume_war_token = [this](int64_t node, uint64_t record) -> std::string {
        return mayor_commissions_ ? mayor_commissions_->consume_war_token(node, record)
                                  : std::string("the mayoral commissions are not running");
    };
    hooks.charges_changed = [this](int64_t node) { node_levels_.push_summary(node, ""); };
    hooks.connections = [this] {
        std::vector<aoc::wars::NodeWarService::Connection> out;
        for (auto& [key, cs] : clients_) {
            if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id.empty()) continue;
            aoc::wars::NodeWarService::Connection c{key, cs.char_id, stored_.node_roles(cs.char_id).citizen, 0};
            if (cs.position_current) {
                const auto& at = *cs.position_current;
                const auto zoi = creature_loot().zone_at(at[0], at[1], at[2]).zoi_id;
                if (const auto it = war_zoi_nodes_.find(zoi); it != war_zoi_nodes_.end()) c.zoi_node = it->second;
            }
            out.push_back(std::move(c));
        }
        return out;
    };
    hooks.mayor_of = [this](const std::string& key) -> int64_t {
        const auto* cs = clients_.find(key);
        return cs && !cs->char_id.empty() ? stored_.node_roles(cs->char_id).mayor : 0;
    };
    hooks.send_controller = [this](const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& p) {
        auto* cs = clients_.find(key);
        return cs && send_controller_rpc(*cs, cs->addr, key, field, p).has_value();
    };
    hooks.send_character = [this](const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& p) {
        auto* cs = clients_.find(key);
        return cs && send_pawn_rpc(*cs, cs->addr, key, field, p);
    };
    hooks.alignments_changed = [this](const std::string& key) { refresh_war_alignments(key); };
    hooks.tell = [this](const std::string& key, const std::string& text) { item_action_tell(key, text); };
    hooks.alignment_named = [this](const std::string& name) -> uint64_t {
        const auto* record = relationship_catalog().alignment(name);
        return record ? record->id : 0;
    };
    return hooks;
}

/// After the war pass changed `client_key`'s war flags: its own AlignmentComponent goes again whole, the other players'
/// views of its body, and its client re-reads the bodies of the war's other flagged players
/// (features/wars/net/game_server_node_wars.cpp).
void refresh_war_alignments(const std::string& client_key);
