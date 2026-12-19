// Out-of-line GameServer members split from ship_views.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "features/anticheat/data/vehicle_rules.h"

// Needs net/npc/player_body.h (aoc::net::PlayerBody). Included inside GameServer (game_server.h), after boats.inl.
// ---- Other players' views of a boat that is out (net/boats/ship_view.h) ----
// INFERRED (docs/boats.md section 4.12): every Corsair capture is the owner's,
// so this is built, as Gregory chose on 2026-10-24, from the caravan
// observer path (features/caravans/net/caravan_views.h,
// "L__Wagon_Created_by_Other_Player") on the population channels the
// Cleric's pets use (GameServer::sync_pet_actor_views): the owner's own
// ShipOpen payload as a SimulatedProxy, its other parts, the Corsair's fish
// tanks and radar on channels of their own (`sync_ship_parts`), movement (the
// first placement reliably, as the pets' is, then relayed move by move as a
// driven wagon's is: `tick_ship_relays`), the helm's RiderPtr with the seat the
// remote mount path gives a rider (RemotePlayers::mount_pass), and a kept close.

/// The boat that is out (Afloat) one of whose parts is `object`
/// (aoc::net::ship_part_of), whoever's it is: what a move on a ship's deck
/// names as its base (`deck_move`, boats.inl). Under client_mu_.
const aoc::net::ActiveBoat* GameServer::deck_ship_of(uint64_t object, uint32_t server, uint32_t randomizer) const {
    for (const auto& [_, owner] : clients_) {
        if (!owner.active_boat) continue;
        const auto& boat = *owner.active_boat;
        if (boat.phase != aoc::net::BoatPhase::Afloat || !boat.ship) continue;
        if (aoc::net::ship_part_of(boat.ship->actor, object, server, randomizer)) return &boat;
    }
    // A ship whose owner logged off stays a deck to walk on (net/boats/parked_ships.h, #1247).
    for (const auto& [_, parked] : parked_ships_.all())
        if (parked.boat.ship && aoc::net::ship_part_of(parked.boat.ship->actor, object, server, randomizer)) return &parked.boat;
    return nullptr;
}

const aoc::net::ActiveBoat* GameServer::deck_ship_of(const aoc::wire::PackedCharacterMove& move) const {
    return move.based || move.on_deck ? deck_ship_of(move.base_object, move.base_server, move.base_randomizer) : nullptr;
}


/// Whether `client` holds `boat` whole: its own boat out, or a view of
/// another's that is open with its parts sent (`extras_sent`), the same the
/// helm seat waits for. A deck move on any other is not taken (`deck_move`),
/// and a viewer that does not hold it is not told a walker's place on it
/// (RemotePlayers, IRemotePlayerSink::knows_ship_part).
bool GameServer::ship_known_to(const ClientState& client, const aoc::net::ActiveBoat& boat) const {
    if (boat.phase != aoc::net::BoatPhase::Afloat || !boat.ship) return false;
    if (client.active_boat && &*client.active_boat == &boat) return true;
    const auto view = client.ship_views.find(boat.ship->actor.ObjectId);
    return view != client.ship_views.end() && view->second.known(boat.block_base) && view->second.extras_sent;
}


/// Shuts every view of the ship `actor` (the boat closes or rises anew).
void GameServer::close_ship_views(uint64_t actor) {
    for (auto& [key, viewer] : clients_) {
        const auto found = viewer.ship_views.find(actor);
        if (found == viewer.ship_views.end()) continue;
        found->second.retiring = true;
        // An incomplete open finishes on the viewer's next pass before its
        // close, as the pets' do: never a close on a channel with no actor.
        if (!found->second.opened) continue;
        close_ship_view(viewer, key, found->second);
        viewer.ship_views.erase(found);
    }
}

void GameServer::close_ship_view(ClientState& viewer, const std::string& viewer_key, aoc::net::ShipView& view) {
    const auto actor = view.actor.ObjectId;
    // The helmsman this viewer was shown on it gets off with it.
    if (view.rider_sent && *view.rider_sent) show_ship_rider(viewer, viewer_key, view, 0, nullptr);
    // Its fish tanks and radar go before it, as the owner's close_boat_actors
    // closes them before the ship.
    const auto parts = view.parts.size();
    close_ship_parts(viewer, viewer_key, view);
    const auto channel = viewer.population_channels.channel_of(actor);
    const bool closed = send_channel_close(viewer, viewer.addr, viewer_key, channel, CloseKept::Kept);
    if (closed) release_channel(viewer, actor);
    else viewer.population_channels.abandon(actor);
    spdlog::info("[Boat] ship {:#x} is no longer shown to {} (channel {} {}; {} part(s) closed before it)", actor, viewer_key,
                 channel, closed ? "closed" : "abandoned", parts);
}


/// Closes every fish tank and radar `view` holds (kept closes, reason
/// Destroyed). A part whose open is part-way out is finished first -- never a
/// close on a channel whose actor the client has not got whole; one that
/// sent nothing gives its channel back; one that cannot be finished or
/// closed is abandoned.
void GameServer::close_ship_parts(ClientState& viewer, const std::string& viewer_key, aoc::net::ShipView& view) {
    for (auto& part : view.parts) {
        const auto channel = viewer.population_channels.channel_of(part.actor);
        if (!part.opened && part.next > 0) deliver_open(viewer, viewer_key, channel, part);
        if (part.opened) {
            if (send_channel_close(viewer, viewer.addr, viewer_key, channel, CloseKept::Kept)) release_channel(viewer, part.actor);
            else viewer.population_channels.abandon(part.actor);
        } else if (part.next == 0) {
            release_channel(viewer, part.actor);
        } else {
            viewer.population_channels.abandon(part.actor);
        }
    }
    view.parts.clear();
}


