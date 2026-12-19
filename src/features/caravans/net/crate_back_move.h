#pragma once
// ============================================================================
//  features/caravans/net/crate_back_move.h
//
//  A crate between the character's BACK and a vehicle's crate store. The wagon's F window (CaravanCargo) and the Caravan Master's Pack Crates (CratePacking: a stabled caravan's box) move it the same way, and
//  this is that one routine: the rules in the order the wagon's window has always asked them (crate_rules.h), the container's 236 written before anything changes, ONE transaction -- the sink's `move_crate`: the
//  inventory's save with the vehicle's rows as its companion, healed once when its outcome is unknown --, and the announcements in the capture's order: a load is the equipment's Remove and then the container's
//  Add, an unload the container's Remove and then the equipment's Add (L__Place_Crate_in_Warhouse pkt226), each replaced, when it cannot be sent, by the whole of what it was to tell. What the two callers differ in
//  is what they ask of the server for ONE connection (`ICrateBackPort`) and how their log lines name the vehicle (`Voice`).
//
//  The caller has looked at the request as far as its own shape: one slot at each end, which end is the vehicle's container, whose vehicle it is and what else the request names. This starts at the back's end.
// ============================================================================
#include "features/caravans/data/crate_store.h"
#include "features/caravans/net/crate_move.h"
#include "features/caravans/net/crate_rules.h"
#include "items/inventory.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/item_storage_event_codec.h"

#include <optional>
#include <string>

namespace aoc::net {

/// What the move asks of the server for ONE connection: the sink the caller holds, bound to the connection.
class ICrateBackPort {
public:
    virtual ~ICrateBackPort() = default;

    /// The crate the character carries on its back (the equipment's slot 53); nothing when the back is free or could not be read.
    virtual std::optional<items::ItemInstance> crate_on_back() = 0;
    /// ONE transaction (GameServer's `caravan_move_crate`, which the wagon's window and the box both reach): a load takes the crate off the back and puts it in the vehicle's rows, an unload the other way, `next` being the
    /// vehicle's store as it is to be. Nothing is told to the client.
    virtual CrateMoved move_crate(const std::string& vehicle_guid, CrateWay way, const CrateStore& next, const items::ItemInstance& crate) = 0;
    /// The equipment's side of the announcement, derived from what the move did to the back. False when it could not be sent.
    virtual bool announce_back_change(const CrateBackChange& change, const std::string& instigator) = 0;
    /// The container's side: the 236 of the crate's Add or Remove, on the controller. False when it could not be sent.
    virtual bool container_event(const aoc::protocol::emit::BunchWriter& event) = 0;
    /// The whole contents of the vehicle's container, the pawn's 108: what replaces a container's 236 that could not be sent.
    virtual void container_contents(const CrateStore& store) = 0;
};

struct CrateBackMove {
    /// How the caller's log lines say whose the move is: `tag` (for instance "[Caravan]"), `who` (the character or the connection) and `subject` ("the wagon actor=0x...", "the caravan <guid>'s store") -- and the
    /// words of the line that says what moved, "<tag> <who> <verb> <crate> <where> slot N of <subject><suffix>: H of C <count_words>", which are each caller's own (the wagon's window "puts" a crate "in" a slot and "takes"
    /// it "out of" one; the box "packs" it "from the back into" a slot and "unpacks" it "from" one "onto the back"): a live round reads the logs by them.
    struct Voice {
        std::string tag;
        std::string who;
        std::string subject;
        std::string load_verb, load_where;
        std::string unload_verb, unload_where, unload_suffix;
        std::string count_words;
    };

    struct Request {
        /// The client's 808: one slot at each end, the source's quantity and instance, and the instigator the 236s name.
        const aoc::protocol::emit::ItemStorageEventWire& event;
        /// The vehicle's container on the connection's pawn, which the container's 236 and the whole contents name.
        const aoc::protocol::emit::FIntrepidNetworkGUID& container;
        const std::string& vehicle_guid;
        /// The vehicle's store as the caller holds it: what the rules look at, and what `next` is made of.
        const CrateStore& store;
        /// The vehicle's container is the source: the crate comes OUT of the store onto the back (an unload); otherwise it goes from the back into the store (a load).
        bool from_vehicle;
        Voice voice;
    };

    struct Result {
        /// Why the move did not go ahead: a rule, an event the wire cannot say, or the transaction. Nothing when it did.
        std::optional<crate_rules::Refusal> refusal;
        /// The transaction's answer, when it ran: the vehicle's store as the database holds it now (`store`, also after a refusal of the transaction) is what the caller's copy adopts.
        CrateMoved moved;
    };

    /// Decides, does and announces. The caller answers the request when there is a refusal.
    static Result run(ICrateBackPort& port, const Request& request);
};

}  // namespace aoc::net
