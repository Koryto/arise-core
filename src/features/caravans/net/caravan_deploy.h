#pragma once
// ============================================================================
//  features/caravans/net/caravan_deploy.h
//
//  Using the deploy item, placing it, and 118 seconds later the wagon (docs/caravans.md, M7.4 slice 4 "as built"; docs/caravans-master.md A.5, A.6, C.8 and E "Slice 4").
//  The item is Caravan_Spawn_Item, which the Caravan Master's launch put into the backpack: the vehicle it belongs to waits in state WaitingDeploy with the item's instance id in its
//  row (`StabledVehicle::deploy_item`). The retail flow -- two captures, L__Place_Own_Caravan and A__SPAWN_caravan_start -- and what each step is here:
//
//    USE (`use`)       the pawn's 167 ServerItemUsed names the item (the hook is `note_item_use`'s, beside the guild scroll's: Caravan_Spawn_Item has no activation archetype). It is
//                      answered with the 286 ClientSpawnDeployableActor in its ITEM form -- the deployable's record, the player's own pose, the item -- which shows the client's placement
//                      preview, after the controller's CaravanLaunchNode := the node of THAT vehicle when the connection holds another's (`CaravanViews::launch_node`: with two waiting vehicles
//                      at two nodes the client's own radius check would measure from the wrong one). A use that is not the item of a vehicle of the character that waits for it, or by a character whose vehicles were not read, or by one whose position
//                      the server does not know, or by one that drives a wagon (a rider is shown no preview), does nothing and the log says why. A second use while a preview is up cleans the stale one up (136) and shows it again: a preview
//                      the client cancelled is asked for again (the pawn's 151 cancel was never captured: it is treated the same, `cancel`).
//    PLACEMENT (`placed`)  the controller's 735 ServerPlaceDeployable is read by CaravanConversionCodec::read_place_deployable. It is the server's own rules that decide: the
//                      deployable is the item's (record 0x5429e4e6247f0000, type 1), the vehicle still waits for that item, and the placement is within the launch node's deploy radius
//                      -- VehicleDeployRadii, 40000 cm from node level 3 (slice 0), around the node's own place -- plus a few metres' slack. A refusal answers the 136 with its status
//                      (TooFarError for the radius, FailedToDeploy for the rest) and KEEPS the preview, and nothing is stored. An accepted placement is ONE transaction
//                      (ICaravanDeploySink::place): the item leaves the backpack and the row says where the deployable stands and when its wagon is due -- `deploy_x/y/z/yaw_deg` and
//                      `deploy_due_at`, columns of migration 49, so no migration. The vehicle stays WaitingDeploy, and nothing else changes in the row. Only after the commit does the
//                      client hear of it, in retail's order (pkt187, one packet): the 136, the 236 Remove of the item (no toast), the controller's CaravanLaunchNode := 0 -- or the node of
//                      another vehicle of the character that still waits --, the pawn's DeployableFX; and the pile's open, the deployable itself (BP_Caravan_Deployable_C), follows on
//                      the next tick to every connection in range.
//    THE 118 s (`tick`) the due time is the server's rule, stored in the row (on the synchronized clock, the one every cooldown is on) and so independent of the owner's connection and of a
//                      restart: a disconnect changes nothing, and a restart inside the 118 s stands the pile again from the stored place (`restore`) and births the wagon when it is due.
//                      That the 118 is the SERVER's and the client's own ExpirationTime (also 118.0 in the Blueprint) only draws the timer is a guess (docs/caravans-master.md E).
//    THE BIRTH         at the due time: the row becomes Active at the pile's place (ICaravanDeploySink::activate, one statement -- memory follows the database), the wagon stands from the
//                      RECORD (ICaravanDeploySink::stand: CaravanService::stand, the one builder of a wagon, with the vehicle's own guid and the six parts the purchase minted, at the
//                      pile's x and y, a wagon's resting height above its floor and yaw 0 as retail's four opens have), the pile's views are closed, and the owner's InteractInfo is sent
//                      SpawnedVehicle naming the wagon (retail: the close, SpawnedVehicle, and the wagon's open 24 ms after). A birth that cannot finish -- the database refuses, the sink
//                      has no NetGUID block -- is tried again every few seconds with a line in the log, and the pile stands until it does.
//
//  THE PILE IS THE VEHICLE'S, NOT THE CONNECTION'S: it stands, and is shown to every connection that comes within the open radius of it, from the placement to the birth; the owner
//  being away changes nothing (docs/caravans-master.md C.8: nothing reverts by itself, nothing waits for a connection). A connection's pending preview is its own and is forgotten with it
//  (`forget`). Each connection's open of a pile is a view in `ClientState::caravan_views.piles`, on a channel out of its own population pool, exactly as a wagon's is.
//
//  THE CONTROLLER'S LAUNCH NODE at login (`tick`): the client's placement check reads CaravanLaunchNode, which the launch sets and the placement clears. A character that logs in with a
//  vehicle waiting is sent the node once per session, after its world is up and its vehicles were read (CaravanViews::launch_node_synced).
//
//  NOT HERE: the FTUE and the caravan event's blocks (docs/caravans-master.md A.4 rows 10 and 11), Pack Crates, Turn In, boats (the same messages, the boats lane's), and DeployableFX to
//  the owner's bystanders (retail copies it on the owner's InteractInfo to every viewer: this server's other players' pawns carry no InteractInfo of the owner's here).
//
//  Like every component of this kind, the rule is here and every send, read and write of the server is ICaravanDeploySink's, which GameServer implements with a thin relay
//  (CaravanDeployRelay, game_server.h; the item hook, the dispatch entries and the restart's restore are caravan_deploy.inl's). Every call holds the server's client lock; the component
//  has none of its own.
// ============================================================================
#include "features/caravans/data/stabled_vehicle.h"
#include "features/caravans/net/caravan_master.h"
#include "features/caravans/net/caravan_service.h"
#include "features/caravans/net/caravan_views.h"
#include "features/caravans/wire/caravan_conversion_codec.h"
#include "features/caravans/wire/caravan_deploy_codec.h"
#include "items/inventory.h"
#include "net/connection/client_state.h"
#include "net/npc/population_delivery.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/net_guid_allocator.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