/// The Corsair's fish tanks and radar for one viewer of the ship
/// (open_boat_attachments' actors, `ShipObserverOpen::attachments`): each on a
/// population channel of its own once the ship's own parts went -- they hang
/// on its mesh -- and the ship's port pointed at it once its open is out.
/// Counts its opens against the pass's `limit`, as the ship's own do.
/// AOC_SHIP_VIEW_PARTS_OFF=1 shows the hull alone, as before.
void GameServer::sync_ship_parts(ClientState& viewer, const std::string& viewer_key, aoc::net::ShipView& view,
                     const aoc::net::ActiveBoat& boat, uint32_t ship_channel, int limit, int& attempted) {
    if (aoc::config::dev_settings::flag("AOC_SHIP_VIEW_PARTS_OFF")) return;
    const auto& open = *boat.observer_open;
    for (const auto index : aoc::net::ship_parts_owed(view, open, boat.block_base)) {
        const auto& part = open.attachments[index];
        const auto actor = part.actor.ObjectId;
        if (attempted >= limit || !viewer.population_channels.may_open(actor)) continue;
        const auto channel = acquire_channel(viewer, actor);
        if (!channel) continue;
        aoc::net::ShipPartView shown;
        shown.actor = actor;
        try {
            shown.fragments = aoc::net::NpcEmitter::open_pieces(part.payload, part.split, channel,
                                                                 next_open_sequence(viewer, channel, shown.reopen));
        } catch (const std::exception& ex) {
            // Not asked again every pass: it is kept begun, with nothing to send.
            spdlog::warn("[Boat] {}: its part {:#x} cannot be opened for {}: {}", boat.name, actor, viewer_key, ex.what());
            release_channel(viewer, actor);
            shown.fragments.clear();
            shown.port_sent = true;
        }
        view.parts.push_back(std::move(shown));
    }
    for (auto& shown : view.parts) {
        if (!shown.opened && shown.fragments.empty()) continue;   // one that could not be built
        const auto channel = viewer.population_channels.channel_of(shown.actor);
        if (!shown.opened) {
            if (attempted >= limit) continue;
            ++attempted;
            if (!deliver_open(viewer, viewer_key, channel, shown)) continue;
            spdlog::info("[Boat] {}'s part {:#x} is shown to {} on channel {}", boat.name, shown.actor, viewer_key, channel);
        }
        if (shown.port_sent) continue;
        for (const auto& part : open.attachments)
            if (part.actor.ObjectId == shown.actor) {
                if (!send_on_mount_channel(viewer, viewer_key, ship_channel, part.port))
                    spdlog::warn("[Boat] {}: its port could not be pointed at a part for {}", boat.name, viewer_key);
                // Retail passes InteractVisibleStateMap/InteractGameplayStateMap per viewer (protocol-ref/protocol-ref):
                // without the viewer's own GUID entry, passengers get no F prompt on fish tanks or radar.
                if (const auto viewer_guid = aoc::protocol::emit::CharacterGuidCodec::parse(viewer.char_id)) {
                    if (!send_on_mount_channel(
                            viewer, viewer_key, channel,
                            aoc::protocol::emit::ShipOpenCodec::ic_maps(
                                aoc::net::ShipLayout::at(part.actor, aoc::net::AttachmentLayout::kInteractable),
                                part.interact_zone, *viewer_guid, true, true)))
                        spdlog::warn("[Boat] {}: its part {:#x}'s input maps could not be sent to {}", boat.name,
                                     shown.actor, viewer_key);
                }
                // Its alignments as they stand now: its ship may have entered or left a lawless zone since it rose
                // (`refresh_ship_alignment`).
                if (!aoc::config::dev_settings::flag("AOC_SHIP_ALIGNMENT_REFRESH_OFF"))
                    if (const auto alignment = ship_part_alignment_block(boat, shown.actor))
                        send_on_mount_channel(viewer, viewer_key, channel, *alignment);
                break;
            }
        shown.port_sent = true;   // a lost port is not sent twice into a live channel, as the parts' bunches are not
    }
}


