// Out-of-line GameServer members split from elevators.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "net/emitters/elevator_views.h"
#include "features/anticheat/data/vehicle_rules.h"


/// config/elevators.json, read again within two seconds of a change, as
/// story_settings() is. A missing file is the defaults (off); a broken one says
/// so and keeps what was read before.
const aoc::world::ElevatorSettings& GameServer::elevator_settings() {
    // The file is looked at once in two seconds, not at every heartbeat, as `story_settings()`: it is asked for every
    // connection on every world-object pass (a file-system call each, docs/load-test.md).
    const auto now = std::chrono::steady_clock::now();
    if (elevator_settings_ && now < elevator_settings_checked_ + std::chrono::seconds(2)) return *elevator_settings_;
    elevator_settings_checked_ = now;
    const auto path = aoc::util::resolve_runtime_directory("config") / "elevators.json";
    std::error_code error;
    const auto written = std::filesystem::last_write_time(path, error);
    const auto stamp = error ? std::nullopt : std::optional<std::filesystem::file_time_type>(written);
    if (elevator_settings_ && stamp == elevator_settings_written_) return *elevator_settings_;
    elevator_settings_written_ = stamp;
    std::vector<std::string> warnings;
    bool missing = false;
    try {
        elevator_settings_ = aoc::world::ElevatorSettings::load(path, &warnings, &missing);
    } catch (const std::exception& ex) {
        spdlog::warn("[Elevator] {} could not be read ({}); {}", path.string(), ex.what(),
                     elevator_settings_ ? "the switches read before stay" : "the defaults apply: the lifts are off");
        if (!elevator_settings_) elevator_settings_.emplace();
        return *elevator_settings_;
    }
    for (const auto& warning : warnings) spdlog::warn("[Elevator] {}: {}", path.string(), warning);
    const auto& s = *elevator_settings_;
    const auto on = [](bool value) { return value ? "on" : "off"; };
    spdlog::info("[Elevator] Lifts {} ({}{}): {} shafts, gates {}, platform {} at {} a second, riding {}, radius {}{}",
                 on(s.enabled), path.string(), missing ? ", missing: the defaults" : "",
                 s.all_shafts ? "every" : "the enabled", on(s.gates), on(s.platform), s.update_hz, on(s.ride),
                 s.radius_cm > 0 ? fmt::format("{:.0f} cm", s.radius_cm) : std::string("the world objects'"),
                 s.client_cycle ? "; client_cycle: RemoteRole Authority, the client runs each cycle itself" : "");
    return *elevator_settings_;
}

bool GameServer::elevators_on() { return elevators_override_.value_or(elevator_settings().enabled); }

double GameServer::elevator_seconds(std::chrono::steady_clock::time_point now) const {
    return std::chrono::duration<double>(now - elevator_epoch_).count();
}

aoc::world::ElevatorState GameServer::elevator_state(size_t index, std::chrono::steady_clock::time_point now) const {
    return aoc::world::elevator_state_at(elevator_sites_[index].shaft, elevator_seconds(now));
}


// What each pass decides is net/emitters/elevator_views.h's, where
// test_elevator_views checks it; what follows sends it and keeps the books.

aoc::net::ElevatorShaftReplicated GameServer::elevator_told(const ClientState::ElevatorView& view) {
    aoc::net::ElevatorShaftReplicated out;
    out.top_gate_open = view.top_gate_open;
    out.bottom_gate_open = view.bottom_gate_open;
    out.move_state = view.move_state;
    out.platform_z_cm = view.platform_z_cm;
    return out;
}

void GameServer::elevator_tell(ClientState::ElevatorView& view, const aoc::net::ElevatorShaftReplicated& state) {
    view.top_gate_open = state.top_gate_open;
    view.bottom_gate_open = state.bottom_gate_open;
    view.move_state = state.move_state;
    view.platform_z_cm = state.platform_z_cm;
}

std::string GameServer::elevator_said(const aoc::world::ElevatorState& state) {
    return fmt::format("{} ({:.1f} s into the cycle), MoveState {}, top gate {}, bottom gate {}, platform at {:.0f} cm",
                       aoc::world::elevator_segment_name(state.segment), state.phase_s, state.move_state,
                       state.top_gate_open ? "open" : "shut", state.bottom_gate_open ? "open" : "shut",
                       state.platform_z_cm);
}

