#pragma once
// ============================================================================
//  features/caravans/net/caravan_collect.h
//
//  The wagon's Collect Cargo button (docs/caravans.md M7.3 "Collect Cargo"; the wire is CaravanCollectCodec's, whose header says what retail does and in which packets): a crate that lies near the driver's wagon is
//  picked up INTO the wagon's crate store. CaravanService owns the wagons and says who drives which; this owns the ability's rules, the pick-up and what the client is sent of both. A component beside the service with
//  a sink of its own (ICaravanCollectSink, which GameServer implements with a thin relay), because the service is already two thousand lines and the flow has rules and tests of its own. It holds nothing: the cooldown and
//  the open list are the wagon's (`CollectState`, in CaravanService::Wagon), and the one wagon and the one driver a call concerns are handed in with it, so that two services in two processes can never share a cooldown.
//
//  THE TRIGGER (`trigger`) is the driver's press of slot 4. Refused, each with its reason in the log and nothing sent, in this order: a connection that plays no character; a wagon that is not the character's own; a
//  wagon under construction (a conversion running); an Unstuck in progress (its cast or its preview); the cooldown's 3 s. Otherwise it is answered as retail answers it (pkt260 and pkt261): the list of the crates near the
//  wagon (the 234: the wagon's own record and the crates, nearest first) and the ability's cooldown on the wagon's AbilityComponent, in that order; the cooldown is the wagon's, in memory like the wagon.
//
//  WHAT "NEAR" IS is the server's: no capture holds a crate's place and no design file the ability's area (design/ability-aim.json: ground, cursor, range 0 -- the point is the caster's own --, area_decal_range unknown).
//  A crate is near when it lies within `kReachCm` of the wagon's own place, 3-D, as the pick-up by hand measures from a crate (CrateDropSettings::pickup_reach_cm), and nobody is picking it up by hand at the moment: 1500 cm,
//  the sphere of the caravan's other area ability (Caravan_RepulsorBlast, design/ability-targeting.json: volume_reach 1500; Caravan_HealingAura's is 1000). A GUESS, flagged: wrong looks like a crate that lies beside the
//  wagon and is not in the list (the reach is too small) or crates the player did not mean (too large). At most `kMaxListed` are listed, nearest first. Nothing near is a list with no crate in it (an empty TArray: not
//  captured) and the cooldown all the same.
//
//  THE PICK (`pick_up`) is the client's 990, which names the crate by its CrateGuid. Refused, with the reason in the log and nothing changed, in this order: no character; a wagon that is not the character's own; a dead
//  character; no crate named; no crate with that CrateGuid on the ground; a crate somebody is picking up by hand; a crate farther than `kReachCm` from the wagon NOW (its place, not where it stood when the list was sent);
//  a store with no free slot; a crate that cannot be told on the wire. The wagon is the one the connection DRIVES: the service refuses a 990 from a connection that drives none before it gets here.
//
//  ONE TRANSACTION, THEN THE GROUND. The crate's instance becomes a row of the wagon's vehicle with the complete new store as `next` -- the first free slot filled, every other slot as it was --, and, for a crate that
//  has one (`GroundCrate::stored`: a crate on the ground is a row of item.ground_crates, #646), its row of the ground taken in the SAME transaction (ICaravanCollectSink::store: CharacterPersistence::store_vehicle_crates_with_rows,
//  whose `rows` companion is GroundCrateStore::take; the instance registry refuses a crate in both tables at COMMIT, and a row that is not there -- another pick-up got there first -- refuses the whole move, the stale crate staying in memory until a pick-up by hand finds its row gone or its time is up) -- and ONLY AFTER the commit does anything
//  else change: the wagon's copy of the store takes what the sink says the database holds (`CaravanCargo` adopts it the same way: a writer other than the F window that leaves the copy alone would have the next F move
//  compute its `next` from a store without the crate, and `write_crates` replaces the rows whole, so it would DELETE the crate collected -- docs/caravans.md "What blocks Collect Cargo and Turn In"), the ground lets go of
//  the crate (ICaravanCollectSink::lift: the cargo actor is closed on every connection with reason Destroyed, as the pick-up by hand's finish does), and the driver is told. A transaction that fails leaves the crate on
//  the ground and the store as the database holds it; an unknown outcome is healed by the persistence, once, and the answer is what the database then says. An outcome that could not be READ AGAIN either
//  (`CrateStored::unresolved`, the reviewer review CR4b) is no refusal: the crate may be a row of the vehicle already, and the ground -- which holds a crate with no row of its own in no table and no registry entry -- would let it be picked up by hand
//  and sold twice, so the ground lets go of it, in memory (a row of item.ground_crates went with a commit and stays after a rollback, for the next start to stand), loudly, and the driver is told nothing.
//
//  WHAT THE DRIVER IS SENT after the commit, in the capture's order (pkt434): the crate container of the wagon made known to its pawn if no F window ever made it (`container_ready`: the 236 names it, and retail's session
//  had opened it before the capture began), then the 236 that ADDS the crate to the container's slot -- CaravanCargoCodec::added, with the "Acquired" toast of every item a server hands over (GameServer::loot_toast) --; an Add
//  that cannot be sent is replaced by the whole store (the 108), as the F window's is. Nobody else is told: only the owner has the container. The client's 438 that follows closes the list (`close_list`).
//
//  NOT BUILT, and said so: the crowbar's break-open, a killed caravan's cargo actor, another player's wagon, and the removal of the cooldown's entry at its end (retail sends it 3.0 s after the entry began; the conversions'
//  and the Unstuck's are never removed either).
// ============================================================================
#include "features/caravans/data/crate_store.h"
#include "features/caravans/data/stabled_vehicle.h"
#include "features/caravans/net/crate_move.h"
#include "features/caravans/net/wagon_driver.h"
#include "features/caravans/wire/caravan_collect_codec.h"
#include "items/inventory.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/item_storage_event_codec.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// A crate on the ground, as the component sees it (GameServer's world::DroppedCrate): the item exactly as it was on the back, and where it lies.
struct GroundCrate {
    /// This server's own number for it, never reused: what `lift` names.
    uint64_t serial = 0;
    aoc::items::ItemInstance item;
    /// Where it lies, centimetres (DroppedCrate::landing.spawn: the place its open puts it, which the pick-up by hand measures from).
    std::array<double, 3> at{};
    /// The name of the character that dropped it, for the log.
    std::string dropped_by;
    /// The connection that is picking it up by hand, while one is.
    std::optional<std::string> picker;
    /// The crate has a row in item.ground_crates (DroppedCrate::stored): the transaction that stores it in the wagon takes that row too. False for a crate with no row (a memory-only dropper's bags).
    bool stored = false;
};