/// Seats `rider` (its body on this connection; 0: nobody) at the ship's helm
/// for one viewer, or takes the one it was shown off: RemotePlayers::mount_pass
/// (remote_players.cpp, the ridden and unridden branches). The ship is a
/// population channel on the viewer's connection, except for the boat's own
/// owner, whose connection holds it on its boat channel: `ship_channel_override`
/// (`sync_own_boat_helm`). `keep_ship_rider`: taking a rider off leaves the ship's
/// RiderPtr as it is and unseats the body alone -- for a connection that sits at
/// the helm itself, whose RiderPtr is its own pawn (`aoc::net::ship_rider_step`).
bool GameServer::show_ship_rider(ClientState& viewer, const std::string& viewer_key, const aoc::net::ShipView& view,
                     uint64_t rider, const aoc::net::ActiveBoat* boat, uint32_t ship_channel_override,
                     bool keep_ship_rider) {
    namespace emit = aoc::protocol::emit;
    using emit::MountLinkCodec;
    const auto ship_channel = ship_channel_override ? ship_channel_override
                                                    : viewer.population_channels.channel_of(view.actor.ObjectId);
    const uint64_t body_id = rider ? rider : view.rider_sent.value_or(0);
    const auto* body = body_id ? find_body_guid(body_id) : nullptr;
    if (!rider) {
        bool ok = keep_ship_rider ||
                  send_on_mount_channel(viewer, viewer_key, ship_channel, aoc::net::NpcEmitter::rider_block(view.actor, {}));
        // RemotePlayers::unseat_body: put down where this viewer was told the
        // ship was, capsule 197 cm above (remote_players.cpp). Never the
        // origin: a failed movement bunch must not drop the helmsman there.
        const auto body_channel = body ? viewer.population_channels.channel_of(body->ObjectId) : 0;
        if (body && body_channel && view.movement_sent) {
            const auto interact = aoc::net::PlayerBody::at(*body, aoc::net::PlayerBody::kInteractInfo);
            const auto& at = *view.movement_sent;
            const auto* vessel = boat ? boat_catalog().vessel(boat->record) : nullptr;
            const auto dismount_offset = vessel && vessel->rider ? vessel->rider->dismount_offset_cm : std::nullopt;
            const auto unseat_at = aoc::net::ship_helm_dismount_point({at[0], at[1], at[2]}, at[3], dismount_offset);
            ok = send_on_mount_channel(viewer, viewer_key, body_channel,
                                       MountLinkCodec::unseated(unseat_at[0], unseat_at[1], unseat_at[2], at[3], {}, {},
                                                                /*remote_role=*/1)) && ok;
            ok = send_on_mount_channel(viewer, viewer_key, body_channel,
                                       MountLinkCodec::mounted_at({interact.ObjectId, interact.ServerId,
                                                                   interact.Randomizer}, {})) && ok;
            // Restore MOVE_Walking (h33=1) with null MovementBase so the observer proxy leaves MOVE_None (#1338).
            auto body_view = viewer.remote_player_views.find(body->ObjectId);
            const uint16_t next_base = (body_view != viewer.remote_player_views.end())
                                           ? (body_view->second.floor_sent == 0xffff
                                                  ? uint16_t{1}
                                                  : static_cast<uint16_t>(body_view->second.floor_sent + 1))
                                           : uint16_t{1};
            const aoc::net::NpcEmitter::MovementBase clear_base{next_base, {}};
            if (send_on_mount_channel(viewer, viewer_key, body_channel,
                                      aoc::net::NpcEmitter::movement_update(
                                          unseat_at[0], unseat_at[1], unseat_at[2], at[3], 0, 0, 0, false,
                                          static_cast<float>(world_seconds()), uint8_t{0}, &clear_base, uint8_t{1})) &&
                body_view != viewer.remote_player_views.end()) {
                body_view->second.floor_sent = next_base;
                body_view->second.floor_repeat = 0;
                body_view->second.deck_sent = false;
                body_view->second.mode_sent = 1;
            }
        }
        return ok;
    }
    if (!body || !boat) return false;
    const auto body_channel = viewer.population_channels.channel_of(body->ObjectId);
    if (!body_channel) return false;
    // Retail board_seat_corsair_pkt3004 clears ReplicatedBasedMovement (h23..h28) and sets
    // ReplicatedMovementMode=0 (MOVE_None) before seating so stale deck MovementBase / MOVE_Walking does not
    // fight MountSocket and fling the driver off the ship for observers (#1338).
    auto body_view = viewer.remote_player_views.find(body->ObjectId);
    const uint16_t next_base = (body_view != viewer.remote_player_views.end())
                                   ? (body_view->second.floor_sent == 0xffff
                                          ? uint16_t{1}
                                          : static_cast<uint16_t>(body_view->second.floor_sent + 1))
                                   : uint16_t{1};
    const aoc::net::NpcEmitter::MovementBase clear_base{next_base, {}};
    if (!send_on_mount_channel(viewer, viewer_key, body_channel,
                               aoc::net::NpcEmitter::movement_update(
                                   boat->where[0], boat->where[1], boat->where[2], boat->facing, 0, 0, 0, false,
                                   static_cast<float>(world_seconds()), uint8_t{0}, &clear_base, uint8_t{0})))
        return false;
    if (body_view != viewer.remote_player_views.end()) {
        body_view->second.floor_sent = next_base;
        body_view->second.floor_repeat = 0;
        body_view->second.deck_sent = false;
        body_view->second.mode_sent = 0;
    }
    const auto mesh = aoc::net::ShipLayout::at(view.actor, aoc::net::ShipLayout::kMesh);
    const auto interact = aoc::net::PlayerBody::at(*body, aoc::net::PlayerBody::kInteractInfo);
    return send_on_mount_channel(viewer, viewer_key, ship_channel, aoc::net::NpcEmitter::rider_block(view.actor, *body)) &&
           send_on_mount_channel(viewer, viewer_key, body_channel,
                                 MountLinkCodec::seated_on(view.actor.ObjectId, view.actor.ServerId,
                                                           view.actor.Randomizer, boat->rider_socket,
                                                           {mesh.ObjectId, mesh.ServerId, mesh.Randomizer},
                                                           boat->ride_zone)) &&
           send_on_mount_channel(viewer, viewer_key, body_channel,
                                 MountLinkCodec::mounted_at({interact.ObjectId, interact.ServerId, interact.Randomizer},
                                                            {view.actor.ObjectId, view.actor.ServerId,
                                                             view.actor.Randomizer}));
}


/// The guest at the helm of the boat this connection has out (a Rowboat deployed
/// with Public ride, docs/boats.md 4.14), as its own client is shown them. That
/// client holds the guest's body as a remote player (RemotePlayers): a body of its
/// own, on a population channel -- not the pawn the guest's own connection plays,
/// whose GUID this connection never had. So the seat goes the way it goes to any
/// other viewer of the ship (`show_ship_rider`, RiderPtr and the body's seat), on
/// the boat's own channel and only while this connection holds that body; nothing
/// here names the guest's own pawn. Every pass (`sync_ship_views`), so that a body
/// that comes into view after the guest took the helm is seated then and one that
/// went is taken off; `board_boat` and `unboard_boat` call it for the moment itself
/// (`place`: where the guest is put down, a teleport's).
///
/// A guest taken off is taken off the body only, never the ship's RiderPtr, while
/// the owner sits at their own helm (`ship_rider_step`): the unseat that
/// `unboard_boat` could not send is retried by the first pass after, which may be
/// the owner taking their own helm, and an empty RiderPtr there would clear the
/// owner's own. `close_boat_actors` retries it once more before the channel goes.
void GameServer::sync_own_boat_helm(ClientState& owner, const std::string& owner_key,
                                    const aoc::net::CharacterPosition* place) {
    if (!config_.native_mode || is_relay_mode() || owner.bot || !owner.active_boat || !owner.active_boat->ship) return;
    auto& boat = *owner.active_boat;
    uint64_t rider_now = 0;
    if (boat.guest_at_helm() && boat.phase == aoc::net::BoatPhase::Afloat) {
        if (const auto* body = remote_players_.body_of(boat.guest_char)) {
            const auto known = owner.remote_player_views.find(body->ObjectId);
            if (known != owner.remote_player_views.end() && known->second.opened) rider_now = body->ObjectId;
        }
    }
    // What this connection was shown is `guest_body_shown` (0: nobody, which is told: it is not the viewer's unset).
    const auto step = aoc::net::ship_rider_step(boat.guest_body_shown, rider_now, boat.owner_at_helm());
    if (!step) return;
    aoc::net::ShipView own;
    own.actor = boat.ship->actor;
    own.rider_sent = boat.guest_body_shown;
    const aoc::net::CharacterPosition& at = place ? *place : boat.where;
    own.movement_sent = std::array<double, 4>{at[0], at[1], at[2], boat.facing};
    if (show_ship_rider(owner, owner_key, own, step->rider, &boat, boat.ship->channel, step->keep_ship_rider))
        boat.guest_body_shown = step->rider;
}


