#pragma once
// ============================================================================
//  features/caravans/net/caravan_cargo.h
//
//  The crate store of a trade wagon (docs/caravans.md, M7.3 "as built"; the wire is CaravanCargoCodec's): what is sent when the owner presses F
//  at the wagon, and what happens to a crate that is moved between the owner's back and the wagon. CaravanService owns the wagons and says
//  who may (the owner, the wagon idle, a window open); this owns the store's rules and what each message is. A separate component beside the
//  service, with the service's own sink (ICaravanSink, which grew the sends and the back's operations below), because the service is already
//  two thousand lines and the store has rules and tests of its own. It holds nothing: the store is the wagon's (CrateStore, in Wagon) and what a
//  connection has been told is the connection's (CaravanViews::Cargo, in ClientState) -- the one wagon and the one client it concerns are handed
//  in with each call, so that two services in two processes can never share a crate.
//
//  OPENING THE WINDOW (`open`) sends what retail sends at an F, in retail's order (L__Wagon_Mount_as_Driver pkt258):
//
//      [the class's export, to the pawn's channel -- first use only: the container's class is one the client has not been told of]
//      195 ClientOpenDeployedVehicleMenu (the container, the store's contents, the caravan's guid, the owner's name)
//      [the pawn's OwnerInfo naming the container as the active stabled vehicle storage, and the container created -- first use only, as one bunch]
//      the wagon's interactable: its cargo input used once more (the player's pawn with the first)
//
//  and answers the client's own 177 for the container with the 108 that carries its contents (`send_storage`). A second F sends the window and the
//  interactable again and nothing else. WHAT THE CLIENT NEEDS OF THIS FOR THE WINDOW TO DRAW AND A MOVE TO WORK is the open question of the first
//  live round: retail also answers the client's 507 ServerFetchDeployedVehicles of every later F with a 235 (the caravan as a stabled vehicle, State
//  Active), which the window's menu takes in its HandleReceiveStabledVehiclesAtNode. This component does not send it -- the first live round showed it
//  was needed, and CaravanService::fetch_deployed_vehicles answers the 507 (docs/caravans.md M7.3, "The 507's answer").
//
//  MOVING A CRATE (`move`), the client's 808 between the equipment container's slot 53 and the wagon's container, is answered with retail's two 236 --
//  a Remove from where the crate left and an Add to where it went -- and refused, with the request echoed under an EItemStorageErrors status and a
//  line in the log, for every shape the captures do not show: a Swap, a Remove (destroying a crate), a move inside the store or to any container but
//  the equipment, a slot outside the grid or occupied, a crate that is not on the back or not the one named, a back that is taken, a store that is full.
//
//  EACH CRATE IS ACCOUNTED FOR EXACTLY ONCE, whatever happens between the two 236, because the move is ONE TRANSACTION and the messages are told after it: a load or an
//  unload is ICaravanSink::move_crate -- the crate comes off the back (or goes onto it) in the inventory's own persisted write, with the vehicle's crate rows as that
//  write's companion (docs/caravans-master.md C.7) -- so the crate is on the back or in the vehicle's rows at COMMIT, never in both and never in neither, and the store
//  survives a relog and a restart. The vehicle's store (memory) takes what the sink says the database holds, and only then: the same call also heals a transaction whose
//  outcome was unknown (the connection died around the COMMIT: the review CR2), so the answer to the client is what the database now says. A refused move changes
//  nothing. A connection that goes between the Remove and the Add loses nothing: the messages are only the news. The client's view is brought back by the next F, whose
//  195 carries the whole store, and by the equipment's own re-delivery (`announce_back_change` false makes the sink resend the containers).
// ============================================================================
#include "features/caravans/data/crate_store.h"
#include "features/caravans/data/stabled_vehicle.h"
#include "features/caravans/net/caravan_views.h"
#include "features/caravans/wire/caravan_cargo_codec.h"
#include "features/caravans/wire/caravan_open_codec.h"
#include "net/connection/client_state.h"
#include "protocol/emit/item_storage_event_codec.h"

#include <string>
#include <vector>

namespace aoc::net {

class ICaravanSink;

class CaravanCargo {
public:
    explicit CaravanCargo(ICaravanSink& sink) : sink_(sink) {}

    /// The node the OwnerInfo names for a GM's wagon: none. Retail's is the node the caravan was stabled at (Winstead in the captures,
    /// 0x62d024b45678); a wagon a GM spawns has no stable and no node, and whether the client's window needs one is a probe. A wagon that is a stored
    /// vehicle's record names its own (`open`'s `stabled_node`).
    static constexpr uint64_t kGmWagonNode = 0;

