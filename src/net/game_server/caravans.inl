// Included inside GameServer (game_server.h), after crate_drop.inl.
//
// The trade wagons (docs/caravans.md, M7.1 "as built"; docs/caravans-actor.md): a GM puts a Basic caravan into the
// world with `!caravan` and every connection that comes near is shown it. What a wagon is, who is shown which and
// what is sent is the component's -- CaravanService (src/features/caravans/net/caravan_service.h), reached through
// CaravanRelay (game_server.h) -- so this file holds only what the server alone can answer, the character a
// connection plays, the crate on its back (M7.3), the combat loop's call, and the command. Every wagon is a row of the character's vehicles
// (M7.4 slices 4 and 5): a GM's `!caravan` wagon is stored when it is made, one that stands from a deployed caravan item's 118 s birth was
// stored by its placement; where it stands is saved at every settled change and it stands again after a restart. The crates in a wagon's
// store are the vehicle's rows too: a crate moves between the back and the rows in one transaction (`caravan_move_crate`), stays across a relog and a
// restart, and is lost only with the wagon, at `!caravan clear` and at a reset.
//
// Runtime access holds client_mu_: the command runs inside the chat dispatch and the tick inside the combat loop.

/// The character the connection plays, as a wagon needs it: its CharacterGuid, for whom the wagon belongs to, its name, for the
/// nameplate, whether it is dead (a teleport that was to put it back on its wagon lets go of a dead player) and whether it is in combat
/// (Caravan_Unstuck is `!IsInCombat(GetInstigator())`, design/ability-definitions.json:5855): the server's own answer to `IsInCombat`,
/// `player_in_combat` (a creature's hate list or a PvP blow within InCombatTimer, read the same way by Rest, Sprint and the consumables).
/// Nothing for a connection that is not in the world, or whose character id is no FGuid (a legacy or test identity: a wagon cannot name an owner
/// it has no guid for).
std::optional<aoc::net::CaravanPlayer> caravan_player(const std::string& client_key);
std::optional<aoc::net::CaravanRider> caravan_rider(const std::string& client_key);
void caravan_driver_defense(const std::string& client_key, bool apply);
std::optional<aoc::net::ICaravanSink::UtilityAbilitySpec> caravan_utility_for_part(uint64_t item_def_id);
void caravan_utility_heal_pulse(const std::string& driver_key, const std::array<double, 3>& wagon_at, double radius_cm);
void caravan_utility_repulsor_blast(const std::string& driver_key, const std::array<double, 3>& wagon_at, double radius_cm);
void caravan_utility_trample_pulse(const std::string& driver_key, const std::array<double, 3>& wagon_at, double yaw_deg,
                                   double half_x_cm, double half_y_cm);
bool handle_caravan_interact(ClientState& cs, const std::string& client_key,
                             const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);
void leave_foot_for_wagon(ClientState& cs, const std::string& client_key);
bool handle_caravan_component_rpc(ClientState& cs, const std::string& client_key, uint32_t channel, const uint8_t* data,
                                  size_t data_len, size_t pos, size_t end);
void handle_deployable_state_change(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos,
                                    uint64_t payload_bits);
bool handle_deployable_placement(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos,
                                 uint64_t payload_bits);
void tick_caravans();
bool wagon_struck(uint64_t actor);
bool wagon_stands(uint64_t actor) const;
aoc::net::world_state::VehicleDeployRadii caravan_deploy_radii();
aoc::net::world_state::VehicleDeployRadii node_table_deploy_radii();
aoc::protocol::emit::FIntrepidNetworkGUID caravan_equipment_container(const std::string& client_key);
std::optional<aoc::items::ItemInstance> caravan_crate_on_back(const std::string& client_key);
aoc::net::CrateMoved caravan_move_crate(ClientState& cs, const std::string& client_key, const std::string& vehicle_guid, aoc::net::CrateWay way, const aoc::net::CrateStore& next,
                                        const aoc::items::ItemInstance& crate);
void caravan_back_changed(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                          const aoc::items::InventorySnapshot& after);
bool caravan_vehicles_known(const std::string& client_key);
bool caravan_owner_vehicles_known(const std::array<uint32_t, 4>& owner);
bool caravan_announce_back_change(ClientState& cs, const std::string& client_key, const aoc::net::CrateBackChange& change, const std::string& instigator);
std::vector<aoc::net::GroundCrate> caravan_collect_ground();
aoc::net::CrateStored caravan_collect_store(const std::string& client_key, const std::string& vehicle_guid, const aoc::net::CrateStore& next, const std::optional<std::string>& ground_row);
bool handle_caravan_collect_request(const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);
aoc::protocol::emit::QuestGuid caravan_event_guid();
aoc::net::ParticipationGroupsReplication* caravan_event_groups(const std::string& client_key);

