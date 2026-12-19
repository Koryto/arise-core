// Boats (docs/boats.md): the Harbor Master's window past its opening, a
// ship's purchase, launch, deed, deploy and rise, its fish tanks and radar,
// sailing, the anchor and the dock -- and the Rowboat, an item that deploys a
// boat of its own. Included inside GameServer (game_server.h); everything it
// uses is net/boats/boats.h's, included there.
//
// Who does what:
//  * the Harbor Master NPC, its dialogue and 283 ClientShowStabledVehicleWindow
//    are the harbours lane's (net/game_server/harbours.inl,
//    config/harbours.json); its "destroy my ships" choice calls
//    `boats_reset_ships` here. `boats_action_response` answers both action
//    responses as well, for a dialogue path that hands them here instead;
//  * 510 (the list, 235), 752 (purchase, INFERRED), 700 (launch), 695
//    (install, INFERRED), 735 (placement), 991 (recovery, INFERRED), 438 and
//    pawn 157 are answered here (`handle_boat_controller_rpc`);
//  * a deed's or the Rowboat's use (`boat_item_used`, from handle_item_used),
//    the Deploy_Vehicle and Desummon_Vehicle casts (`boat_cast_from_trigger`,
//    from handle_ability_trigger), a 78 on a boat or a fish tank
//    (`handle_boat_interact`, from handle_interact), the boat's own ability
//    component (`handle_boat_component_rpc`, from dispatch_client_rpcs), a
//    crate moved into or out of a tank (`boat_storage_event`, from
//    handle_storage_event), getting off (`boat_dismount`) and the heartbeat
//    (`settle_boats`).
//
// Every request logs one line: [Harbour] for the window, purchase and launch,
// [Boat] for the ship and the Rowboat; every refusal says why.

// ── the design data and the switches ────────────────────────────────────────

/// design/boats.json (world/boats/boat_catalog.h), read once.
const aoc::world::boats::BoatCatalog& boat_catalog();
std::optional<aoc::world::boats::BoatCatalog> boat_catalog_;

/// config/boats.json (world/boats/boat_settings.h), read again whenever the
/// file changes, as `trade_settings()` is. A missing file is the defaults; a
/// broken one says so and keeps what was read before.
const aoc::world::boats::BoatSettings& boat_settings();
std::optional<aoc::world::boats::BoatSettings> boat_settings_;
std::optional<std::filesystem::file_time_type> boat_settings_written_;
std::chrono::steady_clock::time_point boat_settings_checked_{};

/// The boats' share of the node table's VehicleDeployRadius (docs/boats.md
/// 4.2): its `nodes`, each harbour's own radius, are what the node levels'
/// sink (game_server.h's NodeLevelRelay, through caravans.inl's
/// node_table_deploy_radii) adds to the caravans' rule for the settlements.
/// Without a radius the client refuses every placement ("Too far from deploy
/// radius!", radius 0).
aoc::net::world_state::VehicleDeployRadii boat_node_deploy_radii();

// The ids the receive chain names (docs/boats.md 5.1; NetFunctionTable's,
// held against it in test_boat_codecs).
static constexpr uint32_t kServerFetchStabledVehiclesAtNode =
    aoc::protocol::emit::StabledVehicleWindowCodec::kServerFetchStabledVehiclesAtNode;      // 510
static constexpr uint32_t kServerCloseCaravansary = aoc::protocol::emit::StabledVehicleWindowCodec::kServerCloseCaravansary;   // 438
static constexpr uint32_t kServerFetchStabledVehicleInventoriesAtNode =
    aoc::protocol::emit::StabledVehicleCodec::kServerFetchStabledVehicleInventoriesAtNode;  // pawn 157

/// The controller RPCs boats.inl answers: 510, 752, 700, 695, 735, 991, 438.
static bool handles_boat_controller_rpc(uint32_t field);

// Deploy_Vehicle and Desummon_Vehicle: the Rowboat's two casts. Retail loads
// them for every player (the rider's pawn AbilityComponent at boarding,
// row_ride pkt181) and the client triggers neither until they are in
// RecordsToLoad (`with_boat_records`).
static constexpr uint64_t kDeployVehicleAbility = 0x5429e842e74d0000ULL;
static constexpr uint64_t kDesummonVehicleAbility = 0x5429e91e09fa0000ULL;
static bool is_boat_cast(uint64_t ability);
static std::vector<uint64_t> with_boat_records(std::vector<uint64_t> abilities);

// ── the ships' rows (migration 57) ──────────────────────────────────────────

/// Ships whose owner left the world while they were out (net/boats/parked_ships.h, #1247). Under client_mu_.
aoc::net::ParkedShips parked_ships_;
/// Owner alignment & PvP snapshot for each parked ship (keyed by owner character id), so a ship left at sea
/// remains targetable, damageable, and sinkable in PvP after its owner dies or logs out (#1939).
struct ParkedShipOwner {
    std::string character_id;
    std::string name;
    uint32_t level = 1;
    aoc::world::RelationshipSide side;
    aoc::pvp::PvpTier pvp_tier = aoc::pvp::PvpTier::NonCombatant;
};
std::unordered_map<std::string, ParkedShipOwner> parked_ship_owners_;

/// Where on a ship's deck each character that left the world on one stood, by character id (net/boats/parked_ships.h
/// DeckSpot, docs/boats.md 4.13 "Relog at sea"). Under client_mu_.
std::map<std::string, aoc::net::DeckSpot> deck_logouts_;