/// The body GUID of the player whose body actor is `object_id`.
const aoc::protocol::emit::FIntrepidNetworkGUID* GameServer::find_body_guid(uint64_t object_id) const {
    for (const auto& [_, cs] : clients_) {
        const auto* body = remote_players_.body_of(cs.char_id);
        if (body && body->ObjectId == object_id) return body;
    }
    return nullptr;
}


/// Every call: each ship that is out, as it sails, to every other connection
/// that holds it (CaravanService::step_relays' shape, docs/boats.md 4.12
/// "Movement"): handle 7 at the ship's own velocity and 31 on its helmsman's
/// move clock every kShipRelayStepMs while new moves arrive, 67 when it
/// changes for that connection (and twice more), and one update at rest when
/// the moves stop (`ship_relay_step`). Unreliably, as retail sends a wagon's;
/// one the traffic window has no room for is not owed, the next is newer, and
/// the heartbeat's reliable update at rest follows once the relay is idle
/// (`settle_owed`, `sync_ship_views`). A view not yet placed is the
/// heartbeat's: its first placement is reliable, and the helm seat waits for
/// it. AOC_SHIP_RELAY_OFF=1: the heartbeat's reliable update alone, as before.
/// Under client_mu_ (the combat loop).
void GameServer::tick_ship_relays() {
    if (!config_.native_mode || is_relay_mode() || aoc::config::dev_settings::flag("AOC_SHIP_RELAY_OFF")) return;
    const auto now = std::chrono::steady_clock::now();
    for (auto& [owner_key, owner] : clients_) {
        if (!owner.active_boat) continue;
        auto& boat = *owner.active_boat;
        if (boat.phase != aoc::net::BoatPhase::Afloat || !boat.ship) continue;
        const auto update = aoc::net::ship_relay_step(boat.moves, boat.facing, boat.relay, now);
        if (!update) continue;
        const auto actor = boat.ship->actor.ObjectId;
        const std::string helmsman_key = boat.helmsman_key(owner_key);
        // Built when a connection first needs it, once for all of them: with handle 67, and without. Nothing when it
        // cannot be built.
        std::optional<aoc::protocol::emit::BunchWriter> with_input, without_input;
        const auto movement_block = [&](bool tell_input) -> const aoc::protocol::emit::BunchWriter* {
            auto& block = tell_input ? with_input : without_input;
            if (!block) {
                try {
                    block.emplace(aoc::net::NpcEmitter::movement_update(
                        update->location[0], update->location[1], update->location[2], update->yaw, update->velocity[0],
                        update->velocity[1], update->velocity[2], false, static_cast<float>(update->clock),
                        tell_input ? std::optional<uint8_t>(update->input) : std::nullopt));
                } catch (const std::exception& ex) {
                    spdlog::debug("[Boat] {}: no movement update built for its viewers: {}", boat.name, ex.what());
                    return nullptr;
                }
            }
            return &*block;
        };
        // Owner is not driving; relay movement to owner on boat's channel.
        if (helmsman_key != owner_key) {
            if (const auto* block = movement_block(false))
                send_unreliable_block(owner, owner.addr, owner_key, boat.ship->channel, *block);
        }
        for (auto& [viewer_key, viewer] : clients_) {
            if (viewer_key == helmsman_key || viewer_key == owner_key) continue;
            const auto found = viewer.ship_views.find(actor);
            if (found == viewer.ship_views.end()) continue;
            auto& view = found->second;
            if (!view.known(boat.block_base) || !view.movement_sent || !viewer.world_traffic_ready(viewer_key)) continue;
            if (view.relay_input != update->input) {
                view.relay_input = update->input;
                view.relay_input_owed = aoc::net::RemotePlayers::kInputRepeats;
            }
            const bool tell_input = view.relay_input_owed > 0;
            const auto* block = movement_block(tell_input);
            if (!block) break;
            if (!send_unreliable_block(viewer, viewer.addr, viewer_key, viewer.population_channels.channel_of(actor), *block))
                continue;
            if (tell_input) --view.relay_input_owed;
            view.movement_sent = std::array<double, 4>{update->location[0], update->location[1], update->location[2], update->yaw};
            view.settle_owed = true;
        }
    }
}


// ---- A mount nobody rides on a ship's deck (docs/boats.md 4.12 "On the deck") ----

/// The world place, as `boat` is now, of `deck`'s place on one of its parts
/// (`deck_world_point`). Under client_mu_.
std::array<double, 3> GameServer::deck_place_now(const aoc::net::ActiveBoat& boat, const aoc::players::MoveStream::Deck& deck) const {
    const auto part = aoc::net::ship_part_of(boat.ship->actor, deck.object, deck.server, deck.randomizer);
    const bool is_rowboat = boat.kind == aoc::net::BoatKind::Rowboat;
    const bool is_caravel = !is_rowboat && aoc::net::is_caravel_vessel(boat.record, boat.ship->class_path);
    return aoc::net::ship_deck_world_point(boat.where, boat.facing, deck.relative,
        part.value_or(aoc::net::ShipLayout::kWaterShape), is_rowboat, is_caravel);
}

std::optional<std::array<double, 3>> GameServer::caravan_deck_place_now(const ClientState& cs,
                                                            const aoc::players::MoveStream::Deck& deck) const {
    const auto wagon = caravans_.deck_wagon_of(deck.object, deck.server, deck.randomizer);
    if (!wagon || !caravans_.wagon_part_known_to(cs, *wagon)) return std::nullopt;
    return aoc::net::deck_world_point_below(wagon->where, wagon->yaw_deg, deck.relative, wagon->below_root_cm);
}


