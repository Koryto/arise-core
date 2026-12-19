// Ship damage (docs/boats.md 4.15): a ship's hull in the combat world, its Health on the wire, and its sinking.
//
// The hull is a body of the combat world the way a caravan wagon's is (features/caravans/net/caravan_damage.h): a training dummy
// with zero stats, combat and floating-text guids, so every road a player's ability takes -- the aimed strike, an area, a field's
// tick -- reaches it, and none of the creature roads sends it a creature's 2-row stat array (which would wipe the ship's nine rows)
// or a creature's death. Who may harm it is `pair_permissions`' ship branch (its owner's side, ship_side_for), asked before the
// creature branch. Its Health goes out on the ship's own StatRepInt32EveryoneProxy row 17 (net/boats/ship_open.h everyone_stats,
// deploy_open_corsair_pkt2669 block 6), one key chain a client: the owner's is ActiveBoat::everyone_stat_key (shared with the
// anchor's MoveSpeedMult), a viewer's ShipView::stat_key. Switched by the live rate `ship_damage` (migration 203).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "protocol/emit/npc_combat_codec.h"
#include "storage/postgres/connection.h"

#include <cmath>

void GameServer::stand_ship_hull(aoc::net::ActiveBoat& boat, const std::string& owner_key) {
    if (boat.kind != aoc::net::BoatKind::Ship || !boat.ship || !(boat.hull_max > 0)) return;
    const auto& actor = boat.ship->actor;
    if (!(boat.hull_health > 0) || boat.hull_health > boat.hull_max) boat.hull_health = boat.hull_max;
    aoc::net::WagonBody body;   // the one shape a vehicle body is stood with (`stand_in`), whatever the vehicle
    body.actor = actor.ObjectId;
    body.server_id = actor.ServerId;
    body.randomizer = actor.Randomizer;
    // What a hit confirmation names: the ship actor, as a mount's names the mount (game_server_mount_effects.cpp
    // `mount_actor_reference`). INFERRED: no capture holds a hit on a ship (docs/boats.md 4.15).
    body.capsule_guid = actor.ObjectId;
    body.placement.id = boat.name;   // the combat world's log lines name it
    body.placement.dummy = true;     // no grudge, no AI, no regeneration, no burst
    body.placement.respawn_seconds = 0;
    body.placement.health = static_cast<int32_t>(std::lround(boat.hull_max));
    body.placement.x_cm = boat.where[0];
    body.placement.y_cm = boat.where[1];
    body.placement.z_cm = boat.where[2];
    body.placement.yaw_deg = boat.facing;
    body.placement.body_radius_cm = boat_settings().ship_hull_radius_cm;
    body.health = static_cast<int32_t>(std::lround(boat.hull_health));
    aoc::net::stand_in(npc_combat_, body);
    boat.hull_body = true;
    ship_hulls_[actor.ObjectId] = owner_key;
    spdlog::info("[Boat] {}'s hull stands at {:.0f} of {:.0f} (actor {:#x}, reach {:.0f} cm)", boat.name, boat.hull_health,
                 boat.hull_max, actor.ObjectId, body.placement.body_radius_cm);
}

void GameServer::forget_ship_hull(aoc::net::ActiveBoat& boat) {
    if (!boat.hull_body || !boat.ship) return;
    const auto actor = boat.ship->actor.ObjectId;
    npc_combat_.forget(actor);
    damage_ledger_.erase(actor);
    ship_hulls_.erase(actor);
    boat.hull_body = false;
}

std::optional<std::string> GameServer::ship_hull_owner(uint64_t actor) const {
    const auto found = ship_hulls_.find(actor);
    if (found == ship_hulls_.end()) return std::nullopt;
    const auto* owner = clients_.find(found->second);
    if (!owner || !owner->active_boat || !owner->active_boat->hull_body || !owner->active_boat->ship ||
        owner->active_boat->ship->actor.ObjectId != actor)
        return std::nullopt;
    return found->second;
}

std::optional<std::string> GameServer::parked_ship_hull_owner(uint64_t actor) const {
    if (ship_hulls_.count(actor) == 0) return std::nullopt;
    const auto* parked = parked_ships_.find_by_actor(actor);
    if (!parked || !parked->boat.hull_body || parked->owner_char_id.empty()) return std::nullopt;
    return parked->owner_char_id;
}

