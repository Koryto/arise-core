// ============================================================================
//  features/caravans/net/caravan_cargo.cpp -- see caravan_cargo.h and docs/caravans.md (M7.3 "as built").
// ============================================================================
#include "features/caravans/net/caravan_cargo.h"

#include "features/caravans/net/caravan_service.h"
#include "features/caravans/net/crate_back_move.h"
#include "features/caravans/net/crate_rules.h"
#include "protocol/emit/item_storage_event_codec.h"
#include "protocol/emit/owner_info_codec.h"
#include "protocol/emit/package_map_exporter.h"
#include "protocol/emit/resource_storage_replication_codec.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <exception>
#include <functional>
#include <optional>
#include <utility>

namespace aoc::net {

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::CaravanCargoCodec;
using aoc::protocol::emit::CaravanOpenParams;
using aoc::protocol::emit::ExportEntry;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::ItemStorageEventCodec;
using aoc::protocol::emit::ItemStorageEventWire;
using aoc::protocol::emit::OwnerInfoCodec;
using aoc::protocol::emit::PackageMapExporter;
using aoc::protocol::emit::ResourceStorageReplicationCodec;
using Status = aoc::protocol::emit::ItemStorageEventCodec::Status;

namespace {

bool same_container(const FIntrepidNetworkGUID& a, const FIntrepidNetworkGUID& b) {
    return a.ObjectId == b.ObjectId && a.ServerId == b.ServerId && a.Randomizer == b.Randomizer;
}

void append(BunchWriter& out, const BunchWriter& block) { out.write_bit_range(block.data(), 0, block.bit_pos()); }

// What the back's move asks of the server for the connection that presses F at a wagon: the wagon's sink, and the whole store sent again by the window's own routine.
class WagonBackPort final : public ICrateBackPort {
public:
    WagonBackPort(ICaravanSink& sink, ClientState& cs, const std::string& client_key, std::function<void(const CrateStore&)> send_store)
        : sink_(sink), cs_(cs), client_key_(client_key), send_store_(std::move(send_store)) {}