/// A departing character's deck spot: kept when it stands on a ship that is out (or sits at its helm), alive, for as
/// long as a parked ship stays (`logout_despawn_ms`); dropped otherwise. Switch: AOC_SHIP_DECK_RELOG_OFF.
void note_departing_deck(const ClientState& cs);

/// The login place on the deck the character left from, while that ship is still out; nothing otherwise, and the
/// stored checkpoint stands.
std::optional<aoc::net::CharacterPosition> deck_login_position(const std::string& character_id);

std::optional<aoc::storage::pg::StabledShipStore> stabled_ship_store_;
aoc::storage::pg::StabledShipStore& stabled_ship_store();

/// This character's ships, read the first time this session needs them.
/// What a session that ended left behind is settled as it is read: a ship at
/// sea goes back to its harbour (`reset_on_disconnect`), and one waiting to
/// be deployed whose deed is gone goes back too. Null when there is no
/// character, and when the ships cannot be read: a list that was not read is
/// never a writable empty one, so nothing is bought or saved over the ships
/// the database holds, and the next call reads again.
std::vector<aoc::world::boats::StabledVehicle>* stabled_ships(ClientState& cs,
                                                                const aoc::world::CharacterSnapshot& state);

/// The row as it is now, for a change with no inventory side (put on the water, docked, reset). A write that fails is
/// logged: the session keeps the ship either way.
void save_ship(const aoc::world::CharacterSnapshot& state, const aoc::world::boats::StabledVehicle& ship);

/// After a ship transaction (a purchase, a launch, a part installed, a crate into or out of a tank) ended with an
/// exception: memory follows the database again, whichever way the COMMIT went. A verdict of the server stored
/// nothing; a connection that died around the COMMIT may have stored everything and the exception cannot say which,
/// so memory is never left on a guess. The inventory's cache is read again, the ships are marked NOT read (the next
/// `stabled_ships` reads and settles the whole list, and a list the database cannot give is refused, not guessed),
/// and the client's containers go out again on the next heartbeat. The caller refuses next, and uses no pointer into
/// the list after this call.
void boat_reread(ClientState& cs, const aoc::world::CharacterSnapshot& state);

/// A ship action of a character whose ships cannot be read (`stabled_ships` gave no list): said to the player and in
/// the log with the real cause, not as a harbour window that is not open.
void boat_ships_unread(ClientState& cs, const std::string& client_key, const std::string& who, const std::string& what);

// ── small helpers ───────────────────────────────────────────────────────────

std::string boat_harbour_words(uint64_t node);
std::string boat_vessel_words(uint64_t template_id);
std::optional<aoc::net::CharacterPosition> boat_player_position(const ClientState& cs) const;
static double boat_ground_distance(const std::array<double, 3>& a, const std::array<double, 3>& b);
/// Whether the player stands within `harbor`'s radius (its turn-in radius,
/// design/boats.json): what the window, a purchase and a launch ask.
bool boat_within_harbour(const ClientState& cs, const aoc::world::boats::Harbor& harbor) const;
/// A refusal: the callout, and one log line with the error retail's enum names.
void boat_refuse(ClientState& cs, const std::string& client_key, const std::string& who, const char* tag,
                 const std::string& what, const aoc::world::boats::Refusal& refusal);
/// Evaluates whether `cs` may dock, turn in, recover, reset, or desummon their boat (world/boats/ship_combat_policy.h).
aoc::world::boats::ShipActionDecision boat_action_decision(
    const ClientState& cs, const std::string& client_key, aoc::world::boats::ShipAction action,
    std::optional<double> recovery_distance_cm = std::nullopt);
uint64_t boat_copper_held(const aoc::world::CharacterSnapshot& state);
static aoc::protocol::emit::FIntrepidNetworkGUID boat_actor_at(uint64_t base, uint64_t offset);
/// The next channel of the boat ring (net/npc/mount_channels.h): a channel
/// comes round again only three launches later, past what the client drops
/// as a reopen of one it has just closed.
uint32_t next_boat_channel(ClientState& cs);
/// A ship's FGuid as the wire's four words.
static std::array<uint32_t, 4> boat_guid_words(const std::string& hex);
/// What the vessel's wire data is: its own, or the Corsair's for a vessel
/// never captured (the Caravel) -- the same Naval base class.
const aoc::world::boats::Vessel& boat_wire_vessel(const aoc::world::boats::Vessel& vessel);
/// A ship part's stat at its quality: the minimum of its rarity's range in
/// design/item-definitions.json (docs/boats.md 3).
std::optional<double> boat_part_stat(uint64_t item_id, uint32_t quality, const std::string& stat);
std::string boat_item_record_name(uint64_t item_id);
/// The backpack's storage component, as 302 names it.
aoc::protocol::emit::ObjectReference boat_backpack_container(const std::string& client_key);

// ── the Harbor Master's window (docs/boats.md 5.1, 6.1-6.3, 6.9, 6.10) ───────

/// The harbour the window is for: the one whose Harbor Master stands where
/// the dialogue's NPC does, else the boat harbour the player stands in.
const aoc::world::boats::Harbor* boat_window_harbour(const ClientState& cs, uint64_t npc);

/// 283 ClientShowStabledVehicleWindow(node, Boat): the window opens and asks
/// 510 for what is stabled there. The harbours lane sends this from the
/// Harbor Master's dialogue; `!harbor` and `boats_action_response` send it
/// here.
bool boats_open_harbour_window(ClientState& cs, const std::string& client_key, const aoc::world::boats::Harbor& harbor,
                               const std::string& why);

