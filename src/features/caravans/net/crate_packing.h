#pragma once
// ============================================================================
//  features/caravans/net/crate_packing.h
//
//  "Pack Crates" (docs/caravans-master.md C.7, docs/caravans.md M7.4 slice 5 part 2): the Caravan Master's window shows a stabled caravan's crate storage -- its container, named in OwnerInfo's h72 and
//  filled by the pawn's 108 -- beside the Storage button's warehouse tabs, and a crate dragged between that container and either the warehouse's CRATE TAB or the character's own BACK is this component's.
//
//  WHAT THE CLIENT SENDS is the same ServerRequestStorageEvent (808) every storage move is (ItemStorageEventCodec: a source container with one slot reference, one target container with the slot the client
//  chose). The back's drag is CAPTURED -- L__Place_Crate_in_Warhouse, whose file the capturer named "EQUIP Caravan CRATE Warehouse Slot" with the note "3 slots in wagon in warehouse preview drag to those boxes to
//  prep caravan": pkt220 is a Move (2) of the equipment's slot 53 into slot 0 of the container 808570, the target naming no instance, answered at pkt226 by the equipment's 236 Remove and then the container's 236 Add
//  (design generator; test_caravan_cargo_codec holds both 236 against the writers' bits, and test_crate_packing runs the captured 808 through this component). What the capture
//  does not hold is what 808570 is -- it starts mid-session and no window opens in it -- so the note's reading, a stabled caravan's box, is taken, and the crate tab's drag stays what it was: no capture shows it
//  (docs/caravans-master.md A.7), but the second live round of 2026-10-03 shows the client SENDING it -- `[Warehouse] ... storage event is refused: not a container of the character's` at 23:32:11 and :14, two
//  808 of 2139 bits like the warehouse's own two a few seconds later -- and that the warehouse's type check passed it for a crate tab, which only a Move (2) does: the crate tab's own events are Moves
//  (docs/warehouse.md section 4). Both are read as the other moves are: a Move, and -- so that a client that chooses the word Fill is not refused for the word -- a Fill. Everything else (an Add, a Remove, a Swap)
//  is refused InvalidEvent. WHAT A REQUEST REALLY NAMES is what a live round shows: every refusal prints the request, the containers' ids and the slots.
//
//  WHAT IT BUILDS, from the warehouse's crate tab: the crate leaves the tab and enters the vehicle's rows -- or the reverse -- in ONE transaction (the sink's `pack`: CharacterPersistence::
//  store_vehicle_crates_with_rows, the warehouse's rows and the vehicle's rows written in the same commit, so that the item registry's commit-time check holds: the crate is in the warehouse or in the vehicle's
//  rows, never in both and never in neither; the transaction reads the tab's rows again inside itself and refuses -- Failed, nothing written -- when another server process has changed them since the move was decided on:
//  the reviewer review CR4b, finding E), and only after the commit is the client told, in retail's order for a crate that moves between two containers -- the Remove from the source, then the Add to the target
//  (docs/caravans.md M7.3) -- as the two 236 the warehouse's own moves are made of (StorageEventReplies, the writer the wagon's store uses too), no toast. A 236 that cannot be sent is replaced, for the vehicle's
//  container, by its whole contents (the 108) and, for the tab, by what the warehouse sends for the next 158 or 177. The 108 the client asks for later (`CaravanMaster::storage_requested`) carries the vehicle's
//  crates.
//
//  FROM THE BACK it is the wagon's F window again with another container's id: the crate on the back goes into the vehicle's slot, or the vehicle's crate onto the back, in ONE transaction -- the sink's
//  `move_crate`, which is GameServer's `caravan_move_crate` that the wagon's window calls too: the inventory save that takes the crate off the back (or puts it on) with the vehicle's rows as its companion, healed
//  once when its outcome is unknown, the equipment sync and the trader's offer after the commit, each guarded on its own -- and with the wagon's own rules (crate_rules.h: the back must hold exactly the crate the
//  request names, must be free for an unpack, the slot free, the store not full). The two 236 go in the order of the capture and the wagon's: a load is the equipment's Remove (`announce_back_change`) and then the
//  container's Add, an unload the container's Remove and then the equipment's Add.
//
//  THE DECISIONS are made against the DATABASE's warehouse -- the crate tab's slots are read again for every move (the sink's `warehouse_slots`), never trusted from the warehouse session's copy -- and against the
//  character's own list of vehicles: the vehicle is the character's, in the stable (state Stabled, a Caravan) AT THE NODE OF THE WINDOW THE CLIENT HAS OPEN, with a container this connection was given; the other
//  end is the character's back (the equipment container's slot 53) or a CRATE tab of the warehouse window that is open; the crate is the one the request names, in the slot it names; the target slot is free and
//  inside the grid. Each refusal is answered with the request echoed under an EItemStorageErrors status (CaravanCargoCodec::refusal), as every storage request this server refuses is, and a line in the log;
//  nothing moves:
//
//      Failed (1)            the character's vehicles were not read this session; the crate tab could not be read; the transaction failed (its reason is in the log)
//      SlotLimitReached (2)  a move into a full vehicle store
//      AccessDenied (4)      the vehicle is not one of the character's
//      NoItemInSlot (5)      the crate the request names is not where it says -- a stale warehouse, an empty slot of the store, nothing on the back
//      InvalidQuantity (6)   more than one
//      InvalidSlot (7)       a slot outside the grid or the tab, a target slot that is taken while another is free, a slot of the equipment that is not the back's 53, a back that carries a crate already
//      InvalidItem (10)      the warehouse container is not a CRATE tab (a material tab, an item chunk); another crate than the one in the store's slot or on the back; a crate that cannot be written on the wire
//      InvalidContainer (11) no character, no Caravan window open, a vehicle that is not stabled at the window's node, an other end that is neither the back nor a component of the warehouse window that is open,
//                            both ends vehicles' containers, a request that does not name one slot of one container at each end
//      InvalidEvent (12)     a type that is neither Move nor Fill
//
//  NOT BUILT, and said so: a move between two slots of the SAME vehicle container (a swap or a rearrangement) and between two vehicles' containers (refused InvalidContainer: the wagon's own store refuses a move
//  inside it too), a crate between the vehicle's container and the character's backpack or a bag (the player's own storage path refuses it, as it did: a crate goes between a store and the back only), and a partial
//  stack.
//
//  A component beside the Caravan Master (CaravanMaster::container_named says which vehicle a container is and the node of the window), with a sink of its own -- ICratePackingSink, which GameServer implements
//  with a thin relay (CratePackingRelay, game_server.h; crate_packing.inl) --, so that the rules and the order of what is sent are tested without a server (test_crate_packing) and the transaction is the
//  persistence's (test_vehicle_crates). It holds nothing: the vehicles are the character's list, the warehouse is the warehouse's session. Every call holds the server's client lock.
// ============================================================================
#include "features/caravans/data/crate_store.h"
#include "features/caravans/data/stabled_vehicle.h"
#include "features/caravans/net/caravan_master.h"
#include "features/caravans/net/crate_move.h"
#include "items/inventory.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/item_storage_event_codec.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

