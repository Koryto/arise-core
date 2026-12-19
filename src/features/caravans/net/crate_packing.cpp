// ============================================================================
//  features/caravans/net/crate_packing.cpp -- see crate_packing.h and docs/caravans.md (M7.4 slice 5 part 2).
// ============================================================================
#include "features/caravans/net/crate_packing.h"

#include "features/caravans/net/caravan_cargo.h"
#include "features/caravans/net/crate_back_move.h"
#include "features/caravans/net/crate_rules.h"
#include "features/caravans/wire/caravan_cargo_codec.h"
#include "protocol/emit/item_instance_codec.h"
#include "protocol/emit/item_storage_event_codec.h"
#include "protocol/emit/storage_event_replies.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <exception>
#include <utility>

namespace aoc::net {

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::CaravanCargoCodec;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::ItemStorageEventCodec;
using aoc::protocol::emit::ItemStorageEventWire;
using aoc::protocol::emit::StorageEventContainerWire;
using aoc::protocol::emit::StorageEventReplies;
using Status = aoc::protocol::emit::ItemStorageEventCodec::Status;

namespace {

// The vehicle's container's whole contents, the pawn's 108, sent again where the container's own 236 could not be told.
void resend_store(ICratePackingSink& sink, const std::string& client_key, const FIntrepidNetworkGUID& container, const std::string& vehicle_guid, const CrateStore& store) {
    BunchWriter payload;
    try {
        payload = CaravanCargoCodec::storage_payload(container, store);
    } catch (const std::exception& error) {
        spdlog::warn("[CaravanMaster] The crate store of the caravan {} cannot be written for {}: {}", vehicle_guid, client_key, error.what());
        return;
    }
    if (!sink.pawn_rpc(client_key, CaravanCargoCodec::kPawnClientReceiveStoragePayload, payload))
        spdlog::warn("[CaravanMaster] The crate store of the caravan {} could not be sent to {}", vehicle_guid, client_key);
}

// What the back's move asks of the server for the connection whose box it is: Pack Crates' sink.
class BoxBackPort final : public ICrateBackPort {
public:
    BoxBackPort(ICratePackingSink& sink, const std::string& client_key, const FIntrepidNetworkGUID& container, const std::string& vehicle_guid)
        : sink_(sink), client_key_(client_key), container_(container), vehicle_guid_(vehicle_guid) {}