/// The fields 2 and 4 that ADD a member's HUD row (CaravanEventCodec, "THE HUD ROW"), built against the connection's own keys: array key one on and base the key it holds, for each field, and the ReplicationID the event's
/// instance has in this connection's quest fields (`quest_replication_id`, shared with the commissions'). The one participant is the CharacterGuid of the character the connection plays. Nothing for a connection that
/// plays none. Throws what the codec throws. The keys move on in `caravan_row_sent` once the block went.
struct CaravanRowFields {
    aoc::protocol::emit::BunchWriter cache, variables;
};
std::optional<CaravanRowFields> caravan_row_fields(ClientState& cs, const std::string& client_key, const aoc::net::EventRow& row);
static void caravan_row_sent(ClientState& cs);

std::set<std::string> caravan_offer_restore_pending_;
bool refresh_caravan_event_offer(const std::string& client_key);
bool send_caravan_participation_groups(const std::string& client_key, const aoc::net::ParticipationGroupsReplication::Array& array, const aoc::net::EventRow* row);
bool send_caravan_event_row(const std::string& client_key, const aoc::net::EventRow& row);
bool remove_caravan_event_row(const std::string& client_key, const aoc::protocol::emit::QuestGuid& instance);
void caravan_event_alignment_added(const std::string& client_key, const aoc::protocol::emit::Alignment& alignment);
void caravan_event_alignment_removed(const std::string& client_key, const aoc::protocol::emit::Alignment& alignment);
bool send_caravan_event_toast(const std::string& client_key, const char* key, uint64_t record);
bool handle_caravan_event_join(const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);
bool handle_caravan_event_leave(const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);
void caravan_event_toast(const std::string& client_key, aoc::net::EventToast toast);
void caravan_event_disconnected(const std::string& client_key);
std::vector<aoc::net::TurnInNode> caravan_turn_in_nodes();
aoc::net::ICaravanTurnInSink::TurnedIn caravan_turn_in_vehicle(const std::array<uint32_t, 4>& owner, const std::string& vehicle_guid, uint64_t node);
std::string caravan_turn_in_player(const std::array<uint32_t, 4>& owner);
std::string caravan_turn_in_character(const std::array<uint32_t, 4>& owner);
std::optional<std::vector<aoc::net::StabledVehicle>> caravan_turn_in_reread(const std::array<uint32_t, 4>& owner);
bool caravan_store_vehicle(const std::string& owner_key, const aoc::net::StabledVehicle& vehicle);
aoc::net::CommitOutcome caravan_restable_after_logout(const std::array<uint32_t, 4>& owner,
                                                      const std::string& vehicle_guid, uint64_t home_node);
bool caravan_save_parked(const std::string& vehicle_guid, const aoc::net::ParkedAt& at);
aoc::net::ICaravanSink::RowDeletion caravan_delete_vehicle(const std::string& vehicle_guid);
std::optional<double> caravan_surface_z(double x_cm, double y_cm);
double lift_caravan_footprint_floor(double x_cm, double y_cm, double center_floor_z_cm, double yaw_deg);
aoc::net::CharacterPosition ground_caravan_spot(double x_cm, double y_cm, const aoc::net::CharacterPosition& anchor,
                                                double anchor_feet_z_cm, double yaw_deg);
aoc::net::CharacterPosition caravan_ground_rider_detach(const aoc::net::CharacterPosition& wagon_at,
                                                        const aoc::net::CharacterPosition& detach_at, bool raft);
std::optional<double> caravan_ground_conversion_z(double end_x_cm, double end_y_cm, double dock_z_cm,
                                                  double vehicle_z_cm, double yaw_deg);
std::optional<double> caravan_water_conversion_z(double end_x_cm, double end_y_cm, double dock_z_cm,
                                                 double vehicle_z_cm);
bool caravan_ground_conversion_submerged(double end_x_cm, double end_y_cm, double floor_z_cm);
std::optional<aoc::net::ICaravanSink::RemoteRider> caravan_remote_body(const ClientState& viewer, const std::string& driver_key);
std::optional<uint32_t> caravan_remote_body_channel(const ClientState& viewer, uint64_t body_actor);
void list_caravan_crates(const ChatCommandInvocation& in, const std::string& client_key);
void report_caravan_status(const ChatCommandInvocation& in, const ClientState& cs, const std::string& client_key);
void teleport_caravan(const ChatCommandInvocation& in, ClientState& cs, const std::string& client_key);
void reset_caravan_unstuck(const ChatCommandInvocation& in, const std::string& client_key);
void add_caravan_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key);