bool GameServer::initialize_elevators() {
    if (elevators_initialized_) return true;
    // Like the world objects: replay and relay are not a native world.
    if (!config_.native_mode || is_relay_mode()) return true;
    const auto path = aoc::util::resolve_runtime_directory("config/world") / "elevators.json";
    try {
        const auto catalog = aoc::world::ElevatorCatalog::load(path);
        std::vector<ElevatorSite> sites;
        for (const auto& shaft : catalog.shafts()) {
            const auto allocation = allocate_player_block("elevator:" + shaft.uaid);
            if (!allocation.is_valid()) throw std::runtime_error(shaft.key + ": NetGUID allocation failed");
            ElevatorSite site;
            site.shaft = shaft;
            site.placement.actor = aoc::net::ElevatorShaftEmitter::mint(allocation);
            site.placement.class_path = shaft.class_path;
            site.placement.x_cm = shaft.position_cm[0];
            site.placement.y_cm = shaft.position_cm[1];
            site.placement.z_cm = shaft.position_cm[2];
            site.placement.yaw_deg = shaft.yaw_deg;
            site.placement.scale = shaft.scale;
            site.platform = aoc::net::ElevatorShaftEmitter::platform_bottom(site.placement.actor);
            // Built once, every piece on, at a moment when the platform is
            // under way: a placement the emitter refuses stops the server
            // here, not at the first player to walk up to it.
            const auto state =
                aoc::net::elevator_replicated(aoc::world::elevator_state_at(shaft, shaft.pause_s + shaft.ride_s / 2));
            aoc::net::ElevatorShaftEmitter::build_open(site.placement, state, {}, aoc::net::kPopulationFirstChannel,
                                                       aoc::net::NpcEmitter::kFirstChannelSequence);
            sites.push_back(std::move(site));
        }
        elevator_by_platform_.clear();
        for (size_t i = 0; i < sites.size(); ++i) {
            const auto& site = sites[i];
            elevator_by_platform_[site.platform.ObjectId] = i;
            spdlog::info("[Elevator] {} {}: {} at ({}, {}, {}) yaw {}{}, top {} cm, pause {} s, ride {} s, actor={:#x} "
                         "PlatformBottom={:#x}{}",
                         !site.shaft.class_verified ? "Shaft (its class's export not read: never opens)"
                         : site.shaft.enabled       ? "Shaft"
                                                    : "Shaft (not enabled)",
                         site.shaft.label(), site.shaft.uaid, site.shaft.position_cm[0], site.shaft.position_cm[1],
                         site.shaft.position_cm[2], site.shaft.yaw_deg,
                         site.shaft.scale == std::array<double, 3>{1.0, 1.0, 1.0}
                             ? std::string{}
                             : fmt::format(" scale ({}, {}, {})", site.shaft.scale[0], site.shaft.scale[1],
                                           site.shaft.scale[2]),
                         site.shaft.top_cm, site.shaft.pause_s, site.shaft.ride_s, site.placement.actor.ObjectId,
                         site.platform.ObjectId, site.shaft.start_at_top ? ", starting at the top" : "");
        }
        elevator_sites_ = std::move(sites);
        elevator_epoch_ = std::chrono::steady_clock::now();
        elevators_initialized_ = true;
        if (elevator_sites_.empty())
            spdlog::warn("[Elevator] No lift shaft in {}: none opens, and the Anvils' Elevator Attendants are the way "
                         "up (docs/elevators.md)", path.string());
        else
            spdlog::info("[Elevator] {} lift shafts from {}, {} of them enabled; the lifts are {} (config/elevators.json, "
                         "!elevators on)", elevator_sites_.size(), path.string(), catalog.enabled_count(),
                         elevators_on() ? "on" : "off: the Elevator Attendants are the way up");
        return true;
    } catch (const std::exception& error) {
        // The lifts on: a shaft that cannot be opened stops the server here,
        // not at the first player to walk up to it. Off, bad lift
        // data is no reason to keep the whole server down: it starts with no
        // shaft, and `!elevators` says why.
        if (elevators_on()) {
            spdlog::error("[Elevator] Configuration rejected (startup aborted; the lifts are on, config/elevators.json): "
                          "{}", error.what());
            return false;
        }
        elevator_sites_.clear();
        elevator_by_platform_.clear();
        elevator_rejection_ = error.what();
        elevators_initialized_ = true;
        spdlog::error("[Elevator] Configuration rejected: {} -- the lifts are off (config/elevators.json), so the "
                      "server starts with no lift shaft and the Elevator Attendants are the way up; fix {} and "
                      "restart before turning them on", error.what(), path.string());
        return true;
    }
}


