// Included inside GameServer (game_server.h), after crafting_stations.inl.
//
// M5 of the crate trade (docs/trading.md 4.8, "M5 as built";
// design generator): a crate put down on the ground and picked
// up again, by its dropper or anyone else.
//
// * Drop. General_DropCrate (a General active every character has) goes
//   through the ability pipeline like any other -- charged, confirmed, its
//   montage played -- once `may_use` has asked this file its activation
//   requirement, a crate on the back, which the expression evaluator cannot
//   ask (`crate_drop_requirement`). `drop_crate_delay_seconds` later, when
//   retail's montage puts it down, the crate comes off the back (236 Remove
//   from slot 53, no toast) and stands at the dropper's feet as an
//   AAoCCargoActor (net/emitters/cargo_actor_emitter.h), kept in memory for
//   `dropped_crate_seconds` (world/dropped_crates.h). `!dropcrate` drops it
//   at once, without the ability.
// * Kept. A crate on the ground is also a row of item.ground_crates (#646,
//   migration 190; the user's rule of 2026-11-01: one 12-hour clock from the
//   moment it touched the ground, never restarted by a relog). The component
//   that decides about the row is CrateGround (features/commodity_crates/net/
//   crate_ground.h, the order of the writes is its header's); this file keeps
//   the wire, the views, the channels and the claim, and at each move a
//   two-line companion: the row written with the crate leaving the back
//   (`remove_carried_crate`, inside the CarriedCrateTransfer's removal), taken with the crate arriving on it
//   (`finish_crate_pickup`), taken with the crate arriving in a wagon's store
//   (caravans.inl `caravan_collect_store`), deleted when its time is up
//   (`tick_dropped_crates`). A crate off a despawning mule gets its row in the
//   mule's own transaction (`drop_mule_cargo`): the bags stored without it and
//   its row in one commit. At the start `restore_dropped_crates` stands every
//   row's crate again on the time its row has left (the 12 hours run while the
//   server is down); a crate whose carrier's bags are memory only (a
//   `!bot login` bot) has no row, and a restart loses it as it loses those bags.
// * Seen. The combat loop's `tick_dropped_crates` opens each crate to every
//   connection within the world objects' radius and closes it beyond it --
//   the stations' and the Embersprings' rules, channels out of the same
//   pool -- then sends its CrateMovement state once the open has landed.
// * Picked up. A 78 on its InteractableComponent (actor + 8, `handle_interact`
//   before the stations) with no ZoneID is "pick up": refused with
//   ICD_CargoActor's own words when a crate is on the back already, else
//   the channel runs `crate_pickup_seconds` (the pawn's ChannelingData, the
//   IC's status ticks), then the crate goes onto the picker's back as the
//   same item (236 Add, "Acquired"), the IC locks and the crate is gone from
//   every connection (close, reason Destroyed).
// * Broken open. ZoneID 1 (docs/trading.md "Breaking a crate open with a
//   crowbar"): refused with the input's FailMessage without a crowbar worn,
//   else the same channel on the IC's element 1 for 10 s; then the crate is
//   cracked, its Stolen Commodity (`crate_loot`) in its LootStorage and the
//   loot window open (224, 240, 224), the breaker Combatant, and a take
//   (797, `crate_loot_take`) empties it; the crate goes 1 s later.
// * Off a despawning mule. A crate mule that goes -- put away for any reason
//   (`desummon_mount`) or with its owner's connection
//   (`forget_connection_locked`) -- lays the crates in its saddle bags on
//   the ground beside where it stood, as these same crates, and its bags are
//   stored empty (`drop_mule_cargo`, world/mule_cargo_drop.h; the user's
//   rule of 2026-10-03, `mule_despawn_drops_crates` in config/trade.json).
// * Off a dead carrier's back. A player who dies with a crate on their back
//   has it laid on the ground where they died, through the same path as a
//   drop (`settle_death_crate`, world/death_crate_drop.h; the user's rule of
//   2026-10-04, `death_drops_crate` in config/trade.json), once a death,
//   whatever killed them: GameServer::settle_player_death asks on every
//   keepalive while they are dead, `revive_player` once more.

