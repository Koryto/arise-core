// The body of crate_back_move.h; the header says what the routine is and what its two callers differ in.
#include "features/caravans/net/crate_back_move.h"

#include "features/caravans/net/caravan_cargo.h"
#include "features/caravans/wire/caravan_cargo_codec.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <exception>
#include <utility>

namespace aoc::net {

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::CaravanCargoCodec;
using aoc::protocol::emit::ItemStorageEventCodec;
using Status = ItemStorageEventCodec::Status;

CrateBackMove::Result CrateBackMove::run(ICrateBackPort& port, const Request& request) {
    Result result;
    const auto refuse = [&](Status status, std::string why) {
        result.refusal = crate_rules::Refusal{status, std::move(why)};
        return result;
    };
    const auto& event = request.event;
    const bool from_vehicle = request.from_vehicle;
    const Voice& voice = request.voice;

    // The back is the equipment's slot 53, as every capture of the wagon's window and of the box has it. The vehicle's slot is the other end's.
    const auto& back_end = from_vehicle ? event.targets[0] : event.source;
    const auto& store_end = from_vehicle ? event.source : event.targets[0];
    if (back_end.slots[0].slot != static_cast<uint32_t>(items::EquipSlot::CargoHold))
        return refuse(Status::InvalidSlot, fmt::format("slot {} of the equipment is not the back ({})", back_end.slots[0].slot, static_cast<unsigned>(items::EquipSlot::CargoHold)));
    if (event.source.slots[0].quantity > 1) return refuse(Status::InvalidQuantity, "a crate is one item");
    const uint32_t slot = store_end.slots[0].slot;
    if (const auto refusal = crate_rules::slot_exists(request.store, slot)) return refuse(refusal->status, refusal->why);

    // The crate on the back must be the one the request names (a load), or the back must be free (an unload), and the slot as the wagon's window asks it: the same rules, the same words.
    const std::string& instance = event.source.slots[0].instance_id;
    items::ItemInstance crate;
    CrateStore next = request.store;
    if (!from_vehicle) {
        const auto on_back = port.crate_on_back();
        if (const auto refusal = crate_rules::back_holds(on_back, instance)) return refuse(refusal->status, refusal->why);
        if (const auto refusal = crate_rules::slot_is_free(request.store, slot)) return refuse(refusal->status, refusal->why);
        crate = *on_back;
        next.slots[slot] = crate;
    } else {
        if (const auto refusal = crate_rules::slot_holds(request.store, slot, instance)) return refuse(refusal->status, refusal->why);
        crate = *request.store.slots[slot];   // a copy: the slot is emptied in `next`, once the transaction that puts the crate on the back has committed
        if (const auto refusal = crate_rules::back_is_free(port.crate_on_back().has_value())) return refuse(refusal->status, refusal->why);
        next.slots[slot].reset();
    }

    // The container's event is written before anything changes: an instigator or an item the wire cannot say refuses the move whole. (The equipment's is the sink's, derived from the change.)
    std::optional<BunchWriter> container_event;
    try {
        container_event = ItemStorageEventCodec::try_encode(from_vehicle ? CaravanCargoCodec::removed(request.container, slot, crate, event.instigating_client)
                                                                         : CaravanCargoCodec::added(request.container, slot, crate, event.instigating_client));
    } catch (const std::exception& error) {
        return refuse(Status::InvalidItem, std::string("the crate cannot be written: ") + error.what());
    }
    if (!container_event) return refuse(Status::InvalidItem, "the move cannot be written (the request's instigator)");

    // ONE transaction: the crate comes off the back (or goes onto it) in the inventory's save with the vehicle's rows as its companion, and the answer is what the database holds -- `next` when the move happened,
    // the store as it was when it did not, what was read again when the outcome was unknown. The crate is on the back or in the rows, never in both and never in neither.
    result.moved = port.move_crate(request.vehicle_guid, from_vehicle ? CrateWay::Unload : CrateWay::Load, next, crate);
    const CrateMoved& moved = result.moved;
    if (!moved.done) return refuse(Status::Failed, std::string(from_vehicle ? "the back refused the crate: " : "the crate could not come off the back: ") + moved.why);

    const CrateStore& held = moved.store ? *moved.store : next;
    const char* healed_note = moved.healed ? " (the outcome was unknown: the database was read again and says it happened)" : "";
    spdlog::info("{} {} {} {} {} slot {} of {}{}: {} of {} {}{}", voice.tag, voice.who, from_vehicle ? voice.unload_verb : voice.load_verb, CaravanCargo::label(crate),
                 from_vehicle ? voice.unload_where : voice.load_where, slot, voice.subject, from_vehicle ? voice.unload_suffix : std::string(), held.held(), next.capacity(), voice.count_words, healed_note);

    // The wagon's order, and the capture's (L__Place_Crate_in_Warhouse pkt226): a load is the equipment's Remove and then the container's Add; an unload the container's Remove and then the equipment's Add.
    const auto announce_back = [&] {
        if (!moved.change || !port.announce_back_change(*moved.change, event.instigating_client))
            spdlog::warn("{} The crate's {} {}'s equipment could not be sent; its containers are sent again", voice.tag, from_vehicle ? "Add to" : "Remove from", voice.who);
    };
    const auto tell_container = [&] {
        if (port.container_event(*container_event)) return;
        spdlog::warn("{} The crate's {} {} could not be sent to {}; the whole store is sent instead", voice.tag, from_vehicle ? "Remove from" : "Add to", voice.subject, voice.who);
        port.container_contents(held);
    };
    if (from_vehicle) {
        tell_container();
        announce_back();
    } else {
        announce_back();
        tell_container();
    }
    return result;
}

}  // namespace aoc::net