/// How far `cs`'s player is from the middle of shaft `index`, in 3D.
std::optional<double> GameServer::distance_to_elevator(const ClientState& cs, size_t index) const {
    if (!cs.position_current) return std::nullopt;
    const auto& at = *cs.position_current;
    const auto middle = elevator_sites_[index].shaft.middle_cm();
    return std::sqrt((at[0] - middle[0]) * (at[0] - middle[0]) + (at[1] - middle[1]) * (at[1] - middle[1]) +
                     (at[2] - middle[2]) * (at[2] - middle[2]));
}


/// Closes shaft `index` for this connection and gives its channel back:
/// walked out of range, the lifts switched off, or `!elevators reopen`.
bool GameServer::let_go_of_elevator(ClientState& cs, const std::string& client_key, size_t index, const char* why) {
    const auto& site = elevator_sites_[index];
    const auto actor = site.placement.actor.ObjectId;
    const auto channel = channel_for(cs, actor, 0);
    if (!channel || !send_channel_close(cs, cs.addr, client_key, channel, CloseKept::Kept)) return false;
    spdlog::info("[Elevator] {} closes for {} ch={} actor={:#x}: {}", site.shaft.label(), client_key, channel, actor, why);
    release_channel(cs, actor);
    cs.elevator_views.erase(index);
    return true;
}