aoc::world::DroppedCrates dropped_crates_;
uint64_t crate_guid_blocks_ = 0;
std::chrono::steady_clock::time_point crate_view_next_tick_{};

struct CarriedCrateDropRelay final : aoc::net::ICarriedCrateDropSink {
    GameServer& server;
    explicit CarriedCrateDropRelay(GameServer& owner) : server(owner) {}
    aoc::net::CarriedCrateRemoval remove_carried(const aoc::net::CarriedCrateDropRequest& request) override;
    aoc::net::CarriedCrateRead reread_carried(const aoc::net::CarriedCrateDropRequest& request) override;
    bool publish_ground(const aoc::net::CarriedCrateDropRequest& request) override;
    void release_allocation(const aoc::net::CarriedCrateDropRequest& request) override;
    void notify_published(const aoc::net::CarriedCrateDropRequest& request,
                          const aoc::items::InventorySnapshot& before,
                          const aoc::items::InventorySnapshot& after) override;
};
CarriedCrateDropRelay carried_crate_drop_relay_{*this};
aoc::net::CarriedCrateDrop carried_crate_drop_{carried_crate_drop_relay_};

/// What the carried crate's transfer (features/inventory/net/carried_crate_transfer.h) asks of the server: the
/// stores, the ground crates, the NetGUID allocator, the character states, the terrain and the failure classifier.
struct CarriedCrateTransferRelay final : aoc::net::ICarriedCrateTransferSink {
    GameServer& server;
    explicit CarriedCrateTransferRelay(GameServer& owner) : server(owner) {}
    bool memory_held(const std::string& owner_id) override;
    std::optional<aoc::items::InventorySnapshot> remove_crate(const aoc::net::CarriedCrateDropRequest& request,
                                                              bool commit_gate) override;
    InstanceRead reread_held(const aoc::net::CarriedCrateDropRequest& request) override;
    InstanceRead reread_durable(const aoc::net::CarriedCrateDropRequest& request) override;
    bool registered_as_ground_row(const aoc::net::CarriedCrateDropRequest& request) override;
    bool nothing_committed(const std::exception& failure) override;
    bool stale_revision(const std::exception& failure) override;
    std::optional<aoc::items::InventorySnapshot> inventory(const std::string& owner_id) override;
    aoc::net::CarriedCrateBlock allocate_crate_block(const aoc::items::ItemInstance& crate) override;
    bool in_world(const std::string& character_id) override;
    bool death_drops_crate() override;
    std::optional<double> ground(double x_cm, double y_cm) override;
    std::vector<double> structure_floors(double x_cm, double y_cm) override;
    std::string crate_label(const aoc::items::ItemInstance& crate) override;
};
CarriedCrateTransferRelay carried_crate_transfer_relay_{*this};
aoc::net::CarriedCrateTransfer carried_crate_transfer_{carried_crate_drop_, carried_crate_transfer_relay_};

/// config/trade.json's rules for crates on the ground (world/dropped_crates.h),
/// read again whenever the file changes, as `trade_settings()` is.
const aoc::world::CrateDropSettings& crate_drop_settings();
std::optional<aoc::world::CrateDropSettings> crate_drop_settings_;
std::optional<std::filesystem::file_time_type> crate_drop_settings_written_;
std::chrono::steady_clock::time_point crate_drop_settings_checked_{};

/// "Case of Aelan Relics (quality 1, crate <guid>)", for the log.
std::string crate_label(const aoc::items::ItemInstance& crate);
static std::string crate_at(const aoc::world::DroppedCrate& crate);

// ---- The drop ----

/// General_DropCrate's activation requirement, `HasValidEquipment(
/// GetInstigator(), EEquipSlot::CargoHold)`, which the expression evaluator
/// has no function for: answered from the stored inventory. Nothing for any
/// other ability (`may_use` asks the evaluator then).
std::optional<bool> crate_drop_requirement(const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                                           const aoc::abilities::AbilityDefinition& definition);