class ICaravanCollectSink {
public:
    virtual ~ICaravanCollectSink() = default;

    /// The synchronized clock (GameServer::synchronized_seconds) the cooldown's entry is stated on: the clock every cooldown and effect the client holds is on.
    virtual double effect_seconds() = 0;

    /// One reliable RPC on the controller's channel of the connection `client_key` (GameServer::send_controller_rpc): the list (234) and the Add (236). False when it could not be sent.
    virtual bool controller_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// One reliable RPC on the character's own pawn (GameServer::send_pawn_rpc): the 108 that replaces an Add that did not go. False when it could not be sent.
    virtual bool pawn_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// One block on the wagon's channel `channel` of the connection, unreliably (GameServer::send_unreliable_block): the cooldown's entry.
    virtual bool wagon_unreliable(const std::string& client_key, uint32_t channel, const aoc::protocol::emit::BunchWriter& block) = 0;

    /// The crate container of the wagon `actor` is known to the connection's pawn and named as its active storage, made so -- the class exported, OwnerInfo naming it, the container created -- when no F window
    /// has done it (CaravanService::cargo_container_ready, CaravanCargo::announce_container). False when it could not be: the Add is then not sent.
    virtual bool container_ready(const std::string& client_key, uint64_t actor) = 0;

    /// Every crate on the ground, in the order of their serials (GameServer's `dropped_crates_`).
    virtual std::vector<GroundCrate> ground() = 0;
    /// The ground lets go of the crate `serial` for the reason `why`: it is closed on every connection that has it (reason Destroyed), its NetGUID block given back, and forgotten
    /// (GameServer::remove_dropped_crate, the one the pick-up by hand's finish ends with).
    virtual void lift(uint64_t serial, const std::string& why) = 0;