class ICaravanDeploySink {
public:
    virtual ~ICaravanDeploySink() = default;

    // ---- the character and the world ----

    /// The character a connection plays, as a placement needs it: its id (whose the vehicle is), the four words of its FGuid (the deployable's OwnerGuid) and its name (OwnerName).
    /// The Caravan Master's own struct and read (GameServer::caravan_master_player). Nothing when the connection plays none, or its character's id is no FGuid.
    using Owner = ICaravanMasterSink::Owner;
    virtual std::optional<Owner> player(const std::string& client_key) = 0;

    /// Whether the connection is seated on a trade wagon (CaravanService::drives_a_wagon, the question the mount's boarding asks of the same player): a rider is shown no placement preview.
    virtual bool drives_a_wagon(const std::string& client_key) = 0;

    /// The character's stabled vehicles as read at login and kept since (CharacterPersistence::vehicles); nothing when that read has not been made or failed.
    virtual std::optional<std::vector<StabledVehicle>> vehicles(const std::string& client_key) = 0;

    /// Where a node's deploy radius is measured from and how far it reaches, as the node table the client was sent says (`VehicleDeployRadii` at the node's level): the node's own place
    /// (CityNodeRecord::location) and its radius in centimetres, 0 for a node that carries none at its level. Nothing for a node this server's catalog does not know.
    struct NodeReach {
        std::array<double, 3> centre{};
        double radius_cm = 0;
    };
    virtual std::optional<NodeReach> deploy_reach(uint64_t node) = 0;

    /// The synchronized clock (GameServer::synchronized_seconds): the one every cooldown, effect and ActivationTime is on, and the one the row's due time is stored on.
    virtual double synchronized_seconds() = 0;

