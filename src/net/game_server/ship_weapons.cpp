// A ship's weapon seats (docs/boats.md 4.16, #1785, #2005): the Corsair's radar station (BP_RadarStation) and the Caravel's
// potion launchers (BP_PotionLauncherBase, Auxiliary_1..4), each manned by the ship's owner or a member of the owner's party,
// and the launcher's shot.
//
// What is the client's own (cited): BP_RadarStation is an ARadarStation : ABaseVehicle (client type layout,
// :4491) and BP_PotionLauncherBase is an ABaseStationaryBallista : ABaseVehicle (client type layout) whose
// class defaults make each a vehicle one possesses -- MountingSockets "AttachSocket", the interaction point
// NavalPotionLauncher_Interaction (0x5429e88a1ef90000) attaching/detaching at AttachSocket (with PC_Radar_AnimBP on
// BP_RadarStation and ABP_PC_PotionLauncher + InteractionRotation.Yaw 180 on BP_PotionLauncherBase), DefaultAbilities
// PotionLauncher_Explosive (0x5429e7d96f9e0000), CombatInfo bInvulnerable and bNotTargetable, bInheritAlignmentsFromOwner
// false (the installed client's paks, tools/pak; docs/boats.md 4.16) -- and the retail open of BP_RadarStation
// (deploy_open_radar_pkt2705) loads General_Dismount_Grounded and PotionLauncher_Explosive and offers the owner its seat
// (deploy_radar_ic_maps_pkt2943: zone 2, visible, usable).
//
// What is INFERRED (no capture holds anyone at a radar station): the seat is taken as the helm's is (`board_boat`, retail's
// Summoning pkts 2999-3004) with the station in the ship's place; the launcher's trigger is answered as the anchor's is (a cooldown
// entry on the station's AbilityComponent, anchor_* fixtures); the shot lands where the trigger aimed, after the montage's fire
// notify and the flight, on whatever the gunner may harm inside its 500 cm blast, priced off the gunner's own sheet by the
// ability's design record. Switched by the live rate `ship_weapons` (migration 204).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "world/boats/ship_radar.h"
#include "world/boats/ship_weapons.h"
#include "world/fishing/sport_wire.h"

#include <cmath>

namespace {
using aoc::world::boats::PotionLauncher;

constexpr const char* kLauncherName = "PotionLauncher_Explosive";
// ponytail: a fixed reach from the station for the 78 (the client offers the prompt only beside it); the station's own
// interaction range is not in its class defaults.
constexpr double kManReachCm = 1500.0;

aoc::protocol::emit::MountLinkCodec::Reference reference_of(const aoc::protocol::emit::FIntrepidNetworkGUID& guid) {
    return {guid.ObjectId, guid.ServerId, guid.Randomizer};
}

const char* weapon_name(aoc::world::boats::BoatAttachment::Kind kind) {
    return kind == aoc::world::boats::BoatAttachment::Kind::PotionLauncher ? "potion launcher" : "radar station";
}

aoc::net::BoatWeapon* find_weapon(aoc::net::ActiveBoat& boat, uint64_t actor_id) {
    for (auto& weapon : boat.weapons)
        if (weapon.actor.actor.ObjectId == actor_id) return &weapon;
    return nullptr;
}

const aoc::net::BoatWeapon* find_weapon(const aoc::net::ActiveBoat& boat, uint64_t actor_id) {
    for (const auto& weapon : boat.weapons)
        if (weapon.actor.actor.ObjectId == actor_id) return &weapon;
    return nullptr;
}

const aoc::world::boats::BoatAttachment* find_attachment(const aoc::world::boats::Vessel& wire_vessel,
                                                         const aoc::net::BoatWeapon& weapon) {
    for (const auto& attachment : wire_vessel.attachments)
        if (attachment.kind == weapon.kind && attachment.slot == weapon.slot) return &attachment;
    return nullptr;
}
}  // namespace

std::optional<std::array<double, 3>> GameServer::ship_weapon_at(const aoc::net::ActiveBoat& boat,
                                                                const aoc::net::BoatWeapon& weapon) {
    const auto* vessel = active_boat_vessel(boat);
    if (!vessel) return std::nullopt;
    const auto* attachment = find_attachment(boat_wire_vessel(*vessel), weapon);
    if (!attachment) return std::nullopt;
    const bool is_caravel =
        aoc::net::is_caravel_vessel(boat.record, boat.ship ? boat.ship->class_path : std::string_view{});
    return aoc::net::ship_deck_world_point(boat.where, boat.facing, attachment->offset_cm,
                                           aoc::net::ShipLayout::kMesh, false, is_caravel);
}