/// A use of General_DropCrate went through the pipeline (confirmed, its
/// montage playing): the crate comes off the back when the montage puts it
/// down, `drop_crate_delay_seconds` from now (`settle_crate_drop`).
void handle_crate_drop_use(ClientState& cs, const std::string& client_key, uint64_t ability_id);

/// The drop, once due (the combat loop).
void settle_crate_drop(ClientState& cs, const std::string& client_key);

// ---- The carried crate's transfer to the ground (aoc::net::CarriedCrateTransfer) ----
// The rules -- the removal, the drop, the logout drop, the death drop -- are the component's; these are the
// callers' heads, which hand it what only the server knows (the character's snapshot, the connection's position).

/// No logging out with a crate: a character that leaves the world is noted as the connection is forgotten
/// (forget_connection_locked, every departure path) and its crate laid down on the next crate tick
/// (`CarriedCrateTransfer::depart`, `drop_departed`).
void note_departing_carrier(const ClientState& cs, const std::string& client_key);

/// A character dead on `cs` with a crate on their back has it laid on the ground where they died
/// (`CarriedCrateTransfer::settle_death`, whose header has the rule). Wants `client_mu_` held, as every caller
/// has it. Never throws: it runs first in settle_player_death.
void settle_death_crate(ClientState& cs, const std::string& client_key, bool reviving = false);

/// The removal of the transfer's relay: the crate off the owner's back, booked as a crate drop. With `commit_gate`
/// (the owner's bags are stored) it holds the commit gate its read-back tries and writes the crate's row of
/// item.ground_crates in the same transaction (CrateGroundRelay::lay_row, #646); without it (a `!bot login` bot's
/// memory-only bags) the crate has no row. Throws what the store throws.
std::optional<aoc::items::InventorySnapshot> remove_carried_crate(const aoc::net::CarriedCrateDropRequest& request,
                                                                  bool commit_gate);
/// The publication of CarriedCrateDrop's relay: the crate on the ground, on the drop and the seconds left of its row
/// (read, not made again: a removal a reread proved committed has the same row), stored when the row is there. Throws
/// when the row cannot be read: nothing is on the ground then, and CarriedCrateDrop tries again.
bool publish_carried_crate(const aoc::net::CarriedCrateDropRequest& request);
void release_carried_crate_allocation(const aoc::net::CarriedCrateDropRequest& request);

void tell_carried_crate_published(const aoc::net::CarriedCrateDropRequest& request,
                                 const aoc::items::InventorySnapshot& before,
                                 const aoc::items::InventorySnapshot& after);

/// A NetGUID block for a crate on the ground, under the key every crate's block has -- "dropped-crate:<instance id>:<n>", n this server's count of them -- one rule for a crate laid
/// down (the transfer's relay, `remove_carried_crate`) and a crate put back on the ground at the start (CrateGroundRelay::stand). `block` is not valid when there is no block.
aoc::net::CarriedCrateBlock allocate_crate_block(const std::string& instance_id);

/// Every crate that survived a restart, back on the ground (#646; the user's rule of 2026-11-01: a crate on the ground lies 12 hours, whatever happens to the server). Called once by
/// start(), right after restore_loot_piles() and under its gate, before any client can connect and before the loop threads run, so it takes no lock. The rule is CrateGround's
/// (crate_ground.h "RESTORE": which rows stand, which are left out, a table that cannot be read); the NetGUID block and the ground are CrateGroundRelay::stand's. tick_crate_views
/// opens each restored crate to a connection by radius from its next pass, as it does a crate laid a moment ago.
void restore_dropped_crates();

/// A crate onto the ground at `landing`, by `id` (`who`), as the item it
/// was, under the NetGUID block `key` holds, ready to be added to
/// `dropped_crates_` for `dropped_crate_lifetime_seconds` (`dropped_crate_seconds`,
/// plus `kMountReviveCooldownSeconds` when `mule_died`) and seen by each connection
/// from its next crate tick. Built before anything is written, so that its
/// row can be written (`remove_carried_crate`, `CrateGroundRelay::lay_row`); nothing stored changes here. `stored`:
/// whether the crate has a row (world::DroppedCrate::stored).
aoc::world::DroppedCrate build_dropped_crate(const aoc::items::ItemInstance& crate, const std::string& id,
                                             const std::string& who, const aoc::world::CrateLanding& landing,
                                             const aoc::protocol::PlayerNetGuidBlock& allocation, const std::string& key,
                                             const std::string& came_from, bool died, bool stored,
                                             bool mule_died = false);

