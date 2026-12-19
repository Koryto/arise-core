#pragma once
// ============================================================================
//  features/caravans/net/caravan_service.h
//
//  The trade wagons this server is showing (docs/caravans.md, M7.1 "as built"; the wire is docs/caravans-actor.md). A
//  wagon is a player's caravan standing in the world, and EVERY wagon is a stored vehicle's: one a GM put there with `!caravan` (`spawn`: a
//  Basic caravan with its six base parts, empty, belonging to the character that asked for it, whose row is stored -- with its parts and
//  where it stands, in one transaction -- before it stands, docs/caravans.md M7.4 slice 5) or one that stands from a stored vehicle
//  (slice 4: `stand`, the 118 s birth of a placed deployable and a restart's `restore`). Each is made from the RECORD -- its guid, its
//  six parts as the purchase minted them, its node and its crate store -- by the same builder (`raise`) and saved where it stands at
//  every settled change, so that it stays in the world across a relog and a restart (docs/caravans-master.md C.8). The crates in a
//  wagon's store are the vehicle's rows too: they are written in the transaction that moves them (see the crate store, below).
//
//  The component owns the wagons and decides who is shown which. A wagon opens to every connection in the world that
//  comes within the open radius of it, on a channel out of that connection's population pool, and closes again once
//  its viewer is past 1.25 times the radius (the band every world object keeps, MonsterPopulation::kCloseRadiusScale)
//  or when `clear` has retired it -- PlotActors' and the crate drop's rule. A wagon's own owner is always in reach: its
//  view is neither opened nor closed by distance. A view mid-delivery is never closed, as a close on a channel the
//  client has no actor on answers with a lost connection.
//
//  What a viewer is sent is CaravanOpenCodec's open built for THAT viewer. The owner's own has no state maps in its
//  InteractableComponent and another player's has them; and the first wagon a connection is shown exports the wagon's
//  class, the rider's animation class and CaravanVehicleComponent's class, which the connection's next wagons do not
//  (CaravanOpenExports). What a connection has been sent is forgotten with the connection's session
//  (CaravanViews, ClientState::init_sequences), the way every other kind of actor's is.
//
//  THE FIRST LIVE PROBE sends LESS than retail, so that a failure can be bisected by putting one thing back at a time:
//
//     sent      the eleven stats of the Basic caravan, the six base parts as item instances (fresh guids), the
//               record Caravan_Basic and type Caravan, the owner's name and CharacterGuid, ReplicatedMovement at the
//               wagon's place, the transform clock (h31, the world clock at the spawn), the road effect (StartTime
//               on the effect clock at the spawn), the export checksums retail's opens carry (the codec's default);
//     left out  the event, unless the sink hands the service a CaravanEvent (`ICaravanSink::events`; see THE EVENT below): not
//               loaded, so no Event_Defender alignment and no quest in the quest consumer (it is bound empty); the based
//               movement (h23 BaseID and h28 MovementBase), which names a static level component the viewer's client must
//               know. Whether the client draws a wagon without them is docs/caravans-actor.md section 9, item 3.
//
//  THE EVENT (docs/caravans-event-offer.md; the rules are CaravanEvent's, features/caravans/net/caravan_event.h). With a CaravanEvent behind the sink, every wagon on the GROUND that is raised -- empty or loaded, a GM's, a
//  birth's, a restart's -- starts one, with the connection that plays its owner on the Defender side: at once when that connection is in, else (a restart's wagons: nobody is connected yet) when the tick shows the
//  wagon to its owner. That is the user's decision (2026-10-31, "Every launched wagon"), not a retail
//  fact. The open the wagon is then shown with carries the event: `loaded` (Event_Defender and field 8) and the quest, whose instance is the event's and whose SourceActorGuid is the wagon's own guid -- both loaded
//  captures hold that (caravan_open_loaded_pkt602, caravan_open_other_pkt117), the one empty capture a guid that is none of the wagon's (caravan_open_empty_pkt733, unexplained) -- so what a 950 echoes from the open is the
//  pair the component knows. A wagon that converts to a raft and back keeps its event (a second start answers with the same guids). The event ends ONCE, whoever asks first: Completed by the turn-in (`finish_turn_in`, the
//  commit's common step), Failed by `retire` -- `clear`, the Caravan Master's reset (`take_down`) and a turn-in that settles as Gone. The owner's disconnect does NOT end it (an owner must not be able to log out to save a
//  wagon from an attack, docs/caravans-master.md:568-569): `CaravanEvent::disconnected` keeps the event without its owner, and the tick that shows the wagon to its owner once they are back (`start_event`, by the
//  character, `owner_connection`) seats the connection that plays them as its Defender again (`CaravanEvent::rebind_owner`). A wagon the database restored has no event until its owner is in.
//
//  A wagon can be ridden (docs/caravans.md, M7.2 "as built"). The ride key -- a 78 naming the wagon's
//  InteractableComponent, zone 2 -- pressed by the wagon's owner while nobody drives it seats the owner and hands the
//  wagon over (`interact`, in the order of GameServer::ride_mount: the controller first, the rider's seat last). While
//  it is ridden the connection's ServerMovePacked on the wagon's channel are the drive (`drives`, `drove`): the newest
//  move's place is the wagon's, its four input bits turn the wagon (CaravanDrive), and every second move is answered
//  with the newest one seen. The ride ends -- the rider put down beside the wagon, the wagon left standing where it
//  stopped -- when the player gets off (`dismount`), when the connection goes (`forget_connection`), when the character
//  has left the world (`tick`) or when `clear` takes the wagon.
//
//  A wagon converts to a raft and back (docs/caravans.md, M7.7 "as built"; the wire is CaravanConversionCodec's). The driver's
//  Convert to Raft (or Convert to Wagon) on the vehicle bar is a ServerTriggerAbility on the wagon's own AbilityComponent
//  (`ability`): it is answered with the ability's cooldown and the placement preview, and the player's ServerHandleStateChange
//  FromDeployable (`deployed`) is what starts the construction -- the player put on foot, the wagon's blocks telling every
//  connection that has it open that it is under construction -- which `tick` counts down for 15 s, every ~67 ms, and ends with
//  the wagon's blocks of its new mode, out from the dock the player placed (TargetTransform) along the direction its yaw gives (not at
//  the 683's DeployedTransform: that is the preview's own transform handed back, and the first live round of 2026-10-02 put a raft on a
//  hillside by taking it for the spot; docs/caravans-rpcs.md 3.7). The conversion belongs to the wagon: it runs to its end whatever its owner
//  does. A wagon that is a raft is ridden as a wagon is -- but its driver is seated on the raft's hull, the actor's CharacterMesh0,
//  which the wagon's open never exports and the ride exports to the connection once (`CaravanViews::View::character_mesh_exported`;
//  a wagon's driver sits on its TrailerMesh) -- and gets its driver down at the raft's detach point; a connection that comes into
//  range while it is a raft, or constructing, is opened it as it was spawned and then sent one block that says what it is now
//  (`CaravanViews::View::owes_state`).
//
//  A GM can move its wagon (docs/caravans.md, M7.7d "as built"; `teleport`): the wagon's place is changed and every connection that has it
//  open is told with one block -- where it stands, the transform clock and movement mode None: the handles retail's own relocation of a
//  stationary wagon writes (Caravan_Unstuck, caravans-driving.md section 8), but for the mode, which is why (`place_wagon`) -- and a wagon that
//  somebody drives has its driver got off first with the ride's own teardown. The driver is carried: the player is teleported through the GM
//  teleport (ICaravanSink::teleport_player, the one `!tp` uses) to where the wagon puts its driver down at its new place, and the WAGON IS
//  MOVED ONLY ONCE THE PLAYER HAS LANDED -- by then the owner's client has loaded the ground there, which a wagon parked on it needs to stand
//  on -- and the player is put back on it with the ride's own sequence (`step_carries`, on every tick). The teleport is waited for as long as
//  it lives (a client that loads a heavy destination sends no moves for a minute: the live round of 2026-10-02 froze for 51 s); the carry is
//  given up -- the player on foot and the wagon where it was, with a line in the log -- only when the connection goes, the character dies,
//  another teleport takes over, the wagon can no longer be ridden or five minutes have passed.
//
//  The wagon's Unstuck (docs/caravans.md, M7.7b "as built"; the wire is CaravanUnstuckCodec's): the driver's Caravan_Unstuck on the vehicle bar
//  starts a 15 s cast -- the montage's export and the use's confirmation, answered at once -- and when it ends the preview of the wagon's own place is
//  shown (286), the 600 s cooldown starts and the use jumps to its End section, in one block; the player's ServerPlaceDeployable (735, type 6) then
//  moves the WAGON to where it put the preview and puts the driver down beside the old place (`end_ride`'s teardown, the wagon's blocks of the
//  relocation in place of its hand-back): the wagon falls onto the floor named at the placed X and Y and lands 64 ms later (`step_unstucks`). A preview
//  nobody places lapses after 120 s; getting off, a conversion's start, a teleport, the wagon being taken down or its connection going end the use
//  wherever it stands (the cast cancelled, no cooldown; the preview put away) -- all through `end_ride`. Refused, with the reason in the log and
//  nothing sent: a wagon under construction, a raft (not built), a cast already running, a cooldown, a character in combat (CaravanPlayer::in_combat,
//  the server's own `IsInCombat`). The cooldown is the wagon's, in memory like the wagon; `!caravan unstuck-reset` clears it for a tester.
//
//  The wagon can be boosted (M7.7d; the wire is CaravanBoostCodec's, the numbers BasicCaravan's): the driver's Caravan_SpeedBoost raises the
//  wagon's speeds for 15 s -- the public stat array every viewer holds, and the driver's owner-only array -- and the same two arrays are
//  brought back when the 15 s are up, the driver gets off, the wagon is converted, taken down or its connection goes (`end_boost`, from
//  the one teardown `end_ride`, and `step_boosts`). Each viewer's array is kept on its own key (`CaravanViews::View::stats_key`), and
//  `reconcile_boost` brings every whole view to what the wagon is now, so a viewer whose open was still going out, or whose send did not
//  go, is caught up by a later tick. The ability's 50 Mana are charged: a boost the wagon's public Mana cannot pay is refused with nothing sent,
//  and one it can pay deducts them, the new Mana going to every view on the same key chain (`reconcile_boost`, `View::mana_shown`); nothing
//  refills it while the wagon stands. The wagon a GM spawns HOLDS 50: its public Mana and MaxMana are 50 and 50 (BasicCaravan::gm_stats), where
//  retail's Basic wagon holds 1 and 1, so that the client has no reason to hide, dim or refuse the boost's slot for its cost. That is a departure
//  from retail's sheet, logged as one, and the probe of docs/caravans.md M7.7d's UI question.
//
//  A wagon has a crate store (docs/caravans.md, M7.3 "as built"; CaravanCargo, features/caravans/net/caravan_cargo.h, is its rules and its wire): the
//  owner's F at an idle wagon -- zone 0 of its InteractableComponent, the cargo input -- opens the crate window, and the client's moves of the crate on
//  its back (equipment slot 53) into the store and out again are answered with the two 236 retail answers them with. The wagon holds the crates by
//  identity (the vehicle's `crates`, a CrateStore: the instance that went in is the one that comes out) -- THE VEHICLE'S, the record the wagon stands for, which is a
//  row: a crate moves between the back and the vehicle's rows in ONE transaction (ICaravanSink::move_crate, docs/caravans-master.md C.7) and the wagon's store takes
//  what the database holds once it has committed, so that the crates stay in the wagon across a relog and a restart (the wagon stands again from its record, rows and
//  all) and are lost only with the wagon, at `!caravan clear` or a reset, which say what they take. Who may is decided here -- the wagon's owner, a character that is alive, the wagon not
//  ridden or under construction, the window open for a move -- and what a connection that may is sent is the cargo's. A raft is the same actor and has the
//  same window. Not built, so that nothing here is taken for it: the turn-in, another player's wagon (the crowbar) and a swap of two crates.
//
//  The driver's Collect Cargo (docs/caravans.md M7.3 "Collect Cargo"; the rules, the pick-up and what it sends are CaravanCollect's, the wire CaravanCollectCodec's): the vehicle bar's slot 4 is answered with the list of the
//  crates that lie near the wagon (`ability`), and the client's pick of one -- a 990 -- is `collect_crate`: the crate becomes a row of the wagon's vehicle in one transaction and only then leaves the ground. The wagon's
//  copy of its store (`vehicle.crates`) takes what the database holds after it, as after every F move, so that no later move computes its store from one that lacks the crate.
//
//  The driver's Turn In (docs/caravans.md M7.6; the rules, the owner's messages and the wire are CaravanTurnIn's and CaravanTurnInCodec's): the vehicle bar's slot 5 puts a caravan that stands within the turn-in radius of a node that takes
//  caravans back into the stable at that node, and is the ONLY thing that does (`ability` -> `start_turn_in`). An accepted press makes the wagon's `TurnInState` pending and tells every view bIsTurningIn and the Busy inputs; the service's
//  tick (`step_turn_ins`) is the countdown, on its own clock: at the due time the database is asked FIRST (CaravanTurnIn::complete: one compare-and-set, memory after the commit) and only after it does the world follow -- the driver is set down
//  by the ride's own teardown with the capture's blocks (`end_ride`), FadeStart goes to every view, the owner's client is told its vehicle's container in the stable (CaravanTurnIn::hand_over). About ten seconds later the wagon leaves the
//  service WITHOUT a row deleted (`retire` with Retirement::TurnedIn: the vehicle is in the stable, with its crates in its rows) and its views close. While a turn-in is pending or the wagon fades it is not ridden, not opened, not loaded and
//  answers no other ability, a late viewer is never shown a fading wagon, and `clear` leaves its row alone. A restart inside the countdown loses it (it is in memory): the vehicle stays Active.
//
//  THE DEATH (docs/caravans-kill.md; the wire is CaravanDeathCodec's, the state machine CaravanDamage's, the crates WagonCargoDrop's). The service owns a CaravanDamage and is its
//  ICaravanDamageSink: `hit` is the one door a wound comes in by -- GameServer's strike roads call it, through `GameServer::wagon_struck` -- and everything after it is stepped by `tick` (`step_damage`), as the turn-in is.
//    * A hit that takes Health is told to EVERY VIEW on that view's own key, the one chain (`CaravanViews::View::stats_key`) the speed boost, the road and the hits share: `reconcile_boost` compares what a view holds
//      -- Health, the speeds, the combat state -- with the wagon and sends the difference, so a view whose send failed or whose open was still going out is brought to the Health the wagon has NOW, not to each hit.
//      The first hit that takes some puts the wagon in combat (CombatInfo bInCombat, Caravan_MoveSpeed halved, L pkt176); the speed is restored 5.04 s after the LAST hit (INFERRED, CaravanDamage). The halving is
//      per view and nowhere else: the server enforces no wagon speed (`refresh_road` rewrites the params every tick, and a wagon's moves are its driver's), so the wagon's own speeds stay the road's.
//    * The lethal hit kills the wagon (`killed`). AT ONCE: a pending turn-in is abandoned, a driver is set down by the ride's own teardown (`end_ride`, which also ends a boost and an Unstuck), a crate window open
//      on it is closed, and every view is sent the death tick (Health 0, bIsDead, the inputs Busy, the quest row with Attack Count 1, the road effect off) and ~30 ms later the second actor block (L pkt321, A pkt432).
//      A dead wagon is nobody's to get on, open the crates of, collect into, turn in, convert, boost or unstick (`why_not_ride`, `why_not_cargo`, `interact`, `storage_event`, `storage_requested`, `step_conversions`;
//      a ride that no longer exists guards the abilities), is no active vehicle (`fetch_deployed_vehicles`) and delivers no relic. Two things still run for a wreck whose crates are not down, because the crates are laid from
//      its copy of its store: a relic delivery that ended unresolved -- or a wreck found with the character's vehicles held as not read (`crates_down` marks it) -- is READ AGAIN (`step_relic_deliveries`, recovery only), and a read of the
//      character's vehicles refreshes the copy (`follow_vehicles`, which never takes a wreck down).
//    * `CaravanDamage::kCrateDelaySeconds` later `crates_down` lays every crate on the ground and destroys the row in ONE transaction (ICaravanSink::drop_wagon_cargo, with the owner's guid: the owner may be
//      offline) and only then ends the wagon's event Failed -- its alignments come off HERE, not at the kill --, deletes the quest row on every view and sends FadeStart (the failure tick). The answer decides: Done
//      (the row is Destroyed, the crates are the ground's), a Refused of the STORE's (`transaction_ran`, VehicleWriteRefused: the crates stay in their row, the wagon is a wreck that a restart stands again) end the death;
//      a Retry, a RolledBack (the server rolled the transaction back: a deadlock, a full disk) or a Refused before the transaction (a crate that could not be laid) is asked for again `CaravanDamage::kRetrySeconds`
//      later with the wagon still dead. The sink is not asked at all, and `crates_down` answers false, while the wagon's copy of its store is NOT KNOWN (`why_crates_unknown`: a relic delivery of
//      unresolved outcome, the character's vehicles held as not read, whether or not the owner is connected) -- a crate the delivery took would otherwise lie on the ground and in the Reliquary --, until a read of the database
//      has made it known: a wreck whose gate is shut is marked for the recover-only read (`relic_cargo_unresolved`) at that first ask, which `step_relic_deliveries` makes at once and then every `kSaveRetrySeconds` for as long as
//      the database cannot be read, and the next login's read does the same; this is asked for the first try only, since an unresolved destroy holds the vehicles as not read itself and its retry is what settles it. `row_gone` is set only after a commit, so a `clear` during the
//      fade deletes no row, and a wagon cleared while the drop is undecided lets go of its list (`retire`).
//    * The wreck stays 600 s (597 s to FadeStart and its 3 s fade, INFERRED: no close is captured) and then `closed` retires it (Retirement::Destroyed). A viewer who comes late is opened at the wagon's state: the open
//      carries bIsDead, Health 0, the quest with Attack Count 1 until the failure tick and none after it, the Busy inputs and the FadeStart come behind it as a state (`state_block`), and no wagon stands dead after a
//      restart (Health is memory only). A wagon being turned in for good cannot be hurt: a fading one is forgotten by CaravanDamage (`finish_turn_in`), and one whose turn-in could not be read is not hit (`hit`). The combat world
//      takes such a blow before the service is asked, so a turn-in that is then abandoned (`settle_turn_in`) stands the wagon's body again at the Health the wagon has: a refused blow did not count.
//
//  Like every component of this kind, the rule is here and every send and channel is ICaravanSink's, which GameServer
//  implements with a thin relay (CaravanRelay, game_server.h; the work of `!caravan` is caravans.inl's). Every call
//  holds the server's client lock; the component has none of its own.
// ============================================================================
#include "features/caravans/data/crate_store.h"
#include "features/caravans/data/stabled_vehicle.h"
#include "features/caravans/net/caravan_cargo.h"
#include "features/caravans/net/caravan_collect.h"
#include "features/caravans/net/caravan_damage.h"
#include "features/caravans/net/caravan_drive.h"
#include "features/caravans/net/caravan_event.h"
#include "features/caravans/net/caravan_turn_in.h"
#include "features/caravans/net/caravan_unstuck.h"
#include "features/caravans/net/caravan_views.h"
#include "features/caravans/net/crate_move.h"
#include "features/caravans/net/wagon_cargo_drop.h"
#include "features/caravans/wire/caravan_conversion_codec.h"
#include "features/caravans/wire/caravan_death_codec.h"
#include "features/caravans/wire/caravan_open_codec.h"
#include "features/caravans/wire/caravan_unstuck_codec.h"
#include "features/players/net/remote_players.h"
#include "items/inventory.h"
#include "net/character/character_position.h"
#include "net/connection/client_state.h"
#include "net/npc/population_delivery.h"
#include "protocol/emit/actionbar_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/net_guid_allocator.h"
#include "protocol/wire/packed_character_move.h"
#include "features/roads/caravan_road.h"
#include "features/nodes/data/caravan_node_boons.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// The character a connection plays, as a wagon needs to know it: whose it is.
struct CaravanPlayer {
    std::array<uint32_t, 4> guid{};   // its CharacterGuid: VehicleOwnersGuid, CreatureOwnerGuid, whom the inputs name
    std::string name;                 // CreatureOwnerName: what the wagon's nameplate reads
    bool dead = false;                // the character is dead (CharacterState::dead): a teleport that was to put it back on its wagon lets go of it
    bool in_combat = false;           // some creature has it on its hate list (NpcAggro::hated_by_any, the server's `IsInCombat`): Caravan_Unstuck is !IsInCombat(GetInstigator())
};