bool GameServer::handle_radar_interact(ClientState& cs, const std::string& client_key,
                                       const aoc::protocol::emit::FIntrepidNetworkGUID& target, uint16_t zone) {
    const auto matching_weapon = [&](const aoc::net::ActiveBoat& boat) -> uint64_t {
        for (const auto& weapon : boat.weapons) {
            const auto ic = aoc::net::ShipLayout::at(weapon.actor.actor, aoc::net::AttachmentLayout::kInteractable);
            if (ic.ObjectId == target.ObjectId && ic.ServerId == target.ServerId && ic.Randomizer == target.Randomizer)
                return weapon.actor.actor.ObjectId;
        }
        return 0;
    };
    std::string owner_key;
    uint64_t weapon_actor = 0;
    if (cs.active_boat && (weapon_actor = matching_weapon(*cs.active_boat)) != 0) owner_key = client_key;
    else
        for (auto& [key, other] : clients_)
            if (key != client_key && other.active_boat && (weapon_actor = matching_weapon(*other.active_boat)) != 0) {
                owner_key = key;
                break;
            }
    if (owner_key.empty()) return false;
    auto* owner_cs = clients_.find(owner_key);
    auto& boat = *owner_cs->active_boat;
    auto* weapon = find_weapon(boat, weapon_actor);
    if (!weapon) return false;
    const char* label = weapon_name(weapon->kind);
    const auto refuse = [&](const std::string& why) {
        spdlog::info("[Boat] {} interacts with {}'s {} in zone {}; refused: {}", client_key, boat.name, label, zone, why);
        return true;
    };
    if (!aoc::live_rates::ship_weapons_on()) return refuse("ship_weapons is off (world.live_rates)");
    if (zone != aoc::protocol::emit::MountLinkCodec::kRiderZone) return refuse("not the seat's zone");
    if (boat.phase != aoc::net::BoatPhase::Afloat || boat.docked || !boat.ship) return refuse("the ship is not afloat");
    if (!weapon->gunner_key.empty()) return refuse(weapon->gunner_key == client_key ? "already at it" : "somebody mans it");
    if (cs.at_a_boat_helm() || cs.manning) return refuse("the player sits at a helm or a station");
    if (refused_while_dead(cs, client_key, std::string("man a ") + label)) return true;
    // Who: the owner, or a member of the owner's party (#1785).
    std::vector<std::string> party;
    if (party_service_.has_parties())
        if (const auto members = party_service_.member_ids(owner_cs->char_id)) party = *members;
    if (!aoc::world::boats::may_man(cs.char_id, owner_cs->char_id, party))
        return refuse("not the ship's owner nor in the owner's party");
    // Where: beside the station, and on this connection's own channel for it.
    const auto station = ship_weapon_at(boat, *weapon);
    if (!station) return refuse("its place is not known");
    if (cs.position_current) {
        const auto& at = *cs.position_current;
        if (std::hypot(at[0] - (*station)[0], at[1] - (*station)[1], at[2] - (*station)[2]) > kManReachCm)
            return refuse("too far from it");
    }
    uint32_t channel = 0;
    if (owner_key == client_key) channel = weapon->actor.channel;
    else if (const auto view = cs.ship_views.find(boat.ship->actor.ObjectId); view != cs.ship_views.end())
        for (const auto& part : view->second.parts)
            if (part.actor == weapon_actor && part.opened)
                channel = cs.population_channels.channel_of(part.actor);
    if (!channel) return refuse("this connection does not hold the station");
    man_ship_weapon(cs, client_key, *owner_cs, owner_key, weapon_actor, channel, zone);
    return true;
}

