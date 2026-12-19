// ============================================================================
//  features/caravans/net/caravan_turn_in.cpp -- see caravan_turn_in.h and docs/caravans.md (M7.6 "Turn In").
// ============================================================================
#include "features/caravans/net/caravan_turn_in.h"

#include "features/caravans/net/caravan_service.h"
#include "features/caravans/net/caravan_util.h"
#include "features/caravans/wire/caravan_cargo_codec.h"
#include "features/caravans/wire/caravan_deploy_codec.h"
#include "features/caravans/wire/caravan_ride_codec.h"
#include "protocol/emit/boats/stabled_vehicle_codec.h"
#include "protocol/emit/item_storage_event_codec.h"
#include "protocol/emit/mount_link_codec.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <optional>
#include <string>
#include <utility>

namespace aoc::net {

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::CaravanCargoCodec;
using aoc::protocol::emit::CaravanDeployCodec;
using aoc::protocol::emit::CaravanRideCodec;
using aoc::protocol::emit::CaravanTurnInCodec;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::ItemStorageEventCodec;
using aoc::protocol::emit::MountLinkCodec;
using aoc::protocol::emit::StabledVehicleCodec;
using caravan_util::place_of;
using caravan_util::seconds_between;
using caravan_util::seconds_of;

namespace {

// How far apart two places are across the ground -- x and y, as the deploy radius is measured (CaravanDeploy): the height is the terrain's.
double ground_distance(const std::array<double, 3>& a, const std::array<double, 3>& b) { return std::hypot(a[0] - b[0], a[1] - b[1]); }

void append(BunchWriter& out, const BunchWriter& block) { out.write_bit_range(block.data(), 0, block.bit_pos()); }

// What a node's level is for the rule: a node the server holds none for is Wilderness.
uint8_t level_of(const TurnInNode& node) { return node.level.value_or(0); }

// A node the wagon may be turned in at: it takes caravans, it is at its minimum level and the wagon is within its radius -- and the slack.
bool qualifies(const TurnInNode& node, double apart_cm) {
    return node.takes_caravans && level_of(node) >= node.minimum_level && apart_cm <= node.radius_cm + CaravanTurnIn::kNodeSlackCm;
}

}  // namespace

CaravanTurnIn::Found CaravanTurnIn::find_node(const std::vector<TurnInNode>& nodes, const std::array<double, 3>& at) {
    Found out;
    if (nodes.empty()) {
        out.why = "the server knows no node that could take a caravan";
        return out;
    }
    const TurnInNode* chosen = nullptr;     // the nearest that takes the wagon
    const TurnInNode* inside = nullptr;     // the nearest the wagon is within the reach of that does not take it
    const TurnInNode* taker = nullptr;      // the nearest that takes caravans at all
    const TurnInNode* nearest = nullptr;    // the nearest of any
    double chosen_apart = 0, inside_apart = 0, taker_apart = 0, nearest_apart = 0;
    for (const auto& node : nodes) {
        const double apart = ground_distance(at, node.centre);
        if (!nearest || apart < nearest_apart) {
            nearest = &node;
            nearest_apart = apart;
        }
        if (node.takes_caravans && (!taker || apart < taker_apart)) {
            taker = &node;
            taker_apart = apart;
        }
        if (qualifies(node, apart)) {
            if (!chosen || apart < chosen_apart) {
                chosen = &node;
                chosen_apart = apart;
            }
        } else if (apart <= node.radius_cm + kNodeSlackCm && (!inside || apart < inside_apart)) {
            inside = &node;
            inside_apart = apart;
        }
    }
    if (chosen) {
        out.node = chosen;
        out.apart_cm = chosen_apart;
        return out;
    }
    // None takes it: the reason of the node it stands in the reach of, else of the nearest that takes caravans, else of the nearest.
    if (inside) {
        out.apart_cm = inside_apart;
        if (!inside->takes_caravans)
            out.why = fmt::format("{} ({:#x}) is {:.0f} cm away across the ground, within its turn-in radius of {:.0f} cm, and takes no caravans (its VehicleTypesAccepted holds none)", inside->name, inside->record, inside_apart,
                                  static_cast<double>(inside->radius_cm));
        else
            out.why = fmt::format("{} ({:#x}) is level {} and takes caravans from level {} (its MinimumLevelToTurnInCaravan)", inside->name, inside->record, static_cast<unsigned>(level_of(*inside)),
                                  static_cast<unsigned>(inside->minimum_level));
        return out;
    }
    if (taker) {
        out.apart_cm = taker_apart;
        out.why = fmt::format("the nearest node that takes caravans, {} ({:#x}), is {:.0f} cm away across the ground, past its turn-in radius of {:.0f} cm and the {:.0f} allowed", taker->name, taker->record, taker_apart,
                              static_cast<double>(taker->radius_cm), kNodeSlackCm);
        return out;
    }
    out.apart_cm = nearest_apart;
    out.why = fmt::format("no node the server knows takes caravans (the nearest, {} ({:#x}), is {:.0f} cm away)", nearest->name, nearest->record, nearest_apart);
    return out;
}

std::string CaravanTurnIn::why_not(const TurnInWagon& wagon, const std::optional<WagonDriver>& driver, TimePoint now) {
    if (!driver) return "its connection plays no character in the world";
    if (driver->guid != wagon.owner_guid) return fmt::format("the wagon is {}'s", wagon.owner_name);
    if (driver->dead) return "the character is dead";
    if (wagon.state.retiring) return "its vehicle is turned in already: the wagon is closing";
    if (wagon.state.pending)
        return fmt::format("a turn-in is pending already, due in {:.1f} s", std::fmax(0.0, seconds_between(now, wagon.state.pending->due)));
    if (wagon.vehicle.state != StabledVehicle::kActive) return fmt::format("its vehicle is not Active (its state is {})", static_cast<unsigned>(wagon.vehicle.state));
    if (wagon.under_construction) return "the wagon is under construction";
    if (wagon.unstuck_in_progress) return "its Unstuck is in progress (the cast, or the preview of the place the wagon is to be moved to)";
    return std::string();
}

std::optional<BunchWriter> CaravanTurnIn::trigger(ClientState& cs, const std::string& client_key, const std::optional<WagonDriver>& driver, const TurnInWagon& wagon, TimePoint now) {
    const std::string who = driver ? driver->name : client_key;
    const uint64_t id = wagon.actor.ObjectId;
    // A refusal says why in the log and shows the player a callout -- the wire form of the Caravan Master's refusals is unknown, and a callout is a guess (docs/caravans-master.md D.3) -- and changes nothing.
    const auto deny = [&](const std::string& why, const char* text) -> std::optional<BunchWriter> {
        const bool shown = sink_.callout(client_key, text);
        spdlog::info("[Caravan] {}'s Vehicle_TurnIn on the wagon actor={:#x} is refused: {}; nothing changes (the callout \"{}\" is {})", who, id, why, text, shown ? "shown" : "NOT sent");
        return std::nullopt;
    };
    // The duplicate: a press while a turn-in is pending is ignored -- the turn-in is idempotent: one press, one turn-in, never a second timer.
    if (wagon.state.pending) {
        spdlog::info("[Caravan] {}'s Vehicle_TurnIn on the wagon actor={:#x} is ignored: a turn-in is pending already, due in {:.1f} s; nothing is sent", who, id,
                     std::fmax(0.0, seconds_between(now, wagon.state.pending->due)));
        return std::nullopt;
    }
    if (const auto refusal = why_not(wagon, driver, now); !refusal.empty()) return deny(refusal, "The caravan cannot be turned in now.");

    // Where: the node that takes it.
    const auto nodes = sink_.nodes();
    const Found found = find_node(nodes, wagon.at);
    if (!found.node) return deny(fmt::format("the wagon stands at {}: {}", place_of(wagon.at), found.why), "This caravan cannot be turned in here.");
    const TurnInNode& node = *found.node;

    // Room: the purchase's limit, counted on the vehicles the character's list holds -- the caravans it keeps at the node that are not Destroyed, other than this one (whose own place at its launch node is its slot already).
    const auto held = sink_.vehicles(client_key);
    if (!held) return deny("the character's stored vehicles were not read this session", "Your caravans could not be read.");
    const uint32_t allowed = sink_.vehicles_per_node();
    size_t kept = 0;
    for (const auto& vehicle : *held)
        if (vehicle.guid != wagon.vehicle.guid && vehicle.kept_at(node.record)) ++kept;
    if (kept >= allowed)
        return deny(fmt::format("the character already keeps {} caravan(s) at {} ({:#x}), of the {} it may", kept, node.name, node.record, allowed), "You have no room for another caravan here.");

    // Accepted. Everything is written before anything is sent: the 282 for the owner, and for every view bIsTurningIn and the inputs.
    BunchWriter toast, views;
    try {
        toast = StabledVehicleCodec::turn_in_toast(wagon.vehicle.template_id);
        append(views, CaravanTurnInCodec::turning_in(true));
        append(views, CaravanTurnInCodec::all_busy(wagon.actor));
    } catch (const std::exception& error) {
        spdlog::warn("[Caravan] the answer to {}'s Vehicle_TurnIn on the wagon actor={:#x} cannot be written: {}; nothing is sent and nothing changes", who, id, error.what());
        return std::nullopt;
    }
    // In retail's order (pkt46): the toast on the controller, then the wagon's blocks to everyone.
    const bool sent = wagon_sink_.controller_rpc(cs, client_key, StabledVehicleCodec::kClientShowStabledVehicleTurnInToast, toast);
    TurnInState::Pending pending;
    pending.node = node.record;
    pending.node_name = node.name;
    pending.accepted = now;
    pending.due = now + seconds_of(CaravanTurnInCodec::kSetDownAfterToastSeconds);
    pending.owner_key = client_key;
    wagon.state.pending = pending;
    spdlog::info("[Caravan] {} turns in the wagon actor={:#x} (vehicle {}) at {} ({:#x}): it stands at {}, {:.0f} cm from the node across the ground, within its turn-in radius of {:.0f} cm (+{:.0f} allowed) and the node is level {} "
                 "(it takes caravans from level {}); the character keeps {} of {} places at the node besides this vehicle; the arrival toast (282, vehicle record {:#x}) is {}; the driver is set down in {:.3f} s -- the capture's measured "
                 "11.865689 s, where the data's TurnInDelay is 11 s -- the database first, the wagon closing {:.3f} s after that; a restart inside the countdown loses it and the vehicle stays Active",
                 who, id, wagon.vehicle.guid, node.name, node.record, place_of(wagon.at), found.apart_cm, static_cast<double>(node.radius_cm), kNodeSlackCm, static_cast<unsigned>(level_of(node)),
                 static_cast<unsigned>(node.minimum_level), kept, allowed, wagon.vehicle.template_id, sent ? "sent" : "NOT sent", CaravanTurnInCodec::kSetDownAfterToastSeconds,
                 CaravanTurnInCodec::kCloseAfterSetDownSeconds);
    if (!sent) spdlog::warn("[Caravan] the arrival toast (282) could not be sent to {}", who);
    return views;
}

CaravanTurnIn::Completion CaravanTurnIn::complete(const TurnInWagon& wagon, TimePoint now) {
    Completion out;
    const uint64_t id = wagon.actor.ObjectId;
    const auto& pending = *wagon.state.pending;
    const auto abandoned = [&](const std::string& why) {
        out.why = why;
        spdlog::info("[Caravan] the turn-in of the wagon actor={:#x} (vehicle {}) at {} ({:#x}), accepted {:.1f} s ago, is ABANDONED at its due time: {}; nothing is stored, the vehicle stays Active", id, wagon.vehicle.guid,
                     pending.node_name, pending.node, seconds_between(pending.accepted, now), why);
        return out;
    };
    // The wagon again, as at the press: still the vehicle's Active wagon, still inside the reach of a node that takes it at its level now. The nearest decides, as it did then: a wagon driven on during the countdown is
    // turned in at the node it is nearest now, if it is within one's radius at all.
    if (wagon.vehicle.state != StabledVehicle::kActive) return abandoned(fmt::format("its vehicle is not Active any more (its state is {})", static_cast<unsigned>(wagon.vehicle.state)));
    const auto nodes = sink_.nodes();
    const Found found = find_node(nodes, wagon.at);
    if (!found.node) return abandoned(fmt::format("the wagon now stands at {}, which no node takes: {}", place_of(wagon.at), found.why));
    const TurnInNode& node = *found.node;

    // THE DATABASE FIRST: one compare-and-set, and only after it commits does anything else change.
    const auto turned = sink_.turn_in(wagon.owner_guid, wagon.vehicle.guid, node.record);
    // An outcome that could not be read is neither a commit nor a refusal (the reviewer review CR4b, finding D): the row may be Stabled already, and abandoning would leave a vehicle the database calls Stabled standing Active in the world,
    // with its driver on it. The turn-in is left as it is -- nothing is told to anybody -- and the service asks the database about the row until it answers (`reread`).
    if (turned.unresolved) {
        out.unresolved = true;
        out.node = node.record;
        out.node_name = node.name;
        out.why = turned.why;
        spdlog::error("[Caravan] the turn-in of the wagon actor={:#x} (vehicle {}) at {} ({:#x}), accepted {:.1f} s ago, ENDED IN DOUBT at its due time: the transaction may have committed -- the row may be Stabled already -- and the database could "
                      "not be read to say so ({}); the turn-in is neither done nor abandoned: the wagon stays in it (bIsTurningIn and the Busy inputs stand, the driver rides on) and the row is asked about every {:.0f} s until the database answers",
                      id, wagon.vehicle.guid, node.name, node.record, seconds_between(pending.accepted, now), turned.why, kReadRetrySeconds);
        return out;
    }
    if (!turned.done) return abandoned(fmt::format("the database refused it: {}", turned.why));
    out.done = true;
    out.healed = turned.healed;
    out.node = node.record;
    out.node_name = node.name;
    spdlog::info("[Caravan] the vehicle {} of the wagon actor={:#x} is Stabled at {} ({:#x}) in the database{}: {:.0f} cm from the node across the ground; its crates and parts are rows of the vehicle and stay where they were",
                 wagon.vehicle.guid, id, node.name, node.record, turned.healed ? " (the outcome was unknown: the database was read again and says it happened)" : "", found.apart_cm);
    return out;
}

CaravanTurnIn::Reread CaravanTurnIn::reread(const TurnInWagon& wagon) {
    Reread out;
    auto read = sink_.reread_vehicles(wagon.owner_guid);
    if (!read) return out;   // Unreadable
    const auto found = std::find_if(read->begin(), read->end(), [&](const StabledVehicle& vehicle) { return vehicle.guid == wagon.vehicle.guid; });
    if (found == read->end()) {
        out.row = Reread::Row::Gone;
    } else {
        out.row = found->state == StabledVehicle::kStabled ? Reread::Row::Stabled : Reread::Row::NotStabled;
        out.node = found->stabled_node;
        out.state = found->state;
    }
    out.vehicles = std::move(*read);
    return out;
}

BunchWriter CaravanTurnIn::abandon(const TurnInWagon& wagon, const std::string& owner_key, const std::string& why) {
    BunchWriter blocks;
    append(blocks, CaravanTurnInCodec::turning_in(false));
    append(blocks, CaravanTurnInCodec::inputs_restored(wagon.actor));
    const bool told = !owner_key.empty() && sink_.callout(owner_key, "The caravan was not turned in.");
    spdlog::info("[Caravan] the turn-in of the wagon actor={:#x} is given up ({}): bIsTurningIn is cleared and the interactable's inputs are given back to every view (a guess: no capture shows an abandoned turn-in){}", wagon.actor.ObjectId, why,
                 owner_key.empty() ? "; its owner is not connected to be told" : told ? "; the owner is told by a callout" : "; the callout could not be sent");
    return blocks;
}

CaravanTurnIn::SetDown CaravanTurnIn::set_down(const TurnInWagon& wagon) {
    SetDown out;
    out.fade_start = wagon_sink_.world_seconds() + CaravanTurnInCodec::kFadeStartDelaySeconds;
    const BunchWriter fade = CaravanTurnInCodec::fade_start(wagon.actor, out.fade_start);
    // pkt793, in the order the capture has them on the wagon's channel: released where it stands, RiderPtr cleared, the ride input's guids given back, FadeStart.
    append(out.driver, CaravanRideCodec::handed_back_in_place());
    append(out.driver, CaravanRideCodec::rider_ptr(wagon.actor, MountLinkCodec::Reference{}));
    append(out.driver, CaravanTurnInCodec::ride_guids(wagon.actor, wagon.owner_guid));
    append(out.driver, fade);
    out.views = fade;
    return out;
}

void CaravanTurnIn::hand_over(ClientState& cs, const std::string& owner_key, const TurnInWagon& wagon, uint64_t node) {
    const uint64_t actor = wagon.actor.ObjectId;
    auto& cargo = cs.caravan_views.cargo;
    // What this connection holds of the wagon's own container: it was created on the pawn by the F window (or by Collect Cargo), and the OwnerInfo names it as the active storage -- retail's block clears that, and destroys it.
    std::optional<FIntrepidNetworkGUID> old_container;
    if (cargo.containers.count(actor)) old_container = CaravanCargoCodec::container_guid(wagon.actor);
    const bool clear_active = cargo.active && *cargo.active == actor;

    // OwnerInfo, the NEW container and the DESTROY, in the capture's order (the Caravan Master's machine: one for every container of a stabled vehicle).
    const auto container = sink_.stabled_container(owner_key, wagon.vehicle, node, old_container, clear_active);
    cargo.containers.erase(actor);
    if (clear_active) cargo.active.reset();
    if (!container) {
        spdlog::warn("[Caravan] the vehicle {} of the wagon actor={:#x} has no container in the stable on {}'s client (it could not be made): its crates are not added; the Caravan Master's window makes it at the next 157", wagon.vehicle.guid, actor,
                     owner_key);
        return;
    }

    // Then the 236 Add of each crate the store holds into it: the instigator nobody, no toast (pkt830). The client asks for the container's contents next (the 177), which the Caravan Master answers with the 108.
    size_t added = 0, failed = 0;
    const CrateStore& store = wagon.vehicle.crates;
    // The wagon's copy of its store is shown only while the character's list vouches for it (the reviewer review CR4b, finding A): after a crate move whose outcome could not be read it may be what the database held before.
    const bool known = wagon_sink_.vehicles_known(owner_key);
    for (size_t slot = 0; known && slot < store.slots.size(); ++slot) {
        if (!store.slots[slot]) continue;
        try {
            std::string why;
            const auto bits = ItemStorageEventCodec::try_encode(CaravanCargoCodec::added(*container, static_cast<uint32_t>(slot), *store.slots[slot], std::string()), &why);
            if (!bits) {
                spdlog::warn("[Caravan] the Add of the crate in slot {} of the vehicle {} cannot be written: {}", slot, wagon.vehicle.guid, why);
                ++failed;
                continue;
            }
            if (wagon_sink_.controller_rpc(cs, owner_key, CaravanCargoCodec::kClientReceiveStorageEvent, *bits)) ++added;
            else ++failed;
        } catch (const std::exception& error) {
            spdlog::warn("[Caravan] the Add of the crate in slot {} of the vehicle {} cannot be written: {}", slot, wagon.vehicle.guid, error.what());
            ++failed;
        }
    }
    spdlog::info("[Caravan] {} is told the vehicle {} is in the stable at {:#x}: OwnerInfo names its container {:#x}{}, the container is created{}, {} crate(s) are added to it (236){}{}", owner_key, wagon.vehicle.guid, node, container->ObjectId,
                 clear_active ? " and clears the active storage" : "", old_container ? " and the wagon's own container is destroyed" : "", added, failed ? fmt::format(" ({} could not be sent: the client asks for the whole store with its 177)", failed) : std::string(),
                 known ? "" : "; the character's stored vehicles are not read, so the wagon's crate store is not known and none is added");
}

void CaravanTurnIn::closed(ClientState& cs, const std::string& owner_key, const TurnInWagon& wagon) {
    bool cleared = false;
    if (const auto rider = wagon_sink_.rider(owner_key)) {
        try {
            cleared = wagon_sink_.pawn_blocks(cs, owner_key, CaravanDeployCodec::spawned_vehicle_cleared(FIntrepidNetworkGUID{rider->interact_info, 0, 0}));
        } catch (const std::exception& error) {
            spdlog::warn("[Caravan] SpawnedVehicle cleared cannot be written for {}: {}", owner_key, error.what());
        }
    }
    const BunchWriter none;   // RequestVehicleInventoryClose has no parameters
    const bool shut = wagon_sink_.controller_rpc(cs, owner_key, CaravanCargoCodec::kRequestVehicleInventoryClose, none);
    spdlog::info("[Caravan] {} is told the wagon actor={:#x} is gone: the pawn's SpawnedVehicle is {}, and the 370 closes the vehicle inventory ({})", owner_key, wagon.actor.ObjectId, cleared ? "cleared" : "NOT cleared", shut ? "sent" : "NOT sent");
}

}  // namespace aoc::net
