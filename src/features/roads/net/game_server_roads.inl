// ============================================================================
//  features/roads/net/game_server_roads.inl -- GameServer's road buff (docs/mounts.md "Roads")
//
//  Included inside the GameServer class body; the definitions are in game_server_roads.cpp. A summoned mount on a
//  road holds the road's Road_Tn_Speed_Mount in its own effects (`mount_effects_`, the path a Cleric's buffs on a
//  mount take: its owner and every player watching it see "Road Swiftness" in its CurrentEffects) and its
//  MoveSpeedMult adds the tier's bonus. Judged on the mount's own moves, on each heartbeat while it stands, and for
//  every summoned mount when a node's level changes (INFERRED from retail's URoadSubsystem::OnCityNodeLevelUp, a name
//  only). Everything here is touched under client_mu_.
// ============================================================================

/// design/roads.json and design/road-presets.json, with every typed node's platform roads placed
/// (world/road_network.h). Empty when config/roads.json is off or either file did not read: no mount is then judged,
/// no road effect is held, and MoveSpeedMult is the Dash's alone, as before roads.
std::optional<aoc::world::RoadNetwork> roads_;
aoc::world::RoadSettings road_settings_;
/// Moved on when a node's level or its platform changes: every mount is judged again (`update_mount_road`).
uint64_t road_generation_ = 1;
/// What a Road_Tn_Speed_Mount record is, read once from the effect records (their lookup by id is a walk).
struct RoadEffect {
    bool known = false;
    std::string name;
    std::string category;
    std::vector<std::string> tags;
    double bonus = 0;  // what it adds to MoveSpeedMult (aoc::world::move_speed_bonus)
};
std::map<uint64_t, RoadEffect> road_effects_;

/// config/roads.json, then the two design files and each typed node's platform (start()).
void initialize_roads();
/// Stands `node`'s town roads at `level` (aoc::world::place_node_roads); nothing for a node without a platform.
void place_road_platform(int64_t node, uint8_t level);
/// config/roads.json join_bridges: the world roads that end at a bridge's abutments are joined across its deck, read from
/// the structure collision (aoc::world::RoadNetwork::join_bridges, this server's own rule, #1778).
void join_road_bridges();
/// NodeLevelRelay::level_changed: the node's roads take their new appearance, and every summoned mount is judged
/// again where it stands.
void roads_level_changed(int64_t node, uint8_t level);
const RoadEffect& road_effect(uint64_t record);
/// Judges the mount of `cs` where it is now and, when its road changed, takes the old buff off, puts the new one on
/// and sends its MoveSpeedMult. Nothing for a mount that is leaving or dead: its actor goes, and its effects with it.
void update_mount_road(ClientState& cs, const std::string& client_key);
/// The mount's MoveSpeedMult: 1, its road's bonus and, while its Dash runs, the Dash's share
/// (aoc::world::mount_speed_multiplier).
float mount_speed(const ClientState::ActiveMount& mount);
/// The road under a wagon at (x, y, z), at its node's level as it is now (aoc::world::caravan_road_at); empty when roads are
/// off or did not load. CaravanService asks it through its sink.
std::optional<aoc::world::CaravanRoad> caravan_road_at(double x, double y, double z);
/// `!road`: the road under you or your mount, what decides it, and what the mount holds.
void road_command(ClientState& cs, const ChatCommandInvocation& in);

/// "<road> (<preset>, <node> <level name> <level>): <n> cm from its centre line", for the log.
std::string road_label(const aoc::world::RoadHit& hit);
bool hold_road(ClientState::ActiveMount& mount, std::chrono::steady_clock::time_point now);
void take_road_off(ClientState::ActiveMount& mount, std::chrono::steady_clock::time_point now);
bool road_entry_standing(const ClientState::ActiveMount& mount, std::chrono::steady_clock::time_point now) const;