/// The character a connection plays, as a ride has to name it: the objects the controller, the wagon and the seat
/// refer to (GameServer::pawn_reference, controller_reference, interact_info_guid and the player state of its NetGUID block).
struct CaravanRider {
    std::string name;
    aoc::protocol::emit::FIntrepidNetworkGUID pawn;
    aoc::protocol::emit::FIntrepidNetworkGUID controller;
    aoc::protocol::emit::FIntrepidNetworkGUID player_state;
    uint64_t interact_info = 0;   // the pawn's InteractInfo component (MountPtr lives there), a plain object id
};

struct CaravanRelicDelivery : CrateStored {
    // Recovery reopens the owner's shared cargo gate, so every live sibling
    // must take this authoritative vehicle list before another cargo move.
    std::optional<std::vector<StabledVehicle>> recovered_vehicles;
};

class ICaravanSink {
public:
    virtual ~ICaravanSink() = default;

    /// The channel this connection uses for `actor`, taking one from the population pool if it has none yet
    /// (GameServer::acquire_channel). Zero: none is free, or the actor's last channel here is still closing.
    virtual uint32_t acquire_channel(ClientState& cs, uint64_t actor) = 0;

    /// The first ChSequence for an open on `channel`, continuing this connection's own reliable count there
    /// (GameServer::next_open_sequence).
    virtual uint32_t open_sequence(ClientState& cs, uint32_t channel) = 0;

    /// Sends what `delivery` still has, each fragment kept for resending (GameServer::deliver_population_view).
    /// A delivery may take more than one tick.
    virtual bool deliver(ClientState& cs, const std::string& client_key, uint32_t channel,
                         PopulationDelivery& delivery) = 0;