std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> GameServer::ship_hull_for_target(
    const ClientState& cs, const aoc::protocol::emit::FIntrepidNetworkGUID& target) const {
    if (!target.is_valid()) return std::nullopt;
    for (const auto& [actor, owner_key] : ship_hulls_) {
        const aoc::net::ActiveBoat* boat = nullptr;
        if (const auto* owner = clients_.find(owner_key); owner && owner->active_boat && owner->active_boat->ship &&
            owner->active_boat->ship->actor.ObjectId == actor) {
            boat = &*owner->active_boat;
        } else if (const auto* parked = parked_ships_.find_by_actor(actor); parked && parked->boat.ship) {
            boat = &parked->boat;
        }
        if (!boat) continue;
        const auto part = aoc::net::ship_part_of(boat->ship->actor, target.ObjectId, target.ServerId, target.Randomizer);
        if (!part || !ship_known_to(cs, *boat)) continue;
        // Which part a client names when it targets a ship is not in any source (docs/boats.md 4.15, a probe): logged.
        if (*part != 0) spdlog::info("[Boat] a target names {}'s part +{}; it is its hull", boat->name, *part);
        return boat->ship->actor;
    }
    return std::nullopt;
}

void GameServer::note_ship_blow(uint64_t actor, const std::string& striker_key, int32_t damage) {
    if (damage <= 0) return;
    const auto now = std::chrono::steady_clock::now();
    const double lock_s = boat_settings().combat_lock_seconds;
    if (const auto owner_key = ship_hull_owner(actor)) {
        auto* owner_cs = clients_.find(*owner_key);
        if (!owner_cs || !owner_cs->active_boat) return;
        auto& boat = *owner_cs->active_boat;
        boat.last_striker = striker_key;
        boat.combat.stamp(now, lock_s);
        // A blow on a player's ship is harm done to its owner, as one on their mount is (#1306): the striker turns Combatant as for a
        // blow on the owner, and both enter PvP combat so neither side can dock or recall out of the fight.
        if (striker_key != *owner_key) {
            const uint64_t striker_actor = character_actor(striker_key);
            note_player_harm(striker_actor, *owner_key);
            mark_pvp_combat(*owner_cs, *owner_key, striker_actor, static_cast<double>(damage));
            if (auto* striker_cs = clients_.find(striker_key); striker_cs && striker_cs->active_boat)
                striker_cs->active_boat->combat.stamp(now, lock_s);
        }
        return;
    }
    if (auto* parked = parked_ships_.find_by_actor(actor); parked && parked->boat.hull_body) {
        parked->boat.last_striker = striker_key;
        parked->boat.combat.stamp(now, lock_s);
        parked_ships_.sync_combat_pause(now);
        if (auto* striker_cs = clients_.find(striker_key)) {
            if (striker_cs->char_id != parked->owner_char_id) {
                const auto striker_state = character_states_.snapshot(striker_key);
                const std::string striker_name = striker_state ? striker_state->identity.name : striker_key;
                pvp_flags_.acted(striker_key, striker_cs->char_id, striker_name, parked->owner_char_id, std::nullopt,
                                 aoc::pvp::TargetingIntention::Harm);
            }
            if (striker_cs->active_boat) striker_cs->active_boat->combat.stamp(now, lock_s);
        }
    }
}

void GameServer::settle_ship_hull(ClientState& cs, const std::string& client_key) {
    if (!cs.active_boat || !cs.active_boat->hull_body || !cs.active_boat->ship) return;
    auto& boat = *cs.active_boat;
    // The body follows the ship's own place (its moves; `ActiveBoat::where`), filed under its grid cell again.
    if (auto* body = npc_combat_.mutable_find(boat.ship->actor.ObjectId);
        body && (body->x != boat.where[0] || body->y != boat.where[1] || body->z != boat.where[2])) {
        body->x = boat.where[0];
        body->y = boat.where[1];
        body->z = boat.where[2];
        npc_combat_.moved(boat.ship->actor.ObjectId);
    }
    if (const auto* body = npc_combat().find(boat.ship->actor.ObjectId))
        boat.hull_health = static_cast<float>(std::max(0, body->health));
    if (!(boat.hull_health > 0)) {
        spdlog::info("[Boat] {}'s hull is at 0: it sinks", boat.name);
        return sink_ship(cs, client_key);
    }
    // Replicate CombatInfo::bInCombat so the retail client also enforces ABaseNavalVehicle::bMayDockInCombat.
    const bool in_combat = boat.combat.active(std::chrono::steady_clock::now()) || player_in_combat(client_key);
    if (in_combat != boat.combat.combat_sent) {
        const auto combat_info = aoc::net::ShipLayout::at(boat.ship->actor, aoc::net::ShipLayout::kCombatInfo);
        if (send_on_mount_channel(cs, client_key, boat.ship->channel,
                                  aoc::protocol::emit::NpcCombatCodec::in_combat(
                                      combat_info.ObjectId, combat_info.ServerId, combat_info.Randomizer, in_combat)))
            boat.combat.combat_sent = in_combat;
    }
    // The owner's client: row 17 on its chain, as the anchor writes row 8 (boat_anchor, anchor_stats_corsair_pkt145).
    if (boat.hull_sent == boat.hull_health) return;
    using aoc::protocol::emit::ShipOpenCodec;
    const auto base = boat.everyone_stat_key;
    const auto rows = ShipOpenCodec::stat_rows(ShipOpenCodec::kEveryoneStats, ++boat.everyone_stat_key, static_cast<int32_t>(base),
                                               {{17, aoc::net::boats::kHealthStat, boat.hull_health}});
    if (send_on_mount_channel(cs, client_key, boat.ship->channel,
                              ShipOpenCodec::delta_block(aoc::net::ShipLayout::at(boat.ship->actor, aoc::net::ShipLayout::kStats), rows)))
        boat.hull_sent = boat.hull_health;
    else
        spdlog::warn("[Boat] {}'s Health {:.0f} could not be sent to its owner", boat.name, boat.hull_health);
}