void GameServer::man_ship_weapon(ClientState& cs, const std::string& client_key, ClientState& owner_cs,
                                 const std::string& owner_key, uint64_t weapon_actor, uint32_t channel, uint16_t zone) {
    namespace emit = aoc::protocol::emit;
    using emit::ShipOpenCodec;
    auto& boat = *owner_cs.active_boat;
    auto* weapon = find_weapon(boat, weapon_actor);
    if (!weapon) return;
    const auto station = weapon->actor.actor;
    const char* label = weapon_name(weapon->kind);
    const auto part = [&](uint64_t offset) { return aoc::net::ShipLayout::at(station, offset); };
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    if (cs.active_mount && cs.active_mount->ridden) dismount_mount(cs, client_key, std::string("the player mans a ") + label);
    if (caravans_.drives_a_wagon(client_key)) caravans_.dismount(cs, client_key, std::string("the player mans a ") + label);
    const auto rider = pawn_reference(client_key);
    const emit::FIntrepidNetworkGUID rider_guid{rider.object_id, rider.server_id, rider.randomizer};
    // 1. ClientRestart: the controller possesses the station (as the helm's, board_boat step 1).
    const auto restart = aoc::wire::client_restart_parameters(station.ObjectId, station.ServerId, station.Randomizer);
    emit::BunchWriter parameters;
    parameters.write_bit_range(restart.data(), 0, kClientRestartParameterBits);
    if (!send_controller_rpc(cs, cs.addr, client_key, kClientRestartField, parameters))
        spdlog::warn("[Boat] {} could not be given control of {}'s {}", state->identity.name, boat.name, label);
    // 2-4. The camera; the vehicle bar cleared of Vehicle and Mount entries, then the launcher on it as the Vehicle's.
    send_camera_mode(cs, client_key);
    using emit::ActionbarCodec;
    if (kClientClearActionbars)
        send_controller_rpc(cs, cs.addr, client_key, kClientClearActionbars,
                            ActionbarCodec::clear_for_instigators({ActionbarCodec::kInstigatorVehicle, ActionbarCodec::kInstigatorMount},
                                                                  ActionbarCodec::kVehicleBar));
    emit::ActionbarSlot slot;
    slot.bank = ActionbarCodec::kVehicleBar;
    slot.slot = 0;
    slot.use_type = 1;
    slot.instigator = ActionbarCodec::kInstigatorVehicle;
    slot.ability_id = PotionLauncher::kAbility;
    if (!send_controller_rpc(cs, cs.addr, client_key, kClientReceiveActionbar, ActionbarCodec::slot_payload({slot}, false)))
        spdlog::warn("[Boat] {}'s {} bar could not be sent", boat.name, label);
    // 5. The climb into the seat, played by the station for its gunner.
    {
        emit::BunchWriter animation;
        animation.write_bit(1);
        animation.write_uint64(rider.object_id);
        animation.write_uint32(rider.server_id);
        animation.write_uint32(rider.randomizer);
        animation.write_bit(1);
        animation.write_uint16(zone);
        if (!send_component_rpc(cs, cs.addr, client_key, channel, part(aoc::net::AttachmentLayout::kInteractable),
                                kInteractionAnimation, emit::MountLinkCodec::kInteractableFields, animation))
            spdlog::warn("[Boat] The climb onto {}'s {} could not be sent", boat.name, label);
    }
    // 6-8. Driven by this connection, its rider, its abilities known (the open's RecordsToLoad, pkt2705).
    // Only ARadarStation (BP_RadarStation) defines handle 80 (bIsOperated); BP_PotionLauncherBase leaves it unset.
    const bool is_radar = weapon->kind == aoc::world::boats::BoatAttachment::Kind::Radar;
    const std::optional<bool> radar_operated = is_radar ? std::optional<bool>{true} : std::nullopt;
    const auto player = allocate_player_block(client_key);
    const auto controller = actor_reference(player.player_controller);
    const auto player_state = actor_reference(player.player_state);
    send_on_mount_channel(cs, client_key, channel,
                          ShipOpenCodec::driven_by(2, {controller.object_id, controller.server_id, controller.randomizer},
                                                   {player_state.object_id, player_state.server_id, player_state.randomizer},
                                                   radar_operated));
    send_on_mount_channel(cs, client_key, channel, aoc::net::NpcEmitter::rider_block(station, rider_guid));
    send_on_mount_channel(cs, client_key, channel,
                          emit::AbilityComponentCodec::known_abilities_block_at(
                              part(aoc::net::AttachmentLayout::kAbility), {PotionLauncher::kDismountGrounded, PotionLauncher::kAbility}));
    // 10. Its seat's input taken; its current state is Public (the open's), so the Public form.
    send_on_mount_channel(cs, client_key, channel,
                          ShipOpenCodec::ride_input_taken(part(aoc::net::AttachmentLayout::kInteractable), zone, rider_guid,
                                                          std::vector<std::array<uint32_t, 4>>{{}}));
    // 11. The controller on the station, its Pawn the station (unboard_boat's own shape for a pawn with no component).
    if (!send_reliable_blocks(cs, cs.addr, client_key, kControllerChannel,
                              emit::MountLinkCodec::controller_drives(reference_of(station), {}, reference_of(station))))
        spdlog::warn("[Boat] {} could not be attached to {}'s {}", state->identity.name, boat.name, label);
    // 13. The seat at AttachSocket on the station's CharacterMesh0, named first (the mount's mesh export, ride_mount), and 14.
    // MountPtr. The mesh takes the attachment's free +16 (AttachmentLayout).
    const auto mesh = part(aoc::net::ShipLayout::kMesh);
    const auto exports = aoc::net::NpcEmitter::mount_mesh_export(mesh, station);
    if (exports.bit_pos() == 0 ||
        !send_reliable_blocks_with_exports(cs, cs.addr, client_key, channel, exports, exports.bit_pos()) ||
        !send_pawn_blocks(cs, cs.addr, client_key,
                          emit::MountLinkCodec::seated_on(station.ObjectId, station.ServerId, station.Randomizer, "AttachSocket",
                                                          reference_of(mesh), zone)))
        spdlog::warn("[Boat] The seat at {}'s {} could not be sent", boat.name, label);
    send_pawn_blocks(cs, cs.addr, client_key, emit::MountLinkCodec::owned_by(controller));
    send_pawn_blocks(cs, cs.addr, client_key,
                     emit::MountLinkCodec::mounted(interact_info_guid(client_key), station.ObjectId, station.ServerId, station.Randomizer));
    weapon->gunner_key = client_key;
    aoc::net::WeaponSeat seat;
    seat.owner_key = owner_key;
    seat.weapon = station.ObjectId;
    seat.channel = channel;
    seat.zone = zone;
    cs.manning = std::move(seat);
    cs.moves.deck.reset();
    forget_breath_head(cs);
    if (is_radar) {
        cs.ship_radar.next_at = 0.0;
        sync_ship_radar(cs, client_key);
    }
    spdlog::info("[Boat] {} mans {}'s {} (slot {}, zone {}, channel {}){}", state->identity.name, boat.name, label,
                 aoc::world::boats::equip_slot_name(weapon->slot), zone, channel,
                 owner_key == client_key ? "" : ", as its owner's party");
}