    /// The crate's arrival, in ONE transaction: the rows of the vehicle `vehicle_guid` -- of the character the connection plays, never of the connection's key -- become `next`
    /// (CharacterPersistence::store_vehicle_crates_with_rows) and, when `ground_row` names an instance, that crate's row of item.ground_crates is taken in the same transaction (the `rows` companion:
    /// GroundCrateStore::take, whose GroundCrateGone for a row that is not there refuses the move). `store` is what the database holds afterwards. Nothing is told to the client.
    virtual CrateStored store(const std::string& client_key, const std::string& vehicle_guid, const CrateStore& next, const std::optional<std::string>& ground_row) = 0;

    /// The toast of an item handed over, of `type` (LootCalloutWire::kLoot): its display name and rarity's style, as retail writes it (GameServer::loot_toast).
    virtual aoc::protocol::emit::LootCalloutWire loot_toast(const aoc::protocol::emit::PlainItemWireState& item, uint8_t type) = 0;
};

/// What a wagon keeps of its Collect Cargo.
struct CollectState {
    using TimePoint = std::chrono::steady_clock::time_point;

    /// The cooldown's end: nothing may be collected before it (the clock's epoch while none runs).
    TimePoint ready_at{};
    /// The list (234) has gone out and the client's 438 has not closed it.
    bool listing = false;

    bool cooling(TimePoint now) const { return now < ready_at; }
};

/// The wagon a call concerns, as the service hands it over: the facts the rules decide on, and the pieces the call may change.
struct CollectWagon {
    aoc::protocol::emit::FIntrepidNetworkGUID actor;   // the wagon's own: its AbilityComponent and its crate container are its offsets
    std::array<uint32_t, 4> owner_guid{};
    std::string owner_name;
    std::array<double, 3> at{};                        // where it stands now, centimetres: the driver's newest move
    uint32_t channel = 0;                              // its channel on the driver's connection
    bool under_construction = false;                   // a conversion is running
    bool unstuck_in_progress = false;                  // the Unstuck's cast is running or its preview is up
    StabledVehicle& vehicle;                           // the record it stands for: its guid, its parts and its crate store, which a pick-up replaces
    uint32_t& cooldown_key;                            // the AbilityComponent's Cooldowns key as last sent, which the cooldown's entry advances
    CollectState& state;
    bool turning_in = false;                           // a turn-in is pending or the wagon fades after it (M7.6, CaravanTurnIn): nothing is collected into a vehicle that is going into the stable
};

class CaravanCollect {
public:
    using TimePoint = CollectState::TimePoint;

    /// How far from the wagon a crate is "near": see the header. A guess.
    static constexpr double kReachCm = 1500.0;
    /// How many crates the list holds at most: the nearest. Retail's own limit is unknown; the list is a window of the client's, and sixteen are more than the three slots of a Basic caravan can take.
    static constexpr size_t kMaxListed = 16;

    explicit CaravanCollect(ICaravanCollectSink& sink) : sink_(sink) {}

    /// Why Caravan_CollectCargo may not be pressed on `wagon` by `driver` at `now`; empty when it may.
    static std::string why_not(const CollectWagon& wagon, const std::optional<WagonDriver>& driver, TimePoint now);

    /// The driver's press at `now`: refused (and logged) for the reason `why_not` gives, or the list of the crates near the wagon and the ability's cooldown are sent, the cooldown begins and the list is open.
    void trigger(const std::string& client_key, const std::optional<WagonDriver>& driver, const CollectWagon& wagon, TimePoint now);

    /// The client's 990 naming the crate `crate_guid` (its CrateGuid; the zero guid is a parameter left unwritten): refused for a reason of the header's list, or the crate is in the wagon's store -- one
    /// transaction --, gone from the ground and added to the container on the driver's client, in that order.
    void pick_up(const std::string& client_key, const std::optional<WagonDriver>& driver, const CollectWagon& wagon, const std::array<uint32_t, 4>& crate_guid);

    /// The client's 438: the list is closed. True when one was open (and says so in the log); false leaves the 438 to whoever else's it is.
    static bool close_list(CollectState& state, const std::string& who, uint64_t actor);

private:
    ICaravanCollectSink& sink_;
};

}  // namespace aoc::net