    /// Closes `channel` and gives it back to the pool, or abandons it when the close cannot go out
    /// (GameServer::close_or_abandon_population_channel). True once the close went out.
    virtual bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel,
                                   uint64_t actor) = 0;

    /// Hands back every released channel whose close the client acknowledged (GameServer::reclaim_channels).
    virtual void reclaim_channels(ClientState& cs) = 0;

    /// A NetGUID block for `key`, one per wagon (GameServer::allocate_player_block, which gives the same block for
    /// the same key). Not valid: none could be minted.
    virtual aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) = 0;

    /// The wagon is gone from every connection: its block's key is forgotten (NetGuidAllocator::release_player_block).
    virtual void release_block(const std::string& key) = 0;

    /// The character the connection `client_key` plays; nothing when it plays none -- it is not in the world.
    virtual std::optional<CaravanPlayer> player(const std::string& client_key) = 0;

    /// A fresh 32-hex item instance id (GameServer::random_item_instance_id): the wagon's own CharacterGuid and
    /// each part's item guid.
    virtual std::string random_instance_id() = 0;

    /// FDateTime ticks now (GameServer::fdatetime_now_ticks): when the six parts were made.
    virtual uint64_t now_ticks() = 0;

    /// The world clock (GameServer::world_seconds), which the transform timestamp h31 is on:
    /// ReplicatedServerLastTransformUpdateTimeStamp of the three retail opens is 4.1e5 and 4.2e5
    /// (docs/caravans-actor.md 2.4 row 1), GetServerWorldTimeSeconds's range (docs/cooldown-clock.md).
    virtual double world_seconds() = 0;

    /// The synchronized clock effects and cooldowns are stated on (GameServer::synchronized_seconds), which the road
    /// effect's StartTime is on: 1.39e7 in the three retail opens (docs/caravans-actor.md 2.4 row 8), the range of
    /// ClientSetTime and of every EffectInstance this server sends (docs/cooldown-clock.md).
    virtual double effect_seconds() = 0;

    /// The road under a wagon at (x, y, z), judged on its own place (never its rider's) at the owning node's level as it is now
    /// (world/road_network.h, docs/mounts.md "Roads: caravans"). Empty: no road, or none that gives a wagon anything.
    virtual std::optional<aoc::world::CaravanRoad> road_at(double x, double y, double z) = 0;

    /// The Caravan boons of the node whose zone of influence holds (x, y, z) -- the wagon's own place, never its rider's --: the
    /// Trade Bureau's caravan speed (features/nodes/data/caravan_node_boons.h, docs/settlement-building-boons.md "Caravan boons").
    /// Empty outside every zone and where the node's standing buildings give a wagon nothing.
    virtual aoc::world::CaravanNodeBoons node_boons_at(double x, double y, double z) = 0;

    // ---- getting on, driving and getting off (docs/caravans.md M7.2; docs/caravans-driving.md sections 2, 4 and 6) ----
    //
    // Each of these is one send of an existing GameServer function: the ride is the mount's, in the same order and through
    // the same doors, with the wagon's own blocks (CaravanRideCodec) in them.

    /// The connection `client_key`'s record; nothing when it is gone.
    virtual ClientState* connection(const std::string& client_key) = 0;

    /// The character the connection plays, as a ride names it; nothing when it plays none.
    virtual std::optional<CaravanRider> rider(const std::string& client_key) = 0;

    /// ClientRestart: the controller possesses `pawn` -- the wagon when its driver gets on, the character's own pawn when it
    /// gets off. True when it was sent.
    virtual bool possess(ClientState& cs, const std::string& client_key,
                         const aoc::protocol::emit::FIntrepidNetworkGUID& pawn) = 0;

    /// The character steps off its feet for the wagon, before the ClientRestart: what it ran on foot and the client will
    /// never end (it sends nothing for its own pawn while it drives) ends here -- the drains (Sprint and every held channel
    /// that costs), sitting, and a meal's montage. ride_mount's step 0 (docs/mounts.md, issue #163), the one way onto a mount.
    virtual void leave_foot(ClientState& cs, const std::string& client_key) = 0;

    /// ClientSetCameraMode(EName 204): the riding camera on getting on, the walking one on getting off.
    virtual void camera_mode(ClientState& cs, const std::string& client_key) = 0;

    /// The vehicle bar: bank 18 cleared of its Mount and Vehicle entries (ClientClearActionbarsForInstigators), then
    /// `slots` sent (ClientReceiveActionbarSlotPayload).
    virtual bool vehicle_bar(ClientState& cs, const std::string& client_key,
                             const std::vector<aoc::protocol::emit::ActionbarSlot>& slots) = 0;

    /// A reliable RPC to `component` (a part of the wagon, exported with it) on `channel`: `field` of its class cache,
    /// written against `field_bound` (GameServer::send_component_rpc).
    virtual bool component_rpc(ClientState& cs, const std::string& client_key, uint32_t channel,
                               const aoc::protocol::emit::FIntrepidNetworkGUID& component, uint32_t field,
                               uint32_t field_bound, const aoc::protocol::emit::BunchWriter& parameters) = 0;

    /// The export section `exports` as a bunch of its own on the controller's channel, so that the client knows the
    /// NetGUIDs the next blocks name (GameServer::send_export_bunch).
    virtual bool controller_exports(ClientState& cs, const std::string& client_key,
                                    const aoc::protocol::emit::BunchWriter& exports) = 0;

    /// Content blocks on the controller's channel, reliably (GameServer::send_reliable_blocks).
    virtual bool controller_blocks(ClientState& cs, const std::string& client_key,
                                   const aoc::protocol::emit::BunchWriter& blocks) = 0;

    /// Content blocks on the character's own pawn channel, reliably (GameServer::send_pawn_blocks).
    virtual bool pawn_blocks(ClientState& cs, const std::string& client_key,
                             const aoc::protocol::emit::BunchWriter& blocks) = 0;

    /// Content blocks on the wagon's channel `channel`, reliably (GameServer::send_reliable_blocks).
    virtual bool wagon_blocks(ClientState& cs, const std::string& client_key, uint32_t channel,
                              const aoc::protocol::emit::BunchWriter& blocks) = 0;

    /// One content block on the wagon's channel, unreliably (GameServer::send_unreliable_block): the answer to a move.
    virtual bool wagon_unreliable(ClientState& cs, const std::string& client_key, uint32_t channel,
                                  const aoc::protocol::emit::BunchWriter& block) = 0;

    /// The character that drives the wagon on the connection `driver_key` would stand at `at` if it got off now (the point the wagon puts its
    /// driver down at): its position to save, as the saddle of a ridden mount is (GameServer::position_writer_, game_server_inbound.cpp, the
    /// mount's grounded move). Said at every accepted move of the drive, and at the end of the ride whichever way it ends -- a connection that
    /// is gone too, which is the logout in the saddle: the driver sends no step of its own while it drives, so without this the character came
    /// back at its last step on foot (docs/persistence.md "Positions"). Never said for a connection that plays another character than the
    /// wagon's owner. A sink with no position store ignores it.
    virtual void rider_stands(const std::string& driver_key, const CharacterPosition& at) {
        (void)driver_key;
        (void)at;
    }

    /// Clamps a dismounting or carried rider's landing spot above terrain when the wagon rests on a slope
    /// (kDetachOffset lies 420.46 cm behind the wagon's pivot, which dips underground when facing downhill).
    virtual CharacterPosition ground_rider_detach(const CharacterPosition& wagon_at, const CharacterPosition& detach_at,
                                                  bool raft) {
        (void)wagon_at;
        (void)raft;
        return detach_at;
    }

    /// Resolves the grounded wagon root Z (floor + kRestHeightCm, lifted across the wagon+horse footprint)
    /// when converting a raft back onto land (#1342). Returning std::nullopt falls back to the vehicle's Z.
    virtual std::optional<double> ground_conversion_z(double end_x_cm, double end_y_cm, double dock_z_cm,
                                                      double vehicle_z_cm, double yaw_deg) {
        (void)end_x_cm;
        (void)end_y_cm;
        (void)dock_z_cm;
        (void)vehicle_z_cm;
        (void)yaw_deg;
        return std::nullopt;
    }

    /// Resolves the actual water surface Z at the raft's projected landing spot when converting Wagon -> Raft.
    /// Returning std::nullopt (no water data) falls back to launch_of()'s legacy sea-level heuristic; a NaN says the water data
    /// finds the spot dry -- no box there, or the ground over its surface (a box overhanging its bank) -- and the placement is refused (#1742).
    virtual std::optional<double> water_conversion_z(double end_x_cm, double end_y_cm, double dock_z_cm,
                                                     double vehicle_z_cm) {
        (void)end_x_cm;
        (void)end_y_cm;
        (void)dock_z_cm;
        (void)vehicle_z_cm;
        return std::nullopt;
    }

    /// True when the resolved ground floor at (end_x_cm, end_y_cm, floor_z_cm) lies deeper under a water volume
    /// than a ground wagon can wade (preventing Raft -> Ground from spawning a wagon underwater).
    virtual bool ground_conversion_submerged(double end_x_cm, double end_y_cm, double floor_z_cm) {
        (void)end_x_cm;
        (void)end_y_cm;
        (void)floor_z_cm;
        return false;
    }

    /// Another player's body as an observer connection holds it open (`RemotePlayers`), for seating and unseating
    /// a wagon or raft driver on observers (`reconcile_rider`).
    struct RemoteRider {
        aoc::protocol::emit::FIntrepidNetworkGUID actor;
        uint32_t channel = 0;
    };
    virtual std::optional<RemoteRider> remote_body(const ClientState& viewer, const std::string& driver_key) {
        (void)viewer;
        (void)driver_key;
        return std::nullopt;
    }
    virtual std::optional<uint32_t> remote_body_channel(const ClientState& viewer, uint64_t body_actor) {
        (void)viewer;
        (void)body_actor;
        return std::nullopt;
    }

    /// Contribution of an installed caravan component item `item_def_id` at `quality` to `stat_id`, from `ItemDefinitionCatalog`.
    virtual std::optional<double> part_stat(uint64_t item_def_id, uint32_t quality, uint64_t stat_id) {
        (void)item_def_id;
        (void)quality;
        (void)stat_id;
        return std::nullopt;
    }

    /// Resolves a stat definition id by design name (e.g., "PhysicalMitigationRating"); 0 when unavailable.
    virtual uint64_t stat_id_named(std::string_view name) {
        (void)name;
        return 0;
    }

    /// Called when a player boards or leaves the driver's seat so the server can apply/remove Caravan_DriverDefense.
    virtual void driver_ride_started(const std::string& client_key) { (void)client_key; }
    virtual void driver_ride_ended(const std::string& client_key) { (void)client_key; }

    // ---- converting (docs/caravans.md M7.7) ----

    /// Every connection the server has (GameServer::clients_): who else has the wagon open when it changes mode.
    virtual ::ClientTable& connections() = 0;

    /// One reliable RPC on the controller's channel, `field` of its class cache (GameServer::send_controller_rpc): the placement
    /// preview (ClientSpawnDeployableActor, 286) and its clean-up (ClientCleanUpClientDeployPreview, 136).
    virtual bool controller_rpc(ClientState& cs, const std::string& client_key, uint32_t field,
                                const aoc::protocol::emit::BunchWriter& parameters) = 0;

    // ---- teleporting the wagon with its driver (docs/caravans.md M7.7d) ----

    /// Moves the character the connection plays to (x, y, z) in centimetres, facing `yaw_deg` when given, through the GM teleport every `!tp`
    /// and `!goto` uses (GameServer::teleport_player, EmberspringService::teleport_player): the character's next moves are answered with the
    /// correction that puts it there, and `ClientState::teleport` holds the conversation -- placed, held while the ground loads, let fall --
    /// until the client has taken it. Nothing when it was taken up; otherwise why not: the character has sent no movement for a while (a
    /// teleport answers its movement, and a rider on a vehicle sends none), it is not in the world yet, the place is outside it.
    virtual std::optional<std::string> teleport_player(const std::string& client_key, double x_cm, double y_cm, double z_cm,
                                                       std::optional<double> yaw_deg) = 0;

    /// Calls off the teleport `teleport_player` took up for the connection, because what it was for no longer stands (EmberspringService::cancel_teleport): the owner got on the wagon
    /// itself while its carry waited. Only a teleport the client has NOT taken yet -- still being placed -- is called off: the character is where it was, and the server's idea of
    /// where it is, which the teleport overwrote with its destination, goes back with it. A teleport the client took (held at the destination, let fall, guarded), a login's hold
    /// and none at all are left alone. True when one was called off.
    virtual bool cancel_teleport(const std::string& client_key) = 0;

    // ---- the crate store (docs/caravans.md M7.3) ----
    //
    // Sends of the player's pawn and the crate on its back, each one an existing GameServer function: the mule's saddle bags move the same crate the
    // same way (trading.inl) -- in the inventory save's transaction, with the bag's rows as its companion, as `move_crate` does with the vehicle's.

    /// An export section as a bunch of its own on the character's pawn channel (GameServer::send_export_bunch): the class of the crate container, which
    /// the client has to know before the block that creates one names it.
    virtual bool pawn_exports(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::BunchWriter& exports) = 0;

    /// One reliable RPC on the character's own pawn, `field` of the pawn's class cache (GameServer::send_pawn_rpc): ClientReceiveStoragePayload.
    virtual bool pawn_rpc(ClientState& cs, const std::string& client_key, uint32_t field,
                          const aoc::protocol::emit::BunchWriter& parameters) = 0;

    /// The object id of the pawn's OwnerInfo component (GameServer::owner_info_guid): the block that names the container as the active storage is
    /// addressed to it.
    virtual uint64_t owner_info(const std::string& client_key) = 0;

    /// The container of the character's equipment, as the client holds it: the end of a crate's move that is the back
    /// ({pawn + kEquipmentStorage.index + 1, 0, 0}, as every 236 for a worn item names it).
    virtual aoc::protocol::emit::FIntrepidNetworkGUID equipment_container(const std::string& client_key) = 0;

    /// The crate on the character's back (equipment slot 53), the whole instance as stored; nothing when the back is free, the character has no stored
    /// inventory or it could not be read.
    virtual std::optional<aoc::items::ItemInstance> crate_on_back(const std::string& client_key) = 0;

    /// A crate moves between the character's back and the store of its vehicle `vehicle_guid`, in ONE transaction (CharacterPersistence::store_vehicle_crates_with_goods): a Load takes `crate` off the back
    /// (EquipmentService::remove_item), an Unload puts it on it (EquipmentService::place_equipped: the slot must be free and the id not owned), and the vehicle's crate rows become `next` as the COMPANION
    /// of that save -- so the crate is on the back or in the vehicle's rows at COMMIT, never in both and never in neither, and a wagon's crates survive a relog and a restart. Only after the commit do the
    /// follow-ups run (the equipment sync that lifts the crate's look and its slowness, the trader's sell offer), each guarded on its own. Nothing is told to the client. The character is the one the connection
    /// plays and the rows are found by the character and the vehicle's guid -- never by the connection's key. A transaction whose outcome is unknown is read again from the database ONCE, inside the sink's
    /// persistence, and the answer is what the database now holds: `done` says whether the move happened and `store` what the vehicle holds, which the caller adopts (docs/caravans-master.md C.7).
    virtual CrateMoved move_crate(ClientState& cs, const std::string& client_key, const std::string& vehicle_guid, CrateWay way, const CrateStore& next,
                                  const aoc::items::ItemInstance& crate) = 0;

    /// Tells the client what `change` did to its equipment: the 236 Remove or Add of slot 53, with `instigator` (GameServer::send_storage_change, no
    /// toast). False when it could not be told; the containers are then sent again with the next heartbeat.
    virtual bool announce_back_change(ClientState& cs, const std::string& client_key, const CrateBackChange& change,
                                      const std::string& instigator) = 0;

    /// Whether the stored vehicles of the character the connection `client_key` plays are READ and held (CharacterPersistence::vehicles_restored). A crate transaction whose outcome could not be read leaves them held as NOT
    /// read until the next login's restore (`CrateMoved::unresolved`, the reviewer review CR4b, finding A), and while they are not, no wagon's crate store is known: the persistence refuses every write to it, and the wagon's own copy
    /// may be what the database held BEFORE a move that committed -- so the wagon neither shows nor moves it. A sink with no database always knows.
    virtual bool vehicles_known(const std::string& client_key) = 0;
    /// The same gate asked by the CHARACTER's guid, which is how the persistence keeps it and nothing re-reads it at a logout: false while the character's vehicles are held as not read, whether or not it is connected.
    /// A character the server has not read at all in this process -- an owner whose wagon stood at the start and who has not logged in since -- is not held as not read: the wagon's copy of its store was read with
    /// the rows. A sink with no database always knows.
    virtual bool vehicles_known_of(const std::array<uint32_t, 4>& owner) = 0;

    // Automatic relic cargo delivery: the owner need not be connected. The
    // host resolves a destination from the wagon's position and commits the
    // exact cargo-to-node exchange. store is authoritative, including after
    // recovery; unresolved keeps every cargo move shut until a later read.
    // recover_only asks for that read without starting another exchange.
    virtual CaravanRelicDelivery deliver_relic_cargo(const std::array<uint32_t, 4>& owner,
                                            const StabledVehicle& vehicle,
                                            const std::array<double, 3>& at, bool recover_only) {
        (void)owner; (void)vehicle; (void)at; (void)recover_only;
        return {};
    }

    // ---- every wagon is a stored vehicle (docs/caravans.md M7.4 slices 4 and 5) ----
    //
    // A wagon -- the 118 s birth's, a restart's, a GM's `!caravan` -- stays in the world across a relog and a restart (docs/caravans-master.md C.8): its row is stored when it is made, where it
    // stands is saved at every settled change, and a GM's `!caravan clear` deletes it. All three default to a sink with no database, which stores nothing and says it did.

    /// The vehicle of a wagon a GM has just asked for, STORED for the character the connection `owner_key` plays -- its row, its six parts and where it stands, in ONE transaction
    /// (CharacterPersistence::add_active_vehicle) -- before the wagon stands: a wagon in memory that is not in the database is lost at a restart, and there is none (docs/caravans.md M7.4
    /// slice 5). `vehicle` is Active and carries its place (`parked`). False when it could not be stored -- the character's vehicles were not read this session, the database refuses --: the wagon
    /// is then not made. Its store is empty at birth (the crates are written by `move_crate` and by Pack Crates).
    virtual bool store_vehicle(const std::string& owner_key, const StabledVehicle& vehicle) {
        (void)owner_key;
        (void)vehicle;
        return true;
    }
    /// Returns an offline owner's caravan to its original storage without delivery rewards; cargo and parts remain stored.
    virtual CommitOutcome restable_after_logout(const std::array<uint32_t, 4>& owner, const std::string& vehicle_guid,
                                                uint64_t home_node) {
        (void)owner; (void)vehicle_guid; (void)home_node;
        return {};
    }
    /// Where the wagon of the stored vehicle `vehicle_guid` stands and its mode, saved (CharacterPersistence::park_vehicle). False when it could not be: the wagon stands where it is, and the
    /// next change tries again.
    virtual bool save_parked(const std::string& vehicle_guid, const ParkedAt& at) {
        (void)vehicle_guid;
        (void)at;
        return true;
    }
    /// What became of the deletion of a stored vehicle's row.
    enum class RowDeletion { Deleted, Gone, Failed };
    /// The stored vehicle `vehicle_guid` is taken away for good (CharacterPersistence::delete_vehicle): its row, its parts and its crates. `Deleted` when the row went; `Gone` when no row had the guid -- it was gone already,
    /// and the wagon may go --; `Failed` when the database REFUSED (an exception): the row may still be there, and the wagon is the only live object that can try the deletion again (CaravanService::clear keeps it).
    virtual RowDeletion delete_vehicle(const std::string& vehicle_guid) {
        (void)vehicle_guid;
        return RowDeletion::Deleted;
    }

    // ---- the caravan event (docs/caravans-event-offer.md; THE EVENT in the header above) ----

    /// The component that keeps the wagons' events, which the service starts them on and ends them on; null: no wagon has an event and none is opened with one. The instance is the sink owner's (GameServer, as its
    /// other components), handed in and never global, so that two services in two processes never share an event.
    virtual CaravanEvent* events() = 0;

    // ---- a killed wagon (THE DEATH in the header; docs/caravans-kill.md) ----

    /// The crates of the killed wagon of the stored vehicle `vehicle_guid` -- the character `owner`'s, connected or not -- are laid on the ground round `at` (cm) and its row becomes Destroyed with them gone, in ONE
    /// transaction (WagonCargoDrop::drop, whose answer this is; GameServer::drop_wagon_cargo). `aboard` is the wagon's store. Wants the server's client lock, as every call of the service does.
    virtual WagonCargoDrop::Result drop_wagon_cargo(const std::array<uint32_t, 4>& owner, const std::string& owner_name, const std::string& vehicle_guid, const CrateStore& aboard,
                                                    const std::array<double, 3>& at, double facing_deg) = 0;
    /// The wagon of `vehicle_guid` goes some other way (cleared, torn down) while its drop is undecided (WagonCargoDrop::forget): the list of the crates that try laid is let go of, and the crates stay where they lie.
    virtual void forget_wagon_cargo(const std::string& vehicle_guid) = 0;

    // ---- a wagon's body in the combat world (CaravanDamage::body; THE DEATH in the header; docs/caravans-kill.md, docs/caravans.md "Hitting the wagon") ----

    /// The wagon stands: its body is registered in the combat world -- `NpcCombatWorld::add(body.placement, body.actor)`, then `bind(body.actor, body.stats_guid, body.combat_guid, body.floating_text_guid,
    /// body.capsule_guid, body.server_id, body.randomizer, 0, body.ability_guid)`, the four zero guids and no channel, which is per VIEW for a wagon -- so that the server's strike roads land on it. The service says
    /// when; the sink owns the world.
    virtual void body_stood(const WagonBody& body) = 0;
    /// The wagon's place changed (a drive, a teleport, the end of a conversion, the Unstuck): the body stands where the wagon does, in cm.
    virtual void body_moved(uint64_t actor, double x_cm, double y_cm, double z_cm) = 0;
    /// The wagon is gone, or is nobody's to hit any more (taken down, closed, turned in): its body leaves the combat world.
    virtual void body_gone(uint64_t actor) = 0;
    /// Rebuild an existing viewer's client-side join choices after the wagon gains its quest. False retries next tick.
    virtual bool refresh_event_offer(const std::string& /*client_key*/) { return true; }

    /// Installed caravan utility part (`Caravan_Utility_*` in design/weapon-attack-abilities.json) resolved by name.
    struct UtilityAbilitySpec {
        uint64_t ability_id = 0;
        std::string ability_name;
        float cooldown_seconds = 1.0f;
        float mana_cost = 50.0f;
    };
    virtual std::optional<UtilityAbilitySpec> utility_ability_for_part(uint64_t /*item_def_id*/) { return std::nullopt; }
    /// Scales incoming strike damage on the wagon body in NpcCombatWorld (0.5 while Caravan_ActiveMitigation stands).
    virtual void body_damage_mult(uint64_t /*actor*/, double /*mult*/) {}
    virtual void caravan_utility_heal_pulse(const std::string& /*driver_key*/, const std::array<double, 3>& /*wagon_at*/,
                                            double /*radius_cm*/) {}
    virtual void caravan_utility_repulsor_blast(const std::string& /*driver_key*/, const std::array<double, 3>& /*wagon_at*/,
                                                double /*radius_cm*/) {}
    virtual void caravan_utility_trample_pulse(const std::string& /*driver_key*/, const std::array<double, 3>& /*wagon_at*/,
                                               double /*yaw_deg*/, double /*half_x_cm*/, double /*half_y_cm*/) {}
};