    std::optional<items::ItemInstance> crate_on_back() override { return sink_.crate_on_back(client_key_); }
    CrateMoved move_crate(const std::string& vehicle_guid, CrateWay way, const CrateStore& next, const items::ItemInstance& crate) override {
        return sink_.move_crate(cs_, client_key_, vehicle_guid, way, next, crate);
    }
    bool announce_back_change(const CrateBackChange& change, const std::string& instigator) override { return sink_.announce_back_change(cs_, client_key_, change, instigator); }
    bool container_event(const BunchWriter& event) override { return sink_.controller_rpc(cs_, client_key_, CaravanCargoCodec::kClientReceiveStorageEvent, event); }
    void container_contents(const CrateStore& store) override { send_store_(store); }

private:
    ICaravanSink& sink_;
    ClientState& cs_;
    const std::string& client_key_;
    std::function<void(const CrateStore&)> send_store_;
};

}  // namespace

std::string CaravanCargo::label(const items::ItemInstance& crate) {
    return fmt::format("{:#x} (quality {}, crate {}, node {:#x})", crate.variant.item_id, crate.creation ? crate.creation->quality : 0u,
                       crate.crate && !crate.crate->crate_guid.empty() ? crate.crate->crate_guid : std::string("none"),
                       crate.crate ? crate.crate->node_purchased_from : uint64_t{0});
}

bool CaravanCargo::open(ClientState& cs, const std::string& client_key, const CaravanOpenParams& wagon, const CrateStore& store,
                        CaravanViews::View& view, uint64_t stabled_node) {
    auto& cargo = cs.caravan_views.cargo;
    const uint64_t actor = wagon.actor.ObjectId;
    const auto container = CaravanCargoCodec::container_guid(wagon.actor);
    // The container is created on this connection's pawn the first time its window opens, and the OwnerInfo names it whenever the active one
    // is not this wagon's already.
    const bool create = cargo.containers.count(actor) == 0;
    const bool name = !cargo.active || *cargo.active != actor;

    // Everything is written before anything is sent: a wagon the wire cannot say (a store the codec refuses, an OwnerInfo this connection has
    // none of) fails whole, and no container is created for a window that cannot follow it.
    BunchWriter menu;
    BunchWriter pawn;
    try {
        menu = CaravanCargoCodec::menu(container, store, wagon.caravan_guid, wagon.owner_name);
        if (create || name) pawn = container_bunch(client_key, wagon, stabled_node, create);
    } catch (const std::exception& error) {
        spdlog::warn("[Caravan] the crate window of the wagon actor={:#x} cannot be written for {}: {}", actor, client_key, error.what());
        return false;
    }

    // The container's class is one this client has not been told of: exported once, ahead of the first creation that names it.
    if (create && !export_class(cs, client_key)) {
        spdlog::warn("[Caravan] the class of the crate container could not be exported to {}; the crate window of the wagon actor={:#x} is not opened",
                     client_key, actor);
        return false;
    }

    // The container goes out before the 195 that names it. The client opens the window only on a VehicleStorage it already holds: a 195 naming
    // one it lacks logs "VehicleStorage does not exist on client yet!" and returns with no window (AAoCPlayerController::
    // ClientOpenDeployedVehicleMenu_Implementation protocol-ref: a null or pending-kill storage jumps to the return at protocol-ref, and only the
    // other road reaches the menu's open at protocol-ref). Live 2026-11-02, with the 195 first: a session's first F opened nothing, its second did.
    if (create || name) {
        if (sink_.pawn_blocks(cs, client_key, pawn)) {
            cargo.containers.insert(actor);
            cargo.active = actor;
        } else if (create) {
            spdlog::warn("[Caravan] the crate container of the wagon actor={:#x} could not be created on {}'s pawn: the window is not opened (the "
                         "client opens none on a container it lacks), and the next F sends both again", actor, client_key);
            return false;
        } else {
            spdlog::warn("[Caravan] the OwnerInfo of {} could not name the crate container of the wagon actor={:#x}: the window opens on the "
                         "container the client holds", client_key, actor);
        }
    }
    if (!sink_.controller_rpc(cs, client_key, CaravanCargoCodec::kClientOpenDeployedVehicleMenu, menu)) {
        spdlog::warn("[Caravan] the crate window of the wagon actor={:#x} could not be sent to {}", actor, client_key);
        return false;
    }

    // The wagon's interactable says its cargo input was used once more; the first use names the player's pawn as well.
    const uint32_t uses = view.cargo_uses + 1;
    std::optional<FIntrepidNetworkGUID> player;
    if (uses == 1)
        if (const auto rider = sink_.rider(client_key)) player = rider->pawn;
    if (sink_.wagon_blocks(cs, client_key, view.channel, CaravanCargoCodec::input_used(wagon.actor, uses, player)))
        view.cargo_uses = uses;
    else
        spdlog::warn("[Caravan] the wagon actor={:#x}'s cargo input could not be told used to {}", actor, client_key);

    cargo.window = actor;
    spdlog::info("[Caravan] {} opens the crate window of the wagon actor={:#x}: {} of {} slots held, container {:#x}{}", client_key, actor, store.held(),
                 store.capacity(), container.ObjectId, create ? ", created on its pawn now" : "");
    return true;
}

BunchWriter CaravanCargo::container_bunch(const std::string& client_key, const CaravanOpenParams& wagon, uint64_t stabled_node, bool create) {
    const auto container = CaravanCargoCodec::container_guid(wagon.actor);
    // Retail's order, in one bunch: the OwnerInfo naming the container, then the container (L__Wagon_Mount_as_Driver pkt258).
    BunchWriter out;
    const auto active = CaravanCargoCodec::active_storage_properties({stabled_node, wagon.caravan_guid, container});
    append(out, OwnerInfoCodec::subobject_block(sink_.owner_info(client_key), active));
    if (create) append(out, CaravanCargoCodec::container_creation(container, wagon.owner_guid));
    return out;
}

bool CaravanCargo::export_class(ClientState& cs, const std::string& client_key) {
    if (cs.warehouse_classes_exported || cs.caravan_views.cargo.class_exported) return true;   // told of it already: the clerk's tabs are this class too
    std::vector<ExportEntry> entries;
    entries.push_back(CaravanCargoCodec::class_export());
    BunchWriter exports;
    PackageMapExporter::write_export_section(exports, entries);
    if (!sink_.pawn_exports(cs, client_key, exports)) return false;
    cs.caravan_views.cargo.class_exported = true;
    return true;
}

bool CaravanCargo::create_container(ClientState& cs, const std::string& client_key, const FIntrepidNetworkGUID& container, const std::array<uint32_t, 4>& owner) {
    // Everything is written before anything is sent, as `open` does it.
    BunchWriter creation;
    try {
        creation = CaravanCargoCodec::container_creation(container, owner);
    } catch (const std::exception& error) {
        spdlog::warn("[CaravanMaster] The container {:#x} cannot be written for {}: {}", container.ObjectId, client_key, error.what());
        return false;
    }
    if (!export_class(cs, client_key)) {
        spdlog::warn("[CaravanMaster] The class of the vehicles' crate container could not be exported to {}; the container is not created", client_key);
        return false;
    }
    return sink_.pawn_blocks(cs, client_key, creation);
}

bool CaravanCargo::announce_container(ClientState& cs, const std::string& client_key, const CaravanOpenParams& wagon, uint64_t stabled_node) {
    auto& cargo = cs.caravan_views.cargo;
    const uint64_t actor = wagon.actor.ObjectId;
    const bool create = cargo.containers.count(actor) == 0;
    const bool name = !cargo.active || *cargo.active != actor;
    if (!create && !name) return true;   // this connection has it, and has it named
    // Everything is written before anything is sent, as `open` does it.
    BunchWriter pawn;
    try {
        pawn = container_bunch(client_key, wagon, stabled_node, create);
    } catch (const std::exception& error) {
        spdlog::warn("[Caravan] the crate container of the wagon actor={:#x} cannot be written for {}: {}", actor, client_key, error.what());
        return false;
    }
    if (create && !export_class(cs, client_key)) {
        spdlog::warn("[Caravan] the class of the crate container could not be exported to {}; the container of the wagon actor={:#x} is not created", client_key, actor);
        return false;
    }
    if (!sink_.pawn_blocks(cs, client_key, pawn)) {
        spdlog::warn("[Caravan] the crate container of the wagon actor={:#x} could not be created on {}'s pawn", actor, client_key);
        return false;
    }
    cargo.containers.insert(actor);
    cargo.active = actor;
    spdlog::info("[Caravan] the crate container {:#x} of the wagon actor={:#x} is made known to {}'s pawn without its window{}", CaravanCargoCodec::container_guid(wagon.actor).ObjectId, actor, client_key,
                 create ? ", created there now" : ", named as the active storage again");
    return true;
}

bool CaravanCargo::send_storage(ClientState& cs, const std::string& client_key, const CaravanOpenParams& wagon, const CrateStore& store) {
    BunchWriter payload;
    try {
        payload = CaravanCargoCodec::storage_payload(CaravanCargoCodec::container_guid(wagon.actor), store);
    } catch (const std::exception& error) {
        spdlog::warn("[Caravan] the crate store of the wagon actor={:#x} cannot be written for {}: {}", wagon.actor.ObjectId, client_key, error.what());
        return false;
    }
    if (!sink_.pawn_rpc(cs, client_key, CaravanCargoCodec::kPawnClientReceiveStoragePayload, payload)) {
        spdlog::warn("[Caravan] the crate store of the wagon actor={:#x} could not be sent to {}", wagon.actor.ObjectId, client_key);
        return false;
    }
    spdlog::info("[Caravan] {} is sent the crate store of the wagon actor={:#x} ({} of {} slots held)", client_key, wagon.actor.ObjectId, store.held(),
                 store.capacity());
    return true;
}

void CaravanCargo::refuse(ClientState& cs, const std::string& client_key, const ItemStorageEventWire& event, Status status, const std::string& why) {
    const auto player = sink_.player(client_key);
    spdlog::info("[Caravan] {}'s {} at a crate store is refused (status {}): {}", player ? player->name : client_key, ItemStorageEventCodec::event_name(event.event_type),
                 static_cast<unsigned>(status), why);
    // A Remove -- the client's delete, a crate dragged out of the window and let go of over nothing -- is NOT echoed: the client carries out an echoed Remove whatever its status
    // (ItemStorageEventCodec::echo_would_remove), and the crate would leave its grid while the wagon's row keeps it (round 10's delete report, on this store). The client took nothing
    // out when it asked, so nothing is owed; `move` sends the store again once the request is known to be the owner's, with the window open.
    if (ItemStorageEventCodec::echo_would_remove(event)) return;
    const auto reply = ItemStorageEventCodec::refusal(event, status);
    if (!reply) {
        spdlog::warn("[Caravan] the refusal to {} cannot be written (a request this server cannot write again)", client_key);
        return;
    }
    if (!sink_.controller_rpc(cs, client_key, CaravanCargoCodec::kClientReceiveStorageEvent, *reply))
        spdlog::warn("[Caravan] the refusal to {} could not be sent", client_key);
}

bool CaravanCargo::move(ClientState& cs, const std::string& client_key, const CaravanOpenParams& wagon, StabledVehicle& vehicle,
                        const ItemStorageEventWire& event) {
    CrateStore& store = vehicle.crates;
    const auto container = CaravanCargoCodec::container_guid(wagon.actor);
    const auto deny = [&](Status status, const std::string& why) {
        refuse(cs, client_key, event, status, why);
        return false;
    };

    // Only a Move -- or a Fill, the same drag by another word: the client's right-click transfer builds it (protocol notes), and Pack Crates has always taken it. A swap would put the crate on
    // the back into an occupied slot and the other one on the back, a remove would destroy a crate. Neither is in any capture, and neither is built.
    using Type = ItemStorageEventCodec::EventType;
    if (event.event_type != static_cast<uint8_t>(Type::Move) && event.event_type != static_cast<uint8_t>(Type::Fill)) {
        deny(Status::InvalidEvent, fmt::format("a {} is not a move: the crate store only takes a crate from the back and gives one back", ItemStorageEventCodec::event_name(event.event_type)));
        // A refused delete is not echoed (refuse); the store goes again instead (the pawn's 108), so a stale grid shows what is stored.
        if (ItemStorageEventCodec::echo_would_remove(event)) send_storage(cs, client_key, wagon, store);
        return false;
    }
    if (event.source.slots.size() != 1 || event.targets.size() != 1 || event.targets[0].slots.size() != 1)
        return deny(Status::InvalidContainer, "it does not name one slot of one container at each end");
    const auto& from = event.source;
    const auto& to = event.targets[0];
    const bool from_store = same_container(from.storage, container);
    const bool to_store = same_container(to.storage, container);
    if (from_store == to_store)
        return deny(Status::InvalidContainer, from_store ? "a move inside the store, which is not built" : "it names no end that is this wagon's store");
    // The other end is the character's equipment, which is where a crate on the back is (equipment slot 53): a crate goes between the back and a
    // store, never the backpack or a bag (EquipmentService::holds_cargo).
    const auto& other = from_store ? to : from;
    if (other.storage.ObjectId != sink_.equipment_container(client_key).ObjectId)
        return deny(Status::InvalidContainer, "the other end is not the character's equipment: a crate goes between the back and the store only");

    // The rest -- the back's slot, the quantity, the slot, the rules, ONE transaction and what is announced -- is the routine the box of a stabled caravan (Pack Crates) moves a crate with too.
    WagonBackPort port(sink_, cs, client_key, [&](const CrateStore& whole) { send_storage(cs, client_key, wagon, whole); });
    const auto result = CrateBackMove::run(port, {event, container, vehicle.guid, store, from_store, {"[Caravan]", client_key, fmt::format("the wagon actor={:#x}", wagon.actor.ObjectId), "puts", "in", "takes", "out of", "", "slots held"}});
    // The store takes what the database holds once the transaction has run: `next` when the move happened, the store as it was when it did not, what was read again when the outcome was unknown.
    if (result.moved.store) store = *result.moved.store;
    if (result.refusal) return deny(result.refusal->status, result.refusal->why);
    return true;
}

bool CaravanCargo::tell_closed(ClientState& cs, const std::string& client_key) {
    BunchWriter none;   // RequestVehicleInventoryClose has no parameters: [field][SIP 0], as the client's own 507 is
    return sink_.controller_rpc(cs, client_key, CaravanCargoCodec::kRequestVehicleInventoryClose, none);
}

bool CaravanCargo::tell_deleted(ClientState& cs, const std::string& client_key, const CaravanOpenParams& wagon, bool window_closed, bool names_it) {
    const uint64_t actor = wagon.actor.ObjectId;
    const auto container = CaravanCargoCodec::container_guid(wagon.actor);
    // Written before anything is sent: the OwnerInfo this connection has none of, or a container id the codec refuses, sends nothing at all.
    BunchWriter pawn;
    try {
        if (names_it) append(pawn, OwnerInfoCodec::subobject_block(sink_.owner_info(client_key), CaravanCargoCodec::active_storage_properties(CaravanCargoCodec::ActiveStorage{})));
        append(pawn, ResourceStorageReplicationCodec::destroy_block(container));
    } catch (const std::exception& error) {
        spdlog::warn("[Caravan] the deletion of the wagon actor={:#x}'s container cannot be written for {}: {}", actor, client_key, error.what());
        return false;
    }
    // Retail's order: the 370 -- whether or not a window was open --, then the pawn's OwnerInfo and the destroy in one bunch.
    bool sent = true;
    if (!window_closed && !tell_closed(cs, client_key)) {
        spdlog::warn("[Caravan] the close of the vehicle inventory (370) could not be sent to {} for the deleted wagon actor={:#x}", client_key, actor);
        sent = false;
    }
    if (!sink_.pawn_blocks(cs, client_key, pawn)) {
        spdlog::warn("[Caravan] the container {:#x} of the deleted wagon actor={:#x} could not be destroyed on {}'s pawn", container.ObjectId, actor, client_key);
        return false;
    }
    spdlog::info("[Caravan] {} is told the wagon actor={:#x} is deleted: {}{}the container {:#x} is destroyed on its pawn", client_key, actor, window_closed ? "its window was closed already; " : "the 370 closes the vehicle inventory; ",
                 names_it ? "OwnerInfo's active storage is zeroed; " : "", container.ObjectId);
    return sent;
}

}  // namespace aoc::net
