// The lifts (docs/elevators.md "The lifts"): the BP_Dunz_Elevator_Shaft_C
// actors of config/world/elevators.json, which the client draws only once the
// server opens them (bNetLoadOnClient false) and whose platform only the
// server moves. Included inside GameServer (game_server.h), after the other
// world objects; runtime access holds client_mu_.
//
//  * `initialize_elevators`: every shaft minted once and its open built once
//    at start. With the lifts on, a shaft the catalog or the emitter refuses
//    stops the server there, the Embersprings' rule. With them off, it is
//    logged and the server starts with no shaft;
//  * `tick_elevator_views`, from tick_world_objects: opened to a connection
//    within the world objects' radius of its middle, closed beyond it, on the
//    population's channels, while config/elevators.json (or `!elevators`)
//    says so;
//  * `tick_elevators`, from the combat loop at `update_hz`: the clock
//    (world/elevator_catalog.h `elevator_state_at`) against what each
//    connection was last told -- a gate or MoveState that changed goes out
//    reliably with the platform's height, a height alone unreliably;
//  * `ride_elevator`, from the bunch parser: a move naming a platform this
//    server opened as its base put in the world; `take_elevator_rides`, from
//    the receive path: the newest of a packet's rides, only from a packet in
//    order, is where the player is;
//  * `!elevators`.
//
// The attendants' teleport (action_teleports.inl) stays the way up when the
// lifts are off.

struct ElevatorSite {
    aoc::world::ElevatorShaft shaft;
    aoc::net::ElevatorShaftPlacement placement;
    aoc::protocol::emit::FIntrepidNetworkGUID platform;
};
std::vector<ElevatorSite> elevator_sites_;
// The shafts by cell (`tick_elevator_views`), as `quest_object_grid_`.
aoc::util::PointGrid elevator_grid_;
// PlatformBottom's ObjectId -> the shaft: what a rider's moves name.
std::unordered_map<uint64_t, size_t> elevator_by_platform_;
// Every shaft's clock starts with the server, as retail's started at BeginPlay.
std::chrono::steady_clock::time_point elevator_epoch_{};
std::chrono::steady_clock::time_point elevator_next_update_{};
bool elevators_initialized_ = false;
// Why config/world/elevators.json was set aside at start, the lifts being
// off: `!elevators` says it.
std::string elevator_rejection_;
// `!elevators on|off`: over the file until the server stops.
std::optional<bool> elevators_override_;
const aoc::world::ElevatorSettings& elevator_settings();
std::optional<aoc::world::ElevatorSettings> elevator_settings_;
std::optional<std::filesystem::file_time_type> elevator_settings_written_;
std::chrono::steady_clock::time_point elevator_settings_checked_{};
bool elevators_on();
double elevator_seconds(std::chrono::steady_clock::time_point now) const;
aoc::world::ElevatorState elevator_state(size_t index, std::chrono::steady_clock::time_point now) const;
static aoc::net::ElevatorShaftReplicated elevator_told(const ClientState::ElevatorView& view);
static void elevator_tell(ClientState::ElevatorView& view, const aoc::net::ElevatorShaftReplicated& state);
static std::string elevator_said(const aoc::world::ElevatorState& state);
bool initialize_elevators();
std::optional<double> distance_to_elevator(const ClientState& cs, size_t index) const;
bool let_go_of_elevator(ClientState& cs, const std::string& client_key, size_t index, const char* why);
void tick_elevator_views(ClientState& cs, const std::string& client_key);
void tick_elevators();
bool ride_elevator(ClientState& cs, const std::string& client_key, const aoc::wire::PackedCharacterMove& based,
                   std::vector<aoc::wire::PackedCharacterMove>* teleport_moves,
                   std::vector<aoc::wire::PackedCharacterMove>* rides, bool accept_movement);
void take_elevator_rides(ClientState& cs, const std::vector<aoc::wire::PackedCharacterMove>& rides, bool in_order);
void add_elevator_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key);