// ---- Off a despawning crate mule (world/mule_cargo_drop.h) ----

/// Whether a connection other than `except` has `id`'s mule `mule` out and
/// staying: a relog that summoned it again before the old connection went.
/// Its open already showed the bags as the store holds them, so they are
/// that mule's now.
bool mule_out_elsewhere(const std::string& id, uint64_t mule, const std::string& except);

/// The structure floors at (x, y), for `world::crate_floor_z` to pick
/// among: docks and bridges, not the landscape and not a floor the
/// landscape is drawn over.
std::vector<double> structure_floors(double x, double y);

/// A crate mule `mule_item` of `id` (`who`), which stood at `where` facing
/// `facing_deg`, despawns for `why`: each crate in its saddle bags is laid on
/// the ground beside where it stood (world::mule_crate_spot,
/// world::mule_crate_landing, on the floor nearest its feet within 3 m -- a
/// dock before the landscape under it) as the item it was -- the same GUID,
/// CrateGuid, node and quality,
/// picked up with F like any dropped crate -- and the bags are stored empty.
/// In the order world/mule_cargo_drop.h gives: the crates on the ground
/// first (memory only: `client_mu_` is held, nobody has seen one), then the
/// bags stored without them AND each crate's row of item.ground_crates in one
/// transaction (`store_mule_cargo_emptied` with the rows as its companion,
/// `CrateGroundRelay::lay_row` the same as a drop's; the crate's instance
/// leaves item.instances with its bag row and is registered again by its
/// ground row); a refused store takes them off the ground again, no row
/// existing, and a crate that cannot be laid down stays in its bag. A store
/// whose outcome cannot be read puts them back in memory and leaves the rows
/// as they are. Nothing when the switch is
/// off, the bags are empty or unread, or the same mule is out on another
/// connection than `except` (world::decide_mule_cargo_drop). Every case is
/// logged. `mule_died`: the mule was killed (`mount_dies`), so its crates
/// lie through its revive cooldown too (build_dropped_crate, #915). `lost`:
/// the mule was killed, or it is put away while its owner lies dead (a
/// death puts away any mount that is out, ridden or not), so its crates are
/// loot (DroppedCrate::mule_lost, world::crate_is_loot: refused to a picker
/// on probation). Returns the crates laid on the ground. Wants `client_mu_`
/// held, as every caller has it.
size_t drop_mule_cargo(const std::string& id, const std::string& who, uint64_t mule_item,
                       const std::string& mule_name, const aoc::net::CharacterPosition& where, double facing_deg,
                       const std::string& why, const std::string& except,
                       bool mule_died = false, bool lost = false);

/// A sunk ship's fish-tank crates (docs/boats.md 4.15, `sink_ship`): each laid on the water round `boat`'s place as loot, and
/// `ship`'s row stored Stabled, sunk at `sunk_at`, without them, in one transaction with their ground rows (as `drop_mule_cargo`).
/// The crates laid, with `ship` now the row as stored; nothing when the row was not stored (the crates are taken off again).
std::optional<size_t> drop_ship_cargo(const std::string& id, const std::string& who, const aoc::net::ActiveBoat& boat,
                                      aoc::world::boats::StabledVehicle& ship, double sunk_at);

// ---- Off a killed wagon (features/caravans/net/wagon_cargo_drop.h; docs/caravans-kill.md) ----