bool GameServer::send_ship_health_to_view(ClientState& viewer, const std::string& viewer_key, aoc::net::ShipView& view,
                                          const aoc::net::ActiveBoat& boat, uint32_t channel) {
    if (!boat.hull_body || !boat.ship || view.health_sent == boat.hull_health) return true;
    using aoc::protocol::emit::ShipOpenCodec;
    const auto base = view.stat_key;
    const auto rows = ShipOpenCodec::stat_rows(ShipOpenCodec::kEveryoneStats, ++view.stat_key, static_cast<int32_t>(base),
                                               {{17, aoc::net::boats::kHealthStat, boat.hull_health}});
    if (!send_on_mount_channel(viewer, viewer_key, channel,
                               ShipOpenCodec::delta_block(aoc::net::ShipLayout::at(boat.ship->actor, aoc::net::ShipLayout::kStats), rows)))
        return false;
    view.health_sent = boat.hull_health;
    return true;
}

void GameServer::sink_ship(ClientState& cs, const std::string& client_key) {
    auto& boat = *cs.active_boat;
    const auto state = character_states_.snapshot(client_key);
    const std::string owner_name = state ? state->identity.name : client_key;
    const auto ship_actor = boat.ship->actor;
    // 1. The charge: the last striker's, as for the kill of a player (PvpFlags::killed; owner decision 2026-12-06): Corruption when
    // the ship stood NonCombatant -- its owner NonCombatant and no lawless zone's Combatant of its own -- and none for a sanctioned
    // pair (an event's, a node war's or a duel's two sides). The victim's level is its owner's.
    if (const auto* killer = clients_.find(boat.last_striker); killer && boat.last_striker != client_key && state) {
        const auto killer_state = character_states_.snapshot(boat.last_striker);
        const bool own_combatant = boat.zone_combatant != std::array<uint32_t, 4>{};
        const auto tier = own_combatant ? aoc::pvp::PvpTier::Combatant : pvp_flags_.state(cs.char_id).tier;
        if (killer_state)
            pvp_flags_.killed(boat.last_striker, killer->char_id, killer_state->identity.name, tier, killer_state->identity.level,
                              state->identity.level,
                              ship_known_to(*killer, boat) ? std::optional(ship_actor) : std::nullopt,
                              kill_is_sanctioned(boat.last_striker, client_key));
        spdlog::info("[Boat] {} is sunk by {} (the ship stood {})", boat.name, killer_state ? killer_state->identity.name : boat.last_striker,
                     own_combatant ? "Combatant in a lawless zone" : "as its owner");
    }
    // 2. The row and the crates: its fish tanks' crates onto the water where it went down, loot (DroppedCrate::mule_lost, as a killed
    // mule's: refused to a picker on probation), each with its item.ground_crates row; the row Stabled at the harbour it sailed from,
    // sunk now, the crates out of it -- one transaction (StabledShipStore::save's `also`), as a killed mule's bags and their crates
    // are (`drop_mule_cargo`). A crate that cannot be laid stays in the row.
    auto* ships = state ? stabled_ships(cs, *state) : nullptr;
    auto* ship = ships ? aoc::world::boats::find_ship(*ships, boat.vehicle_guid) : nullptr;
    if (!ship)
        spdlog::warn("[Boat] {} sank, but its row is not read; the next read of {}'s ships stables it", boat.name, owner_name);
    else if (const auto laid = drop_ship_cargo(cs.char_id, owner_name, boat, *ship, synchronized_seconds()))
        spdlog::info("[Boat] {} sank at ({:.0f}, {:.0f}, {:.0f}): {} crate(s) lie on the water; stabled at {}, repaired in {} s",
                     boat.name, boat.where[0], boat.where[1], boat.where[2], *laid, boat_harbour_words(ship->home_node),
                     boat_settings().sunk_repair_seconds);
    else
        boat_reread(cs, *state);
    // 3. The ship goes: its helmsman off, its actors closed as a dock's are (close_boat_actors). INFERRED: how retail's client takes a
    // ship at 0 is not in any source here (docs/boats.md 4.15, a probe); no bIsDead is sent on its CombatInfo.
    close_boat_actors(cs, client_key, "it sank");
}

