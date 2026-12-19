#pragma once
// ============================================================================
//  features/caravans/net/caravan_turn_in.h
//
//  The wagon's Vehicle_TurnIn button (docs/caravans.md M7.6 "Turn In"; the wire is CaravanTurnInCodec's, whose header says what retail does and in which packets): a caravan that stands at a node that takes caravans
//  is put back into the stable AT THAT NODE, and about twelve seconds later its driver is set down, the wagon fades and goes. It is the one way a caravan in the world returns to the stable (the user, 2026-10-03: "when the
//  player gets to another node location to turn in the caravn thats when it can go into the stable", "you can turn it back into the same node it was launched from", "we want it to stay in the world, dont move it back to the
//  stable, thats one way they can cheat as the player": docs/caravans-master.md C.8): not a disconnect, not a restart, not getting off, not a conversion, not `!caravan clear`.
//
//  CaravanService owns the wagons, says who drives which and does what happens to a wagon -- the ride's teardown, the views' blocks, the retirement; this owns the button's rules and what the owner's client is sent of it. A
//  component beside the service, as CaravanCollect is, with a sink of its own (ICaravanTurnInSink: the nodes, the transaction, the Caravan Master's containers) and the service's own sink for the sends it shares. It holds
//  nothing: the countdown is the wagon's (`TurnInState`, in CaravanService::Wagon), and the one wagon and the one driver a call concerns are handed in with it, so that two services in two processes can never share a turn-in.
//
//  THE PRESS (`trigger`) is accepted only when ALL of these hold, each refusal a line in the log and a callout (the way the Caravan Master tells its refusals: EStabledVehicleErrorType has no carrier in the SDK, so a callout is a
//  GUESS) and nothing changed, nothing sent but the callout: a connection that plays a character; the wagon is that character's own; the character is alive; no turn-in is pending (a second press is IGNORED, with a line: the
//  turn-in is idempotent); the vehicle is Active; no conversion is running and no Unstuck is in progress; the wagon stands within the turn-in radius of a node that takes Caravans at the level it is at now
//  (`find_node`); and the character has room for the vehicle at that node (the purchase's per-node limit, AOC_STABLED_CARAVANS_PER_NODE). The server adds NO exclusion of the node the vehicle was launched from. The client's own
//  gate, `VehicleMayTurnIn(GetOwner())`, is native (protocol-analyzed 2026-10-04: docs/caravans-turn-in.md B.2; it can disable the button on the client); these are the server's own checks, and the client's is not enough.
//
//  WHICH NODE, AND HOW FAR. The nodes the sink lists (`ICaravanTurnInSink::nodes`: the server's catalog, each with its row of the CacheDB-derived table, data/node_turn_in.h, and its level now) that take caravans, are at least at
//  their MinimumLevelToTurnInCaravan and have the wagon within their radius -- measured across the ground, in x and y, from the node's own placement, as the deploy radius is (CaravanDeploy) -- plus `kNodeSlackCm`, are
//  candidates, and the nearest is the one. None: the refusal names the node nearest the wagon and why it does not take it. The slack is 500 cm, the deploy radius's: the client measures from the node's own actor, which
//  stands within a few metres of the catalog's placement, and the server's copy of the rule is a net and not the client's own check. A GUESS (docs/caravans-turn-in.md B.2: the predicate's body, its distance origin and its
//  dimensions are probes).
//
//  THE COUNTDOWN. An accepted press sends the owner the 282 -- the toast, written Caravan_Basic -- and every connection that has the wagon open bIsTurningIn and the interactable's inputs, every one Busy, in retail's
//  order (pkt46), and the turn-in is pending until `kSetDownAfterToastSeconds` later: the capture's measured 11.865689 s from the toast to the set-down (the design data's TurnInDelay of 11 s is the alternative, flagged
//  in the codec). The driver rides on meanwhile. The countdown is the server's own, in memory: a restart inside it loses it and the vehicle stays Active; a disconnect of the owner inside it changes nothing.
//
//  THE COMPLETION (`complete`, at the due time), in this order: the wagon is checked once more -- still the vehicle's Active wagon, still inside a node's radius at its level now (the SDK names a MovementCallback and a
//  DamageCallback on UCaravanVehicleComponent; what they do is not known, and a wagon driven out of the radius during the countdown abandons the turn-in: bIsTurningIn false, the inputs given back, a callout, nothing stored)
//  -- and THE DATABASE FIRST: the vehicle's row becomes Stabled at the node in one compare-and-set (ICaravanTurnInSink::turn_in), memory after the commit. A refused transaction abandons the turn-in the same way and the wagon
//  stays Active, untouched. A transaction whose outcome could not be read at all (`unresolved`: it may have committed, and the database cannot say) is neither done nor abandoned: the wagon STAYS in its turn-in -- bIsTurningIn and the
//  Busy inputs stand -- and the service asks the database about the vehicle's row every 5 s (`reread`): Stabled completes it as done, anything else abandons it as a refusal does, a vehicle that is gone retires the wagon without a
//  delete, a database that cannot be read is waited for (the reviewer review CR4b, finding D). Only after the commit does the world follow (the service): the driver is set down by the ride's own teardown with the wagon's blocks of the capture's pkt793 in place of the hand-back's
//  (`set_down`), FadeStart goes to every view, and the owner's client is told (`hand_over`), in the capture's order (pkt830): OwnerInfo naming the vehicle's container at the node and clearing the active storage, the NEW
//  container, the DESTROY of the wagon's own container, the 236 Add of each crate the store holds. The Caravan Master's window lists the vehicle at the node from then on, and Pack Crates takes the crates out of it:
//  THE CRATES STAY IN THE VEHICLE'S ROWS (the client's "new container" is a network object and not a place: docs/caravans-turn-in.md C.1, C.2). About `kCloseAfterSetDownSeconds` after the set-down (`closed`) the owner's
//  pawn is sent SpawnedVehicle cleared and the 370, the wagon leaves the service without a row deleted, and its channels close.
//
//  NOT HERE, and said so: the caravan event (the quest, alignment and toast blocks of the 11 open bodies of docs/caravans-turn-in.md A.3, A.4), the FTUE pair, the Market crate sale and its price branch (the turn-in itself
//  pays nothing), Collect Cargo's list closing, the boats' turn-in (redac's lane: a harbour that takes Boats takes them there), the PvP defender and attacker views, what an observer's client is sent (no capture: the fixtures
//  are the owner's -- the observers get the turning flag and the Busy inputs at the press and FadeStart at the set-down).
// ============================================================================
#include "features/caravans/data/commit_outcome.h"
#include "features/caravans/data/stabled_vehicle.h"
#include "features/caravans/net/wagon_driver.h"
#include "features/caravans/wire/caravan_turn_in_codec.h"
#include "net/connection/client_state.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