/// The deck a mount summoned by `cs` stands on (GameServer::summon_mount):
/// the summoner's newest move stood on a part of a ship that is out and that
/// this connection holds (ClientState::moves), was the last move on a deck and
/// is still where the server has them (`deck_move`: not a ride's since, nor a
/// move in the world), and the mount is put `step_x`,
/// `step_y` (cm, in the world) from the summoner's place on that part, turned
/// onto it by the ship's facing and kept to the deck's bounds
/// (features/anticheat/data/vehicle_rules.h), at the summoner's height on it.
/// None off a deck. INFERRED: no summon at sea was captured. Under client_mu_.
std::optional<aoc::players::MoveStream::Deck> GameServer::summon_deck(const ClientState& cs, double step_x, double step_y) const {
    if (!cs.moves.deck || !cs.position_current || *cs.position_current != cs.deck_where ||
        cs.moves.deck->relative != cs.deck_offset)
        return std::nullopt;
    auto on = *cs.moves.deck;
    double deck_yaw_deg = 0.0;
    auto kind = aoc::net::DeckSummonKind::Ship;
    bool on_mesh = true;
    if (const auto* boat = deck_ship_of(on.object, on.server, on.randomizer)) {
        if (!ship_known_to(cs, *boat)) return std::nullopt;
        deck_yaw_deg = boat->facing;
        kind = boat->kind == aoc::net::BoatKind::Rowboat ? aoc::net::DeckSummonKind::Rowboat : aoc::net::DeckSummonKind::Ship;
        const bool is_caravel = boat->kind == aoc::net::BoatKind::Ship &&
                                aoc::net::is_caravel_vessel(boat->record, boat->ship->class_path);
        const auto part = aoc::net::ship_part_of(boat->ship->actor, on.object, on.server, on.randomizer);
        if (part && aoc::net::ship_climb_by_base(*part)) {
            // A mount stands on the mesh; a climbing spline would rotate its horizontal spawn step into the air.
            on.relative = aoc::net::ship_deck_world_point({}, 0, on.relative, *part, false, is_caravel);
            on.relative[2] += aoc::net::deck_base_below_root_cm(aoc::net::ShipLayout::kMesh, false, is_caravel);
            if (is_caravel) on.relative[0] -= aoc::net::kCaravelMeshForwardCm;
            on.object = boat->ship->actor.ObjectId + aoc::net::ShipLayout::kMesh;
            on.root_bone = on.hull_bone = false;
            on_mesh = true;
        } else {
            on_mesh = !part || *part != aoc::net::ShipLayout::kWaterShape;
        }
    } else if (const auto wagon = caravans_.deck_wagon_of(on.object, on.server, on.randomizer)) {
        if (!caravans_.wagon_part_known_to(cs, *wagon)) return std::nullopt;
        deck_yaw_deg = wagon->yaw_deg;
        kind = aoc::net::DeckSummonKind::Caravan;
    } else {
        return std::nullopt;
    }
    auto deck = on;
    deck.relative = aoc::net::clamp_deck_summon_offset(on.relative, step_x, step_y, deck_yaw_deg, kind, on_mesh);
    deck.ship_yaw_deg = deck_yaw_deg;
    return deck;
}


/// Tells the owner's client where its mount, nobody riding it, stands: at
/// `where`, at rest, on its deck (ActiveMount::deck), or on nothing -- a null
/// base, so a place on a deck it was told before no longer holds it. A step of
/// BaseID each time. Reliably on the mount's channel, as the dismount's
/// stand-still is. Under client_mu_.
void GameServer::tell_mount_base(ClientState& cs, const std::string& client_key, ClientState::ActiveMount& mount) {
    mount.base_id = mount.base_id == 0xffff ? 1 : static_cast<uint16_t>(mount.base_id + 1);
    aoc::net::NpcEmitter::MovementBase base{mount.base_id, {}};
    if (mount.deck) {
        base.object = {mount.deck->object, mount.deck->server, mount.deck->randomizer};
        base.relative = aoc::net::NpcEmitter::MovementBase::Relative{
            mount.deck->root_bone, mount.deck->relative, mount.facing, mount.deck->hull_bone};
    }
    try {
        if (!send_on_mount_channel(cs, client_key, mount.channel,
                                   aoc::net::NpcEmitter::movement_update(
                                       mount.where[0], mount.where[1], mount.where[2], mount.facing, 0, 0, 0, false,
                                       cs.movement_stamp(), uint8_t{0}, &base)))
            spdlog::warn("[Boat] {}'s {} could not be told {}", client_key, mount.name,
                         mount.deck ? "the deck it stands on" : "it stands on no deck");
    } catch (const std::exception& ex) {
        spdlog::warn("[Boat] {}'s {}: no update built for its base: {}", client_key, mount.name, ex.what());
    }
}


/// Keeps idle foot passengers carried along with a moving ship or caravan/raft deck between their client move packets.
void GameServer::carry_deck_passengers() {
    for (auto& [key, cs] : clients_) {
        (void)key;
        if (cs.deck_ship == 0 || cs.deck_stepped_off || !cs.moves.deck || !cs.position_current ||
            *cs.position_current != cs.deck_where || cs.moves.deck->relative != cs.deck_offset)
            continue;
        const auto& deck = *cs.moves.deck;
        if (const auto* boat = deck_ship_of(deck.object, deck.server, deck.randomizer)) {
            if (ship_known_to(cs, *boat)) {
                const auto where = deck_place_now(*boat, deck);
                cs.deck_where = where;
                *cs.position_current = where;
            }
            continue;
        }
        if (const auto where = caravan_deck_place_now(cs, deck)) {
            cs.deck_where = *where;
            *cs.position_current = *where;
        }
    }
}