/// The crate in slot `slot` of `wagon.aboard` onto the ground round the wagon: on the ring of world::kWagonCrateRingCm, the slot's own heading (world::wagon_crate_spot), clear of the crates already lying, on the floor
/// nearest the wagon's feet within 3 m (`crate_floor_z`: a dock before the landscape under it -- a raft over deep water finds none and the crate is laid at the wagon's height over the water, which is out of reach:
/// no capture, a risk). The wagon's actor stands on its ground (L: 7.8 cm under the attacker's feet, docs/caravans-kill.md section 4.5), so it is the feet here and a pawn's middle over it for `mule_crate_landing`.
/// As the item it was, with `came_from` saying whose wagon and which slot, dropped by the owner (probation looks at the owner's account when somebody else picks it up) and lying `dropped_crate_seconds`: memory
/// only, a restart loses it. Seen by each connection from its next crate tick. Nothing stored changes. A throw leaves nothing laid and no NetGUID block held. Wants `client_mu_` held, as every caller has it.
std::optional<uint64_t> lay_wagon_crate(const aoc::net::WagonCargo& wagon, size_t slot, std::string& why);

/// The transaction of a killed wagon: the owner's row becomes Destroyed and its crates leave the database in one commit. By the owner's character id alone -- no connection and no login gate, the owner may be offline --
/// whether or not the character is in the world (CharacterPersistence::destroy_vehicle).
aoc::net::CommitOutcome wagon_cargo_destroy(const aoc::net::WagonCargo& wagon);

/// A killed wagon's crates: every crate in `aboard` onto the ground, then the wagon's destruction (`WagonCargoDrop::drop`, whose header has the whole rule). `owner` is the wagon's owner's CharacterGuid, resolved as the
/// turn-in resolves it (`caravan_turn_in_character`: the connection's character id when it is connected, else the guid's hex): the owner may be OFFLINE, and every step is keyed by it. `at` is the wagon's place,
/// cm. The answer is the component's -- Done: the crates are down for good; Retry: not settled, the crates stay down and the same call is made again, laying none twice; Refused: nothing destroyed, no crate on the
/// ground, and the store's own no (or a crate that could not be laid); RolledBack: the server rolled it back, no crate on the ground, the same call is made again and lays them anew -- and is logged here. CaravanService calls it through `ICaravanSink::drop_wagon_cargo` from `ICaravanDamageSink::crates_down` (`CaravanService::crates_down`). Wants `client_mu_` held, as every caller has it.
aoc::net::WagonCargoDrop::Result drop_wagon_cargo(const std::array<uint32_t, 4>& owner, const std::string& owner_name,
                                                  const std::string& vehicle_guid, const aoc::net::CrateStore& aboard,
                                                  const std::array<double, 3>& at, double facing_deg);

/// A crate mule put away (`desummon_mount`, whatever asked: its item used
/// again, ServerDesummonMount, another summon, a failed spawn, its rider's
/// death) or killed (`mount_dies`, `mule_died = true`): its cargo onto the
/// ground where it stood (`drop_mule_cargo`), the mule's MuleStorageState told
/// as its bags now are, and the owner shown the crates at once; everyone else
/// by the crate tick.
void drop_despawning_mule_cargo(ClientState& cs, const std::string& client_key, const std::string& why,
                                bool mule_died = false);

/// A connection that goes with a crate mule out (`forget_connection_locked`:
/// a disconnect, a time-out, the client's own close, a restart on the same
/// port, a bot's logout): the mule goes with it, and its cargo onto the
/// ground where it stood (`drop_mule_cargo`), seen by every connection from
/// the next crate tick. A mule already leaving laid its crates down when it
/// was put away, and has none left. The character may have been handed to a
/// newer connection already (a relog through character select): the mule's
/// crates still fall, unless that connection has the same mule out.
void drop_departing_mule_cargo(ClientState& cs, const std::string& key, const std::string& why);

/// Puts the crate on `cs`'s back on the ground before them: off the back
/// (the 236 Remove from slot 53, no toast, as retail's drop pkt113; the
/// equipment sync takes its appearance and slowness off), then a crate in
/// the world where retail's lands (world::crate_landing), open to this
/// connection at once and to the rest by the tick. False, and `why`, when
/// there is nothing to put down.
bool drop_crate(ClientState& cs, const std::string& client_key, const std::string& via, std::string& why);