class ICaravanSink;

/// A node that may take a caravan back, as the server knows it now: its row of data/node_turn_in.h, its placement in the server's catalog and its level at this moment.
struct TurnInNode {
    uint64_t record = 0;               // the CityNodeRecord's guid: the vehicle's `stabled_node` afterwards
    std::string name;                  // for the log
    std::array<double, 3> centre{};    // CityNodeRecord::location, centimetres
    double radius_cm = 0;              // LIVESTREAM_CaravanTurnInRadius
    bool takes_caravans = false;       // VehicleTypesAccepted holds Caravan
    uint8_t minimum_level = 0;         // MinimumLevelToTurnInCaravan, an ENodeLevel
    std::optional<uint8_t> level;      // the node's level now; none when the server holds none for it (read as 0, Wilderness)
};

class ICaravanTurnInSink {
public:
    virtual ~ICaravanTurnInSink() = default;

    /// Every node the server's catalog holds that the turn-in table has a row for, with its level now (GameServer::caravan_turn_in_nodes). A node the catalog or the table does not hold is not here, and takes nothing.
    virtual std::vector<TurnInNode> nodes() = 0;
    /// How many caravans one character may keep stabled at one node (AOC_STABLED_CARAVANS_PER_NODE): the purchase's limit.
    virtual uint32_t vehicles_per_node() = 0;
    /// The character's stabled vehicles as read at login and kept since (CharacterPersistence::vehicles); nothing when that read has not been made or failed. The connection `client_key` plays the character.
    virtual std::optional<std::vector<StabledVehicle>> vehicles(const std::string& client_key) = 0;
    /// What the transaction did. Anything but `done` stored nothing that the answer does not say (`healed`: an outcome that was unknown was read again) -- except `unresolved`: the vehicle's row may be Stabled already, and nothing
    /// says so. `done` is false, as for a refusal, and the vehicle is NOT known to be Active: the turn-in is neither done nor abandoned.
    using TurnedIn = CommitOutcome;
    /// The vehicle `vehicle_guid` of the character whose FGuid is `owner` becomes Stabled at `node`, ONE compare-and-set on its row (CharacterPersistence::turn_in_vehicle), for the character whether or not it is connected;
    /// the character's list follows only after the commit. The per-node limit is the transaction's own.
    virtual TurnedIn turn_in(const std::array<uint32_t, 4>& owner, const std::string& vehicle_guid, uint64_t node) = 0;
    /// The character's stabled vehicles READ AGAIN from the database, once, now (CharacterPersistence::reread_vehicles): how a turn-in whose outcome could not be read (`TurnedIn::unresolved`) is settled -- the vehicle's own row is among
    /// them, and the persistence's list is the one just read, its gate open again. For the character `owner` whether or not it is connected. Nothing when they could not be read: the outcome is still unknown.
    virtual std::optional<std::vector<StabledVehicle>> reread_vehicles(const std::array<uint32_t, 4>& owner) = 0;
    /// A line of text in the middle of the screen (GameServer::send_trade_callout): how a refusal is told. False when it could not be sent.
    virtual bool callout(const std::string& client_key, const std::string& text) = 0;