/// A mount nobody rides that stands on a ship's deck (ActiveMount::deck) goes
/// with the ship: where the server has it -- for the remount's reach, the
/// creatures, and the players who see it in the world -- is its place on the
/// deck under the ship as it is now. Its owner's client and the viewers that
/// hold the ship were told the base and carry it themselves (INFERRED, as a
/// walker's: NpcEmitter::MovementBase). A ship that is no longer out, or no
/// longer held by the owner's connection, lets it go where it last stood: the
/// owner is told the base went, the viewers by RemotePlayers::mount_pass.
/// Each combat tick, under client_mu_.
/// Resolves the ship or raft deck a Summoner's pet should stand on (#1338):
/// works for both foot passengers on any deck (`summon_deck`) and seated helmsmen on any Corsair/Rowboat.
std::optional<aoc::players::MoveStream::Deck> GameServer::owner_pet_deck(const ClientState& cs, double standing_cm) const {
    const double height_delta = standing_cm - aoc::world::kPlayerStandingHeightCm;
    // Its owner at their own helm: a guest sailing their Rowboat leaves the owner's pet where it stands (docs/boats.md 4.14).
    if (cs.active_boat && cs.active_boat->owner_at_helm() && cs.active_boat->phase == aoc::net::BoatPhase::Afloat &&
        cs.active_boat->ship && ship_known_to(cs, *cs.active_boat)) {
        const auto& boat = *cs.active_boat;
        const auto mesh = aoc::net::ShipLayout::at(boat.ship->actor, aoc::net::ShipLayout::kMesh);
        const bool rowboat = boat.kind == aoc::net::BoatKind::Rowboat;
        aoc::players::MoveStream::Deck deck;
        deck.object = mesh.ObjectId;
        deck.server = mesh.ServerId;
        deck.randomizer = mesh.Randomizer;
        // Mid-deck relative to CharacterMesh0: Corsair deck sample Z=441.0, Rowboat Z=113.0 (vehicle_rules.h).
        deck.relative = rowboat ? std::array<double, 3>{-20.0, 0.0, 113.0 + height_delta}
                                : std::array<double, 3>{150.0, 0.0, 441.0 + height_delta};
        deck.ship_yaw_deg = boat.facing;
        return deck;
    }
    if (auto deck = summon_deck(cs, 0.0, 0.0)) {
        deck->relative[2] += height_delta;
        return deck;
    }
    return std::nullopt;
}

std::optional<std::array<double, 3>> GameServer::pet_deck_place_now(const ClientState& cs,
                                                        const aoc::players::MoveStream::Deck& deck) const {
    if (const auto* boat = deck_ship_of(deck.object, deck.server, deck.randomizer)) {
        if (ship_known_to(cs, *boat)) return deck_place_now(*boat, deck);
        return std::nullopt;
    }
    return caravan_deck_place_now(cs, deck);
}

bool GameServer::pet_deck_known_to(const ClientState& viewer, const aoc::players::MoveStream::Deck& deck) const {
    if (const auto* boat = deck_ship_of(deck.object, deck.server, deck.randomizer))
        return ship_known_to(viewer, *boat);
    if (const auto wagon = caravans_.deck_wagon_of(deck.object, deck.server, deck.randomizer))
        return caravans_.wagon_part_known_to(viewer, *wagon);
    return false;
}


/// Tells the owner's client its pet's ship/raft deck MovementBase (or clears it with a null base), mirroring tell_mount_base (#1338).
void GameServer::tell_pet_base(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet) {
    pet.base_id = pet.base_id == 0xffff ? 1 : static_cast<uint16_t>(pet.base_id + 1);
    aoc::net::NpcEmitter::MovementBase base{pet.base_id, {}};
    if (pet.deck) {
        base.object = {pet.deck->object, pet.deck->server, pet.deck->randomizer};
        base.relative = aoc::net::NpcEmitter::MovementBase::Relative{
            pet.deck->root_bone, pet.deck->relative, pet.facing, pet.deck->hull_bone};
    }
    try {
        if (!send_on_mount_channel(cs, client_key, pet.channel,
                                   aoc::net::NpcEmitter::movement_update(
                                       pet.where[0], pet.where[1], pet.where[2], pet.facing, 0, 0, 0, false,
                                       cs.movement_stamp(), uint8_t{0}, &base)))
            spdlog::warn("[Pet] {}'s {} could not be told {}", client_key, pet.name,
                         pet.deck ? "the deck it stands on" : "it stands on no deck");
    } catch (const std::exception& ex) {
        spdlog::warn("[Pet] {}'s {}: no update built for its base: {}", client_key, pet.name, ex.what());
    }
}

void GameServer::carry_deck_mounts() {
    if (!config_.native_mode || is_relay_mode()) return;
    carry_deck_passengers();
    for (auto& [key, cs] : clients_) {
        if (cs.active_pet && cs.active_pet->deck) {
            auto& pet = *cs.active_pet;
            if (const auto where = pet_deck_place_now(cs, *pet.deck)) {
                pet.where = *where;
                if (pet.brain) pet.brain.emplace(aoc::world::NpcPoint{(*where)[0], (*where)[1], (*where)[2]}, pet.facing, pet_brain_config());
            } else {
                pet.deck.reset();
                tell_pet_base(cs, key, pet);
            }
        }
        if (!cs.active_mount || cs.active_mount->ridden || !cs.active_mount->deck) continue;
        auto& mount = *cs.active_mount;
        const auto& deck = *mount.deck;
        const auto* boat = deck_ship_of(deck.object, deck.server, deck.randomizer);
        if (boat && ship_known_to(cs, *boat)) {
            mount.where = deck_place_now(*boat, deck);
            continue;
        }
        if (const auto wagon_where = caravan_deck_place_now(cs, deck)) {
            mount.where = *wagon_where;
            continue;
        }
        mount.deck.reset();
        tell_mount_base(cs, key, mount);
        spdlog::info("[Boat] {}'s {} is left at ({:.0f}, {:.0f}, {:.0f}): the ship under it is no longer out to its owner",
                     key, mount.name, mount.where[0], mount.where[1], mount.where[2]);
    }
}