class CaravanService : private ICaravanDamageSink {
public:
    /// How far ahead of the player a GM's wagon stands: as far as GameServer::summon_mount puts a mount, its `kSummonDistanceCm` (src/features/inventory/net/game_server_inventory.cpp;
    /// retail's Raptor stood 637 cm out and a Ram 596). test_caravan_wire_shared holds the two numbers together.
    static constexpr double kAheadCm = 620.0;
    static constexpr double kRestHeightCm = aoc::protocol::emit::CaravanUnstuckCodec::kRestHeightCm;
    // The wagon's reach for its cargo: ICD_CaravanVehicle (CacheDB table 155, 0x5429e89626720000) has InteractRadius 400 and InteractTolerance 500.
    // The client prompts inside the radius; the server, like retail's CanPlayerInteract (protocol notes, the distance row),
    // takes the F, and each crate move, from as far as the radius plus the tolerance, as every other ICD here does (docs/trading.md "Reach").
    static constexpr double kCargoInteractRadiusCm = 400.0;
    static constexpr double kCargoInteractToleranceCm = 500.0;
    static constexpr double kCargoReachCm = kCargoInteractRadiusCm + kCargoInteractToleranceCm;
    /// How often a place the database refused to save is tried again while the wagon idles, in seconds (`Wagon::unsaved`).
    static constexpr double kSaveRetrySeconds = 5.0;
    /// How often a driven wagon's movement goes to every other connection that has it open, in ms: retail's 7 + 31 updates of
    /// the simulated proxy, 50 of them with a median gap of 67 ms (L__Wagon_Mount_as_Driver from pkt377, docs/caravans-driving.md 6.5).
    static constexpr int kRelayStepMs = 67;
    /// How many updates in a row carry a changed handle 67, so that one lost unreliable update does not leave an observer's wagon
    /// without legs (RemotePlayers::kInputRepeats, the same rule for a player's body).
    static constexpr uint8_t kRelayInputRepeats = RemotePlayers::kInputRepeats;

    /// `collect_sink` is the sink of the Collect Cargo component (CaravanCollect): the ground the crates lie on, the transaction that stores one, and the sends of the list and the Add. `turn_in_sink` is the Turn In component's
    /// (CaravanTurnIn): the nodes, the transaction that stables the vehicle and the Caravan Master's containers.
    CaravanService(ICaravanSink& sink, ICaravanCollectSink& collect_sink, ICaravanTurnInSink& turn_in_sink) : sink_(sink), collect_(collect_sink), turn_in_(sink, turn_in_sink) {}
    // CaravanDamage holds this service as its sink (`damage_{*this}`): a copy or a move would leave it pointing at the old one.
    CaravanService(const CaravanService&) = delete;
    CaravanService& operator=(const CaravanService&) = delete;

    /// Where a GM's wagon stands: `kAheadCm` in front of `from` -- facing `facing_deg`, a yaw that turns right as it
    /// grows, so +Y is to the right of +X -- at the player's own height, which is what the three retail wagons stand
    /// at to within the capsule (they stand 96 to 99 cm above their deployable, caravans-actor.md 2.3).
    static CharacterPosition ahead_of(const CharacterPosition& from, double facing_deg);

    struct Spawned {
        aoc::protocol::emit::FIntrepidNetworkGUID actor;
        std::string error;   // empty when the wagon stands; otherwise why it could not be put there
        bool ok() const { return error.empty(); }
    };

    /// Puts a Basic caravan at (x, y, z) in centimetres, the property of the character `owner_key` plays, and opens
    /// it to every connection over the next ticks. The vehicle is minted as a purchase mints one (`VehicleMint`: its own guid, then its six parts) and STORED before the wagon stands --
    /// its row, its parts and where it stands, in ONE transaction (ICaravanSink::store_vehicle): a GM's wagon is as real as a bought one, saved where it stands at every settled change and
    /// back after a restart, and there is no wagon that is in memory and not in the database. Nothing stands, and the error says why, when the owner is not in
    /// the world, the sink has no NetGUID block or no guid to give, the wagon is one the wire cannot say (a
    /// position outside the world, a name that is not ASCII: CaravanOpenCodec refuses it) -- nothing is stored for it -- or the row cannot be stored (the character's vehicles were not read
    /// this session, the database refuses). The open is built once
    /// here, for the viewer it is largest for -- another player's, on a connection that knows no wagon class -- so
    /// that a refusal fails the command and never a tick.
    Spawned spawn(const std::string& owner_key, double x_cm, double y_cm, double z_cm, double yaw_deg = 0.0);

    /// A wagon to stand from a record: the 118 s birth of a placed deployable, and a restart's restore of a vehicle that was Active.
    struct Standing {
        /// The vehicle, state Active: its guid is the wagon's own CharacterGuid (the one the 235 lists and OwnerInfo names), its six parts are the ones the open carries -- the SAME guids and
        /// creation second the purchase minted --, its node the one it was stabled at (a real node, where a GM's wagon has none) and its crate store the record's.
        StabledVehicle vehicle;
        /// Whose it is: the character's CharacterGuid and name (the nameplate), and the connection that placed it -- empty when no connection did (a restart): `owned_by` then finds the
        /// owner by the character any connection plays, as it does for every wagon.
        std::array<uint32_t, 4> owner_guid{};
        std::string owner_name;
        std::string owner_key;
        /// Where it stands and which way it faces, centimetres and degrees, and its mode: a wagon on the ground or, for a raft that stayed a raft across a restart, in the water.
        double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
        aoc::protocol::emit::VehicleMode mode = aoc::protocol::emit::VehicleMode::Ground;
    };

    /// Stands the wagon of a stored vehicle at its place and opens it to every connection over the next ticks, exactly as `spawn` does a GM's -- one open builder, built from the record: its
    /// guid, parts, template, type, owner and place. Idempotent per vehicle: a vehicle whose wagon stands already answers with that wagon and stands none (a birth that is asked for again until
    /// its row is stored must not make two). Its row exists already (the birth wrote it, a restart read it): where the wagon stands is saved at every settled change (`save_parked`) and `clear` deletes
    /// the row. Nothing stands, and the error says why, when the sink has no NetGUID block, the guid is none, the owner has no guid or name the wire can say, or the place is outside the world.
    Spawned stand(const Standing& standing);

    /// Stands every vehicle of `vehicles` that is Active with a parked place -- a restart's restore -- and says how many stood. A vehicle that cannot stand is left out and logged.
    size_t restore(const std::vector<WorldVehicle>& vehicles);

    /// The key a wagon's event is kept under in CaravanEvent (its `wagon`): the wagon's actor id, in decimal. One place says it, for the service, the tests and whatever looks the wagon up from an event.
    static std::string event_key(uint64_t actor) { return std::to_string(actor); }

    /// Whether the wagon of the stored vehicle `vehicle_guid` stands.
    bool stands(const std::string& vehicle_guid) const;

    /// Retires the wagons of the character `owner_key` plays -- or that connection spawned, when it plays none any
    /// more: each connection that has one open is sent its close over the next ticks. The wagon's row is deleted FIRST (ICaravanSink::delete_vehicle): a deletion the database refuses keeps the wagon standing, with its
    /// driver, and the log says so -- it is the only live object that can try again --, while a row that was not there is gone already and the wagon goes. Returns how many were taken down.
    /// The crates a wagon holds go with it, and the log says which: the back holds one crate at most, so there is nowhere to return three to, and a
    /// wagon that is gone is no store. A crate window open on it is closed on the client (RequestVehicleInventoryClose, retail's own for a deleted
    /// caravan).
    size_t clear(const std::string& owner_key);

    /// The wagon of the stored vehicle `vehicle_guid` -- the character `owner`'s, the four words of its CharacterGuid -- is taken down because its vehicle has been DELETED: "I would like to
    /// delete any active or deploying vehicles" (docs/caravans.md M7.4 slice 5 part 1, AR_ResetCaravans), whose transaction deleted the row, the parts and the crates already, so that nothing
    /// here saves or deletes a row. Taken down as `clear` takes a wagon down -- the rider put on foot, a driver a teleport got off not put back, the crate window closed, the crates in its
    /// store gone with it (the log lists them), the views closed over the next ticks, the block given back once nobody has a view -- and found by the vehicle and the character whichever
    /// connection spawned it. And its owner's client is told what retail's own delete tells it (L__Delete_Caravans pkt260, A__DELETE pkt376): the 370 RequestVehicleInventoryClose, the pawn's
    /// OwnerInfo with its active-storage handles (75-80) zeroed -- when it names this wagon's container -- and the container DESTROYed under the NetGUID it was created with, to every connection
    /// that was sent the container (one that never opened the wagon's window has none to destroy). True when a wagon of that character stood for that vehicle.
    bool take_down(const std::string& vehicle_guid, const std::array<uint32_t, 4>& owner);

    /// What `reopen` did: how many of the connection's wagons it closed, or why it closed none.
    struct Reopened {
        size_t closed = 0;
        std::string refused;
    };
    /// `!caravan reopen`, a diagnostic and a way out from the live round of 2026-10-04, when one wagon that was opened to a client still loading its world answered no F and no G for the whole session while
    /// a wagon opened afterwards answered at once: every wagon this connection has open and whole is closed on it, and opens again over the next ticks on a channel of its own, as if the client had come into
    /// reach of it just now. Nothing else changes -- the wagons, their rows, their crates and the containers on the pawn stay. Refused, nothing closed, while the character drives a wagon or has a crate
    /// window open: those hold the wagon's channel. An open still going out is left to finish.
    Reopened reopen(ClientState& cs, const std::string& client_key);

    /// How many wagons stand. (The tests' view: no production code calls it.)
    size_t standing() const { return wagons_.size(); }

    using TimePoint = std::chrono::steady_clock::time_point;

    /// Uses the boat logout setting supplied by the host. Zero expires at the next tick; unset keeps legacy recording sinks unchanged.
    void set_logout_despawn_delay(std::chrono::milliseconds delay);
    /// Arms every caravan belonging to this departing character, while the connection still identifies its owner.
    void owner_logged_out(const std::string& client_key, TimePoint now = std::chrono::steady_clock::now());

    /// Every call: counts the wagons under construction down, on a step of their own -- the construction's countdown is sent every
    /// ~67 ms (CaravanConversionCodec::kCountdownStepMs) and the world objects' cadence below is 500 ms by default, so a conversion
    /// is not slowed to it -- and ends the ones whose 15 s are up; works the carries (a driver a teleport of its wagon got off, asked for and
    /// waited on; once the teleport has landed it the wagon is moved and the driver put back on), ends the speed boosts whose 15 s are up and works the
    /// Unstuck's casts, previews and landings (`step_unstucks`), on every call as well.
    /// Then, on the world objects' cadence (`tick_ms`): catches every whole view up with the boost, ends the rides
    /// whose driver is gone, closes what `clear` took down and what a viewer has left behind, pushes an open still in flight, then
    /// opens up to `opens_per_tick` wagons newly in reach per connection. `radius_cm` is the open radius (GameServer's
    /// world_object_radius_cm_). `now` is the clock the conversions run on, a parameter so that a test can run fifteen seconds in
    /// one call.
    void tick(::ClientTable& clients, double radius_cm, int tick_ms, int opens_per_tick, TimePoint now = std::chrono::steady_clock::now());

    // ---- the death (THE DEATH in the header; docs/caravans-kill.md section 7) ----------------------------------------------------

    /// The wagon `actor`'s Health is `health` now (the combat world's body after a strike), at `now`: CaravanDamage decides what it is -- a wound, the first of a fight, the death -- and calls back (`health_changed`, `killed`).
    /// A wagon that does not stand, and one that is being turned in for good (a fading one is forgotten by CaravanDamage; one whose turn-in's outcome could not be read may be Stabled in the database already), takes no hit: Unknown,
    /// the second with a line in the log. GameServer's strike roads call it after a strike (`GameServer::wagon_struck`). Everything it starts goes on in `tick`.
    CaravanDamage::HitOutcome hit(uint64_t actor, float health, TimePoint now = std::chrono::steady_clock::now());
    /// What CaravanDamage holds of the wagon `actor`: its phase, Health, combat and the times. (The tests' view: no production code calls it.)
    std::optional<CaravanDamage::State> damage_of(uint64_t actor) const { return damage_.of_wagon(event_key(actor)); }
    /// Whether `actor` is one of this service's wagons -- standing, dead or fading -- which is what its body in the combat world is the key of: the server's combat roads ask it of an NPC actor.
    bool is_wagon(uint64_t actor) const { return wagons_.count(actor) != 0; }
    /// Resolves either a live wagon's actor GUID or its `TrailerTargetCollision` subobject GUID (`ECC_Targeting = ECR_Block`,
    /// sent by `ServerSetActiveTarget` when a player clicks the caravan) to the wagon's actor GUID (#1157).
    std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> wagon_for_target(
        const aoc::protocol::emit::FIntrepidNetworkGUID& target) const;
    /// Live heading (`params.yaw_deg`) of a standing or dead wagon, so directional checks and `TrailerTargetCollision`
    /// box rotation (`npc_facing`, `target_volume_contains`) follow the wagon as it turns (#1157).
    std::optional<double> wagon_yaw_deg(uint64_t actor) const;
    /// Whether `actor` is a wagon of this service that is not dead: false for a wreck, and for an actor that is no wagon. What a road that struck the wagon asks after `hit` to tell a wagon that died of the blow from one that took
    /// none (a wagon whose turn-in's outcome is not known takes no hit) -- `GameServer::wagon_stands`, the GM's creature.kill.
    bool alive(uint64_t actor) const;
    /// The wagon's side of the question "who may hit it", for `GameServer::pair_permissions` (CaravanDamage::side: the open's own alignments with their instances); nothing when `actor` is no wagon of this service.
    /// A dead or fading wagon has its side too: asked about a wagon, the answer is never the default for a creature with no definition, which is Harm to everyone. A wagon whose alignments cannot be written
    /// (a loaded wagon with no quest, which `end_event` never leaves) answers a side with none, which permits nothing.
    std::optional<aoc::world::RelationshipSide> wagon_side(uint64_t actor) const;
    /// Death tick to its second actor block: A pkt432 to pkt433's `wagon_actor_second` is 30.0 ms and L's 31.0 ms (docs/caravans-kill.md 4.2, row 1).
    static constexpr int kSecondBlockMs = 30;

    // ---- driving (docs/caravans.md M7.2) -----------------------------------------------------------------------------

    /// Where a wagon stands and which way it faces: the place it was spawned at, or the one its last drive left it in.
    struct Pose {
        std::array<double, 3> location{};
        double yaw_deg = 0;
    };
    /// The wagon's place by its actor. (The tests' view: production asks `driven_pose`.)
    std::optional<Pose> pose(uint64_t actor) const;

    /// Where the wagon the connection drives stands and which way it faces; nothing when it drives none. While it sits on the wagon the
    /// player's own pawn sends no moves, so the place the server last had of it is where it got on, and the wagon's is the one to go by
    /// (the place `!caravan tp` goes ahead of).
    std::optional<Pose> driven_pose(const std::string& client_key) const;

    /// The connection that drives the wagon, or empty. (The tests' view: no production code calls it.)
    std::string driver_of(uint64_t actor) const;

    /// A ServerInteractWithInteractableComponent (the player pawn's field 78) naming `interactable`, with the ZoneID the
    /// press carried (none written is 0). True when `interactable` is a wagon's InteractableComponent (the actor's id + 18,
    /// with its server id and randomizer), whatever came of the press; false leaves it to whoever else may own it.
    ///
    /// Every press of a wagon is logged with its zone -- `[Caravan] <name> presses zone N on wagon actor=0x...` -- since which
    /// of F and G is the crate store and which the ride is not known (caravans-driving.md section 2: retail's zone 0 opens
    /// the cargo window, 2 mounts). Zone 2 by the wagon's owner, the wagon not ridden and the owner not on a mount or at
    /// another wagon: the owner gets on. Zone 0 by the wagon's owner, alive, the wagon not ridden and its view open: the crate window opens
    /// (CaravanCargo::open, M7.3). Anyone else's press, or a ridden wagon's, is refused with a line in the log and nothing sent. So is every press
    /// of a wagon under construction, in whatever zone: its ride input is shut, and the crate store's input offers Caravan_Conversion_Cancel, which
    /// is not built.
    bool interact(ClientState& cs, const std::string& client_key,
                  const aoc::protocol::emit::FIntrepidNetworkGUID& interactable, std::optional<uint16_t> zone_id);

    // ---- the crate store (docs/caravans.md M7.3 "as built"; docs/caravans-rpcs.md 3.4) ---------------------------------------------------------------