    /// The stabled vehicle's container on the owner's client, in the capture's order (CaravanMaster::turned_in): a NEW container for `vehicle` -- already Stabled at `node` in the list --, OwnerInfo naming it with every other
    /// container the connection holds for that node (and clearing the active storage when `clear_active`), and the DESTROY of the wagon's own container `wagon_container`. The new container's NetGUID; nothing when it could
    /// not be made, and then the crates are not added.
    virtual std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> stabled_container(const std::string& client_key, const StabledVehicle& vehicle, uint64_t node,
                                                                                       const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& wagon_container, bool clear_active) = 0;
};

/// What a wagon keeps of its turn-in.
struct TurnInState {
    using TimePoint = std::chrono::steady_clock::time_point;

    /// Accepted, not yet done: the driver rides on until `due`.
    struct Pending {
        uint64_t node = 0;           // the node record the vehicle will be stabled at
        std::string node_name;       // for the log
        TimePoint accepted{};        // the press
        TimePoint due{};             // accepted + the measured delay: the set-down, and the transaction just before it
        std::string owner_key;       // the connection that pressed the button
        /// The transaction at the due time ended in an outcome that could not be read (`Completion::unresolved`, the reviewer review CR4b, finding D): the turn-in is neither done nor abandoned. The wagon stays in it -- bIsTurningIn and the Busy
        /// inputs stand, the driver rides on, `node` is the node the transaction was for -- and the service asks the database about the vehicle's row every `CaravanTurnIn::kReadRetrySeconds` (`next_read`) until it answers.
        bool unresolved = false;
        TimePoint next_read{};       // when the row is asked about next
        TimePoint warned_at{};       // when the log last said the row cannot be read: once a minute
    };
    /// Done: the vehicle is in the stable, the driver is down and the wagon fades until `close_at`, when it goes.
    struct Retiring {
        uint64_t node = 0;
        std::string node_name;
        TimePoint set_down{};
        TimePoint close_at{};
        double fade_start = 0;   // the world-clock second FadeStart named: a view whose open was still going out at the set-down is owed it with the state (CaravanService::state_block)
    };
    std::optional<Pending> pending;
    std::optional<Retiring> retiring;

