// Included inside GameServer (game_server.h), after commissions.inl and story_quests.inl.
//
// Node experience: which node a player's action earns it for, and what is added. The rules and amounts are
// features/nodes/data/node_experience.h, the counting, the idx-28 percent and the level-up are NodeLevelService's
// (features/nodes/net/node_level_service.h); this is the server's side of the sources (protocol notes
// "Node experience").

/// `amount` at AOC_NODE_XP_RATE (docs/dev-settings.md) and the live xp_node factor (NodeExperience::scaled): what a grant adds and what its
/// line says. Retail's is 1.
static int32_t node_experience_amount(int32_t amount) {
    static const uint32_t rate = aoc::config::dev_settings::uint("AOC_NODE_XP_RATE");
    return aoc::world::NodeExperience::scaled(amount, rate);
}

/// `amount` experience (at AOC_NODE_XP_RATE) for `node`, counted when it names a node of the map's table. False when it
/// is not counted.
bool earn_node_experience(uint64_t node, int32_t amount) {
    return node && amount > 0 && node_levels_.add_experience(static_cast<int64_t>(node), node_experience_amount(amount));
}

/// A scaled amount as an int32 grant: a config with big amounts and a big modifier must not wrap (Public Works clamps the same way).
static int32_t clamp_node_xp(int64_t amount) {
    return static_cast<int32_t>(std::clamp<int64_t>(amount, 0, std::numeric_limits<int32_t>::max()));
}

/// `raw` node experience as a player of `client_key`'s level earns it: retail multiplies every node activity by the
/// player-level modifier (config/nodes.json "experience", docs/node-growth.md "The player-level modifier"). Before
/// AOC_NODE_XP_RATE, which earn_node_experience and the callout apply themselves.
int32_t node_xp_for_player(int32_t raw, const std::string& client_key) {
    return clamp_node_xp(node_settings_.xp.scale(raw, citizenship_level(client_key)));
}

/// A harvest finished: the node whose zone of influence the harvester stands in earns config/nodes.json's
/// experience.gather (28 at level 10+), and the Node/PlayerNodeExperience line says so. Nothing where no zone is painted
/// or the position is not known. The attribution is inferred (protocol notes "Node experience": which node).
void earn_gathering_node_experience(ClientState& cs, const std::string& client_key) {
    const auto node = story_node_here(cs);
    const auto amount = node_xp_for_player(node_settings_.xp.gather, client_key);
    if (!earn_node_experience(node, amount)) return;
    send_node_experience_callout(cs, client_key, story_node_name(cs), amount);
}

/// A kill of a creature whose reward multiplier is `multiplier`: kill x multiplier x the player-level modifier.
int32_t node_xp_for_kill(float multiplier, const std::string& client_key) {
    return clamp_node_xp(node_settings_.xp.kill_amount(multiplier, citizenship_level(client_key)));
}

/// A caravan turn-in that paid out at `node`: config/nodes.json's experience.caravan (270 raw -- THIS SERVER'S OWN value,
/// retail has none), when "caravans" is on.
void earn_caravan_node_experience(uint64_t node, const std::string& client_key) {
    if (!node_settings_.xp.caravans || node_settings_.xp.caravan <= 0) return;
    earn_node_experience(node, client_key.empty() ? node_settings_.xp.caravan : node_xp_for_player(node_settings_.xp.caravan, client_key));
}