    /// A ServerRequestStorageEvent (808) of the connection `client_key`, decoded by ItemStorageEventCodec. True when the event names the container of a
    /// wagon -- as its source or one of its targets -- whatever came of it: it is then answered here, the crate moved or the request echoed with
    /// the reason, and is not the player's own storage's to answer. False leaves it to the player's own containers, which this does not touch.
    /// Refused, each with its EItemStorageErrors status and a line in the log: a connection that is not the wagon's owner (AccessDenied), a
    /// character that is dead (Failed), a window that is not open for this wagon on this connection (InvalidContainer) and every move the
    /// rules of CaravanCargo::move refuse.
    bool storage_event(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::ItemStorageEventWire& event);

    /// A ServerRequestStorageData (the pawn's 177) naming `storage`: when it is the container of a wagon its owner's window has created on its pawn,
    /// the answer is the container's whole contents (the pawn's 108) and this is true; false leaves it to the player's own containers.
    bool storage_requested(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& storage);

    /// A ServerCloseCaravansary (438): the crate window this connection has open is closed -- or the list of the crates near its wagon that Collect Cargo opened (CaravanCollect::close_list), which the client closes
    /// the same way. True when it had one, which this answers; false when it had none, and the 438 is the Caravan Master's or the warehouse's, which this server does not build.
    bool close_cargo(ClientState& cs, const std::string& client_key);

    /// A ServerTryAddNearbyCrateToActiveVehicleStorage (the controller's 990) of the connection `client_key`, naming a crate by its CrateGuid: the pick of one crate of the list Collect Cargo sent. Always true -- every 990 is
    /// this service's: the one a connection that drives no wagon sends is refused with a line in the log and nothing changes. The wagon is the one the connection drives; CaravanCollect::pick_up decides the rest and
    /// does it: one transaction, the ground letting go after the commit, the wagon's copy of its store adopting the persisted one, the Add with its toast.
    bool collect_crate(const std::string& client_key, const std::array<uint32_t, 4>& crate_guid);

    /// The crate container of the wagon `actor` is known to `client_key`'s pawn and named as its active storage, made so when no F window has (CaravanCargo::announce_container): what CaravanCollect needs before the Add
    /// of a crate names the container. False when there is no such wagon or connection, or the container could not be made.
    bool cargo_container_ready(const std::string& client_key, uint64_t actor);

    /// A stabled vehicle's crate container is created on `client_key`'s pawn for the character whose FGuid is `owner` (CaravanCargo::create_container): what the Caravan Master's purchase and a turn-in need. False when the connection is
    /// gone, the block cannot be written, the class could not be exported or the pawn could not be sent it.
    bool create_container(const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& container, const std::array<uint32_t, 4>& owner);

    /// The client's 507 ServerFetchDeployedVehicles (the controller's field 507, no parameters), which it sends after the F window of a wagon: answered with the 235
    /// ClientReceiveStabledVehiclesFromFetch, whose entries are the character's ACTIVE wagons -- one vehicle in state Active (3), type Caravan, its `caravan_guid`, its six base
    /// parts as the open carried them and the node a GM's wagon has (`CaravanCargo::kGmWagonNode`), with `bHasActive` set -- and, for a connection whose character has no wagon, the
    /// Caravan Master's empty list (two bits). The list is `CaravanMaster::vehicle_list`, the one writer of every 235. The character the connection plays decides, and a connection
    /// that plays none has no wagons; a raft and a wagon under construction are the same vehicle, listed alike. Retail answers the 507 ~120 ms after it came, with nothing else
    /// between the F and the first 808 (L__Equip_Crate_onto_Wagon pkt57/64); the window of the client's `UDeployedVehicleStorageMenu` takes the list in its
    /// `HandleReceiveStabledVehiclesAtNode` and is the first suspect when the window draws and takes no crate. Always true: the 507 is this service's.
    bool fetch_deployed_vehicles(ClientState& cs, const std::string& client_key);

    /// The stored vehicles of the character `owner` -- the four words of its CharacterGuid -- were READ (CharacterPersistence::restore, at its login) and are `vehicles`: the crate store of each wagon of that character's becomes what
    /// the list holds for its vehicle (the reviewer review CR4b, finding A). A wagon outlives its owner's session -- it stands in the world across a relog -- and its copy of the store follows the persistence's moves only while the
    /// owner plays: a crate transaction whose outcome could not be read left the copy as it was BEFORE a move that may have committed, and held the persistence's list as not read; without this the next login reopens the
    /// persistence's gate and the wagon goes on moving crates from the old copy -- a crate unloaded a second time after it was sold, or a load into a store that looks empty and deletes the rows of the crate already there. The ONE
    /// place that brings a copy to the list, called from the one place that reads it (GameServer::seat_character); a wagon whose vehicle the list does not hold has no row any more -- every wagon is a stored vehicle -- and is taken
    /// down (`take_down`), logged: a reset or a `!caravan clear` that committed and whose outcome could not be read left it standing (the review of the caravans, 2026-10-05, C1).
    void vehicles_read(const std::array<uint32_t, 4>& owner, const std::vector<StabledVehicle>& vehicles);

    /// What a wagon holds, for `!caravan crates`.
    struct Crates {
        uint64_t actor = 0;
        aoc::protocol::emit::VehicleMode mode = aoc::protocol::emit::VehicleMode::Ground;
        CrateStore store;
    };

    /// The stores of the wagons of the character `owner_key` plays -- or that connection spawned, when it plays none any more, as `clear` finds
    /// them -- in the order of the wagons' actor ids.
    std::vector<Crates> crates_of(const std::string& owner_key) const;

    /// What `!caravan status` says of each wagon of the character `client_key` plays, one line each, in the order of the wagons' actor ids: where it stands, and how it lies to the player -- the distance, the
    /// height, how far AHEAD of the player's facing and how far to the side of that line it lies, which is what the game aims F and G with (it sweeps a thin line out from the character along its facing, not from
    /// the camera: docs/caravans-master.md A.11, the live round of 2026-10-04 in which one wagon answered neither key) --, whether its open is whole on this connection, and what the wagon is doing. A first line says
    /// where the player stands and faces as the server last had it. Nothing is sent and nothing changes; no wagon: no line.
    std::vector<std::string> status_lines(const ClientState& cs, const std::string& client_key) const;

    /// Whether the connection drives a wagon whose channel on it is `channel`: the question that decides whose moves on
    /// that channel are read and whose RPCs are looked at. (It is not asked of a channel from the mount ring or the
    /// pawn's.)
    bool drives(const std::string& client_key, uint32_t channel) const;

    /// Whether the connection is seated on a wagon at all, whichever its channel: the question GameServer's `ride_mount` asks before it boards the same player's summoned mount (the
    /// wagon's own boarding refuses the opposite order, `why_not_ride`: "it is on a mount"). A driver a teleport got off and is to put back on is on none.
    bool drives_a_wagon(const std::string& client_key) const;

    /// Top move speed (cm/s) of the wagon `client_key` drives, boosted, so the anticheat gate honours upgraded wheels/beasts and road contact.
    double max_move_speed(const std::string& client_key) const;

    /// A standing wagon or raft whose mesh component (`TrailerMesh` or `CharacterMesh0`) a walker or mount names as its movement base.
    struct DeckWagon {
        uint64_t actor = 0;
        aoc::protocol::emit::VehicleMode mode = aoc::protocol::emit::VehicleMode::Ground;
        std::array<double, 3> where{};
        double yaw_deg = 0;
        double below_root_cm = 0;
        bool character_mesh = false;
    };
    std::optional<DeckWagon> deck_wagon_of(uint64_t object, uint32_t server, uint32_t randomizer) const;
    std::optional<DeckWagon> deck_wagon_of(const aoc::wire::PackedCharacterMove& move) const;
    std::optional<DeckWagon> deck_wagon_of_actor(uint64_t actor, bool character_mesh) const;
    bool wagon_part_known_to(const ClientState& viewer, const DeckWagon& deck) const;
    void ensure_character_mesh_exported(uint64_t actor);

    /// A move the driver's client sent on the wagon's channel: the wagon is where the move says and faces where its input
    /// has turned it (CaravanDrive), and every second move is answered, naming the newest, as the retail server answers a
    /// driver (about one ack per two moves, caravans-driving.md 6.3; MountMoveAckCodec's block, which is retail's). The
    /// answer is what lets the client let go of the moves it keeps until then (96 is its limit). A move at a position
    /// outside the world is answered and not followed. `accept_movement` is false for an older/duplicate native packet:
    /// its timestamp still gets the usual answer, without changing the pose or the drive's input/clock.
    void drove(ClientState& cs, const std::string& client_key, uint32_t channel,
               const aoc::wire::PackedCharacterMove& move, bool accept_movement = true);

    /// The driver gets off (ServerDismountInteraction, or the dismount ability's trigger that follows it): control back to
    /// its own pawn, the camera, the controller on the pawn again, the wagon handed back with nobody on it, its ride input
    /// open to its owner, the rider put down at the point the wagon puts it (CaravanRideCodec::kDetachOffset turned by the
    /// wagon's yaw), and the wagon left standing where it was driven to, facing where it was turned to. True when it was
    /// driving one; a second call, as the trigger that follows a 471 is, finds nothing and does nothing.
    bool dismount(ClientState& cs, const std::string& client_key, const std::string& why);

    /// The connection is gone (or starts again): whatever it drove is nobody's to drive again, standing where it was left, and whatever a
    /// teleport was to put it back on is let go of. Nothing is sent to it -- the client that would have to be told is not there.
    void forget_connection(const std::string& client_key);

    // ---- converting (docs/caravans.md M7.7 "as built"; docs/caravans-rpcs.md 3.7) -------------------------------------------

    /// What a wagon is: Vehicle_Ground until a conversion starts, Vehicle_Construction while one runs, Vehicle_Water once a
    /// raft; empty for an actor that is no wagon. (The tests' view: no production code calls it.)
    std::optional<aoc::protocol::emit::VehicleMode> mode(uint64_t actor) const;

    /// A ServerTriggerAbility on `component`, the object the block was addressed to, naming `record`, from the connection
    /// `client_key` on `channel` (the dispatch has read the block's header: aoc::net::rpc::read_component_call). True when `component` is
    /// the AbilityComponent of the wagon that connection drives, whatever came of the trigger -- an ability that is not one of the wagon's six is logged by name and nothing is sent -- and false leaves the block to whoever else
    /// may own it.
    ///
    /// Vehicle_TurnIn by the driver (M7.6, `start_turn_in`): refused, with the reason in the log and a callout, or accepted -- the 282 to the driver and bIsTurningIn and the Busy inputs to every view -- and the countdown runs on
    /// the service's tick; a second press while it runs is ignored. While a turn-in is pending, or the wagon fades after it, every other ability of the wagon is refused.
    ///
    /// Caravan_CollectCargo by the driver (M7.3, `CaravanCollect::trigger`) is answered with the list of the crates that lie near the wagon (the 234: the wagon's own record and the crates, nearest first) and the
    /// ability's `Cooldowns` entry -- 3 s -- on the wagon's AbilityComponent, which also refuses a second press while it runs. Refused, with the reason in the log and nothing sent: a wagon that is not the
    /// character's, one under construction, an Unstuck in progress, the cooldown. A raft is the same.
    ///
    /// Caravan_SpeedBoost by the driver raises the wagon's speeds for 15 s from `now` (`start_boost`): it is answered with the ability's
    /// `Cooldowns` entry -- 1 s, a new one per boost, reliably, taken out after its second (#1698) -- on the wagon's AbilityComponent and the change of the two stat arrays (CaravanBoostCodec), the public one to every
    /// connection that has the wagon open and the owner-only one to the driver; a second one while it runs starts the 15 s again. It costs 50 Mana
    /// of the wagon's public Mana (a GM's wagon holds 50, `spawn`): deducted at the trigger and sent with the speeds, and a trigger the wagon cannot
    /// pay is refused with nothing sent. It is the same on a raft, whose water speed is the one raised.
    ///
    /// Caravan_ConvertToRaft by the driver of a wagon, or Caravan_ConvertToGround by the driver of a raft, is answered with the
    /// placement preview (ClientSpawnDeployableActor: the deployable's record, its yaw the vehicle's heading plus the record's own
    /// YawOffset -- 0 to a raft, 180 to a wagon -- and 1000 cm along that yaw from the vehicle, at its height) and the ability's
    /// `Cooldowns` entry -- 5 s -- on the wagon's AbilityComponent. The preview is remembered
    /// until the player places it, or gets off; a second trigger while one is pending shows it again, so that a preview the client
    /// cancelled can be asked for. A trigger in the wrong mode, or by a connection that does not drive the wagon, is refused with a
    /// line in the log and nothing sent.
    ///
    /// Caravan_Unstuck by the driver of a wagon starts the cast (M7.7b, `start_unstuck`): the montage's export and the use's confirmation now, and at `now` + 15 s
    /// the preview, the cooldown and the jump (`tick`). `client_instance_id` is the trigger's ClientInstanceId, which the confirmation echoes (0 when the client left
    /// it at its default, aoc::net::rpc::read_triggered_instance). Refused, each with its reason in the log and nothing sent: a wagon under construction, a raft
    /// (its placement is in no capture), a cast already running or a preview still up, a cooldown with time left, a character in combat.
    bool ability(ClientState& cs, const std::string& client_key, uint32_t channel, uint64_t component, uint64_t record,
                 TimePoint now = std::chrono::steady_clock::now(), int32_t client_instance_id = 0);

    /// A ServerRequestBranchVerification (field 27 of the wagon's AbilityComponent, `CaravanUnstuckCodec::kServerRequestBranchVerification`) from the connection
    /// `client_key` on `channel`: the client's montage has reached the branch of the Unstuck's cast, 14.99 s in on both protocol observations. True when `component` is
    /// the AbilityComponent of the wagon that connection drives, whatever came of it: it is LOGGED, with how long after the trigger it came, and decides nothing --
    /// the cast ends on the service's own clock, 15 s after the trigger (retail's preview came 47 ms after the client's request in the wagon's capture and 150 ms
    /// before it in the raft's, so neither is the other's cause). False leaves the block to whoever else may own it.
    bool branch_verified(const std::string& client_key, uint32_t channel, uint64_t component, TimePoint now = std::chrono::steady_clock::now());

    /// A ServerEndAbility (field 23 of the wagon's AbilityComponent) from the driver: cancels an active Unstuck cast or
    /// preview and suppresses the unknown-component warning on the wagon's AbilityComponent.
    bool ability_ended(ClientState& cs, const std::string& client_key, uint32_t channel, uint64_t component);

    /// A ServerCancelDeployFromItem (pawn 151) from the driver while an Unstuck or conversion preview is pending:
    /// cleans up the preview on both server and client. Returns true when this connection had a pending wagon preview.
    bool cancel_preview(ClientState& cs, const std::string& client_key);

    /// A ServerPlaceDeployable (controller 735) of the connection `client_key`, read by CaravanConversionCodec::read_place_deployable (nothing: it did not read to
    /// its last bit). True when the connection drives a wagon, whatever came of the placement; false leaves it to whoever else may own a 735 (the deployables
    /// of items, which are logged as not built).
    ///
    /// Refused, each with a line in the log and nothing moved: it did not read, no preview is up (no cast ended, or the preview lapsed or was put away), the cast has
    /// not ended, it names another deployable than the Unstuck's (record 0x5429e77d02260000, type 6), its TargetTransform is no number or lies outside the world,
    /// or it stands farther from the wagon than the record's placement cylinder and a little more (CaravanUnstuckCodec::kPlacementRadiusCm and
    /// kPlacementHeightCm: the server's copy of the capture's numbers, not the 735's own). A refusal leaves the preview pending.
    ///
    /// Accepted, the wagon is moved to the placed X and Y, facing the placed yaw: the driver is got off beside the OLD place (`end_ride`: the preview put away, the use
    /// ended, the ride's teardown with the wagon's relocation blocks in place of its hand-back), the wagon's own place becomes the floor TargetTransform names and
    /// CaravanUnstuckCodec::kRestHeightCm above it, every other connection that has it open is told it falls (movement mode 3), and `tick` sends the landing 64 ms later.
    bool unstuck_placed(ClientState& cs, const std::string& client_key, const std::optional<aoc::protocol::emit::DeployStateChange>& placement,
                        TimePoint now = std::chrono::steady_clock::now());