    /// A turn-in is under way (accepted and not done, or done and the wagon fading): the wagon is not to be ridden, opened to a new viewer, loaded or sent any other ability.
    bool active() const { return pending.has_value() || retiring.has_value(); }
};

/// The wagon a call concerns, as the service hands it over: the facts the rules decide on and the pieces a call may change.
struct TurnInWagon {
    aoc::protocol::emit::FIntrepidNetworkGUID actor;   // the wagon's own
    std::array<uint32_t, 4> owner_guid{};
    std::string owner_name;
    std::array<double, 3> at{};                        // where it stands now, centimetres: the driver's newest move
    bool under_construction = false;                   // a conversion is running
    bool unstuck_in_progress = false;                  // the Unstuck's cast is running or its preview is up
    const StabledVehicle& vehicle;                     // the record it stands for: its guid, template, state and the crate store the owner is told of
    TurnInState& state;
};

class CaravanTurnIn {
public:
    using TimePoint = TurnInState::TimePoint;

    /// How far past a node's radius a wagon may stand and still be turned in: 500 cm, the deploy radius's own slack (CaravanDeploy::kNodeSlackCm). A guess: see the header.
    static constexpr double kNodeSlackCm = 500.0;
    /// How often the row of a turn-in whose outcome could not be read is asked about, in seconds: a modest cadence, the one `CaravanService::kSaveRetrySeconds` and `CaravanRestore` keep. The log says the row cannot be read once a minute.
    static constexpr double kReadRetrySeconds = 5.0;
    static constexpr double kReadWarnSeconds = 60.0;

    CaravanTurnIn(ICaravanSink& wagon_sink, ICaravanTurnInSink& sink) : wagon_sink_(wagon_sink), sink_(sink) {}

    /// The node a wagon at `at` is turned in at: the nearest of `nodes` that takes caravans, is at its minimum level and has the wagon within its radius and the slack. `node` is null, and `why` says why, when none is: the nearest node's
    /// own reason (it takes no caravans, its level is too low, the wagon is past its radius), or that the server knows no node. `apart_cm` is the distance across the ground to the chosen -- or the nearest -- node.
    struct Found {
        const TurnInNode* node = nullptr;
        double apart_cm = 0;
        std::string why;
    };
    static Found find_node(const std::vector<TurnInNode>& nodes, const std::array<double, 3>& at);

    /// Why a turn-in may not start for `wagon` by `driver`; empty when it may. In this order: no character; not the wagon's own; the character is dead; the vehicle's turn-in is done already; a turn-in is pending (the duplicate:
    /// ignored); the vehicle is not Active; a conversion is running; an Unstuck is in progress.
    static std::string why_not(const TurnInWagon& wagon, const std::optional<WagonDriver>& driver, TimePoint now);

    /// The driver's press at `now`: refused, ignored or accepted as the header says. Accepted: the 282 is sent to `cs` (the controller), the turn-in is pending in `wagon.state`, and the blocks every connection that has the
    /// wagon open is to be sent -- bIsTurningIn true, the inputs Busy -- are returned for the service to send. Nothing is returned for a refusal.
    std::optional<aoc::protocol::emit::BunchWriter> trigger(ClientState& cs, const std::string& client_key, const std::optional<WagonDriver>& driver, const TurnInWagon& wagon, TimePoint now);