/// One viewer's pass over every other player's boat: open what is out and in
/// range; move what it knows and seat its owner when this viewer sees them;
/// close what went or sailed off.
void GameServer::sync_ship_views(ClientState& viewer, const std::string& viewer_key) {
    if (!config_.native_mode || is_relay_mode() || viewer.phase < ClientState::CONNECTED || viewer.bot ||
        !viewer.world_bootstrap_complete) return;
    // The guest at the helm of the boat this connection has out is seated for its owner here (docs/boats.md 4.14).
    sync_own_boat_helm(viewer, viewer_key);
    struct Desired {
        const aoc::net::ActiveBoat* boat = nullptr;
        const aoc::protocol::emit::FIntrepidNetworkGUID* owner_body = nullptr;
        bool viewer_at_helm = false;   // this viewer is the guest sailing it: their view stays, and is told nothing of the helm
        bool parked = false;           // its owner logged off (4.13): there is nobody to board it through
        std::string owner_client;      // the owner's connection, whose live list the ship inherits; empty when parked
    };
    std::map<uint64_t, Desired> wanted;
    if (viewer.position_current) {
        const auto radius = std::max(0.0, world_object_radius_cm_);
        // A ship this viewer holds is kept to the radius RemotePlayers keeps its
        // owner's body to (x1.25, kShipKeepRadiusScale). Closed at the open
        // radius, between the two the ship went and its helmsman's body stayed,
        // unseated on the water where the ship was last shown.
        const bool hysteresis = !aoc::config::dev_settings::flag("AOC_SHIP_VIEW_KEEP_RADIUS_OFF");
        const bool owner_gate = aoc::config::dev_settings::flag("AOC_SHIP_VIEW_OWN_PLACE_OFF");
        for (const auto& [owner_key, owner] : clients_) {
            if (owner_key == viewer_key || owner.phase < ClientState::CONNECTED || !owner.active_boat) continue;
            const auto& boat = *owner.active_boat;
            if (boat.phase != aoc::net::BoatPhase::Afloat || !boat.ship || !boat.observer_open) continue;
            // The guest sailing this boat holds it through this view: their boat channel is this view's channel
            // (`board_boat`'s rider_boat_channel, ClientState::RiddenBoat), so the view stays wanted and open. What a
            // helmsman is not told -- the ship's place, the helm's rider -- is skipped below, not the view.
            const bool viewer_at_helm = boat.helmsman_is(owner_key, viewer_key);
            // The ship is shown by its own place, as retail culls it: BP_NavalVehicleBase sets its own
            // NetCullDistanceSquared (6.25e8, 250 m; docs/boats.md 4.12, #800), so an unridden boat stays in view
            // beside a viewer whose owner walked or swam off. The owner's body is only the helm seat's rider, and
            // only when this viewer is shown it. AOC_SHIP_VIEW_OWN_PLACE_OFF=1 keeps the old gate on the owner.
            const aoc::protocol::emit::FIntrepidNetworkGUID* seen_body = nullptr;
            const std::string rider_char = boat.helmsman_char(owner.char_id);
            if (const auto* body = remote_players_.body_of(rider_char)) {
                const auto known = viewer.remote_player_views.find(body->ObjectId);
                if (known != viewer.remote_player_views.end() && known->second.opened) seen_body = body;
            }
            if (!seen_body && owner_gate && !viewer_at_helm) continue;
            const bool held = viewer.ship_views.count(boat.ship->actor.ObjectId) != 0;
            if (!aoc::net::ship_in_view(*viewer.position_current, boat.where,
                                        aoc::net::ship_view_radius(radius, held, hysteresis))) continue;
            wanted.emplace(boat.ship->actor.ObjectId, Desired{&boat, seen_body, viewer_at_helm, false, owner_key});
        }
        // A ship whose owner logged off stays in view, nobody at its helm (net/boats/parked_ships.h, #1247). The old
        // owner gate has no owner to go by: it shows none.
        if (!owner_gate)
            for (const auto& [_, parked] : parked_ships_.all()) {
                if (!parked.boat.ship || !parked.boat.observer_open) continue;
                const bool held = viewer.ship_views.count(parked.boat.ship->actor.ObjectId) != 0;
                if (!aoc::net::ship_in_view(*viewer.position_current, parked.boat.where,
                                            aoc::net::ship_view_radius(radius, held, hysteresis))) continue;
                wanted.emplace(parked.boat.ship->actor.ObjectId, Desired{&parked.boat, nullptr, false, true});
            }
    }
    const int limit = std::max(0, population_opens_per_tick_);
    int attempted = 0;
    for (auto it = viewer.ship_views.begin(); it != viewer.ship_views.end();) {
        auto& view = it->second;
        const auto desired = wanted.find(it->first);
        if (desired == wanted.end() || desired->second.boat->block_base != view.launch) view.retiring = true;
        const auto channel = viewer.population_channels.channel_of(it->first);
        if (!view.opened && attempted < limit) {
            ++attempted;
            deliver_open(viewer, viewer_key, channel, view);
        }
        if (view.opened && view.retiring) {
            close_ship_view(viewer, viewer_key, view);
            it = viewer.ship_views.erase(it);
            continue;
        }
        ++it;
    }
    for (const auto& [actor, desired] : wanted) {
        const auto& boat = *desired.boat;
        auto found = viewer.ship_views.find(actor);
        if (found == viewer.ship_views.end()) {
            if (attempted >= limit || !viewer.population_channels.may_open(actor)) continue;
            const auto channel = acquire_channel(viewer, actor);
            if (!channel) continue;
            ++attempted;
            aoc::net::ShipView view;
            view.actor = boat.ship->actor;
            view.launch = boat.block_base;
            const auto& open = *boat.observer_open;
            view.fragments = aoc::net::NpcEmitter::open_pieces(open.payload, open.split, channel,
                                                               next_open_sequence(viewer, channel, view.reopen));
            // The hull's Health chain on this connection starts where the open leaves it (docs/boats.md 4.15).
            view.stat_key = open.stat_key;
            view.health_sent = open.health;
            found = viewer.ship_views.emplace(actor, std::move(view)).first;
            deliver_open(viewer, viewer_key, channel, found->second);
            // One line per view, so a two-client round can be read from the log.
            spdlog::info("[Boat] {} is shown to {} on channel {} (launch {:#x}){}", boat.name, viewer_key, channel,
                         boat.block_base, found->second.opened ? "" : "; its open is still going out");
        }
        auto& view = found->second;
        if (!view.known(boat.block_base)) continue;
        const auto channel = viewer.population_channels.channel_of(actor);
        if (!view.extras_sent) {
            bool all = true;
            for (const auto& extras : boat.observer_open->extras)
                all = send_on_mount_channel_with_exports(viewer, viewer_key, channel, extras) && all;
            // The interactables' two state maps (fields 9, 10) under this viewer's OWN CharacterGuid, after the extras
            // exported the components: the client reads its own entry of them (protocol-ref the visible map,
            // protocol-ref the gameplay map; docs/boats.md 4.14, 11). Which ones: `ship_viewer_maps` -- the Corsair's
            // ramps and ladder, and the helm of a Rowboat a guest may take, not of one whose owner logged off (4.13).
            if (const auto viewer_guid = aoc::protocol::emit::CharacterGuidCodec::parse(viewer.char_id)) {
                const bool helm_open = !desired.parked && boat.helm_open_to_guests();
                const bool climb_parts = boat.kind == aoc::net::BoatKind::Ship && boat_settings().ship_extra_components;
                const bool is_caravel = boat.kind == aoc::net::BoatKind::Ship &&
                                        aoc::net::is_caravel_vessel(boat.record, boat.ship->class_path);
                aoc::protocol::emit::BunchWriter maps;
                auto emit_map = [&](const aoc::net::ShipViewerMap& owed) {
                    const auto block = aoc::protocol::emit::ShipOpenCodec::ic_maps(
                        aoc::net::ShipLayout::at(boat.ship->actor, owed.part), owed.input, *viewer_guid, owed.visible,
                        owed.usable);
                    maps.write_bit_range(block.data(), 0, block.bit_pos());
                };
                if (is_caravel) {
                    if (climb_parts) {
                        for (const auto& owed : aoc::net::ship_caravel_climb_maps()) emit_map(owed);
                    }
                } else {
                    for (const auto& owed : aoc::net::ship_viewer_maps(helm_open, climb_parts)) {
                        const auto block = aoc::protocol::emit::ShipOpenCodec::ic_maps(
                            aoc::net::ShipLayout::at(boat.ship->actor, owed.part), owed.input, *viewer_guid,
                            owed.visible, owed.usable);
                        maps.write_bit_range(block.data(), 0, block.bit_pos());
                    }
                }
                if (maps.bit_pos() != 0) all = send_on_mount_channel(viewer, viewer_key, channel, maps) && all;
            }
            // Its alignments as they stand now: the open is the one it rose with, and its owner's list may have moved since
            // (`refresh_ship_alignment`, #1784). A parked ship's owner is gone: its open's list stands.
            if (!desired.owner_client.empty() && !aoc::config::dev_settings::flag("AOC_SHIP_ALIGNMENT_REFRESH_OFF"))
                all = send_on_mount_channel(viewer, viewer_key, channel, ship_alignment_block_of(desired.owner_client, boat)) && all;
            view.extras_sent = true;   // a lost part is not sent twice into a live channel
            view.extras_checkpoint = viewer.reliable_resend.checkpoint();
            if (!all) spdlog::warn("[Boat] {}: a part of it could not be shown to {}", boat.name, viewer_key);
        }
        sync_ship_parts(viewer, viewer_key, view, boat, channel, limit, attempted);
        // The hull's Health as it stands now, once its parts went: a wound since the open, or one it rose again with (4.15).
        if (view.extras_sent && !send_ship_health_to_view(viewer, viewer_key, view, boat, channel))
            spdlog::warn("[Boat] {}'s Health could not be shown to {}", boat.name, viewer_key);
        // The guest sailing it is driven by their own client: the ship's place is theirs (they send it), so it is not told
        // one, and nobody is shown seated beside their own seat (`board_boat` gave them the helm). What they were shown at
        // the helm BEFORE they sat is still taken off it below (`ship_rider_step`, own_seat), or it stays seated.
        const bool relay_on = !aoc::config::dev_settings::flag("AOC_SHIP_RELAY_OFF");
        const bool relaying = relay_on && aoc::net::ship_relay_active(boat.relay, std::chrono::steady_clock::now());
        // The first placement goes now and reliably: the helm seat waits for it. After it, the relay carries the ship
        // while it sails (`tick_ship_relays`), and this says nothing; once the relay is idle, one reliable update at rest
        // if it relayed since the last (`settle_owed`: a lost stop) or the ship is not where this viewer was told.
        if (!desired.viewer_at_helm &&
            (!view.movement_sent ||
             (!relaying && (view.settle_owed || aoc::net::ship_movement_owed(view.movement_sent, boat.where, boat.facing))))) {
            // Handle 31 on the clock the relay states (the helmsman's moves'), the world's before any move.
            const double clock = relay_on && boat.moves.seq ? boat.moves.clock : world_seconds();
            if (send_on_mount_channel(viewer, viewer_key, channel,
                                      aoc::net::NpcEmitter::movement_update(boat.where[0], boat.where[1], boat.where[2],
                                                                            boat.facing, 0, 0, 0, false,
                                                                            static_cast<float>(clock), uint8_t{0}))) {
                view.movement_sent = std::array<double, 4>{boat.where[0], boat.where[1], boat.where[2], boat.facing};
                view.settle_owed = false;
            }
        }
        // A helmsman this viewer is not shown is not seated: the helm reads empty until their body comes into view.
        const uint64_t rider_now = boat.ridden && desired.owner_body ? desired.owner_body->ObjectId : 0;
        const auto step = aoc::net::ship_rider_step(view.rider_sent, rider_now, desired.viewer_at_helm);
        // A seat waits until this viewer has a ship position and has ACKed extras (CharacterMesh0 export)
        // so AttachComponent never resolves to nullptr on a cross-channel race (#1338).
        if (step && view.movement_sent &&
            (!step->rider || !viewer.reliable_resend.pending_through(channel, view.extras_checkpoint)) &&
            show_ship_rider(viewer, viewer_key, view, step->rider, &boat, 0, step->keep_ship_rider)) {
            view.rider_sent = step->rider;
            spdlog::info("[Boat] {}'s helm, as shown to {}: {}", boat.name, viewer_key,
                         step->rider ? (boat.guest_at_helm() ? "its rider seated" : "its owner seated") : "nobody");
        }
    }
}