/// One connection's pass over the shafts, from tick_world_objects: close
/// those it has open that are out of range or no longer to stand, open those
/// within range (and finish an open already started) -- the stations' rules,
/// on the same pool.
void GameServer::tick_elevator_views(ClientState& cs, const std::string& client_key) {
    if (elevator_sites_.empty() || !cs.position_current) return;
    const auto& settings = elevator_settings();
    const double radius = settings.radius_cm > 0 ? settings.radius_cm : world_object_radius_cm_;
    const double close_radius = radius * aoc::world::MonsterPopulation::kCloseRadiusScale;
    const bool on = elevators_on();
    const auto wanted_here = [&](size_t i) { return on && settings.selects(elevator_sites_[i].shaft); };
    std::vector<size_t> close, open;
    // Only a shaft within the close radius or one this connection holds a view of can change anything below
    // (`elevator_view_step`: one not started opens only within `radius`); the distance is measured in 3D from the shaft's
    // middle, which is never less than the plane's. In index order, as the walk over every shaft was.
    elevator_grid_.ensure(elevator_sites_.data(), elevator_sites_.size(), close_radius, [&](size_t i) {
        const auto middle = elevator_sites_[i].shaft.middle_cm();
        return std::pair{static_cast<double>(middle[0]), static_cast<double>(middle[1])};
    });
    std::vector<size_t> nearby;
    elevator_grid_.for_each_near((*cs.position_current)[0], (*cs.position_current)[1], std::max(radius, close_radius),
                                 [&](size_t i) { nearby.push_back(i); });
    for (const auto& [i, view] : cs.elevator_views) nearby.push_back(i);
    std::sort(nearby.begin(), nearby.end());
    nearby.erase(std::unique(nearby.begin(), nearby.end()), nearby.end());
    for (const auto i : nearby) {
        const auto view = cs.elevator_views.find(i);
        const bool started = view != cs.elevator_views.end();
        switch (aoc::net::elevator_view_step(wanted_here(i), started, started && view->second.delivery.opened,
                                             distance_to_elevator(cs, i), radius, close_radius)) {
        case aoc::net::ElevatorViewStep::Close: close.push_back(i); break;
        case aoc::net::ElevatorViewStep::Open: open.push_back(i); break;
        case aoc::net::ElevatorViewStep::Keep: break;
        }
    }
    for (const auto index : close)
        let_go_of_elevator(cs, client_key, index, wanted_here(index) ? "out of range" : "the lifts are off");
    int attempted = 0;
    for (const auto index : open) {
        if (attempted >= world_object_opens_per_tick_) break;
        const auto& site = elevator_sites_[index];
        if (!cs.population_channels.may_open(site.placement.actor.ObjectId)) continue;
        const auto channel = acquire_channel(cs, site.placement.actor.ObjectId);
        if (!channel) {
            if (!cs.elevator_channel_refused)
                spdlog::warn("[Elevator] {} waits for a channel for {}: the pool gives none (open {}, closing {})",
                             site.shaft.label(), client_key, cs.population_channels.open(),
                             cs.population_channels.closing());
            cs.elevator_channel_refused = true;
            break;
        }
        auto& view = cs.elevator_views[index];
        if (view.delivery.fragments.empty()) {
            const auto now = std::chrono::steady_clock::now();
            const auto clock = elevator_state(index, now);
            const auto state = aoc::net::elevator_replicated(clock);
            aoc::net::ElevatorShaftOpenOptions options;
            options.gates = settings.gates;
            options.platform = settings.platform;
            options.client_cycle = settings.client_cycle;
            try {
                const auto sequence = next_open_sequence(cs, channel, view.delivery.reopen);
                view.delivery.fragments =
                    aoc::net::ElevatorShaftEmitter::build_open(site.placement, state, options, channel, sequence);
            } catch (const std::exception& ex) {
                spdlog::error("[Elevator] {} could not be opened for {}: {}", site.shaft.label(), client_key, ex.what());
                cs.elevator_views.erase(index);
                release_channel(cs, site.placement.actor.ObjectId);
                continue;
            }
            // What the client holds once it has the open: what it carried,
            // and the class default for what it did not.
            elevator_tell(view, aoc::net::elevator_held_after_open(state, options));
            view.client_cycle = options.client_cycle;
            view.built_at = now;
            spdlog::info("[Elevator] {} opens for {} ch={} actor={:#x}: {}{}{}", site.shaft.label(), client_key,
                         channel, site.placement.actor.ObjectId,
                         options.client_cycle ? std::string("RemoteRole Authority, the client to run its own cycle "
                                                            "(client_cycle)")
                                              : elevator_said(clock),
                         options.gates || options.client_cycle ? "" : "; the gates and MoveState not sent",
                         options.platform || options.client_cycle ? "" : "; the platform's height not sent");
        }
        ++attempted;
        if (deliver_open(cs, client_key, channel, view.delivery)) {
            cs.elevator_channel_refused = false;
            if (view.delivery.reopen)
                spdlog::debug("[Elevator] {} delivered to {} on ch={} (reopen)", site.shaft.label(), client_key, channel);
        } else {
            spdlog::warn("[Elevator] {} to {} paused after {} fragments; retry next tick", site.shaft.label(), client_key,
                         view.delivery.next);
        }
    }
}