    /// What `reset_unstuck` did.
    struct UnstuckReset {
        size_t wagons = 0;    // the owner's wagons
        size_t cooling = 0;   // those whose cooldown was running and is cleared
    };

    /// `!caravan unstuck-reset`: clears the Unstuck's cooldown of the wagons of the character `owner_key` plays -- or that connection spawned, as `clear` finds them --
    /// so that a tester need not wait out its 600 s: the wagon may be cast again at once, and every connection that has the wagon open and plays its owner is sent
    /// the entry's removal from the wagon's Cooldowns. A cast that runs or a preview that is up is left as it is.
    UnstuckReset reset_unstuck(const std::string& owner_key, TimePoint now = std::chrono::steady_clock::now());

    /// A ServerHandleStateChangeFromDeployable of the connection `client_key`, read by CaravanConversionCodec::read_state_change (nothing:
    /// it did not read to its last bit). The player placed the preview of the wagon it drives: the conversion starts. Refused, each with
    /// a line in the log and nothing sent, when the connection drives no wagon, no preview is pending, the block did not read, it names
    /// another deployable than the preview's, its TargetTransform's rotation or translation is not a number, its translation lies outside
    /// the world or farther from the vehicle than the record's placement cylinder and a little more (CaravanConversionCodec::
    /// kToRaftPlacementRadiusCm, kToGroundPlacementRadiusCm, kPlacementSlackCm: the server's own numbers, not the 683's), or the launch
    /// would end outside the world.
    ///
    /// The wagon goes under construction: the preview is cleaned up, the driver is put on foot (the ride's teardown, with the wagon's
    /// construction blocks in place of its hand-back) and every other connection that has the wagon open is sent the same blocks. `tick`
    /// counts the construction down and ends it at `now` + 15 s with the vehicle where the rule of docs/caravans-rpcs.md 3.7 puts it:
    /// out from the DOCK -- TargetTransform's translation, where the player put the preview -- along the launch direction (TargetTransform's
    /// yaw, and 180 more to a wagon) by CaravanConversionCodec::kToRaftLaunchCm / kToGroundLaunchCm, facing that way, a raft at the sea level
    /// or 100 cm above the vehicle and a wagon at the vehicle's height -- the VEHICLE's, the server's pose of it (`drive.location()`), not the
    /// dock's z. The 683's DeployedTransform, LastLocation and YawOffset are logged and decide nothing.
    void deployed(ClientState& cs, const std::string& client_key,
                  const std::optional<aoc::protocol::emit::DeployStateChange>& change, TimePoint now = std::chrono::steady_clock::now());

    // ---- teleporting (docs/caravans.md M7.7d "as built") ------------------------------------------------------------------------------

    /// What `teleport` did, wagon by wagon.
    struct Teleported {
        size_t wagons = 0;                  // the owner's wagons: the ones moved, the ones that will be (carried) and the ones refused
        size_t moved = 0;                   // wagons now standing at the place: nobody drove them, so nothing waited
        size_t rafts = 0;                   // wagons, moved or carried, that are rafts, which stay rafts (the mode is not touched)
        size_t carried = 0;                 // wagons somebody drove: the driver was got off and is teleported, and the WAGON follows when it has landed (`Carry`)
        std::vector<std::string> refused;   // for each wagon that stayed where it was: why
        std::string error;                  // nothing was moved, and why: the place is one the wire cannot say
    };

    /// Puts the wagons of the character `owner_key` plays -- or that connection spawned, when it plays none any more, as `clear` finds them --
    /// at `to`, in centimetres, keeping each one's mode and heading. A wagon nobody drives is moved AT ONCE (`place_wagon`): its own place and
    /// transform clock (the world clock now) change, so that every later open is built from them, and every connection that has it open and
    /// whole is told with ONE reliable block on its channel -- ReplicatedMovement at the new place, the transform clock and movement mode None;
    /// a connection whose open is still going out is owed the state instead (`owes_state`). The owner's client may be far from the place and
    /// have no ground loaded there: that is what the mode is for (a wagon in Walking with no floor under it falls, and nothing corrects it).
    /// The tick's distance rules do the rest: a viewer now out of range has its view closed, one that comes into range is opened it at the new
    /// place, and the owner's own view is never closed by distance.
    ///
    /// A wagon somebody DRIVES has its driver got off first, with the ride's own teardown (`end_ride`: a placement preview it was shown is put
    /// away with it, a boost is over), and the driver is carried: the player is teleported (ICaravanSink::teleport_player) to the point the
    /// wagon puts its driver down at, at the wagon's new place, and the wagon STAYS WHERE IT IS until that teleport has landed the player --
    /// then it is moved as above and the player is put back on it with the ride's own sequence (`step_carries`). Until then the wagon is where
    /// the player left it, on ground its client has loaded; the live round of 2026-10-02 moved it first, and the client, frozen for 51 s loading
    /// the destination, had a wagon that was not where it stood. The carry is waited for as long as the teleport lives and let go of -- the
    /// player on foot, the wagon where it was, a line in the log -- only when the connection goes, the character dies, another teleport takes
    /// over, the wagon can no longer be ridden or five minutes have passed (`Carry`). A wagon under construction is refused (the conversion
    /// owns its place for its 15 s), with the reason in `refused`; so is every wagon, and `error` says why, when `to` is a place the wire
    /// cannot say (valid_character_position, the refusal of `spawn` and of a conversion's launch). Nothing changes on a refusal.
    /// Several wagons of one owner all go to the same place.
    Teleported teleport(const std::string& owner_key, const CharacterPosition& to,
                        TimePoint now = std::chrono::steady_clock::now());

private:
    enum class Direction { ToRaft, ToGround };
    /// A preview that was shown and not placed yet.
    struct Preview {
        Direction direction = Direction::ToRaft;
    };
    /// A wagon under construction: where it is going and when it is there.
    struct Conversion {
        Direction direction = Direction::ToRaft;
        aoc::protocol::emit::VehicleMode from = aoc::protocol::emit::VehicleMode::Ground;   // what it was: the detach point and PreviousVehicleMode
        TimePoint started{};
        TimePoint next_countdown{};
        std::array<double, 3> spot{};   // where it ends: out from the dock along the launch direction, at the vehicle's height (launch_of)
        double yaw_deg = 0;             // the way it faces: the launch direction, in [0, 360)
    };
    struct Ride {
        std::string driver_key;   // the connection that sits on it
        CaravanRider rider;       // the character, as it was named at the ride's start
        uint32_t channel = 0;     // the wagon's channel on that connection
        CaravanDrive drive;       // where the wagon is and which way it faces
        size_t seen = 0;          // moves that arrived on the channel: every second one is answered
        size_t answered = 0;      // moves answered, for the line the dismount logs
        /// The driver's owner-only stat array (StatRepInt32Owner) as its client holds it: the ride sends it whole under
        /// BasicCaravan::kOwnerStatsArrayKey, and each change of the speed boost since builds on the last key sent (set by `ride`).
        uint32_t owner_stats_key = 0;
        bool boost_shown = false;   // that array holds the boost's values: its start went out to the driver and its end has not
        /// The relay of the drive to every other connection that has the wagon open (`step_relays`, docs/caravans-driving.md 6.5):
        /// when the next update is due, the moves it had last time, where it put the wagon then and when, and whether the last one
        /// it sent had the wagon moving (a stop is said once, with a zero velocity and a zero input).
        TimePoint next_relay{};
        size_t relayed_moves = 0;
        std::optional<TimePoint> relayed_at = std::nullopt;
        std::array<double, 3> relayed_location{};
        double relayed_yaw = 0;
        bool relay_moving = false;
        double road_mod_shown = 0;
        double node_mod_shown = 0;   // the Caravan boons' Caravan_MoveSpeedBaseMod that array holds
        bool owner_stats_opened = false;
    };
    /// A driver who was got off by a teleport of its wagon (`teleport`), and the wagon that waits for it. The wagon keeps it and `step_carries`
    /// works it, on every tick: the teleport of the player is asked of the sink until the sink takes it up (the player's own moves, which it
    /// answers, have to have resumed since the dismount), then waited for AS LONG AS IT LIVES -- `ClientState::teleport` set; a client loading
    /// a heavy destination sends no moves, and the teleport's own timeouts only run on moves -- up to kCarryGivesUpAfter. When it is over and
    /// the player stands where it was sent, the WAGON is moved to `wagon_to` (`place_wagon`) and the player is put back on it. Until then the
    /// wagon stays where it was. Let go of -- the player on foot, the wagon where it was, a line in the log saying why -- when its connection
    /// goes, it dies, another teleport takes it elsewhere, the teleport did not land it, the wagon is no longer free to ride or the cap is up;
    /// when the teleport landed it but the ride is refused (it is on a mount, the server has no pawn for it) the wagon is moved all the same:
    /// the player is on the ground the destination has, and the wagon is beside it.
    struct Carry {
        std::string driver_key;       // the connection that sat on it
        std::string name;             // its character, for the log
        std::string who;              // the character that asked for the teleport (a GM's own, or another's), for the log
        CharacterPosition from{};     // where the teardown put the player down: where the teleport starts
        CharacterPosition to{};       // where the PLAYER is sent: the point the wagon puts its driver down at, at `wagon_to`
        CharacterPosition wagon_to{}; // where the WAGON goes, once the player has landed
        double yaw_deg = 0;           // the way the player faces there: the wagon's
        TimePoint since{};            // when the driver was got off, which a second `!caravan tp` does not reset: the carry's whole length is measured from it
        TimePoint asked{};            // when the destination now asked for was asked for
        bool taken = false;           // the sink took the teleport up, at `taken_at`
        TimePoint taken_at{};
        bool long_wait_logged = false;   // the line that says the teleport is taking long has been written
        std::string refusal;          // the sink's last no, for the line that gives the ask up
    };
    /// The speed boost while it runs (docs/caravans.md M7.7d): until when, as the clock `ability` and `tick` are given runs.
    struct Boost {
        TimePoint until{};
    };
    /// The boost's entry in its driver's `Cooldowns` while it stands (#1698, docs/caravans.md M7.7d "the cooldown entry"): the connection it was sent to,
    /// its ReplicationID and when its second is up. Retail takes a cooldown entry out when its cooldown is over and gives the next use a new
    /// ReplicationID (the Dash, pcaps/mounts.zip pkts 2306/2515: docs/mounts.md "What retail answers"; Collect Cargo 3.0 s after it began:
    /// CaravanCollectCodec), so that every use reaches the client as an ADD -- the callback that takes the client's own prediction back
    /// (OnPostReplicatedCooldownAdd, docs/cooldown-clock.md) -- and never as a change of an entry the client has already expired.
    struct BoostCooldown {
        std::string client_key;
        uint32_t item = 0;
        TimePoint ends{};
    };
    struct WagonSheet {
        double move_speed_base = BasicCaravan::kMoveSpeedBase;
        double move_speed_road = BasicCaravan::kMoveSpeedRoad;
        double move_speed_water_base = BasicCaravan::kMoveSpeedWaterBase;
        double acceleration_base = BasicCaravan::kAccelerationBase;
        double turn_rate_base = 1.0;
        float turn_rate = BasicCaravan::kTurnRate;
        float capacity_width = 4.0f;
        float capacity_height = 2.0f;
        float utility_slots = 2.0f;
        float move_speed_base_rating = 100.0f;
        float move_speed_road_rating = 100.0f;
        float acceleration_base_rating = 100.0f;
        float turn_rate_base_rating = 100.0f;
        float move_speed_water_base_rating = 100.0f;
        double physical_mitigation_rating = 0.0;
        double magical_mitigation_rating = 0.0;
    };
    struct Wagon {
        aoc::protocol::emit::CaravanOpenParams params;   // everything of its open but whose client it is for; its place and yaw
        std::string owner_key;                           // the connection that spawned it
        std::string block_key;                           // its NetGUID block at the sink
        WagonSheet sheet;                                // stat sheet derived from installed parts (defaults to BasicCaravan)
        bool character_mesh_needed = false;              // a deck passenger/mount has used CharacterMesh0, so viewers export it
        std::optional<Ride> ride = std::nullopt;         // who drives it, if somebody does
        // What the wagon is (M7.7). A GM's wagon is spawned a ground wagon; `conversion` is set exactly while `mode` is Construction.
        aoc::protocol::emit::VehicleMode mode = aoc::protocol::emit::VehicleMode::Ground;
        std::optional<Preview> preview = std::nullopt;       // the driver was shown where it would stand and has not placed it
        std::optional<Conversion> conversion = std::nullopt; // the placement was made: it is being built
        uint32_t cooldown_key = 0;                           // the ArrayReplicationKey of its AbilityComponent's Cooldowns, as last sent
        std::optional<Carry> carry = std::nullopt;           // its driver was got off by a teleport and is to be put back on (M7.7d)
        std::optional<Boost> boost = std::nullopt;           // the speed boost, while it runs (M7.7d)
        std::optional<BoostCooldown> boost_cooldown = std::nullopt;   // the boost's Cooldowns entry, while it stands on its driver's client
        uint32_t boost_cooldowns = 0;                        // entries the boost has taken: the next is CaravanBoostCodec::kFirstCooldownItem + this
        TimePoint last_mana_regen{};                         // last tick Mana regenerated toward max_mana
        float mana_synced = 0.0f;                            // last public Mana threshold pushed to viewers
        double road_mod = 0;                                // the road's Caravan_MoveSpeedRoadMod, never a total-speed percentage
        /// The Caravan boons of the zone it stands in (`refresh_node_boons`): their records, in the CurrentEffects items from
        /// CaravanOpenCodec::kNodeBoonFirstReplicationId on, when that set was last changed (the synchronized effect clock), and what
        /// they add to Caravan_MoveSpeedBaseMod.
        aoc::world::CaravanNodeBoons node_boons;
        double node_boons_start = 0;
        UnstuckState unstuck;                                // the Unstuck's use, cooldown and landing (M7.7b, CaravanUnstuck)
        CollectState collect;                                // Collect Cargo's cooldown and open list (M7.3, CaravanCollect)
        TurnInState turn_in;                                 // Vehicle_TurnIn's countdown while it runs and the fade after it (M7.6, CaravanTurnIn)
        /// The record the wagon stands for -- a ROW of the database, whichever way the wagon came (a GM's `!caravan`, the 118 s birth, a restart's restore) --, which the 507's 235 lists: the
        /// guid and the six base parts `params` was opened with (the one `VehicleMint` mint), state Active, where it stands (`persist` saves it at every settled change and `clear` deletes the
        /// row), its node: the one it was stabled at, or a GM's wagon's none (`CaravanCargo::kGmWagonNode`, the one OwnerInfo's active storage names too) -- and its CRATE STORE, `vehicle.crates`:
        /// the template's grid (3 x 1) and the crate instance in each slot that has one, by identity -- the one that went in is the one that comes out --, which the record's rows hold. The wagon
        /// stands with the store its record holds (a restart's rows, a birth's), and takes a new one only after the transaction that moved the crate has committed (`CaravanCargo`, ICaravanSink::move_crate).
        StabledVehicle vehicle;
        // Runtime delivery recovery belongs to this live wagon, not the
        // Standing value used to reconstruct one from persistent data.
        /// The wagon's copy of its crate store may not be the database's: a delivery ended unresolved, or `crates_down` found the character's vehicles held as not read and asks for the recover-only read. Cleared by a read of the vehicles.
        bool relic_cargo_unresolved = false;
        bool relic_delivery_refused = false;
        bool relic_cargo_dirty = false;
        TimePoint relic_delivery_retry{};
        /// Its row is not the wagon's any more -- it was deleted by the Caravan Master's reset (`take_down`) before the wagon was, or the turn-in stabled the vehicle (`complete_turn_in`): nothing is saved of it (`persist`) and
        /// nothing is deleted (`retire`'s rule: a vehicle in the stable is not a GM's to take away with a wagon that is fading).
        bool row_gone = false;
        /// `clear` deleted its row, the database first, and is taking the wagon down: nothing is saved into it (`persist`) and `retire` does not delete it again (the reviewer review CR4a of the caravans, finding 4).
        bool row_deleted = false;
        /// Its place and mode are NOT saved: the last `persist` found the database refusing, so the row says where the wagon stood before -- a completed ride, conversion, teleport or Unstuck would revert at the next
        /// restart (the reviewer review CR4a of the caravans, finding 3). `retry_unsaved` (the tick) tries again every `kSaveRetrySeconds` until the sink says saved, the first time at the next tick; a later settled change saves the
        /// newer place anyway.
        bool unsaved = false;
        TimePoint save_retry_at{};
        // ---- the death (THE DEATH in the header). Memory only, like the wagon's Health: a restart stands the wagon again alive (`row_gone` and the Destroyed row are what a commit left). ----
        /// The wagon is killed (`killed`; `params.dead`, Health 0 and Attack Count 1 follow it): never undone. A dead wagon is a wreck until `closed` retires it.
        bool dead = false;
        /// The wagon is in combat (CaravanDamage's, mirrored here for `reconcile_boost`, which is const on the wagon): its Caravan_MoveSpeed is the halved one on every view and bInCombat is true.
        bool in_combat = false;
        /// The failure tick was made (`crates_down` ended the death): the crates are down or kept in their row, the event is over, and every view is owed the quest row's delete and FadeStart.
        bool failed = false;
        /// The sink was asked to lay the crates (`crates_down` found the copy of the store known and called `drop_wagon_cargo`): the check that the copy is known is made for the first try only, since an unresolved
        /// destroy holds the character's vehicles as not read by itself, and the retry that follows is what settles it.
        bool crates_asked = false;
        double failed_clock = 0;   // the world clock of the failure tick's packets: FadeStart is this + CaravanDeathCodec::kFadeStartAfterClockSeconds
        /// The event's quest as it was at the kill: the death tick names its instance, and a view that was not told the death at once is told it with this, after `end_event` has taken the quest from `params`.
        std::optional<aoc::protocol::emit::CaravanQuest> dying_quest = std::nullopt;
        TimePoint second_block_at{};   // when the death tick's second actor block is due: `kSecondBlockMs` after the kill
        std::optional<TimePoint> logout_deadline;
        TimePoint logout_retry_at{};
        bool logout_unresolved = false;
        // Installed Caravan_Utility_* active abilities (resolved via ICaravanSink::utility_ability_for_part).
        enum class UtilityKind : uint8_t { None, ActiveMitigation, HealingAura, RepulsorBlast, Trample };
        struct UtilitySlot {
            ICaravanSink::UtilityAbilitySpec spec;
            TimePoint cd_until{};
            uint32_t cooldown_item = 6;
            double cooldown_started = 0;   // synchronized effect clock for replay on owner reopen
            double cooldown_ends = 0;
        };
        struct UtilityAura {
            UtilityKind kind = UtilityKind::None;
            std::string driver_key;
            TimePoint until{};
            TimePoint next_tick{};
            std::array<double, 3> last_at{};
        };
        std::vector<UtilitySlot> utilities;
        TimePoint mitigation_buff_until{};
        bool mitigation_buff_active = false;
        std::optional<UtilityAura> utility_aura;
    };

