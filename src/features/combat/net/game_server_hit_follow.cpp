#include "net/game_server/game_server.h"  // first: winsock order on Windows

// #1354: a lock-on's later landings follow the caster's active target.
//
// A single-target song (`Bard_Song_Lament`, `Bard_Song_Lullaby`) lands four
// ticks from one press, each a montage notify whose TargetingKey names a
// lock-on record with discovery `PrefersActiveTargets` and no volume
// (design/ability-gates.json, design/ability-targeting.json). The client's
// discovery for such a record asks the caster's `ActiveTargets` first and the
// use's own targets after (docs/fix-patterns.md P301, protocol-ref), so each
// tick goes to whatever the caster has selected when it lands. This server
// queued all four on the creature selected at the press and dropped the rest
// once that creature died, while the client played the song to its end: the
// player saw the cast and the creature they had moved on to took nothing.

bool GameServer::follows_active_target(const ClientState::PendingHit& hit) {
    if (hit.on_self || hit.reaim || hit.orb || hit.projectile || hit.steering || hit.depth != 0
        || hit.resurrection || hit.pet_generation || hit.weapon_admitted)
        return false;
    const auto* record = targeting_catalog().record_named(hit_targeting_of(hit));
    return record && record->follows_active_target();
}

bool GameServer::landing_target_standing(uint64_t actor) {
    const auto* npc = npc_combat().find(actor);
    if (npc && npc->alive()) return true;
    // A player target is not in the creature table. Keep the landing
    // while that player is still up; `land_hit` applies it.
    const auto character = character_effects_.character_of(actor);
    if (!character) return false;
    const auto key = caster_of(*character);
    if (!key) return false;
    const auto dead = character_states_.read(*key, [](const aoc::world::Character& c) { return c.dead(); });
    return dead && !*dead;
}

std::optional<uint64_t> GameServer::active_lock_on_target(ClientState& cs, const std::string& client_key,
                                                          uint64_t ability_id) {
    if (!cs.active_target.is_valid()) return std::nullopt;
    const auto selected = cs.active_target.ObjectId;
    if (const auto* npc = npc_combat().find(selected)) {
        if (!npc->alive() || npc->untouchable || !npc_observed(cs, selected) || !player_may_harm(cs, *npc)
            || !target_in_reach(cs, ability_id, *npc))
            return std::nullopt;
        return selected;
    }
    if (const auto player = hostile_selected_player(cs, client_key, ability_id)) return player->actor;
    return std::nullopt;
}

bool GameServer::aim_lock_on_landing(ClientState& cs, const std::string& client_key,
                                     ClientState::PendingHit& hit) {
    if (landing_target_standing(hit.target) || !follows_active_target(hit)) return true;
    const auto down = hit.target;
    if (const auto next = active_lock_on_target(cs, client_key, hit.ability_id); next && *next != down) {
        hit.target = *next;
        // A single-target landing's cohort is the one actor it strikes.
        if (hit.hit_primary == down) hit.hit_primary = hit.target;
        spdlog::info("[Combat] {} key {}: {:#x} is down, the landing follows the active target to {:#x}",
                     ability_catalog().label(hit.ability_id), hit.hit_key, down, hit.target);
        return true;
    }
    note_dropped_hit(hit);
    channel_death_service_.on_target_invalid(client_key, hit.ability_id, hit.instance, hit.target);
    return false;
}