void GameServer::leave_ship_weapon(ClientState& cs, const std::string& client_key, const std::string& why,
                                   const aoc::net::CharacterPosition* place) {
    namespace emit = aoc::protocol::emit;
    if (!cs.manning) return;
    const auto seat = *cs.manning;
    cs.manning.reset();
    auto* owner_cs = clients_.find(seat.owner_key);
    aoc::net::ActiveBoat* boat = owner_cs && owner_cs->active_boat ? &*owner_cs->active_boat : nullptr;
    auto* weapon = boat ? find_weapon(*boat, seat.weapon) : nullptr;
    if (weapon && weapon->gunner_key == client_key) weapon->gunner_key.clear();
    const char* label = weapon ? weapon_name(weapon->kind) : "weapon station";
    // Where the gunner is put down: teleport destination (+rider capsule height, matching unboard_boat),
    // the station's cooked/retail ship-root-local dismount point (#2040), else the station's deck point or last position.
    aoc::net::CharacterPosition detach_at = place
        ? aoc::net::CharacterPosition{(*place)[0], (*place)[1], (*place)[2] + emit::MountLinkCodec::kRiderSeatHeightCm}
        : cs.position_current.value_or(aoc::net::CharacterPosition{0, 0, 0});
    double facing = cs.facing_deg;
    if (weapon && !place) {
        const auto* vessel = active_boat_vessel(*boat);
        const auto* attachment = vessel ? find_attachment(boat_wire_vessel(*vessel), *weapon) : nullptr;
        if (attachment && attachment->dismount_offset_cm) {
            detach_at = aoc::net::ship_helm_dismount_point(boat->where, boat->facing, attachment->dismount_offset_cm);
            facing = std::fmod(std::fmod(boat->facing + attachment->dismount_yaw, 360.0) + 360.0, 360.0);
        } else if (const auto station = ship_weapon_at(*boat, *weapon)) {
            detach_at = {(*station)[0], (*station)[1], (*station)[2]};
            facing = boat->facing;
        }
    }
    // Control back to the character, as unboard_boat gives it back from the helm.
    const auto rider = pawn_reference(client_key);
    const auto restart = aoc::wire::client_restart_parameters(rider.object_id, rider.server_id, rider.randomizer);
    emit::BunchWriter parameters;
    parameters.write_bit_range(restart.data(), 0, kClientRestartParameterBits);
    if (!send_controller_rpc(cs, cs.addr, client_key, kClientRestartField, parameters))
        spdlog::warn("[Boat] {} could not be given its own character back", client_key);
    send_camera_mode(cs, client_key);
    const auto player = allocate_player_block(client_key);
    const auto controller = actor_reference(player.player_controller);
    const auto player_state = actor_reference(player.player_state);
    send_reliable_blocks(cs, cs.addr, client_key, kControllerChannel,
                         emit::MountLinkCodec::controller_drives({rider.object_id, rider.server_id, rider.randomizer}, {},
                                                                 {rider.object_id, rider.server_id, rider.randomizer}));
    if (!send_pawn_blocks(cs, cs.addr, client_key,
                          emit::MountLinkCodec::unseated(detach_at[0], detach_at[1], detach_at[2], facing,
                                                         controller, player_state)))
        spdlog::warn("[Boat] {} could not be taken off the {}'s seat", client_key, label);
    // Keep server position on the deck detachment point so subsequent deck_move boarding reach passes (leave teleport destination intact).
    if (!place) cs.position_current = detach_at;
    send_pawn_blocks(cs, cs.addr, client_key, emit::MountLinkCodec::mounted(interact_info_guid(client_key), 0, 0, 0));
    if (kClientClearActionbars)
        send_controller_rpc(cs, cs.addr, client_key, kClientClearActionbars,
                            emit::ActionbarCodec::clear_for_instigators(
                                {emit::ActionbarCodec::kInstigatorVehicle, emit::ActionbarCodec::kInstigatorMount},
                                emit::ActionbarCodec::kVehicleBar));
    // The station nobody's again, on the channel this connection holds it on: nobody rides it, nobody drives it, its seat Public.
    const bool is_radar = weapon && weapon->kind == aoc::world::boats::BoatAttachment::Kind::Radar;
    if (weapon) {
        const auto station = weapon->actor.actor;
        const std::optional<bool> radar_operated = is_radar ? std::optional<bool>{false} : std::nullopt;
        send_on_mount_channel(cs, client_key, seat.channel, aoc::net::NpcEmitter::rider_block(station, {}));
        send_on_mount_channel(cs, client_key, seat.channel, emit::ShipOpenCodec::driven_by(1, {}, {}, radar_operated));
        send_on_mount_channel(cs, client_key, seat.channel,
                              emit::MountLinkCodec::interaction_state(
                                  reference_of(aoc::net::ShipLayout::at(station, aoc::net::AttachmentLayout::kInteractable)), seat.zone,
                                  emit::MountLinkCodec::kPublicInteraction));
    }
    if (!weapon || is_radar) {
        cs.ship_radar.next_at = 0.0;
        sync_ship_radar(cs, client_key);
    }
    spdlog::info("[Boat] {} leaves {}'s {} at ({:.0f}, {:.0f}, {:.0f}): {}", client_key,
                 boat ? boat->name : seat.owner_key, label, detach_at[0], detach_at[1], detach_at[2], why);
}