    /// Where a wagon's row stands when `raise` is asked to stand it: `Existing`, written by the purchase and the placement and read by a restart (`stand`), or `New`, a GM's vehicle just minted
    /// (`spawn`), which is stored in ONE transaction -- after the open has been checked and before the wagon stands -- or not made at all.
    enum class Row { Existing, New };

    /// The wagon of the block `block_key`/`block` stood from `record` for the character `owner_guid`/`owner_name`, at the place and in the mode given: the open built from the RECORD -- its
    /// guid is the wagon's CharacterGuid, its parts the six the open carries, its template and type -- and validated once, for the viewer it is largest for, so that what this accepts no tick can
    /// refuse; the one builder `spawn` (the GM's wagon, minted) and `stand` (a stored vehicle) share. A `New` row is stored (ICaravanSink::store_vehicle) once the open is valid, with the place
    /// the wagon is given: the wagon stands only when it was. The block goes back to the sink when the wagon cannot stand (`error`).
    Spawned raise(const std::string& block_key, const aoc::protocol::PlayerNetGuidBlock& block, const StabledVehicle& record, const std::array<uint32_t, 4>& owner_guid,
                  const std::string& owner_name, const std::string& owner_key, double x_cm, double y_cm, double z_cm, double yaw_deg, aoc::protocol::emit::VehicleMode mode, Row row);

    /// Saves where `wagon` stands and its mode, at a settled change (the end of a ride, a teleport, the end of a conversion, an Unstuck): the mode is the one a
    /// conversion started from while it runs, the wagon being a wagon or a raft until the construction is over. A save the database refuses leaves the wagon `unsaved` (logged once), which `retry_unsaved` tries again; one
    /// that goes through after a refusal says so, once.
    void persist(Wagon& wagon);
    // False when turning_in_owner was reconciled: its fresh cargo still needs
    // a delivery check before a manual stable countdown can begin.
    bool step_relic_deliveries(::ClientTable& clients, TimePoint now,
                               const std::array<uint32_t, 4>& turning_in_owner = {});
    /// Every call of the tick: the wagons whose place the database refused are saved again, each every `kSaveRetrySeconds` -- not while somebody drives it (the end of the ride is the settled change that saves it).
    void retry_unsaved(TimePoint now);
    void step_logouts(TimePoint now);

    /// Why the connection `client_key`, playing `player`, may not get on `wagon` now; empty when it may.
    std::string why_not_ride(const ClientState& cs, const std::string& client_key, const Wagon& wagon,
                             const std::optional<CaravanPlayer>& player) const;

    /// Why the connection `client_key`, playing `player`, may not open the crate window of `wagon` now; empty when it may: the wagon is its owner's, the
    /// character is alive, nobody drives the wagon and its open is whole on that connection (the interactable's state goes out on its channel).
    std::string why_not_cargo(const ClientState& cs, const Wagon& wagon, const std::optional<CaravanPlayer>& player) const;
    // Empty when the player stands within kCargoReachCm (on the ground plane) of where the wagon rests, or the server does not know where the player stands (nothing to
    // measure: the other checks still hold); else why not, with the distance.
    static std::string why_out_of_reach(const ClientState& cs, const Wagon& wagon);

    /// Why the crate store of the wagons of the character the connection `client_key` plays is not known now; empty when it is (ICaravanSink::vehicles_known): the window is not opened, a move is refused and the store is not
    /// sent while it is not, in the words this gives, which are also the log's.
    std::string why_store_unknown(const std::string& client_key) const;

    /// Why the wagon's COPY of its crate store is not known now, for the crates `crates_down` lays from it; empty when it is: the wagon's own relic delivery ended unresolved (`relic_cargo_unresolved`), or the gate of
    /// the character's vehicles is shut (ICaravanSink::vehicles_known_of: asked by the owner's guid, since the gate is the character's and stays shut when the owner logs out, connected or not).
    std::string why_crates_unknown(const Wagon& wagon) const;

    /// The wagon whose crate container `storage` names -- its actor's id + 24 under the actor's server id and randomizer -- nothing when it is none's.
    Wagon* wagon_of_container(const aoc::protocol::emit::FIntrepidNetworkGUID& storage);

    /// `wagon` as Collect Cargo is handed it: where it stands (`at`: the driver's newest move), its channel on the driver's connection, whether a conversion or an Unstuck has it, and the pieces a call may change --
    /// its record's crate store, the key of its Cooldowns array and its Collect state.
    CollectWagon collect_wagon(Wagon& wagon, const std::array<double, 3>& at, uint32_t channel);

    // ---- Turn In (docs/caravans.md M7.6; the rules and the owner's messages are CaravanTurnIn's) ----

    /// `wagon` as Turn In is handed it: where it stands (`at`), whether a conversion or an Unstuck has it, its record and its countdown.
    TurnInWagon turn_in_wagon(Wagon& wagon, const std::array<double, 3>& at);
    /// The driver's Vehicle_TurnIn at `now`: CaravanTurnIn decides; an accepted press is told to every connection that has the wagon open (bIsTurningIn, the Busy inputs).
    void start_turn_in(ClientState& cs, const std::string& client_key, Wagon& wagon, TimePoint now);
    /// Works every wagon's turn-in on every call: the countdowns that are due are completed (`complete_turn_in`), the ones whose outcome could not be read are settled when it is time to ask the database again (`settle_turn_in`), and the
    /// wagons whose fade is over are closed (`close_turn_in`).
    void step_turn_ins(::ClientTable& clients, TimePoint now);
    /// Every call: a driven wagon's movement to every connection but its driver's that has it open -- handle 7 (where it is, its yaw and the
    /// velocity of the moves since the last update) and 31 (the driver's own move clock) every kRelayStepMs while new moves arrive, 67 (the
    /// driver's input bits) when it changes for that connection, and one update at rest when the moves stop (docs/caravans-driving.md 6.5).
    /// Unreliably, as retail sends them; one the traffic window has no room for is not owed: the next is newer.
    void step_relays(::ClientTable& clients, TimePoint now);
    void relay_to_views(::ClientTable& clients, uint64_t actor, const Ride& ride, double vx, double vy, double vz, uint8_t input);
    /// A pending turn-in is due: the database first (CaravanTurnIn::complete) -- abandoned, with the views told, when it refuses --, then the driver is set down with the capture's blocks, FadeStart goes to every view and the owner's client is
    /// told its container in the stable. A transaction whose outcome could not be read (`Completion::unresolved`) is neither: the turn-in stays pending, marked `unresolved`, and `settle_turn_in` asks the database about the row until it answers.
    void complete_turn_in(::ClientTable& clients, Wagon& wagon, TimePoint now);
    /// The vehicle is in the stable, in the database and in the character's list (`done`): the wagon's copy of its record follows, the driver is set down, FadeStart goes to every view and the owner's client is told its container in the stable.
    /// What `complete_turn_in` does after a commit it saw, and `settle_turn_in` after one the database says happened.
    void finish_turn_in(::ClientTable& clients, Wagon& wagon, const CaravanTurnIn::Completion& done, TimePoint now);
    /// What became of a turn-in whose outcome could not be read, once the database answers (the reviewer review CR4b, finding D). `Waiting`: it cannot be read yet, the row is asked again in `CaravanTurnIn::kReadRetrySeconds`. `Done`: the row says
    /// Stabled -- the turn-in is completed as `finish_turn_in` does. `Abandoned`: the row is there and is not Stabled -- abandoned as a refusal is. `Gone`: the vehicle is not in the database any more -- the caller retires the wagon, which
    /// deletes no row. In every answer but `Waiting` the persistence's list has just been read, and the wagons of the owner have followed it (`vehicles_read`).
    enum class Settled { Waiting, Done, Abandoned, Gone };
    Settled settle_turn_in(::ClientTable& clients, Wagon& wagon, TimePoint now);
    /// A fading wagon's time is up: the owner's pawn is sent SpawnedVehicle cleared and the 370, and the wagon leaves the service with its row left alone. Returns the iterator after it.
    std::map<uint64_t, Wagon>::iterator close_turn_in(std::map<uint64_t, Wagon>::iterator wagon);
    /// The connection that plays the wagon's owner now: `preferred` when it does, else the driver's, else any that does; empty when none is connected.
    std::string owner_connection(const Wagon& wagon, const std::string& preferred) const;

    /// The owner of a wagon, by the character a connection plays (or by the connection that spawned it, when it plays none): `clear`'s rule.
    bool owned_by(const Wagon& wagon, const std::string& owner_key, const std::optional<CaravanPlayer>& who) const;

    /// Why a wagon leaves the service: `clear` takes it down for good (its row, parts and crates are deleted), the Caravan Master's reset deleted its vehicle already (`take_down`: its row is gone and its owner's client is told), and a
    /// turn-in is done with it (`close_turn_in`: its vehicle is in the stable and keeps its row, its parts and its crates, and nothing is told but what the turn-in tells), and a killed wagon's wreck is over (`closed`: its
    /// row was destroyed by the commit that laid its crates on the ground -- or the database refused that and the crates stayed in the row --, so nothing is saved, deleted or lost here; its owner's client is told the container
    /// as the reset's delete tells it, INFERRED: no capture shows a destroyed wagon's owner).
    enum class Retirement { Cleared, Deleted, TurnedIn, Destroyed, LoggedOut };

    /// The wagon `wagon` is taken down, the one teardown of `clear`, of `take_down` and of the turn-in's close: whoever drives it gets off, a crate window open on it is closed, its crates go with it -- all but a turn-in's --, a driver a
    /// teleport got off is not put back, and it is retired -- its views close over the next ticks and its block goes back once nobody has one. Its row is never deleted here: `clear` deleted it first (`row_deleted`: a deletion
    /// the database refuses keeps the wagon standing, and this is not called for it), the reset's transaction deleted it already, or the turn-in stabled the vehicle (`row_gone`). Returns the iterator after it.
    std::map<uint64_t, Wagon>::iterator retire(std::map<uint64_t, Wagon>::iterator wagon, Retirement how);

    // ---- the event (THE EVENT in the header) ----

    /// The wagon's event starts, or is found running (CaravanEvent::start answers a second start with the same guids), and the wagon's open carries it from now: `params.quest` holds its instance and source actor and
    /// `params.loaded` is set. Does nothing with no CaravanEvent behind the sink, for a wagon that is not on the ground, and -- with a line in the log -- when no connection plays the owner (a restart's wagon before its
    /// owner is in: the tick that shows the wagon to its owner starts it). `preferred_owner` is the connection `owner_connection` tries first.
    void start_event(Wagon& wagon, const std::string& preferred_owner);
    /// The wagon's event ends as `outcome` and the open stops carrying it. Quiet for a wagon with no event, and the second time.
    void end_event(Wagon& wagon, EventOutcome outcome);

    /// A wagon of an owner whose vehicle a list read from the database does not hold.
    struct MissingVehicle {
        std::string vehicle_guid;
        uint64_t actor = 0;
        std::string owner_name;
        size_t crates = 0;   // in its store when it was found
    };
    /// The crate store of every wagon of `owner` becomes what `vehicles` holds for its vehicle (the one place that does: `vehicles_read`, and a turn-in that settles after an outcome that was unknown). Returns the wagons whose
    /// vehicle the list does not hold, which are left as they are: `vehicles_read` takes them down, a settling turn-in handles its own wagon and leaves the others to their owner's next login.
    std::vector<MissingVehicle> follow_vehicles(const std::array<uint32_t, 4>& owner, const std::vector<StabledVehicle>& vehicles);