/// A crate came off `cs`'s back (`CarriedCrateTransfer::lay_down`), `before` to `after`: the
/// client told -- the equipment sync takes its appearance and slowness off,
/// the 236 Remove from slot 53 with no toast, the Sell Crate of any trader in
/// view -- and the crate opened to this connection at once, as retail's
/// dropper saw it land 33 ms after the Remove; everyone else on the next
/// tick.
void tell_crate_off_back(ClientState& cs, const std::string& client_key, const std::string& id,
                         const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after);

// ---- Who sees which crate ----

/// A crate's open for one viewer: the dropper's own pawn as Instigator (the
/// only pawn this connection surely knows), the crate's CrateGuid as
/// CharacterGuid, and the viewer in the IC maps. A crate off a despawning
/// mule has no Instigator for anyone: no pawn put it down, and retail's
/// crate that no player dropped (a killed caravan's, pkt391) has none.
aoc::net::CargoActorPlacement crate_placement_for(const aoc::world::DroppedCrate& crate, const std::string& client_key,
                                                 const std::optional<aoc::world::CharacterSnapshot>& viewer);

/// One connection's pass over the crates: close those it has open beyond
/// the close radius, open those within the radius (and finish an open
/// already started), then send each landed open its CrateMovement state.
/// `urgent`: open every crate in reach now, not one a tick.
void tick_crate_views(ClientState& cs, const std::string& client_key, bool urgent = false);

/// Lazily classifies whether `crate` rests in or over open water and caches its seabed floor (#1972/#1977/#1982).
bool ensure_crate_water_checked(aoc::world::DroppedCrate& crate);

/// Effective pickup/break-open distance in cm from `cs` to `crate` (WaterCratePolicy::pickup_distance_cm).
std::optional<double> crate_pickup_distance(const ClientState& cs, aoc::world::DroppedCrate& crate);

/// Lets one crate go on one connection: the close (reason Destroyed) once
/// any of its open went out, the channel back to the pool, the view
/// forgotten. A close that cannot be sent keeps the view for the next tick
/// -- unless `gone`: the crate is leaving the world and nothing will ask
/// again.
void close_crate_view(ClientState& cs, const std::string& client_key, uint64_t serial, const char* why,
                      bool gone = false);

/// A crate leaves the world: closed on every connection that has it, its
/// NetGUID block given back, forgotten.
void remove_dropped_crate(uint64_t serial, const std::string& why);

/// Spawns any pending world relics whose rally timer has expired onto the ground
/// as caravan-only cargo crates, updates GameState field 32, and broadcasts RPC 277.
void tick_relic_world_spawns();

/// The combat loop's step: drops that are due, pick-ups under way, crates
/// whose time is up, and -- at the world objects' cadence -- who sees
/// which crate.
void tick_dropped_crates();

// ---- The pick-up ----

/// Says no to a pick-up: the callout, and the log line with why.
void refuse_crate_pickup(ClientState& cs, const std::string& client_key, const std::string& who,
                         const std::string& callout, const std::string& why);

/// The picker's pawn: ChannelingData on its InteractInfo (UCharacter-
/// SecondaryInfo), by ObjectId alone as the mount links name it; `zone` the
/// input channelled on (1 for a break-open, L-pkt159).
bool send_crate_channeling(ClientState& cs, const std::string& client_key, const aoc::world::DroppedCrate& crate,
                           uint8_t status, int64_t zone = 0);

/// The channel on `crate` starts for `cs`: the crate held for it, the pawn's
/// ChannelingData (status 0, zone `input`) and the IC's first status on
/// element `input` naming the channeller -- the pick-up's pkt165/pkt167 and
/// the break-open's L-pkt159/L-pkt161, one path for both.
void start_crate_channel(ClientState& cs, const std::string& client_key, aoc::world::DroppedCrate& crate,
                         const aoc::world::CharacterSnapshot& state, int64_t input, double seconds);


/// One update on a crate's InteractableComponent to this connection.
bool send_crate_ic(ClientState& cs, const std::string& client_key, const aoc::world::DroppedCrate& crate,
                   const aoc::protocol::emit::BunchWriter& body, bool reliable);

