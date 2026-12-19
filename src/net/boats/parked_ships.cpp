#include "net/boats/parked_ships.h"

#include <cmath>

#include <utility>

namespace aoc::net {

bool ParkedShips::parks(const ActiveBoat& boat) {
    return boat.kind == BoatKind::Ship && boat.phase == BoatPhase::Afloat && boat.ship.has_value();
}

std::optional<ParkedShip> ParkedShips::park(const std::string& character_id, ActiveBoat boat, uint32_t launches,
                                            Clock::time_point now, std::chrono::milliseconds lifetime) {
    if (character_id.empty() || !parks(boat)) return std::nullopt;
    boat.clear_helm();     // its helmsman left with the connection (a guest's too: no connection of theirs holds it)
    boat.guest_body_shown = 0;
    boat.relay = {};       // nobody sails it: its viewers are told it at rest (sync_ship_views' settle)
    std::optional<ParkedShip> displaced;
    if (const auto it = ships_.find(character_id); it != ships_.end()) {
        displaced = std::move(it->second);
        ships_.erase(it);
    }
    ParkedShip entry{std::move(boat), launches, now + lifetime, std::nullopt, character_id};
    if (entry.boat.combat.active(now)) entry.logout_paused_at = now;
    ships_.emplace(character_id, std::move(entry));
    return displaced;
}

std::optional<ParkedShip> ParkedShips::take(const std::string& character_id) {
    const auto it = ships_.find(character_id);
    if (it == ships_.end()) return std::nullopt;
    auto out = std::move(it->second);
    ships_.erase(it);
    return out;
}

void ParkedShips::sync_combat_pause(Clock::time_point now) {
    for (auto& [_, parked] : ships_) {
        if (parked.boat.combat.active(now)) {
            if (!parked.logout_paused_at) parked.logout_paused_at = now;
        } else if (parked.logout_paused_at) {
            const auto paused = now - *parked.logout_paused_at;
            if (paused.count() > 0) parked.despawn_at += paused;
            parked.logout_paused_at.reset();
        }
    }
}

std::vector<ParkedShip> ParkedShips::expire(Clock::time_point now) {
    sync_combat_pause(now);
    std::vector<ParkedShip> out;
    for (auto it = ships_.begin(); it != ships_.end();) {
        if (it->second.logout_paused_at.has_value() || now < it->second.despawn_at) { ++it; continue; }
        out.push_back(std::move(it->second));
        it = ships_.erase(it);
    }
    return out;
}

ParkedShip* ParkedShips::find_by_actor(uint64_t actor) {
    for (auto& [_, parked] : ships_)
        if (parked.boat.ship && parked.boat.ship->actor.ObjectId == actor) return &parked;
    return nullptr;
}

const ParkedShip* ParkedShips::find_by_actor(uint64_t actor) const {
    for (const auto& [_, parked] : ships_)
        if (parked.boat.ship && parked.boat.ship->actor.ObjectId == actor) return &parked;
    return nullptr;
}

DeckSpot deck_spot_on(const ActiveBoat& boat, const CharacterPosition& world, std::chrono::steady_clock::time_point until) {
    const double yaw = boat.facing * 3.14159265358979323846 / 180.0;
    const double dx = world[0] - boat.where[0], dy = world[1] - boat.where[1];
    return {boat.vehicle_guid,
            {dx * std::cos(yaw) + dy * std::sin(yaw), -dx * std::sin(yaw) + dy * std::cos(yaw), world[2] - boat.where[2]},
            until};
}

std::optional<CharacterPosition> deck_login_point(const DeckSpot& spot, const ActiveBoat* boat,
                                                  std::chrono::steady_clock::time_point now) {
    if (!boat || now >= spot.until || boat->vehicle_guid != spot.ship || !ParkedShips::parks(*boat)) return std::nullopt;
    const double yaw = boat->facing * 3.14159265358979323846 / 180.0;
    const auto& r = spot.relative;
    const CharacterPosition at{boat->where[0] + r[0] * std::cos(yaw) - r[1] * std::sin(yaw),
                               boat->where[1] + r[0] * std::sin(yaw) + r[1] * std::cos(yaw), boat->where[2] + r[2]};
    if (!valid_character_position(at)) return std::nullopt;
    return at;
}

bool ParkedShips::holds(const std::string& vehicle_guid) const {
    for (const auto& [_, parked] : ships_)
        if (parked.boat.vehicle_guid == vehicle_guid) return true;
    return false;
}

}  // namespace aoc::net