/// The combat loop's pass, at config/elevators.json's `update_hz`: every
/// shaft open to a connection told what changed since it was last told. A
/// gate or MoveState goes out reliably, with the platform's height in the
/// same bunch so where it stops is never lost; the height alone, while it
/// moves, unreliably (retail's NetUpdateFrequency is 20, and a lost one is
/// overtaken by the next).
void GameServer::tick_elevators() {
    if (elevator_sites_.empty()) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < elevator_next_update_) return;
    const auto& settings = elevator_settings();
    // From the last pass's due time, not from now: the combat loop wakes
    // every 16 ms or so, and `now + period` would round every 50 ms up to
    // the next wake -- some 15 a second at 20. A pass behind by a period
    // or more starts again from now.
    const auto period = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(1.0 / settings.update_hz));
    elevator_next_update_ += period;
    if (elevator_next_update_ <= now) elevator_next_update_ = now + period;
    std::vector<std::optional<aoc::world::ElevatorState>> states(elevator_sites_.size());
    for (auto& [client_key, cs] : clients_) {
        if (cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete) continue;
        for (auto& [index, view] : cs.elevator_views) {
            // A client running its own cycle is told nothing more.
            if (!view.delivery.opened || view.client_cycle) continue;
            const auto& site = elevator_sites_[index];
            const auto channel = channel_for(cs, site.placement.actor.ObjectId, 0);
            if (!channel) continue;
            if (!states[index]) states[index] = elevator_state(index, now);
            const auto& clock = *states[index];
            const auto told = elevator_told(view);
            const auto update = aoc::net::elevator_update(told, clock, settings, view.client_cycle);
            if (update.send == aoc::net::ElevatorSend::Reliable) {
                auto blocks = aoc::net::ElevatorShaftEmitter::actor_block(
                    aoc::net::ElevatorShaftEmitter::changed_properties(told, update.want));
                if (update.with_platform) {
                    const auto platform = aoc::net::ElevatorShaftEmitter::platform_block(site.placement.actor,
                                                                                         update.want.platform_z_cm);
                    blocks.write_bit_range(platform.data(), 0, platform.bit_pos());
                }
                if (!send_reliable_blocks(cs, cs.addr, client_key, channel, blocks)) continue;
                elevator_tell(view, update.want);
                spdlog::debug("[Elevator] {} for {} ch={}: {}", site.shaft.label(), client_key, channel,
                              elevator_said(clock));
            } else if (update.send == aoc::net::ElevatorSend::Unreliable) {
                // Not while the client is behind on its acks: the next
                // height overtakes this one anyway.
                if (!cs.world_traffic_ready(client_key)) continue;
                if (!send_unreliable_block(cs, cs.addr, client_key, channel,
                                           aoc::net::ElevatorShaftEmitter::platform_block(site.placement.actor,
                                                                                          update.want.platform_z_cm)))
                    continue;
                elevator_tell(view, update.want);
            }
        }
    }
}