/// A Harbor Master dialogue's action responses (design/boats.json
/// action_responses): AR_HarborMaster_Window opens the window,
/// AR_ResetShips puts the player's ships back. True when it was one of them;
/// the caller then closes the dialogue.
bool boats_action_response(ClientState& cs, const std::string& client_key, uint64_t response, uint64_t npc);

/// One ship as 235 lists it.
aoc::protocol::emit::StabledVehicleCodec::Vehicle boat_vehicle_wire(const aoc::world::boats::StabledVehicle& ship);

/// 235: the ships stabled at `node`, and whether any ship is out.
bool send_stabled_list(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                       uint64_t node, const char* why);

/// The controller RPCs of the window and the deploy.
void handle_boat_controller_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, uint32_t field,
                                const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

/// 510 ServerFetchStabledVehiclesAtNode(node, Boat): the list.
void boat_fetch(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

/// 752 ServerPurchaseStabledVehicle(template, Boat) -- INFERRED (never
/// captured; docs/boats.md 6.2): one Medium-sized Ship Hull and the vessel's
/// copper for a new ship stabled here, its base parts made new.
void boat_purchase(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                   const uint8_t* data, size_t end, size_t pos);

/// 700 ServerLaunchStabledVehicle(ship, Boat), ridden with 438 (docs/boats.md
/// 6.3): the fee, the deed in the backpack ("Acquired [Corsair]"), the
/// controller's CaravanLaunchNode, the deploy radius ring (287); the ship
/// WaitingDeploy until the deed is used.
void boat_launch(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                 const uint8_t* data, size_t end, size_t pos);

/// 217 ClientReceiveCaravanComponentInstallationResponse: the answer to a ship's 695. The vehicle menu raises its BusyOverlay
/// before it sends the 695 and only a 217 takes it down (docs/caravans-master.md A.9), so an install left unanswered spins
/// until the window is closed (#1045). Sent after the 235 of a successful install, so the list is new when the overlay goes.
void boat_install_answer(ClientState& cs, const std::string& client_key, const std::array<uint32_t, 4>& vehicle, bool installed);

/// 695 ServerInstallStabledVehicleComponent(ship, item, slot) -- INFERRED
/// (docs/boats.md 6.9): a part from the backpack onto a ship stabled here.
void boat_install(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                  const uint8_t* data, size_t end, size_t pos);

/// pawn 157 ServerFetchStabledVehicleInventoriesAtNode(node): what retail
/// answers with a storage sub-object (docs/boats.md 5.1 #6) is left out --
/// the Corsair carries no cargo -- unless `stabled_inventory_reply`.
void handle_stabled_inventories_fetch(ClientState& cs, const std::string& client_key, const uint8_t* data,
                                      size_t data_len, size_t pos, uint64_t payload_bits);

/// AR_ResetShips, "Yes, please destroy my active or deploying ships."
/// (docs/boats.md 6.10, INFERRED effect): the boat out is taken down, a deed
/// still held taken back, and every ship that was out stabled at its
/// harbour again. Returns how many ships came back.
size_t boats_reset_ships(ClientState& cs, const std::string& client_key, const std::string& why);

/// An owned item taken out of the backpack (a deed): the Remove sent, no toast.
bool boat_take_item(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                    const std::string& instance, const char* what);

// ── a deed's and the Rowboat's use (docs/boats.md 5.2, 5.10, 6.4, 6.11) ─────

/// ServerItemUsed (pawn 167, from handle_item_used) on a vessel's deed or the
/// Rowboat: its own flow, not a mount's or a consumable's. True when the item
/// was one of them, whatever came of it.
bool boat_item_used(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                    const aoc::items::ItemInstance& used, uint8_t storage, uint32_t slot);

/// The preview taken down (docs/boats.md 4.2): 136
/// ClientCleanUpClientDeployPreview with `cancel_preview_status` and the
/// preview forgotten, with a Rowboat's Deploy_Vehicle cast that would place
/// it. With none offered the 136 still goes when `always` is set -- the
/// client asked, and may hold one this server no longer knows of. False when
/// there was none.
bool cancel_deploy_preview(ClientState& cs, const std::string& client_key, const std::string& who,
                           const std::string& why, bool always = false);

/// Pawn 151 ServerCancelDeployFromItem(EItemActivationAction), the client's
/// own cancel of the preview it holds (docs/boats.md 4.2, INFERRED: never
/// captured; `preview_cancel`).
void handle_cancel_deploy(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t end,
                          size_t pos);

/// 467 ServerDesummonMount: a preview up goes with it
/// (`cancel_preview_on_desummon_mount`, INFERRED).
void boat_preview_desummon(ClientState& cs, const std::string& client_key);

/// 286 ClientSpawnDeployableActor: the preview, offered where the player
/// stands at their yaw, as retail's both captured 286s
/// (`deploy_preview_distance_cm` ahead, 0 by default) -- the client moves it
/// with the mouse.
bool send_deploy_preview(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                         uint64_t deployable, const aoc::items::ItemInstance& item, bool rowboat, const std::string& ship);

/// A ship's deed used: its ship WaitingDeploy, the player within the
/// deployable's radius of the harbour it was launched from, and nothing else
/// out (stabled_vehicles.h `deed_use`) -- the ship's CaravanLaunchNode, then
/// the preview (286); its 735 places it (`boat_place`).
bool deed_used(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
               const aoc::world::boats::Vessel& vessel, const aoc::items::ItemInstance& deed);

/// The Rowboat used: with none out, the preview (286) its Deploy_Vehicle cast
/// places; with one out, 146 ClientDesummonVehicle, and the client casts
/// Desummon_Vehicle (row despawn pkt62).
bool rowboat_used(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                  const aoc::items::ItemInstance& item, uint32_t slot);

/// 735 ServerPlaceDeployable (docs/boats.md 5.2 #3): the marker put down. A
/// ship's: 136 Success, the deed taken (236), the deployable opened, and the
/// ship rises at the DeployedTransform `spawn_delay_ms` later. A Rowboat's
/// placement is its Deploy_Vehicle cast instead; its 735 is only logged.
void boat_place(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                const uint8_t* data, size_t end, size_t pos);

/// A new boat out: its NetGUID block taken and remembered, before anything
/// is opened. False when there is no block.
bool start_boat_launch(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                       aoc::net::ActiveBoat boat);

/// An actor open on the next boat channel: the payload cut into the pieces
/// its exports and content need (NpcEmitter::open_pieces), each on the
/// channel's own count. Not kept for resending: its channel comes round
/// again, and the boat ring does not yet step over a channel the client has
/// not settled, as the mounts' does since 2026-10-11 (docs/mounts.md,
/// "Resent").
std::optional<aoc::net::BoatActor> send_boat_open(ClientState& cs, const std::string& client_key,
                                                  const aoc::protocol::emit::FIntrepidNetworkGUID& actor,
                                                  const std::string& class_path, const aoc::protocol::emit::BunchWriter& payload,
                                                  size_t split, const std::string& what);

/// The deployable: BP_Deployable_Caravel at the marker, or the Rowboat's at
/// its cast's transform, with its owner and its activation time.
bool open_boat_deployable(ClientState& cs, const std::string& client_key, aoc::net::ActiveBoat& boat,
                          const std::string& class_path, const std::array<double, 3>& where, double yaw,
                          const aoc::protocol::emit::DeployableCodec::ActorState& actor_state);

// ── the Rowboat's casts (docs/boats.md 5.10, 6.11) ──────────────────────────

/// Deploy_Vehicle or Desummon_Vehicle, from handle_ability_trigger before the
/// use's own gates (use_ability confirms the cast as for any ability): what
/// the cast does happens when it ends, `cast_seconds` later (design/boats.json,
/// design/ability-timing.json's cast_end; retail's deploy ran 3.24 s).
void boat_cast_from_trigger(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                            const aoc::protocol::emit::AbilityTrigger& trigger, const uint8_t* data, size_t data_len,
                            size_t payload_start, uint64_t payload_bits);

/// The Deploy_Vehicle cast ended: the Rowboat worn by one (302), 136
/// Success, the controller's CaravanLaunchNode 0, the deployable at the
/// cast's transform -- and the boat itself `spawn_delay_ms` later (row spawn
/// pkts 515-555).
void rowboat_deploy(ClientState& cs, const std::string& client_key, const aoc::net::BoatSession::PendingCast& cast);

// ── the boat rises (docs/boats.md 5.3, 5.4, 5.2 #7-9) ────────────────────────

/// The heartbeat's part: a boat rising, its input maps, its cooldowns
/// ending, a cast ending, and a boat docked or put away going.
void settle_boats(ClientState& cs, const std::string& client_key);

/// A Rowboat out goes when its item leaves the owner (traded, destroyed, dropped; boats.cpp).
void rowboat_check_item(ClientState& cs, const std::string& client_key, std::chrono::steady_clock::time_point now);

/// A teleport or zone change that puts the owner past the left-behind distance puts the Rowboat away (boats.cpp).
void boats_teleported(const std::string& client_key);

/// The owner leaves the world with a ship out: the ship stays where it lies, shown to the players around it, for
/// `logout_despawn_ms` (retail's ABaseVehicle LogoutDespawnTime, net/boats/parked_ships.h; docs/boats.md 4.13). The
/// Rowboat, a ship still on its deployable and one already leaving go with the connection, as before.
void park_departing_ship(ClientState& cs, const std::string& client_key);

/// The parked ships, on every connection's heartbeat: one whose time came goes from every view (the owner's next read
/// of their ships puts it back in its harbour, `reset_on_disconnect`), and an owner who is back gets theirs again, a
/// new actor risen where it lay, as a recovered ship rises (`boat_recover_placed`).
void settle_parked_ships(ClientState& cs, const std::string& client_key);

/// The harbours lane's AR_ResetShips ("Yes, please destroy my active or
/// deploying ships.", harbours.inl's `harbour_reset_ships_hook_`) is this
/// lane's `boats_reset_ships` (config/boats.json reset_ships_dialogue):
/// attached at the first heartbeat, before any dialogue can be answered --
/// both run under client_mu_ (connection_upkeep_locked, dispatch_client_rpcs).
void boats_attach_harbour_hooks();

/// The boat's own open, its parts and, for the Corsair, its tanks and radar.
void raise_boat(ClientState& cs, const std::string& client_key);

/// Whether a boat at `where` stands in a lawless zone that assigns Combatant: the ZOI the voxel map paints at its own place
/// (LawlessZones::holds, what lawless_at asks of a character's). False without the zones or the maps.
bool boat_in_lawless_zone(const aoc::net::CharacterPosition& where);
/// A lawless zone holds the boat (`held`) or lets it go: the ship and each of its parts get a fresh Combatant guid of their own,
/// or none (docs/boats.md 4.3 "Alignments").
void hold_boat_in_zone(aoc::net::ActiveBoat& boat, bool held);
/// After every lawless pass: each afloat ship whose own place went into or out of a Combatant zone is held or let go, and its
/// containers and its parts' go again (`refresh_ship_alignment`). #1784.
void settle_ship_zones();

/// The Corsair's fish tanks and radar: an actor each, for a part in its slot
/// (a fish tank in Auxiliary_1/2, a radar in Radar), then the ship's ports
/// pointed at them (h18). Each one that opened is kept in `observer` too, for
/// the other players who are shown the ship (ShipView, ship_views.inl).
void open_boat_attachments(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                           aoc::net::ActiveBoat& boat, const aoc::world::boats::StabledVehicle& row,
                           const std::vector<aoc::world::boats::BoatAttachment>& attachments,
                           const aoc::net::boats::ShipOpen& ship, aoc::net::ShipObserverOpen* observer);

/// The input state maps of every interactable the boat put up: the helm's
/// ride input seen as not for this player (retail's false) and usable, the
/// ramps', the ladder's, the tanks' and the radar's visible and usable
/// (deploy_ship_ic_maps_pkt2841, deploy_ramp_maps_pkt2837,
/// deploy_tank_ic_maps_pkt2845, deploy_radar_ic_maps_pkt2943).
void send_boat_maps(ClientState& cs, const std::string& client_key, aoc::net::ActiveBoat& boat);

/// Every actor of the boat closed (reason Destroyed), the rider put down
/// first; the player has no boat out any more.
void close_boat_actors(ClientState& cs, const std::string& client_key, const std::string& why);

/// The boat taken down whatever it was doing: a ship goes back to its
/// harbour (AR_ResetShips, its channel failing), the Rowboat is put away.
void finish_boat(ClientState& cs, const std::string& client_key, const std::string& why);

/// The Rowboat put away (Desummon_Vehicle's end, row despawn pkt323): off it
/// first, the summon cooldown on the controller (h52), and its channel
/// closed. The item stays in the backpack.
void rowboat_put_away(ClientState& cs, const std::string& client_key, const std::string& why,
                      const aoc::net::CharacterPosition* rider_place = nullptr);

/// A boat channel the client could not open (ActorChannelFailure): the boat
/// is taken down, the player put back in control.
void boat_channel_failed(ClientState& cs, const std::string& client_key, uint32_t channel);

// ── recovery (991, INFERRED, docs/boats.md 6.10) ─────────────────────────────

/// 991 ServerTryRecoverVehicle: the ship out may be put somewhere else -- the
/// recovery deployable's preview (286), placed by its 735.
void boat_try_recover(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state);

/// The recovery marker placed: the ship's actors closed and opened again
/// there.
void boat_recover_placed(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                         const aoc::protocol::emit::DeployableCodec::Placement& placement);

// ── on board and off (docs/boats.md 5.5, 5.8 #2, 6.5) ───────────────────────

/// The vessel record in design/boats.json for an active ship (by template id, falling back to class path when a
/// fixture leaves `record` unset). Nothing for a Rowboat or an unknown ship.
const aoc::world::boats::Vessel* active_boat_vessel(const aoc::net::ActiveBoat& boat);

/// Pawn 78 starts a ship climb; native protocol-ref sends it, and protocol-ref starts the client through pawn 115.
bool handle_ship_climb_interact(ClientState& cs, const std::string& client_key,
                                const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);

/// A 78 (from handle_interact) on a boat: climb ladders/ramps and fish tanks
/// work for the owner and any permitted passenger; the helm and radar are the
/// owner's. True when it named one of the boat's interactables.
bool handle_boat_interact(ClientState& cs, const std::string& client_key,
                          const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);

/// On the helm (retail's order, Summoning pkts 2999-3004 and row ride pkts
/// 168-181, which is ride_mount's): control of the boat, the camera, the
/// boat's bar, the climb animation, the boat driven by this connection, its
/// rider, its abilities known, its owner sheet, its ride input taken, the
/// controller on its water shape, the rider seated, MountPtr.
void board_boat(ClientState& rider_cs, const std::string& rider_key, uint16_t zone, ClientState& owner_cs,
                const std::string& owner_key);

/// Off the helm (dismount_mount's steps): control back to the character,
/// the controller on its own pawn, the seat undone at the boat's place,
/// MountPtr and RiderPtr cleared, the boat nobody's to drive, its ride
/// input opened again -- and the boat standing where it was left, or
/// docked (bDocked, dock_ship_docked_pkt364). `owner_key` is taken BY VALUE:
/// the callers pass the guest's `riding_boat->owner_key` (guest_leaves_helm),
/// and this function resets that very `riding_boat` before it is done with
/// the key (docs/boats.md 4.14).
void unboard_boat(ClientState& owner_cs, std::string owner_key, const std::string& why, bool docked,
                  const aoc::net::CharacterPosition* place = nullptr);

/// A guest at another player's helm (`guest.riding_boat` is set) gets off: the boat's owner's connection takes them off
/// (`unboard_boat`, `place` where they are put down), or, when that connection is gone, the guest's own record of the
/// seat is dropped. `boat_dismount` (the button, death, logoff) and `boats_teleported` (a move away) both end here.
void guest_leaves_helm(ClientState& guest, const std::string& why, const aoc::net::CharacterPosition* place = nullptr);

/// Getting off without docking (ServerDismountInteraction, the dismount
/// abilities, death): INFERRED -- leaving the helm is not captured. False
/// when this player sat at no boat's helm, which leaves it to the mount: the
/// owner of a boat a guest sails sits at none, and the guest is not theirs to
/// get off.
bool boat_dismount(ClientState& cs, const std::string& client_key, const std::string& why);

// ── the boat's own ability component (docs/boats.md 5.7, 5.8, 6.6-6.8) ──────

/// ServerTriggerAbility on a boat's AbilityComponent (from dispatch_client_rpcs):
/// Drop Anchor, Raise Anchor, Dock, Turn In. Field 22, the hit verification
/// that rides with each, is answered by nothing. True when the block was the
/// boat's.
bool handle_boat_component_rpc(ClientState& cs, const std::string& client_key, uint32_t channel, const uint8_t* data,
                               size_t data_len, size_t pos, size_t end);

/// Drop or Raise Anchor (anchor_* and raise_* fixtures): the 1 s cooldown on
/// the boat's AbilityComponent, MoveSpeedMult 0 or 1 on its sheet with the
/// Anchored effect put on or taken off -- the client stops the boat itself
/// once MoveSpeedMult is 0.
void boat_anchor(ClientState& cs, const std::string& client_key, bool drop);

/// VehicleMayDock (protocol-ref, docs/boats.md 4.8): water beneath the vessel's
/// WaterShape, with a blocking floor within MaxDockingDepth below its surface.
bool boat_in_shallow_water(const aoc::net::ActiveBoat& boat);

/// Dock, or Turn In (INFERRED, `turn_in`): at a harbour or shallow water, the rider off
/// the helm and the ship marked docked; it goes `dock_close_ms` later and is
/// stabled at the harbour it docked at, its tanks' crates kept.
void boat_dock(ClientState& cs, const std::string& client_key, bool turn_in);

// ── the fish tanks (docs/boats.md 5.9) ───────────────────────────────────────

/// An afloat or parked ship's fish tank and who owns the ship.
struct BoatTankTarget {
    const aoc::net::ActiveBoat* boat = nullptr;
    ClientState* owner_cs = nullptr;
    std::string owner_key;
    std::string owner_char_id;
    size_t tank_index = 0;
};

/// Finds an afloat (or parked) ship's tank by its InteractableComponent GUID. Under client_mu_.
std::optional<BoatTankTarget> find_tank_by_interactable(const aoc::protocol::emit::FIntrepidNetworkGUID& ic);

/// Finds an afloat (or parked) ship's tank by its StorageComponent ObjectId (from 808). Under client_mu_.
std::optional<BoatTankTarget> find_tank_by_storage(uint64_t storage_object_id);

/// Retail fish tank permission check (CacheDB.dbc t223 0x5429e8da5a190001
/// PID_FishHoldingTank_OpenInventory_Interaction ActivePredicate): allowed in a
/// lawless zone (LawlessZones::lawless_at: a zone that assigns Combatant, not a
/// JUN harbour), or for the vehicle owner, party members, or raid members.
bool can_access_fish_tank(const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                          const aoc::net::ActiveBoat& boat, const std::string& owner_char_id) const;

/// Resolves the ship's persisted row: from the online owner's cached list, or from Postgres for a parked ship.
aoc::world::boats::StabledVehicle* boat_tank_ship_row(const BoatTankTarget& target,
                                                      std::optional<aoc::world::boats::StabledVehicle>& parked_row);

/// One tank's storage as 203 and the multicast carry it.
aoc::protocol::emit::FishTankCodec::Storage boat_tank_storage(const aoc::world::boats::StabledVehicle* ship,
                                                              const aoc::net::BoatTank& tank);

/// Sends MulticastUpdateFishStorage for `target`'s tank to one connection on its own channel for that tank.
void send_fish_tank_storage_to(ClientState& cs, const std::string& client_key, const BoatTankTarget& target,
                               const aoc::world::boats::StabledVehicle* ship);

/// Broadcasts MulticastUpdateFishStorage to the ship's owner and every viewer that holds this tank open.
void broadcast_fish_tank_storage(const BoatTankTarget& target, const aoc::world::boats::StabledVehicle* ship);

/// F on a tank: 203 ClientOpenSportFishingStorageMenu with what it holds.
void open_fish_tank(ClientState& cs, const std::string& client_key, const BoatTankTarget& target);

/// A 808 that moves a crate between the back (CargoHold 53) and one of the
/// boat's tanks (from handle_storage_event; tank_808_store_pkt258): the
/// crate stored in the ship's row, the back freed (236 Remove) and the tank
/// told (MulticastUpdateFishStorage) -- or the reverse. True when the event
/// named a tank.
bool boat_storage_event(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                        const aoc::world::CharacterSnapshot& state,
                        const aoc::protocol::emit::ItemStorageEventWire& event);

// ── ship damage (docs/boats.md 4.15; ship_damage.cpp) ───────────────────────

/// The hulls standing in the combat world: the ship actor's ObjectId -> its owner's connection. Kept by `stand_ship_hull` and
/// `forget_ship_hull`; an entry whose connection no longer has that ship out is stale, answers nothing (`ship_hull_owner`) and is
/// swept by `sweep_ship_hulls`.
std::unordered_map<uint64_t, std::string> ship_hulls_;

/// A ship that rose stands in the combat world as a training-dummy body of its own (as a wagon does, CaravanDamage::body): no AI, no
/// grudge, no regeneration, its stats and combat guids zero so no creature bar or death is ever sent for it, the ship actor itself
/// what a hit confirmation names. At the hull's Health (full at its first rise). The Corsair and the Caravel; not the Rowboat.
void stand_ship_hull(aoc::net::ActiveBoat& boat, const std::string& owner_key);
/// The ship's body leaves the combat world (it closes, parks or sinks).
void forget_ship_hull(aoc::net::ActiveBoat& boat);
/// The connection whose afloat ship's hull is `actor`; nothing for any other actor and for a stale entry.
std::optional<std::string> ship_hull_owner(uint64_t actor) const;
/// The departed owner's character id whose parked ship's hull is `actor`, if any (#1939).
std::optional<std::string> parked_ship_hull_owner(uint64_t actor) const;
/// Whether `actor` is a ship's hull body, stale or not: what the creature roads skip (no creature death, kill credit or class).
bool is_ship_hull(uint64_t actor) const { return ship_hulls_.count(actor) != 0; }
/// The hull body of a ship a player targets by any of its parts (the actor, its mesh, its water shape, a ramp: ShipLayout), as the
/// connection holds the ship; nothing for anything else. What a target or a trigger's target names is turned into the hull.
std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> ship_hull_for_target(const ClientState& cs,
                                                                              const aoc::protocol::emit::FIntrepidNetworkGUID& target) const;
/// Who dealt a blow to a hull (`blame`, before the Health is published): the striker is remembered for the sinking and, as a blow on
/// a mount, turns Combatant as for a blow on the owner (`note_player_harm`).
void note_ship_blow(uint64_t actor, const std::string& striker_key, int32_t damage);
/// The heartbeat's part for this connection's ship: the body follows the ship, the body's Health becomes the hull's (whatever road
/// struck it: the heartbeat reads it, no strike road is asked), the owner is told it on the ship's StatRepInt32EveryoneProxy chain,
/// and a hull at 0 sinks -- here, never inside the strike that killed it, whose caller still holds the body.
void settle_ship_hull(ClientState& cs, const std::string& client_key);
/// The hull's Health to one viewer of the ship, on the view's own chain, when it differs from what the view was told.
bool send_ship_health_to_view(ClientState& viewer, const std::string& viewer_key, aoc::net::ShipView& view,
                              const aoc::net::ActiveBoat& boat, uint32_t channel);
/// The ship sinks: the striker of the last blow is charged as for a player's kill, its fish tanks' crates lie on the water where it
/// went down as loot and its row goes back to its harbour Stabled and sunk (`drop_ship_cargo`, crate_drop.cpp: one transaction with
/// the crates' ground rows), and its actors close as a dock's do (INFERRED).
void sink_ship(ClientState& cs, const std::string& client_key);
/// Hull entries whose ship is gone without `forget_ship_hull` (a connection that restarted or went) leave the combat world.
void sweep_ship_hulls();
/// World-tick pass for parked ships: pauses logout timers in combat, syncs hull HP from combat world, and sinks at 0 (#1939).
void settle_parked_ship_hulls();
/// Sinks a parked ship whose owner is offline: charges striker, drops cargo crates onto the water, stables sunk row, closes views (#1939).
void sink_parked_ship(const std::string& owner_char_id);

// ── the weapon seat (docs/boats.md 4.16; ship_weapons.cpp) ─────────────────

/// Where a ship weapon station (Corsair radar station or Caravel potion launcher) stands in the world, turned by
/// the ship's yaw. Uses the Caravel mesh origin when `boat` is a Caravel. Nothing without a matching attachment.
std::optional<std::array<double, 3>> ship_weapon_at(const aoc::net::ActiveBoat& boat, const aoc::net::BoatWeapon& weapon);
/// A 78 that names a ship's weapon station (radar or potion launcher), its own or one this connection holds in a ship view:
/// the seat taken for its owner or a member of the owner's party (`may_man`), afloat, free, near, and with `ship_weapons`
/// on. True when it named a weapon station.
bool handle_radar_interact(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& target,
                           uint16_t zone);
/// The seat taken (INFERRED, the helm's steps on the station): control of `weapon_actor`, the camera, the launcher on the
/// vehicle bar, the climb animation, the station driven, its rider, its abilities known, its input taken, the controller on
/// it, the seat at AttachSocket, MountPtr. `channel`: the station's on the gunner's connection.
void man_ship_weapon(ClientState& cs, const std::string& client_key, ClientState& owner_cs, const std::string& owner_key,
                     uint64_t weapon_actor, uint32_t channel, uint16_t zone);
/// Off the seat (unboard_boat's steps): control and the seat back, the bar cleared, the station nobody's and Public again. The
/// gunner is put down beside the station, or at `place` (a teleport's destination).
void leave_ship_weapon(ClientState& cs, const std::string& client_key, const std::string& why,
                       const aoc::net::CharacterPosition* place = nullptr);
/// The ship's weapon stations go (its actors close): everyone manning a station on `boat` is taken off first.
void release_ship_gunner(aoc::net::ActiveBoat& boat, const std::string& why);
/// ServerTriggerAbility on the manned station's AbilityComponent (from handle_boat_component_rpc): PotionLauncher_Explosive
/// fired at the place it aims (its cooldown entry, the shot queued) or refused with ClientEndAbility; General_Dismount_Grounded
/// leaves the seat. True when the block was the station's.
bool handle_ship_weapon_rpc(ClientState& cs, const std::string& client_key, uint32_t channel, const uint8_t* data,
                            size_t data_len, size_t pos, size_t end);
/// A shot lands: whatever the gunner may harm inside its blast -- creatures, wagons and ships' hulls by a field's road (`burn`),
/// players as a vehicle's blow (`land_on_player`) -- priced by PotionLauncher_Explosive's key 2 off the gunner's sheet.
void land_launcher_shot(ClientState& cs, const std::string& client_key, const aoc::net::LauncherShot& shot);
/// The heartbeat's part for one connection: its shots that are due land, and its seat is kept only while the ship is afloat, the
/// station its, the gunner alive and in the owner's party and `ship_weapons` on; the launcher's cooldown entries end.
void settle_ship_weapons(ClientState& cs, const std::string& client_key);
/// Replicates afloat ships (variant 2, FTrackingPropertyBag_ShipMapVisuals) on this connection's pawn ActorTrackingComponent,
/// sharing `sport_fishing`'s FastArray key/item counters (docs/boats.md 4.16, #1929): own afloat ship always, plus up to 20
/// nearest afloat ships (online or parked) within 1000 m 2D while manning a radar station.
void sync_ship_radar(ClientState& cs, const std::string& client_key);

// ── the chat commands (docs/chat-commands.md) ───────────────────────────────

/// The parts retail's captured Corsair had installed beside its base ones
/// (hm_235_vehicle_list_pkt279): a Medium Fish Holding Tank in each of
/// Auxiliary_1 and 2, the Advanced Ship Helm, the Advanced Rudder (quality 2)
/// and the Radar -- in that order, as its list carries them. A part the
/// vessel has no slot for is left out (the Caravel takes no fish tank).
void boat_fit_as_retail(aoc::world::boats::StabledVehicle& ship, const aoc::world::boats::Vessel& vessel);

/// !harbor, !ship and !rowboat: the window without its NPC, a ship without
/// its hull and copper, the ships listed or reset, a Rowboat in the backpack.
void add_boat_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key, const std::string& id);

