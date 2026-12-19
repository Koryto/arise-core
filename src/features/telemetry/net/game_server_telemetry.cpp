#include "net/game_server/game_server.h" // first: winsock order

#include <cmath>
#include <limits>
#include <string>
#include <string_view>

namespace {

constexpr float kNoPlace = std::numeric_limits<float>::quiet_NaN();   // the payload writes a coordinate that is not a number as NULL

// "/Game/DesignAssets/Population/NPC/Beast/Canine/Wolf.Wolf_C" is "Wolf_C"; a name without a dot is itself.
std::string_view class_tail(std::string_view path) {
    const auto dot = path.rfind('.');
    return dot == std::string_view::npos ? path : path.substr(dot + 1);
}

}  // namespace

// A kill credited to a character (award_kill, at its top): what died, where it stood, the node of that zone, what the kill was worth and whether this character rolled the loot.
void GameServer::telemetry_kill(const ClientState& cs, const aoc::world::CharacterSnapshot& state, int64_t experience, uint64_t killed, bool roll_loot, bool count_kill) {
    const auto* npc = killed ? npc_combat().find(killed) : nullptr;
    std::string_view creature_class;
    float x = kNoPlace, y = kNoPlace, z = kNoPlace;
    uint64_t node = 0;
    int64_t level = 0, elite = 0;
    if (npc) {
        creature_class = npc->monster_definition ? class_tail(npc->monster_definition->class_path) : std::string_view(npc->archetype);
        x = static_cast<float>(npc->x);
        y = static_cast<float>(npc->y);
        z = static_cast<float>(npc->z);
        node = zone_node_at(npc->x, npc->y, npc->z);
        level = npc->level;
        elite = npc->elite_rank;
    } else if (cs.position_current) {
        x = static_cast<float>((*cs.position_current)[0]);
        y = static_cast<float>((*cs.position_current)[1]);
        z = static_cast<float>((*cs.position_current)[2]);
    }
    telemetry_.kill(state.identity.id, killed, node, count_kill, creature_class, level, elite, experience, roll_loot, x, y, z);
}

// A character's death by `cause`, at the place the connection last put it. `killer` is a character's id or a creature's class, empty where there is none.
void GameServer::telemetry_death(const std::string& victim_key, aoc::telemetry::DeathCause cause, std::string_view killer) {
    const auto* cs = clients_.find(victim_key);
    if (!cs || cs->char_id.empty()) return;
    const bool placed = cs->position_current.has_value();
    telemetry_.death(cs->char_id, cause, killer, placed ? static_cast<float>((*cs->position_current)[0]) : kNoPlace,
                     placed ? static_cast<float>((*cs->position_current)[1]) : kNoPlace, placed ? static_cast<float>((*cs->position_current)[2]) : kNoPlace);
}

// A death with an actor behind it: a character's actor is a death by a player, a creature's by that creature (its class), any other (a zone nobody owns) by a creature with no name.
void GameServer::telemetry_death_by(const std::string& victim_key, uint64_t instigator) {
    if (instigator) {
        if (const auto character = character_effects_.character_of(instigator)) return telemetry_death(victim_key, aoc::telemetry::DeathCause::Player, *character);
        if (const auto* npc = npc_combat().find(instigator))
            return telemetry_death(victim_key, aoc::telemetry::DeathCause::Creature, npc->monster_definition ? class_tail(npc->monster_definition->class_path) : std::string_view(npc->archetype));
    }
    telemetry_death(victim_key, aoc::telemetry::DeathCause::Creature, {});
}

// A round of position samples (reap_idle_connections, under client_mu_, once a second): every connected character that is not a test bot, once an interval.
void GameServer::telemetry_positions() {
    if (!telemetry_.position_due(std::chrono::steady_clock::now())) return;
    for (const auto& [key, client] : clients_) {
        if (client.bot || client.char_id.empty() || client.phase < ClientState::CONNECTED || !client.position_current) continue;
        const auto& at = *client.position_current;
        const auto carrier = client.active_boat ? aoc::telemetry::Carrier::Boat
                           : client.active_mount && client.active_mount->ridden ? aoc::telemetry::Carrier::Mount
                                                                                 : aoc::telemetry::Carrier::OnFoot;
        telemetry_.position(client.char_id, static_cast<float>(at[0]), static_cast<float>(at[1]), static_cast<float>(at[2]), client.moves.mode, carrier, zone_node_at(at[0], at[1], at[2]));
    }
}

// An ability the client triggered and what the server made of it: `result` 0 began, else 1 + the refusal's code (abilities::Refusal). The target is the connection's selection
// (0 none) and its kind 1 a creature, 2 a character, 3 anything else.
void GameServer::telemetry_ability(const ClientState& cs, uint64_t ability, int64_t instance, int64_t result) {
    if (cs.char_id.empty()) return;
    uint64_t target = 0, kind = 0;
    if (cs.active_target.is_valid()) {
        target = cs.active_target.ObjectId;
        kind = npc_combat().find(target) ? 1 : character_effects_.character_of(target) ? 2 : 3;
    }
    telemetry_.ability_use(cs.char_id, ability, instance, target, kind, result);
}