    /// A fresh 32-hex id (GameServer::random_item_instance_id): DeployableFX's EffectInstGuid.
    virtual std::string random_instance_id() = 0;

    // ---- the sends ----

    /// One reliable RPC on the controller's channel (GameServer::send_controller_rpc): the 286 and the 136.
    virtual bool controller_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// A content block for the controller's own channel, reliably: CaravanLaunchNode's rep-layout block.
    virtual bool controller_block(const std::string& client_key, const aoc::protocol::emit::BunchWriter& block) = 0;
    /// Content blocks on the character's own pawn channel, reliably (GameServer::send_pawn_blocks): the InteractInfo's DeployableFX and SpawnedVehicle.
    virtual bool pawn_blocks(const std::string& client_key, const aoc::protocol::emit::BunchWriter& blocks) = 0;
    /// The object id of the pawn's InteractInfo component (GameServer::interact_info_guid), a plain object id.
    virtual uint64_t interact_info(const std::string& client_key) = 0;
    /// One reliable RPC on the pawn's channel (GameServer::caravan_master_pawn_rpc): pawn 100 ClientOpenSummonStabledVehiclePanel.
    virtual bool pawn_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) {
        (void)client_key;
        (void)field;
        (void)parameters;
        return false;
    }
    /// Center-screen refusal callout for Caravan Request Beacon errors (GameServer::caravan_master_callout).
    virtual bool callout(const std::string& client_key, const std::string& text) {
        (void)client_key;
        (void)text;
        return false;
    }

    // ---- the placement ----

    /// What the placement's transaction did: Done, with the character's backpack as it was and as it is (what the 236 describes), or not Done and nothing changed.
    struct Placed {
        bool done = false;
        aoc::items::InventorySnapshot before, after;
    };
    /// The deploy item `item_id` leaves the backpack and the row of `vehicle_guid` takes `at`, in ONE transaction (CharacterPersistence::place_vehicle: the row is a compare-and-set on
    /// the item and an unplaced vehicle, so a placement that lost a race rolls the removal back); after the commit, and only then, the character's list holds the vehicle PLACED and its
    /// carried items follow the removal. Not done when the vehicle is not the character's that waits for that item, the inventory is stale or the database refuses.
    virtual Placed place(const std::string& client_key, const std::string& vehicle_guid, const std::string& item_id, const DeployedAt& at) = 0;
    /// Whether the character's backpack currently holds an un-offered `Caravan_Spawn_Item_Empty` with instance id `item_id`.
    virtual bool has_beacon_item(const std::string& client_key, const std::string& item_id) {
        (void)client_key;
        (void)item_id;
        return false;
    }
    /// Removes the Caravan Request Beacon `item_id` from the backpack and places the empty stabled caravan `vehicle_guid` at `at` in ONE transaction.
    virtual Placed summon_place(const std::string& client_key, const std::string& vehicle_guid, const std::string& item_id, const DeployedAt& at) {
        (void)client_key;
        (void)vehicle_guid;
        (void)item_id;
        (void)at;
        return {};
    }
    /// Destroys any pawn container CaravanMaster created for `vehicle_guid` when a Caravan Request Beacon pulls it out of the stable.
    virtual void evict_stabled_container(const std::string& client_key, const std::string& vehicle_guid) {
        (void)client_key;
        (void)vehicle_guid;
    }
    /// The 236 that tells the client the backpack changed from `before` to `after`, with no toast (GameServer::send_storage_change): the Remove of the deploy item. False when it could not
    /// be described or sent -- the containers then go out again with the next heartbeat.
    virtual bool item_removed(const std::string& client_key, const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after) = 0;

    // ---- the birth ----

    /// The vehicle's row from placed to Active at `at` (CharacterPersistence::activate_vehicle, one statement; idempotent when it is Active already), for the character `character_id`
    /// whether or not it is connected. False when the database refused or no placed row of that character has the guid.
    virtual bool activate(const std::string& character_id, const std::string& vehicle_guid, const ParkedAt& at) = 0;
    /// The wagon of the vehicle stands (CaravanService::stand): idempotent per vehicle.
    virtual CaravanService::Spawned stand(const CaravanService::Standing& standing) = 0;
    /// Floor height under a born wagon's full footprint (wagon rear to draft horses along `yaw_deg`), lifted so neither wheels
    /// nor horses clip into an uphill slope. Defaults to `floor_z_cm` when no terrain/platform ground is wired.
    virtual double ground_birth_z(double x_cm, double y_cm, double floor_z_cm, double yaw_deg) {
        (void)x_cm;
        (void)y_cm;
        (void)yaw_deg;
        return floor_z_cm;
    }

    // ---- the pile's views: the same machinery as a wagon's (ICaravanSink) ----

    /// The channel this connection uses for `actor`, taking one from the population pool if it has none yet (GameServer::acquire_channel). Zero: none is free.
    virtual uint32_t acquire_channel(ClientState& cs, uint64_t actor) = 0;
    /// The first ChSequence for an open on `channel`, continuing this connection's own reliable count there (GameServer::next_open_sequence).
    virtual uint32_t open_sequence(ClientState& cs, uint32_t channel) = 0;
    /// Sends what `delivery` still has, each fragment kept for resending (GameServer::deliver_population_view).
    virtual bool deliver(ClientState& cs, const std::string& client_key, uint32_t channel, PopulationDelivery& delivery) = 0;
    /// Closes `channel` and gives it back to the pool, or abandons it when the close cannot go out (GameServer::close_or_abandon_population_channel).
    virtual bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel, uint64_t actor) = 0;
    /// Hands back every released channel whose close the client acknowledged (GameServer::reclaim_channels).
    virtual void reclaim_channels(ClientState& cs) = 0;
    /// A NetGUID block for `key` (GameServer::allocate_player_block): one per pile. Not valid: none could be minted. Given back with `release_block`.
    virtual aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) = 0;
    virtual void release_block(const std::string& key) = 0;
};