/// A move on the pawn's channel that names a movement base (game_server_inbound.cpp):
/// when the base is a platform this server opened and riding is on, the
/// player is where the move says on it -- the shaft's root, plus the
/// platform's height as this connection was last told it, plus the move's
/// location under the shaft's yaw. That move, in the world, goes into
/// `rides`, which the receive path takes once it knows the packet is in
/// order (`take_elevator_rides`): where the player is, what the players who
/// see them are told, and their facing. True when it was put in the world,
/// and the move is then answered like one on the ground, in order or not.
/// Pressing to move is the caller's (`last_moved_at`): the lift carrying a
/// player is not the player moving, and a ride is neither a grounded
/// checkpoint nor a floor a creature follows.
///
/// While a teleport is under way (`!goto` from the platform), the teleport
/// answers the character's own moves (net/emberspring_service.h): the move,
/// in the world, goes into `teleport_moves` -- the receive path's list --
/// so its answer is the correction that moves the player, not an ack.
/// Under client_mu_.
bool GameServer::ride_elevator(ClientState& cs, const std::string& client_key, const aoc::wire::PackedCharacterMove& based,
                   std::vector<aoc::wire::PackedCharacterMove>* teleport_moves,
                   std::vector<aoc::wire::PackedCharacterMove>* rides, bool accept_movement) {
    if (elevator_sites_.empty() || !based.based || !rides) return false;
    const auto found = elevator_by_platform_.find(based.base_object);
    const bool ours = found != elevator_by_platform_.end() &&
                      aoc::net::elevator_platform_named(elevator_sites_[found->second].platform, based);
    if (!ours) {
        // A base this server did not give out, met inside a shaft: what the
        // client names its platform by, if not the GUID it was given.
        if (accept_movement && cs.position_current && cs.elevator_unknown_base != based.base_object) {
            const auto& at = *cs.position_current;
            for (const auto& site : elevator_sites_) {
                const auto& root = site.shaft.position_cm;
                const double across = std::hypot(at[0] - root[0], at[1] - root[1]);
                if (across > 500 || at[2] < root[2] - 300 || at[2] > root[2] + site.shaft.top_cm + 800) continue;
                cs.elevator_unknown_base = based.base_object;
                spdlog::warn("[Elevator] {} in {} moves on a base that is no platform of this server's: ({:#x}, {}, "
                             "{:#x}){}, relative ({:.1f}, {:.1f}, {:.1f}); its PlatformBottom is ({:#x}, {}, {:#x})",
                             client_key, site.shaft.label(), based.base_object, based.base_server,
                             based.base_randomizer, based.has_base_bone ? " with a bone" : "", based.location[0],
                             based.location[1], based.location[2], site.platform.ObjectId, site.platform.ServerId,
                             site.platform.Randomizer);
                break;
            }
        }
        return false;
    }
    const size_t index = found->second;
    const auto& site = elevator_sites_[index];
    if (!elevator_settings().ride) return false;
    const auto now = std::chrono::steady_clock::now();
    // The platform's height as this connection has it (elevator_ride_height).
    const auto view = cs.elevator_views.find(index);
    const bool open_here = view != cs.elevator_views.end() && view->second.delivery.opened;
    const double z = aoc::net::elevator_ride_height(
        site.shaft, open_here, open_here && view->second.client_cycle, open_here ? view->second.platform_z_cm : 0.0,
        open_here ? std::chrono::duration<double>(now - view->second.built_at).count() : 0.0,
        elevator_state(index, now).platform_z_cm);
    // The place a move on the platform names is relative to it; the client chooses the number, so it is bounded to the platform's
    // neighbourhood (features/anticheat/data/vehicle_rules.h). An honest rider is never outside it; one that is has the offset clamped.
    auto offset = based.location;
    if (!aoc::anticheat::lift_offset_in_bounds(offset)) {
        if (accept_movement)
            aoc::anticheat::report(aoc::anticheat::Kind::movement, client_key,
                                   fmt::format("rides {} {:.0f}, {:.0f}, {:.0f} cm from its platform (clamped)", site.shaft.label(),
                                               offset[0], offset[1], offset[2]));
        offset = aoc::anticheat::clamp_lift_offset(offset);
    }
    const auto world = aoc::world::elevator_world_point(site.shaft, offset, z);
    if (!aoc::net::valid_character_position(world)) return false;
    // The base and move were decoded, so even a stale packet may authorize its timestamp ACK. It must not refresh
    // the ride, change IsMoving, or feed a teleport with an older position (NET-02).
    if (!accept_movement) return true;
    auto in_world = based;
    in_world.based = false;
    in_world.location = world;
    // A new ride: another shaft, or the first move on this one for a while.
    if (cs.elevator_ride != index || now - cs.elevator_ride_at > std::chrono::seconds(2))
        spdlog::info("[Elevator] {} rides {}: relative ({:.1f}, {:.1f}, {:.1f}) on the platform at {:.0f} cm is "
                     "({:.1f}, {:.1f}, {:.1f}){}", client_key, site.shaft.label(), based.location[0], based.location[1],
                     based.location[2], z, world[0], world[1], world[2],
                     cs.teleport ? "; a teleport under way answers it" : "");
    cs.elevator_ride = index;
    cs.elevator_ride_at = now;
    if (cs.teleport && teleport_moves) {
        teleport_moves->push_back(in_world);
        return true;
    }
    // The character is sending accepted moves (a teleport asks).
    cs.pawn_move_at = now;
    rides->push_back(in_world);
    return true;
}


/// The rides one packet carried (`ride_elevator`), from the receive path once
/// it knows whether the packet is in order (`advance_position_reference`). The
/// newest is where the player is (`position_current`), what the players who
/// see them are told (`moves`), and their facing. A packet out of order --
/// reordered or repeated -- moves nothing. The watchers take a move on the
/// ground only from a packet in order too; both leave `position_current`
/// alone on an older packet, since an older height would step the rider
/// back down the shaft. Its rides were acknowledged as they were read
/// (net/emitters/elevator_views.h `elevator_ride_take`). Under client_mu_.
void GameServer::take_elevator_rides(ClientState& cs, const std::vector<aoc::wire::PackedCharacterMove>& rides, bool in_order) {
    const auto take = aoc::net::elevator_ride_take(rides, in_order);
    if (!take.newest) return;
    const auto now = std::chrono::steady_clock::now();
    cs.position_current = take.newest->location;
    // A lift's platform is off a ship's deck: its next deck move passes the boarding gate again (`deck_move`, boats.inl).
    if (!take.newest->on_deck) cs.deck_stepped_off = true;
    if (take.yaw_deg) {
        cs.facing_deg = *take.yaw_deg;
        cs.facing_at = now;
    }
    if (take.pitch_deg) cs.pitch_deg = *take.pitch_deg;
    cs.moves.take(*take.newest);
}