void GameServer::release_ship_gunner(aoc::net::ActiveBoat& boat, const std::string& why) {
    std::vector<std::string> gunners;
    for (auto& weapon : boat.weapons) {
        if (!weapon.gunner_key.empty()) gunners.push_back(weapon.gunner_key);
    }
    for (const auto& gunner_key : gunners)
        if (auto* gunner = clients_.find(gunner_key); gunner && gunner->manning) leave_ship_weapon(*gunner, gunner_key, why);
    for (auto& weapon : boat.weapons) weapon.gunner_key.clear();
}

bool GameServer::handle_ship_weapon_rpc(ClientState& cs, const std::string& client_key, uint32_t channel, const uint8_t* data,
                                        size_t data_len, size_t pos, size_t end) {
    namespace emit = aoc::protocol::emit;
    if (!cs.manning || cs.manning->channel != channel) return false;
    const auto call = aoc::net::rpc::read_component_call(data, data_len, pos, end, kAbilityComponentFieldMax);
    if (!call) return false;
    auto& seat = *cs.manning;
    auto* owner_cs = clients_.find(seat.owner_key);
    if (!owner_cs || !owner_cs->active_boat) return false;
    auto& boat = *owner_cs->active_boat;
    auto* weapon = find_weapon(boat, seat.weapon);
    if (!weapon) return false;
    const auto station_actor = weapon->actor.actor;
    const char* label = weapon_name(weapon->kind);
    const auto ability_component = aoc::net::ShipLayout::at(station_actor, aoc::net::AttachmentLayout::kAbility);
    if (call->object_id != ability_component.ObjectId) {
        spdlog::info("[Boat] {} sent field {} on {}'s {} part {:#x}; nothing here answers it", client_key, call->field,
                     boat.name, label, call->object_id);
        return false;
    }
    if (call->field == kRequestHitVerification) return true;
    if (call->field != kServerTriggerAbility) {
        spdlog::info("[Boat] {} sent field {} on {}'s {} AbilityComponent ({} bits); nothing here answers it", client_key,
                     call->field, boat.name, label, call->parameter_bits);
        return true;
    }
    const auto trigger = emit::AbilityTriggerCodec::decode(
        data, data_len, call->parameters, static_cast<size_t>(call->parameter_bits),
        [](uint64_t id) { return id == PotionLauncher::kAbility || id == PotionLauncher::kDismountGrounded; });
    if (!trigger) {
        spdlog::info("[Boat] {} triggered nothing the {} knows ({} bits)", client_key, label, call->parameter_bits);
        return true;
    }
    if (trigger->ability_id == PotionLauncher::kDismountGrounded) {
        leave_ship_weapon(cs, client_key, "General_Dismount_Grounded");
        return true;
    }
    const double now = synchronized_seconds();
    const auto refuse = [&](const std::string& why) {
        spdlog::info("[Boat] {}'s {} from {}'s {} is refused: {}", client_key, kLauncherName, boat.name, label, why);
        // Retail's answer to a refused trigger, on the component it came in on (the mount Dash's, handle_mount_component_rpc).
        send_on_mount_channel(cs, client_key, channel, emit::EndAbilityCodec::client_end_ability_at(ability_component,
                                                                                                    trigger->client_instance_id));
        return true;
    };
    if (!aoc::live_rates::ship_weapons_on()) return refuse("ship_weapons is off");
    if (now < seat.ready_at) return refuse(fmt::format("its cooldown runs {:.1f} s more", seat.ready_at - now));
    if (!trigger->has_location) return refuse("the trigger aims at no place");
    const auto station = ship_weapon_at(boat, *weapon);
    if (!station) return refuse("the station's place is not known");
    const std::array<double, 3> impact{trigger->x, trigger->y, trigger->z};
    const double distance = std::hypot(impact[0] - (*station)[0], impact[1] - (*station)[1], impact[2] - (*station)[2]);
    if (!aoc::world::boats::in_range(distance)) return refuse(fmt::format("{:.0f} m is past its range", distance / 100.0));
    // The answer: the launcher's entry in the station's Cooldowns, as the anchor's on the ship's (boat_anchor).
    seat.ready_at = now + PotionLauncher::kCooldownSeconds;
    const auto base = seat.cooldown_key;
    const auto item = ++seat.cooldown_item;
    send_on_mount_channel(cs, client_key, channel,
                          emit::ShipOpenCodec::delta_block(
                              ability_component, emit::ShipOpenCodec::cooldown(++seat.cooldown_key, static_cast<int32_t>(base), item,
                                                                               PotionLauncher::kAbility, now,
                                                                               PotionLauncher::kCooldownSeconds)));
    seat.cooldowns_ending.emplace_back(
        std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int>(PotionLauncher::kCooldownSeconds * 1000)), item);
    const double flight = aoc::world::boats::impact_seconds(distance);
    cs.launcher_shots.push_back({std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int>(std::lround(flight * 1000))),
                                 impact, seat.owner_key});
    spdlog::info("[Boat] {} fires {}'s potion launcher at ({:.0f}, {:.0f}, {:.0f}), {:.0f} m off: it lands in {:.2f} s", client_key,
                 boat.name, impact[0], impact[1], impact[2], distance / 100.0, flight);
    return true;
}