class CaravanDeploy {
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    /// `Caravan_Spawn_Item`: the item whose use this component answers (CaravanDeployCodec::kItem, which is CaravanMaster::kDeployItem).
    static constexpr uint64_t kItem = aoc::protocol::emit::CaravanDeployCodec::kItem;
    /// `Caravan_Spawn_Item_Empty` ("Caravan Request Beacon"): opens the summon menu for an empty stabled caravan and places it without a node deploy-radius gate, within `kBeaconReachCm` of the player.
    static constexpr uint64_t kEmptyItem = aoc::protocol::emit::CaravanDeployCodec::kEmptyItem;

    /// How far past a node's deploy radius a placement may lie: the client measures from the node's own actor, which stands within a few metres of the catalog's placement
    /// (CityNodeRecord::location, "retail's NLR actor sits within a few metres of this in every open captured", world/city_node_catalog.h) -- so the server, whose copy of the rule is a
    /// net and not the client's own check, gives them: 500 cm. A guess; the captured placements lie 315 and 281 m out against 400 (docs/caravans-master.md A.5), nowhere near the edge.
    static constexpr double kNodeSlackCm = 500.0;
    /// How far from the player a Caravan Request Beacon's placement may lie, which has no node to measure from: the placement cylinder around the pawn, with the client's own
    /// arithmetic -- the floor of the distance across the ground at most the radius plus 5, the difference in height at most half the cylinder's height. The numbers are the
    /// freehold planting reach (FreeholdPlantRules::kCylinderRadiusCm, kCylinderSlackCm, kCylinderHalfHeightCm), which are also the caravan deployable's own cylinder, 1000 x 800, in
    /// the captured 735 of Caravan_Node_RadiusBound (docs/caravans-rpcs.md 3.3, "cylinder 1000x800"); no capture of the beacon's `kEmptyDeployable` 735 carries its own, and it is the same
    /// BP_Caravan_Deployable_C asset.
    static constexpr double kBeaconReachCm = 1000.0;
    static constexpr double kBeaconReachSlackCm = 5.0;
    static constexpr double kBeaconHalfHeightCm = 400.0;
    /// How often a birth that could not finish is tried again, in seconds of the synchronized clock.
    static constexpr double kRetrySeconds = 5.0;