/// A 78 on a crate's InteractableComponent, from `handle_interact`: input 0
/// (no ZoneID, as retail's pickup_crate pkt158 and CoA pkt94) picks it up --
/// or, on a cracked crate, opens its loot again (CrateLootPileInteraction) --
/// and input 1 (L-pkt152, C-pkt41) breaks it open. True when the 78 named a
/// crate.
bool handle_cargo_interact(ClientState& cs, const std::string& client_key,
                           const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);

/// A pick-up under way, from the combat loop: its IC ticks as they fall
/// due, and the crate onto the back once the channel is done. A picker who
/// dies or walks off lets go.
void tick_crate_pickup(ClientState& cs, const std::string& client_key);

/// The channel is done: the crate onto the picker's back as the item it
/// was (236 Add with "Acquired", the picker's CharacterGuid instigating --
/// retail's pkt225), the pawn's channel finished, the IC locked, and the
/// crate gone from every connection.
void finish_crate_pickup(ClientState& cs, const std::string& client_key);

// ---- Breaking it open (docs/trading.md "Breaking a crate open with a crowbar") ----

/// design/crate-loot.json, read once: each crate's CargoLootTableId and the
/// Stolen_Commodity tables. Missing, no crate can be broken open.
const aoc::commodity_crates::CrateLootCatalog& crate_loot();
aoc::commodity_crates::CrateLootCatalog crate_loot_;
std::once_flag crate_loot_once_;
std::mt19937_64 crate_loot_dice_{aoc::util::random_seed64()};

/// A 78 on input 1: a crowbar worn, the crate in reach and nobody's channel
/// on it, the 10 s channel starts; else the refusal's callout.
void start_crate_break_open(ClientState& cs, const std::string& client_key, aoc::world::DroppedCrate& crate,
                            const std::optional<aoc::world::CharacterSnapshot>& state, const std::string& who);

/// The crate's LootStorage as the loot window shows it (L-pkt832/835: 100
/// slots, a 10 x 10 grid, empty slots indexed 0, no permission, bClient-
/// RetrieveOnly 0, LootAllocation default 0 and 2 from Uncommon up), sent
/// to `cs` as ClientReceiveLootStoragePayload (224) with the crate as the
/// LootActor. False when it could not be sent.
bool send_crate_loot_window(ClientState& cs, const std::string& client_key, const aoc::world::DroppedCrate& crate,
                            bool with_loot);

/// The break-open's channel is done (L-pkt832-839, C-pkt850-858): the loot
/// rolled into the crate, the window (224 empty, 240 the Adds, 224 with
/// them), the breaker Combatant (bIsFlaggingAction), the pawn's channel
/// finished, then the crate cracked -- bCracked, TopRarity 0, the IC's loot
/// input -- on the breaker's connection, bCracked and TopRarity on the others.
void finish_crate_break_open(ClientState& cs, const std::string& client_key);

/// ServerRequestLootStorageEvents (797) or ServerRequestLootStorageEvent
/// (796) naming a cracked crate's LootStorage, from `handle_corpse_take`:
/// what fits goes into the breaker's bags in one stored step (the corpse's
/// placement, `loot_items`), answered as retail's L-pkt958: 241 and the 236
/// Adds with "Acquired" when it empties, TopRarity 7 and every input Busy,
/// and the crate goes 1 s later (L-pkt1026). False when the request names
/// no crate.
bool crate_loot_take(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                     size_t pos, uint64_t payload_bits, bool single);

/// A cracked crate's loot is gone: LootComp TopRarity 7 and `ic_emptied` to
/// every connection that has the crate, and the crate out of the world 1 s on.
void empty_cracked_crate(aoc::world::DroppedCrate& crate);

// ---- GM commands (docs/chat-commands.md) ----

/// `!dropcrate`: the crate on your back onto the ground before you, at once
/// and without the ability; `!dropcrate list`: the crates on the ground.
void add_crate_drop_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key,
                             const std::string&);