void GameServer::land_launcher_shot(ClientState& cs, const std::string& client_key, const aoc::net::LauncherShot& shot) {
    const auto state = character_states_.snapshot(client_key);
    if (!state || state->dead) return;
    HitRecords records;
    records.source_type = aoc::abilities::kAbilityRecordType;
    records.source = PotionLauncher::kAbility;
    records.hit = PotionLauncher::kDamageHit;
    if (const auto* hit = effect_records().hit_by_id(records.hit))
        for (const auto& name : hit->stat_mods)
            if (const auto* magnitude = effect_records().magnitude(name); magnitude && magnitude->stat == "Health" && magnitude->damages()) {
                records.damage = magnitude->id;
                break;
            }
    const auto& impact = shot.impact;
    int struck = 0;
    bool hit_pvp = false;
    // Creatures, wagons and ships' hulls: a body the gunner may harm, inside the blast (its own reach counted), landed as a field's
    // blow is (`burn`: the confirmation, the blame, a hull's or a wagon's own road, a creature's death and its credit).
    aoc::world::ZoneTick tick;
    tick.left_by = PotionLauncher::kAbility;
    tick.owner = cs.char_id;
    tick.name = kLauncherName;
    tick.x = impact[0];
    tick.y = impact[1];
    tick.z = impact[2];
    tick.radius = PotionLauncher::kRadiusCm;
    tick.initial = true;
    std::vector<std::pair<uint64_t, int32_t>> bodies;
    for (const auto& [actor, npc] : creatures_near_for(cs.char_id, impact[0], impact[1], PotionLauncher::kRadiusCm + 2000.0)) {
        if (!npc.attackable() || !aoc::world::boats::in_blast(impact, {npc.x, npc.y, npc.z}, npc.body_radius_cm)) continue;
        if (!player_may_harm(cs, npc)) continue;
        const auto damage = ability_damage(*state, PotionLauncher::kAbility, &npc, PotionLauncher::kDamageKey, 0);
        if (damage > 0) bodies.emplace_back(actor, damage);
    }
    for (const auto& [actor, damage] : bodies) {   // after the search: a blow can kill, and a death reaches back into the world
        if (is_ship_hull(actor)) hit_pvp = true;
        burn(tick, records, actor, damage, client_key, false);
        ++struck;
    }
    // Players: the gunner's pair rule, priced on their stand-in, landed as a vehicle's blow on a player is (the caravan's
    // Repulsor Blast, caravans.cpp). The blast is untargeted, as the Repulsor Blast's is (leaf 49, pair_permissions' `targeted`).
    const uint64_t gunner_actor = character_actor(client_key);
    for (const auto& player : zone_players()) {
        if (player.key == client_key || !aoc::world::boats::in_blast(impact, {player.x, player.y, player.z})) continue;
        auto* victim = clients_.find(player.key);
        if (!victim || victim->invulnerable) continue;
        if (!(pair_permissions(cs.char_id, player.actor, false, {}, false).value_or(0) & aoc::world::combat_action::kHarm)) continue;
        const auto before = character_states_.snapshot(player.key);
        const auto body = player_stand_in(player);
        if (!before || before->dead || !body) continue;
        const auto damage = ability_damage(*state, PotionLauncher::kAbility, &*body, PotionLauncher::kDamageKey, 0);
        if (damage <= 0) continue;
        land_on_player(*victim, player.key, player.actor, *before,
                       damage * corruption_dampening_of(cs.char_id, player.character), records, {}, gunner_actor,
                       state->identity.name, kLauncherName, {player.x, player.y, player.z}, &client_key);
        hit_pvp = true;
        ++struck;
    }
    if (hit_pvp) {
        const std::string& ship_owner = !shot.owner_key.empty() ? shot.owner_key : (cs.manning ? cs.manning->owner_key : client_key);
        if (auto* owner_cs = clients_.find(ship_owner); owner_cs && owner_cs->active_boat)
            owner_cs->active_boat->combat.stamp(std::chrono::steady_clock::now(), boat_settings().combat_lock_seconds);
    }
    spdlog::info("[Boat] {}'s potion launcher shot lands at ({:.0f}, {:.0f}, {:.0f}): {} struck", state->identity.name, impact[0],
                 impact[1], impact[2], struck);
}