    std::optional<items::ItemInstance> crate_on_back() override { return sink_.crate_on_back(client_key_); }
    CrateMoved move_crate(const std::string& vehicle_guid, CrateWay way, const CrateStore& next, const items::ItemInstance& crate) override {
        return sink_.move_crate(client_key_, vehicle_guid, way, next, crate);
    }
    bool announce_back_change(const CrateBackChange& change, const std::string& instigator) override { return sink_.announce_back_change(client_key_, change, instigator); }
    bool container_event(const BunchWriter& event) override { return sink_.controller_rpc(client_key_, CaravanCargoCodec::kClientReceiveStorageEvent, event); }
    void container_contents(const CrateStore& store) override { resend_store(sink_, client_key_, container_, vehicle_guid_, store); }

private:
    ICratePackingSink& sink_;
    const std::string& client_key_;
    const FIntrepidNetworkGUID& container_;
    const std::string& vehicle_guid_;
};

}  // namespace

// What a request that names a stabled vehicle's container has settled by the time its other end is looked at.
struct CratePacking::Drag {
    const std::string& client_key;
    const std::string& who;                       // the character's name, for the log
    const ItemStorageEventWire& event;
    bool from_vehicle;                            // the vehicle's container is the source: a crate comes OUT of the vehicle
    const StabledVehicle& vehicle;                // the character's own, in the stable at the open window's node
    const StorageEventContainerWire& vehicle_end;
    const StorageEventContainerWire& other_end;   // the back, or the crate tab: not looked at yet
};

void CratePacking::refuse(const std::string& client_key, const std::string& who, const ItemStorageEventWire& event, uint8_t status, const std::string& why) {
    spdlog::info("[CaravanMaster] {}'s crate move is refused (status {}, {}): {}; the request: {}", who, static_cast<unsigned>(status), ItemStorageEventCodec::status_name(static_cast<Status>(status)), why, ItemStorageEventCodec::describe(event));
    if (ItemStorageEventCodec::echo_would_remove(event)) {
        // A delete -- a crate dragged out of a stabled caravan's store and let go of over nothing, "Delete <crate>?" accepted -- is refused (a Remove would destroy a crate, which nothing builds) but
        // NOT echoed: the client carries out an echoed Remove whatever its status, and the crate would leave its grid while the vehicle's row keeps it (round 10's delete report, on this store). The
        // client took nothing out when it asked; the store of each of the character's vehicles the request names goes again (the pawn's 108), so a stale grid shows what is stored.
        const auto vehicles = sink_.vehicles(client_key);
        const auto resend = [&](const FIntrepidNetworkGUID& storage) {
            const auto named = sink_.stabled_container(client_key, storage);
            if (!named || !vehicles) return;
            const auto found = std::find_if(vehicles->begin(), vehicles->end(), [&](const StabledVehicle& candidate) { return candidate.guid == named->vehicle; });
            if (found != vehicles->end()) resend_store(sink_, client_key, storage, found->guid, found->crates);
        };
        resend(event.source.storage);
        for (const auto& target : event.targets) resend(target.storage);
        return;
    }
    const auto reply = ItemStorageEventCodec::refusal(event, static_cast<Status>(status));
    if (!reply) {
        spdlog::warn("[CaravanMaster] The refusal to {} cannot be written (a request this server cannot write again)", client_key);
        return;
    }
    if (!sink_.controller_rpc(client_key, CaravanCargoCodec::kClientReceiveStorageEvent, *reply)) spdlog::warn("[CaravanMaster] The refusal to {} could not be sent", client_key);
}

bool CratePacking::storage_event(const std::string& client_key, const ItemStorageEventWire& event) {
    // Which ends of the request are the container of a stabled vehicle of this connection: only such a request is this component's.
    const auto source_vehicle = sink_.stabled_container(client_key, event.source.storage);
    std::vector<std::optional<ICratePackingSink::StabledContainer>> target_vehicles;
    bool named = source_vehicle.has_value();
    for (const auto& target : event.targets) {
        target_vehicles.push_back(sink_.stabled_container(client_key, target.storage));
        named = named || target_vehicles.back().has_value();
    }
    if (!named) return false;

    const auto player = sink_.player(client_key);
    const std::string who = player ? player->name : client_key;
    // Every refusal below answers the request and says why; this component then owns the request.
    const auto deny = [&](Status status, const std::string& why) {
        refuse(client_key, who, event, static_cast<uint8_t>(status), why);
        return true;
    };

    // Only a Move -- what the crate tab's own events are, what the back's capture is, and what the warehouse's type check let this request through as -- or a Fill: the same drag by another word.
    using Type = ItemStorageEventCodec::EventType;
    if (event.event_type != static_cast<uint8_t>(Type::Move) && event.event_type != static_cast<uint8_t>(Type::Fill))
        return deny(Status::InvalidEvent, fmt::format("a {} is not a move: a crate goes between a vehicle's store and the character's back or a warehouse's crate tab, from one slot to one slot", ItemStorageEventCodec::event_name(event.event_type)));
    if (event.source.slots.size() != 1 || event.targets.size() != 1 || event.targets[0].slots.size() != 1)
        return deny(Status::InvalidContainer, "it does not name one slot of one container at each end");
    const auto& from = event.source;
    const auto& to = event.targets[0];
    const bool from_vehicle = source_vehicle.has_value();
    const bool to_vehicle = target_vehicles[0].has_value();
    if (from_vehicle && to_vehicle) return deny(Status::InvalidContainer, "both ends are stabled vehicles' containers: a move inside a store, or between two, is not built");
    const auto& container = from_vehicle ? *source_vehicle : *target_vehicles[0];
    const auto& vehicle_end = from_vehicle ? from : to;
    const auto& other_end = from_vehicle ? to : from;

    if (!player) return deny(Status::InvalidContainer, "its connection plays no character in the world");
    if (!container.window_node) return deny(Status::InvalidContainer, "no Caravan Master's window is open on this connection");
    const auto vehicles = sink_.vehicles(client_key);
    if (!vehicles) return deny(Status::Failed, "the character's vehicles were not read this session");
    const auto found = std::find_if(vehicles->begin(), vehicles->end(), [&](const StabledVehicle& candidate) { return candidate.guid == container.vehicle; });
    if (found == vehicles->end()) return deny(Status::AccessDenied, fmt::format("the vehicle {} is not one of {}'s", container.vehicle, who));
    const StabledVehicle& vehicle = *found;
    if (vehicle.type != StabledVehicle::kCaravan || vehicle.state != StabledVehicle::kStabled || vehicle.stabled_node != *container.window_node)
        return deny(Status::InvalidContainer, fmt::format("the vehicle {} is not a caravan in the stable at node {:#x}, the node of the window this connection has open (it is of type {}, in state {}, stabled at node {:#x})",
                                                          vehicle.guid, *container.window_node, static_cast<unsigned>(vehicle.type), static_cast<unsigned>(vehicle.state), vehicle.stabled_node));

    // The other end: the character's own back (the equipment container, which a request names by its object id alone, as the wagon's window reads one), or a warehouse component of the window that is open.
    const Drag drag{client_key, who, event, from_vehicle, vehicle, vehicle_end, other_end};
    if (other_end.storage.ObjectId == sink_.equipment_container(client_key).ObjectId) return pack_with_back(drag);
    return pack_with_tab(drag);
}

bool CratePacking::pack_with_tab(const Drag& d) {
    const auto deny = [&](Status status, const std::string& why) {
        refuse(d.client_key, d.who, d.event, static_cast<uint8_t>(status), why);
        return true;
    };
    const auto& client_key = d.client_key;
    const auto& event = d.event;
    const auto& vehicle = d.vehicle;
    const bool from_vehicle = d.from_vehicle;
    const auto& from = event.source;
    const auto& to = event.targets[0];
    const auto& vehicle_end = d.vehicle_end;
    const auto& other_end = d.other_end;
    const std::string& who = d.who;

    // The other end must be a warehouse component of the window that is open, and it must be the CRATE tab.
    const auto tab = sink_.warehouse_tab(client_key, other_end.storage.ObjectId);
    if (!tab) return deny(Status::InvalidContainer, "the other end is neither the character's back nor a component of the warehouse window this connection has open: a crate goes between a vehicle's store and the back or the warehouse's crate tab only");
    if (!tab->crates) return deny(Status::InvalidItem, "that warehouse container is not the crate tab: only crates go into a vehicle's store");
    if (tab->node != vehicle.stabled_node)
        return deny(Status::InvalidContainer, fmt::format("the crate tab is the warehouse of node {:#x}, and the vehicle is stabled at node {:#x}", tab->node, vehicle.stabled_node));
    if (from.slots[0].quantity > 1) return deny(Status::InvalidQuantity, "a crate is one item");

    const uint32_t source_slot = from.slots[0].slot;
    const uint32_t target_slot = to.slots[0].slot;
    const uint32_t vehicle_slot = from_vehicle ? source_slot : target_slot;
    const uint32_t tab_slot = from_vehicle ? target_slot : source_slot;
    if (const auto refusal = crate_rules::slot_exists(vehicle.crates, vehicle_slot)) return deny(refusal->status, refusal->why);
    if (tab_slot >= tab->capacity) return deny(Status::InvalidSlot, fmt::format("slot {} is outside the crate tab's {} slots", tab_slot, tab->capacity));

    // The crate tab as the DATABASE holds it, read now: a client whose view of the warehouse is stale is refused, and so is a session whose copy has drifted.
    const auto slots = sink_.warehouse_slots(client_key, tab->node, tab->record);
    if (!slots) return deny(Status::Failed, "the crate tab could not be read");
    const std::string& instance = from.slots[0].instance_id;
    items::ItemInstance crate;
    CrateStore next = vehicle.crates;
    std::map<uint32_t, items::ItemInstance> tab_after = *slots;
    if (from_vehicle) {
        // An unpack: the crate in the vehicle's slot goes to a free slot of the tab.
        if (const auto refusal = crate_rules::slot_holds(vehicle.crates, vehicle_slot, instance)) return deny(refusal->status, refusal->why);
        const auto& held = vehicle.crates.slots[vehicle_slot];
        if (slots->contains(tab_slot)) return deny(Status::InvalidSlot, fmt::format("slot {} of the crate tab holds an item already", tab_slot));
        crate = *held;
        next.slots[vehicle_slot].reset();
        tab_after.emplace(tab_slot, crate);
    } else {
        // A pack: the crate in the tab's slot goes to a free slot of the vehicle's store.
        const auto in_tab = slots->find(tab_slot);
        if (in_tab == slots->end()) return deny(Status::NoItemInSlot, fmt::format("slot {} of the crate tab holds nothing (the warehouse the client shows is not the one the database holds)", tab_slot));
        if (in_tab->second.id != instance) return deny(Status::NoItemInSlot, fmt::format("slot {} of the crate tab holds another crate than the one the request names (a stale warehouse)", tab_slot));
        if (const auto refusal = crate_rules::slot_is_free(vehicle.crates, vehicle_slot)) return deny(refusal->status, refusal->why);
        crate = in_tab->second;
        next.slots[vehicle_slot] = crate;
        tab_after.erase(tab_slot);
    }
    if (const auto refusal = crate_rules::crate_can_be_told(crate)) return deny(refusal->status, refusal->why);

    // Both 236 are written before anything changes: an instigator or an item the wire cannot say refuses the move whole.
    const FIntrepidNetworkGUID tab_guid = other_end.storage;
    const FIntrepidNetworkGUID vehicle_guid_wire = vehicle_end.storage;
    std::optional<BunchWriter> tab_event, vehicle_event;
    try {
        const auto events = StorageEventReplies::container_events(tab_guid, *slots, tab_after, event.instigating_client);
        if (events.size() != 1) return deny(Status::InvalidItem, "the change of the crate tab cannot be described as one storage event");
        tab_event = ItemStorageEventCodec::try_encode(events.front());
        vehicle_event = ItemStorageEventCodec::try_encode(from_vehicle ? CaravanCargoCodec::removed(vehicle_guid_wire, vehicle_slot, crate, event.instigating_client)
                                                                      : CaravanCargoCodec::added(vehicle_guid_wire, vehicle_slot, crate, event.instigating_client));
    } catch (const std::exception& error) {
        return deny(Status::InvalidItem, std::string("the crate cannot be written: ") + error.what());
    }
    if (!tab_event || !vehicle_event) return deny(Status::InvalidItem, "the move cannot be written (the request's instigator)");

    // ONE transaction: the crate leaves the one place and enters the other in the same commit.
    const auto packed = sink_.pack(client_key, vehicle.guid, next, tab->node, tab->record, *slots, tab_after);
    if (packed.done) {
        sink_.warehouse_adopt(client_key, tab->node, tab->record, tab_after);
    } else if (packed.unresolved) {
        // The outcome was unknown and the database could not be read again (the reviewer review CR4b, finding C): the warehouse's rows may be `tab_after` already, and the session's copy of the tab -- decided on before the transaction,
        // and the copy a clerk's deposit replaces the whole container from -- is the tab as it was BEFORE it. Nothing is adopted and nothing is kept: the session is forgotten, so that the next deposit or withdrawal at the window
        // is refused until the window is opened again and reads the database.
        spdlog::error("[CaravanMaster] {}'s move of {} between slot {} of the caravan {}'s store and slot {} of the warehouse's crate tab {:#x} ENDED IN DOUBT: it may have committed and the database could not be read to say ({}); "
                      "the warehouse window's copy of the tab is forgotten, and the window must be opened again to read what the database holds", who, CaravanCargo::label(crate), vehicle_slot, vehicle.guid, tab_slot, tab->record,
                      packed.why);
        sink_.warehouse_forget(client_key);
    } else if (packed.healed) {
        // The outcome was unknown and the database says it did not commit: the warehouse's session holds what the database does.
        if (const auto now = sink_.warehouse_slots(client_key, tab->node, tab->record)) sink_.warehouse_adopt(client_key, tab->node, tab->record, *now);
    }
    if (!packed.done) return deny(Status::Failed, "the crate could not be moved: " + packed.why);

    const size_t held_now = packed.store ? packed.store->held() : next.held();
    const char* healed_note = packed.healed ? " (the outcome was unknown: the database was read again and says it happened)" : "";
    if (from_vehicle)
        spdlog::info("[CaravanMaster] {} unpacks {} from slot {} of the caravan {}'s store into slot {} of the warehouse's crate tab {:#x}: {} of {} slots of the store held{}", who, CaravanCargo::label(crate),
                     vehicle_slot, vehicle.guid, tab_slot, tab->record, held_now, next.capacity(), healed_note);
    else
        spdlog::info("[CaravanMaster] {} packs {} from slot {} of the warehouse's crate tab {:#x} into slot {} of the caravan {}'s store: {} of {} slots of the store held{}", who, CaravanCargo::label(crate),
                     tab_slot, tab->record, vehicle_slot, vehicle.guid, held_now, next.capacity(), healed_note);

    // Retail's order for a crate that moves between two containers: the Remove from the source, then the Add to the target.
    const BunchWriter& first = from_vehicle ? *vehicle_event : *tab_event;
    const BunchWriter& second = from_vehicle ? *tab_event : *vehicle_event;
    const auto resend_vehicle_store = [&] { resend_store(sink_, client_key, vehicle_guid_wire, vehicle.guid, packed.store ? *packed.store : next); };
    if (!sink_.controller_rpc(client_key, CaravanCargoCodec::kClientReceiveStorageEvent, first)) {
        spdlog::warn("[CaravanMaster] The crate's Remove from {} could not be sent to {}; {}", from_vehicle ? "the vehicle's store" : "the warehouse's crate tab", client_key,
                     from_vehicle ? "the whole store is sent instead" : "the tab goes with the next fetch");
        if (from_vehicle) resend_vehicle_store();
    }
    if (!sink_.controller_rpc(client_key, CaravanCargoCodec::kClientReceiveStorageEvent, second)) {
        spdlog::warn("[CaravanMaster] The crate's Add to {} could not be sent to {}; {}", from_vehicle ? "the warehouse's crate tab" : "the vehicle's store", client_key,
                     from_vehicle ? "the tab goes with the next fetch" : "the whole store is sent instead");
        if (!from_vehicle) resend_vehicle_store();
    }
    return true;
}

bool CratePacking::pack_with_back(const Drag& d) {
    // The back's slot, the quantity, the slot, the rules, ONE transaction -- the wagon's own -- and what is announced are the routine the wagon's window moves a crate with too (CrateBackMove).
    BoxBackPort port(sink_, d.client_key, d.vehicle_end.storage, d.vehicle.guid);
    const auto result = CrateBackMove::run(port, {d.event, d.vehicle_end.storage, d.vehicle.guid, d.vehicle.crates, d.from_vehicle,
                                                 {"[CaravanMaster]", d.who, fmt::format("the caravan {}'s store", d.vehicle.guid), "packs", "from the back into", "unpacks", "from", " onto the back",
                                                  "slots of the store held"}});
    if (result.refusal) refuse(d.client_key, d.who, d.event, static_cast<uint8_t>(result.refusal->status), result.refusal->why);
    return true;   // the request is this component's either way: it has answered it
}

}  // namespace aoc::net