    /// The wagon `actor` is taken down: a crate window open on it is closed on its client, no connection holds its container as the active one, and
    /// the crates its store holds go with it, which the log lists. A wagon whose vehicle was `deleted` by the reset also tells every connection that was sent its container what retail's delete
    /// tells it: the 370 (once: not again when the window's close has gone), OwnerInfo's active storage zeroed when it names this wagon's, and the container destroyed (CaravanCargo::tell_deleted).
    void take_down_cargo(uint64_t actor, const Wagon& wagon, Retirement how = Retirement::Cleared);

    /// The getting-on sequence of caravans-driving.md section 2, in the order ride_mount keeps (the controller first, the
    /// rider's own seat last), and the ride's state. On a raft (section 3) the export bunch of the controller's attach also
    /// carries the hull's, the first time this connection rides it, and the seat is on the hull instead of TrailerMesh.
    void ride(ClientState& cs, const std::string& client_key, Wagon& wagon, const CaravanRider& rider, uint32_t channel);

    /// The ride over: when `cs` is given, its client is told (section 4.1's order); either way the wagon is left standing
    /// where it was driven to. The driver is put down at the point the vehicle puts it -- a raft's, when the vehicle is a raft
    /// (`CaravanRideCodec::kRaftDetachOffset`) -- and the wagon is told it is nobody's: `wagon_blocks`, when given, are the blocks
    /// that tell it, in place of the hand-back's (a conversion hands the wagon back and starts its construction in one). A preview
    /// the driver was shown and did not place is cleaned up first. This is the one teardown of a ride: getting off, `clear`, a
    /// connection that is lost and the start of a conversion all end it here.
    void end_ride(Wagon& wagon, ClientState* cs, const std::string& why,
                  const aoc::protocol::emit::BunchWriter* wagon_blocks = nullptr);

    /// The point the vehicle puts its driver down at when it stands at `at` facing `yaw_deg`: the raft's on the water, the wagon's on land --
    /// of what the vehicle WAS, when a conversion has started. `end_ride` puts the driver there, and `drove` says it to the sink at each move.
    static std::array<double, 3> detach_of(const Wagon& wagon, const std::array<double, 3>& at, double yaw_deg);
    CharacterPosition grounded_detach_of(const Wagon& wagon, const std::array<double, 3>& at, double yaw_deg) const;
    WagonSheet build_sheet(const StabledVehicle& record, aoc::protocol::emit::CaravanStats& stats) const;
    static std::vector<aoc::wire::StatArrayItem> owner_stats_of(const Wagon& wagon, const BasicCaravan::Speeds& values);
    void export_character_mesh(ClientState& cs, const std::string& client_key, const Wagon& wagon, CaravanViews::View& view);
    void reconcile_rider(ClientState& cs, const std::string& client_key, const Wagon& wagon, CaravanViews::View& view);
    void reconcile_riders(::ClientTable& clients, const Wagon& wagon);
    void unseat_closing_view(ClientState& cs, const std::string& client_key, uint64_t actor, CaravanViews::View& view);

    // ---- converting ----

    /// The wagon's blocks at the start of its conversion, standing at `at` facing `yaw`: its actor (handed back and under
    /// construction), its RiderPtr cleared, its interactable offering Caravan_Conversion_Cancel and, on the way to a raft, its trailer
    /// attached to the capsule.
    aoc::protocol::emit::BunchWriter construction_started(const Wagon& wagon, const std::array<double, 3>& at, double yaw) const;
    /// ... and at its end, at its launch spot: its actor in its new mode, its interactable giving the crate store back and,
    /// on the way to a wagon, its trailer back on the mesh.
    aoc::protocol::emit::BunchWriter conversion_ended(const Wagon& wagon) const;
    /// What a connection that has the wagon open since before its last change is not told and needs to be: where the wagon stands and
    /// the handles of its mode, as `now` finds it (a wagon under construction: with its countdown).
    aoc::protocol::emit::BunchWriter state_block(const Wagon& wagon, TimePoint now) const;
    /// How far into its construction `conversion` is at `now`, as ConstructionCountdownTime says it: the time since it started and a frame
    /// of a 30 Hz server, never more than the 15 s the timer holds.
    static float countdown_at(const Conversion& conversion, TimePoint now);

    /// Sends `blocks` to every connection that has `actor`'s open whole, reliably; `except` is not sent them (it has them already).
    /// A connection whose open is still going out is owed the wagon's state instead (`owes_state`), and so is one the send to which fails --
    /// except that when `blocks` are the end of a conversion (`ends_conversion`), a whole view that could not be sent them is owed the end
    /// itself (`owes_completion`): it holds the start, which the state alone does not undo.
    void tell_views(::ClientTable& clients, uint64_t actor, const aoc::protocol::emit::BunchWriter& blocks, const std::string& except,
                    bool ends_conversion = false);
    /// The block a view is owed, once its open is whole: the wagon's state (`state_block`), or -- a view that was whole when a conversion
    /// ended and could not be told -- the end of the conversion (`conversion_ended`), unless the wagon is under construction again by now.
    void settle_owed(ClientState& cs, const std::string& client_key, uint64_t actor, const Wagon& wagon, CaravanViews::View& view,
                     TimePoint now);
    /// Counts every wagon under construction down: its countdown goes out every ~67 ms, unreliably, to every open view the traffic
    /// window has room for; at 15 s it ends (`finish`).
    void step_conversions(::ClientTable& clients, TimePoint now);
    void finish(::ClientTable& clients, Wagon& wagon);

    // ---- teleporting ----

    /// Sends one wagon to `to` for `teleport`. A wagon nobody drives is placed at once (`place_wagon`). A driver is got off with the ride's
    /// teardown and carried (`Carry`): the wagon stays where it is and is placed when the player has landed (`step_carry`). `who` is the
    /// character that asked, for the log.
    void move_wagon(Wagon& wagon, const CharacterPosition& to, const std::string& who, TimePoint now, Teleported& result);
    /// Puts `wagon` at `to`, its mode and heading kept: its own place and transform clock change -- every later open is built from them -- and
    /// every connection that has it open and whole is sent ONE reliable block: ReplicatedMovement, the transform clock and movement mode None
    /// (`CaravanConversionCodec::vehicle_state`). The mode is there so that a wagon placed where the owner's client has not loaded the ground
    /// cannot fall: a parked wagon is a simulated proxy, and in Walking with no floor under it it falls and nothing ever corrects it, because
    /// the server's replicated place does not change. Retail's own relocation (Caravan_Unstuck) sets mode 3 -- falling, onto ground that is there
    /// because the player stands on it -- which this server cannot afford where it cannot know the ground is. A view whose open is still going
    /// out is owed the state instead (`owes_state`).
    void place_wagon(Wagon& wagon, const CharacterPosition& to);
    /// Works every wagon's `Carry`: asks, waits, moves the wagon, puts back on or lets go.
    void step_carries(TimePoint now);
    /// One carry's step: true when it is over, whichever way.
    bool step_carry(Wagon& wagon, TimePoint now);

    // ---- the speed boost ----

    /// The driver's Caravan_SpeedBoost, on the wagon's channel `channel`: the cooldown, the stat arrays, the 15 s from `now`.
    void start_boost(ClientState& cs, const std::string& client_key, uint32_t channel, Wagon& wagon, const std::string& who, TimePoint now);
    /// The boost is over, for the reason `why`: the speeds go back to what they were in the driver's owner-only array and in the public
    /// array of every connection that has the wagon open. `driver` is the driver's connection when it is there to be told; without it the
    /// driver's own connection is not sent anything. Nothing when no boost runs.
    void end_boost(Wagon& wagon, ClientState* driver, const std::string& why);
    /// Ends every boost whose 15 s are up at `now`, and takes out every boost entry whose second is up.
    void step_boosts(TimePoint now);
    /// Takes the boost's standing Cooldowns entry out of the client it was sent to, reliably, on the wagon's one key; kept to be asked again
    /// when the send does not go, dropped when that client holds no whole view of the wagon any more.
    void take_out_boost_cooldown(Wagon& wagon);
    void step_mana_regen(TimePoint now);
    void start_utility(ClientState& cs, const std::string& client_key, uint32_t channel, Wagon& wagon,
                       Wagon::UtilitySlot& slot, const std::string& who, TimePoint now);
    void step_utility_auras(TimePoint now);
    /// Brings the driver's owner-only array and the public array of every connection that has the wagon open and whole to what the wagon is
    /// now -- boosted while `Wagon::boost` is set, as it was before otherwise -- and the connection `skip` is left alone.
    void sync_boost(Wagon& wagon, const std::string& skip = std::string());
    /// One whole view's public array: a change of Health and the two speeds on the key that connection holds when it holds the wrong ones -- the speed halved while the wagon is in combat (and the combat state with it), the
    /// Health the wagon has now (not the death's: `reconcile_death` sends that), the boost's speeds and the road's -- and then what the view is owed of the wagon's death (`reconcile_death`) and of the road effect. A view whose
    /// open is still going out is not sent anything (it holds the open's, which has the state as it was: `tick` comes back to it), and
    /// a change whose send did not go is asked for again by the next call, on the same key. A delta that carries Health moves the key by the number of its items (L pkt176: 1260 to 1262), the boost's and the road's alone by one.
    void reconcile_boost(ClientState& cs, const std::string& client_key, const Wagon& wagon, CaravanViews::View& view);
    /// The same for the owner-only array of the connection that drives `wagon`.
    void reconcile_owner_boost(ClientState& cs, const std::string& client_key, Wagon& wagon);
    void refresh_road(Wagon& wagon);
    void reconcile_road_effect(ClientState& cs, const std::string& client_key, const Wagon& wagon, CaravanViews::View& view);
    /// The Caravan boons of the zone the wagon stands in (ICaravanSink::node_boons_at, docs/settlement-building-boons.md "Caravan boons"),
    /// judged with the road (`refresh_road` calls it) on the wagon's own place: none while it is under construction; a dead wagon keeps
    /// what it held (the records persist through death). Sends nothing: `refresh_road`'s sync does.
    void refresh_node_boons(Wagon& wagon);
    /// One whole view's CurrentEffects items of the Caravan boons, from CaravanOpenCodec::kNodeBoonFirstReplicationId on: each item that
    /// differs from what the view holds is set or deleted, one delta per item on the effects chain the road's item shares.
    void reconcile_node_effects(ClientState& cs, const std::string& client_key, const Wagon& wagon, CaravanViews::View& view);
    /// The wagon's speeds now: the sheet's, with the boost's and the Caravan boons' Caravan_MoveSpeedBaseMod and the road's RoadMod added.
    static BasicCaravan::Speeds speeds_of(const Wagon& wagon, bool boosted);

    // ---- the death (THE DEATH in the header; docs/caravans-kill.md) ----

    /// What this whole view is owed of the wagon's death, each step once and in order: the death tick (when the wagon is dead and the view was not told: Health 0 on the view's key, bIsDead, the Busy inputs, the quest row
    /// with Attack Count 1, the road effect off) and then the failure tick (the quest row deleted when the view holds it, FadeStart). A send that fails is asked for again by the next call. The second actor block is
    /// `step_damage`'s, 30 ms after the kill.
    void reconcile_death(ClientState& cs, const std::string& client_key, const Wagon& wagon, CaravanViews::View& view);
    /// Brings CaravanDamage to `now` (the failure tick, the speed restore, the close) and sends the second actor block to the views that are owed it.
    void step_damage(::ClientTable& clients, TimePoint now);
    /// The wagon CaravanDamage names by `event_key`, or null.
    Wagon* wagon_by_key(const std::string& key);
    // CaravanDamage's sink (the private base ICaravanDamageSink), each call by the wagon's event key; the state is set before it is made.
    void health_changed(const std::string& key, float health, bool enters_combat) override;
    void killed(const std::string& key) override;
    bool crates_down(const std::string& key, double clock_seconds) override;
    void combat_ended(const std::string& key) override;
    void closed(const std::string& key) override;
    /// The wagon's body in the combat world stands where the wagon does now (after every write of `params.x_cm`, `y_cm`, `z_cm`).
    void body_follows(const Wagon& wagon);
    /// Stands the wagon's body in the combat world at the Health the wagon has now (ICaravanSink::body_stood, CaravanDamage::body). The one way a body is stood: `raise` and the turn-in that is abandoned after blows it refused (`settle_turn_in`,
    /// which lets the hurt or dead body go first, ICaravanSink::body_gone). A wagon with no body to stand is logged and left without one.
    void stand_body(const Wagon& wagon);

    // ---- the Unstuck (docs/caravans.md M7.7b; the ability's rules and what the driver is sent are CaravanUnstuck's) ----

    /// The driver's Caravan_Unstuck, on the wagon's channel `channel`: refused for the reasons `CaravanUnstuck::why_not` gives, with the reason in the log and nothing sent,
    /// or the cast begins at `now`. `in_combat` is the character's, as the sink said it.
    void start_unstuck(ClientState& cs, const std::string& client_key, uint32_t channel, Wagon& wagon, const std::string& who, bool in_combat,
                       int32_t client_instance_id, TimePoint now);
    /// Works every wagon's Unstuck on every call: the casts whose 15 s are up show their preview and start their cooldown, the previews that nobody placed lapse, and the
    /// landings that are due are sent (`land_unstuck`).
    void step_unstucks(::ClientTable& clients, TimePoint now);
    /// The landing a relocation owes its views, when it is due and the wagon is where the relocation left it: closes open views so Pass 2 reopens at the landed pose.
    void land_unstuck(::ClientTable& clients, Wagon& wagon);
    /// Re-sends an active Caravan_Unstuck cooldown onto a freshly reopened owner view's AbilityComponent so the UI timer and Cooldowns fast-array key stay in sync.
    void reconcile_unstuck_cooldown(ClientState& cs, const std::string& client_key, Wagon& wagon,
                                    CaravanViews::View& view, bool viewer_is_owner, TimePoint now);

    /// Ends every ride whose driver is gone, is no longer the owner it played, or has no view of the wagon open any more.
    void end_lost_rides();

    /// The wagon `client_key` drives, or null.
    Wagon* driven_by(const std::string& client_key);
    const Wagon* driven_by(const std::string& client_key) const;

    /// The open of `wagon` for the connection `cs`, on `channel`: built for its viewer, cut into the fragments a
    /// packet carries and sent as far as it goes. Records what the open exports.
    void open(ClientState& cs, const std::string& client_key, uint64_t actor, Wagon& wagon, uint32_t channel,
              bool viewer_is_owner, TimePoint now);

    ICaravanSink& sink_;
    CaravanCargo cargo_{sink_};                  // the crate stores' rules and wire (M7.3); stateless, the sink's own
    CaravanUnstuck unstuck_{sink_};              // the Unstuck's rules and wire (M7.7b); stateless too: each wagon keeps its own UnstuckState
    CaravanCollect collect_;                     // Collect Cargo's rules and wire (M7.3), with a sink of its own; stateless too: each wagon keeps its own CollectState
    CaravanTurnIn turn_in_;                      // Turn In's rules and the owner's messages (M7.6), with the service's own sink and one of its own; stateless: each wagon keeps its own TurnInState
    CaravanDamage damage_{*this};                // the wagons' Health, combat and death, keyed by `event_key`; its sink is this service (the constructor only keeps the reference); `raise` stands each wagon in it and `retire` and `finish_turn_in` let go of it
    std::map<uint64_t, Wagon> wagons_;           // by actor ObjectId
    // Taken down by `clear` but possibly still open on a connection: kept, with the key of its block, until no
    // connection has a view of it, then the block goes back.
    struct RetiredWagon {
        std::string block_key;
        std::array<double, 3> detach{};
        double yaw_deg = 0;
    };
    std::map<uint64_t, RetiredWagon> retired_;
    size_t spawned_ = 0;                         // the count its block keys are made of; never goes back
    std::chrono::steady_clock::time_point next_tick_{};
    std::optional<std::chrono::milliseconds> logout_delay_;
};

}  // namespace aoc::net