void GameServer::sweep_ship_hulls() {
    for (auto it = ship_hulls_.begin(); it != ship_hulls_.end();) {
        if (ship_hull_owner(it->first) || parked_ship_hull_owner(it->first)) { ++it; continue; }
        npc_combat_.forget(it->first);
        damage_ledger_.erase(it->first);
        spdlog::info("[Boat] the hull {:#x} leaves the combat world: its ship is gone", it->first);
        it = ship_hulls_.erase(it);
    }
}

void GameServer::settle_parked_ship_hulls() {
    const auto now = std::chrono::steady_clock::now();
    parked_ships_.sync_combat_pause(now);
    std::vector<std::string> sunk_owners;
    for (auto& [owner_char_id, parked] : parked_ships_.all_mutable()) {
        auto& boat = parked.boat;
        if (!boat.hull_body || !boat.ship) continue;
        if (const auto* body = npc_combat().find(boat.ship->actor.ObjectId))
            boat.hull_health = static_cast<float>(std::max(0, body->health));
        if (!(boat.hull_health > 0)) {
            spdlog::info("[Boat] parked {}'s hull is at 0: it sinks", boat.name);
            sunk_owners.push_back(owner_char_id);
        }
    }
    for (const auto& owner_char_id : sunk_owners) sink_parked_ship(owner_char_id);
    // Also expire uncontested parked ships even if their owner never reconnects.
    for (auto& gone : parked_ships_.expire(now)) {
        forget_ship_hull(gone.boat);
        parked_ship_owners_.erase(gone.owner_char_id);
        if (gone.boat.ship) close_ship_views(gone.boat.ship->actor.ObjectId);
        spdlog::info("[Boat] {} is gone: its owner did not come back within {} s", gone.boat.name,
                     boat_settings().logout_despawn_ms / 1000);
    }
}

void GameServer::sink_parked_ship(const std::string& owner_char_id) {
    auto parked = parked_ships_.take(owner_char_id);
    ParkedShipOwner owner;
    owner.character_id = owner_char_id;
    owner.name = owner_char_id;
    if (const auto it = parked_ship_owners_.find(owner_char_id); it != parked_ship_owners_.end()) {
        owner = std::move(it->second);
        parked_ship_owners_.erase(it);
    }
    if (!parked) return;
    auto& boat = parked->boat;
    if (boat.ship) {
        const auto ship_actor = boat.ship->actor;
        if (const auto* killer = clients_.find(boat.last_striker); killer && killer->char_id != owner_char_id) {
            const auto killer_state = character_states_.snapshot(boat.last_striker);
            const bool own_combatant = boat.zone_combatant != std::array<uint32_t, 4>{};
            const auto tier = own_combatant ? aoc::pvp::PvpTier::Combatant : owner.pvp_tier;
            if (killer_state) {
                pvp_flags_.killed(boat.last_striker, killer->char_id, killer_state->identity.name, tier,
                                  killer_state->identity.level, owner.level,
                                  ship_known_to(*killer, boat) ? std::optional(ship_actor) : std::nullopt, false);
            }
            spdlog::info("[Boat] parked {} is sunk by {} (the ship stood {})", boat.name,
                         killer_state ? killer_state->identity.name : boat.last_striker,
                         own_combatant ? "Combatant in a lawless zone" : "as its departed owner");
        }
    }
    try {
        auto rows = stabled_ship_store().load(owner_char_id);
        if (auto* ship = aoc::world::boats::find_ship(rows, boat.vehicle_guid)) {
            if (const auto laid = drop_ship_cargo(owner_char_id, owner.name, boat, *ship, synchronized_seconds())) {
                spdlog::info("[Boat] parked {} sank at ({:.0f}, {:.0f}, {:.0f}): {} crate(s) lie on the water; "
                             "stabled at {}, repaired in {} s",
                             boat.name, boat.where[0], boat.where[1], boat.where[2], *laid,
                             boat_harbour_words(ship->home_node), boat_settings().sunk_repair_seconds);
            }
        } else {
            spdlog::warn("[Boat] parked {} sank, but its row was not found for {}", boat.name, owner.name);
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Boat] parked {} sank, but its stabled ships could not be read for {}: {}", boat.name,
                     owner.name, ex.what());
    }
    forget_ship_hull(boat);
    if (boat.ship) close_ship_views(boat.ship->actor.ObjectId);
}