    /// The connection `client_key`'s owner presses F at `wagon`: the window and everything it needs, as above, and `view`'s cargo input counted. The caller
    /// has decided that the press is the owner's, the wagon idle and its view open. False when the class's export or the 195 could not be sent, or the
    /// window cannot be written: nothing is recorded as open, and a second F sends it all again. True when the 195 went out; what the window still
    /// lacks then -- the container's creation, the interactable's count -- is said in the log and owed to the next F (a creation that did not go is
    /// not recorded, the count is not advanced). `stabled_node` is the node the OwnerInfo's active storage names (the vehicle's own, as retail's does:
    /// docs/caravans-master.md C.6 point 4): the wagon of a stored vehicle passes its record's, a GM's wagon none.
    bool open(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::CaravanOpenParams& wagon, const CrateStore& store,
              CaravanViews::View& view, uint64_t stabled_node = kGmWagonNode);

    /// The wagon's crate container is on the connection's pawn and named as its active storage, as the first F makes it -- the class exported once, OwnerInfo naming the container, the container created -- without the
    /// window: what Collect Cargo needs, whose 236 names the container and which a session that never pressed F at this wagon has not made. True when it is there, whether it was or is now; false when it could not be made
    /// (the class could not be exported, the block cannot be written, the pawn could not be sent it): nothing is recorded as made then, and the next call -- or the next F -- sends it all again.
    bool announce_container(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::CaravanOpenParams& wagon, uint64_t stabled_node = kGmWagonNode);

    /// `container` is created on the connection's pawn for the character whose FGuid is `owner`, without OwnerInfo naming it and without a window: what the Caravan Master's purchase and a turn-in make
    /// (CaravanMaster, ICaravanMasterSink::create_container -- the block retail sends at a purchase, CaravanCargoCodec::container_creation, L256). The class is exported first when this connection has not been told of
    /// it, as the wagon's own window does it (`export_class`). False when the block cannot be written, the class could not be exported or the pawn could not be sent the creation: nothing is created then.
    bool create_container(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& container, const std::array<uint32_t, 4>& owner);

    /// The client's 177 for the container of `wagon`: its whole contents, on the pawn. True when it went out.
    bool send_storage(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::CaravanOpenParams& wagon, const CrateStore& store);

    /// The client's 808 naming the container of `wagon`, decided as above and answered either way: the Remove and the Add, or the request refused. True
    /// when the crate moved. `vehicle` is the record the wagon stands for: its guid names the rows the move writes and its `crates` is the store, which
    /// takes what the database holds after the move. The caller has decided who may (the owner, a window open).
    bool move(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::CaravanOpenParams& wagon, StabledVehicle& vehicle,
              const aoc::protocol::emit::ItemStorageEventWire& event);

    /// An 808 the caller refuses before the rules are asked (a non-owner, no window open): the request echoed under `status`, and the log line `why`. A Remove (a delete) is
    /// logged and not echoed: the client would carry the echo out (ItemStorageEventCodec::echo_would_remove).
    void refuse(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::ItemStorageEventWire& event,
                aoc::protocol::emit::ItemStorageEventCodec::Status status, const std::string& why);

    /// RequestVehicleInventoryClose (370, no parameters): the window on the client is closed -- the wagon is taken down. True when it went out.
    bool tell_closed(ClientState& cs, const std::string& client_key);

    /// The wagon's vehicle was DELETED (the Caravan Master's reset, docs/caravans.md M7.4 slice 5 part 1): what retail sends the owner whose client holds the wagon's container, in retail's
    /// order (L__Delete_Caravans pkt260, A__DELETE pkt376) -- the 370 (not again when `window_closed`: the close of an open window has gone already), then ONE bunch on the pawn: OwnerInfo's
    /// active-storage handles (75-80) zeroed, when `names_it` (OwnerInfo names this wagon's container as the active one), and the container DESTROYed under the whole NetGUID it was created with
    /// (`CaravanCargoCodec::container_guid`: the one every F made). True when all of it went out; the caller has decided that this connection was sent the container.
    bool tell_deleted(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::CaravanOpenParams& wagon, bool window_closed, bool names_it);

    /// One line a crate makes in the log and in a GM's list: "<item id, hex> (quality q, crate <guid>, node <hex>)".
    static std::string label(const items::ItemInstance& crate);

private:
    /// The pawn's bunch that names the wagon's container as the active storage and, when `create`, creates it: OwnerInfo with the node, the caravan's guid and the container, then the container's creation -- retail's order,
    /// in one bunch (L__Wagon_Mount_as_Driver pkt258). Throws what the codecs throw (an OwnerInfo this connection has none of, a container id the codec refuses).
    aoc::protocol::emit::BunchWriter container_bunch(const std::string& client_key, const aoc::protocol::emit::CaravanOpenParams& wagon, uint64_t stabled_node, bool create);
    /// The container's class exported to the connection's pawn, once: a class the client has not been told of, which the block that creates a container names. It is the Storage Clerk's tabs' class too, so a
    /// connection that has been sent either -- the clerk's components (`ClientState::warehouse_classes_exported`) or an earlier crate container (`CaravanViews::Cargo::class_exported`) -- is not sent it again. True when
    /// it is known there, whether it went out now or before; recorded when it went out.
    bool export_class(ClientState& cs, const std::string& client_key);

    ICaravanSink& sink_;
};

}  // namespace aoc::net