    /// What the due time found. `done`: the vehicle is Stabled at the node, in the database and in memory. Otherwise the turn-in is abandoned (the component has said why in the log; `why` is the reason) and nothing was
    /// stored. `healed`: the transaction's outcome was unknown and was read again.
    struct Completion {
        bool done = false;
        bool healed = false;
        /// The transaction's outcome was unknown and the database could not be read again either (`CommitOutcome::unresolved`, the reviewer review CR4b, finding D): the vehicle's row may be Stabled already. The turn-in is
        /// neither done nor abandoned -- `done` is false, and nothing was said to anybody -- and the service waits for the database (`reread`). `node` and `node_name` are the node the transaction was for.
        bool unresolved = false;
        std::string why;
        uint64_t node = 0;        // done: the node record the vehicle is Stabled at -- the nearest that takes it at the due time, which is the press's unless the wagon was driven on
        std::string node_name;
    };
    /// At the due time, `wagon.state.pending` set: the wagon is checked once more -- still the vehicle's Active wagon, still inside a node's radius at its level now (the node it was accepted at, or another it now qualifies at: the
    /// nearest decides, as at the press) -- and the database is asked FIRST, in one compare-and-set. It does not touch the wagon or its client.
    Completion complete(const TurnInWagon& wagon, TimePoint now);

    /// What the database says of the vehicle of a turn-in whose outcome could not be read (`Completion::unresolved`): the character's vehicles read again through the sink, once, and this wagon's vehicle among them.
    /// `Unreadable`: they could not be read -- the outcome is still unknown. `Stabled`: the row says Stabled, at `node` -- the transaction committed. `NotStabled`: the row is there and is not Stabled, in `state` -- it did not. `Gone`: the
    /// character has no such vehicle any more. `vehicles` is the whole list as it was read (for every row but `Unreadable`), which the service brings the wagons' stores to (CaravanService::vehicles_read).
    struct Reread {
        enum class Row { Unreadable, Gone, Stabled, NotStabled };
        Row row = Row::Unreadable;
        uint64_t node = 0;
        uint8_t state = 0;
        std::vector<StabledVehicle> vehicles;
    };
    Reread reread(const TurnInWagon& wagon);

    /// The turn-in is abandoned for `why` (the radius, the node, the database): the blocks that take bIsTurningIn back and give the interactable's inputs back, for the service to send to every view, and the owner -- the
    /// connection `owner_key`, when there is one -- is told by a callout. A GUESS: nothing in a capture shows an abandoned turn-in.
    aoc::protocol::emit::BunchWriter abandon(const TurnInWagon& wagon, const std::string& owner_key, const std::string& why);

    /// The set-down's blocks (pkt793), for the vehicle that is Stabled now: `driver` -- the wagon released where it stands, RiderPtr cleared, the ride input's guids given back to the owner and FadeStart -- in place of the
    /// dismount's hand-back, and `views` -- FadeStart alone -- for every other connection that has the wagon open. FadeStart is the world clock (ICaravanSink::world_seconds: the game state's own) plus the capture's 5 s.
    struct SetDown {
        aoc::protocol::emit::BunchWriter driver;
        aoc::protocol::emit::BunchWriter views;
        double fade_start = 0;   // the world-clock second the fade starts at
    };
    SetDown set_down(const TurnInWagon& wagon);

    /// The owner's client is told what the capture's pkt830 tells it, after the commit: the container the vehicle has in the stable (ICaravanTurnInSink::stabled_container: OwnerInfo, the NEW container, the DESTROY of the wagon's
    /// own, in that order), and then the 236 Add of each crate the vehicle's store holds into it, one for each, no toast, the instigator nobody. `wagon.vehicle` is the vehicle as the database holds it now. Nothing is sent
    /// to a client that holds no container of the wagon's and never opened its window (the destroy and the clear are skipped), but the new container is made for it all the same.
    void hand_over(ClientState& cs, const std::string& owner_key, const TurnInWagon& wagon, uint64_t node);

    /// The wagon's time is up (pkt1465, pkt1469): the owner's pawn is sent SpawnedVehicle cleared and the 370 closes the vehicle inventory. The wagon's own channels close with its retirement (the service's).
    void closed(ClientState& cs, const std::string& owner_key, const TurnInWagon& wagon);

private:
    ICaravanSink& wagon_sink_;
    ICaravanTurnInSink& sink_;
};

}  // namespace aoc::net