void GameServer::settle_ship_weapons(ClientState& cs, const std::string& client_key) {
    const auto now = std::chrono::steady_clock::now();
    // Shots in the air land whether or not their gunner is still at the station.
    if (!cs.launcher_shots.empty()) {
        auto shots = std::move(cs.launcher_shots);
        cs.launcher_shots.clear();
        for (const auto& shot : shots) {
            if (shot.due > now) cs.launcher_shots.push_back(shot);
            else land_launcher_shot(cs, client_key, shot);
        }
    }
    if (!cs.manning) return;
    auto& seat = *cs.manning;
    auto* owner_cs = clients_.find(seat.owner_key);
    const aoc::net::ActiveBoat* boat = owner_cs && owner_cs->active_boat ? &*owner_cs->active_boat : nullptr;
    const aoc::net::BoatWeapon* weapon = boat ? find_weapon(*boat, seat.weapon) : nullptr;
    const auto why_off = [&]() -> std::string {
        if (!aoc::live_rates::ship_weapons_on()) return "ship_weapons was turned off";
        if (!boat || !weapon) return "the station is gone";
        if (boat->phase != aoc::net::BoatPhase::Afloat || boat->docked) return "the ship is no longer afloat";
        if (weapon->gunner_key != client_key) return "the station is not this player's";
        const auto state = character_states_.snapshot(client_key);
        if (!state || state->dead) return "the gunner died";
        std::vector<std::string> party;
        if (party_service_.has_parties())
            if (const auto members = party_service_.member_ids(owner_cs->char_id)) party = *members;
        if (!aoc::world::boats::may_man(cs.char_id, owner_cs->char_id, party)) return "the gunner left the owner's party";
        return {};
    };
    if (const auto why = why_off(); !why.empty()) return leave_ship_weapon(cs, client_key, why);
    // The gunner sails with the station: where the player is follows it, as a helmsman's follows the ship (`sail_boat`).
    if (const auto station = ship_weapon_at(*boat, *weapon))
        cs.position_current = aoc::net::CharacterPosition{(*station)[0], (*station)[1], (*station)[2]};
    for (auto it = seat.cooldowns_ending.begin(); it != seat.cooldowns_ending.end();) {
        if (now < it->first) { ++it; continue; }
        const auto previous = seat.cooldown_key;
        send_on_mount_channel(cs, client_key, seat.channel,
                              aoc::protocol::emit::ShipOpenCodec::delta_block(
                                  aoc::net::ShipLayout::at(weapon->actor.actor, aoc::net::AttachmentLayout::kAbility),
                                  aoc::protocol::emit::ShipOpenCodec::cooldown_ended(++seat.cooldown_key, static_cast<int32_t>(previous),
                                                                                     it->second)));
        it = seat.cooldowns_ending.erase(it);
    }
}