    explicit CaravanDeploy(ICaravanDeploySink& sink) : sink_(sink) {}

    /// The pawn's 167 ServerItemUsed of Caravan_Spawn_Item, the instance `item_instance_id` of the connection's backpack (note_item_use's hook): the placement preview is shown for the
    /// vehicle of the character that waits for exactly that item -- the 286 at the player's own pose (`cs.position_current`, the control yaw `cs.facing_deg`), after the controller's CaravanLaunchNode
    /// block when the node the connection holds (`CaravanViews::launch_node`) is not the node that vehicle was launched at --, and the connection has a preview pending. Every refusal is a line in the log and nothing sent: the connection plays no character, the character drives a wagon (a rider is shown no preview: it gets off first),
    /// its vehicles were not read, none of them waits for this item (another instance, a placed one, one that was never launched), or the server does not know where the player stands.
    void use(ClientState& cs, const std::string& client_key, const std::string& item_instance_id);

    /// Pawn 167 `ServerItemUsed` of `Caravan_Spawn_Item_Empty` ("Caravan Request Beacon"): records the beacon instance for this connection and sends pawn 100
    /// `ClientOpenSummonStabledVehiclePanel(Caravan)` so `WBP_SummonCaravanMenu` opens.
    void use_beacon(ClientState& cs, const std::string& client_key, const std::string& item_instance_id);

    /// Controller 511 `ServerFetchStabledVehiclesByTypeWithRange`: answers with controller 235 `ClientReceiveStabledVehiclesFromFetch` carrying the character's stabled caravans
    /// (filtered to empty ones when `only_empty` and within `fetch_range` when positive, with `FStabledVehicleClientData::bIsEmpty` populated) and `bHasActive`. False for non-Caravan types.
    bool fetch_for_summon(const ClientState& cs, const std::string& client_key, const aoc::protocol::emit::CaravanDeployCodec::FetchByTypeWithRange& request);

    /// Controller 953 `ServerSummonEmptyStabledVehicle`: validates the armed beacon and empty stabled caravan and sends controller 286 `ClientSpawnDeployableActor` for
    /// `CaravanDeployCodec::kEmptyDeployable` (`DeployablePlacementRestrictionType::None`). The beacon is consumed only when the placement (`735`) commits.
    bool summon_empty(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::CaravanGuid& vehicle_guid);

    /// Encodes controller 235 `ClientReceiveStabledVehiclesFromFetch` for `USummonCaravanMenu`, populating `bIsEmpty = (crates.held() == 0)`.
    static aoc::protocol::emit::BunchWriter summon_vehicle_list(const std::vector<StabledVehicle>& vehicles, bool has_active);

    /// The controller's 735 of the connection `client_key`, read (`placement`: nothing when it did not read to its last bit; `payload_bits` is how long it was). True when the connection
    /// has a preview pending -- the 735 is then this component's whatever came of it: placed, or refused with a line in the log and the 136 -- and false leaves it to whoever else owns a
    /// 735 (the wagon's Unstuck is asked first, by the dispatch; a 735 nobody owns is logged as unhandled).
    bool placed(ClientState& cs, const std::string& client_key, const std::optional<aoc::protocol::emit::DeployStateChange>& placement, uint64_t payload_bits);

    /// The pawn's 151 ServerCancelDeployFromItem (never captured: the boats lane's inferred rule, answered with the 136's Success and the preview forgotten). True when the connection had
    /// a preview pending; false leaves the 151 to the log of RPCs nothing answers.
    bool cancel(ClientState& cs, const std::string& client_key);