// ── a ship's deck (docs/boats.md 4.6, 4.12 "On the deck") ────────────────────

/// How far from where the server last had the player the first move of a
/// ride on a deck may put them, cm: ours. Boarding is a step from the quay,
/// the water or another deck; the world point itself may be off by up to the
/// ship's size (`deck_world_point`: the mesh's place and the ship's facing are
/// INFERRED). 30 m covers both.
static constexpr double kDeckBoardReachCm = 3000.0;

/// What a based move on a ship's deck comes to (`deck_move`): whether it is
/// answered, and the move put in the world when it is also taken (a packet in
/// order's).
struct DeckMove {
    bool answer = false;
    std::optional<aoc::wire::PackedCharacterMove> in_world;
};

/// A based move on a standing trade wagon's or raft's mesh (`TrailerMesh` on land, `CharacterMesh0` on land or water;
/// `"Root"` on land, `"Root"` or `"Hull"` on a raft): mirrors `deck_move` for caravans. Returns `std::nullopt` when
/// `based` names no standing wagon/raft mesh, so unknown-base logging in `deck_move` proceeds normally.
std::optional<DeckMove> caravan_deck_move(ClientState& cs, const std::string& client_key,
                                          const aoc::wire::PackedCharacterMove& based, bool accept_movement,
                                          std::string_view who);