class ICratePackingSink {
public:
    virtual ~ICratePackingSink() = default;

    /// The character a connection plays: its id -- whose rows these are: the CHARACTER's, never the connection's key --, its FGuid and its name, for the log: the Caravan Master's own record of it (the purchase and the
    /// deploy read the same). Nothing when the connection plays none, or its character's id is no FGuid.
    using Owner = ICaravanMasterSink::Owner;
    virtual std::optional<Owner> player(const std::string& client_key) = 0;

    /// The stabled vehicle whose container on this connection's pawn `container` names, with the node of the Caravan window the connection has open (nothing: none): CaravanMaster::container_named. Nothing when
    /// `container` names none of the connection's containers -- the 808 is then not this component's.
    using StabledContainer = CaravanMaster::StabledContainer;
    virtual std::optional<StabledContainer> stabled_container(const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& container) = 0;

    /// The character's stabled vehicles as read at login and kept since (CharacterPersistence::vehicles), crates and all; nothing when this session's read has not been made or failed.
    virtual std::optional<std::vector<StabledVehicle>> vehicles(const std::string& client_key) = 0;

    /// What the connection's warehouse component with the object id `component` is: the node of the open window, the tab's record, whether it is the crate tab and its slots; nothing for a component the
    /// connection was never delivered or a window that is not open (WarehouseService::component). The sink's own struct, on purpose: the warehouse is another feature's, and this is the seam GameServer
    /// converts at (`WarehouseService::ComponentView`), so that the two features include nothing of each other.
    struct Tab {
        uint64_t node = 0;
        uint64_t record = 0;
        bool crates = false;
        uint32_t capacity = 0;
    };
    virtual std::optional<Tab> warehouse_tab(const std::string& client_key, uint64_t component) = 0;

    /// The items the character keeps in the tab `record` at `node`, READ FROM THE DATABASE now (WarehouseStore::load) -- the warehouse session's copy is not trusted --; nothing when it could not be read: a
    /// tab read as empty because its read failed is not empty, and a transaction that replaced its rows from it would lose the crates in them.
    virtual std::optional<std::map<uint32_t, aoc::items::ItemInstance>> warehouse_slots(const std::string& client_key, uint64_t node, uint64_t record) = 0;

    /// How the transaction ended: the commit's outcome (`done`; `healed`: an unknown outcome was read again; `unresolved`: it could not be, and the vehicle's rows AND the warehouse's container may be `next` and `tab_after` already,
    /// and nothing says so -- the warehouse session's copy of the tab, decided on before the transaction, is not known to be what the database holds) and the vehicle's store as the database holds it now.
    using Packed = CrateStored;
    /// ONE transaction (CharacterPersistence::store_vehicle_crates_with_rows): the vehicle `vehicle_guid`'s crate rows become `next`'s and the container `record` of the warehouse at `node` becomes `tab_after` --
    /// its rows replaced, WarehouseStore::replace_container --, in the same commit. `tab_before` is the crate tab as the move was DECIDED on (what `warehouse_slots` read): the transaction reads the container's rows again
    /// inside itself and refuses -- a DEFINITE refusal, nothing written: `done`, `healed` and `unresolved` all false -- when they are not those, because another server process that serves the same character's tab changed it
    /// since (the reviewer review CR4b, finding E). The character is the one the connection plays. Nothing is told to the client.
    virtual Packed pack(const std::string& client_key, const std::string& vehicle_guid, const CrateStore& next, uint64_t node, uint64_t record,
                        const std::map<uint32_t, aoc::items::ItemInstance>& tab_before, const std::map<uint32_t, aoc::items::ItemInstance>& tab_after) = 0;