    /// The pawn's 151 as the dispatch hands it: its parameter bits, from the bit `pos` up to the absolute bit `end` (the block's whole payload). It is a CANCEL only when
    /// DeployableCodec::read_cancel_exact takes the payload whole (`[present][5 bits]`, docs/rpc-parameter-wire.md; the reviewer review CR4a, finding 6): anything else is not the client's cancel, the line in the log says so
    /// and the preview STAYS. A cancel is `cancel`'s; with no preview up it is ignored, with a line, as before.
    void cancel_from_wire(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t end, size_t pos);

    /// The connection is gone (or starts again): its pending preview is forgotten. The piles stand: they are the vehicles'.
    void forget(const std::string& client_key);

    /// The vehicle `vehicle_guid` has been DELETED -- "I would like to delete any active or deploying vehicles", the Caravan Master's reset (docs/caravans.md M7.4 slice 5 part 1), whose
    /// transaction deleted its row already -- and what stands for it here is dropped: a construction pile it has (placed, not born: or born but not yet stood, its birth being retried) is over
    /// without a wagon -- its views are closed where they are whole at once and the rest by the ticks, as a born pile's are, and its block goes back once nobody has one, and it is never born --
    /// and a placement preview a connection holds for it is cleaned up on the client (the 136's Success) and forgotten. True when a pile or a preview was dropped; false when nothing here
    /// stood for the vehicle (one that waits for its item with no preview up, an Active wagon, a Stabled vehicle).
    bool drop(::ClientTable& clients, const std::string& vehicle_guid);

    /// A restart: stands the pile of every vehicle of `vehicles` that is placed -- WaitingDeploy, no deploy item, with its place and due time (the rows `StabledVehicleStore::load_world`
    /// reads) -- at the place the row says, to be born when it is due, which a due time already past makes the next tick. Says how many stood. A vehicle that cannot stand is left out and
    /// logged. The Active vehicles of the same list are CaravanService::restore's.
    size_t restore(const std::vector<WorldVehicle>& vehicles);

    /// A login: the stored vehicles of the character `character_id` (`character_name` on its nameplate) were READ (CharacterPersistence::restore) and are `vehicles`. The pile of every one of them that is placed
    /// and has none stands now, as after a restart (`restore`; a pile that stands is left alone). A placement whose transaction committed and whose outcome could not be read leaves its row placed with no pile --
    /// CharacterPersistence::place_vehicle answered "nothing changed", and `placed` let the pile go --, and until this the server's start was the only thing that would stand it (the review of the caravans, 2026-10-05, C1).
    size_t vehicles_read(const std::string& character_id, const std::string& character_name, const std::vector<StabledVehicle>& vehicles);

    /// Every call of the combat loop: the piles whose time is up are born (on every call: the 118 s are not the world objects' cadence's business). Then, on the world objects' cadence
    /// (`tick_ms`), for every connection in the world: the controller's launch node, once per session; the piles it has open and no longer needs are closed -- the born ones, and those
    /// its player has left behind (1.25 times the radius) --; an open still in flight is pushed; and up to `opens_per_tick` piles newly in reach are opened. `radius_cm` is the open
    /// radius (GameServer's world_object_radius_cm_).
    void tick(::ClientTable& clients, double radius_cm, int tick_ms, int opens_per_tick, TimePoint now = std::chrono::steady_clock::now());