/// A based move -- the pawn's (`ride_deck`) or a ridden mount's
/// (game_server_inbound.cpp) -- on a part of a ship that is out
/// (`deck_ship_of`) and that this connection holds (`ship_known_to`), on no
/// bone or on "Root": the player is where the move says on it, the ship's
/// place plus the move's location under the ship's facing
/// (`deck_world_point_below`). The offset is the client's to choose, so it is
/// bounded to the deck (features/anticheat/data/vehicle_rules.h); the first
/// move of a ride must land within kDeckBoardReachCm of where the player was
/// (still on this deck since its last move: where the ship has carried them),
/// or it is refused -- not answered, as every deck move was before -- and
/// reported once. A stale packet is answered and changes nothing (NET-02, as
/// `ride_elevator`). The move in the world keeps its base and carries the
/// place on the deck (`on_deck`), which the players who see the walker are
/// told (RemotePlayers): the world point is only for the server's own
/// questions. `who` is "" for the pawn, "'s mount" for a mount. Off with
/// AOC_SHIP_DECK_OFF=1: no deck move is taken or answered, as before.
/// Under client_mu_.
std::optional<DeckMove> ship_attachment_deck_move(ClientState& cs, const std::string& client_key,
                                                  const aoc::wire::PackedCharacterMove& based,
                                                  bool accept_movement, std::string_view who);
DeckMove deck_move(ClientState& cs, const std::string& client_key, const aoc::wire::PackedCharacterMove& based,
                   bool accept_movement, std::string_view who);

/// A move on the pawn's channel that names a ship's part as its base, when
/// `ride_elevator` found no lift's platform (game_server_inbound.cpp): the
/// same contract. True when it is answered; the move, in the world
/// (`deck_move`), goes into `rides`, which the receive path takes once it
/// knows the packet is in order (`take_elevator_rides`: where the player is,
/// what the players who see them are told, their facing), or into
/// `teleport_moves` while a teleport is under way. A deck is neither a
/// grounded checkpoint nor a floor a creature follows. Under client_mu_.
bool ride_deck(ClientState& cs, const std::string& client_key, const aoc::wire::PackedCharacterMove& based,
               std::vector<aoc::wire::PackedCharacterMove>* teleport_moves,
               std::vector<aoc::wire::PackedCharacterMove>* rides, bool accept_movement);