    /// The warehouse's session takes `slots` as the container `record` of `node` (WarehouseService::adopt): the copy it decides its own moves on and answers the client's 158 and 177 from.
    virtual void warehouse_adopt(const std::string& client_key, uint64_t node, uint64_t record, const std::map<uint32_t, aoc::items::ItemInstance>& slots) = 0;

    /// The warehouse's session of the connection is FORGOTTEN (WarehouseService::forget): after a transaction whose outcome could not be read (`Packed::unresolved`) its copy of the tab is not known to be what the database holds -- and it is the
    /// copy a clerk's deposit decides on and replaces the whole container from, deleting the crate this move may have put there. The next deposit or withdrawal at the window is refused until the window is opened again and reads the database
    /// (the reviewer review CR4b, finding C).
    virtual void warehouse_forget(const std::string& client_key) = 0;

    // ---- the back: the wagon's F window's own questions and its one transaction (ICaravanSink), each a GameServer function the wagon's relay forwards to as well ----

    /// The container of the character's equipment as the client holds it: the end of a drag that is the back ({pawn + kEquipmentStorage.index + 1, 0, 0}, as every 236 for a worn item names it).
    /// A request names it by its object id alone, as the wagon's window reads one.
    virtual aoc::protocol::emit::FIntrepidNetworkGUID equipment_container(const std::string& client_key) = 0;

    /// The crate on the character's back (equipment slot 53), the whole instance as stored; nothing when the back is free, the character has no stored inventory or it could not be read.
    virtual std::optional<aoc::items::ItemInstance> crate_on_back(const std::string& client_key) = 0;

    /// A crate between the back and the store of the vehicle `vehicle_guid`, in ONE transaction -- the wagon's own (ICaravanSink::move_crate: CharacterPersistence::store_vehicle_crates_with_goods, the
    /// inventory save that takes the crate off the back or puts it on and the vehicle's rows as its companion, an unknown outcome read again once, the equipment sync and the trader's offer after the commit).
    /// `next` is the vehicle's store as it is to be. The character is the one the connection plays; nothing is told to the client.
    virtual CrateMoved move_crate(const std::string& client_key, const std::string& vehicle_guid, CrateWay way, const CrateStore& next, const aoc::items::ItemInstance& crate) = 0;

    /// Tells the client what `change` did to its equipment: the 236 Remove or Add of slot 53 -- the player's own writer's, no toast -- with `instigator` (GameServer::send_storage_change). False when it could
    /// not be told; the containers are then sent again with the next heartbeat.
    virtual bool announce_back_change(const std::string& client_key, const CrateBackChange& change, const std::string& instigator) = 0;

    /// One reliable RPC on the controller's channel of the connection (GameServer::send_controller_rpc): the 236, and a refusal's echo. False when it could not be sent.
    virtual bool controller_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// One reliable RPC on the character's own pawn (GameServer::send_pawn_rpc): the 108 that replaces a container-side 236 that did not go. False when it could not be sent.
    virtual bool pawn_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;
};

class CratePacking {
public:
    explicit CratePacking(ICratePackingSink& sink) : sink_(sink) {}

    /// The client's 808 of the connection `client_key`, decoded by ItemStorageEventCodec. True when it names the container of one of the connection's stabled vehicles -- as its source or as a target -- whatever came
    /// of it: the crate moved, or the request was echoed with the reason, and it is not the warehouse's or the player's own storage's to answer. False leaves it to them, which this does not touch.
    bool storage_event(const std::string& client_key, const aoc::protocol::emit::ItemStorageEventWire& event);

private:
    /// What a request that names a stabled vehicle's container has settled by the time its other end is looked at: who, which vehicle, which end is the vehicle's.
    struct Drag;

    /// The request echoed under `status` and one line in the log that says why and prints the request. A Remove (a delete) is not echoed -- the client would carry the echo out
    /// (ItemStorageEventCodec::echo_would_remove) --: the store of each of the character's vehicles it names goes again instead (the pawn's 108).
    void refuse(const std::string& client_key, const std::string& who, const aoc::protocol::emit::ItemStorageEventWire& event, uint8_t status, const std::string& why);

    /// The two kinds of other end. Both answer the request, one way or the other, and return true.
    bool pack_with_tab(const Drag& drag);
    bool pack_with_back(const Drag& drag);

    ICratePackingSink& sink_;
};

}  // namespace aoc::net