/// `!elevators [on | off | reopen | <key>]` (docs/chat-commands.md).
void GameServer::add_elevator_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key) {
    table.add({"!elevators", "[on | off | reopen | key]",
               "the lift shafts nearest you: where each is in its cycle, how far, and whether open to you; on/off "
               "opens or closes every lift until the server stops; reopen opens those near you again",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (elevator_sites_.empty())
                       return in.reply(elevator_rejection_.empty()
                                           ? std::string("No lift shaft is loaded (config/world/elevators.json)")
                                           : "No lift shaft is loaded: config/world/elevators.json was rejected at "
                                             "start (" + elevator_rejection_ + "); fix it and restart");
                   const std::string word = in.empty() ? std::string{} : in.arguments[0];
                   if (word == "on" || word == "off") {
                       elevators_override_ = word == "on";
                       spdlog::info("[Elevator] A game master turns the lifts {} (!elevators) until the server stops",
                                    word);
                       const auto& settings = elevator_settings();
                       return in.reply(fmt::format("The lifts are {} until the server stops ({} of the {} shafts{}); "
                                                   "config/elevators.json says {}", word,
                                                   static_cast<size_t>(std::count_if(
                                                       elevator_sites_.begin(), elevator_sites_.end(),
                                                       [&](const auto& s) { return settings.selects(s.shaft); })),
                                                   elevator_sites_.size(),
                                                   word == "on" ? ", those within reach open in a moment" : "",
                                                   settings.enabled ? "on" : "off"));
                   }
                   if (word == "reopen") {
                       std::vector<size_t> open;
                       for (const auto& [index, view] : cs.elevator_views)
                           if (view.delivery.opened) open.push_back(index);
                       size_t closed = 0;
                       for (const auto index : open) closed += let_go_of_elevator(cs, client_key, index, "!elevators reopen");
                       return in.reply(fmt::format("{} shaft(s) let go; those in range open again in a moment", closed));
                   }
                   const auto now = std::chrono::steady_clock::now();
                   std::vector<std::pair<double, size_t>> by_distance;
                   for (size_t i = 0; i < elevator_sites_.size(); ++i) {
                       const auto& shaft = elevator_sites_[i].shaft;
                       if (!word.empty() && shaft.key != word && shaft.uaid != word) continue;
                       const auto distance = distance_to_elevator(cs, i);
                       by_distance.emplace_back(distance ? *distance : 1e18, i);
                   }
                   if (by_distance.empty()) return in.reply("No shaft \"" + word + "\": !elevators lists the nearest");
                   std::sort(by_distance.begin(), by_distance.end());
                   const auto& settings = elevator_settings();
                   in.reply(fmt::format("The lifts are {}{}: gates {}, platform {} at {} a second, riding {}{}",
                                        elevators_on() ? "on" : "off",
                                        elevators_override_ ? " (!elevators)" : " (config/elevators.json)",
                                        settings.gates ? "on" : "off", settings.platform ? "on" : "off",
                                        settings.update_hz, settings.ride ? "on" : "off",
                                        settings.client_cycle ? ", client_cycle (the client runs each cycle)" : ""));
                   for (size_t n = 0; n < by_distance.size() && n < 4; ++n) {
                       const auto [distance, index] = by_distance[n];
                       const auto& site = elevator_sites_[index];
                       const auto view = cs.elevator_views.find(index);
                       const auto bottom = site.shaft.position_cm;
                       in.reply(fmt::format("{}: {}; {}, {}; root ({:.0f}, {:.0f}, {:.0f}) yaw {}{}",
                                            site.shaft.label(), elevator_said(elevator_state(index, now)),
                                            distance < 1e17 ? fmt::format("{:.0f} m", distance / 100.0)
                                                            : std::string("distance unknown"),
                                            view == cs.elevator_views.end() ? "not open"
                                                : view->second.delivery.opened ? "open" : "opening",
                                            bottom[0], bottom[1], bottom[2], site.shaft.yaw_deg,
                                            cs.elevator_ride == index &&
                                                    now - cs.elevator_ride_at <= std::chrono::seconds(2)
                                                ? "; you ride it"
                                                : ""));
                   }
               }});
}
