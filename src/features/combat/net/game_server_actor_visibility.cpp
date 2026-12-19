#include "net/game_server/game_server.h"  // first: winsock order on Windows
#include "features/combat/data/hit_sight.h"

std::optional<aoc::combat::SightBody> GameServer::combat_sight_body(uint64_t actor) {
    if (const auto* npc = npc_combat().find(actor))
        return aoc::combat::SightBody{actor, {npc->x, npc->y, npc->z}, sight_half_height(*npc)};
    if (const auto owner = pet_owner_of(actor)) {
        const auto* client = clients_.find(*owner);
        if (!client || !client->active_pet) return std::nullopt;
        const auto& pet = *client->active_pet;
        // PetClass's exported capsule plus the existing ground clearance
        // makes standing_cm; rays need the capsule itself.
        return aoc::combat::SightBody{actor, pet.where, pet.standing_cm - aoc::world::kGroundClearanceCm};
    }
    if (const auto owner = mount_owner_of(actor)) {
        const auto* client = clients_.find(*owner);
        const auto dimensions = mount_capsule(actor);
        if (!client || !client->active_mount || !dimensions) return std::nullopt;
        return aoc::combat::SightBody{actor, client->active_mount->where, (*dimensions)[1]};
    }
    const auto character = character_effects_.character_of(actor);
    const auto key = character ? caster_of(*character) : std::nullopt;
    const auto* client = key ? clients_.find(*key) : nullptr;
    if (!client || !client->position_current) return std::nullopt;
    return aoc::combat::SightBody{sight_player_id(*key), *client->position_current,
                                 aoc::world::kDefaultCapsuleHalfHeightCm};
}

std::string GameServer::hit_targeting_of(const ClientState::PendingHit& hit) {
    const auto* definition = ability_catalog().find(hit.ability_id);
    if (!definition) return {};
    const auto* timing = definition ? timing_catalog().find(definition->name) : nullptr;
    if (!timing) return hit.hit_key > 0 ? ability_hits().targeting_of(hit.ability_id, hit.hit_key) : std::string{};
    const auto key = aoc::combat::notify_targeting_key(*timing, hit.animation, hit.hit_key,
                                                        hit.montage, hit.projectile);
    return key ? ability_hits().targeting_of(hit.ability_id, *key) : std::string{};
}

bool GameServer::ability_use_visible(ClientState& cs, const std::string& client_key,
                                    const aoc::abilities::AbilityDefinition& definition,
                                    int32_t animation_index) {
    if (targeting_catalog().aim_mode(definition.id) != "unit") return true;
    npc_sight();
    if (!targeting_catalog().los().at_use(definition.id)) return true;
    const auto caster_actor = character_actor(client_key);
    uint64_t recipient = caster_actor;
    if (definition.name == "Cleric_Resurrect") {
        const auto corpse = selected_dead_player(cs, client_key, definition.id);
        if (!corpse) return false;
        recipient = corpse->actor;
    } else {
        auto impacts = self_impacts(client_key, definition, animation_index);
        if (impacts.empty()) impacts.push_back({0.0f, 0});
        // Ask only what this animation actually lands. A friendly-only heal
        // aimed at an enemy falls back to self and must not trace that enemy.
        const auto& harm = cs.harm_target();
        const auto* enemy = harm.is_valid() ? npc_combat().find(harm.ObjectId) : nullptr;
        bool hostile_landing = false;
        const auto hostile_player = selected_hostile_player(cs, client_key);
        const bool hostile_npc = enemy && npc_observed(cs, enemy->actor_guid) && player_may_harm(cs, *enemy);
        if (hostile_npc || hostile_player) {
            for (const auto& impact : impacts) {
                const auto* carried = damage_catalog().carried_landing(definition.id, impact.key, impact.projectile);
                const auto hit_id = carried ? carried->hit_id
                    : aoc::abilities::hit_record_id_for(definition.id, impact.key, ability_hits());
                const auto* hit = effect_records().hit_by_id(hit_id);
                if (hit && (hit->targets & aoc::world::affected_target::kEnemy)) {
                    hostile_landing = true;
                    recipient = hostile_npc ? enemy->actor_guid : hostile_player->actor;
                    break;
                }
            }
        }
        if (!hostile_landing) {
            for (const auto& impact : impacts) {
                const auto* landing = damage_catalog().help_landing(definition.id, impact.key, impact.projectile);
                const auto* timing = timing_catalog().find(definition.name);
                const auto key = timing ? aoc::combat::notify_targeting_key(*timing, animation_index,
                    impact.key, impact.montage, impact.projectile) : std::nullopt;
                const auto targeting = key ? ability_hits().targeting_of(definition.id, *key) : std::string{};
                if (!landing || targeting_catalog().volumes_named(targeting))
                    continue;
                if (const auto selected = selected_friendly_target(cs, client_key, definition.id, landing->hit_id))
                    recipient = selected->actor;
                break;
            }
        }
    }
    if (recipient == caster_actor) return true;
    const auto caster = combat_sight_body(caster_actor);
    const auto target = combat_sight_body(recipient);
    if (!caster || !target) return false;
    const auto check = aoc::combat::hit_sight_check(aoc::combat::SightPhase::Use, true, *caster, target);
    return !check || sight_answer(check->observer.cache_id, check->observer.centre.data(), check->other.cache_id,
        check->other.centre.data(), check->other.half_height_cm, false, check->cached,
        std::chrono::steady_clock::now());
}

bool GameServer::ability_hit_visible(ClientState&, const std::string&, uint64_t ability_id,
                                    const std::string& targeting_record, uint64_t target, uint64_t source_actor) {
    const auto* definition = ability_catalog().find(ability_id);
    if (!definition) return true;
    const auto* targeting = targeting_catalog().record_named(targeting_record);
    if (!targeting || !targeting->asks_sight_on_hit() || target == source_actor) return true;
    const auto source = combat_sight_body(source_actor);
    const auto recipient = combat_sight_body(target);
    if (!source || !recipient) return false;
    const auto check = aoc::combat::hit_sight_check(aoc::combat::SightPhase::Hit, true, *source, recipient);
    return !check || sight_answer(check->observer.cache_id, check->observer.centre.data(), check->other.cache_id,
        check->other.centre.data(), check->other.half_height_cm, false, check->cached,
        std::chrono::steady_clock::now());
}