    /// How many piles stand (placed deployables whose wagon is not yet born, and born or dropped ones whose views are still being closed). (The tests' view: no production code calls it.)
    size_t standing() const { return piles_.size(); }
    /// Whether the vehicle `vehicle_guid` has a pile that is not over yet: not born and not dropped. (The tests' view: no production code calls it.)
    bool waiting(const std::string& vehicle_guid) const;
    /// Whether the connection has a preview pending, and the vehicle's guid it is for (empty when none). (The tests' view: no production code calls it.)
    std::string preview_of(const std::string& client_key) const;
    /// Whether the connection has a preview pending. The dispatch asks it for the pawn's 151: one with no caravan preview up is the boats lane's
    /// (game_server.cpp, docs/boats.md 5 "One router with the caravans"), which answers it with the 136 even when it holds none either.
    bool has_preview(const std::string& client_key) const { return previews_.count(client_key) != 0; }
    bool has_armed_beacon(const std::string& client_key) const { return beacons_.count(client_key) != 0; }

private:
    /// A connection's preview: the vehicle and the item it is for (`beacon` distinguishes a Caravan Request Beacon summon from a Caravan Master launch item).
    struct Preview {
        std::string vehicle_guid;
        std::string item_id;
        bool beacon = false;
    };
    /// A deployable that stands.
    struct Pile {
        StabledVehicle vehicle;                       // the vehicle it will become: WaitingDeploy, placed
        std::string character_id;                     // whose it is (the row's owner)
        std::array<uint32_t, 4> owner_guid{};
        std::string owner_name;
        aoc::protocol::emit::CaravanPile wire;        // what its open says: the actor, the place, the owner, the timer
        std::string block_key;                        // its NetGUID block at the sink
        bool activated = false;                       // the row is Active (the birth's first step went through)
        bool born = false;                            // the wagon stands: the pile waits only for its views to close
        bool dropped = false;                         // its vehicle was deleted (the Caravan Master's reset): no wagon will stand, and the pile waits only for its views to close
        double retry_at = 0;                          // synchronized seconds: a birth that failed is tried again then

        /// When its wagon is due, on the synchronized clock: the row's `deploy_due_at`.
        double due() const { return vehicle.placed ? vehicle.placed->due_at : 0.0; }
        /// The pile is over -- its wagon stands, or its vehicle is gone -- and is shown no more: it waits only for its views to close.
        bool over() const { return born || dropped; }
    };

    /// The pile of `vehicle` (WaitingDeploy, placed) for the character `character_id`/`owner_guid`/`owner_name`: its NetGUID block and its wire values, and a check that this wire can say it.
    /// Returns its actor's ObjectId; 0, with `why`, when it cannot stand (no block, a place outside the world, a name that is not ASCII) -- the block goes back then.
    uint64_t raise(const StabledVehicle& vehicle, const std::string& character_id, const std::array<uint32_t, 4>& owner_guid, const std::string& owner_name, std::string& why);
    /// The wire values of a pile whose block is `block`.
    static aoc::protocol::emit::CaravanPile wire_of(const aoc::protocol::PlayerNetGuidBlock& block, const DeployedAt& at, const std::string& owner_name,
                                                    const std::array<uint32_t, 4>& owner_guid);

    /// The 136 with `status`, to the connection; logged when it could not be sent.
    void answer(const std::string& client_key, const std::string& who, uint8_t status);
    /// A refusal of a placement: the log line and the 136; the preview stays.
    void refuse(const std::string& client_key, const std::string& who, uint8_t status, const std::string& why);

    /// The pile's views on every connection closed where they are whole (the ones mid-delivery are closed by a later tick); `why` is the log's word for it.
    void close_views(::ClientTable& clients, uint64_t actor, const char* why);
    /// The pile is due: the row, the wagon, the SpawnedVehicle, the views. Every step is idempotent, so a birth that cannot finish is asked for again.
    void birth(::ClientTable& clients, Pile& pile, double clock);
    /// The connection's open of `pile` on `channel`.
    void open(ClientState& cs, const std::string& client_key, const Pile& pile, uint32_t channel);
    /// The controller's launch node, once per session: the node of the character's vehicle that waits to be placed, or nothing to say.
    void sync_launch_node(ClientState& cs, const std::string& client_key);

    ICaravanDeploySink& sink_;
    std::map<std::string, std::string> beacons_; // armed Caravan Request Beacon instance id by client key
    std::map<std::string, Preview> previews_;   // by client key
    std::map<uint64_t, Pile> piles_;            // by actor ObjectId
    size_t raised_ = 0;                         // the count its block keys are made of; never goes back
    TimePoint next_tick_{};
};

}  // namespace aoc::net