void GameServer::sync_ship_radar(ClientState& cs, const std::string& client_key) {
    namespace emit = aoc::protocol::emit;
    namespace sf = aoc::world::fishing;
    using aoc::world::boats::RadarShipCandidate;
    using aoc::world::boats::ShipRadarPlanner;
    if (!config_.native_mode || is_relay_mode()) return;
    if (cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete) return;
    const double now = synchronized_seconds();
    if (now < cs.ship_radar.next_at) return;
    cs.ship_radar.next_at = now + ShipRadarPlanner::kIntervalSeconds;

    std::optional<std::array<double, 3>> radar_origin;
    if (cs.manning) {
        if (const auto* owner_cs = clients_.find(cs.manning->owner_key);
            owner_cs && owner_cs->active_boat &&
            owner_cs->active_boat->phase == aoc::net::BoatPhase::Afloat && !owner_cs->active_boat->docked) {
            if (const auto* weapon = find_weapon(*owner_cs->active_boat, cs.manning->weapon);
                weapon && weapon->kind == aoc::world::boats::BoatAttachment::Kind::Radar) {
                radar_origin = ship_weapon_at(*owner_cs->active_boat, *weapon);
                if (!radar_origin) radar_origin = owner_cs->active_boat->where;
            }
        }
    }

    const auto is_trackable_ship = [](const aoc::net::ActiveBoat& boat) {
        return boat.kind == aoc::net::BoatKind::Ship && boat.phase == aoc::net::BoatPhase::Afloat && !boat.docked &&
               boat.ship.has_value() && !(boat.hull_body && boat.hull_health <= 0.0f) &&
               boat.character_guid != std::array<uint32_t, 4>{};
    };
    const bool has_own_ship = cs.active_boat && is_trackable_ship(*cs.active_boat);
    if (!radar_origin && !has_own_ship && cs.ship_radar.tracked.empty()) return;

    std::vector<RadarShipCandidate> candidates;
    const auto add_candidate = [&](const aoc::net::ActiveBoat& boat, bool is_own) {
        if (!is_trackable_ship(boat)) return;
        RadarShipCandidate c;
        c.guid = boat.character_guid;
        c.where = boat.where;
        c.yaw_deg = static_cast<float>(boat.facing);
        c.owner_name = boat.owner_name;
        c.max_health = boat.hull_max;
        c.is_own = is_own;
        candidates.push_back(std::move(c));
    };
    if (has_own_ship) add_candidate(*cs.active_boat, true);
    if (radar_origin) {
        for (const auto& [other_key, other] : clients_) {
            if (other_key == client_key || !other.active_boat) continue;
            add_candidate(*other.active_boat, false);
        }
        for (const auto& [owner_char, parked] : parked_ships_.all()) {
            if (!is_trackable_ship(parked.boat)) continue;
            RadarShipCandidate c;
            c.guid = parked.boat.character_guid;
            c.where = parked.boat.where;
            c.yaw_deg = static_cast<float>(parked.boat.facing);
            c.owner_name = parked.boat.owner_name;
            if (c.owner_name.empty()) {
                if (const auto snap = parked_ship_owners_.find(owner_char); snap != parked_ship_owners_.end())
                    c.owner_name = snap->second.name;
            }
            c.max_health = parked.boat.hull_max;
            c.is_own = false;
            candidates.push_back(std::move(c));
        }
    }

    auto& tracking = cs.sport_fishing;
    auto plan = ShipRadarPlanner::plan(cs.ship_radar.tracked, tracking.next_tracking_item, radar_origin, candidates);
    if (plan.empty()) return;

    const auto block = allocate_player_block(client_key);
    if (!block.is_valid()) return;
    const uint64_t component = block.base + kSportTrackingOffset;
    if (!tracking.tracking_exported) {
        const auto pawn = pawn_reference(client_key);
        auto entry = emit::ExportEntry::asset(component, "ActorTrackingComponent");
        entry.outer = std::make_unique<emit::ExportEntry>();
        entry.outer->guid.ObjectId = pawn.object_id;
        entry.outer->guid.ServerId = pawn.server_id;
        entry.outer->guid.Randomizer = pawn.randomizer;
        std::vector<emit::ExportEntry> entries;
        entries.push_back(std::move(entry));
        emit::BunchWriter exports;
        emit::PackageMapExporter::write_export_section(exports, entries);
        if (!send_export_bunch(cs, cs.addr, client_key, kPawnChannel, exports)) {
            return;
        }
        tracking.tracking_exported = true;
    }

    sf::SportWire::Delta delta;
    delta.key = tracking.tracking_key + 1;
    delta.base = tracking.tracking_key;
    delta.deleted = plan.deleted;
    for (const auto& chg : plan.changed) {
        sf::SportWire::TrackedShip wire;
        wire.tracking_guid = chg.guid;
        wire.x = chg.where[0];
        wire.y = chg.where[1];
        wire.z = chg.where[2];
        wire.yaw_deg = chg.yaw_deg;
        wire.owner_name = chg.owner_name;
        wire.max_health = chg.max_health;
        delta.changed.emplace_back(chg.item_id, sf::SportWire::tracking_item(wire));
    }

    if (!send_pawn_blocks(cs, cs.addr, client_key,
                          sf::SportWire::fields_block({component, 0, 0}, sf::SportWire::tracking_fields(delta)))) {
        spdlog::warn("[Boat] Ship radar update could not be sent for {}", client_key);
        return;
    }
    cs.ship_radar.tracked = std::move(plan.next_tracked);
    tracking.tracking_key = delta.key;
    tracking.next_tracking_item = plan.next_item_id;
    spdlog::debug("[Boat] {}'s ship radar: {} changed, {} gone (key {}, {} ship(s) tracked)", client_key,
                  delta.changed.size(), delta.deleted.size(), delta.key, cs.ship_radar.tracked.size());
}
